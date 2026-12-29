// SPDX-License-Identifier: GPL-3.0-or-later
// Standalone host test. Compile with c++ -std=c++20 -Ikernel tests/desktop_pressure.cpp
#include "audit_table.h"
#include "desktop_pressure.h"
#include <sys/mman.h>
#include <unistd.h>
#include <cassert>
#include <cstdio>
#include <new>
#include <vector>

int main() {
  using namespace idroid;
  for (int i=0;i<=100;i++) {
    assert(!pressure::shed_processes(true,i));
    assert(pressure::shed_processes(false,i)==(i<12));
  }
  using A = audit::Table;
  void *raw=mmap(nullptr,sizeof(A),PROT_READ|PROT_WRITE,MAP_SHARED|MAP_ANONYMOUS,-1,0);
  assert(raw!=MAP_FAILED);
  A* t=new(raw) A;
  t->init();
  assert(t->get(100000)->flags==1 && t->count==1);
  size_t page=sysconf(_SC_PAGESIZE);
  std::vector<unsigned char> pages((sizeof(A)+page-1)/page);
  assert(!mincore(raw,sizeof(A),pages.data()));
  size_t resident=0;
  for(auto v:pages)resident+= v&1;
  assert(resident<8);
  auto* existing=t->get(100002);
  existing->mask_s=91;
  assert(t->assign()->asid==100001);
  assert(t->assign()->asid==100003);
  assert(t->find(100002)==existing && existing->mask_s==91);
  while (t->count<A::kCapacity) {
    auto* a=t->assign();assert(a && !a->flags && a->auid==-1);
    a->mask_s=t->count;
  }
  assert(!t->assign() && t->get(100002)==existing && existing->mask_s==91);
  for(unsigned i=5;i<=A::kCapacity;++i)assert(t->find(99999+i)->mask_s==i);
  printf("PASS all 101 pressure levels, %u unique records, explicit IDs, collisions, exhausted bound, still readable. Cold pages %zu of %zu.\n", A::kCapacity,resident,pages.size());
  munmap(raw,sizeof(A));
}
