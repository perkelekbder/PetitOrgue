// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "petitorgue/HostRenderer.h"
#include <array>
#include <atomic>
#include <cstdint>

namespace petitorgue::au {
struct QueuedEvent { HostEvent event;std::uint64_t order=0,epoch=0; };
// Bounded multiple-producer, one-consumer queue. Per-slot release/acquire
// publishes payloads; a stalled producer can defer consumption to a later
// render, never expose a partly written event. Enqueue contention is bounded.
// Outstanding reservations include audio-owned deferred events, bounding the
// combined queue + pending storage. Lifecycle resetOffline requires quiescence.
template<std::size_t N> class EventQueue {
  static_assert(N && (N&(N-1))==0);
  struct Slot { std::atomic<std::uint64_t> sequence;QueuedEvent value; };
  std::array<Slot,N> slots_;
  std::atomic<std::uint64_t> head_{0};
  std::uint64_t tail_=0;
  std::atomic<unsigned> outstanding_{0};
public:
  EventQueue() {resetOffline();}
  void resetOffline() noexcept {
    head_.store(0);tail_=0;outstanding_.store(0);
    for(std::size_t i=0;i<N;++i)slots_[i].sequence.store(i);
  }
  bool push(QueuedEvent value) noexcept {
    unsigned used=outstanding_.load(std::memory_order_relaxed);
    bool reserved=false;
    for(unsigned attempt=0;attempt<32 && used<N;++attempt)
      if(outstanding_.compare_exchange_weak(used,used+1,std::memory_order_relaxed)) {reserved=true;break;}
    if(!reserved)return false;
    auto pos=head_.load(std::memory_order_relaxed);
    for(unsigned attempt=0;attempt<32;++attempt) {
      auto &slot=slots_[pos%N];
      const auto sequence=slot.sequence.load(std::memory_order_acquire);
      if(sequence==pos) {
        if(head_.compare_exchange_weak(pos,pos+1,std::memory_order_relaxed)) {
          value.order=pos;slot.value=value;
          slot.sequence.store(pos+1,std::memory_order_release);return true;
        }
      } else pos=head_.load(std::memory_order_relaxed);
    }
    outstanding_.fetch_sub(1,std::memory_order_relaxed);return false;
  }
  bool pop(QueuedEvent &value) noexcept {
    auto &slot=slots_[tail_%N];
    if(slot.sequence.load(std::memory_order_acquire)!=tail_+1)return false;
    value=slot.value;slot.sequence.store(tail_+N,std::memory_order_release);++tail_;return true;
  }
  void release(unsigned count) noexcept {outstanding_.fetch_sub(count,std::memory_order_relaxed);}
};
static_assert(std::atomic<std::uint64_t>::is_always_lock_free);
static_assert(std::atomic<unsigned>::is_always_lock_free);
}
