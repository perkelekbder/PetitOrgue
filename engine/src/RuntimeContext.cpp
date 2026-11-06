// SPDX-License-Identifier: GPL-2.0-or-later
#include "RuntimeContext.h"
#include <atomic>
#include <stdexcept>
namespace petitorgue::runtime {
// Tasks use atomics inherited from the original graph. Verify they cannot
// silently use a library lock on this target.
static_assert(std::atomic<unsigned>::is_always_lock_free);
static_assert(std::atomic<std::uint64_t>::is_always_lock_free);
static_assert(std::atomic<float>::is_always_lock_free);
static_assert(std::atomic<void *>::is_always_lock_free);
pthread_key_t contextKey;
constinit std::atomic<bool> contextReady=false;
namespace {
struct Key {
  Key() {
    if (pthread_key_create(&contextKey,nullptr))
      throw std::runtime_error("Cannot reserve the engine execution context");
    contextReady.store(true,std::memory_order_release);
  }
};
}
void prepare() {
  // Constructed once before any engine scopes (including reference engines).
  // The key lives for the process lifetime; its slots hold no owned memory.
  static const Key key;
  (void)key;
}
}
