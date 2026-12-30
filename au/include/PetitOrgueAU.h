// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <AudioToolbox/AudioToolbox.h>
#include <cstdint>

namespace petitorgue::au {
inline constexpr AudioComponentDescription description{kAudioUnitType_MusicDevice,'PtOg','PtOr',kAudioComponentFlag_SandboxSafe,0};
inline constexpr UInt32 version=0x00000102;
// Prototype properties, global scope / element zero. Path is a CFStringRef
// containing an absolute ODF path; empty means unload. Get returns a retained
// CFString. Set runs on the single control/loader lane and can read samples.
inline constexpr AudioUnitPropertyID organPath=64000;
inline constexpr AudioUnitPropertyID midiRouting=64001;
inline constexpr AudioUnitPropertyID installedGeneration=64002;
inline constexpr AudioUnitPropertyID collectRetired=64003; // Set UInt32=1 on control lane.
inline constexpr AudioUnitPropertyID switchEvent=64004; // Set SwitchEvent (bounded enqueue).
// Read-only retained CFDictionary; control thread only. Describes the accepted
// prepared configuration, with separate configured/installed generation tokens.
// It does not load samples when uninitialized. Metadata is returned as a property dictionary.
inline constexpr AudioUnitPropertyID organMetadata=64005;
// Control-thread setter. Read ControlSession + ConfiguredGeneration from
// metadata, wait for installation, then submit. Stale queued events are no-ops.
inline constexpr AudioUnitPropertyID boundControlEvent=64006;
// Control-side async editor loading. Request is a CFDictionary with Path
// (absolute ODF or empty unload) and Token (unique nonempty ASCII string).
inline constexpr AudioUnitPropertyID asyncOrganRequest=64007;
inline constexpr AudioUnitPropertyID asyncLoadStatus=64008; // Retained CFDictionary.
inline constexpr AudioUnitPropertyID cancelAsyncLoad=64009; // Set CFStringRef Token.
inline constexpr AudioUnitPropertyID boundMidiRouting=64010;
// Pull-only, read-only retained CFDictionary. Control lane; no personal paths.
// Diagnostics are observational, excluded from presets and save notifications.
inline constexpr AudioUnitPropertyID playbackDiagnostics=64011;
// Global control-thread setter, one channel per command, bound to an installed organ.
struct BoundMidiRouting {
  std::uint64_t session,generation;
  UInt32 channel;
  std::int32_t manual,enclosure;
  UInt32 reserved=0;
};
static_assert(sizeof(BoundMidiRouting)==32);
inline constexpr UInt32 switchControl=0,expressionControl=1,stopControl=2,couplerControl=3;
struct BoundControlEvent {
  std::uint64_t session,generation;
  UInt32 offset,kind,index,value; // Switch index is one-based; expression and flat stop/coupler indices zero-based.
};
static_assert(sizeof(BoundControlEvent)==32);
struct Routing {
  std::int32_t manual[16]; // -1 disconnects; engine manual numbering.
  std::int32_t enclosure[16];
};
struct SwitchEvent { UInt32 offset,number,enabled; };
inline Routing defaultRouting() {
  Routing r;for(unsigned c=0;c<16;++c)r.manual[c]=r.enclosure[c]=-1;
  r.manual[0]=1;r.enclosure[0]=0;return r;
}
// A voice is one sounding sample, including each enabled rank and release tail.
// Reserve the pool during loading, rather than dropping ordinary organ chords.
// Fixed engine buffering; MIDI changes round up to this frame grid.
inline constexpr unsigned engineBlockFrames=64;
inline constexpr unsigned voiceLimit=4096,eventCapacity=1024,maximumFrames=8192;
}
