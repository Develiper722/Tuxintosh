// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "trap.h"

// Guest-owned local TCP endpoints exposed through Darwin libproc.
namespace idroid::guest_tcp {
void init();
void opened(int fd, bool listener = false);
void closing(int fd);
void duplicated(int from, int to);
void after_fork(int parent_slot);
uint32_t count(int pid);
trap::Sys query(int pid, int fd, uint64_t buf, uint64_t size);
}  // namespace idroid::guest_tcp
