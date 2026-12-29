// SPDX-License-Identifier: GPL-3.0-or-later
// Resolve the driver for both kernels without opening any Mac files.
#include "../kernel/realtime_video.h"
#include <cassert>
#include <cstdio>

int main() {
  using idroid::video::packageVideoPath;
  char one[128] = "/test/metal/kernel/ikernel";
  char two[128] = "/test/metal/kernel/ikernel-dual";
  char unknown[128] = "/test/metal/kernel/ikernel-other";
  char small[] = "/test/kernel/ikernel";
  assert(packageVideoPath(one, sizeof one));
  assert(packageVideoPath(two, sizeof two));
  assert(!strcmp(one, "/test/metal/driver/TuxRealtimeVideo.dylib"));
  assert(!strcmp(two, one));
  assert(!packageVideoPath(unknown, sizeof unknown));
  assert(!packageVideoPath(small, sizeof small));
  puts("PASS single and dual video driver lookup, unknown names and short buffers");
}
