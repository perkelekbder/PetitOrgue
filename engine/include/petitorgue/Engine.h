// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <span>
#include "Registration.h"
#include "InstrumentInfo.h"
#include "LoadControl.h"

namespace petitorgue {
struct VoiceStatistics {
  unsigned active=0,peak=0;
  std::uint64_t rejected=0;
};
enum class RenderMode { SingleOwner, Reference, SampleAccurate };
struct RenderSettings {
  unsigned sampleRate = 48000;
  unsigned blockFrames = 256;
  int gainDb = -22;
  unsigned voiceLimit = 4096;
  RenderMode mode = RenderMode::SingleOwner; // SampleAccurate requires blockFrames=1.
  unsigned randomSeed = 1; // 1..2147483646, per instrument in SingleOwner mode.
};

// First extraction boundary. All calls must be serialized by the caller.
// Loading can allocate. SingleOwner uses an exclusively owned, prepared graph;
// Reference retains upstream synchronization/RNG for comparison only.
// No wx types, device handles, or application objects cross this boundary.
class Engine {
public:
  Engine();
  ~Engine();
  Engine(const Engine &) = delete;
  Engine &operator=(const Engine &) = delete;
  void load(const std::filesystem::path &odf, const RenderSettings &settings = {},LoadControl * = nullptr);
  void unload() noexcept;
  bool loaded() const noexcept;
  std::string organName() const;
  // Control lane, serialized with load/unload and other control operations.
  // May overlap rendering: only immutable sample pages/residency are touched.
  SampleMemoryInfo refreshSampleMemory();
  InstrumentInfo instrumentInfo() const; // Serialized control lane; allocates.
  unsigned manualCount() const; // includes pedal slot 0 if present
  unsigned firstManual() const;
  unsigned switchCount() const;
  unsigned enclosureCount() const;
  unsigned stopCount() const;
  unsigned couplerCount() const;
  bool writableCoupler(unsigned index) const;
  void setCoupler(unsigned index,bool enabled);
  void setStop(unsigned zeroBasedIndex,bool enabled);
  Registration registration() const; // Serialized caller; allocates.
  bool readRegistration(std::span<std::uint8_t>,std::span<std::uint8_t>,std::span<std::uint8_t> stops={},std::span<std::uint8_t> couplers={}) const noexcept;
  // Serialized exclusive owner. Validate/apply to a prepared instance, clear
  // voices and restart enabled effects. Discard/reload on unexpected failure.
  void restoreRegistration(const Registration &);
  void note(unsigned manual, unsigned midiNote, unsigned velocity);
  void setSwitch(unsigned oneBasedOdfNumber, bool enabled);
  void setExpression(unsigned zeroBasedEnclosure, unsigned value);
  void allNotesOff();
  void allNotesOff(unsigned manual);
  // Serialized, exclusive-owner modes only. Clears transient playback while retaining
  // samples/registration/expression; restarts enabled effects and modulation.
  // Reseeds per-instance RNG. False on unloaded/Reference or unexpected fault;
  // an unexpected failure requires reload before further rendering.
  bool reset() noexcept;
  // Non-interleaved stereo; exactly settings.blockFrames each call for now.
  // Bad buffers/frame counts throw before touching the engine or output.
  void render(float *left, float *right, std::size_t frames);
  unsigned activeSamplers() const;
  VoiceStatistics voiceStatistics() const noexcept; // Serialized engine/audio lane.
private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
  Impl &requireLoaded() const;
};
}
