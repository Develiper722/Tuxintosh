// SPDX-License-Identifier: GPL-3.0-or-later
#include <CoreFoundation/CoreFoundation.h>
#include <VideoToolbox/VideoToolbox.h>
#include <mach-o/dyld.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

static bool discordRenderer;

// The compatibility selection is for this executable alone.
__attribute__((constructor)) static void privateSelection(void) {
    const char *selection = getenv("DYLD_INSERT_LIBRARIES");
    if (selection && !strcmp(selection, "/Library/Application Support/Apfelkern/TuxRealtimeVideo.dylib"))
        unsetenv("DYLD_INSERT_LIBRARIES");
    char executable[1024];
    uint32_t capacity = sizeof executable;
    if (!_NSGetExecutablePath(executable, &capacity)) {
        const char *name = strrchr(executable, '/');
        discordRenderer = name && !strcmp(name + 1, "Discord Helper (Renderer)");
    }
}

#include <stdatomic.h>

// Keep no retained sessions or frame data. Only streams created by the
// fallback need flushing. Slots are never dereferenced and are cleared on
// invalidation or address reuse. Other sessions keep Apple's scheduling.
static _Atomic(VTCompressionSessionRef) streams[32];

// The WebRTC path can select an H.264 level limited to 3600 macroblocks
// per frame and then submit 1080p. VT accepts the property while the first
// hardware encode rejects it. Keep this separate from software pacing.
static _Atomic(VTCompressionSessionRef) large[32];

static void forget(VTCompressionSessionRef session) {
    for (size_t i = 0; i < sizeof large / sizeof *large; ++i) {
        VTCompressionSessionRef old = session;
        atomic_compare_exchange_strong(&large[i], &old, NULL);
    }
    for (size_t i = 0; i < sizeof streams / sizeof *streams; ++i) {
        VTCompressionSessionRef old = session;
        atomic_compare_exchange_strong(&streams[i], &old, NULL);
    }
}

static void remember(VTCompressionSessionRef session) {
    for (size_t i = 0; i < sizeof streams / sizeof *streams; ++i) {
        VTCompressionSessionRef empty = NULL;
        if (atomic_compare_exchange_strong(&streams[i], &empty, session)) break;
    }
}

static bool realtime(VTCompressionSessionRef session) {
    for (size_t i = 0; i < sizeof streams / sizeof *streams; ++i)
        if (atomic_load(&streams[i]) == session) return true;
    return false;
}

static OSStatus createRealtime(CFAllocatorRef allocator, int32_t width, int32_t height,
        CMVideoCodecType codec, CFDictionaryRef spec, CFDictionaryRef attributes,
        CFAllocatorRef buffers, VTCompressionOutputCallback callback, void *context,
        VTCompressionSessionRef *out) {
    OSStatus rc = VTCompressionSessionCreate(allocator, width, height, codec, spec, attributes,
                                              buffers, callback, context, out);
    if (rc == noErr && out && *out) forget(*out);
    // Intel AppleGVA can reject this unsupported option with InvalidSession
    // at creation, before returning a session. Keep all explicit constraints.
    if ((rc != kVTParameterErr && rc != kVTInvalidSessionErr) ||
        codec != kCMVideoCodecType_H264 || !spec || !out ||
        CFDictionaryGetValue(spec,kVTVideoEncoderSpecification_EnableLowLatencyRateControl) != kCFBooleanTrue ||
        CFDictionaryGetValue(spec,kVTVideoEncoderSpecification_RequireHardwareAcceleratedVideoEncoder) == kCFBooleanTrue ||
        CFDictionaryContainsKey(spec,kVTVideoEncoderSpecification_EncoderID)) return rc;

    // Low latency rate control needs an Apple hardware controller. Preserve every
    // other setting, including the real-time property applied by the caller.
    CFMutableDictionaryRef compatible = CFDictionaryCreateMutableCopy(NULL, 0, spec);
    if (!compatible) return rc;
    CFDictionaryRemoveValue(compatible, kVTVideoEncoderSpecification_EnableLowLatencyRateControl);
    VTCompressionSessionRef alternate = NULL;
    OSStatus retry = VTCompressionSessionCreate(allocator, width, height, codec, compatible,
                                                attributes, buffers, callback, context, &alternate);
    CFRelease(compatible);
    if (retry != noErr || !alternate) return rc;
    forget(alternate);
    // AppleGVA treats CompleteFrames as the end of a prediction group.
    // Flushing that path every frame turns the entire stream into IDRs.
    CFTypeRef value = NULL;
    OSStatus property = VTSessionCopyProperty(alternate,
        kVTCompressionPropertyKey_UsingHardwareAcceleratedVideoEncoder,
        kCFAllocatorDefault, &value);
    bool accelerated = property == noErr && value == kCFBooleanTrue;
    if (value) CFRelease(value);
    if (!accelerated) remember(alternate);
    else if (width > 0 && height > 0 && ((width + 15LL) / 16) * ((height + 15LL) / 16) > 3600) {
        for (size_t i = 0; i < sizeof large / sizeof *large; ++i) {
            VTCompressionSessionRef empty = NULL;
            if (atomic_compare_exchange_strong(&large[i], &empty, alternate)) break;
        }
    }
    *out = alternate;
    return noErr;
}

