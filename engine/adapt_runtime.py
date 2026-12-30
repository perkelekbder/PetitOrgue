#!/usr/bin/env python3
"""Checked, narrow source adaptations; never modify the pinned checkout."""
from pathlib import Path
import sys

upstream, output = map(Path, sys.argv[1:])
adapted = {}
def edit(path, old, new, count=1):
    if path.startswith('core/'): base=upstream/'src'/path
    else: base=output/path if path.startswith('model/') or path=='sound/playing/GOSoundStream.cpp' else upstream/'src/grandorgue'/path
    source = adapted.get(path, base.read_text())
    if source.count(old) != count:
        raise RuntimeError(f'Unexpected upstream context in {path}: {old!r}')
    adapted[path] = source.replace(old, new)
def branch(path, signature, code):
    edit(path, signature+' {', signature+' {\n'+code)

# Observe the prepared pool extent without changing upstream headers/layouts.
# Pinning is deferred until loading has finished, on the loader lane.
edit('core/GOMemoryPool.cpp',
     '  m_PoolEnd = m_PoolStart + m_PoolSize;\n}\n\nvoid GOMemoryPool::TouchMemory',
     '''  m_PoolEnd = m_PoolStart + m_PoolSize;
  if (auto *context=petitorgue::runtime::current()) {
    context->samplePool=m_PoolStart;
    context->samplePoolBytes=m_PoolSize;
  }
}

void GOMemoryPool::TouchMemory''')

branch('sound/GOSoundOrganEngine.cpp', '''bool GOSoundOrganEngine::ProcessAudioCallback(
  unsigned outputIndex, GOSoundBufferPlanarMutable &outBuffer)''', '''  if (petitorgue::runtime::singleOwner()) {
    assert(IsStreaming() && m_NAuxThreads == 0 && m_OutputStates.size() == 1 && outputIndex == 0);
    auto &task = *m_OutputStates[0].mp_task;
    task.EnsureBufferReady(true);
    outBuffer.CopyFrom(task);
    FinishPeriod();
    StartPeriod();
    return true;
  }''')
branch('scheduler/GOScheduler.cpp', 'void GOScheduler::NewRound()', '''  if (petitorgue::runtime::singleOwner()) {
    m_RoundCounter.AdvanceRound();
    NewRoundList(m_Work);
    m_NextItem.store(0);
    return;
  }''')
branch('scheduler/GOScheduler.cpp', 'void GOScheduler::CompleteRound()', '''  if (petitorgue::runtime::singleOwner()) {
    CompleteRoundList(m_Work);
    return;
  }''')
branch('sound/tasks/GOSoundTaskBase.cpp', 'void GOSoundTaskBase::Run(GOSchedulerThread *pThread)', '''  if (petitorgue::runtime::singleOwner()) {
    assert(pThread == nullptr);
    if (m_RunState.load() < RUN_STATE_DONE && DoRun(nullptr))
      m_RunState.store(RUN_STATE_DONE);
    return;
  }''')
branch('sound/tasks/GOSoundTaskBase.cpp', 'void GOSoundTaskBase::NewRound()', '''  if (petitorgue::runtime::singleOwner()) {
    DoNewRound();
    m_IsToComplete.store(false);
    m_RunState.store(RUN_STATE_NOT_STARTED);
    return;
  }''')
branch('sound/tasks/GOSoundWindchestGroupTask.cpp', 'void GOSoundWindchestGroupTask::Run(GOSchedulerThread *pThread)', '''  if (petitorgue::runtime::singleOwner()) {
    assert(pThread == nullptr && m_ActiveCount.load() == 0);
    if (m_RunState.load() == RUN_STATE_DONE) return;
    assert(m_RunState.load() == RUN_STATE_NOT_STARTED);
    m_Active.Move();
    m_Release.Move();
    m_RunState.store(RUN_STATE_IN_PROGRESS);
    GO_DECLARE_LOCAL_SOUND_BUFFER(localBuffer, MAX_OUTPUT_CHANNELS, GetNFrames())
    localBuffer.FillWithSilence();
    ProcessList(m_Active, false, localBuffer);
    ProcessList(m_Release, true, localBuffer);
    DeinterleaveFrom(localBuffer);
    OnMixed();
    m_RunState.store(RUN_STATE_DONE);
    return;
  }''')
