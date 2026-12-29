// SPDX-License-Identifier: GPL-3.0-or-later
#include <CoreFoundation/CoreFoundation.h>
#include <VideoToolbox/VideoToolbox.h>
#include <stdlib.h>
#include <string.h>

// The compatibility selection is for this executable alone.
__attribute__((constructor)) static void privateSelection(void) {
    const char *selection = getenv("DYLD_INSERT_LIBRARIES");
    if (selection && !strcmp(selection, "/Library/Application Support/Apfelkern/TuxRealtimeVideo.dylib"))
        unsetenv("DYLD_INSERT_LIBRARIES");
}

#include <stdatomic.h>
#include <stdbool.h>

// Keep no retained sessions or frame data. Only streams created by the
// fallback need flushing. Slots are never dereferenced and are cleared on
// invalidation or address reuse. Other sessions keep Apple's scheduling.
static _Atomic(VTCompressionSessionRef) streams[32];

static void forget(VTCompressionSessionRef session) {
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
    if (rc != kVTParameterErr || codec != kCMVideoCodecType_H264 || !spec || !out ||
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
    remember(alternate);
    *out = alternate;
    return noErr;
}

static void invalidate(VTCompressionSessionRef session) {
    if (session) forget(session);
    VTCompressionSessionInvalidate(session);
}

static OSStatus submit(VTCompressionSessionRef session, CVImageBufferRef image,
                       CMTime pts, CMTime duration, CFDictionaryRef options,
                       void *frame, VTEncodeInfoFlags *flags) {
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
