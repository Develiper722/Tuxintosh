// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// ext4 can reject even a 9 KiB Mac signature with ENOSPC. Leave ordinary
// xattrs inline. On private Mac storage, store an oversized value beside
// the root and attach its opaque reference to the inode. No guest string
// is ever used as a filename. Renames and hard links retain the attribute.
#include <sys/random.h>
#include <sys/xattr.h>
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <string>
#include <vector>
#include "filesec.h"
#include "path.h"

namespace idroid::trap::archive_xattr {
namespace d = idroid::darwin;
using filesec::Pin;
constexpr char prefix[] = "user.idroid.large.";
constexpr size_t limit = 16 * 1024 * 1024;

struct Ref {
  unsigned char bytes[16];
  void name(char (&out)[33]) const {
    const char digits[] = "0123456789abcdef";
    size_t at = 0;
    for (auto b : bytes) {
      out[at++] = digits[b >> 4];
      out[at++] = digits[b & 15];
    }
    out[at] = 0;
  }
};

inline int directory(bool create) {
  std::string dir = std::string(path::root()) + "/../.ikernel-xattrs";
  if (create && mkdir(dir.c_str(), 0700) && errno != EEXIST) return -1;
  int fd = open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
  if (fd < 0) return -1;
  struct stat st {};
  if (fstat(fd, &st) || st.st_uid != geteuid() || (st.st_mode & 0077)) {
    close(fd);
    errno = EACCES;
    return -1;
  }
  return fd;
}

inline int error() { return errno == ENODATA || errno == ENOTSUP ? d::ENOATTR_ : d::err(errno); }

// All calls below have a pinned regular file or directory, plus the
// caller's cross-process inode lock. Avoid any change to its record locks.
inline Sys list(const char* file, uint64_t addr, size_t size) {
  auto n = listxattr(file, nullptr, 0);
  if (n < 0) return Sys::fail(d::err(errno));
  if (!n) return Sys::ok();
  std::vector<char> bytes(n);
  n = listxattr(file, bytes.data(), bytes.size());
  if (n < 0) return Sys::fail(d::err(errno));
  size_t used = 0;
  for (ssize_t i = 0; i < n;) {
    const char* key = bytes.data() + i;
    i += strlen(key) + 1;
    if (!strncmp(key, prefix, sizeof(prefix) - 1))
      key += sizeof(prefix) - 1;
    else if (!strncmp(key, "user.", 5))
      key += 5;
    else
      continue;
    if (!*key || !strncmp(key, "idroid.", 7) || !strcmp(key, "com.apple.system.Security")) continue;
    const size_t len = strlen(key) + 1;
    memmove(bytes.data() + used, key, len);
    used += len;
  }
  if (addr && size) {
    if (size < used) return Sys::fail(d::ERANGE_);
    if (used && !copy_out(addr, bytes.data(), used)) return Sys::fail(d::EFAULT_);
  }
  return Sys::ok(used);
}

inline int read_blob(int dir, const char* leaf, std::vector<uint8_t>& bytes) {
  Pin blob(openat(dir, leaf, O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC));
  if (blob.fd < 0) return d::EIO_;
  struct stat st {};
  if (fstat(blob.fd, &st) || !S_ISREG(st.st_mode) || st.st_uid != geteuid() || st.st_size < 0 ||
      static_cast<uint64_t>(st.st_size) > limit)
    return d::EIO_;
  bytes.resize(st.st_size);
  for (size_t pos = 0; pos < bytes.size();) {
    const auto n = read(blob.fd, bytes.data() + pos, bytes.size() - pos);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) return d::EIO_;
    pos += n;
  }
  return 0;
}

// Write completely before publishing. The previous value remains usable
// on allocation, write or sync failure. Only remove it after replacement.
inline int publish(int dir, const char* file, const char* key, const uint8_t* data, size_t size,
                   const char* old, const char* old_inline) {
  Ref ref{};
  ssize_t generated;
  do {
    generated = getrandom(&ref, sizeof ref, 0);
  } while (generated < 0 && errno == EINTR);
  if (generated != sizeof ref) return d::EIO_;
  char leaf[33];
  ref.name(leaf);
  Pin blob(openat(dir, leaf, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600));
  if (blob.fd < 0) return d::err(errno);
  int e = 0;
  for (size_t pos = 0; pos < size;) {
    const auto n = write(blob.fd, data + pos, size - pos);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) {
      e = n < 0 ? d::err(errno) : d::EIO_;
      break;
    }
    pos += n;
  }
  if (!e && (fsync(blob.fd) || fsync(dir))) e = d::err(errno);
  if (!e && setxattr(file, key, &ref, sizeof ref, old ? XATTR_REPLACE : XATTR_CREATE)) e = d::err(errno);
  if (!e && old_inline && removexattr(file, old_inline)) {
    e = d::err(errno);
    removexattr(file, key);
  }
  if (e)
    unlinkat(dir, leaf, 0);
  else if (old)
    unlinkat(dir, old, 0);
  return e;
}

