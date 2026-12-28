// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <vector>
namespace petitorgue {
// ODF switch order, engine enclosure order, then flattened stop and coupler order by manual.
struct Registration {
  std::vector<std::uint8_t> switches,expression,stops,couplers;
  bool hasCouplers=false; // Legacy presets use the organ defaults.
  bool hasStops=false; // False only for legacy presets without stop state.
  bool operator==(const Registration &) const = default;
};
struct RegistrationSnapshot {std::uint64_t generation=0;bool loaded=false;Registration values;};
}