# DoNewRound's broadcast is unnecessary without cooperating participants.
edit('sound/tasks/GOSoundWindchestGroupTask.cpp', '  m_Condition.Broadcast();',
     '  if (!petitorgue::runtime::singleOwner()) m_Condition.Broadcast();', 2)
branch('sound/tasks/GOSoundTouchTask.cpp', 'void GOSoundTouchTask::CompleteRound()', '''  if (petitorgue::runtime::singleOwner()) {
    m_IsToComplete.store(true);
    return; // No page-touch worker exists; do not touch/sample memory here.
  }''')
# The desktop output targets a bounded hardware device. The AU owns a floating-
# point mix bus: preserve headroom so Logic can attenuate loud registrations
# after the instrument, without irreversible clipping inside the engine.
edit('sound/tasks/GOSoundOutputTask.cpp',
     'float f = std::clamp(*pData, CLAMP_MIN, CLAMP_MAX);',
     'float f = petitorgue::runtime::singleOwner() ? *pData : std::clamp(*pData, CLAMP_MIN, CLAMP_MAX);')
branch('sound/tasks/GOSoundOutputTask.cpp', 'void GOSoundOutputTask::ResetMeterInfo()', '''  if (petitorgue::runtime::singleOwner()) {
    for (auto &value : m_MeterInfo) value = 0;
    return;
  }''')
for path, count in [('sound/providers/GOSoundProvider.cpp',2),
                    ('sound/playing/GOSoundAudioSection.cpp',1),
                    ('sound/playing/GOSoundSamplerPlayer.cpp',1)]:
    edit(path, 'rand()', 'petitorgue::runtime::random()', count)
# Read-only preparation metadata; DSP and sample selection are unchanged.
edit('sound/providers/GOSoundProvider.h', '  float GetGain() const;',
     '  double GetTailSeconds() const;\n  float GetGain() const;')
adapted['sound/providers/GOSoundProvider.cpp'] += r'''
// Upper estimate over every loaded release variant and one-shot attack.
// Tuning is a sample-playback ratio; slower pipes take longer to finish.
double GOSoundProvider::GetTailSeconds() const {
  double longest=0, crossfade=double(m_AttackSwitchCrossfadeLength)/1000.0;
  for (unsigned i=0;i<m_Release.size();++i) {
    const auto *section=m_Release[i];
    if(section->GetSampleRate()) {
      const double seconds=double(section->GetLength())/section->GetSampleRate()/m_Tuning;
      if(seconds>longest)longest=seconds;
    }
    const double fade=double(section->GetReleaseCrossfadeLength())/1000.0;
    if(fade>crossfade)crossfade=fade;
  }
  for (unsigned i=0;i<m_Attack.size();++i) {
    const auto *section=m_Attack[i];
    if(section->IsOneshot() && section->GetSampleRate()) {
      const double seconds=double(section->GetLength())/section->GetSampleRate()/m_Tuning;
      if(seconds>longest)longest=seconds;
    }
  }
  return longest+crossfade;
}
'''
# The extraction has no hardware MIDI/recorder; avoid constructing outgoing
# event/string payloads on the single-owner path merely to discard them.
for signature in ['void GOMidiSender::ResetKey()',
                  'void GOMidiSender::SetKey(unsigned key, unsigned velocity)',
                  'void GOMidiSender::SetValue(unsigned value)',
                  'void GOMidiSender::SetLabel(const wxString &text)',
                  'void GOMidiSender::SetName(const wxString &text)',
                  'void GOMidiSender::SetDisplay(bool state)']:
    branch('midi/elements/GOMidiSender.cpp', signature,
           '  if (petitorgue::runtime::singleOwner()) return;')

# Transport reset is distinct from desktop Abort/PreparePlayback: those paths
# can change registration, log, allocate or refresh file/routing state.
edit('model/GOOrganLifecycleListener.h','  virtual void PreparePlayback() = 0;',
     '  virtual void ResetForTransport() {}\n  virtual void RestartAfterTransportReset() {}\n  virtual void PreparePlayback() = 0;')
