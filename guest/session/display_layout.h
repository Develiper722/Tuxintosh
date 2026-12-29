// SPDX-License-Identifier: GPL-3.0-or-later
// The separate dual-display login supplies two synthetic EDID serials. Use
// public CoreGraphics calls and never write a WindowServer preferences file.
#pragma once

typedef unsigned int DisplayID;
typedef struct { double x, y, width, height; } DisplayBounds;
enum { kLeftSerial = 0x54555831u, kRightSerial = 0x54555832u, kConfigureForSession = 1 };

struct DisplayAPI {
  int (*CGGetOnlineDisplayList)(unsigned, DisplayID*, unsigned*);
  DisplayID (*CGMainDisplayID)(void);
  unsigned (*CGDisplaySerialNumber)(DisplayID);
  unsigned (*CGDisplayIsActive)(DisplayID);
  DisplayID (*CGDisplayMirrorsDisplay)(DisplayID);
  DisplayBounds (*CGDisplayBounds)(DisplayID);
  int (*CGBeginDisplayConfiguration)(void**);
  int (*CGConfigureDisplayMirrorOfDisplay)(void*, DisplayID, DisplayID);
  int (*CGConfigureDisplayOrigin)(void*, DisplayID, int, int);
  int (*CGCompleteDisplayConfiguration)(void*, unsigned);
  int (*CGCancelDisplayConfiguration)(void*);
};

enum LayoutResult { kWait, kCorrect, kCommitted, kConfigError };

// Only submit one change at a time. After unmirroring, allow the WindowServer
// to publish the two drawable heads before using their new logical bounds.
static enum LayoutResult display_step(const struct DisplayAPI* cg, int may_change, int* error) {
  DisplayID online[3], left = 0, right = 0;
  unsigned count = 0;
  *error = cg->CGGetOnlineDisplayList(3, online, &count);
  if (*error || count != 2) return kWait;
  for (unsigned i = 0; i < 2; ++i) {
    const unsigned serial = cg->CGDisplaySerialNumber(online[i]);
    if (serial == kLeftSerial) left = online[i];
    if (serial == kRightSerial) right = online[i];
  }
  if (!left || !right || left == right) return kWait;
  DisplayID ml = cg->CGDisplayMirrorsDisplay(left);
  DisplayID mr = cg->CGDisplayMirrorsDisplay(right);
  if ((ml && ml != right) || (mr && mr != left) || (ml && mr)) return kWait;
  int origin = 0;
  if (!ml && !mr) {
    if (!cg->CGDisplayIsActive(left) || !cg->CGDisplayIsActive(right)) return kWait;
    DisplayBounds a = cg->CGDisplayBounds(left), b = cg->CGDisplayBounds(right);
    if (!(a.width > 0 && a.width <= 8192 && a.height > 0 && b.width > 0 && b.height > 0)) return kWait;
    origin = (int)a.width;
    if (origin != a.width) return kWait;
    if (a.x == 0 && a.y == 0 && b.x == origin && b.y == 0 && cg->CGMainDisplayID() == left)
      return kCorrect;
  }
  if (!may_change) return kWait;
  void* config = 0;
  *error = cg->CGBeginDisplayConfiguration(&config);
  if (*error || !config) return kConfigError;
  if (ml || mr) {
    *error = cg->CGConfigureDisplayMirrorOfDisplay(config, ml ? left : right, 0);
  } else {
    *error = cg->CGConfigureDisplayOrigin(config, left, 0, 0);
    if (!*error) *error = cg->CGConfigureDisplayOrigin(config, right, origin, 0);
  }
  if (*error) {
    cg->CGCancelDisplayConfiguration(config);
    return kConfigError;
  }
  *error = cg->CGCompleteDisplayConfiguration(config, kConfigureForSession);
  return *error ? kConfigError : kCommitted;
}

#ifndef TEST_LAYOUT
extern void* dlopen(const char*, int);
extern void* dlsym(void*, const char*);
extern unsigned sleep(unsigned);
extern unsigned geteuid(void);
extern int dprintf(int, const char*, ...);

static int arrange_displays(void) {
  if (!geteuid()) return 1;
  void* image = dlopen("/System/Library/Frameworks/CoreGraphics.framework/Versions/A/CoreGraphics", 1);
  if (!image) {
    dprintf(2, "Tuxintosh displays: CoreGraphics unavailable\n");
    return 1;
  }
  struct DisplayAPI cg;
#define RESOLVE(name) do { \
  cg.name = dlsym(image, #name); \
  if (!cg.name) { dprintf(2, "Tuxintosh displays: missing " #name "\n"); return 1; } \
} while (0)
  RESOLVE(CGGetOnlineDisplayList);
  RESOLVE(CGMainDisplayID);
  RESOLVE(CGDisplaySerialNumber);
  RESOLVE(CGDisplayIsActive);
  RESOLVE(CGDisplayMirrorsDisplay);
  RESOLVE(CGDisplayBounds);
  RESOLVE(CGBeginDisplayConfiguration);
  RESOLVE(CGConfigureDisplayMirrorOfDisplay);
  RESOLVE(CGConfigureDisplayOrigin);
  RESOLVE(CGCompleteDisplayConfiguration);
  RESOLVE(CGCancelDisplayConfiguration);
#undef RESOLVE
  // This child never blocks sign-in. Stop once the layout has settled. Bound
  // both discovery and retries in case one head is missing or unsupported.
  int stable = 0, attempts = 0, next_attempt = 0, last_error = 0;
  for (int second = 0; second < 24; ++second) {
    if (second) sleep(1);
    int error = 0;
    enum LayoutResult result = display_step(&cg, attempts < 4 && second >= next_attempt, &error);
    if (error) last_error = error;
    if (result == kCorrect) {
      if (++stable == 2) {
        dprintf(2, "Tuxintosh displays: verified primary left, extended right, top aligned\n");
        return 0;
      }
    } else {
      stable = 0;
      if (result == kCommitted || result == kConfigError) {
        ++attempts;
        next_attempt = second + 2;
      }
    }
  }
  dprintf(2, "Tuxintosh displays: dual layout unconfirmed (%d attempts, error %d)\n", attempts, last_error);
  return 1;
}
#endif
