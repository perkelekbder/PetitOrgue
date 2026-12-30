// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <cstddef>
#include <cstdlib>
#include <cassert>
#include <pthread.h>
#include <atomic>

// Private, synchronous call context. No ownership or services are shared
// between instances. Scope also covers model events and loading, since sample
// selection can happen before entering the audio graph.
namespace petitorgue::runtime {
struct Context {
  std::uint32_t randomState=1;
  bool transportReset=false,precise=false;
  // Recorded only while the loader grows this instance's immutable sample pool.
  const void *samplePool=nullptr;
  std::size_t samplePoolBytes=0;
  // Exclusive engine lane only; sampled after rendering, never read by UI.
  std::uint64_t rejectedVoices=0;
  unsigned peakVoices=0;
};
class ResetScope {
  Context &context;
  bool previous;
public:
  explicit ResetScope(Context &c) noexcept : context(c),previous(c.transportReset) { c.transportReset=true; }
  ~ResetScope() { context.transportReset=previous; }
  ResetScope(const ResetScope &)=delete;
  ResetScope &operator=(const ResetScope &)=delete;
};
// C++ dynamic TLS may allocate on a fresh host thread. Reserve a pthread key
// during preparation instead; the measured callback only reads/writes a slot.
extern pthread_key_t contextKey;
extern std::atomic<bool> contextReady;
void prepare(); // Off the audio thread; may throw if no key is available.
inline Context *current() noexcept {
  return contextReady.load(std::memory_order_acquire) ? static_cast<Context *>(pthread_getspecific(contextKey)) : nullptr;
}
class Scope {
  Context *previous;
public:
  explicit Scope(Context *context) noexcept : previous(current()) {
    const int result=pthread_setspecific(contextKey,context);assert(!result);(void)result;
  }
  ~Scope() { const int result=pthread_setspecific(contextKey,previous);assert(!result);(void)result; }
  Scope(const Scope &)=delete;
  Scope &operator=(const Scope &)=delete;
};
inline bool singleOwner() noexcept { return current()!=nullptr; }
inline bool sampleAccurate() noexcept { const auto *c=current();return c && c->precise; }
inline int random() noexcept {
  auto *context=current();
  if (!context) return std::rand(); // Reference/DSP tests retain upstream behavior.
  // Park-Miller sequence: seed 1 matches the pinned macOS reference's rand().
  // Unlike libc rand, this state belongs to the prepared instrument.
  context->randomState=std::uint64_t(context->randomState)*16807u%2147483647u;
  return int(context->randomState);
}
}
