// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <string>
#include <cstdint>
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
// Image panels retain ODF coordinates; control indices address the registration arrays.
struct ConsoleLayerInfo {
  unsigned kind=0,index=0; // 0 image, 1 switch, 2 stop, 3 coupler
  bool tiled=false; // Nonzero ODF tile offsets need additional renderer support.
  std::string name,offImage,onImage,offMask,onMask;
  int x=0,y=0,width=0,height=0,mouseX=0,mouseY=0,mouseWidth=0,mouseHeight=0,radius=-1;
};
struct ConsolePanelInfo {
  std::string name;
  unsigned width=0,height=0;
  std::vector<ConsoleLayerInfo> layers;
};
struct SampleMemoryInfo {
  std::uint64_t allocatedBytes=0,residentBytes=0;
  std::string status;
};
struct InstrumentInfo {
  std::vector<ConsolePanelInfo> panels;
  std::string name;
  std::uint64_t sampleMemoryBytes=0,residentSampleBytes=0;
  std::string sampleMemoryStatus; // Prepared RAM reservation result, not preset data.
  double tailSeconds=0; // Conservative prepared sample-release estimate.
  std::vector<ManualInfo> manuals;
  std::vector<SwitchInfo> switches;
  std::vector<StopInfo> stops;
  std::vector<CouplerInfo> couplers;
  std::vector<EnclosureInfo> enclosures;
};
}
