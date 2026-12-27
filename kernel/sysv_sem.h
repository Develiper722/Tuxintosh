// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "trap.h"

namespace idroid::sysv_sem {
void init();
void process_exit(int32_t pid);
trap::Sys get(const uint64_t* args);
trap::Sys control(const uint64_t* args);
trap::Sys operate(const uint64_t* args);
}  // namespace idroid::sysv_sem
