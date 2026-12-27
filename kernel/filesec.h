// SPDX-License-Identifier: GPL-3.0-or-later
// Tuxintosh adaptation of iDroid #5079 (c0d2b8c5f), including the Intel
// Libc statx, chmodx and openx entry points. This is guest metadata. It
// never grants permissions or modifies Linux ACLs, mode or credentials.
#pragma once
#include <cstdint>
#include <cstring>
#include <vector>
#include <unistd.h>
#include "darwin.h"
#include "trap.h"

namespace idroid::trap::filesec {
namespace d = idroid::darwin;
constexpr uint32_t magic = 0x012cc16d, none = 0xffffffff;
constexpr size_t header = 44, entry = 24, maximum = header + 128 * entry;
constexpr char key[] = "user.idroid.filesec";
inline size_t required(const uint8_t* p, bool& remove) {
  uint32_t tag, count;
  memcpy(&tag, p, 4);
  memcpy(&count, p + 36, 4);
  remove = count == none;
  if (tag != magic || (!remove && count > 128)) return 0;
  return remove ? header : header + count * entry;
}
// Snapshot the variable tail only after validating the fixed header.
// Allocating only on demand keeps 3 KiB off unrelated guest syscalls.
struct Value {
  std::vector<uint8_t> data;
  int snapshot(uint64_t address) {
    if (!address) return 0;
    uint8_t h[header];
    if (!copy_in(h,address,header)) return d::EFAULT_;
    bool remove;
    size_t n = required(h,remove);
    if (!n) return d::EINVAL_;
    if (remove) return 0;
    data.resize(n);
    memcpy(data.data(),h,header);
    if (n > header && !copy_in(data.data()+header,address+header,n-header)) return d::EFAULT_;
    return 0;
  }
};
int save(int held, const uint8_t* value, size_t len);
int read(const char* file, int fd, bool follow, Value& value);
int copy(const char* src, const char* dst);
Sys report(int fd, uint64_t address, uint64_t size);
struct Pin {
  int fd;
  explicit Pin(int held) : fd(held) {}
  ~Pin() { if (fd >= 0) close(fd); }
  Pin(const Pin&) = delete;
  Pin& operator=(const Pin&) = delete;
};
// For a combined update, restore the prior ACL if a later setter fails.
// The caller retains the inode lock and descriptor until after destruction.
struct Update {
  int held = -1;
  Value before;
  int apply(int fd, const uint8_t* value, size_t len, bool more) {
    if (more) {
      if (int e = read(nullptr, fd, true, before)) return e;
    }
    if (int e = save(fd, value, len)) return e;
    if (more) held = fd;
    return 0;
  }
  void commit() { held = -1; }
  ~Update() { if (held >= 0) save(held, before.data.data(), before.data.size()); }
};
} // namespace idroid::trap::filesec