resets={
 'GOPipe': '''  m_Velocity=0;
  for (auto &value : m_Velocities) value=0;''',
 'GOSoundingPipe': '''  GOPipe::ResetForTransport();
  m_Instances=0; p_CurrentLoopSampler=nullptr; m_LastStart=0; m_LastStop=0;''',
 'GOManual': '''  for (auto &value : m_KeyVelocity) value=0;
  for (auto &value : m_Velocity) value=0;
  for (auto &value : m_DivisionKeyVelocities) value=0;
  for (auto &value : m_RemoteVelocity) value=0;
  for (auto &row : m_KeyVelocitiesByCoupler) for (auto &value : row) value=0;
  // m_UnisonOff counts engaged couplers: preserve this registration state.''',
 'GORank': '''  for (auto &value : m_MaxNoteVelocities) value=0;
  for (auto &row : m_NoteStopVelocities) for (auto &value : row) value=0;''',
 'GOCoupler': '''  for (auto &value : m_KeyVelocity) value=0;
  for (auto &value : m_InternalVelocity) value=0;
  for (auto &value : m_OutVelocity) value=0;
  m_CurrentTone=-1; m_LastTone=-1;''',
 'GOStop': '''  for (auto &value : m_KeyVelocities) value=0;''',
 'GOTremulant': '''  m_PlaybackHandle=nullptr; m_LastStop=0;''',
}
for name,body in resets.items():
    header='model/'+name+'.h'
    # Some types have multiple public sections; add only at the first one.
    base=(output/header).read_text()
    if 'public:' not in base: raise RuntimeError('No public section: '+header)
    adapted[header]=base.replace('public:', 'public:\n  void ResetForTransport() override;',1)
    path='model/'+name+'.cpp'
    base=adapted.get(path,(output/path).read_text())
    adapted[path]=base+'\nvoid '+name+'::ResetForTransport() {\n'+body+'\n}\n'
edit('model/GOSoundingPipe.h', '  unsigned GetWindchestN() const { return m_WindchestN; }',
     '  double GetTailSeconds() const { return m_SoundProvider.GetTailSeconds() + double(m_PipeConfigNode.GetEffectiveDelay())/1000.0; }\n  unsigned GetWindchestN() const { return m_WindchestN; }')
for name,body in {
 'GOStop': '  if (IsForEffects() && IsEngaged()) SetRankKeyState(0,127);',
 'GOTremulant': '''  if (m_TremulantType==GOSynthTrem && IsEngaged()) OnDrawstopStateChanged(true);
  if (m_TremulantType==GOWavTrem) r_OrganModel.UpdateTremulant(this);'''
}.items():
    header='model/'+name+'.h'
    adapted[header]=adapted[header].replace('public:', 'public:\n  void RestartAfterTransportReset() override;',1)
    adapted['model/'+name+'.cpp']+='\nvoid '+name+'::RestartAfterTransportReset() {\n'+body+'\n}\n'
edit('sound/GOSoundOrganEngine.h','  void StartEngine();','  void ResetForTransport();\n  void StartEngine();')
adapted['sound/GOSoundOrganEngine.cpp']+='''
void GOSoundOrganEngine::ResetForTransport() {
  assert(petitorgue::runtime::singleOwner() && IsStreaming() && m_NAuxThreads==0);
  m_WindchestGroupTaskGrid.ForEachTask([](GOSoundWindchestGroupTask *task) {
    task->DiscardContent(); task->FillWithSilence();
  });
  for (auto *task : mp_TremulantTasks) task->DiscardContent();
  mp_ReleaseTask->DiscardContent();
  for (auto *task : mp_AudioGroupTasks) task->FillWithSilence();
  for (auto &state : m_OutputStates) {
    state.mp_task->DiscardContent(); state.mp_task->FillWithSilence();
  }
  m_SamplerPlayer.Reset();
  m_scheduler.NewRound();
  for (auto &meter : m_MeterInfo) meter.store(0);
  ResetPeriodCounters();
}
'''
branch('sound/playing/GOSoundSamplerPool.cpp','void GOSoundSamplerPool::ReturnAll()', '''  if (petitorgue::runtime::singleOwner() && petitorgue::runtime::current()->transportReset) {
    assert(m_Samplers.size()==m_UsageLimit);
    m_SamplerCount.store(0);
    m_AvailableSamplers.Clear();
    for (auto *sampler : m_Samplers) m_AvailableSamplers.Put(sampler);
    return;
  }''')

