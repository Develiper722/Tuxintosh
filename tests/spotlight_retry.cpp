// SPDX-License-Identifier: GPL-3.0-or-later
// c++ -std=c++17 -pthread tests/spotlight_retry.cpp -o /tmp/test-spotlight
#include "../kernel/spotlight_retry.h"
#include <cstdio>
#include <thread>
#include <cassert>
#include <vector>

using namespace tuxintosh::spotlight;
int main() {
  Burst burst;
  for (int i = 0; i < 4; i++) assert(!burst.defer(i));
  assert(burst.defer(4));
  assert(burst.defer(1199));
  assert(burst.defer(1198)); // a delayed worker cannot rewind the clock
  assert(!burst.defer(2399));
  assert(!burst.defer(5000));
  Burst together;
  std::atomic<int> passed{0};
  std::vector<std::thread> workers;
  for (int i = 0; i < 8; i++) workers.emplace_back([&] {
    for (int j = 0; j < 500; j++) if (!together.defer(1001)) ++passed;
  });
  for (auto& w : workers) w.join();
  assert(passed.load() == 4);
  const char* hdr = "/System/Library/PrivateFrameworks/SpotlightResources.framework/Versions/A/Resources/"
                    "RequiredAssets_en.bundle/AssetData/qu/U2Head.mlmodelc/coremldata.bin";
  assert(is_query_header(hdr));
  assert(!is_query_header("/Users/test/U2Head.mlmodelc/coremldata.bin"));
  for (int i = 0; i < 10; ++i) {
    assert(!defer_reload("/System/Library/PrivateFrameworks/other/model.mil"));
    bool skip = defer_reload(hdr);
    assert(skip == (std::getenv("TUX_SPOTLIGHT_UNLIMITED_ML") == nullptr && i >= 4));
  }
  puts("PASS concurrent opens, quiet interval, exact resource scope and opt-out");
}
