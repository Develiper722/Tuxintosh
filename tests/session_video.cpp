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
  using idroid::video::Driver;
  using idroid::video::driverFor;
  assert(driverFor("/Applications/Minecraft.app/Contents/MacOS/launcher") == Driver::launcherGL);
  assert(driverFor("/Applications/Other.app/Contents/MacOS/launcher") == Driver::none);
  assert(driverFor("/Applications/Minecraft.app/Contents/MacOS/launcher-Helper") == Driver::none);
  assert(driverFor("/Users/test/.codex/skydive/Skydive.app/Contents/MacOS/Skydive") == Driver::realtime);
  assert(driverFor("/Applications/ChatGPT.app/Contents/Resources/Skydive.app/Contents/MacOS/Skydive") == Driver::realtime);
  assert(driverFor("/Applications/ChatGPT.app/Contents/MacOS/ChatGPT") == Driver::none);
  assert(driverFor("/Users/test/.codex/skydive/.refresh-a/Skydive.app/Contents/MacOS/Skydive") == Driver::none);
  assert(driverFor("/Users/test/.codex/skydive/Skydive.app/Contents/SharedSupport/SkydiveHelper.app/"
                   "Contents/MacOS/SkydiveHelper") == Driver::none);
  assert(driverFor("/tmp/Skydive.app/Contents/MacOS/Skydive") == Driver::none);
  assert(driverFor("/Users/test/Library/Java/bin/java") == Driver::none);
  char gl[128] = "/test/metal/kernel/ikernel-dual";
  assert(packageVideoPath(gl, sizeof gl, Driver::launcherGL));
  assert(!strcmp(gl, "/test/metal/driver/TuxLauncherGL.dylib"));
  assert(!packageVideoPath(unknown, sizeof unknown, Driver::none));
  puts("PASS single and dual video driver lookup, unknown names and short buffers");
}
