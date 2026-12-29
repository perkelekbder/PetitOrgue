// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "petitorgue/LoadControl.h"
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#if defined(__APPLE__) || defined(__linux__)
#include <sys/mman.h>
#include <unistd.h>
#endif
#ifdef __APPLE__
#include <sys/sysctl.h>
#endif

namespace petitorgue::runtime {
// Loader/control lane only. Reserve a bounded share of RAM across all engines
// in this factory image; never fault or lock sample pages from the callback.
class SampleMemory {
  inline static std::atomic<std::size_t> reserved{0};
  void *base=nullptr;
  std::size_t pinned=0,claimed=0;
  const char *state="Unavailable";
public:
  SampleMemory()=default;
  SampleMemory(const SampleMemory &)=delete;
  SampleMemory &operator=(const SampleMemory &)=delete;
  ~SampleMemory(){release();}
  static std::size_t budget() noexcept {
#ifdef __APPLE__
    std::uint64_t physical=0;std::size_t size=sizeof(physical);
    if(sysctlbyname("hw.memsize",&physical,&size,nullptr,0) || size!=sizeof(physical))return 0;
    return std::size_t(physical/2);
#elif defined(__linux__)
    const long pages=sysconf(_SC_PHYS_PAGES),size=sysconf(_SC_PAGESIZE);
    return pages>0 && size>0 ? std::size_t(pages)*std::size_t(size)/2 : 0;
#else
    return 0;
#endif
  }
  static std::size_t reservedBytes() noexcept {return reserved.load(std::memory_order_relaxed);}
  std::size_t residentBytes() const noexcept {return pinned;}
  const char *status() const noexcept {return state;}
  void release() noexcept {
#if defined(__APPLE__) || defined(__linux__)
    if(pinned)munlock(base,pinned);
#endif
    if(claimed)reserved.fetch_sub(claimed,std::memory_order_relaxed);
    base=nullptr;pinned=claimed=0;state="Unavailable";
  }
  void prepare(const void *address,std::size_t bytes,LoadControl *control) {
    release();if(control)control->check();
    if(!address || !bytes){state="No pooled samples";return;}
#if defined(__APPLE__) || defined(__linux__)
    const auto normal=budget();if(!normal)return;
    // A background replacement may briefly overlap its predecessor. Credit
    // only that predecessor, with a hard ceiling of 75% of physical RAM.
    const auto credit=control ? std::min<std::uint64_t>(control->replacingResidentBytes,normal/2) : 0;
    const auto limit=normal+std::size_t(credit);
    auto used=reserved.load(std::memory_order_relaxed);
    do {
      if(used>limit || bytes>limit-used){state="Budget exceeded";return;}
    } while(!reserved.compare_exchange_weak(used,used+bytes,std::memory_order_relaxed));
    claimed=bytes;base=const_cast<void *>(address);
    try {
      // Pool extents and chunks are page aligned. Chunking keeps cancellation
      // responsive and lets a failed reservation roll back all partial locks.
      constexpr std::size_t chunk=16*1024*1024;
      while(pinned<bytes){
        if(control)control->check();
        const auto count=std::min(chunk,bytes-pinned);
        auto *start=static_cast<char *>(base)+pinned;
        if(mlock(start,count)){
          munlock(start,count);release();state="System limit";return;
        }
        pinned+=count;
      }
      if(control)control->check();
      state="Resident";
    } catch(...) {release();throw;}
#endif
  }
};
}