static OSStatus property(VTSessionRef session, CFStringRef key, CFTypeRef value) {
    if (session && key && value && CFEqual(key, kVTCompressionPropertyKey_ProfileLevel)) {
        for (size_t i = 0; i < sizeof large / sizeof *large; ++i) {
            if (atomic_load(&large[i]) != session) continue;
            if (CFEqual(value, kVTProfileLevel_H264_High_3_1))
                value = kVTProfileLevel_H264_High_AutoLevel;
            else if (CFEqual(value, kVTProfileLevel_H264_Baseline_3_1))
                value = kVTProfileLevel_H264_Baseline_AutoLevel;
            break;
        }
    }
    return VTSessionSetProperty(session,key,value);
}

static void invalidate(VTCompressionSessionRef session) {
    if (session) forget(session);
    VTCompressionSessionInvalidate(session);
}

// WebRTC can submit a valid presentation timestamp and kCMTimeInvalid
// duration. Under congestion the gaps between submitted frames may be
// several times the requested interval. Give the fallback encoder the
// negotiated frame period for rate control, never change presentation time.
static CMTime frameDuration(VTCompressionSessionRef session, CMTime duration) {
    if (CMTIME_IS_VALID(duration)) return duration;
    CFTypeRef value = NULL;
    OSStatus status = VTSessionCopyProperty(session, kVTCompressionPropertyKey_ExpectedFrameRate,
                                             kCFAllocatorDefault, &value);
    if (!value) return duration;
    double hz = 0;
    if (!status && CFGetTypeID(value) == CFNumberGetTypeID() &&
        CFNumberGetValue(value, kCFNumberDoubleType, &hz) && hz >= 1 && hz <= 240)
        duration = CMTimeMake(1000, (int32_t)(hz * 1000.0 + 0.5));
    CFRelease(value);
    return duration;
}

static OSStatus submit(VTCompressionSessionRef session, CVImageBufferRef image,
                       CMTime pts, CMTime duration, CFDictionaryRef options,
                       void *frame, VTEncodeInfoFlags *flags) {
    if (discordRenderer && CMTIME_IS_NUMERIC(pts) && realtime(session))
        duration = frameDuration(session, duration);
    OSStatus rc = VTCompressionSessionEncodeFrame(session, image, pts, duration,
                                                  options, frame, flags);
    // The standard encoder can keep the last six frames indefinitely on a
    // static screen, even with RealTime enabled and frame reordering off.
    // Never resubmit a frame accepted by the encoder.
    if (rc == noErr && CMTIME_IS_NUMERIC(pts) && realtime(session))
        (void)VTCompressionSessionCompleteFrames(session, pts);
    return rc;
}

#define BIND(replacement, original) \
    __attribute__((used,section("__DATA,__interpose"))) \
    static const struct { __typeof__(&original) alternate, api; } \
        binding_##original = { replacement, original }

BIND(createRealtime, VTCompressionSessionCreate);
BIND(submit, VTCompressionSessionEncodeFrame);
BIND(invalidate, VTCompressionSessionInvalidate);

BIND(property, VTSessionSetProperty);
