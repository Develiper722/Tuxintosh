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
inline constexpr char kDriver[] = "/Library/Application Support/Apfelkern/TuxRealtimeVideo.dylib";
inline constexpr char kBinding[] =
    "DYLD_INSERT_LIBRARIES=/Library/Application Support/Apfelkern/TuxRealtimeVideo.dylib";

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
inline bool packageVideoPath(char* package, size_t capacity) {
  constexpr char to[] = "/driver/TuxRealtimeVideo.dylib";
  const size_t len = strlen(package);
  const char* suffix = "/kernel/ikernel";
  const char* dual = "/kernel/ikernel-dual";
  if (len > strlen(dual) && !strcmp(package + len - strlen(dual), dual)) suffix = dual;
  if (len <= strlen(suffix)) return false;
  const size_t prefix = len - strlen(suffix);
  if (strcmp(package + prefix, suffix) || prefix + sizeof to > capacity) return false;
  memcpy(package + prefix, to, sizeof to);
  return true;
}

inline bool useRealtimeVideo(const char* exe, const char* const* env) {
  constexpr char suffix[] = "/.codex/skydive/Skydive.app/Contents/MacOS/Skydive";
  if (strncmp(exe, "/Users/", 7)) return false;
  const char* tail = strchr(exe + 7, '/');
  if (!tail || tail == exe + 7 || strcmp(tail, suffix)) return false;
  const auto& who = proc::cred();
  if (who.ruid < 501 || who.ruid != who.euid || who.ruid != who.svuid ||
      who.rgid != who.egid || who.rgid != who.svgid || proc::assumed_identity()) return false;
  for (const char* const* p = env; p && *p; ++p) {
    if (!strncmp(*p, "DYLD_INSERT_LIBRARIES=", sizeof("DYLD_INSERT_LIBRARIES=")-1)) return false;
  }
  char resolved[path::kMax], package[path::kMax];
  if (path::resolve(kDriver, true, resolved, nullptr, nullptr, true)) return false;
  ssize_t n = readlink("/proc/self/exe", package, sizeof package - 1);
  if (n <= 0 || n >= static_cast<ssize_t>(sizeof package - 1)) return false;
  package[n] = 0;
  if (!packageVideoPath(package, sizeof package)) return false;
  constexpr int flags = O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK;
  int file = open(resolved, flags);
  if (file < 0) return false;
  int reference = open(package, flags);
  bool ok = reference >= 0 && matchingDriver(file, reference);
  if (reference >= 0) close(reference);
  close(file);
  return ok;
}
}  // namespace idroid::video
