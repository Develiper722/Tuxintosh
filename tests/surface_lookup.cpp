// SPDX-License-Identifier: GPL-3.0-or-later
// Host-only validation. Build with -Ikernel -O2 -std=c++20 -ffunction-sections
// -fdata-sections -Wl,--gc-sections -pthread. No guest, driver or live buffers.
#include "iosurface.cpp"
#include <cassert>
#include <ctime>
#include <cstdio>

int main() {
  using namespace idroid::iosurface;
  static Table table{};
  g = &table;
  constexpr unsigned count = 512, loops = 300000;
  for (unsigned i = 0; i < count; ++i) {
    auto& s = table.s[i];
    s.used = true;
    s.id = i + 1;
    g_local.push_back({i + 1, (i + 1) * 4096u, 4096, 1, false, 0});
  }
  Local l{};
  auto start = std::clock();
  unsigned long long sum = 0;
  for (unsigned i = 0; i < loops; ++i) {
    unsigned id = count - i % 8;
    asm volatile("" ::: "memory");
    auto* found = find(id);
    assert(found == &table.s[id - 1]);
    bool mapped = local(id, &l);
    assert(mapped && l.addr == id * 4096u);
    sum += l.addr + found->id;
  }
  double cost = double(std::clock()-start)*1e9/CLOCKS_PER_SEC/loops;
  auto& last = table.s[count-1];
  last.dying = true;
  assert(!find(count));
  last.dying = false;
  last.used = false;
  assert(!find(count));
  last.used = true;
  last.id = count + kMaxSurfaces;
  assert(!find(count) && find(last.id) == &last);
  table.s[2].id = count;
  assert(find(count) == &table.s[2] && find(last.id) == &last);
  g_local.erase(g_local.begin());
  assert(!local(1, &l) && local(count, &l) && l.addr == count * 4096u);
  g_local.push_back({count + 512, 99, 8192, 1, false, 0});
  assert(local(count + 512, &l) && l.addr == 99);
  assert(local(count, &l) && l.addr == count * 4096u);
  g_local.clear();
  assert(!local(count, &l));
  std::printf("PASS %u surfaces, %u shared/local pairs, %.2f CPU ns/pair, sum=%llu, lifetime/reuse/collision/erase/clear\n",count,loops,cost,sum);
}