# Count failed pool requests, including release/transition voices. These are
# not necessarily dropped MIDI notes. No logging or cross-thread access here.
edit('sound/playing/GOSoundSamplerPool.cpp','#include <assert.h>','#include <algorithm>\n#include <assert.h>')
edit('sound/playing/GOSoundSamplerPool.cpp',
     '  if (sampler)\n    memset((void *)sampler, 0, sizeof(GOSoundSampler));',
     '''  if (auto *context=petitorgue::runtime::current()) {
    if (!sampler) ++context->rejectedVoices;
    else context->peakVoices=std::max(context->peakVoices,m_SamplerCount.load(std::memory_order_relaxed));
  }
  if (sampler)
    memset((void *)sampler, 0, sizeof(GOSoundSampler));''')

# Precise mode runs a one-frame graph. Keep legacy arithmetic and block
# scheduling intact, while smoothing expression in sample units and applying
# synthesized tremulant modulation separately so it is not low-pass filtered.
edit('sound/playing/GOSoundPlayingFader.h','  float m_LastExternalVolumePoint;', '''  float m_LastExternalVolumePoint;
  float m_PreciseExternalTarget;
  float m_PreciseExternalStep;
  unsigned m_PreciseExternalRemaining;''')
edit('sound/playing/GOSoundPlayingFader.cpp','  m_LastExternalVolumePoint = -1; // will be set on the first Process() call', '''  m_LastExternalVolumePoint = -1; // will be set on the first Process() call
  m_PreciseExternalTarget=-1; m_PreciseExternalStep=0; m_PreciseExternalRemaining=0;''')
# A dedicated one-frame fader avoids calling the generic block interpolation
# routine for every voice/sample. Preserve its discrete target-fade convention.
edit('sound/playing/GOSoundPlayingFader.h','  void Process(float externalAmplitude, GOSoundBufferMutable &outBuffer);', '''  void ProcessPreciseFrame(float amplitude,float *data) {
    const float external=m_VelocityVolume*amplitude;
    if (m_LastExternalVolumePoint<0) {
      m_LastExternalVolumePoint=external; m_PreciseExternalTarget=external;
    }
    const float volume=m_LastTargetVolumePoint*m_LastExternalVolumePoint;
    data[0]*=volume; data[1]*=volume;
    bool decrease=true;
    if (m_IncreasingDeltaPerFrame>0) {
      const float next=m_LastTargetVolumePoint+m_IncreasingDeltaPerFrame;
      if (next<m_TargetVolume) {m_LastTargetVolumePoint=next;decrease=false;}
      else {
        decrease=unsigned((m_TargetVolume-m_LastTargetVolumePoint)/m_IncreasingDeltaPerFrame)==0;
        m_IncreasingDeltaPerFrame=0;m_LastTargetVolumePoint=m_TargetVolume;
      }
    }
    if (decrease && m_DecreasingDeltaPerFrame>0) {
      m_LastTargetVolumePoint-=m_DecreasingDeltaPerFrame;
      if (m_LastTargetVolumePoint<=0) {m_LastTargetVolumePoint=0;m_DecreasingDeltaPerFrame=0;}
    }
    if (external!=m_PreciseExternalTarget) {
      m_PreciseExternalTarget=external;m_PreciseExternalRemaining=1024;
      m_PreciseExternalStep=(external-m_LastExternalVolumePoint)/1024;
    }
    if (m_PreciseExternalRemaining) {
      --m_PreciseExternalRemaining;
      m_LastExternalVolumePoint=m_PreciseExternalRemaining ?
        m_LastExternalVolumePoint+m_PreciseExternalStep : m_PreciseExternalTarget;
    }
  }
  void Process(float externalAmplitude, GOSoundBufferMutable &outBuffer);''')
branch('sound/playing/GOSoundPlayingFader.cpp', '''void GOSoundPlayingFader::Process(
  float externalAmplitude, GOSoundBufferMutable &outBuffer)''', '''  if (petitorgue::runtime::sampleAccurate()) {
    assert(outBuffer.GetNFrames()==1);
    ProcessPreciseFrame(externalAmplitude,outBuffer.GetData());return;
  }''')
