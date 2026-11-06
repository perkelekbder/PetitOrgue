// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <atomic>
#include <cstdint>
#include <stdexcept>
namespace petitorgue {
struct LoadCancelled : std::runtime_error {LoadCancelled():std::runtime_error("Organ loading cancelled") {}};
// Control/loader threads only. Cancellation is cooperative between loading
// steps; an in-progress filesystem read/decoder is not forcibly interrupted.
struct LoadControl {
  std::atomic<bool> cancelled{false};
  std::atomic<std::uint64_t> completed{0},total{0};
  void check() const {if(cancelled.load(std::memory_order_relaxed))throw LoadCancelled();}
};
}
