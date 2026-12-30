// SPDX-License-Identifier: GPL-2.0-or-later
#include "petitorgue/Engine.h"
#include "RuntimeContext.h"
#include "ConsoleLayout.h"
#include "SampleMemory.h"
#include <algorithm>
#include <cstdint>
#include <cerrno>
#include <fstream>
#include <system_error>
#include <stdexcept>
#include <vector>
#include "config/GOConfig.h"
#include "config/GOConfigFileReader.h"
#include "config/GOConfigReaderDB.h"
#include "GOMemoryPool.h"
#include "GOAlloc.h"
#include "archive/GOArchive.h"
#include "loader/GOFileStore.h"
#include "model/GOOrganModel.h"
#include "model/GOCacheObject.h"
#include "model/GOEnclosure.h"
#include "model/GOManual.h"
#include "model/GORank.h"
#include "model/GOSoundingPipe.h"
#include <bit>
#include "model/GOSwitch.h"
#include "model/GOStop.h"
#include "model/GOCoupler.h"
#include "model/GOWindchest.h"
#include "model/GOOrganLifecycleListener.h"
#include "sound/GOSoundOrganEngine.h"
#include "sound/buffer/GOSoundBufferPlanarMutable.h"

namespace petitorgue {
namespace {
class Model : public GOOrganModel {
public:
  using GOOrganModel::GOOrganModel;
  ~Model() { Cleanup(); }
  void tune(const GOTemperament &t) { for (auto rank : m_ranks) rank->SetTemperament(t); }
};
}

struct Engine::Impl {
  GOConfig config{"petit-orgue-engine", ""};
  GOMemoryPool memory;
  GOFileStore files{config};
  Model model{config};
  GOSoundOrganEngine sound{model, memory};
  RenderSettings settings;
  runtime::Context context;
  runtime::Context *callContext() { return settings.mode!=RenderMode::Reference ? &context : nullptr; }
  std::vector<float> scratch;
  std::vector<ConsolePanelInfo> panels;
  std::vector<GOStop *> stops;
  std::vector<GOCoupler *> couplers;
  runtime::SampleMemory sampleMemory; // Destroy before the sample pool and model.
  ~Impl() {
    if (sound.IsStreaming()) sound.SetStreaming(false);
    if (sound.IsUsed()) sound.SetUsed(false);
    if (sound.IsWorking()) sound.StopEngine();
    model.GOSoundSamplerPlayerProxy::Disconnect();
    if (!sound.IsIdle()) sound.DestroyEngine();
  }
  void load(const std::filesystem::path &path, const RenderSettings &s,LoadControl *control) {
    const auto check=[&]{if(control)control->check();};
    const auto step=[&]{if(control)control->completed.fetch_add(1,std::memory_order_relaxed);check();};
    check();
    settings = s;
    runtime::prepare();
    context.randomState=s.randomSeed;
    context.precise=s.mode==RenderMode::SampleAccurate;
    runtime::Scope scope(callContext());
    config.RandomizeSpeaking(false);
    config.ManageCache(false);
    config.SetAudioGroups({"Main"});
    // Read ODF directly. Do not auto-import desktop CMB/global preferences or
    // resolve per-user cache/settings paths as part of a plug-in load.
    // Capture the OS failure before wx logging can obscure errno (for example,
    // a host denied access to a protected sample-set directory).
    {std::ifstream readable(path,std::ios::binary);
      if(!readable){const auto error=errno;throw std::runtime_error("Cannot read organ definition: " + path.string() + ": " + std::error_code(error,std::generic_category()).message());}}
    GOConfigFileReader odf;
    if (!odf.Read(wxString(path.string()))) throw std::runtime_error("Cannot read organ definition: " + path.string());
    GOConfigReaderDB database;
    database.ReadData(odf, ODFSetting, false);
    GOConfigReader reader(database);
    files.SetDirectory(path.parent_path().string());
    model.Load(reader);
    panels=consoleLayout(path,odf.GetContent());
    check();
    if(control){control->total.store(2*model.GetCacheObjects().size()+3,std::memory_order_relaxed);step();}
    // Internal enclosure ordering follows GOOrganController: ODF enclosures,
    // master, then each real windchest. No metronome/device/controller needed.
    auto *master = new GOEnclosure(model);
    master->Init(reader, "SetterMasterVolume", "Master", 127);
    model.AddEnclosure(master);
    for (unsigned i=0; i<model.GetWindchestCount(); ++i) {
      auto *wind = model.GetWindchest(i);
      auto *enclosure = new GOEnclosure(model);
      enclosure->Init(reader, wxString::Format("SetterMaster%03d",i+1), wind->GetName(),127);
      model.AddEnclosure(enclosure);
      wind->AddEnclosure(master); wind->AddEnclosure(enclosure);
    }
    model.LoadCmbButtons(reader);
    for(unsigned m=model.GetFirstManualIndex();m<model.GetODFManualCount();++m) {
      auto *manual=model.GetManual(m);
      for(unsigned n=0;n<manual->GetStopCount();++n)stops.push_back(manual->GetStop(n));
      for(unsigned n=0;n<manual->GetODFCouplerCount();++n)couplers.push_back(manual->GetCoupler(n));
    }
    for (auto object : model.GetCacheObjects()) {
      check();
      if (!object->InitWithoutExc())
        throw std::runtime_error(object->GetLoadError().ToStdString());
      step();
    }
    for (auto object : model.GetCacheObjects()) {
      check();
      if (!object->LoadFromFileWithoutExc(files,memory))
        throw std::runtime_error(object->GetLoadError().ToStdString());
      step();
    }
    model.tune(config.GetTemperaments().GetTemperament(""));
    step();
    scratch.resize(s.blockFrames*2);
    sound.SetNAuxThreads(0);
    sound.SetGain(s.gainDb);
    sound.SetHardPolyphony(s.voiceLimit);
    sound.SetPolyphonyLimiting(false);
    sound.SetRandomizeSpeaking(false);
    sound.SetInterpolationType(GOSoundResample::GO_POLYPHASE_INTERPOLATION);
    sound.BuildEngine(GOSoundOrganEngine::createDefaultOutputConfigs(),s.blockFrames,s.sampleRate);
    model.GOSoundSamplerPlayerProxy::Connect(&sound.GetSamplerPlayer());
    sound.StartEngine(); sound.SetUsed(true); sound.SetStreaming(true);
    for (auto listener : model.GetLifecycleListeners()) listener->PreparePlayback();
    for (auto listener : model.GetLifecycleListeners()) listener->StartPlayback();
    if(s.mode!=RenderMode::Reference)sampleMemory.prepare(context.samplePool,context.samplePoolBytes,control);
    step();
  }
};

Engine::Engine() = default;
Engine::~Engine() = default;
void Engine::load(const std::filesystem::path &path, const RenderSettings &s,LoadControl *control) {
  if (s.sampleRate < 1000 || s.sampleRate > 192000 || !s.blockFrames || s.blockFrames > 2048 ||
      !s.voiceLimit || s.voiceLimit > 100000 || s.gainDb < -120 || s.gainDb > 20 ||
      !s.randomSeed || s.randomSeed>=2147483647u ||
      (s.mode!=RenderMode::SingleOwner && s.mode!=RenderMode::Reference && s.mode!=RenderMode::SampleAccurate) ||
      (s.mode==RenderMode::SampleAccurate && s.blockFrames!=1))
    throw std::invalid_argument("Unsupported render settings");
  try {
    auto pending = std::make_unique<Impl>();
    pending->load(std::filesystem::absolute(path),s,control);
    impl_ = std::move(pending);
  }
  catch (const wxString &e) { throw std::runtime_error(e.ToStdString()); }
  catch (const GOOutOfMemory &) { throw std::bad_alloc(); }
}
void Engine::unload() noexcept { impl_.reset(); }
bool Engine::loaded() const noexcept { return bool(impl_); }
Engine::Impl &Engine::requireLoaded() const {
  if (!impl_) throw std::logic_error("No organ loaded");
  return *impl_;
}
SampleMemoryInfo Engine::refreshSampleMemory() {
  auto &i=requireLoaded();
  if(i.sampleMemory.residentBytes()!=i.context.samplePoolBytes)
    i.sampleMemory.prepare(i.context.samplePool,i.context.samplePoolBytes,nullptr);
  SampleMemoryInfo info{i.memory.GetAllocSize(),i.sampleMemory.residentBytes(),i.sampleMemory.status()};
  if(info.residentBytes && info.residentBytes<info.allocatedBytes)info.status="Partial";
  return info;
}
std::string Engine::organName() const { return requireLoaded().model.GetOrganName().ToStdString(); }
InstrumentInfo Engine::instrumentInfo() const {
  auto &model=requireLoaded().model;InstrumentInfo info;
  // Convolution reverb is disabled in this extracted graph. All ranks,
  // including effects, contribute their complete release/one-shot duration.
  for(unsigned r=0;r<model.GetRankCount();++r) {
    const auto *rank=model.GetRank(r);
    for(unsigned n=0;n<rank->GetPipeCount();++n)
      if(const auto *pipe=dynamic_cast<const GOSoundingPipe *>(rank->GetPipe(n))) {
        const auto tail=pipe->GetTailSeconds();
        if((std::bit_cast<std::uint64_t>(tail)&0x7ff0000000000000ULL)==0x7ff0000000000000ULL || tail<0)throw std::runtime_error("Invalid sample tail estimate");
        info.tailSeconds=std::max(info.tailSeconds,tail);
      }
  }
  // One second of conservative scheduling/decoder/filter-drain allowance.
  // Continuous enabled effect sounds can still require explicit user silence.
  if(info.tailSeconds>0)info.tailSeconds+=1;
  info.sampleMemoryBytes=requireLoaded().memory.GetAllocSize();
  info.residentSampleBytes=requireLoaded().sampleMemory.residentBytes();
  info.sampleMemoryStatus=requireLoaded().sampleMemory.status();
  if(info.residentSampleBytes && info.residentSampleBytes<info.sampleMemoryBytes)info.sampleMemoryStatus="Partial";
  info.panels=requireLoaded().panels;
  info.name=model.GetOrganName().ToStdString(wxConvUTF8);
  for(unsigned n=model.GetFirstManualIndex();n<model.GetODFManualCount();++n) {
    auto *m=model.GetManual(n);
    info.manuals.push_back({n,m->GetFirstAccessibleKeyMIDINoteNumber(),m->GetNumberOfAccessibleKeys(),m->GetName().ToStdString(wxConvUTF8)});
    for(unsigned s=0;s<m->GetStopCount();++s) {
      auto *stop=m->GetStop(s);
      info.stops.push_back({unsigned(info.stops.size()),n,s+1,stop->GetName().ToStdString(wxConvUTF8),stop->IsReadOnly()});
    }
    for(unsigned c=0;c<m->GetODFCouplerCount();++c) {
      auto *coupler=m->GetCoupler(c);
      info.couplers.push_back({unsigned(info.couplers.size()),n,c+1,
        coupler->GetName().ToStdString(wxConvUTF8),coupler->IsReadOnly()});
    }
  }
  for(unsigned n=0;n<model.GetSwitchCount();++n) {
    auto *s=model.GetSwitch(n);
    info.switches.push_back({n+1,s->GetName().ToStdString(wxConvUTF8),s->IsReadOnly(),s->GetAssociatedManualN()});
  }
  for(unsigned n=0;n<model.GetEnclosureCount();++n)
    info.enclosures.push_back({n,model.GetEnclosureElement(n)->GetName().ToStdString(wxConvUTF8),n>=model.GetODFEnclosureCount()});
  return info;
}
unsigned Engine::manualCount() const { return requireLoaded().model.GetODFManualCount(); }
unsigned Engine::firstManual() const { return requireLoaded().model.GetFirstManualIndex(); }
unsigned Engine::switchCount() const { return requireLoaded().model.GetSwitchCount(); }
unsigned Engine::enclosureCount() const { return requireLoaded().model.GetEnclosureCount(); }
unsigned Engine::stopCount() const {return requireLoaded().stops.size();}
void Engine::setStop(unsigned index,bool enabled) {
  auto &i=requireLoaded();runtime::Scope scope(i.callContext());
  if(index>=i.stops.size() || i.stops[index]->IsReadOnly())throw std::invalid_argument("Invalid or derived stop");
  i.stops[index]->SetButtonState(enabled);
}
unsigned Engine::couplerCount() const {return requireLoaded().couplers.size();}
bool Engine::writableCoupler(unsigned index) const {
  const auto &couplers=requireLoaded().couplers;
  return index<couplers.size() && !couplers[index]->IsReadOnly();
}
void Engine::setCoupler(unsigned index,bool enabled) {
  auto &i=requireLoaded();
  if(!writableCoupler(index))throw std::invalid_argument("Invalid or derived coupler");
  runtime::Scope scope(i.callContext());
  i.couplers[index]->SetButtonState(enabled);
}
bool Engine::readRegistration(std::span<std::uint8_t> switches,std::span<std::uint8_t> expression,std::span<std::uint8_t> stops,std::span<std::uint8_t> couplers) const noexcept {
  if(!impl_ || switches.size()!=impl_->model.GetSwitchCount() || expression.size()!=impl_->model.GetEnclosureCount())return false;
  if(!stops.empty() && stops.size()!=impl_->stops.size())return false;
  if(!couplers.empty() && couplers.size()!=impl_->couplers.size())return false;
  for(unsigned n=0;n<couplers.size();++n)couplers[n]=impl_->couplers[n]->IsEngaged();
  for(unsigned n=0;n<stops.size();++n)stops[n]=impl_->stops[n]->IsEngaged();
  for(unsigned n=0;n<switches.size();++n)switches[n]=impl_->model.GetSwitch(n)->IsEngaged();
  for(unsigned n=0;n<expression.size();++n)expression[n]=impl_->model.GetEnclosureElement(n)->GetEnclosureValue();
  return true;
}
Registration Engine::registration() const {
  Registration r;r.switches.resize(switchCount());r.expression.resize(enclosureCount());r.stops.resize(stopCount());r.hasStops=true;
  r.couplers.resize(couplerCount());r.hasCouplers=true;
  if(!readRegistration(r.switches,r.expression,r.stops,r.couplers))throw std::logic_error("Registration shape changed");return r;
}
void Engine::restoreRegistration(const Registration &r) {
  auto &i=requireLoaded();
  if(i.settings.mode==RenderMode::Reference || r.switches.size()!=switchCount() || r.expression.size()!=enclosureCount() ||
     (r.hasCouplers && (r.couplers.size()!=couplerCount() || std::any_of(r.couplers.begin(),r.couplers.end(),[](auto v){return v>1;}))) ||
     (r.hasStops && (r.stops.size()!=stopCount() || std::any_of(r.stops.begin(),r.stops.end(),[](auto v){return v>1;}))) ||
     std::any_of(r.switches.begin(),r.switches.end(),[](auto v){return v>1;}) ||
     std::any_of(r.expression.begin(),r.expression.end(),[](auto v){return v>127;}))throw std::invalid_argument("Incompatible registration");
  for(unsigned n=0;n<r.expression.size();++n)setExpression(n,r.expression[n]);
  for(unsigned n=0;n<r.switches.size();++n)setSwitch(n+1,r.switches[n]);
  if(r.hasStops)for(unsigned n=0;n<r.stops.size();++n)if(!i.stops[n]->IsReadOnly())setStop(n,r.stops[n]);
  if(r.hasCouplers)for(unsigned n=0;n<r.couplers.size();++n)if(writableCoupler(n))setCoupler(n,r.couplers[n]);
  if(!reset())throw std::invalid_argument("Registration reset failed");
  const auto actual=registration();
  if(actual.switches!=r.switches || actual.expression!=r.expression || (r.hasStops && actual.stops!=r.stops) ||
     (r.hasCouplers && actual.couplers!=r.couplers))
    throw std::invalid_argument("Registration cannot be reproduced by this organ");
}
void Engine::note(unsigned manual, unsigned key, unsigned velocity) {
  auto &i = requireLoaded();
  runtime::Scope scope(i.callContext());
  if (manual < firstManual() || manual >= manualCount() || key>127 || velocity>127)
    throw std::out_of_range("Invalid manual, MIDI note, or velocity");
  i.model.GetManual(manual)->SetMidiNoteState(key,velocity);
}
void Engine::setSwitch(unsigned number, bool on) {
  auto &i = requireLoaded();
  runtime::Scope scope(i.callContext());
  if (!number || number>switchCount()) throw std::out_of_range("Invalid ODF switch number");
  i.model.GetSwitch(number-1)->SetButtonState(on);
}
void Engine::setExpression(unsigned number, unsigned value) {
  auto &i=requireLoaded();
  runtime::Scope scope(i.callContext());
  if (number>=enclosureCount() || value>127) throw std::out_of_range("Invalid enclosure/value");
  i.model.GetEnclosureElement(number)->SetEnclosureValue(value);
}
void Engine::allNotesOff() {
  auto &i=requireLoaded();
  runtime::Scope scope(i.callContext());
  for (unsigned m=firstManual();m<manualCount();++m) i.model.GetManual(m)->AllNotesOff();
}
void Engine::allNotesOff(unsigned manual) {
  auto &i=requireLoaded();
  runtime::Scope scope(i.callContext());
  if (manual<firstManual() || manual>=manualCount())
    throw std::out_of_range("Invalid manual");
  i.model.GetManual(manual)->AllNotesOff();
}
void Engine::render(float *left, float *right, std::size_t frames) {
  auto &i=requireLoaded();
  runtime::Scope scope(i.callContext());
  if (!left || !right || frames!=i.settings.blockFrames) throw std::invalid_argument("Expected two output buffers of the prepared fixed block size");
  const auto l = reinterpret_cast<std::uintptr_t>(left), r = reinterpret_cast<std::uintptr_t>(right);
  if ((l > r ? l-r : r-l) < frames*sizeof(float))
    throw std::invalid_argument("Stereo output buffers must not overlap");
  GOSoundBufferPlanarMutable buffer(i.scratch.data(),2,i.settings.blockFrames);
  i.sound.ProcessAudioCallback(0,buffer);
  std::copy_n(i.scratch.data(),frames,left);
  std::copy_n(i.scratch.data()+frames,frames,right);
}
unsigned Engine::activeSamplers() const { return requireLoaded().sound.GetUsedSamplerCount(); }
VoiceStatistics Engine::voiceStatistics() const noexcept {
  return impl_ ? VoiceStatistics{impl_->sound.GetUsedSamplerCount(),impl_->context.peakVoices,impl_->context.rejectedVoices} : VoiceStatistics{};
}
bool Engine::reset() noexcept {
  if (!impl_ || impl_->settings.mode==RenderMode::Reference) return false;
  auto &i=*impl_;
  runtime::Scope scope(i.callContext());
  runtime::ResetScope resetScope(i.context);
  try {
    for (auto *listener : i.model.GetLifecycleListeners()) listener->ResetForTransport();
    i.sound.ResetForTransport();
    std::fill(i.scratch.begin(),i.scratch.end(),0);
    i.context.randomState=i.settings.randomSeed;
    for (auto *listener : i.model.GetLifecycleListeners()) listener->RestartAfterTransportReset();
    return true;
  } catch (...) { return false; }
}
}
