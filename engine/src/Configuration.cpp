// Derived from GrandOrgue config/GOConfig.cpp. GPL-2.0-or-later.
// Copyright 2006 Milan Digital Audio LLC; 2009-2026 GrandOrgue contributors.
// Headless configuration: application paths, device discovery and UI omitted.
#include "config/GOConfig.h"
#include "config/GOConfigMidiObject.h"
#include "model/GOEnclosure.h"
#include "GOMemoryPool.h"
#include "go_limits.h"
#include "settings/GOSettingEnum.cpp"
#include "settings/GOSettingNumber.cpp"
#include "sound/GOSoundDefs.h"
static constexpr unsigned SAMPLE_RATE_DEFAULT = 48000;
static constexpr unsigned SAMPLES_PER_BUFFER_DEFAULT = 512;
static constexpr auto INTERPOLATION_DEFAULT = GOConfig::INTERPOLATION_POLYPHASE;
static constexpr auto METRONOME_SOUND_DEFAULT = GOConfig::METRONOME_SOUND_BELL;
static const wxString GENERAL="General", MIDI_IN="MIDIIn", MIDI_OUT="MIDIOut";
static const GOConfigEnum INITIAL_LOAD_TYPES({
  {wxT("N"), (int)GOInitialLoadType::LOAD_NONE},
  {wxT("Y"), (int)GOInitialLoadType::LOAD_LAST_USED},
  {wxT("First"), (int)GOInitialLoadType::LOAD_FIRST},
});

static const GOConfigEnum MIDI_FILE_CHANNEL_MAPPINGS({
  {wxT("PedalFirst"), (int)GOConfig::MIDI_PLAY_CHANNELS_PEDAL_FIRST},
  {wxT("PedalLast"), (int)GOConfig::MIDI_PLAY_CHANNELS_PEDAL_LAST},
  {wxT("UseInputNumber"), (int)GOConfig::MIDI_PLAY_CHANNELS_USE_INPUT_NUMBER},
});

