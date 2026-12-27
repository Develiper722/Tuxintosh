// SPDX-License-Identifier: GPL-3.0-or-later
#include "guest_tcp.h"

#include <arpa/inet.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>

#include "darwin.h"
#include "proc.h"
#include "shm.h"

namespace idroid::guest_tcp {
namespace {
using trap::Sys;
namespace d = darwin;
// One bounded list per guest process slot. Only TCP sockets created by
// guest syscalls are published, never the host's or GPU's private sockets.
constexpr unsigned kLimit = 128;
struct Entry {
  uint64_t inode, cookie;
  int32_t fd;
  uint16_t local_port, remote_port;
  uint8_t family, listener;
  uint8_t local[16], remote[16];
};
struct Page {
  shm::Lock lock;
  int32_t owner;
  unsigned used;
  Entry entries[kLimit];
};
struct Index {
  std::atomic<uint64_t> next;
  Page pages[proc::kMaxProcs];
};
Index* table;
std::atomic<bool> active;

bool endpoint(const sockaddr_storage& a, uint8_t* addr, uint16_t& port, bool listen) {
  if (a.ss_family == AF_INET) {
    const auto& v = reinterpret_cast<const sockaddr_in&>(a);
    if ((ntohl(v.sin_addr.s_addr) >> 24) != 127 && !(listen && !v.sin_addr.s_addr)) return false;
    port = v.sin_port;
    memcpy(addr + 12, &v.sin_addr, 4);
  } else if (a.ss_family == AF_INET6) {
    const auto& v = reinterpret_cast<const sockaddr_in6&>(a);
    if (!IN6_IS_ADDR_LOOPBACK(&v.sin6_addr) && !(listen && IN6_IS_ADDR_UNSPECIFIED(&v.sin6_addr)) &&
        !(IN6_IS_ADDR_V4MAPPED(&v.sin6_addr) && v.sin6_addr.s6_addr[12] == 127)) return false;
    port = v.sin6_port;
    memcpy(addr, &v.sin6_addr, 16);
  } else return false;
  return port != 0;
}

// Confirm identity even after an implicit close-on-exec, an FD replacement,
// or a raced close. Never consult descriptors outside the guest registry.
bool matches(int host, const Entry& e) {
  struct stat st{};
  if (host == getpid()) {
    if (fstat(e.fd, &st)) return false;
  } else {
    char file[72];
    snprintf(file, sizeof file, "/proc/%d/fd/%d", host, e.fd);
    if (stat(file, &st)) return false;
  }
  return S_ISSOCK(st.st_mode) && st.st_ino == e.inode;
}
void put(Page& p, const Entry& e) {
  if (p.owner != proc::self_pid()) { p.used = 0; p.owner = proc::self_pid(); }
  for (unsigned i = 0; i < p.used; ++i)
    if (p.entries[i].fd == e.fd) {
      if (p.entries[i].inode != e.inode || p.entries[i].listener != e.listener) p.entries[i] = e;
      return;
    }
  if (p.used == kLimit) {
    for (unsigned i = p.used; i--;)
      if (!matches(getpid(), p.entries[i])) p.entries[i] = p.entries[--p.used];
  }
  if (p.used < kLimit) p.entries[p.used++] = e;
}

// macOS LP64 sys/proc_info.h. Offsets are measured from socket_fdinfo,
// including proc_fileinfo. No Linux inode, process ID or pointer escapes.
Sys describe(const Entry& e, uint64_t buf, uint64_t cap) {
  uint8_t b[792] = {};
  if (cap < sizeof b) return Sys::fail(d::ENOMEM_);
  auto word = [&](size_t off, uint32_t value) { memcpy(b + off, &value, 4); };
  word(0, 3);  // FREAD | FWRITE
  word(16, 2); // PROX_FDTYPE_SOCKET
  memcpy(b + 160, &e.cookie, 8);
  memcpy(b + 168, &e.cookie, 8);
  word(176, 1); word(180, 6); word(184, e.family);  // SOCK_STREAM, IPPROTO_TCP, address family
  if (e.listener) b[188] = 2; else b[192] = 2;      // SO_ACCEPTCONN or SOI_S_ISCONNECTED
  word(256, 2);  // SOCKINFO_TCP
  word(264, e.remote_port);
  word(268, e.local_port);
  b[288] = e.family == 2 ? 1 : 2;
  memcpy(b + 296, e.remote, 16);
  memcpy(b + 312, e.local, 16);
  word(344, e.listener ? 1 : 4);  // TSI_S_LISTEN or TSI_S_ESTABLISHED
  memcpy(b + 376, &e.cookie, 8);
  return trap::copy_out(buf, b, sizeof b) ? Sys::ok(sizeof b) : Sys::fail(d::EFAULT_);
}
}  // namespace

void init() { table = shm::make<Index>(); }
void opened(int fd, bool listener) {
  if (!table || fd < 0) return;
  sockaddr_storage local{}, remote{};
  socklen_t n = sizeof local;
  Entry e{};
  if (getsockname(fd, reinterpret_cast<sockaddr*>(&local), &n) ||
      !endpoint(local, e.local, e.local_port, listener)) return;
  int proto = 0;
  n = sizeof proto;
  if (getsockopt(fd, SOL_SOCKET, SO_PROTOCOL, &proto, &n) || proto != IPPROTO_TCP) return;
  if (!listener) {
    n = sizeof remote;
    if (getpeername(fd, reinterpret_cast<sockaddr*>(&remote), &n) ||
        local.ss_family != remote.ss_family || !endpoint(remote, e.remote, e.remote_port, false)) return;
  }
  struct stat st{};
  if (fstat(fd, &st) || !S_ISSOCK(st.st_mode)) return;
  e.inode = st.st_ino;
  e.fd = fd;
  e.family = local.ss_family == AF_INET ? 2 : 30;
  e.listener = listener;
  e.cookie = table->next.fetch_add(1, std::memory_order_relaxed) + 1;
  Page& p = table->pages[proc::self_slot()];
  shm::Hold h(p.lock);
  put(p, e);
  active.store(true, std::memory_order_release);
}

void closing(int fd) {
  if (!active.load(std::memory_order_acquire)) return;
  Page& p = table->pages[proc::self_slot()];
  shm::Hold h(p.lock);
  if (p.owner != proc::self_pid()) return;
  for (unsigned i = 0; i < p.used; ++i)
    if (p.entries[i].fd == fd) { p.entries[i] = p.entries[--p.used]; break; }
  if (!p.used) active.store(false, std::memory_order_release);
}
void duplicated(int from, int to) {
  if (from == to || !active.load(std::memory_order_acquire)) return;
  Page& p = table->pages[proc::self_slot()];
  shm::Hold h(p.lock);
  if (p.owner != proc::self_pid()) return;
  for (unsigned i = 0; i < p.used; ++i) {
    if (p.entries[i].fd != from) continue;
    Entry copy = p.entries[i];
    copy.fd = to;
    if (matches(getpid(), copy)) put(p, copy);
    break;
  }
}
void after_fork(int parent_slot) {
  if (!active.load(std::memory_order_acquire) || parent_slot == proc::self_slot()) return;
  auto& parent = table->pages[parent_slot];
  Entry list[kLimit];
  unsigned used;
  {
    shm::Hold h(parent.lock);
    used = parent.used;
    memcpy(list, parent.entries, used * sizeof(Entry));
  }
  auto& p = table->pages[proc::self_slot()];
  shm::Hold h(p.lock);
  p.owner = proc::self_pid();
  p.used = 0;
  for (unsigned i = 0; i < used; ++i) if (matches(getpid(), list[i])) put(p, list[i]);
  active.store(p.used != 0, std::memory_order_release);
}

uint32_t count(int pid) {
  proc::Info info;
  if (!proc::info_of_pid(pid, &info) || info.exited) return 0;
  const auto uid = proc::cred().euid;
  if (uid && info.cred.euid != uid) return 0;
  Page& p = table->pages[info.slot];
  shm::Hold h(p.lock);
  return p.owner == pid ? p.used : 0;
}
Sys query(int pid, int fd, uint64_t buf, uint64_t size) {
  proc::Info info;
  if (!proc::info_of_pid(pid, &info) || info.exited || info.host <= 0) return Sys::fail(d::ESRCH_);
  const auto uid = proc::cred().euid;
  if (uid && info.cred.euid != uid) return Sys::fail(d::EPERM_);
  struct Fd { int32_t number; uint32_t type; };
  static_assert(sizeof(Fd) == 8);
  Fd list[kLimit];
  unsigned used = 0;
  Entry hit{};
  {
    Page& p = table->pages[info.slot];
    shm::Hold h(p.lock);
    if (p.owner == pid) {
      for (unsigned i = 0; i < p.used; ++i) {
        const Entry& e = p.entries[i];
        if (fd >= 0 && fd != e.fd) continue;
        if (!matches(info.host, e)) continue;
        if (fd >= 0) { hit = e; break; }
        list[used++] = {e.fd, 2};
      }
    }
  }
  if (fd >= 0) return hit.cookie ? describe(hit, buf, size) : Sys::fail(d::EBADF_);
  if (!buf) return Sys::ok((used + 20) * sizeof(Fd));
  if (size < sizeof(Fd)) return Sys::fail(d::ENOMEM_);
  std::sort(list, list + used, [](const Fd& a, const Fd& b) { return a.number < b.number; });
  size_t copied = std::min<size_t>(used, size / sizeof(Fd)) * sizeof(Fd);
  return !copied || trap::copy_out(buf, list, copied) ? Sys::ok(copied) : Sys::fail(d::EFAULT_);
}
}  // namespace idroid::guest_tcp
