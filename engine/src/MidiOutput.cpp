// SPDX-License-Identifier: GPL-2.0-or-later
// No hardware devices/desktop MIDI recorder exist in the extracted runtime.
#include "midi/elements/GOMidiSendProxy.h"
#include <stdexcept>
GOMidiSendProxy::StateRestorer::StateRestorer(GOMidiSendProxy &p)
  : r_MidiSendProxy(p), m_IsToSendMidi(p.IsToSendMidi()), m_IsToRecordMidi(p.IsToRecordMidi()) {}
GOMidiSendProxy::StateRestorer::~StateRestorer() {
  r_MidiSendProxy.SetToSendMidi(m_IsToSendMidi);
  r_MidiSendProxy.SetToRecordMidi(m_IsToRecordMidi);
}
void GOMidiSendProxy::SetMidi(GOMidiSystem *hardware, GOMidiRecorder *recorder) {
  if (hardware || recorder) throw std::logic_error("Desktop MIDI services are unavailable in the headless engine");
  p_midi = nullptr; p_MidiRecorder = nullptr;
}
void GOMidiSendProxy::SendMidiMessage(const GOMidiEvent &) {}
void GOMidiSendProxy::SendMidiRecorderMessage(GOMidiEvent &) {}
