// SPDX-License-Identifier: GPL-2.0-or-later
#include "petitorgue/InstrumentHost.h"
#include "HostValidation.h"
#include <algorithm>
#include <stdexcept>

namespace petitorgue {
struct InstrumentHost::Slot {
  HostSettings settings;
  HostRenderer renderer;
  std::uint64_t generation=0;
  Registration scratch;
  std::array<bool,128> validManuals{};
  unsigned enclosureCount=0;
  std::array<std::atomic<std::uint64_t>,16> midiRouting;
  std::unique_ptr<std::atomic<std::uint8_t>[]> switches,expression,stops,couplers;
  std::atomic<std::uint64_t> sequence{0};
  std::atomic<bool> faulted{false};
  std::uint64_t revision=0;
  explicit Slot(const HostSettings &s) : settings(s) {
    for(unsigned c=0;c<16;++c)
      midiRouting[c].store((std::uint64_t(s.manualForChannel[c]+1)<<32)|std::uint32_t(s.enclosureForChannel[c]+1));
  }
  void initializeRegistration() {
    if(!renderer.loaded())return;
    const auto info=renderer.instrumentInfo();
    for(const auto &manual:info.manuals)if(manual.index<validManuals.size())validManuals[manual.index]=true;
    enclosureCount=info.enclosures.size();
    scratch=renderer.registration();
    switches=std::make_unique<std::atomic<std::uint8_t>[]>(scratch.switches.size());
    couplers=std::make_unique<std::atomic<std::uint8_t>[]>(scratch.couplers.size());
    stops=std::make_unique<std::atomic<std::uint8_t>[]>(scratch.stops.size());
    expression=std::make_unique<std::atomic<std::uint8_t>[]>(scratch.expression.size());
    publishRegistration();
  }
  void publishRegistration() noexcept {
    const auto current=renderer.registrationRevision();if(current==revision)return;
    if(!renderer.readRegistration(scratch.switches,scratch.expression,scratch.stops,scratch.couplers)){faulted.store(true);return;}
    // All snapshot atomics are sequentially consistent: a reader accepting
    // equal even sequence values cannot mix fields from different writes.
    sequence.fetch_add(1);
    for(unsigned n=0;n<scratch.switches.size();++n)switches[n].store(scratch.switches[n]);
    for(unsigned n=0;n<scratch.couplers.size();++n)couplers[n].store(scratch.couplers[n]);
    for(unsigned n=0;n<scratch.stops.size();++n)stops[n].store(scratch.stops[n]);
    for(unsigned n=0;n<scratch.expression.size();++n)expression[n].store(scratch.expression[n]);
    sequence.fetch_add(1);revision=current;
  }
};
static_assert(std::atomic<std::uint8_t>::is_always_lock_free);
InstrumentHost::Prepared::Prepared() noexcept = default;
InstrumentHost::Prepared::Prepared(std::unique_ptr<Slot> slot) noexcept : slot_(std::move(slot)) {}
InstrumentHost::Prepared::~Prepared() = default;
InstrumentHost::Retired::Retired() noexcept = default;
InstrumentHost::Retired::~Retired() = default;
InstrumentHost::Retired::Retired(Retired &&) noexcept = default;
InstrumentHost::Retired &InstrumentHost::Retired::operator=(Retired &&) noexcept = default;
InstrumentHost::Retired::operator bool() const noexcept {return bool(slot_);}
InstrumentHost::Prepared::Prepared(Prepared &&) noexcept = default;
InstrumentHost::Prepared &InstrumentHost::Prepared::operator=(Prepared &&) noexcept = default;
InstrumentHost::Prepared::operator bool() const noexcept { return bool(slot_); }
std::optional<Registration> InstrumentHost::Prepared::registration() const {
  if(!slot_)throw std::logic_error("Empty preparation");
  return slot_->renderer.loaded() ? std::optional(slot_->renderer.registration()) : std::nullopt;
}
std::optional<InstrumentInfo> InstrumentHost::Prepared::instrumentInfo() const {
  if(!slot_)throw std::logic_error("Empty preparation");
  return slot_->renderer.loaded() ? std::optional(slot_->renderer.instrumentInfo()) : std::nullopt;
}

InstrumentHost::InstrumentHost(const HostSettings &s) : format_(s) {
  static_assert(std::atomic<Slot *>::is_always_lock_free);
  static_assert(std::atomic<Phase>::is_always_lock_free);
  static_assert(std::atomic<std::uint64_t>::is_always_lock_free);
  if (s.engine.mode!=RenderMode::SingleOwner || s.engine.sampleRate<1000 || s.engine.sampleRate>192000 ||
      !s.engine.blockFrames || s.engine.blockFrames>2048 || !s.maxHostFrames || s.maxHostFrames>1048576 ||
      !s.eventCapacity || s.eventCapacity>65536 ||
      (s.timing!=EventTiming::BlockQuantized && s.timing!=EventTiming::SampleAccurate))
    throw std::invalid_argument("Unsupported instrument host format");
}
InstrumentHost::~InstrumentHost() {
  // Both lanes must have stopped. No audio-thread ownership is reclaimed while
  // processing can still hold a pointer into one of these slots.
  delete pending_;
  delete retired_.load(std::memory_order_relaxed);
  delete active_;
}
bool InstrumentHost::compatible(const HostSettings &s) const noexcept {
  return s.engine.mode==RenderMode::SingleOwner && s.engine.sampleRate==format_.engine.sampleRate &&
    s.engine.blockFrames==format_.engine.blockFrames && s.maxHostFrames==format_.maxHostFrames &&
    s.eventCapacity==format_.eventCapacity && s.timing==format_.timing;
}
InstrumentHost::Prepared InstrumentHost::prepare(const std::filesystem::path &path) const {
  return prepare(path,format_);
}
InstrumentHost::Prepared InstrumentHost::prepare(const std::filesystem::path &path,const HostSettings &s,const Registration *registration,LoadControl *control) const {
  if (!compatible(s)) throw std::invalid_argument("Replacement requires host format renegotiation");
  auto slot=std::make_unique<Slot>(s);
  slot->renderer.load(path,s,control);
  if(registration)slot->renderer.restoreRegistration(*registration);
  slot->initializeRegistration();
  return Prepared(std::move(slot));
}
InstrumentHost::Prepared InstrumentHost::prepareUnload() const {
  return Prepared(std::make_unique<Slot>(format_));
}
PublishResult InstrumentHost::tryPublish(Prepared &prepared) noexcept {
  if (!prepared.slot_) return {PublishStatus::Empty};
  if (!compatible(prepared.slot_->settings)) return {PublishStatus::IncompatibleFormat};
  if (!nextGeneration_) return {PublishStatus::GenerationExhausted};
  if (phase_.load(std::memory_order_acquire)!=Phase::Empty) return {PublishStatus::Busy};
  const auto generation=nextGeneration_++;
  prepared.slot_->generation=generation;
  prepared.slot_->renderer.bindGeneration(generation);
  pending_=prepared.slot_.release();
  phase_.store(Phase::Ready,std::memory_order_release);
  return {PublishStatus::Queued,generation};
}
bool InstrumentHost::cancelPending() noexcept {
  auto expected=Phase::Ready;
  if (!phase_.compare_exchange_strong(expected,Phase::Claimed,std::memory_order_acq_rel)) return false;
  auto *cancelled=pending_;
  pending_=nullptr;
  phase_.store(Phase::Empty,std::memory_order_release);
  delete cancelled;
  return true;
}
bool InstrumentHost::collectRetired() noexcept {
  auto old=takeRetired();return bool(old);
}
InstrumentHost::Retired InstrumentHost::takeRetired() noexcept {
  Retired result;result.slot_.reset(retired_.exchange(nullptr,std::memory_order_acq_rel));return result;
}
std::uint64_t InstrumentHost::installedGeneration() const noexcept { return installed_.load(std::memory_order_acquire); }
HostStatus InstrumentHost::refreshSampleMemory(std::uint64_t generation,SampleMemoryInfo &info) {
  auto *slot=registrationView_.load(std::memory_order_acquire);
  if(!slot || !generation || slot->generation!=generation)return HostStatus::StaleGeneration;
  if(!slot->renderer.loaded())return HostStatus::NotLoaded;
  info=slot->renderer.refreshSampleMemory();
  return HostStatus::Ok;
}
bool InstrumentHost::hasPending() const noexcept { return phase_.load(std::memory_order_acquire)!=Phase::Empty; }
unsigned InstrumentHost::latencyFrames() const noexcept { return format_.timing==EventTiming::SampleAccurate ? 0 : format_.engine.blockFrames; }
HostStatus InstrumentHost::updateMidiRouting(std::uint64_t generation,unsigned channel,int manual,int enclosure) noexcept {
  auto *slot=registrationView_.load(std::memory_order_acquire);
  if(!slot || !generation || slot->generation!=generation)return HostStatus::StaleGeneration;
  if(channel>=16 || manual<-1 || manual>127 || enclosure<-1 || enclosure>65535)return HostStatus::InvalidEvents;
  if((manual>=0 && !slot->validManuals[unsigned(manual)]) ||
     (enclosure>=0 && unsigned(enclosure)>=slot->enclosureCount))return HostStatus::InvalidEvents;
  slot->midiRouting[channel].store((std::uint64_t(manual+1)<<32)|std::uint32_t(enclosure+1),std::memory_order_release);
  return HostStatus::Ok;
}
HostStatus InstrumentHost::registrationSnapshot(std::uint64_t expected,RegistrationSnapshot &result) const {
  // Only the control lane deletes retirees. A loaded pointer remains alive
  // throughout this call. Publication precedes retirement; collecting an old
  // slot synchronizes before a subsequent view load and cannot leave a dangling view.
  auto *slot=registrationView_.load(std::memory_order_acquire);
  if(!slot || (expected && slot->generation!=expected))return HostStatus::StaleGeneration;
  if(slot->faulted.load())return HostStatus::Faulted;
  RegistrationSnapshot next;next.generation=slot->generation;next.loaded=slot->renderer.loaded();
  next.values.hasCouplers=true;next.values.couplers.resize(slot->scratch.couplers.size());
  next.values.hasStops=true;next.values.stops.resize(slot->scratch.stops.size());
  next.values.switches.resize(slot->scratch.switches.size());next.values.expression.resize(slot->scratch.expression.size());
  for(unsigned attempt=0;attempt<64;++attempt) {
    const auto start=slot->sequence.load();if(start&1)continue;
    for(unsigned n=0;n<next.values.switches.size();++n)next.values.switches[n]=slot->switches[n].load();
    for(unsigned n=0;n<next.values.couplers.size();++n)next.values.couplers[n]=slot->couplers[n].load();
    for(unsigned n=0;n<next.values.stops.size();++n)next.values.stops[n]=slot->stops[n].load();
    for(unsigned n=0;n<next.values.expression.size();++n)next.values.expression[n]=slot->expression[n].load();
    if(start==slot->sequence.load()){result=std::move(next);return HostStatus::Ok;}
  }
  return HostStatus::SnapshotBusy;
}
HostStatus InstrumentHost::reset(std::uint64_t expectedGeneration) noexcept {
  if (expectedGeneration && (!active_ || active_->generation!=expectedGeneration)) return HostStatus::StaleGeneration;
  return active_ ? active_->renderer.reset() : HostStatus::NotLoaded;
}
VoiceStatistics InstrumentHost::voiceStatistics() const noexcept {
  return active_ ? active_->renderer.voiceStatistics() : VoiceStatistics{};
}
HostStatus InstrumentHost::process(float *left,float *right,unsigned frames,std::span<const HostEvent> events,
                                   std::uint64_t expectedGeneration) noexcept {
  const auto bufferStatus=detail::buffers(left,right,frames,format_.maxHostFrames,events);
  if (bufferStatus!=HostStatus::Ok) return bufferStatus;
  if (!frames) {
    if (!events.empty()) return HostStatus::InvalidEvents;
    if (expectedGeneration && (!active_ || expectedGeneration!=active_->generation)) return HostStatus::StaleGeneration;
    return active_ && active_->renderer.loaded() ? active_->renderer.process(left,right,0) : HostStatus::NotLoaded;
  }
  // The collector can only clear this slot. Once empty, no other writer can
  // refill it during this call: only this single audio lane publishes retirees.
  if (!retired_.load(std::memory_order_acquire)) {
    auto expected=Phase::Ready;
    if (phase_.compare_exchange_strong(expected,Phase::Claimed,std::memory_order_acq_rel)) {
      if (expectedGeneration && expectedGeneration!=pending_->generation) {
        phase_.store(Phase::Ready,std::memory_order_release);
        return HostStatus::StaleGeneration;
      }
      if (pending_->renderer.loaded()) {
        const auto status=pending_->renderer.validate(left,right,frames,events);
        if (status!=HostStatus::Ok) {
          phase_.store(Phase::Ready,std::memory_order_release);
          return status;
        }
      }
      auto *old=active_;
      active_=pending_;
      pending_=nullptr;
      registrationView_.store(active_,std::memory_order_release);
      installed_.store(active_->generation,std::memory_order_release);
      retired_.store(old,std::memory_order_release);
      phase_.store(Phase::Empty,std::memory_order_release);
    }
  }
  if (expectedGeneration && (!active_ || expectedGeneration!=active_->generation)) return HostStatus::StaleGeneration;
  if (active_ && active_->renderer.loaded()) {
    for(unsigned channel=0;channel<16;++channel) {
      const auto route=active_->midiRouting[channel].load(std::memory_order_acquire);
      const auto status=active_->renderer.updateMidiRouting(channel,int(route>>32)-1,int(std::uint32_t(route))-1);
      if(status!=HostStatus::Ok)return status;
    }
    const auto status=active_->renderer.process(left,right,frames,events);
    if(status==HostStatus::Ok)active_->publishRegistration();
    else if(status==HostStatus::Faulted)active_->faulted.store(true);
    return status;
  }
  std::fill_n(left,frames,0);std::fill_n(right,frames,0);
  return HostStatus::NotLoaded;
}
}
