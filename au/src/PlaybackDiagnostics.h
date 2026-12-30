// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "OrganMetadata.h"
#include "petitorgue/Engine.h"
#include <atomic>

namespace petitorgue::au {
// Instance counters since initialization. All observations are approximate,
// independent atomics, not a transaction or a measurement of host xruns/CPU.
// Rendering publishes scalars only; dictionary construction is control-side.
struct PlaybackDiagnostics {
  std::atomic<std::uint64_t> slices{0},frames{0},enqueueRejected{0},renderErrors{0};
  std::atomic<std::uint64_t> voiceGeneration{0},voicesRejected{0};
  std::atomic<std::uint64_t> voiceSequence{0};
  std::atomic<unsigned> lastFrames{0},minimumFrames{0},maximumFrames{0},voices{0},peakVoices{0};
  std::atomic<OSStatus> lastFailure{noErr};
  void resetOffline() noexcept {
    for(auto *value:{&slices,&frames,&enqueueRejected,&renderErrors,&voiceGeneration,&voicesRejected,&voiceSequence})
      value->store(0,std::memory_order_relaxed);
    for(auto *value:{&lastFrames,&minimumFrames,&maximumFrames,&voices,&peakVoices})
      value->store(0,std::memory_order_relaxed);
    lastFailure.store(noErr,std::memory_order_relaxed);
  }
  void rendered(unsigned count,std::uint64_t generation,VoiceStatistics usage) noexcept {
    slices.fetch_add(1,std::memory_order_relaxed);frames.fetch_add(count,std::memory_order_relaxed);
    lastFrames.store(count,std::memory_order_relaxed);
    const auto low=minimumFrames.load(std::memory_order_relaxed),high=maximumFrames.load(std::memory_order_relaxed);
    if(!low || count<low)minimumFrames.store(count,std::memory_order_relaxed);
    if(count>high)maximumFrames.store(count,std::memory_order_relaxed);
    voiceSequence.fetch_add(1);
    voices.store(usage.active);peakVoices.store(usage.peak);
    voicesRejected.store(usage.rejected);voiceGeneration.store(generation);
    voiceSequence.fetch_add(1);
  }
  void failed(OSStatus error) noexcept {
    renderErrors.fetch_add(1,std::memory_order_relaxed);lastFailure.store(error,std::memory_order_relaxed);
  }
  state::Owned<CFMutableDictionaryRef> snapshot() const {
    auto result=metadata::dictionary();auto d=result.get();
    state::number(d,CFSTR("Version"),1);
    state::number(d,CFSTR("RenderedSlices"),slices.load(std::memory_order_relaxed));
    state::number(d,CFSTR("RenderedFrames"),frames.load(std::memory_order_relaxed));
    state::number(d,CFSTR("EventEnqueueRejections"),enqueueRejected.load(std::memory_order_relaxed));
    state::number(d,CFSTR("RenderErrors"),renderErrors.load(std::memory_order_relaxed));
    state::number(d,CFSTR("LastRenderFailure"),lastFailure.load(std::memory_order_relaxed));
    state::number(d,CFSTR("ObservedLastFrames"),lastFrames.load(std::memory_order_relaxed));
    state::number(d,CFSTR("ObservedMinimumFrames"),minimumFrames.load(std::memory_order_relaxed));
    state::number(d,CFSTR("ObservedMaximumFrames"),maximumFrames.load(std::memory_order_relaxed));
    const auto start=voiceSequence.load(),generation=voiceGeneration.load();
    state::number(d,CFSTR("ActiveVoices"),voices.load());
    state::number(d,CFSTR("PeakVoices"),peakVoices.load());
    state::number(d,CFSTR("VoiceAllocationRejections"),voicesRejected.load());
    metadata::text(d,CFSTR("VoiceGeneration"),std::to_string(generation));
    metadata::boolean(d,CFSTR("VoiceGenerationStable"),!(start&1) && start==voiceSequence.load());
    return result;
  }
};
static_assert(std::atomic<std::uint64_t>::is_always_lock_free);
static_assert(std::atomic<unsigned>::is_always_lock_free);
}
