// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "shm.h"
#include <cstdint>

namespace idroid::audit {
// The initial session and the sessions issued to XPC jobs can outlive
// individual processes via audit ports. Never recycle an ID based on a
// process exit. The one shared arena reserves virtual space at boot and
// commits only the buckets and pages actually used. No per-process copies.
struct Session {
  uint32_t previous;  // one-based index in the same bucket, zero is the end
  int32_t asid;
  int32_t auid;
  uint32_t mask_s, mask_f;
  uint8_t termid[24];
  uint64_t flags;
};

struct Table {
  static constexpr uint32_t kBuckets = 4096;
  static constexpr uint32_t kCapacity = 262144;
  shm::Lock lock;
  int32_t next_asid;
  uint32_t count;
  uint32_t heads[kBuckets];
  Session sessions[kCapacity];

  // Call only before the first fork, or while holding lock.
  Session* find(int32_t id) {
    for (uint32_t i = heads[uint32_t(id) % kBuckets]; i; i = sessions[i - 1].previous) {
      if (sessions[i - 1].asid == id) return sessions + i - 1;
    }
    return nullptr;
  }
  Session* get(int32_t id) {
    if (auto* known = find(id)) return known;
    if (count >= kCapacity) return nullptr;
    auto& head = heads[uint32_t(id) % kBuckets];
    auto& s = sessions[count++];
    s = {};
    s.previous = head;
    s.asid = id;
    s.auid = -1;
    std::atomic_thread_fence(std::memory_order_release);
    head = count;
    return &s;
  }
  Session* assign() {
    if (count >= kCapacity) return nullptr;
    // Explicit registrations can be ahead of the automatic allocator.
    while (find(next_asid)) ++next_asid;
    return get(next_asid++);
  }
  void init() {
    next_asid = 100001;
    get(100000)->flags = 1;  // AU_SESSION_FLAG_IS_INITIAL
  }
};
static_assert(sizeof(Table) <= 16 * 1024 * 1024);
static_assert(100001u + Table::kCapacity < INT32_MAX);
}  // namespace idroid::audit
