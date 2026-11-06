// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>
namespace petitorgue::au {
inline bool overlaps(const void *a,std::size_t aBytes,const void *b,std::size_t bBytes) noexcept {
  if(!aBytes || !bBytes)return false;
  const auto x=reinterpret_cast<std::uintptr_t>(a),y=reinterpret_cast<std::uintptr_t>(b);
  return x>y ? x-y<bBytes : y-x<aBytes;
}
}
