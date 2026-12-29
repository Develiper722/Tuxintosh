// SPDX-License-Identifier: GPL-3.0-or-later
// Host only, no guest or firmware. From the project root:
// c++ -std=c++20 -O1 -pthread -Ikernel -Ikernel/arch/x86_64 -ffunction-sections -fdata-sections -Wl,--gc-sections tests/intel_memobj_maps_dev.cpp kernel/shm.cpp -o build/host/memobj-maps-dev
// timeout 10s build/host/memobj-maps-dev
#include "../kernel/ipc.cpp"
#include "../kernel/memobj.cpp"

#include <cassert>
#include <cstdio>
#include <cstring>
#include <sys/stat.h>

static char base_dir[] = "./maps-dev-test-XXXXXX";
static char shm_path[idroid::path::kMax];

namespace idroid {
uint32_t g_log_mask = 0;
void logf(const char*, ...) { abort(); }
[[noreturn]] void fatal(const char*, ...) { abort(); }
namespace iosurface { void port_gone(uint32_t) { abort(); } }
namespace gpu { void event_port_gone(uint64_t) { abort(); } }
namespace proc { int map_scan_pids(int32_t (&)[kMaxProcs], int32_t&) { return 0; } }
namespace path { const char* shm_dir() { return shm_path; } }
}  // namespace idroid

using namespace idroid;
static ipc::Ipc space;
static ipc::Entry names[ipc::kMaxNames];
static ipc::NameIndex reverse[ipc::kMaxPorts];
static memobj::Table table;
constexpr uint64_t kBytes = 65536;

static void check_pin_on_host_fs() {
  int id = -1;
  const int fd = memobj::new_backing(kBytes, &id, false);
  assert(fd >= 0 && id > 0);
  const char payload = 'Z';
  assert(pwrite(fd, &payload, 1, 0) == 1);

  void* mapped = mmap(nullptr, kBytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  assert(mapped != MAP_FAILED);
  struct stat st{};
  assert(fstat(fd, &st) == 0);
  assert(!memobj::snapshot::close_backing(fd));

  const auto addr = reinterpret_cast<uint64_t>(mapped);
  memobj::MapInfo mi{};
  assert(memobj::map_info(addr, &mi));
  assert(memobj::mapped_root(mi) == id);
  assert(mi.inode == st.st_ino);

  // First pin (populates Btrfs superblock cache when fstat st_dev != /proc/self/maps dev).
  {
    memobj::MappedRoot root;
    assert(root.pin(id, mi, addr, kBytes));
    assert(root.id == id && root.fd >= 0);
  }
  // Second pin (hits the fast path).
  {
    memobj::MappedRoot root;
    assert(root.pin(id, mi, addr, kBytes));
    assert(root.id == id && root.fd >= 0);
  }

  // Wrong device major or minor must always be rejected.
  {
    memobj::MapInfo bad = mi;
    bad.dev_major += 1;
    memobj::MappedRoot root;
    assert(!root.pin(id, bad, addr, kBytes));
  }
  {
    memobj::MapInfo bad = mi;
    bad.dev_minor ^= 1u;
    memobj::MappedRoot root;
    assert(!root.pin(id, bad, addr, kBytes));
  }
  // Wrong inode must always be rejected.
  {
    memobj::MapInfo bad = mi;
    bad.inode += 1;
    memobj::MappedRoot root;
    assert(!root.pin(id, bad, addr, kBytes));
  }

  // On Btrfs (where fstat st_dev != /proc/self/maps s_dev), a spoofed path from
  // another subvolume sharing the same superblock dev_minor and inode must fail.
  if (major(st.st_dev) != mi.dev_major || minor(st.st_dev) != mi.dev_minor) {
    memobj::MapInfo spoofed = mi;
    snprintf(spoofed.path, sizeof spoofed.path, "/other-subvol/.ikernel-shm/mem-%d", id);
    memobj::MappedRoot root;
    assert(!root.pin(id, spoofed, addr, kBytes));
    puts("Verified Btrfs subvolume st_dev != /proc/self/maps s_dev pin + spoof rejection");
  } else {
    puts("Verified direct st_dev == /proc/self/maps dev pin + mismatch rejection");
  }

  assert(munmap(mapped, kBytes) == 0);
  memobj::port_gone(id);
  {
    shm::Hold hold(table.lock);
    memobj::collect();
  }
  assert(!table.used);
}

int main() {
  assert(mkdtemp(base_dir));
  snprintf(shm_path, sizeof shm_path, "%s/.ikernel-shm", base_dir);
  assert(mkdir(shm_path, 0700) == 0);

  ipc::g = &space;
  ipc::g_names_all = names;
  ipc::g_rev_all = reverse;
  ipc::g_task = 0;
  space.task_hi = 1;
  space.port_hi = 1;
  space.tasks[0].used = true;
  memobj::g = &table;

  check_pin_on_host_fs();
  assert(!memobj::snapshot::nfiles);
  assert(rmdir(shm_path) == 0);
  assert(rmdir(base_dir) == 0);
  puts("PASS MappedRoot::pin maps device verification");
}