# Cache modulation once per graph frame instead of re-reading all tremulant
# tasks for every voice. The owning windchest task always runs before mixing.
edit('sound/tasks/GOSoundWindchestTask.h','  float m_amplitude;', '  float m_amplitude;\n  float m_PreciseModulation=1;')
edit('sound/tasks/GOSoundWindchestTask.h','  float GetAmplitude() {',
     '  float GetPreciseModulation() const { return m_PreciseModulation; }\n\n  float GetAmplitude() {')
edit('sound/tasks/GOSoundWindchestTask.cpp', '''    for (unsigned i = 0; i < m_pTremulantTasks.size(); i++)
      amplitude *= m_pTremulantTasks[i]->GetAmplitude();''', '''    m_PreciseModulation=1;
    const bool precise=petitorgue::runtime::sampleAccurate();
    for (unsigned i = 0; i < m_pTremulantTasks.size(); i++) {
      const float modulation=m_pTremulantTasks[i]->GetAmplitude();
      if (precise) m_PreciseModulation*=modulation;
      else amplitude*=modulation;
    }''')
edit('sound/playing/GOSoundSamplerPlayer.cpp','    sampler.fader.Process(amplitude, tmpBuffer);', '''    sampler.fader.Process(amplitude, tmpBuffer);
    if (petitorgue::runtime::sampleAccurate() && sampler.p_WindchestTask) {
      const float modulation=sampler.p_WindchestTask->GetPreciseModulation();
      assert(tmpBuffer.GetNFrames()==1);
      tmpBuffer.GetData()[0]*=modulation; tmpBuffer.GetData()[1]*=modulation;
    }''')
edit('sound/playing/GOSoundSamplerPlayer.cpp', '''    sampler.fader.Process(amplitude, tmpBuffer);
    if (petitorgue::runtime::sampleAccurate() && sampler.p_WindchestTask) {''', '''    if (precise) sampler.fader.ProcessPreciseFrame(amplitude,tmpBuffer.GetData());
    else sampler.fader.Process(amplitude,tmpBuffer);
    if (precise && sampler.p_WindchestTask) {''')
edit('sound/playing/GOSoundStream.h','  GOSoundResample::ResamplingPosition m_ResamplingPos;', '''  GOSoundResample::ResamplingPosition m_ResamplingPos;
  // Decoded lookahead never advances the authoritative playback position.
  // Uncompressed input only: compressed-cache history must remain causal.
  static constexpr unsigned PRECISE_BATCH_FRAMES=8;
  float m_PreciseFrames[2*PRECISE_BATCH_FRAMES];
  unsigned m_PreciseCursor=0, m_PreciseCount=0;
  bool m_PreciseUncompressed=false;''')
edit('sound/playing/GOSoundStream.h','  bool ReadBlock(GOSoundBufferMutable &outBuffer);', '''  bool ReadPreciseBoundaryFrame(float *data);
  bool RefillPreciseFrames(float *data);
  bool ReadPreciseFrame(float *data) {
    if (m_PreciseCursor<m_PreciseCount) {
      data[0]=m_PreciseFrames[2*m_PreciseCursor];
      data[1]=m_PreciseFrames[2*m_PreciseCursor+1];
      ++m_PreciseCursor; m_ResamplingPos.Inc(); return true;
    }
    const auto position=m_ResamplingPos.GetIndex();
    if (position<end_pos && position<transition_position) {
      if (m_PreciseUncompressed) return RefillPreciseFrames(data);
      (this->*decode_call)(data,1); return true;
    }
    return ReadPreciseBoundaryFrame(data);
  }
  bool ReadBlock(GOSoundBufferMutable &outBuffer);''')
adapted['sound/playing/GOSoundStream.cpp']=(output/'sound/playing/GOSoundStream.cpp').read_text()+'''
bool GOSoundStream::ReadPreciseBoundaryFrame(float *data) {
  GOSoundBufferMutable frame(data,2,1);
  return ReadBlock(frame);
}

bool GOSoundStream::RefillPreciseFrames(float *data) {
  const auto position=m_ResamplingPos;
  const auto finish=std::min(end_pos,transition_position);
  m_PreciseCount=position.GetFractionIncrement() ?
    std::min(PRECISE_BATCH_FRAMES,m_ResamplingPos.AvailableTargetSamples(finish)) : PRECISE_BATCH_FRAMES;
  assert(m_PreciseCount>0);
  (this->*decode_call)(m_PreciseFrames,m_PreciseCount);
  m_ResamplingPos=position;
  m_PreciseCursor=0;
  return ReadPreciseFrame(data);
}
'''
edit('sound/playing/GOSoundStream.cpp','  audio_section = pSection;', '''  m_PreciseCursor=m_PreciseCount=0;
  m_PreciseUncompressed=!pSection->IsCompressed();
  audio_section = pSection;''')
