// SPDX-License-Identifier: GPL-2.0-or-later
#include "PetitOrgueAU.h"
#include "EventQueue.h"
#include "BufferRanges.h"
#include "PresetState.h"
#include "OrganMetadata.h"
#include "PlaybackDiagnostics.h"
#include "Editor.h"
#include "PropertyListeners.h"
#include "RenderNotifications.h"
#include "petitorgue/InstrumentHost.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <mutex>
#include <new>
#include <type_traits>
#include <vector>
#include <condition_variable>
#include <thread>
#include <chrono>

namespace {
using namespace petitorgue;
namespace api=petitorgue::au;
// Unique per successful initialization in this factory image, across instances.
// Saturate rather than reuse an old session after counter exhaustion.
std::atomic<std::uint64_t> nextControlSession{1};
std::uint64_t acquireControlSession() noexcept {
  auto value=nextControlSession.load(std::memory_order_relaxed);
  while(value && !nextControlSession.compare_exchange_weak(value,value+1,std::memory_order_relaxed)){}
  return value;
}
InstrumentHost::Prepared prepareOrgan(const InstrumentHost &host,const std::string &path,const HostSettings &settings,
    const Registration *registration,const std::optional<api::OrganIdentity> &expected,
    std::optional<api::OrganIdentity> &identity,LoadControl *control=nullptr) {
  if(path.empty()){identity.reset();return host.prepareUnload();}
  auto before=api::readOrganIdentity(path,control);
  if(expected && *expected!=before)
    throw std::runtime_error("The organ definition differs from the one saved in this project. Saved controls were not applied.");
  auto prepared=host.prepare(path,settings,registration,control);
  if(api::readOrganIdentity(path,control)!=before)
    throw std::runtime_error("The organ definition changed during loading. Try loading it again.");
  identity=std::move(before);return prepared;
}
struct Unit {
  enum class LoadPhase {Queued,Preparing,Finalizing,Succeeded,Selected,Cancelled,Failed};
  struct LoadJob {
    std::string path,token,errorMessage;
    HostSettings settings;
    std::uint64_t session=0,generation=0;
    LoadPhase phase=LoadPhase::Queued; // Protected by configurationMutex.
    OSStatus error=noErr;
    LoadControl progress;
  };
  // Host save/restore and loader/property callers may be different control
  // threads. This lock never participates in render, reset or MIDI enqueue.
  std::mutex configurationMutex;
  api::PropertyListeners notifications;
  api::RenderNotifications renderNotifications;
  struct ObservedState {
    bool valid=false,hasJob=false;
    UInt32 offline=0;
    std::string path,token,name;
    api::Routing routing=api::defaultRouting();
    std::optional<Registration> registration;
    std::optional<api::OrganIdentity> identity;
    std::uint64_t session=0,configured=0,installed=0,completed=0,total=0,restore=0;
    std::uint64_t residentBytes=0;
    Float64 tail=0;
    Float64 rate=0;
    UInt32 maximum=0;
    LoadPhase phase=LoadPhase::Queued;
    OSStatus error=noErr,loadError=noErr;
  } observed; // Only used by the notification observer, under configurationMutex.
  Unit():notifications([this]{return observeNotifications();}){}
  AudioComponentInstance instance=nullptr;
  AudioStreamBasicDescription format{48000,kAudioFormatLinearPCM,
    kAudioFormatFlagIsFloat|kAudioFormatFlagIsPacked|kAudioFormatFlagIsNonInterleaved,4,1,4,2,32,0};
  UInt32 maxFrames=4096;
  // Host execution context, deliberately excluded from the organ preset.
  std::atomic<UInt32> offlineRender{0};
  std::atomic<Float64> latencySeconds{Float64(api::engineBlockFrames)/48000.0};
  static_assert(std::atomic<Float64>::is_always_lock_free);
  static_assert(std::atomic<UInt32>::is_always_lock_free);
  Float64 tailEstimate=0; // Maximum prepared estimate until uninitialization.
  void retainTailEstimate() noexcept {if(metadata)tailEstimate=std::max(tailEstimate,metadata->tailSeconds);}
  api::Routing routing=api::defaultRouting();
  std::string path;
  std::string presetName="Petit Orgue Configuration";
  std::uint64_t stateRestoreRevision=0; // Distinguish host recall from a new edit.
  std::optional<Registration> registration;
  std::optional<api::OrganIdentity> identity;
  std::optional<InstrumentInfo> metadata;
  std::uint64_t configuredGeneration=0,residencyGeneration=0;
  std::uint64_t controlSession=0;
  std::shared_ptr<LoadJob> loadJob;
  std::condition_variable loaderWake;
  std::thread loader;
  bool stopping=false;
  std::unique_ptr<InstrumentHost> host;
  std::vector<float> output;
  api::EventQueue<api::eventCapacity> queue;
  std::array<api::QueuedEvent,api::eventCapacity> pending;
  std::array<HostEvent,api::eventCapacity> due;
  unsigned pendingCount=0;
  std::atomic<bool> initialized{false};
  std::atomic<OSStatus> lastError{noErr};
  api::PlaybackDiagnostics diagnostics;
  std::atomic<std::uint64_t> epoch{1};
  bool cached=false,silent=true;
  Float64 lastTime=0;UInt32 lastFrames=0;
  HostSettings settings(const api::Routing &r) const {
    HostSettings s;s.engine.sampleRate=unsigned(format.mSampleRate);s.engine.blockFrames=api::engineBlockFrames;
    // Fixed unity gain overrides GrandOrgue's constructor default (-15 dB).
    // Host track gain handles output level; presets cannot change this stage.
    s.engine.voiceLimit=api::voiceLimit;s.engine.gainDb=0;
    s.maxHostFrames=maxFrames;s.eventCapacity=api::eventCapacity;s.timing=EventTiming::BlockQuantized;
    std::copy_n(r.manual,16,s.manualForChannel.begin());
    std::copy_n(r.enclosure,16,s.enclosureForChannel.begin());return s;
  }
  HostSettings settings() const {return settings(routing);}
  api::PropertyListeners::Mask observeNotifications() {
    std::lock_guard lock(configurationMutex);if(stopping)return 0;
    captureRegistration();
    ObservedState next;next.valid=true;next.path=path;next.name=presetName;next.routing=routing;next.registration=registration;next.identity=identity;
    next.restore=stateRestoreRevision;next.session=controlSession;next.configured=configuredGeneration;next.installed=host ? host->installedGeneration() : 0;
    next.offline=offlineRender.load(std::memory_order_relaxed);next.tail=tailEstimate;next.rate=format.mSampleRate;next.maximum=maxFrames;next.error=lastError.load();next.residentBytes=metadata ? metadata->residentSampleBytes : 0;
    if(loadJob){next.hasJob=true;next.token=loadJob->token;next.phase=loadJob->phase;next.loadError=loadJob->error;next.completed=loadJob->progress.completed.load();next.total=loadJob->progress.total.load();}
    using L=api::PropertyListeners;L::Mask result=0;
    const bool first=!observed.valid;
    const bool route=first || std::memcmp(&next.routing,&observed.routing,sizeof(next.routing));
    const bool pathChanged=first || next.path!=observed.path;
    if(pathChanged)result|=L::bit(api::organPath);
    if(route)result|=L::bit(api::midiRouting);
    const bool savedChange=pathChanged || route || next.registration!=observed.registration || next.name!=observed.name || next.identity!=observed.identity;
    if(savedChange)result|=L::bit(kAudioUnitProperty_ClassInfo)|L::bit(kAudioUnitProperty_ClassInfoFromDocument);
    // Logic's AU bridge observes PresentPreset, not ClassInfo. The user
    // preset's contents changed even when its displayed name is unchanged.
    // Lifecycle adoption/host state restoration must not dirty a saved project.
    const bool sameSession=next.session && next.session==observed.session;
    const bool hostRestore=next.restore!=observed.restore;
    if(!hostRestore && (next.name!=observed.name || (sameSession && savedChange)))
      result|=L::bit(kAudioUnitProperty_PresentPreset);
    if(first || next.installed!=observed.installed)result|=L::bit(api::installedGeneration);
    if(pathChanged || first || next.configured!=observed.configured || next.installed!=observed.installed || next.session!=observed.session || next.residentBytes!=observed.residentBytes)result|=L::bit(api::organMetadata);
    if(first || next.offline!=observed.offline)result|=L::bit(kAudioUnitProperty_OfflineRender);
    if(first || next.tail!=observed.tail)result|=L::bit(kAudioUnitProperty_TailTime);
    if(first || next.rate!=observed.rate)result|=L::bit(kAudioUnitProperty_SampleRate)|L::bit(kAudioUnitProperty_StreamFormat)|L::bit(kAudioUnitProperty_Latency);
    if(first || next.maximum!=observed.maximum)result|=L::bit(kAudioUnitProperty_MaximumFramesPerSlice);
    if(first || next.error!=observed.error)result|=L::bit(kAudioUnitProperty_LastRenderError);
    if(first || next.hasJob!=observed.hasJob || next.token!=observed.token || next.phase!=observed.phase || next.loadError!=observed.loadError || next.completed!=observed.completed || next.total!=observed.total)
      result|=L::bit(api::asyncLoadStatus);
    observed=std::move(next);return result;
  }
  void invalidateLoad(bool selected=false,bool finalizing=false) noexcept {
    if(loadJob && (loadJob->phase==LoadPhase::Queued || loadJob->phase==LoadPhase::Preparing || (selected && loadJob->phase==LoadPhase::Selected) || (finalizing && loadJob->phase==LoadPhase::Finalizing))) {
      loadJob->progress.cancelled.store(true,std::memory_order_relaxed);loadJob->phase=LoadPhase::Cancelled;
    }
  }
  ~Unit() {
    notifications.stop(); // Drain host callbacks while the backend is still valid.
    {std::lock_guard lock(configurationMutex);stopping=true;invalidateLoad(false,true);loaderWake.notify_one();}
    if(loader.joinable())loader.join(); // No worker may outlive the component.
  }
  void failLoad(const std::shared_ptr<LoadJob> &job,const char *message) {
    std::lock_guard lock(configurationMutex);
    if(job->progress.cancelled.load())return;
    job->phase=LoadPhase::Failed;job->error=kAudioUnitErr_FailedInitialization;
    // Reporting a failure must not fail again when memory is exhausted.
    try{job->errorMessage.assign(message);}catch(...){job->errorMessage.clear();}
  }
  void loadLoop() noexcept {
    for(;;) {
      std::shared_ptr<LoadJob> job;InstrumentHost::Retired retired;
      {
        std::unique_lock lock(configurationMutex);
        loaderWake.wait_for(lock,std::chrono::milliseconds(100),[&]{return stopping || (loadJob && loadJob->phase==LoadPhase::Queued);});
        if(stopping)return;
        if(host)retired=host->takeRetired();
        if(loadJob && loadJob->phase==LoadPhase::Queued){job=loadJob;job->phase=LoadPhase::Preparing;}
      }
      retired=InstrumentHost::Retired(); // Destruction never holds the UI mutex.
      {
        std::lock_guard lock(configurationMutex);
        if(!job && !stopping && initialized.load() && host && residencyGeneration && configuredGeneration==residencyGeneration && host->installedGeneration()==residencyGeneration){
          const auto generation=residencyGeneration;residencyGeneration=0;
          try {
            SampleMemoryInfo memory;
            if(host->refreshSampleMemory(generation,memory)==HostStatus::Ok && metadata){
              metadata->sampleMemoryBytes=memory.allocatedBytes;
              metadata->residentSampleBytes=memory.residentBytes;
              metadata->sampleMemoryStatus=std::move(memory.status);
            }
          } catch(...) {/* Keep the prepared diagnostic if reservation is unavailable. */}
          if(loadJob && loadJob->phase==LoadPhase::Finalizing && loadJob->generation==generation && loadJob->session==controlSession)
            loadJob->phase=LoadPhase::Succeeded;
        }
      }
      if(!job)continue;
      try {
        job->progress.check();InstrumentHost builder(job->settings);
        std::optional<api::OrganIdentity> nextIdentity;
        auto prepared=prepareOrgan(builder,job->path,job->settings,nullptr,{},nextIdentity,&job->progress);
        auto values=prepared.registration();auto info=prepared.instrumentInfo();auto pathCopy=job->path;
        job->progress.check();
        {
          std::lock_guard lock(configurationMutex);
          if(stopping || job!=loadJob || job->progress.cancelled.load() || job->session!=controlSession || !initialized.load())continue;
          const auto result=host->tryPublish(prepared);
          if(result.status!=PublishStatus::Queued){job->phase=LoadPhase::Failed;job->error=kAudioUnitErr_CannotDoInCurrentContext;}
          else {path=std::move(pathCopy);identity=std::move(nextIdentity);registration=std::move(values);metadata=std::move(info);retainTailEstimate();configuredGeneration=result.generation;job->generation=result.generation;
            residencyGeneration=metadata && metadata->residentSampleBytes<metadata->sampleMemoryBytes ? result.generation : 0;
            job->phase=residencyGeneration ? LoadPhase::Finalizing : LoadPhase::Succeeded;}
        }
        // Candidate/model cleanup occurs after releasing configurationMutex.
      } catch(const LoadCancelled &) {
        std::lock_guard lock(configurationMutex);job->phase=LoadPhase::Cancelled;
      } catch(const std::bad_alloc &) {
        failLoad(job,"Not enough memory to load this organ.");
      } catch(const std::exception &error) {
        failLoad(job,error.what());
      } catch(...) {
        failLoad(job,"The organ engine failed without an error description.");
      }
    }
  }
  OSStatus startLoad(std::string nextPath,std::string token) {
    auto job=std::make_shared<LoadJob>();job->path=std::move(nextPath);job->token=std::move(token);job->settings=settings();job->session=controlSession;
    if(metadata)job->progress.replacingResidentBytes=metadata->residentSampleBytes;
    if(!initialized.load()) {
      const auto result=configure(job->path,routing);if(result)return result;
      job->phase=LoadPhase::Selected;loadJob=std::move(job);return noErr;
    }
    if(host->hasPending())return kAudioUnitErr_CannotDoInCurrentContext;
    if(!loader.joinable())loader=std::thread([this]{loadLoop();});
    invalidateLoad();loadJob=std::move(job);loaderWake.notify_one();return noErr;
  }
  HostStatus captureRegistration() {
    if(!host || !configuredGeneration)return HostStatus::Ok;
    RegistrationSnapshot snapshot;const auto status=host->registrationSnapshot(configuredGeneration,snapshot);
    if(status==HostStatus::Ok) {
      if(snapshot.loaded)registration=std::move(snapshot.values);else registration.reset();
    }
    return status==HostStatus::StaleGeneration ? HostStatus::Ok : status;
  }
  OSStatus configure(std::string nextPath,const api::Routing &nextRouting,std::optional<Registration> nextRegistration={},std::optional<api::OrganIdentity> nextIdentity={}) {
    std::uint64_t generation=0;
    std::optional<InstrumentInfo> nextMetadata;
    if(initialized.load(std::memory_order_acquire)) {
      host->collectRetired();
      LoadControl control;
      if(metadata)control.replacingResidentBytes=metadata->residentSampleBytes;
      const auto expected=nextIdentity;
      auto prepared=prepareOrgan(*host,nextPath,settings(nextRouting),nextRegistration ? &*nextRegistration : nullptr,expected,nextIdentity,&control);
      nextRegistration=prepared.registration();
      nextMetadata=prepared.instrumentInfo();
      host->collectRetired();
      const auto result=host->tryPublish(prepared);
      if(result.status!=PublishStatus::Queued)return kAudioUnitErr_CannotDoInCurrentContext;
      generation=result.generation;
    }
    if(loadJob && loadJob->phase==LoadPhase::Finalizing)loadJob->phase=LoadPhase::Succeeded;
    invalidateLoad(true);path=std::move(nextPath);identity=std::move(nextIdentity);routing=nextRouting;registration=std::move(nextRegistration);metadata=std::move(nextMetadata);retainTailEstimate();configuredGeneration=generation;residencyGeneration=metadata && metadata->residentSampleBytes<metadata->sampleMemoryBytes ? generation : 0;return noErr;
  }
  void clearEvents() noexcept {
    epoch.fetch_add(1,std::memory_order_acq_rel);
    queue.release(pendingCount);pendingCount=0;cached=false;
    // Producers already in flight retain their reservation. Their old epoch
    // is discarded by the consumer, without resetting a live producer queue.
  }
  OSStatus enqueue(HostEvent e) noexcept {
    if(!initialized.load(std::memory_order_acquire))return kAudioUnitErr_Uninitialized;
    if(e.frameOffset>=maxFrames)return kAudioUnitErr_InvalidPropertyValue;
    if(queue.push({e,0,epoch.load(std::memory_order_acquire)}))return noErr;
    diagnostics.enqueueRejected.fetch_add(1,std::memory_order_relaxed);
    return kAudioUnitErr_CannotDoInCurrentContext;
  }
};
struct PlugIn {AudioComponentPlugInInterface interface;Unit *unit;};
static_assert(std::is_standard_layout_v<PlugIn>);
static_assert(std::atomic<OSStatus>::is_always_lock_free);
static_assert(std::atomic<bool>::is_always_lock_free);
Unit &unit(void *self) noexcept {return *static_cast<PlugIn *>(self)->unit;}
template<class F> OSStatus guard(F &&f) noexcept {
  try{return f();}catch(const std::bad_alloc &){return kAudioUnitErr_FailedInitialization;}
  catch(...){return kAudioUnitErr_FailedInitialization;}
}
OSStatus open(void *self,AudioComponentInstance instance) noexcept {
  return guard([&]() -> OSStatus {auto *p=static_cast<PlugIn *>(self);p->unit=new Unit;p->unit->instance=instance;return noErr;});
}
OSStatus close(void *self) noexcept {auto *p=static_cast<PlugIn *>(self);delete p->unit;delete p;return noErr;}
OSStatus initialize(void *self) noexcept {
  return guard([&]() -> OSStatus {
    auto &u=unit(self);std::lock_guard configuration(u.configurationMutex);
    if(u.initialized.load())return noErr;
    const bool deferred=u.loadJob && u.loadJob->phase==Unit::LoadPhase::Selected && u.loadJob->path==u.path;
    u.invalidateLoad();
    auto h=std::make_unique<InstrumentHost>(u.settings());
    auto registration=u.registration;auto identity=u.identity;std::uint64_t generation=0;
    std::optional<InstrumentInfo> metadata;
    if(!u.path.empty() && !deferred) {
      auto prepared=prepareOrgan(*h,u.path,u.settings(),registration ? &*registration : nullptr,u.identity,identity);registration=prepared.registration();
      metadata=prepared.instrumentInfo();
      const auto result=h->tryPublish(prepared);if(result.status!=PublishStatus::Queued)return kAudioUnitErr_FailedInitialization;generation=result.generation;
    }
    std::vector<float> output(2*u.maxFrames,0);
    const auto session=acquireControlSession();if(!session)return kAudioUnitErr_FailedInitialization;
    if(!u.loader.joinable())u.loader=std::thread([owner=&u]{owner->loadLoop();});
    u.host=std::move(h);u.output=std::move(output);u.queue.resetOffline();u.pendingCount=0;
    u.registration=std::move(registration);u.identity=std::move(identity);u.configuredGeneration=generation;
    u.metadata=std::move(metadata);u.retainTailEstimate();u.residencyGeneration=u.metadata && u.metadata->residentSampleBytes<u.metadata->sampleMemoryBytes ? generation : 0;
    u.controlSession=session;
    u.epoch.store(1);u.cached=false;u.lastError.store(noErr);u.diagnostics.resetOffline();
    u.initialized.store(true,std::memory_order_release);
    if(deferred) {
      // Start silent; accept the selected path only when preparation succeeds.
      u.path.clear();u.identity.reset();u.loadJob->settings=u.settings();u.loadJob->session=session;
      u.loadJob->phase=Unit::LoadPhase::Queued;u.loaderWake.notify_one();
    }
    return noErr;
  });
}
OSStatus uninitialize(void *self) noexcept {
  auto &u=unit(self);
  std::lock_guard configuration(u.configurationMutex);
  u.invalidateLoad(false,true);
  // Quiescent lifecycle: retain the last healthy state when possible, but a
  // failed snapshot must never prevent teardown/recovery of a faulted unit.
  try{u.captureRegistration();}catch(...){}
  u.initialized.store(false,std::memory_order_release);
  u.host.reset();u.configuredGeneration=0;u.residencyGeneration=0;u.controlSession=0;u.metadata.reset();u.tailEstimate=0;u.output.clear();u.pendingCount=0;u.queue.resetOffline();u.cached=false;return noErr;
}
bool global(AudioUnitScope scope,AudioUnitElement element) {return scope==kAudioUnitScope_Global && element==0;}
OSStatus propertyInfo(void *self,AudioUnitPropertyID id,AudioUnitScope scope,AudioUnitElement element,
                      UInt32 *size,Boolean *writable) noexcept {
  (void)self;UInt32 bytes=0;bool write=false;
  if(id==kAudioUnitProperty_ElementCount) {
    if(element || (scope!=kAudioUnitScope_Input && scope!=kAudioUnitScope_Output && scope!=kAudioUnitScope_Global))return kAudioUnitErr_InvalidScope;
    bytes=sizeof(UInt32);
  } else if(id==kAudioUnitProperty_StreamFormat || id==kAudioUnitProperty_SampleRate) {
    if(scope!=kAudioUnitScope_Output)return kAudioUnitErr_InvalidScope;
    if(element)return kAudioUnitErr_InvalidElement;
    bytes=id==kAudioUnitProperty_StreamFormat ? sizeof(AudioStreamBasicDescription) : sizeof(Float64);write=true;
  } else {
    if(!global(scope,element))return element ? kAudioUnitErr_InvalidElement : kAudioUnitErr_InvalidScope;
    switch(id) {
    case kAudioUnitProperty_ClassInfo:
    case kAudioUnitProperty_ClassInfoFromDocument:bytes=sizeof(CFDictionaryRef);write=true;break;
    case kAudioUnitProperty_PresentPreset:bytes=sizeof(AUPreset);write=true;break;
    case kAudioUnitProperty_CocoaUI:bytes=sizeof(AudioUnitCocoaViewInfo);break;
    case kAudioUnitProperty_OfflineRender:
    case kAudioUnitProperty_MaximumFramesPerSlice:bytes=sizeof(UInt32);write=true;break;
    case kAudioUnitProperty_SupportedNumChannels:bytes=sizeof(AUChannelInfo);break;
    case kAudioUnitProperty_TailTime:
    case kAudioUnitProperty_Latency:bytes=sizeof(Float64);break;
    case kAudioUnitProperty_ParameterList:bytes=0;break;
    case kAudioUnitProperty_LastRenderError:bytes=sizeof(OSStatus);break;
    case kMusicDeviceProperty_InstrumentCount:bytes=sizeof(UInt32);break;
    case api::organPath:bytes=sizeof(CFStringRef);write=true;break;
    case api::midiRouting:bytes=sizeof(api::Routing);write=true;break;
    case api::installedGeneration:bytes=sizeof(std::uint64_t);break;
    case api::collectRetired:bytes=sizeof(UInt32);write=true;break;
    case api::switchEvent:bytes=sizeof(api::SwitchEvent);write=true;break;
    case api::organMetadata:bytes=sizeof(CFDictionaryRef);break;
    case api::playbackDiagnostics:bytes=sizeof(CFDictionaryRef);break;
    case api::boundMidiRouting:bytes=sizeof(api::BoundMidiRouting);write=true;break;
    case api::boundControlEvent:bytes=sizeof(api::BoundControlEvent);write=true;break;
    case api::asyncOrganRequest:bytes=sizeof(CFDictionaryRef);write=true;break;
    case api::asyncLoadStatus:bytes=sizeof(CFDictionaryRef);break;
    case api::cancelAsyncLoad:bytes=sizeof(CFStringRef);write=true;break;
    default:return kAudioUnitErr_InvalidProperty;
    }
  }
  if(size)*size=bytes;if(writable)*writable=write;return noErr;
}
template<class T> OSStatus put(void *data,UInt32 *size,const T &value) {
  if(!size || !data || *size<sizeof(T))return kAudioUnitErr_InvalidPropertyValue;
  std::memcpy(data,&value,sizeof(T));*size=sizeof(T);return noErr;
}
OSStatus getProperty(void *self,AudioUnitPropertyID id,AudioUnitScope scope,AudioUnitElement element,
                     void *data,UInt32 *size) noexcept {
  return guard([&]() -> OSStatus {
    UInt32 bytes;auto status=propertyInfo(self,id,scope,element,&bytes,nullptr);if(status)return status;
    if(!size || *size<bytes || (bytes && !data))return kAudioUnitErr_InvalidPropertyValue;
    auto &u=unit(self);
    std::unique_lock configuration(u.configurationMutex,std::defer_lock);
    if(id==kAudioUnitProperty_ClassInfo || id==kAudioUnitProperty_ClassInfoFromDocument || id==api::organPath ||
       id==api::midiRouting || id==api::organMetadata || id==api::playbackDiagnostics || id==api::installedGeneration || id==api::asyncLoadStatus || id==kAudioUnitProperty_TailTime || id==kAudioUnitProperty_PresentPreset || id==kAudioUnitProperty_StreamFormat || id==kAudioUnitProperty_SampleRate || id==kAudioUnitProperty_MaximumFramesPerSlice)configuration.lock();
    switch(id) {
    case api::playbackDiagnostics: {
      auto snapshot=u.diagnostics.snapshot();auto d=snapshot.get();
      const auto installed=u.host ? u.host->installedGeneration() : 0;
      auto safeLabel=[](std::string value){
        std::replace(value.begin(),value.end(),'\\','/');
        return std::filesystem::path(value).filename().string();
      };
      api::metadata::boolean(d,CFSTR("Initialized"),u.initialized.load());
      api::metadata::text(d,CFSTR("ControlSession"),std::to_string(u.controlSession));
      api::metadata::text(d,CFSTR("ConfiguredGeneration"),std::to_string(u.configuredGeneration));
      api::metadata::text(d,CFSTR("InstalledGeneration"),std::to_string(installed));
      api::metadata::text(d,CFSTR("OrganName"),u.metadata ? safeLabel(u.metadata->name) : "");
      api::metadata::text(d,CFSTR("OrganDefinition"),safeLabel(u.path));
      api::metadata::boolean(d,CFSTR("OrganPrepared"),bool(u.metadata));
      api::metadata::boolean(d,CFSTR("Loading"),u.loadJob && (u.loadJob->phase==Unit::LoadPhase::Queued || u.loadJob->phase==Unit::LoadPhase::Preparing || u.loadJob->phase==Unit::LoadPhase::Finalizing));
      api::metadata::boolean(d,CFSTR("OfflineRender"),u.offlineRender.load(std::memory_order_relaxed));
      api::state::number(d,CFSTR("SampleRate"),std::int64_t(u.format.mSampleRate));
      api::state::number(d,CFSTR("MaximumFramesPerSlice"),u.maxFrames);
      api::state::number(d,CFSTR("LatencyFrames"),api::engineBlockFrames);
      api::state::number(d,CFSTR("VoiceLimit"),api::voiceLimit);
      api::state::number(d,CFSTR("EventCapacity"),api::eventCapacity);
      api::state::Owned<CFArrayRef> manuals(api::state::channels(u.routing.manual)),enclosures(api::state::channels(u.routing.enclosure));
      CFDictionarySetValue(d,CFSTR("ManualForChannel"),manuals.get());
      CFDictionarySetValue(d,CFSTR("EnclosureForChannel"),enclosures.get());
      api::state::number(d,CFSTR("SampleMemoryBytes"),u.metadata ? u.metadata->sampleMemoryBytes : 0);
      api::state::number(d,CFSTR("ResidentSampleBytes"),u.metadata ? u.metadata->residentSampleBytes : 0);
      api::metadata::text(d,CFSTR("SampleMemoryStatus"),u.metadata ? u.metadata->sampleMemoryStatus : "No prepared organ");
      const bool registration=u.metadata && u.configuredGeneration==installed && u.captureRegistration()==HostStatus::Ok && bool(u.registration);
      api::metadata::boolean(d,CFSTR("RegistrationAvailable"),registration);
      if(registration){
        auto enabled=[](const auto &values){return std::count_if(values.begin(),values.end(),[](auto value){return value!=0;});};
        auto indices=[](const auto &values,unsigned first){
          std::string result;
          for(unsigned n=0;n<values.size();++n)if(values[n]){
            if(!result.empty())result+=",";result+=std::to_string(n+first);
          }
          return result.empty() ? std::string("none") : result;
        };
        api::state::number(d,CFSTR("EnabledStops"),enabled(u.registration->stops));
        api::state::number(d,CFSTR("EnabledCouplers"),enabled(u.registration->couplers));
        api::state::number(d,CFSTR("EnabledSwitches"),enabled(u.registration->switches));
        api::metadata::text(d,CFSTR("EnabledStopIndices"),indices(u.registration->stops,0));
        api::metadata::text(d,CFSTR("EnabledCouplerIndices"),indices(u.registration->couplers,0));
        api::metadata::text(d,CFSTR("EnabledSwitchNumbers"),indices(u.registration->switches,1));
        std::string expression;
        for(unsigned n=0;n<u.registration->expression.size();++n){
          if(!expression.empty())expression+=",";
          expression+=std::to_string(n)+":"+std::to_string(u.registration->expression[n]);
        }
        api::metadata::text(d,CFSTR("ExpressionValues"),expression);
      }
      auto result=static_cast<CFDictionaryRef>(CFPropertyListCreateDeepCopy(nullptr,d,kCFPropertyListImmutable));
      if(!result)throw std::bad_alloc();return put(data,size,result);
    }
    case kAudioUnitProperty_PresentPreset: {
      auto name=CFStringCreateWithCString(nullptr,u.presetName.c_str(),kCFStringEncodingUTF8);if(!name)throw std::bad_alloc();
      return put(data,size,AUPreset{-1,name});
    }
    case api::asyncLoadStatus: {
      auto d=api::metadata::dictionary();auto *job=u.loadJob.get();
      const char *phase="Idle";
      if(job)switch(job->phase){case Unit::LoadPhase::Queued:phase="Queued";break;case Unit::LoadPhase::Preparing:phase="Preparing";break;case Unit::LoadPhase::Finalizing:phase="Finalizing";break;case Unit::LoadPhase::Succeeded:phase="Succeeded";break;case Unit::LoadPhase::Selected:phase="Selected";break;case Unit::LoadPhase::Cancelled:phase="Cancelled";break;case Unit::LoadPhase::Failed:phase="Failed";break;}
      api::metadata::text(d.get(),CFSTR("State"),phase);api::metadata::text(d.get(),CFSTR("Token"),job ? job->token : "");api::metadata::text(d.get(),CFSTR("Path"),job ? job->path : "");
      api::metadata::text(d.get(),CFSTR("Message"),job ? job->errorMessage : "");
      api::state::number(d.get(),CFSTR("Completed"),job ? job->progress.completed.load() : 0);api::state::number(d.get(),CFSTR("Total"),job ? job->progress.total.load() : 0);api::state::number(d.get(),CFSTR("Error"),job ? job->error : 0);
      auto result=static_cast<CFDictionaryRef>(CFPropertyListCreateDeepCopy(nullptr,d.get(),kCFPropertyListImmutable));if(!result)throw std::bad_alloc();return put(data,size,result);
    }
    case kAudioUnitProperty_CocoaUI: {
      AudioUnitCocoaViewInfo info{};const auto result=petitOrgueCopyEditorInfo(info);
      if(result)return result;return put(data,size,info);
    }
    case kAudioUnitProperty_ClassInfo:
    case kAudioUnitProperty_ClassInfoFromDocument: {
      if(u.captureRegistration()!=HostStatus::Ok)return kAudioUnitErr_CannotDoInCurrentContext;
      auto value=api::state::encode(u.path,u.routing,u.registration,u.presetName,u.identity);return put(data,size,value);
    }
    case kAudioUnitProperty_ElementCount:return put(data,size,UInt32(scope==kAudioUnitScope_Input ? 0 : 1));
    case kAudioUnitProperty_StreamFormat:return put(data,size,u.format);
    case kAudioUnitProperty_SampleRate:return put(data,size,u.format.mSampleRate);
    case kAudioUnitProperty_OfflineRender:return put(data,size,u.offlineRender.load(std::memory_order_relaxed));
    case kAudioUnitProperty_MaximumFramesPerSlice:return put(data,size,u.maxFrames);
    case kAudioUnitProperty_SupportedNumChannels:return put(data,size,AUChannelInfo{0,2});
    case kAudioUnitProperty_TailTime:return put(data,size,u.tailEstimate);
    case kAudioUnitProperty_Latency:return put(data,size,u.latencySeconds.load(std::memory_order_relaxed));
    case kAudioUnitProperty_LastRenderError:return put(data,size,u.lastError.exchange(noErr));
    case kAudioUnitProperty_ParameterList:*size=0;return noErr;
    case kMusicDeviceProperty_InstrumentCount:return put(data,size,UInt32(1));
    case api::midiRouting:return put(data,size,u.routing);
    case api::installedGeneration:return put(data,size,u.host ? u.host->installedGeneration() : std::uint64_t(0));
    case api::organMetadata: {
      auto value=api::metadata::encode(u.path,u.initialized.load(),u.metadata,u.configuredGeneration,u.host ? u.host->installedGeneration() : 0,u.controlSession);
      return put(data,size,value);
    }
    case api::organPath: {
      CFStringRef value=CFStringCreateWithCString(kCFAllocatorDefault,u.path.c_str(),kCFStringEncodingUTF8);
      if(!value)return kAudioUnitErr_FailedInitialization;return put(data,size,value);
    }
    default:return kAudioUnitErr_InvalidProperty;
    }
  });
}
bool supported(const AudioStreamBasicDescription &f) noexcept {
  return std::isfinite(f.mSampleRate) && f.mSampleRate>=8000 && f.mSampleRate<=192000 && std::floor(f.mSampleRate)==f.mSampleRate &&
    f.mFormatID==kAudioFormatLinearPCM && f.mFormatFlags==(kAudioFormatFlagIsFloat|kAudioFormatFlagIsPacked|kAudioFormatFlagIsNonInterleaved) &&
    f.mChannelsPerFrame==2 && f.mBitsPerChannel==32 && f.mBytesPerFrame==4 && f.mFramesPerPacket==1 && f.mBytesPerPacket==4 && !f.mReserved;
}
bool readLoadToken(CFTypeRef value,std::string &token) {
  if(!value || CFGetTypeID(value)!=CFStringGetTypeID())return false;
  char buffer[129]{};if(!CFStringGetCString(static_cast<CFStringRef>(value),buffer,sizeof(buffer),kCFStringEncodingUTF8))return false;
  token=buffer;if(token.empty() || token.size()!=std::size_t(CFStringGetLength(static_cast<CFStringRef>(value))))return false;
  return std::all_of(token.begin(),token.end(),[](unsigned char c){return c>32 && c<127;});
}
OSStatus setProperty(void *self,AudioUnitPropertyID id,AudioUnitScope scope,AudioUnitElement element,
                     const void *data,UInt32 size) noexcept {
  const auto result=guard([&]() -> OSStatus {
    UInt32 bytes;Boolean writable;auto status=propertyInfo(self,id,scope,element,&bytes,&writable);if(status)return status;
    if(!writable)return kAudioUnitErr_PropertyNotWritable;
    if(!data || size!=bytes)return kAudioUnitErr_InvalidPropertyValue;
    auto &u=unit(self);const bool live=u.initialized.load(std::memory_order_acquire);
    if(id==api::switchEvent) {
      api::SwitchEvent e;std::memcpy(&e,data,sizeof(e));
      if(!e.number || e.enabled>1)return kAudioUnitErr_InvalidPropertyValue;
      return u.enqueue({e.offset,HostEventType::Switch,e.number,e.enabled,0});
    }
    std::lock_guard configuration(u.configurationMutex);
    if(id==kAudioUnitProperty_OfflineRender) {
      UInt32 value;std::memcpy(&value,data,sizeof(value));
      u.offlineRender.store(value ? 1u : 0u,std::memory_order_relaxed);return noErr;
    }
    if(id==kAudioUnitProperty_PresentPreset) {
      AUPreset preset;std::memcpy(&preset,data,sizeof(preset));std::string name;
      if(preset.presetNumber>=0 || !api::state::readText(preset.presetName,name))return kAudioUnitErr_InvalidPropertyValue;
      u.presetName=std::move(name);return noErr;
    }
    if(id==api::asyncOrganRequest) {
      CFDictionaryRef value;std::memcpy(&value,data,sizeof(value));
      if(!value || CFGetTypeID(value)!=CFDictionaryGetTypeID())return kAudioUnitErr_InvalidPropertyValue;
      std::string path,token;
      if(!api::state::readPath(CFDictionaryGetValue(value,CFSTR("Path")),path) || !readLoadToken(CFDictionaryGetValue(value,CFSTR("Token")),token))return kAudioUnitErr_InvalidPropertyValue;
      if(u.loadJob && token==u.loadJob->token)return kAudioUnitErr_InvalidPropertyValue;
      return u.startLoad(std::move(path),std::move(token));
    }
    if(id==api::cancelAsyncLoad) {
      CFStringRef value;std::memcpy(&value,data,sizeof(value));std::string token;
      if(!readLoadToken(value,token))return kAudioUnitErr_InvalidPropertyValue;
      if(!u.loadJob || token!=u.loadJob->token || (u.loadJob->phase!=Unit::LoadPhase::Queued && u.loadJob->phase!=Unit::LoadPhase::Preparing))return kAudioUnitErr_CannotDoInCurrentContext;
      u.invalidateLoad();return noErr;
    }
    if(id==api::boundMidiRouting) {
      api::BoundMidiRouting route;
      std::memcpy(&route,data,sizeof(route));
      if(!route.session || !route.generation || route.channel>=16 || route.reserved ||
         route.manual<-1 || route.enclosure<-1)return kAudioUnitErr_InvalidPropertyValue;
      if(!live || route.session!=u.controlSession || route.generation!=u.configuredGeneration ||
         !u.metadata || route.generation!=u.host->installedGeneration())return kAudioUnitErr_CannotDoInCurrentContext;
      const bool manualExists=route.manual==-1 || std::any_of(u.metadata->manuals.begin(),u.metadata->manuals.end(),
        [&](const auto &manual){return manual.index==unsigned(route.manual);});
      if(!manualExists || (route.enclosure>=0 && unsigned(route.enclosure)>=u.metadata->enclosures.size()))
        return kAudioUnitErr_InvalidPropertyValue;
      const auto status=u.host->updateMidiRouting(route.generation,route.channel,route.manual,route.enclosure);
      if(status!=HostStatus::Ok)return kAudioUnitErr_CannotDoInCurrentContext;
      u.invalidateLoad();
      u.routing.manual[route.channel]=route.manual;
      u.routing.enclosure[route.channel]=route.enclosure;
      return noErr;
    }
    if(id==api::boundControlEvent) {
      if(!live)return kAudioUnitErr_Uninitialized;
      api::BoundControlEvent e;std::memcpy(&e,data,sizeof(e));
      if(!e.session || !e.generation || e.kind>api::couplerControl || e.offset>=u.maxFrames)return kAudioUnitErr_InvalidPropertyValue;
      if(e.session!=u.controlSession || e.generation!=u.configuredGeneration || !u.metadata ||
         e.generation!=u.host->installedGeneration())return kAudioUnitErr_CannotDoInCurrentContext;
      HostEventType type=HostEventType::Expression;
      if(e.kind==api::switchControl) {
        type=HostEventType::Switch;
        if(!e.index || e.index>u.metadata->switches.size() || e.value>1 || u.metadata->switches[e.index-1].readOnly)return kAudioUnitErr_InvalidPropertyValue;
      } else if(e.kind==api::stopControl) {
        type=HostEventType::Stop;
        if(e.index>=u.metadata->stops.size() || e.value>1 || u.metadata->stops[e.index].readOnly)return kAudioUnitErr_InvalidPropertyValue;
      } else if(e.kind==api::couplerControl) {
        type=HostEventType::Coupler;
        if(e.index>=u.metadata->couplers.size() || e.value>1 || u.metadata->couplers[e.index].readOnly)return kAudioUnitErr_InvalidPropertyValue;
      } else if(e.index>=u.metadata->enclosures.size() || e.value>127)return kAudioUnitErr_InvalidPropertyValue;
      return u.enqueue({e.offset,type,e.index,e.value,0,e.generation});
    }
    if(id==kAudioUnitProperty_ClassInfo || id==kAudioUnitProperty_ClassInfoFromDocument) {
      CFDictionaryRef value;std::memcpy(&value,data,sizeof(value));api::state::Configuration next;
      if(!api::state::decode(value,next))return kAudioUnitErr_InvalidPropertyValue;
      const auto status=u.configure(std::move(next.path),next.routing,std::move(next.registration),std::move(next.identity));
      if(!status){u.presetName=std::move(next.name);++u.stateRestoreRevision;}return status;
    }
    if(id==api::collectRetired) {
      UInt32 value;std::memcpy(&value,data,sizeof(value));if(value!=1)return kAudioUnitErr_InvalidPropertyValue;
      if(u.host)u.host->collectRetired();return noErr;
    }
    if(id==api::organPath) {
      CFStringRef value;std::memcpy(&value,data,sizeof(value));
      std::string path;if(!api::state::readPath(value,path))return kAudioUnitErr_InvalidPropertyValue;
      return u.configure(std::move(path),u.routing);
    }
    if(live)return kAudioUnitErr_Initialized;
    if(id==kAudioUnitProperty_StreamFormat) {
      AudioStreamBasicDescription f;std::memcpy(&f,data,sizeof(f));if(!supported(f))return kAudioUnitErr_FormatNotSupported;
      u.invalidateLoad();u.format=f;u.latencySeconds.store(Float64(api::engineBlockFrames)/f.mSampleRate,std::memory_order_relaxed);return noErr;
    }
    if(id==kAudioUnitProperty_SampleRate) {
      Float64 rate;std::memcpy(&rate,data,sizeof(rate));auto f=u.format;f.mSampleRate=rate;
      if(!supported(f))return kAudioUnitErr_FormatNotSupported;u.invalidateLoad();u.format=f;u.latencySeconds.store(Float64(api::engineBlockFrames)/f.mSampleRate,std::memory_order_relaxed);return noErr;
    }
    if(id==kAudioUnitProperty_MaximumFramesPerSlice) {
      UInt32 frames;std::memcpy(&frames,data,sizeof(frames));
      if(!frames || frames>api::maximumFrames)return kAudioUnitErr_InvalidPropertyValue;u.invalidateLoad();u.maxFrames=frames;return noErr;
    }
    if(id==api::midiRouting) {
      api::Routing r;std::memcpy(&r,data,sizeof(r));
      if(!api::state::validRouting(r))return kAudioUnitErr_InvalidPropertyValue;
      u.invalidateLoad();u.routing=r;return noErr;
    }
    return kAudioUnitErr_InvalidProperty;
  });
  if(!result && (id==kAudioUnitProperty_OfflineRender || id==kAudioUnitProperty_MaximumFramesPerSlice || id==kAudioUnitProperty_StreamFormat || id==kAudioUnitProperty_SampleRate || id==kAudioUnitProperty_PresentPreset))
    return guard([&]() -> OSStatus {unit(self).notifications.synchronize();return noErr;});
  return result;
}
OSStatus midi(void *self,UInt32 status,UInt32 d1,UInt32 d2,UInt32 offset) noexcept {
  if(status<0x80 || status>=0xf0 || d1>127 || d2>127)return kAudioUnitErr_InvalidPropertyValue;
  return unit(self).enqueue({offset,HostEventType::Midi,status,d1,d2});
}
OSStatus reset(void *self,AudioUnitScope scope,AudioUnitElement element) noexcept {
  if(element)return kAudioUnitErr_InvalidElement;
  if(scope!=kAudioUnitScope_Global && scope!=kAudioUnitScope_Output)return kAudioUnitErr_InvalidScope;
  auto &u=unit(self);if(!u.initialized.load(std::memory_order_acquire))return kAudioUnitErr_Uninitialized;
  u.clearEvents();const auto status=u.host->reset();
  return status==HostStatus::Ok || status==HostStatus::NotLoaded ? OSStatus(noErr) : OSStatus(kAudioUnitErr_CannotDoInCurrentContext);
}
OSStatus renderCore(void *self,AudioUnitRenderActionFlags *flags,const AudioTimeStamp *time,
                UInt32 bus,UInt32 frames,AudioBufferList *data,api::RenderNotifications::Frame &notifiers) noexcept {
  auto &u=unit(self);
  auto fail=[&](OSStatus e){u.lastError.store(e,std::memory_order_relaxed);return e;};
  if(!u.initialized.load(std::memory_order_acquire))return fail(kAudioUnitErr_Uninitialized);
  if(bus)return fail(kAudioUnitErr_InvalidElement);
  if(frames>u.maxFrames)return fail(kAudioUnitErr_TooManyFramesToProcess);
  if(!frames){notifiers.notify((*flags&~(kAudioUnitRenderAction_PreRender|kAudioUnitRenderAction_PostRender|kAudioUnitRenderAction_PostRenderError))|kAudioUnitRenderAction_PreRender,time,bus,frames,data);return noErr;}
  if(!time || !(time->mFlags&kAudioTimeStampSampleTimeValid) || !std::isfinite(time->mSampleTime) || !data || data->mNumberBuffers!=2)
    return fail(kAudioUnitErr_InvalidPropertyValue);
  const auto bytes=frames*sizeof(float);
  float *internal[2]{u.output.data(),u.output.data()+u.maxFrames},*dest[2];
  auto validate=[&]() noexcept {
    if(data->mNumberBuffers!=2)return false;
    for(unsigned ch=0;ch<2;++ch){const auto &buffer=data->mBuffers[ch];
      if(buffer.mNumberChannels!=1 || (buffer.mData && buffer.mDataByteSize<bytes))return false;
      dest[ch]=buffer.mData ? static_cast<float *>(buffer.mData) : internal[ch];
      if(reinterpret_cast<std::uintptr_t>(dest[ch])%alignof(float))return false;
      for(unsigned n=0;n<2;++n)
        if(dest[ch]!=internal[ch] && api::overlaps(dest[ch],bytes,internal[n],u.maxFrames*sizeof(float)))return false;
    }
    return !api::overlaps(dest[0],bytes,dest[1],bytes);
  };
  if(!validate())return fail(kAudioUnitErr_InvalidPropertyValue);
  if(u.cached && time->mSampleTime==u.lastTime && frames!=u.lastFrames)return fail(kAudioUnitErr_InvalidPropertyValue);
  notifiers.notify((*flags&~(kAudioUnitRenderAction_PreRender|kAudioUnitRenderAction_PostRender|kAudioUnitRenderAction_PostRenderError))|kAudioUnitRenderAction_PreRender,time,bus,frames,data);
  // Callbacks receive mutable buffers. Revalidate before using their pointers.
  if(!validate())return fail(kAudioUnitErr_InvalidPropertyValue);
  OSStatus result=noErr;
  if(!u.cached || time->mSampleTime!=u.lastTime) {
    api::QueuedEvent incoming;const auto epoch=u.epoch.load(std::memory_order_acquire);
    for(unsigned n=0;n<api::eventCapacity && u.queue.pop(incoming);++n) {
      if(incoming.epoch!=epoch)u.queue.release(1);
      else u.pending[u.pendingCount++]=incoming;
    }
    std::sort(u.pending.begin(),u.pending.begin()+u.pendingCount,[](const auto &a,const auto &b) noexcept {
      return a.event.frameOffset!=b.event.frameOffset ? a.event.frameOffset<b.event.frameOffset : a.order<b.order;
    });
    unsigned count=0;while(count<u.pendingCount && u.pending[count].event.frameOffset<frames){u.due[count]=u.pending[count].event;++count;}
    const auto status=u.host->process(internal[0],internal[1],frames,{u.due.data(),count});
    u.diagnostics.rendered(frames,u.host->installedGeneration(),u.host->voiceStatistics());
    if(status!=HostStatus::Ok && status!=HostStatus::NotLoaded) {
      std::fill_n(internal[0],frames,0);std::fill_n(internal[1],frames,0);u.clearEvents();
      result=fail(status==HostStatus::Faulted ? kAudioUnitErr_CannotDoInCurrentContext : kAudioUnitErr_InvalidPropertyValue);
    } else {
      for(unsigned n=count;n<u.pendingCount;++n) {u.pending[n-count]=u.pending[n];u.pending[n-count].event.frameOffset-=frames;}
      u.pendingCount-=count;u.queue.release(count);u.cached=true;u.lastTime=time->mSampleTime;u.lastFrames=frames;
    }
    u.silent=std::all_of(internal[0],internal[0]+frames,[](float x){return x==0;}) &&
      std::all_of(internal[1],internal[1]+frames,[](float x){return x==0;});
  }
  for(unsigned ch=0;ch<2;++ch) {
    if(dest[ch]!=internal[ch])std::memcpy(dest[ch],internal[ch],bytes);
    data->mBuffers[ch].mData=dest[ch];data->mBuffers[ch].mDataByteSize=UInt32(bytes);
  }
  if(flags) {if(u.silent)*flags|=kAudioUnitRenderAction_OutputIsSilence;else *flags&=~kAudioUnitRenderAction_OutputIsSilence;}
  return result;
}
OSStatus render(void *self,AudioUnitRenderActionFlags *flags,const AudioTimeStamp *time,
                UInt32 bus,UInt32 frames,AudioBufferList *data) noexcept {
  auto &u=unit(self);
  if(api::RenderNotifications::Frame::contains(u.renderNotifications)){
    u.diagnostics.failed(kAudioUnitErr_CannotDoInCurrentContext);return kAudioUnitErr_CannotDoInCurrentContext;
  }
  api::RenderNotifications::Frame notifiers(u.renderNotifications);
  AudioUnitRenderActionFlags local=flags ? *flags : 0;
  constexpr auto stages=kAudioUnitRenderAction_PreRender|kAudioUnitRenderAction_PostRender|kAudioUnitRenderAction_PostRenderError;
  local&=~stages;
  const auto result=renderCore(self,&local,time,bus,frames,data,notifiers);
  if(result)u.diagnostics.failed(result);
  if(flags)*flags=local;
  // Early argument errors have no pre callback. Post callbacks receive the
  // error flag and must not inspect the invalid audio buffers on that path.
  notifiers.notify((local&~stages)|kAudioUnitRenderAction_PostRender|(result ? kAudioUnitRenderAction_PostRenderError : 0),time,bus,frames,data);
  return result;
}
OSStatus addRenderNotify(void *self,AURenderCallback proc,void *data) noexcept {
  return guard([&]{return unit(self).renderNotifications.add(proc,data);});
}
OSStatus removeRenderNotify(void *self,AURenderCallback proc,void *data) noexcept {
  return guard([&]{return unit(self).renderNotifications.remove(proc,data);});
}
OSStatus getParameter(void *,AudioUnitParameterID,AudioUnitScope,AudioUnitElement,AudioUnitParameterValue *) noexcept {return kAudioUnitErr_InvalidParameter;}
OSStatus addPropertyListener(void *self,AudioUnitPropertyID id,AudioUnitPropertyListenerProc proc,void *data) noexcept {
  return guard([&]{auto &u=unit(self);return u.notifications.add(u.instance,id,proc,data);});
}
OSStatus removePropertyListener(void *self,AudioUnitPropertyID id,AudioUnitPropertyListenerProc proc) noexcept {
  return guard([&]{return unit(self).notifications.remove(id,proc,nullptr,false);});
}
OSStatus removePropertyListenerWithUserData(void *self,AudioUnitPropertyID id,AudioUnitPropertyListenerProc proc,void *data) noexcept {
  return guard([&]{return unit(self).notifications.remove(id,proc,data,true);});
}
OSStatus setParameter(void *,AudioUnitParameterID,AudioUnitScope,AudioUnitElement,AudioUnitParameterValue,UInt32) noexcept {return kAudioUnitErr_InvalidParameter;}
OSStatus schedule(void *,const AudioUnitParameterEvent *,UInt32 count) noexcept {return count ? OSStatus(kAudioUnitErr_InvalidParameter) : OSStatus(noErr);}
AudioComponentMethod lookup(SInt16 selector) noexcept {
  switch(selector) {
#define METHOD(key,fn) case key:return reinterpret_cast<AudioComponentMethod>(fn)
  METHOD(kAudioUnitInitializeSelect,initialize);METHOD(kAudioUnitUninitializeSelect,uninitialize);
  METHOD(kAudioUnitGetPropertyInfoSelect,propertyInfo);METHOD(kAudioUnitGetPropertySelect,getProperty);METHOD(kAudioUnitSetPropertySelect,setProperty);
  METHOD(kAudioUnitAddPropertyListenerSelect,addPropertyListener);METHOD(kAudioUnitRemovePropertyListenerSelect,removePropertyListener);METHOD(kAudioUnitRemovePropertyListenerWithUserDataSelect,removePropertyListenerWithUserData);
  METHOD(kAudioUnitAddRenderNotifySelect,addRenderNotify);METHOD(kAudioUnitRemoveRenderNotifySelect,removeRenderNotify);
  METHOD(kAudioUnitRenderSelect,render);METHOD(kAudioUnitResetSelect,reset);METHOD(kMusicDeviceMIDIEventSelect,midi);
  METHOD(kAudioUnitGetParameterSelect,getParameter);METHOD(kAudioUnitSetParameterSelect,setParameter);METHOD(kAudioUnitScheduleParametersSelect,schedule);
#undef METHOD
  default:return nullptr;
  }
}
}
extern "C" __attribute__((visibility("default"))) AudioComponentPlugInInterface *PetitOrgueFactory(const AudioComponentDescription *description) noexcept {
  if(!description || description->componentType!=api::description.componentType ||
     description->componentSubType!=api::description.componentSubType || description->componentManufacturer!=api::description.componentManufacturer)return nullptr;
  auto *plugin=new(std::nothrow) PlugIn{{open,close,lookup,nullptr},nullptr};return plugin ? &plugin->interface : nullptr;
}
