// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "PetitOrgueAU.h"
#include <array>
#include <atomic>
#include <mutex>
#include <thread>
#include <pthread.h>
#include <stdexcept>
#include <cassert>

namespace petitorgue::au {
// Stable slots: bit 0 enables a tuple, the remaining bits count render leases.
// Control-side removal disables new leases and drains old ones before returning.
// No allocation, mutex, waiting or reclamation occurs on the render lane.
class RenderNotifications {
  struct Slot {
    std::atomic<unsigned> state{0};
    AURenderCallback proc=nullptr;
    void *data=nullptr;
  };
  std::array<Slot,64> slots_{};
  std::atomic<unsigned> count_{0};
  std::mutex control_;
public:
  static constexpr unsigned capacity=64;
  class Frame {
    RenderNotifications &owner_;
    std::array<Slot *,capacity> held_{};
    unsigned count_=0;
    Frame *previous_;
    static inline pthread_key_t currentKey_;
    static Frame *current() noexcept {return static_cast<Frame *>(pthread_getspecific(currentKey_));}
    static void setCurrent(Frame *frame) noexcept {const auto result=pthread_setspecific(currentKey_,frame);assert(!result);(void)result;}
    struct Key {
      Key(){if(pthread_key_create(&currentKey_,nullptr))throw std::runtime_error("Cannot reserve render notification context");}
      ~Key(){pthread_key_delete(currentKey_);}
    };
  public:
    static void prepare() {static const Key key;(void)key;}
    static bool onRenderLane() noexcept {return current()!=nullptr;}
    static bool contains(const RenderNotifications &owner) noexcept {
      for(auto *p=current();p;p=p->previous_)if(&p->owner_==&owner)return true;
      return false;
    }
    explicit Frame(RenderNotifications &owner) noexcept:owner_(owner),previous_(current()) {
      if(owner.count_.load(std::memory_order_acquire))for(auto &slot:owner.slots_) {
        auto state=slot.state.load(std::memory_order_acquire);
        // One bounded attempt. A control-side disable wins a racing claim.
        if((state&1) && slot.state.compare_exchange_strong(state,state+2,std::memory_order_acq_rel))
          held_[count_++]=&slot;
      }
      setCurrent(this);
    }
    ~Frame() {
      setCurrent(previous_);
      for(unsigned n=0;n<count_;++n)held_[n]->state.fetch_sub(2,std::memory_order_release);
    }
    Frame(const Frame &)=delete;
    Frame &operator=(const Frame &)=delete;
    void notify(AudioUnitRenderActionFlags flags,const AudioTimeStamp *time,UInt32 bus,UInt32 frames,AudioBufferList *data) noexcept {
      if(!time || !data)return; // No valid callback arguments can be supplied.
      for(unsigned n=0;n<count_;++n) {
        auto &slot=*held_[n];
        if(!(slot.state.load(std::memory_order_acquire)&1))continue;
        try{(void)slot.proc(slot.data,&flags,time,bus,frames,data);}catch(...){}
      }
    }
  };
  RenderNotifications(){Frame::prepare();}
  OSStatus add(AURenderCallback proc,void *data) {
    if(!proc)return kAudio_ParamError;
    if(Frame::onRenderLane())return kAudioUnitErr_CannotDoInCurrentContext;
    std::lock_guard lock(control_);
    for(auto &slot:slots_)if((slot.state.load(std::memory_order_acquire)&1) && slot.proc==proc && slot.data==data)return noErr;
    for(auto &slot:slots_) {
      unsigned expected=0;
      if(!slot.state.compare_exchange_strong(expected,2,std::memory_order_acq_rel))continue;
      slot.proc=proc;slot.data=data;
      slot.state.store(1,std::memory_order_release);
      count_.fetch_add(1,std::memory_order_release);return noErr;
    }
    return kAudioUnitErr_CannotDoInCurrentContext;
  }
  OSStatus remove(AURenderCallback proc,void *data) {
    if(!proc)return kAudio_ParamError;
    // Registry mutations belong on a control lane. Never enter a control lock
    // or wait for this callback's own lease from inside a render notification.
    if(Frame::onRenderLane())return kAudioUnitErr_CannotDoInCurrentContext;
    std::lock_guard lock(control_);
    for(auto &slot:slots_)if((slot.state.load(std::memory_order_acquire)&1) && slot.proc==proc && slot.data==data) {
      slot.state.fetch_and(~1u,std::memory_order_acq_rel);
      while(slot.state.load(std::memory_order_acquire))std::this_thread::yield();
      count_.fetch_sub(1,std::memory_order_release);break;
    }
    return noErr;
  }
};
static_assert(std::atomic<unsigned>::is_always_lock_free);
}