branch('sound/playing/GOSoundStream.cpp','bool GOSoundStream::ReadBlock(GOSoundBufferMutable &outBuffer)',
       '  m_PreciseCursor=m_PreciseCount=0; // Continue from the consumed position, discarding lookahead.')
edit('sound/playing/GOSoundSamplerPlayer.cpp','    if (!sampler.stream.ReadBlock(tmpBuffer))',
     '    if (!(precise ? sampler.stream.ReadPreciseFrame(tmpBuffer.GetData()) : sampler.stream.ReadBlock(tmpBuffer)))')
# Build runs under the instrument's execution context, unlike construction of
# the player (which precedes Engine::Impl::load). Cache only at Build so each
# graph/rebuild gets its own mode without a pthread lookup for every voice.
edit('sound/playing/GOSoundSamplerPlayer.h','  unsigned m_SampleRate;',
     '  unsigned m_SampleRate;\n  bool m_SampleAccurate=false;')
branch('sound/playing/GOSoundSamplerPlayer.cpp','void GOSoundSamplerPlayer::Build(unsigned sampleRate)',
       '  m_SampleAccurate=petitorgue::runtime::sampleAccurate();')
# Apply due releases/attack switches before decoding their exact frame, not
# after a completed block. Visit frozen get-lists before processing any voice;
# newly created tails are then moved in, without double-processing originals.
edit('sound/playing/GOSoundSamplerPlayer.h','  void ProcessRelease(GOSoundSampler *sampler);',
     '  void PreparePreciseFrame(GOSoundSampler &sampler);\n  void ProcessRelease(GOSoundSampler *sampler);')
adapted['sound/playing/GOSoundSamplerPlayer.cpp']+='''
void GOSoundSamplerPlayer::PreparePreciseFrame(GOSoundSampler &sampler) {
  assert(petitorgue::runtime::sampleAccurate());
  if (!sampler.p_SoundProvider || sampler.time>m_CurrentTime) return;
  if (sampler.stop && sampler.stop<=m_CurrentTime) {
    if (sampler.stop<=sampler.time && !sampler.is_release) {
      sampler.p_SoundProvider=nullptr; // Cancel an unplayed zero-length note.
    } else CreateReleaseSampler(&sampler);
    sampler.stop=0; sampler.new_attack=0;
  } else if (sampler.new_attack && sampler.new_attack<=m_CurrentTime) {
    SwitchToAnotherAttack(&sampler); sampler.new_attack=0;
  }
}
'''
branch('sound/playing/GOSoundSamplerPlayer.cpp', '''bool GOSoundSamplerPlayer::ProcessSampler(
  GOSoundSampler &sampler, float amplitude, GOSoundBufferMutable &outBuffer)''', '''  const bool precise=petitorgue::runtime::sampleAccurate();
  if (precise && !sampler.p_SoundProvider) {
    ReturnSampler(&sampler); return false;
  }''')
edit('sound/playing/GOSoundSamplerPlayer.cpp','pSampler->time = m_CurrentTime + 1;',
     'pSampler->time = m_CurrentTime + (petitorgue::runtime::sampleAccurate() ? 0 : 1);')
edit('sound/playing/GOSoundSamplerPlayer.cpp','new_sampler->time = m_CurrentTime + 1;',
     'new_sampler->time = m_CurrentTime + (petitorgue::runtime::sampleAccurate() ? 0 : 1);')
edit('sound/tasks/GOSoundWindchestGroupTask.cpp', '''    m_Active.Move();
    m_Release.Move();
    m_RunState.store(RUN_STATE_IN_PROGRESS);''', '''    m_Active.Move();
    m_Release.Move();
    if (petitorgue::runtime::sampleAccurate()) {
      for (auto *sampler=m_Active.Peek();sampler;sampler=sampler->next)
        r_SamplerPlayer.PreparePreciseFrame(*sampler);
      for (auto *sampler=m_Release.Peek();sampler;sampler=sampler->next)
        r_SamplerPlayer.PreparePreciseFrame(*sampler);
      m_Release.Move();
    }
    m_RunState.store(RUN_STATE_IN_PROGRESS);''')
