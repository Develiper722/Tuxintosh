// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
namespace idroid::pressure {
// On macOS .appex includes long-lived desktop providers. launchd immediately
// relaunches many daemons, so terminating them creates more work precisely
// when RAM is scarce. Keep pressure notices and cache reclamation on all
// platforms, but reserve mobile process shedding for mobile guests.
inline constexpr bool shed_processes(bool macos, long available_percent) {
  return !macos && available_percent < 12;
}
}  // namespace idroid::pressure
