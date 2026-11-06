// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "petitorgue/HostRenderer.h"
#include <cstdint>
namespace petitorgue::detail {
inline bool overlaps(const void *a,std::size_t an,const void *b,std::size_t bn) noexcept {
  if (!an || !bn) return false;
  const auto x=reinterpret_cast<std::uintptr_t>(a),y=reinterpret_cast<std::uintptr_t>(b);
  return x<=y ? y-x<an : x-y<bn;
}
inline HostStatus buffers(float *left,float *right,unsigned frames,unsigned maximum,
                          std::span<const HostEvent> events) noexcept {
  if (frames>maximum) return HostStatus::InvalidFrameCount;
  const std::size_t bytes=std::size_t(frames)*sizeof(float);
  if (frames && (!left || !right || overlaps(left,bytes,right,bytes) ||
      overlaps(left,bytes,events.data(),events.size_bytes()) || overlaps(right,bytes,events.data(),events.size_bytes())))
    return HostStatus::InvalidBuffers;
  return HostStatus::Ok;
}
}
