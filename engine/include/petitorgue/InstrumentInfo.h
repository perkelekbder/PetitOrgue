// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <string>
#include <vector>

namespace petitorgue {
// Immutable descriptors copied from a prepared model on the control lane.
// Names are UTF-8 display text, not stable identifiers. No live values here.
struct ManualInfo {
  unsigned index,firstMidiNote,keyCount;
  std::string name;
};
struct SwitchInfo {
  unsigned number; // One-based ODF switch number.
  std::string name;
  bool readOnly;
  int associatedManual; // -1 means global.
};
struct StopInfo {
  unsigned index,manual,number; // Flat zero-based index; manual index; one-based manual stop.
  std::string name;
  bool readOnly;
};
struct CouplerInfo {
  unsigned index,manual,number; // Flat index, source manual, one-based ODF coupler number.
  std::string name;
  bool readOnly;
};
struct EnclosureInfo {
  unsigned index; // Zero-based engine expression index.
  std::string name;
  bool internal; // Synthesized engine enclosure, not declared in the ODF.
};
struct InstrumentInfo {
  std::string name;
  double tailSeconds=0; // Conservative prepared sample-release estimate.
  std::vector<ManualInfo> manuals;
  std::vector<SwitchInfo> switches;
  std::vector<StopInfo> stops;
  std::vector<CouplerInfo> couplers;
  std::vector<EnclosureInfo> enclosures;
};
}
