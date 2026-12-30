// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "Engine.h"
#include <array>
#include <cstdint>
#include <span>

namespace petitorgue {
enum class HostEventType { Note, Switch, Expression, AllNotesOff, Midi, Stop, Coupler };
enum class EventTiming { BlockQuantized, SampleAccurate };
struct HostEvent {
  unsigned frameOffset = 0; // In this host call: [0, frames), sorted ascending.
  HostEventType type = HostEventType::Note;
  // Note: manual/key/velocity; Switch: ODF number/0 or 1/0;
  // Expression: enclosure/value/0; Midi: status/data1/data2; Stop/Coupler: flat index/boolean/0.
  unsigned index = 0, value = 0, velocity = 0;
  // Zero follows the current instrument. Nonzero targets an InstrumentHost
  // publication; stale events are ignored before model-specific validation.
  // Standalone HostRenderer has generation zero and ignores all bound events.
  std::uint64_t generation = 0;
};
struct HostSettings {
  RenderSettings engine{48000, 64, -22, 4096};
  unsigned maxHostFrames = 8192;
  unsigned eventCapacity = 1024; // Quantized: pending across calls. Precise: per call.
  // MIDI channels are zero-based. -1 means disconnected. Routing is explicit.
  std::array<int,16> manualForChannel = disconnected();
  std::array<int,16> enclosureForChannel = disconnected();
  EventTiming timing = EventTiming::BlockQuantized; // Opt in to exact offsets/zero adapter buffering.
  static constexpr std::array<int,16> disconnected() {
    std::array<int,16> result{};
    result.fill(-1);
    return result;
  }
};
enum class HostStatus {
  Ok, NotLoaded, InvalidBuffers, InvalidFrameCount, InvalidEvents,
  EventCapacityExceeded, Faulted, StaleGeneration, UnsupportedOperation, SnapshotBusy
};

// Variable host buffers, with stable equal-offset ordering. BlockQuantized
// retains the original DSP, rounds events up and adds one engine block of
// buffering. SampleAccurate applies events before their exact sample with no
// adapter buffering, using a costlier one-frame DSP kernel. Neither mode is a
// general deadline guarantee. Reference mode is a quantized diagnostic only.
// Calls on one instance must be serialized. Load/unload run off the audio thread.
class HostRenderer {
public:
  HostRenderer();
  ~HostRenderer();
  HostRenderer(const HostRenderer &) = delete;
  HostRenderer &operator=(const HostRenderer &) = delete;
  // Strong replacement guarantee. No personal desktop settings are read.
  void load(const std::filesystem::path &, const HostSettings & = {},LoadControl * = nullptr);
  void unload() noexcept;
  bool loaded() const noexcept;
  HostStatus updateMidiRouting(unsigned channel,int manual,int enclosure) noexcept;
  unsigned latencyFrames() const noexcept;
  std::uint64_t processedFrames() const noexcept;
  unsigned activeSamplers() const noexcept;
  VoiceStatistics voiceStatistics() const noexcept; // Audio lane only.
  Registration registration() const; // Serialized caller; allocates.
  SampleMemoryInfo refreshSampleMemory(); // Control lane; may overlap process().
  InstrumentInfo instrumentInfo() const; // Prepared/control lane; allocates.
  void restoreRegistration(const Registration &); // Prepared/off-audio use.
  bool readRegistration(std::span<std::uint8_t>,std::span<std::uint8_t>,std::span<std::uint8_t> stops={},std::span<std::uint8_t> couplers={}) const noexcept;
  std::uint64_t registrationRevision() const noexcept;
  // Serialized audio-lane operation. Discards queued events/output, restarts
  // local frame position at zero (Q fresh buffered frames only in quantized mode). Faulted
  // states require reload; Reference mode returns UnsupportedOperation.
  HostStatus reset() noexcept;
  // Validation errors leave audio, timeline and queued events unchanged.
  // Empty calls accept empty events and may use null outputs. Other buffers
  // (including event storage) must be disjoint. On an engine exception the
  // entire output is silenced, Faulted latches, and a reload is required.
  HostStatus process(float *left, float *right, unsigned frames,
                     std::span<const HostEvent> events = {}) noexcept;
private:
  friend class InstrumentHost;
  void bindGeneration(std::uint64_t) noexcept; // Prepared, before publication.
  HostStatus validate(float *,float *,unsigned,std::span<const HostEvent>) const noexcept;
  struct State;
  std::unique_ptr<State> state_;
};
}