edit('sound/tasks/GOSoundTremulantTask.cpp','  m_Samplers.Move();', '''  m_Samplers.Move();
  if (petitorgue::runtime::sampleAccurate()) {
    for (auto *sampler=m_Samplers.Peek();sampler;sampler=sampler->next)
      r_SamplerPlayer.PreparePreciseFrame(*sampler);
    m_Samplers.Move();
  }''')
# Leave Build's context read intact. The remaining reads in this class belong
# to playback/transition paths and share that graph's immutable mode.
edit('sound/playing/GOSoundSamplerPlayer.cpp',
     '  const bool precise=petitorgue::runtime::sampleAccurate();',
     '  const bool precise=m_SampleAccurate;')
edit('sound/playing/GOSoundSamplerPlayer.cpp',
     'assert(petitorgue::runtime::sampleAccurate());','assert(m_SampleAccurate);')
edit('sound/playing/GOSoundSamplerPlayer.cpp',
     '(petitorgue::runtime::sampleAccurate() ? 0 : 1)',
     '(m_SampleAccurate ? 0 : 1)',2)

# These lists belong only to tasks created by BuildEngine under the immutable
# execution mode. Exclusive-owner lists need no per-voice CAS/RMW; retain the
# original cooperative implementation for Reference-mode task lists.
edit('sound/playing/GOSoundSamplerList.h','#include <atomic>','#include <atomic>\n#include "RuntimeContext.h"')
edit('sound/playing/GOSoundSamplerList.h','  std::atomic_uint m_PutCount;',
     '  std::atomic_uint m_PutCount;\n  const bool m_SingleOwner;')
edit('sound/playing/GOSoundSamplerList.h','  GOSoundSamplerList() { Clear(); }',
     '  GOSoundSamplerList() : m_SingleOwner(petitorgue::runtime::singleOwner()) { Clear(); }')
edit('sound/playing/GOSoundSamplerList.h','  GOSoundSampler *Get() {','''  GOSoundSampler *Get() {
    if (m_SingleOwner) {
      auto *sampler=m_GetList.load(std::memory_order_relaxed);
      if (sampler) m_GetList.store(sampler->next,std::memory_order_relaxed);
      return sampler;
    }''')
edit('sound/playing/GOSoundSamplerList.h','  void Put(GOSoundSampler *sampler) {','''  void Put(GOSoundSampler *sampler) {
    if (m_SingleOwner) {
      sampler->next=m_PutList.load(std::memory_order_relaxed);
      m_PutList.store(sampler,std::memory_order_relaxed);
      m_PutCount.store(m_PutCount.load(std::memory_order_relaxed)+1,std::memory_order_relaxed);
      return;
    }''')
edit('sound/playing/GOSoundSamplerList.h','  void Move() {','''  void Move() {
    if (m_SingleOwner) {
      auto *sampler=m_PutList.load(std::memory_order_relaxed);
      m_PutList.store(nullptr,std::memory_order_relaxed);m_PutCount.store(0,std::memory_order_relaxed);
      if (sampler) {
        auto *tail=sampler;
        if (auto *current=m_GetList.load(std::memory_order_relaxed)) {
          while (tail->next) tail=tail->next;
          tail->next=current;
        }
        m_GetList.store(sampler,std::memory_order_relaxed);
      }
      return;
    }''')

# Copy unchanged sibling declarations before writing changed headers; model
# and playing families were already materialized together by CMake.
for path, source in adapted.items():
    target=output/path
    target.parent.mkdir(parents=True, exist_ok=True)
    if path.endswith('.cpp') and not path.startswith('model/'):
        for header in (upstream/'src/grandorgue'/path).parent.glob('*.h'):
          if str(Path(path).parent) != 'sound/playing':
            (target.parent/header.name).write_bytes(header.read_bytes())
for path, source in adapted.items():
    prefix='#include "RuntimeContext.h"\n#include <cassert>\n' if path.endswith('.cpp') else ''
    (output/path).write_text(prefix+source)
