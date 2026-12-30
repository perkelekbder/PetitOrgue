// SPDX-License-Identifier: GPL-2.0-or-later
#include "petitorgue/HostRenderer.h"
#include "HostValidation.h"
#include <algorithm>
#include <limits>
#include <stdexcept>
#include <vector>

namespace petitorgue {
struct HostRenderer::State {
  Engine engine;
  HostSettings settings;
  std::vector<float> ready;
  std::vector<HostEvent> pending; // Sized once on load; never resized in process.
  unsigned fill=0, count=0;
  std::uint64_t position=0;
  bool faulted=false;
  std::uint64_t registrationRevision=1;
  std::uint64_t generation=0;

  bool valid(const HostEvent &e) const {
    if(e.generation && e.generation!=generation)return true;
    switch (e.type) {
    case HostEventType::Note:
      return e.index>=engine.firstManual() && e.index<engine.manualCount()
        && e.value<128 && e.velocity<128;
    case HostEventType::Switch:
      return e.index && e.index<=engine.switchCount() && e.value<=1 && !e.velocity;
    case HostEventType::Coupler:
      return engine.writableCoupler(e.index) && e.value<=1 && !e.velocity;
    case HostEventType::Stop:
      return e.index<engine.stopCount() && e.value<=1 && !e.velocity;
    case HostEventType::Expression:
      return e.index<engine.enclosureCount() && e.value<128 && !e.velocity;
    case HostEventType::AllNotesOff:
      return !e.index && !e.value && !e.velocity;
    case HostEventType::Midi:
      return e.index>=0x80 && e.index<0xf0 && e.value<128 && e.velocity<128;
    }
    return false;
  }
  void apply(const HostEvent &e) {
    if(e.generation && e.generation!=generation)return;
    switch (e.type) {
    case HostEventType::Note: engine.note(e.index,e.value,e.velocity); break;
    case HostEventType::Switch: engine.setSwitch(e.index,e.value); ++registrationRevision;break;
    case HostEventType::Coupler: engine.setCoupler(e.index,e.value); ++registrationRevision;break;
    case HostEventType::Stop: engine.setStop(e.index,e.value); ++registrationRevision;break;
    case HostEventType::Expression: engine.setExpression(e.index,e.value); ++registrationRevision;break;
    case HostEventType::AllNotesOff: engine.allNotesOff(); break;
    case HostEventType::Midi: {
      const unsigned channel=e.index&15, type=e.index&0xf0;
      const int manual=settings.manualForChannel[channel];
      if ((type==0x80 || type==0x90) && manual>=0)
        engine.note(manual,e.value,type==0x80 ? 0 : e.velocity);
      else if (type==0xb0 && e.value==123 && manual>=0)
        engine.allNotesOff(manual);
      else if (type==0xb0 && e.value==11 && settings.enclosureForChannel[channel]>=0) {
        engine.setExpression(settings.enclosureForChannel[channel],e.velocity);++registrationRevision;
      }
      break; // Other valid channel messages are intentionally ignored.
    }
    }
  }
};
HostRenderer::HostRenderer() = default;
HostRenderer::~HostRenderer() = default;
void HostRenderer::load(const std::filesystem::path &path, const HostSettings &s,LoadControl *control) {
  if (!s.maxHostFrames || s.maxHostFrames>1048576 ||
      !s.eventCapacity || s.eventCapacity>65536 ||
      !s.engine.blockFrames || s.engine.blockFrames>2048 ||
      (s.engine.mode!=RenderMode::SingleOwner && s.engine.mode!=RenderMode::Reference) ||
      (s.timing!=EventTiming::BlockQuantized && s.timing!=EventTiming::SampleAccurate) ||
      (s.timing==EventTiming::SampleAccurate && s.engine.mode!=RenderMode::SingleOwner))
    throw std::invalid_argument("Unsupported host buffer/event capacity");
  auto next=std::make_unique<State>();
  next->settings=s;
  auto internal=s.engine;
  if (s.timing==EventTiming::SampleAccurate) { internal.mode=RenderMode::SampleAccurate;internal.blockFrames=1; }
  next->engine.load(path,internal,control);
  for (unsigned ch=0;ch<16;++ch) {
    const int m=s.manualForChannel[ch], e=s.enclosureForChannel[ch];
    if (m < -1 || (m>=0 && (unsigned(m)<next->engine.firstManual() || unsigned(m)>=next->engine.manualCount())) ||
        e < -1 || (e>=0 && unsigned(e)>=next->engine.enclosureCount()))
      throw std::invalid_argument("MIDI routing references a missing manual/enclosure");
  }
  next->ready.resize(s.engine.blockFrames*2,0);
  next->pending.resize(s.eventCapacity);
  state_=std::move(next);
}
HostStatus HostRenderer::updateMidiRouting(unsigned channel,int manual,int enclosure) noexcept {
  if(!state_)return HostStatus::NotLoaded;
  auto &s=*state_;
  if(channel>=16 || manual<-1 || enclosure<-1 ||
     (manual>=0 && (unsigned(manual)<s.engine.firstManual() || unsigned(manual)>=s.engine.manualCount())) ||
     (enclosure>=0 && unsigned(enclosure)>=s.engine.enclosureCount()))return HostStatus::InvalidEvents;
  try {
    const int previous=s.settings.manualForChannel[channel];
    if(previous!=manual && previous>=0)s.engine.allNotesOff(unsigned(previous));
    s.settings.manualForChannel[channel]=manual;
    s.settings.enclosureForChannel[channel]=enclosure;
    return HostStatus::Ok;
  } catch(...) {s.faulted=true;return HostStatus::Faulted;}
}
void HostRenderer::unload() noexcept { state_.reset(); }
bool HostRenderer::loaded() const noexcept { return bool(state_); }
void HostRenderer::bindGeneration(std::uint64_t generation) noexcept {if(state_)state_->generation=generation;}
unsigned HostRenderer::latencyFrames() const noexcept {
  return state_ && state_->settings.timing==EventTiming::BlockQuantized ? state_->settings.engine.blockFrames : 0;
}
std::uint64_t HostRenderer::processedFrames() const noexcept { return state_ ? state_->position : 0; }
unsigned HostRenderer::activeSamplers() const noexcept { return state_ ? state_->engine.activeSamplers() : 0; }
VoiceStatistics HostRenderer::voiceStatistics() const noexcept {return state_ ? state_->engine.voiceStatistics() : VoiceStatistics{};}
Registration HostRenderer::registration() const {if(!state_)throw std::logic_error("No instrument");return state_->engine.registration();}
SampleMemoryInfo HostRenderer::refreshSampleMemory() {if(!state_)throw std::logic_error("No instrument");return state_->engine.refreshSampleMemory();}
InstrumentInfo HostRenderer::instrumentInfo() const {if(!state_)throw std::logic_error("No instrument");return state_->engine.instrumentInfo();}
bool HostRenderer::readRegistration(std::span<std::uint8_t> switches,std::span<std::uint8_t> expression,std::span<std::uint8_t> stops,std::span<std::uint8_t> couplers) const noexcept {
  return state_ && state_->engine.readRegistration(switches,expression,stops,couplers);
}
std::uint64_t HostRenderer::registrationRevision() const noexcept {return state_ ? state_->registrationRevision : 0;}
void HostRenderer::restoreRegistration(const Registration &r) {
  if(!state_)throw std::logic_error("No instrument");
  auto &s=*state_;s.engine.restoreRegistration(r);std::fill(s.ready.begin(),s.ready.end(),0);
  s.fill=0;s.count=0;s.position=0;s.faulted=false;++s.registrationRevision;
}
HostStatus HostRenderer::reset() noexcept {
  if (!state_) return HostStatus::NotLoaded;
  auto &s=*state_;
  if (s.settings.engine.mode!=RenderMode::SingleOwner) return HostStatus::UnsupportedOperation;
  if (s.faulted) return HostStatus::Faulted;
  if (!s.engine.reset()) { s.faulted=true;return HostStatus::Faulted; }
  std::fill(s.ready.begin(),s.ready.end(),0);
  s.fill=0;s.count=0;s.position=0;
  return HostStatus::Ok;
}
HostStatus HostRenderer::validate(float *left,float *right,unsigned frames,
                                 std::span<const HostEvent> events) const noexcept {
  if (!state_) return HostStatus::NotLoaded;
  const auto &s=*state_;
  const auto q=s.settings.engine.blockFrames;
  if (frames>s.settings.maxHostFrames || frames>std::numeric_limits<std::uint64_t>::max()-s.position)
    return HostStatus::InvalidFrameCount;
  const auto bufferStatus=detail::buffers(left,right,frames,s.settings.maxHostFrames,events);
  if (bufferStatus!=HostStatus::Ok) return bufferStatus;
  // Bound validation work even for a caller submitting excessive events.
  const std::size_t maxEvents=s.settings.timing==EventTiming::SampleAccurate ? s.settings.eventCapacity :
    std::size_t(s.settings.eventCapacity)*((std::size_t(s.fill)+frames)/q+1);
  if (events.size()>maxEvents) return HostStatus::EventCapacityExceeded;
  // Check the complete call before changing state or output. Simulate queue
  // occupancy at each engine boundary, including carry from prior host calls.
  for (std::size_t n=0;n<events.size();++n)
    if (events[n].frameOffset>=frames || (n && events[n].frameOffset<events[n-1].frameOffset) || !s.valid(events[n]))
      return HostStatus::InvalidEvents;
  if (s.settings.timing==EventTiming::SampleAccurate) return HostStatus::Ok;
  unsigned current=0, deferred=0;
  for (unsigned n=0;n<s.count;++n) (s.pending[n].frameOffset ? deferred : current)++;
  std::size_t event=0;
  for (unsigned cursor=0, fill=s.fill;cursor<frames;) {
    const unsigned length=std::min(q-fill,frames-cursor);
    while (event<events.size() && events[event].frameOffset<cursor+length) {
      (fill+events[event++].frameOffset-cursor ? deferred : current)++;
      if (current+deferred>s.settings.eventCapacity) return HostStatus::EventCapacityExceeded;
    }
    cursor+=length; fill+=length;
    if (fill==q) { current=deferred; deferred=0; fill=0; }
  }
  return HostStatus::Ok;
}
HostStatus HostRenderer::process(float *left,float *right,unsigned frames,
                                std::span<const HostEvent> events) noexcept {
  const auto status=validate(left,right,frames,events);
  if (status!=HostStatus::Ok) return status;
  auto &s=*state_;
  const auto q=s.settings.engine.blockFrames;
  if (s.faulted) {
    if (frames) { std::fill_n(left,frames,0); std::fill_n(right,frames,0); }
    return HostStatus::Faulted;
  }
  try {
    std::size_t event=0;
    if (s.settings.timing==EventTiming::SampleAccurate) {
      for (unsigned cursor=0;cursor<frames;++cursor) {
        while (event<events.size() && events[event].frameOffset==cursor) s.apply(events[event++]);
        s.engine.render(left+cursor,right+cursor,1);
      }
      s.position+=frames;
      return HostStatus::Ok;
    }
    for (unsigned cursor=0;cursor<frames;) {
      const unsigned length=std::min(q-s.fill,frames-cursor);
      while (event<events.size() && events[event].frameOffset<cursor+length) {
        auto e=events[event++];
        e.frameOffset=(s.fill+e.frameOffset-cursor) ? q : 0;
        s.pending[s.count++]=e;
      }
      std::copy_n(s.ready.data()+s.fill,length,left+cursor);
      std::copy_n(s.ready.data()+q+s.fill,length,right+cursor);
      s.fill+=length; cursor+=length;
      if (s.fill==q) {
        unsigned remaining=0;
        for (unsigned n=0;n<s.count;++n) {
          auto e=s.pending[n];
          if (!e.frameOffset) s.apply(e);
          else { e.frameOffset=0; s.pending[remaining++]=e; }
        }
        s.count=remaining;
        s.engine.render(s.ready.data(),s.ready.data()+q,q);
        s.fill=0;
      }
    }
    s.position+=frames;
    return HostStatus::Ok;
  } catch (...) {
    s.faulted=true;
    if (frames) { std::fill_n(left,frames,0); std::fill_n(right,frames,0); }
    return HostStatus::Faulted;
  }
}
}