enum class Op { Get, Set, Delete };
inline Sys access(Op op, const char* file, const char* name, uint64_t addr, size_t size, unsigned opt) {
  const bool get = op == Op::Get, remove = op == Op::Delete;
  const int flags = ((opt & 2) ? XATTR_CREATE : 0) | ((opt & 4) ? XATTR_REPLACE : 0);
  if (!get && !remove && (opt & 6) == 6) return Sys::fail(d::EINVAL_);
  if (get || remove) {
    const ssize_t n = get ? getxattr(file, name, reinterpret_cast<void*>(addr), addr ? size : 0)
                          : removexattr(file, name);
    if (n >= 0) return Sys::ok(n);
    if (errno != ENODATA) return Sys::fail(error());
  }
  const std::string key = std::string(prefix) + (name + 5);
  Ref ref{};
  // Linux caps attribute names at 255 bytes. Keep even long inline
  // names usable if a private reference for that name could never fit.
  ssize_t n = -1;
  if (key.size() <= 255)
    n = getxattr(file, key.c_str(), &ref, sizeof ref);
  else
    errno = ENODATA;
  if (n < 0 && errno != ENODATA) return Sys::fail(error());
  if (n >= 0 && n != sizeof ref) return Sys::fail(d::EIO_);
  const bool external = n >= 0;
  char old[33]{};
  if (external) ref.name(old);
  if (get || remove) {
    if (!external) return Sys::fail(d::ENOATTR_);
    Pin dir(directory(false));
    if (dir.fd < 0) return Sys::fail(d::EIO_);
    if (remove) {
      if (removexattr(file, key.c_str())) return Sys::fail(error());
      unlinkat(dir.fd, old, 0);
      return Sys::ok();
    }
    std::vector<uint8_t> b;
    if (int e = read_blob(dir.fd, old, b)) return Sys::fail(e);
    if (addr && size) {
      if (size < b.size()) return Sys::fail(d::ERANGE_);
      if (!b.empty() && !copy_out(addr, b.data(), b.size())) return Sys::fail(d::EFAULT_);
    }
    return Sys::ok(b.size());
  }
  if (external && (flags & XATTR_CREATE)) return Sys::fail(d::EEXIST_);
  if (!setxattr(file, name, reinterpret_cast<void*>(addr), size, external ? XATTR_CREATE : flags)) {
    if (external) {
      if (removexattr(file, key.c_str())) {
        int e = error();
        removexattr(file, name);
        return Sys::fail(e);
      }
      Pin dir(directory(false));
      if (dir.fd >= 0) unlinkat(dir.fd, old, 0);
    }
    return Sys::ok();
  }
  if (errno != ENOSPC && errno != E2BIG && errno != ERANGE) return Sys::fail(error());
  if (size > limit || key.size() > 255) return Sys::fail(d::err(E2BIG));
  const bool in = getxattr(file, name, nullptr, 0) >= 0;
  if (!in && errno != ENODATA) return Sys::fail(error());
  if (in && (flags & XATTR_CREATE)) return Sys::fail(d::EEXIST_);
  if (!in && !external && (flags & XATTR_REPLACE)) return Sys::fail(d::ENOATTR_);
  std::vector<uint8_t> b(size);
  if (size && !copy_in(b.data(), addr, size)) return Sys::fail(d::EFAULT_);
  Pin dir(directory(true));
  if (dir.fd < 0) return Sys::fail(d::err(errno));
  int e = publish(dir.fd, file, key.c_str(), b.data(), size, external ? old : nullptr, in ? name : nullptr);
  return e ? Sys::fail(e) : Sys::ok();
}

// Unlike a fixed scratch buffer, this also handles large inline values
// on filesystems that support them. Both paths name pinned inode handles.
inline int clone(const char* src, const char* dst, bool local) {
  auto count = listxattr(src, nullptr, 0);
  if (count < 0) return errno == ENOTSUP ? 0 : d::err(errno);
  if (!count) return 0;
  std::vector<char> names(count);
  count = listxattr(src, names.data(), names.size());
  if (count < 0) return d::err(errno);
  std::vector<uint8_t> bytes;
  for (ssize_t pos = 0; pos < count;) {
    const char* name = names.data() + pos;
    pos += strlen(name) + 1;
    if (strncmp(name, "user.", 5)) continue;
    const bool external = !strncmp(name, prefix, sizeof(prefix) - 1);
    const char* guest_key = name + (external ? sizeof(prefix) - 1 : 5);
    if (!*guest_key || !strncmp(guest_key, "idroid.", 7) || !strcmp(guest_key, "com.apple.system.Security"))
      continue;
    if (external) {
      Ref ref{};
      if (getxattr(src, name, &ref, sizeof ref) != sizeof ref) return d::EIO_;
      Pin dir(directory(false));
      if (dir.fd < 0) return d::EIO_;
      char leaf[33];
      ref.name(leaf);
      if (int e = read_blob(dir.fd, leaf, bytes)) return e;
    } else {
      const auto size = getxattr(src, name, nullptr, 0);
      if (size < 0) return d::err(errno);
      bytes.resize(size);
      if (getxattr(src, name, bytes.data(), bytes.size()) != size) return d::EIO_;
    }
    const auto plain = std::string("user.") + guest_key;
    if (!setxattr(dst, plain.c_str(), bytes.data(), bytes.size(), XATTR_CREATE)) continue;
    if (!local || (errno != ENOSPC && errno != E2BIG && errno != ERANGE)) return d::err(errno);
    Pin dir(directory(true));
    if (dir.fd < 0) return d::err(errno);
    const auto key = std::string(prefix) + guest_key;
    if (int e = publish(dir.fd, dst, key.c_str(), bytes.data(), bytes.size(), nullptr, nullptr)) return e;
  }
  return 0;
}
}  // namespace idroid::trap::archive_xattr
