// SPDX-License-Identifier: GPL-3.0-or-later

// Darwin System V semaphores. Keep keys, IDs, waiters and undo records private
// to this boot, including after guest fork/exec. No Linux SysV objects are used.
#include "sysv_sem.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <ctime>

#include "darwin.h"
#include "proc.h"
#include "shm.h"

namespace idroid::sysv_sem {
namespace {
using trap::Sys;
namespace d = darwin;
constexpr int kSets = 128, kValues = 64, kOps = 64, kMax = 32767;
constexpr int kCreate = 01000, kExcl = 02000, kNowait = 04000, kUndo = 010000;
constexpr int kTooBig = 7, kBadNumber = 27, kRemoved = 90;  // Darwin E2BIG, EFBIG, EIDRM
enum { kRmid, kSet, kStat, kGetNcnt, kGetPid, kGetVal, kGetAll, kGetZcnt, kSetVal, kSetAll };

// Darwin LP64 sys/ipc.h and sys/sem.h use four-byte packing for semid_ds.
#pragma pack(push, 4)
struct Status {
  uint32_t uid, gid, cuid, cgid;
  uint16_t mode, sequence;
  int32_t key, base;
  uint16_t count, reserved;
  int64_t operated;
  int32_t pad;
  int64_t changed;
  int32_t tail[5];
};
#pragma pack(pop)
static_assert(sizeof(Status) == 72 && offsetof(Status, changed) == 44);
struct Op { uint16_t index; int16_t delta, flags; };
static_assert(sizeof(Op) == 6);

struct Set {
  std::atomic<uint32_t> epoch;
  Status info;
  uint16_t values[kValues];
  int32_t last[kValues];
};
struct Undo {
  int32_t pid, id;
  int16_t adjustment[kValues];
};
struct Waiter {
  int32_t pid, id;
  uint16_t index;
  bool zero;
};
struct Table {
  shm::Lock lock;
  std::atomic<bool> used;
  Set sets[kSets];
  Undo undo[512];
  Waiter waiters[512];
};
Table* g;

Set* lookup(int32_t id) {
  unsigned slot = id & 0xffff;
  if (slot >= kSets || id < 0) return nullptr;
  Set& s = g->sets[slot];
  return s.info.count && s.info.sequence == (id >> 16) ? &s : nullptr;
}

bool owner(const Status& s) {
  uint32_t uid = proc::cred().euid;
  return !uid || uid == s.uid || uid == s.cuid;
}
bool allowed(const Status& s, int bits) {
  auto c = proc::cred();
  if (!c.euid) return true;
  int shift = owner(s) ? 6 : (c.egid == s.gid || c.egid == s.cgid) ? 3 : 0;
  return ((s.mode >> shift) & bits) == bits;
}

// Changing a value via semctl also cancels pending exit adjustments for it.
void clear_undo(int32_t id, int index) {
  for (auto& u : g->undo) {
    if (!u.pid || u.id != id) continue;
    if (index < 0) u.pid = 0;
    else {
      u.adjustment[index] = 0;
      if (std::all_of(u.adjustment, u.adjustment + kValues, [](int x) { return !x; })) u.pid = 0;
    }
  }
}

bool nonzero(const int* values, int count) {
  for (int i = 0; i < count; ++i) if (values[i]) return true;
  return false;
}

int record_undo(int32_t pid, int32_t id, int* adjustments, int count) {
  if (!nonzero(adjustments, count)) return 0;
  Undo* row = nullptr;
  for (auto& u : g->undo) {
    if (u.pid == pid && u.id == id) {
      row = &u;
      for (int i = 0; i < count; ++i) adjustments[i] += u.adjustment[i];
      break;
    }
    if (!u.pid && !row) row = &u;
  }
  if (!row) return d::ENOSPC_;
  for (int i = 0; i < count; ++i)
    if (adjustments[i] < -kMax || adjustments[i] > kMax) return d::ERANGE_;
  *row = {};
  if (nonzero(adjustments, count)) {
    row->id = id;
    std::copy_n(adjustments, count, row->adjustment);
    row->pid = pid;
  }
  return 0;
}
}  // namespace

void init() { g = shm::make<Table>(); }

// Called once from mark_exited, even for a signal death noticed by another
// process. Never take the process lock from within the semaphore lock.
void process_exit(int32_t pid) {
  if (!g || !g->used.load() || pid <= 0) return;
  shm::Hold hold(g->lock);
  for (auto& w : g->waiters) if (w.pid == pid) w.pid = 0;
  for (auto& u : g->undo) {
    if (u.pid != pid) continue;
    if (auto* s = lookup(u.id)) {
      for (int i = 0; i < s->info.count; ++i) {
        if (!u.adjustment[i]) continue;
        s->values[i] = std::clamp(s->values[i] + u.adjustment[i], 0, kMax);
        s->last[i] = pid;
      }
      s->info.operated = time(nullptr);
      shm::wake_all(&s->epoch);
    }
    u.pid = 0;
  }
}

trap::Sys get(const uint64_t* a) {
  int32_t key = a[0], count = a[1], flags = a[2];
  if (count < 0 || count > kValues) return Sys::fail(d::EINVAL_);
  shm::Hold hold(g->lock);
  int slot = -1;
  for (int i = 0; i < kSets; ++i) {
    const auto& info = g->sets[i].info;
    if (!info.count) {
      if (slot < 0) slot = i;
    } else if (key && info.key == key) {
      if ((flags & kCreate) && (flags & kExcl)) return Sys::fail(d::EEXIST_);
      if (!allowed(info, (flags >> 6) & 6)) return Sys::fail(d::EACCES_);
      if (count > info.count) return Sys::fail(d::EINVAL_);
      return Sys::ok((info.sequence << 16) | i);
    }
  }
  if (key && !(flags & kCreate)) return Sys::fail(d::ENOENT_);
  if (!count) return Sys::fail(d::EINVAL_);
  if (slot < 0) return Sys::fail(d::ENOSPC_);
  g->used.store(true);
  Set& s = g->sets[slot];
  uint16_t sequence = (s.info.sequence + 1) & 0x7fff;
  s.info = {};
  s.info.sequence = sequence;
  s.info.uid = s.info.cuid = proc::cred().euid;
  s.info.gid = s.info.cgid = proc::cred().egid;
  s.info.key = key;
  s.info.mode = flags & 0777;
  s.info.changed = time(nullptr);
  std::fill_n(s.values, count, 0);
  std::fill_n(s.last, count, 0);
  s.info.count = count;
  return Sys::ok((sequence << 16) | slot);
}

trap::Sys control(const uint64_t* a) {
  int32_t id = a[0], index = a[1], cmd = a[2];
  uint64_t arg = a[3];
  Status status{};
  uint16_t values[kValues];
  int count = 0;
  if (cmd == kSet && !trap::copy_in(&status, arg, sizeof status)) return Sys::fail(d::EFAULT_);
  if (cmd == kSetAll) {
    {
      shm::Hold hold(g->lock);
      Set* s = lookup(id);
      if (!s) return Sys::fail(d::EINVAL_);
      count = s->info.count;
    }
    if (!trap::copy_in(values, arg, count * sizeof(*values))) return Sys::fail(d::EFAULT_);
    for (int i = 0; i < count; ++i) if (values[i] > kMax) return Sys::fail(d::ERANGE_);
  }
  {
    shm::Hold hold(g->lock);
    Set* s = lookup(id);
    if (!s) return Sys::fail(d::EINVAL_);
    auto& info = s->info;
    if (cmd == kSetAll && count != info.count) return Sys::fail(d::EINVAL_);
    count = info.count;
    if (cmd == kRmid || cmd == kSet) {
      if (!owner(info)) return Sys::fail(d::EPERM_);
      if (cmd == kRmid) {
        clear_undo(id, -1);
        info.count = 0;
      } else {
        auto c = proc::cred();
        if (c.euid && ((status.uid != info.uid && status.uid != c.euid) ||
                       (status.gid != info.gid && status.gid != c.egid))) return Sys::fail(d::EPERM_);
        info.uid = status.uid;
        info.gid = status.gid;
        info.mode = status.mode & 0777;
        info.changed = time(nullptr);
      }
      shm::wake_all(&s->epoch);
      return Sys::ok();
    }
    if (!allowed(info, (cmd == kSetVal || cmd == kSetAll) ? 2 : 4)) return Sys::fail(d::EACCES_);
    if (cmd == kStat) status = info;
    else if (cmd == kGetAll) std::copy_n(s->values, count, values);
    else if (cmd == kSetVal || cmd == kSetAll) {
      if (cmd == kSetVal) {
        if (index < 0 || index >= count) return Sys::fail(d::EINVAL_);
        if (static_cast<uint32_t>(arg) > kMax) return Sys::fail(d::ERANGE_);
        s->values[index] = static_cast<uint16_t>(arg);
        s->last[index] = proc::self_pid();
      } else {
        index = -1;
        std::copy_n(values, count, s->values);
        std::fill_n(s->last, count, proc::self_pid());
      }
      clear_undo(id, index);
      info.changed = time(nullptr);
      shm::wake_all(&s->epoch);
      return Sys::ok();
    } else {
      if (index < 0 || index >= count) return Sys::fail(d::EINVAL_);
      if (cmd == kGetPid) return Sys::ok(s->last[index]);
      if (cmd == kGetVal) return Sys::ok(s->values[index]);
      if (cmd != kGetNcnt && cmd != kGetZcnt) return Sys::fail(d::EINVAL_);
      int n = 0;
      for (const auto& w : g->waiters)
        if (w.pid && w.id == id && w.index == index && w.zero == (cmd == kGetZcnt)) ++n;
      return Sys::ok(n);
    }
  }
  bool ok = cmd == kStat ? trap::copy_out(arg, &status, sizeof status)
                         : trap::copy_out(arg, values, count * sizeof(*values));
  return ok ? Sys::ok() : Sys::fail(d::EFAULT_);
}

trap::Sys operate(const uint64_t* a) {
  int32_t id = a[0], pid = proc::self_pid();
  uint64_t n = a[2];
  if (n > kOps) return Sys::fail(kTooBig);
  if (!n) return Sys::fail(d::EINVAL_);
  Op ops[kOps];
  if (!trap::copy_in(ops, a[1], n * sizeof(Op))) return Sys::fail(d::EFAULT_);
  int need = 0;
  for (size_t i = 0; i < n; ++i) need |= ops[i].delta ? 2 : 4;
  Waiter* waiter = nullptr;
  bool interrupted = false;
  for (;;) {
    Set* s;
    uint32_t epoch;
    {
      shm::Hold hold(g->lock);
      s = lookup(id);
      if (waiter) {
        if (waiter->pid != pid) return Sys::fail(d::EINTR_);
        waiter->pid = 0;
        if (!s) return Sys::fail(kRemoved);
        if (interrupted) return Sys::fail(d::EINTR_);
      }
      if (!s) return Sys::fail(d::EINVAL_);
      if (!allowed(s->info, need)) return Sys::fail(d::EACCES_);

      // Evaluate a whole transaction in order on a private copy. This also
      // handles multiple changes to the same element within a single call.
      int count = s->info.count;
      uint16_t values[kValues];
      int adjustments[kValues] = {};
      std::copy_n(s->values, count, values);
      size_t i = 0;
      for (; i < n; ++i) {
        const auto& op = ops[i];
        if (op.index >= count) return Sys::fail(kBadNumber);
        int next = values[op.index] + op.delta;
        if (next > kMax) return Sys::fail(d::ERANGE_);
        if (next < 0 || (!op.delta && next)) break;
        values[op.index] = next;
        if (op.flags & kUndo) adjustments[op.index] -= op.delta;
      }
      if (i == n) {
        int err = record_undo(pid, id, adjustments, count);
        if (err) return Sys::fail(err);
        std::copy_n(values, count, s->values);
        for (size_t j = 0; j < n; ++j) s->last[ops[j].index] = pid;
        s->info.operated = time(nullptr);
        if (need & 2) shm::wake_all(&s->epoch);
        return Sys::ok();
      }
      if (ops[i].flags & kNowait) return Sys::fail(d::EAGAIN_);
      if (!waiter) {
        for (auto& w : g->waiters) if (!w.pid) { waiter = &w; break; }
        if (!waiter) return Sys::fail(d::ENOSPC_);
      }
      *waiter = {pid, id, ops[i].index, !ops[i].delta};
      epoch = s->epoch.load();
    }
    // The epoch is never reset when the slot is reused. A remove and
    // recreate between dropping the lock and sleeping cannot lose a wake.
    shm::wait(&s->epoch, epoch, -1, &interrupted);
  }
}
}  // namespace idroid::sysv_sem
