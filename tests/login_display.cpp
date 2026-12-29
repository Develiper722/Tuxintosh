// SPDX-License-Identifier: GPL-3.0-or-later
// This test and both guest image stand-ins live in one temporary directory.
#include "../kernel/login_display.h"
#include <cassert>
#include <cstdio>

int main() {
  constexpr char guest[] = "/Library/Application Support/Apfelkern/loginwindow";
  auto check = [](const char* path, bool dual, char want) {
    int fd = idroid::loader::open_session_image(path, "original", dual);
    char byte;
    assert(fd >= 0 && read(fd, &byte, 1) == 1 && byte == want);
    assert(!close(fd));
  };
  check(guest, false, 'A');
  check(guest, true, 'B');
  check("/System/Library/CoreServices/loginwindow.app/Contents/MacOS/loginwindow", true, 'A');
  check("/Library/Application Support/Apfelkern/loginwindow-other", true, 'A');
  assert(!rename("loginwindow-dual", "moved"));
  check(guest, true, 'A');
  assert(!symlink("moved", "loginwindow-dual"));
  check(guest, true, 'A');
  puts("PASS dual guest selection, unrelated executables, missing helper and symlink fallback");
}
