// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <vector>
namespace petitorgue {
// ODF switch order (index 0 = switch 1), then engine enclosure order.
struct Registration {
  std::vector<std::uint8_t> switches,expression;
  bool operator==(const Registration &) const = default;
};
struct RegistrationSnapshot {std::uint64_t generation=0;bool loaded=false;Registration values;};
}
