// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "HostRenderer.h"
#include <atomic>
#include <optional>

namespace petitorgue {
enum class PublishStatus { Queued, Busy, Empty, IncompatibleFormat, GenerationExhausted };
struct PublishResult {
  PublishStatus status;
  std::uint64_t generation=0;
};

// One serialized control/loader lane and one serialized audio lane may run
// concurrently. No internal worker is created. Destroy only after both lanes
// are stopped, on a non-audio thread. Concurrent process() calls are forbidden.
class InstrumentHost {
  struct Slot;
public:
  class Prepared {
  public:
    Prepared() noexcept;
    ~Prepared(); // Control lane only: may free an entire loaded instrument.
    Prepared(Prepared &&) noexcept;
    Prepared &operator=(Prepared &&) noexcept;
    Prepared(const Prepared &)=delete;
    Prepared &operator=(const Prepared &)=delete;
    explicit operator bool() const noexcept;
    std::optional<Registration> registration() const; // Control lane, before publish.
    std::optional<InstrumentInfo> instrumentInfo() const; // Control lane, before publish.
  private:
    friend class InstrumentHost;
    explicit Prepared(std::unique_ptr<Slot>) noexcept;
    std::unique_ptr<Slot> slot_;
  };
  class Retired {
  public:
    Retired() noexcept;
    ~Retired(); // Non-audio destruction; independent after control-lane take.
    Retired(Retired &&) noexcept;
    Retired &operator=(Retired &&) noexcept;
    explicit operator bool() const noexcept;
  private:
    friend class InstrumentHost;
    std::unique_ptr<Slot> slot_;
  };

  explicit InstrumentHost(const HostSettings &format = {});
  ~InstrumentHost();
  InstrumentHost(const InstrumentHost &)=delete;
  InstrumentHost &operator=(const InstrumentHost &)=delete;

  // Control lane. Preparation never touches the active/pending instrument.
  Prepared prepare(const std::filesystem::path &) const;
  Prepared prepare(const std::filesystem::path &,const HostSettings &,const Registration * = nullptr,LoadControl * = nullptr) const;
  Prepared prepareUnload() const;
  // Ownership transfers only on Queued; failed publication leaves the handle
  // intact. One pending command; caller chooses retry, cancellation or discard.
  PublishResult tryPublish(Prepared &) noexcept;
  bool cancelPending() noexcept; // false if absent/already claimed by audio.
  bool collectRetired() noexcept; // Deletes at most one old slot on control lane.
  Retired takeRetired() noexcept; // Control lane; destroy detached ownership off audio.

  // Safe atomic observations from either lane. An unload has a generation too.
  std::uint64_t installedGeneration() const noexcept;
  // Control lane, with validated destinations. Applied on the next audio block.
  HostStatus updateMidiRouting(std::uint64_t generation,unsigned channel,int manual,int enclosure) noexcept;
  // Control lane, serialized with collection/destruction. The published view
  // keeps its slot alive while a residency retry overlaps audio processing.
  HostStatus refreshSampleMemory(std::uint64_t generation,SampleMemoryInfo &);
  bool hasPending() const noexcept;
  unsigned latencyFrames() const noexcept;
  VoiceStatistics voiceStatistics() const noexcept; // Audio lane, serialized with process().
  // Control lane only, serialized with collection/destruction. Coherent last
  // successful callback state; bounded retry may return SnapshotBusy.
  // StaleGeneration means a different slot is installed.
  HostStatus registrationSnapshot(std::uint64_t expectedGeneration,RegistrationSnapshot &) const;
  // Audio lane only, serialized with process(). Does not adopt/cancel pending
  // replacements or change generation. Zero targets the current active slot.
  HostStatus reset(std::uint64_t expectedGeneration = 0) noexcept;

  // Audio lane. Adopt at the start of a nonempty valid request, unless the
  // retirement slot is full; then render the current instrument. Validate the
  // adopting call against the NEW organ before changing ownership. Failed
  // validation changes no audio/state. Empty calls never adopt. An empty or
  // unloaded host writes silence and returns NotLoaded for valid buffers.
  // Adoption is a hard switch: old buffered events/tails are discarded off
  // thread. The new organ starts a fresh local timeline with its timing mode's
  // fixed latency (Q buffered frames in quantized mode, zero in precise mode).
  // expectedGeneration=0 follows whichever instrument is installed (e.g. live
  // MIDI). Nonzero binds the entire call to that generation; a mismatch returns
  // StaleGeneration without adoption/output changes, so stale UI controls cannot
  // accidentally change a newly installed organ. Rebuild/resubmit such calls.
  HostStatus process(float *left,float *right,unsigned frames,
                     std::span<const HostEvent> events = {},
                     std::uint64_t expectedGeneration = 0) noexcept;
private:
  enum class Phase : unsigned { Empty, Ready, Claimed };
  const HostSettings format_;
  // pending_ is protected by the release/acquire Phase protocol. Only the
  // successful claimant may access it once Ready is published.
  Slot *pending_=nullptr;
  std::atomic<Phase> phase_{Phase::Empty};
  Slot *active_=nullptr; // Audio-owned; destructor may access after quiescence.
  std::atomic<Slot *> registrationView_{nullptr}; // Published before retirement.
  std::atomic<Slot *> retired_{nullptr};
  std::atomic<std::uint64_t> installed_{0};
  std::uint64_t nextGeneration_=1; // Control-owned; 0 means exhausted.
  bool compatible(const HostSettings &) const noexcept;
};
}
