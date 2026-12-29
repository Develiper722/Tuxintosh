// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstring>
#include <fcntl.h>
#include <unistd.h>

namespace idroid::loader {
// The dedicated login has its own copy of Apfelkern's graphical login helper.
// Only the executable image differs. Do not expose a host directory to guest
// file operations, rewrite the installed guest, or change normal app boots.
inline int open_session_image(const char* guest, const char* original, bool dual) {
  if (dual && std::strcmp(guest, "/Library/Application Support/Apfelkern/loginwindow") == 0) {
    char path[4096];
    constexpr char sibling[] = "/loginwindow-dual";
    const ssize_t n = readlink("/proc/self/exe", path, sizeof path - 1);
    if (n > 0 && size_t(n) < sizeof path - 1) {
      path[n] = 0;
      char* slash = std::strrchr(path, '/');
      if (slash && size_t(slash - path) <= sizeof path - sizeof sibling) {
        std::memcpy(slash, sibling, sizeof sibling);
        const int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
        if (fd >= 0) return fd;
      }
    }
  }
  return open(original, O_RDONLY | O_CLOEXEC);
}
}  // namespace idroid::loader
