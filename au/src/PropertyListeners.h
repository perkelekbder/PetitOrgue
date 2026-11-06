// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "PetitOrgueAU.h"
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace petitorgue::au {
// One control-side observer/dispatcher. No API below is called by rendering.
// Callbacks run outside both registry and configuration locks. External removal
// drains in-flight calls; removal from a callback disables subsequent calls.
class PropertyListeners {
public:
  using Mask=std::uint64_t;
  static constexpr AudioUnitPropertyID properties[]={
    kAudioUnitProperty_ClassInfo,kAudioUnitProperty_ClassInfoFromDocument,
    organPath,midiRouting,organMetadata,installedGeneration,asyncLoadStatus,
    kAudioUnitProperty_SampleRate,kAudioUnitProperty_StreamFormat,
    kAudioUnitProperty_MaximumFramesPerSlice,kAudioUnitProperty_LastRenderError,
    kAudioUnitProperty_ParameterList,kAudioUnitProperty_Latency,kAudioUnitProperty_TailTime,
    kMusicDeviceProperty_InstrumentCount,kAudioUnitProperty_CocoaUI,
    kAudioUnitProperty_ElementCount,kAudioUnitProperty_PresentPreset,kAudioUnitProperty_OfflineRender
  };
  static constexpr Mask bit(AudioUnitPropertyID id) noexcept {
    for(unsigned n=0;n<std::size(properties);++n)if(properties[n]==id)return Mask{1}<<n;
    return 0;
  }
  explicit PropertyListeners(std::function<Mask()> observe):observe_(std::move(observe)){}
  ~PropertyListeners(){stop();}
  OSStatus add(AudioUnit instance,AudioUnitPropertyID id,AudioUnitPropertyListenerProc proc,void *data) {
    if(!proc)return kAudio_ParamError;if(!bit(id))return kAudioUnitErr_InvalidProperty;
    auto entry=std::make_shared<Entry>();entry->id=id;entry->proc=proc;entry->data=data;
    std::lock_guard lock(mutex_);if(stopping_)return kAudioUnitErr_CannotDoInCurrentContext;
    // Establish a baseline before arming the first subscriber. Registration
    // itself is not a property change and must not dirty a loaded project.
    if(entries_.empty())observe_();
    instance_=instance;entries_.push_back(entry);
    if(!thread_.joinable())try{thread_=std::thread([this]{run();});}catch(...){entries_.pop_back();throw;}
    return noErr;
  }
  OSStatus remove(AudioUnitPropertyID id,AudioUnitPropertyListenerProc proc,void *data,bool matchData) {
    if(!proc)return kAudio_ParamError;
    std::unique_lock lock(mutex_);std::vector<std::shared_ptr<Entry>> removed;
    for(auto &e:entries_)if(e->id==id && e->proc==proc && (!matchData || e->data==data)){e->active=false;removed.push_back(e);}
    std::erase_if(entries_,[](const auto &e){return !e->active;});
    if(std::this_thread::get_id()!=thread_.get_id())
      wake_.wait(lock,[&]{return std::all_of(removed.begin(),removed.end(),[](const auto &e){return !e->inFlight;}) &&
        (!executing_ || executing_->id!=id || executing_->proc!=proc || (matchData && executing_->data!=data) || !executing_->inFlight);});
    return noErr;
  }
  void stop() noexcept {
    {std::lock_guard lock(mutex_);stopping_=true;for(auto &e:entries_)e->active=false;wake_.notify_all();}
    // Host disposal must occur outside a listener callback, after other host
    // calls quiesce. Joining guarantees no callback survives instance disposal.
    if(thread_.joinable())thread_.join();
  }
  // Standard format/preset setters require their notification before returning.
  // Reentrant writes from a callback are observed on the next control tick.
  void synchronize() {
    std::unique_lock lock(mutex_);
    if(!thread_.joinable() || stopping_ || entries_.empty() || std::this_thread::get_id()==thread_.get_id())return;
    const auto request=++requested_;wake_.notify_all();
    wake_.wait(lock,[&]{return stopping_ || completed_>=request;});
  }
private:
  struct Entry {AudioUnitPropertyID id=0;AudioUnitPropertyListenerProc proc=nullptr;void *data=nullptr;bool active=true;unsigned inFlight=0;};
  std::mutex mutex_;
  std::condition_variable wake_;
  std::vector<std::shared_ptr<Entry>> entries_;
  std::shared_ptr<Entry> executing_;
  std::thread thread_;
  AudioUnit instance_=nullptr;
  bool stopping_=false;
  std::uint64_t requested_=0,completed_=0;
  std::function<Mask()> observe_;
  void run() noexcept {
    Mask pending=0;
    for(;;)try {
      std::vector<std::shared_ptr<Entry>> snapshot;
      std::uint64_t request=0;
      {
        std::unique_lock lock(mutex_);wake_.wait_for(lock,std::chrono::milliseconds(20),[&]{return stopping_ || requested_>completed_;});
        if(stopping_)return;request=requested_;
        snapshot=entries_;
      }
      if(!snapshot.empty())pending|=observe_();
      const auto changes=pending;pending=0;
      for(auto &e:snapshot) {
        AudioUnit instance;
        {std::lock_guard lock(mutex_);if(stopping_)return;if(!e->active || !(changes&bit(e->id)))continue;++e->inFlight;executing_=e;instance=instance_;}
        const auto scope=(e->id==kAudioUnitProperty_StreamFormat || e->id==kAudioUnitProperty_SampleRate) ? kAudioUnitScope_Output : kAudioUnitScope_Global;
        try{e->proc(e->data,instance,e->id,scope,0);}catch(...){} // C callbacks must not throw.
        {std::lock_guard lock(mutex_);--e->inFlight;executing_.reset();wake_.notify_all();}
      }
      {std::lock_guard lock(mutex_);completed_=request;wake_.notify_all();}
    }catch(...){/* Allocation/observer failure: retry on the next control tick. */}
  }
};
}
