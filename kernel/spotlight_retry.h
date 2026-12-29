// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <ctime>

namespace tuxintosh::spotlight {
// On Tahoe x86, one load reads the same header twice. The panel can do
// ten full MIL compilations for *one* character. Allow normal startup and
// reuse, but let Spotlight take its own lexical fallback during a burst.
// No query text, model data, paths or per-user state is retained.
struct Burst {
  std::atomic<uint64_t> last{0};
  bool defer(uint64_t ms) {
    uint64_t prev = last.load(std::memory_order_relaxed);
    for (;;) {
      const uint64_t then = prev >> 3;
      const uint64_t now = ms < then ? then : ms;
      const unsigned count = now - then < 1200 ? static_cast<unsigned>(prev & 7) : 0;
      const uint64_t next = (now << 3) | (count >= 4 ? 4 : count + 1);
      if (last.compare_exchange_weak(prev, next, std::memory_order_relaxed))
        return count >= 4;
    }
  }
};
inline bool is_query_header(const char* path) {
  return !std::strcmp(path, "/System/Library/PrivateFrameworks/SpotlightResources.framework/Versions/A/Resources/"
                         "RequiredAssets_en.bundle/AssetData/qu/U2Head.mlmodelc/coremldata.bin");
}
inline bool defer_reload(const char* resolved) {
  if (!is_query_header(resolved)) return false;
  static const bool enabled = std::getenv("TUX_SPOTLIGHT_UNLIMITED_ML") == nullptr;
  if (!enabled) return false;
  static Burst burst;
  timespec now{};
  if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) return false;
  return burst.defer(static_cast<uint64_t>(now.tv_sec) * 1000 + now.tv_nsec / 1000000);
}
}  // namespace tuxintosh::spotlight
