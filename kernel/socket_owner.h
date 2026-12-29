// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Keep ownership with the socket, not its containing directory. Recent
// Linux kernels allow user.* on sockets. Use a bounded, per-boot fallback
// only on filesystems or kernels that refuse those attributes.
#include <fcntl.h>
#include <linux/stat.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/sysmacros.h>
#include <unistd.h>
#include <cstdint>
#include <sys/xattr.h>
#include <cstdio>
#include "path.h"
#include "shm.h"

namespace idroid::socket_owner {
constexpr const char* kOwnerAttr = "user.idroid.owner";
struct Key {
  uint64_t node, device;
  int64_t seconds;
  uint32_t nanos;
  bool operator==(const Key& b) const {
    return node == b.node && device == b.device && seconds == b.seconds && nanos == b.nanos;
  }
};
struct Record {
  Key key;
  uint32_t uid, gid;
};
// Separate bounded histories: creating socketpairs cannot evict named sockets.
// Birth time avoids inheriting a stale owner if the filesystem reuses an inode.
// An open socket has a distinct sockfs inode; SO_COOKIE follows dup and fork.
struct Bucket {
  shm::Lock lock;
  uint32_t next;
  Record entries[64];
};
struct Registry { Bucket nodes[64], endpoints[64]; };
inline Registry* registry;
inline void init() { registry = shm::make<Registry>(); }

inline bool node_key(const char* file, int fd, bool follow, const struct stat* st, Key& key) {
  if (!file && fd < 0) return false;
  struct statx x{};
  constexpr unsigned int mask = STATX_TYPE | STATX_INO | STATX_BTIME;
  if (syscall(SYS_statx, fd >= 0 ? fd : AT_FDCWD, fd >= 0 ? "" : file,
              fd >= 0 ? AT_EMPTY_PATH : (follow ? 0 : AT_SYMLINK_NOFOLLOW), mask, &x) ||
      (x.stx_mask & mask) != mask || !S_ISSOCK(x.stx_mode) || !x.stx_ino) return false;
  const uint64_t dev = makedev(x.stx_dev_major, x.stx_dev_minor);
  if (st && (x.stx_ino != st->st_ino || dev != st->st_dev)) return false;
  key = {x.stx_ino, dev, x.stx_btime.tv_sec, x.stx_btime.tv_nsec};
  return true;
}
inline bool endpoint_key(int fd, Key& key) {
  uint64_t cookie = 0;
  socklen_t n = sizeof cookie;
  if (fd < 0 || getsockopt(fd, SOL_SOCKET, SO_COOKIE, &cookie, &n) || n != sizeof cookie || !cookie)
    return false;
  key = {cookie, 0, 0, 0};
  return true;
}
inline Bucket& bucket(const Key& key) {
  auto* pool = key.device ? registry->nodes : registry->endpoints;
  return pool[(key.node * 0x9e3779b97f4a7c15ULL) >> 58];
}
inline void put(const Key& key, uint32_t uid, uint32_t gid) {
  auto& b = bucket(key);
  shm::Hold lock(b.lock);
  for (auto& r : b.entries) {
    if (r.key == key) { r.uid = uid; r.gid = gid; return; }
  }
  b.entries[b.next++ % 64] = {key, uid, gid};
}
inline bool endpoint(int fd, uint32_t uid, uint32_t gid) {
  const uint32_t owner[] = {uid, gid};
  if (!fsetxattr(fd, kOwnerAttr, owner, sizeof owner, 0)) return true;
  Key key{};
  if (!registry || !endpoint_key(fd, key)) return false;
  put(key, uid, gid);
  return true;
}
inline bool set(const char* file, int fd, bool follow, const struct stat* original,
                uint32_t uid, uint32_t gid) {
  if (fd < 0 && (!file || path::in_share(file))) return false;
  // Pin the socket node before touching the attribute. A renamed node
  // retains its owner and an ordinary file substituted at the path is ignored.
  const int pin = fd >= 0 ? fd : open(file, O_PATH | O_CLOEXEC | (follow ? 0 : O_NOFOLLOW));
  if (pin < 0) return false;
  struct stat st{};
  bool saved = false;
  if (!fstat(pin, &st) && S_ISSOCK(st.st_mode) && !path::is_linux_dev(st.st_dev) &&
      (!original || (st.st_dev == original->st_dev && st.st_ino == original->st_ino))) {
    if (fd >= 0 && !(fcntl(fd, F_GETFL) & O_PATH)) {
      saved = endpoint(fd, uid, gid);
    } else {
      const uint32_t owner[] = {uid, gid};
      char link[48];
      snprintf(link, sizeof link, "/proc/self/fd/%d", pin);
      saved = !setxattr(link, kOwnerAttr, owner, sizeof owner, 0);
      Key key{};
      if (!saved && registry && node_key(nullptr, pin, true, &st, key)) {
        put(key, uid, gid);
        saved = true;
      }
    }
  }
  if (fd < 0) close(pin);
  return saved;
}
inline bool apply(struct stat& st, const char* file, int fd, bool follow) {
  Key key{};
  if (!registry || (!endpoint_key(fd, key) && !node_key(file, fd, follow, &st, key))) return false;
  auto& b = bucket(key);
  shm::Hold lock(b.lock);
  for (const auto& r : b.entries) {
    if (r.key == key) { st.st_uid = r.uid; st.st_gid = r.gid; return true; }
  }
  return false;
}
}  // namespace idroid::socket_owner