GOConfig::GOConfig(
  const std::string &instanceName, const std::string &confFilePath)
  : m_InstanceName(instanceName),
    m_ConfigFilePath(confFilePath),
    OrganSettingsPath(this, GENERAL, wxT("SettingPath"), wxEmptyString),
    OrganCachePath(this, GENERAL, wxT("CachePath"), wxEmptyString),
    Concurrency(this, GENERAL, wxT("Concurrency"), 0, MAX_CPU, 1),
    ReleaseConcurrency(this, GENERAL, wxT("ReleaseConcurrency"), 1, MAX_CPU, 1),
    LoadConcurrency(this, GENERAL, wxT("LoadConcurrency"), 0, MAX_CPU, 1),
    m_InterpolationType(
      this,
      GENERAL,
      wxT("InterpolationType"),
      INTERPOLATION_LINEAR,
      INTERPOLATION_POLYPHASE,
      INTERPOLATION_DEFAULT),
    WaveFormatBytesPerSample(this, GENERAL, wxT("WaveFormat"), 1, 4, 4),
    RecordDownmix(this, GENERAL, wxT("RecordDownmix"), false),
    AttackLoad(this, GENERAL, wxT("AttackLoad"), 0, 1, 1),
    LoopLoad(this, GENERAL, wxT("LoopLoad"), 0, 2, 2),
    ReleaseLoad(this, GENERAL, wxT("ReleaseLoad"), 0, 1, 1),
    ManageCache(this, GENERAL, wxT("ManageCache"), true),
    CompressCache(this, GENERAL, wxT("CompressCache"), false),
    LoadLastFile(
      this,
      GENERAL,
      wxT("LoadLastFile"),
      INITIAL_LOAD_TYPES,
      GOInitialLoadType::LOAD_LAST_USED),
    ODFCheck(this, GENERAL, wxT("StrictODFCheck"), false),
    ODFHw1Check(this, GENERAL, wxT("ODFHw1Check"), false),
    LoadChannels(this, GENERAL, wxT("Channels"), 0, 2, 2),
    // Reduce the resident sample footprint without reducing sample precision.
    // Large raw sample sets can otherwise fault macOS-compressed pages on playback.
    LosslessCompression(this, GENERAL, wxT("LosslessCompression"), true),
    ManagePolyphony(this, GENERAL, wxT("ManagePolyphony"), true),
    ScaleRelease(this, GENERAL, wxT("ScaleRelease"), true),
    RandomizeSpeaking(this, GENERAL, wxT("RandomizeSpeaking"), true),
    NewBasMelBehaviour(this, GENERAL, wxT("NewBasMelBehaviour"), false),
    ReverbEnabled(this, wxT("Reverb"), wxT("ReverbEnabled"), false),
    ReverbDirect(this, wxT("Reverb"), wxT("ReverbDirect"), true),
    ReverbChannel(this, wxT("Reverb"), wxT("ReverbChannel"), 1, 4, 1),
    ReverbStartOffset(
      this, wxT("Reverb"), wxT("ReverbStartOffset"), 0, MAX_SAMPLE_LENGTH, 0),
    ReverbLen(this, wxT("Reverb"), wxT("ReverbLen"), 0, MAX_SAMPLE_LENGTH, 0),
    ReverbDelay(this, wxT("Reverb"), wxT("ReverbDelay"), 0, 10000, 0),
    ReverbGain(this, wxT("Reverb"), wxT("ReverbGain"), 0, 50, 1),
    ReverbFile(this, wxT("Reverb"), wxT("ReverbFile"), wxEmptyString),
    MemoryLimit(
      this,
      GENERAL,
      wxT("MemoryLimit"),
      0,
      1024 * 1024,
      GOMemoryPool::GetSystemMemoryLimit()),
    SamplesPerBuffer(
      this,
      GENERAL,
      wxT("SamplesPerBuffer"),
      1,
      MAX_FRAME_SIZE,
      SAMPLES_PER_BUFFER_DEFAULT),
    SampleRate(
      this, GENERAL, wxT("SampleRate"), 1000, 192000, SAMPLE_RATE_DEFAULT),
    Volume(this, GENERAL, wxT("Volume"), -120, 20, -15),
    PolyphonyLimit(
      this, GENERAL, wxT("PolyphonyLimit"), 0, MAX_POLYPHONY, 2048),
    Preset(this, GENERAL, wxT("Preset"), 0, MAX_PRESET, 0),
    LanguageCode(this, GENERAL, wxT("Language"), wxEmptyString),
    BitsPerSample(this, GENERAL, wxT("BitsPerSample"), 8, 24, 24),
    Transpose(this, GENERAL, wxT("Transpose"), -11, 11, 0),
    IsToAutoAddMidi(this, MIDI_IN, wxT("IsToAutoAddMidi"), true),
    IsToCheckMidiOnStart(this, MIDI_IN, wxT("IsToCheckMidiOnStart"), true),
    MidiRecorderOutputDevice(
      this, MIDI_OUT, wxT("MIDIRecorderDevice"), wxEmptyString),
    OrganPath(this, GENERAL, wxT("OrganPath"), wxEmptyString),
    OrganPackagePath(this, GENERAL, wxT("OrganPackagePath"), wxEmptyString),
    OrganCombinationsPath(this, GENERAL, wxT("CmbYamlPath"), wxEmptyString),
    ExportImportPath(this, GENERAL, wxT("CMBPath"), wxEmptyString),
    AudioRecorderPath(this, GENERAL, wxT("AudioRecorder"), wxEmptyString),
    MidiRecorderPath(this, GENERAL, wxT("MIDIRecorderPath"), wxEmptyString),
    MidiPlayerPath(this, GENERAL, wxT("MIDIPlayerPath"), wxEmptyString),
    IsToAskMidiPlayerChannelMapping(
      this, GENERAL, wxT("IsToAskMidiPlayerChannelMapping"), true),
    MidiPlayerChannelMappingWithInputNumber(
      this,
      GENERAL,
      wxT("MidiPlayerChannelMappingWithInputNumber"),
      MIDI_FILE_CHANNEL_MAPPINGS,
      MIDI_PLAY_CHANNELS_PEDAL_LAST),
    MidiPlayerChannelMappingWithoutInputNumber(
      this,
      GENERAL,
      wxT("MidiPlayerChannelMappingWithoutInputNumber"),
      MIDI_FILE_CHANNEL_MAPPINGS,
      MIDI_PLAY_CHANNELS_PEDAL_LAST),
    CheckForUpdatesAtStartup(
      this, GENERAL, wxT("CheckForUpdatesAtStartup"), true),
    m_MidiIn(MIDI_IN),
    m_MidiOut(MIDI_OUT),
    MetronomeMeasure(this, wxT("Metronome"), wxT("Measure"), 0, 32, 4),
    MetronomeBPM(this, wxT("Metronome"), wxT("BPM"), 1, 500, 80),
    m_MetromomeSound(
      this,
      wxT("Metronome"),
      wxT("SoundType"),
      METRONOME_SOUND_BELL,
      METRONOME_SOUND_CUSTOM,
      METRONOME_SOUND_DEFAULT),
    m_MetronomeFirstBeat(
      this, wxT("Metronome"), wxT("FirstBeatFile"), wxEmptyString),
    m_MetronomeBeat(this, wxT("Metronome"), wxT("BeatFile"), wxEmptyString) {
  m_Temperaments.InitTemperaments();
}


GOOrgan *GOConfig::CloneOrgan(const GOOrgan &organ) const { return new GOOrgan(organ); }
bool GOConfig::IsValidOrgan(const GOOrgan *organ) const { return organ != nullptr; }
GOConfigMidiObject *GOConfig::FindMidiInitialObject(GOMidiObject::ObjectType, unsigned) { return nullptr; }
GOConfigMidiObject *GOConfig::FindMidiInitialObject(const wxString &) { return nullptr; }
const std::vector<wxString> &GOConfig::GetAudioGroups() {
  return m_AudioGroups;
}

void GOConfig::SetAudioGroups(const std::vector<wxString> &audio_groups) {
  if (!audio_groups.size())
    return;
  m_AudioGroups = audio_groups;
}

unsigned GOConfig::GetAudioGroupId(const wxString &str) const {
  for (unsigned i = 0; i < m_AudioGroups.size(); i++)
    if (m_AudioGroups[i] == str)
      return i;
  return 0;
}

int GOConfig::GetStrictAudioGroupId(const wxString &str) {
  for (unsigned i = 0; i < m_AudioGroups.size(); i++)
    if (m_AudioGroups[i] == str)
      return i;
  return -1;
}

void GOConfig::SetAudioDeviceConfig(
  const std::vector<GOAudioDeviceConfig> &config) {
  if (!config.size())
    return;
  m_AudioDeviceConfig = config;
}

const unsigned GOConfig::GetTotalAudioChannels() const {
  unsigned channels = 0;

  for (const GOAudioDeviceConfig &deviceConfig : m_AudioDeviceConfig)
    channels += deviceConfig.GetChannels();
  return channels;
}

unsigned GOConfig::GetDefaultLatency() { return 50; }

