// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include "path.h"
#include "proc.h"

namespace idroid::video {
enum class Driver { none, realtime, launcherGL };
inline constexpr char kVideoBinding[] =
    "DYLD_INSERT_LIBRARIES=/Library/Application Support/Apfelkern/TuxRealtimeVideo.dylib";
inline constexpr char kGLBinding[] =
    "DYLD_INSERT_LIBRARIES=/Library/Application Support/Apfelkern/TuxLauncherGL.dylib";

inline Driver driverFor(const char* exe) {
  // The game, Java, Chromium helpers and native updater never inherit the
  // bootstrap's renderer policy.
  if (!strcmp(exe, "/Applications/Minecraft.app/Contents/MacOS/launcher")) return Driver::launcherGL;
  // ChatGPT ships a nested companion and may refresh its independent
  // copy. Select only the main executable in either location, never a
  // staging directory, the updater, or the background helper.
  if (!strcmp(exe, "/Applications/ChatGPT.app/Contents/Resources/Skydive.app/Contents/MacOS/Skydive"))
    return Driver::realtime;
  constexpr char suffix[] = "/.codex/skydive/Skydive.app/Contents/MacOS/Skydive";
  if (strncmp(exe, "/Users/", 7)) return Driver::none;
  const char* tail = strchr(exe + 7, '/');
  return tail && tail != exe + 7 && !strcmp(tail, suffix) ? Driver::realtime : Driver::none;
}

// A guest copy is optional. Accept only this kernel package's exact build,
// never a symlink, editable replacement or library from another installation.
inline bool matchingDriver(int file, int reference) {
  struct stat a{}, b{};
  if (fstat(file, &a) || fstat(reference, &b) || !S_ISREG(a.st_mode) || !S_ISREG(b.st_mode) ||
      a.st_size != b.st_size || a.st_size < 4096 || a.st_size > 262144 ||
      (a.st_mode & 0022) || (b.st_mode & 0022) || a.st_nlink != 1) return false;
  char left[4096], right[4096];
  for (off_t off = 0; off < a.st_size; off += sizeof left) {
    ssize_t chunk = a.st_size - off;
    if (chunk > static_cast<ssize_t>(sizeof left)) chunk = sizeof left;
    if (pread(file, left, chunk, off) != chunk || pread(reference, right, chunk, off) != chunk ||
        memcmp(left, right, chunk)) return false;
  }
  return true;
}

// The single and dual kernels live next to each other and share a driver.
inline bool packageVideoPath(char* package, size_t capacity, Driver driver = Driver::realtime) {
  if (driver == Driver::none) return false;
  const char* to = driver == Driver::launcherGL ? "/driver/TuxLauncherGL.dylib" : "/driver/TuxRealtimeVideo.dylib";
  const size_t bytes = strlen(to) + 1;
  const size_t len = strlen(package);
  const char* suffix = "/kernel/ikernel";
  const char* dual = "/kernel/ikernel-dual";
  if (len > strlen(dual) && !strcmp(package + len - strlen(dual), dual)) suffix = dual;
  if (len <= strlen(suffix)) return false;
  const size_t prefix = len - strlen(suffix);
  if (strcmp(package + prefix, suffix) || prefix + bytes > capacity) return false;
  memcpy(package + prefix, to, bytes);
  return true;
}

inline const char* driverBinding(const char* exe, const char* const* env) {
  Driver driver = driverFor(exe);
  if (driver == Driver::none) return nullptr;
  const char* binding = driver == Driver::launcherGL ? kGLBinding : kVideoBinding;
  constexpr size_t prefix = sizeof("DYLD_INSERT_LIBRARIES=") - 1;
  const auto& who = proc::cred();
  if (who.ruid < 501 || who.ruid != who.euid || who.ruid != who.svuid ||
      who.rgid != who.egid || who.rgid != who.svgid || proc::assumed_identity()) return nullptr;
  for (const char* const* p = env; p && *p; ++p) {
    if (!strncmp(*p, "DYLD_INSERT_LIBRARIES=", sizeof("DYLD_INSERT_LIBRARIES=")-1)) return nullptr;
  }
  char resolved[path::kMax], package[path::kMax];
  if (path::resolve(binding + prefix, true, resolved, nullptr, nullptr, true)) return nullptr;
  ssize_t n = readlink("/proc/self/exe", package, sizeof package - 1);
  if (n <= 0 || n >= static_cast<ssize_t>(sizeof package - 1)) return nullptr;
  package[n] = 0;
  if (!packageVideoPath(package, sizeof package, driver)) return nullptr;
  constexpr int flags = O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK;
  int file = open(resolved, flags);
  if (file < 0) return nullptr;
  int reference = open(package, flags);
  bool ok = reference >= 0 && matchingDriver(file, reference);
  if (reference >= 0) close(reference);
  close(file);
  return ok ? binding : nullptr;
}
}  // namespace idroid::video
