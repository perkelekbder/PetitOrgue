// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "PresetState.h"
#include "petitorgue/InstrumentInfo.h"

namespace petitorgue::au::metadata {
using state::Owned;
inline Owned<CFMutableDictionaryRef> dictionary() {
  Owned<CFMutableDictionaryRef> d(CFDictionaryCreateMutable(nullptr,0,&kCFTypeDictionaryKeyCallBacks,&kCFTypeDictionaryValueCallBacks));
  if(!d)throw std::bad_alloc();return d;
}
inline void text(CFMutableDictionaryRef d,CFStringRef key,const std::string &value) {
  Owned<CFStringRef> s(CFStringCreateWithBytes(nullptr,reinterpret_cast<const UInt8 *>(value.data()),value.size(),kCFStringEncodingUTF8,false));
  if(!s)throw std::bad_alloc();CFDictionarySetValue(d,key,s.get());
}
inline void boolean(CFMutableDictionaryRef d,CFStringRef key,bool value) {CFDictionarySetValue(d,key,value ? kCFBooleanTrue : kCFBooleanFalse);}
template<class List,class Convert> void list(CFMutableDictionaryRef d,CFStringRef key,const List &items,Convert convert) {
  Owned<CFMutableArrayRef> array(CFArrayCreateMutable(nullptr,items.size(),&kCFTypeArrayCallBacks));if(!array)throw std::bad_alloc();
  for(const auto &item:items){auto row=dictionary();convert(row.get(),item);CFArrayAppendValue(array.get(),row.get());}
  CFDictionarySetValue(d,key,array.get());
}
// Independent immutable property-list snapshot. Generation tokens are decimal
// strings so every UInt64 value survives XML/binary/JavaScript round trips.
inline CFDictionaryRef encode(const std::string &path,bool prepared,const std::optional<InstrumentInfo> &info,
                              std::uint64_t configured,std::uint64_t installed,std::uint64_t session) {
  auto root=dictionary();state::number(root.get(),CFSTR("Version"),4);
  text(root.get(),CFSTR("ControlSession"),std::to_string(session));
  text(root.get(),CFSTR("OrganPath"),path);boolean(root.get(),CFSTR("Prepared"),prepared);boolean(root.get(),CFSTR("Loaded"),bool(info));
  text(root.get(),CFSTR("ConfiguredGeneration"),std::to_string(configured));text(root.get(),CFSTR("InstalledGeneration"),std::to_string(installed));
  const InstrumentInfo empty;const auto &i=info ? *info : empty;text(root.get(),CFSTR("Name"),i.name);
  state::number(root.get(),CFSTR("SampleMemoryBytes"),i.sampleMemoryBytes);
  state::number(root.get(),CFSTR("ResidentSampleBytes"),i.residentSampleBytes);
  text(root.get(),CFSTR("SampleMemoryStatus"),i.sampleMemoryStatus);
  list(root.get(),CFSTR("Panels"),i.panels,[](auto d,const ConsolePanelInfo &panel){
    text(d,CFSTR("Name"),panel.name);
    state::number(d,CFSTR("Width"),panel.width);state::number(d,CFSTR("Height"),panel.height);
    list(d,CFSTR("Layers"),panel.layers,[](auto layer,const ConsoleLayerInfo &l){
      boolean(layer,CFSTR("Tiled"),l.tiled);
      text(layer,CFSTR("Name"),l.name);text(layer,CFSTR("OffImage"),l.offImage);text(layer,CFSTR("OnImage"),l.onImage);
      text(layer,CFSTR("OffMask"),l.offMask);text(layer,CFSTR("OnMask"),l.onMask);
      state::number(layer,CFSTR("Kind"),l.kind);state::number(layer,CFSTR("Index"),l.index);
      state::number(layer,CFSTR("X"),l.x);state::number(layer,CFSTR("Y"),l.y);
      state::number(layer,CFSTR("Width"),l.width);state::number(layer,CFSTR("Height"),l.height);
      state::number(layer,CFSTR("MouseX"),l.mouseX);state::number(layer,CFSTR("MouseY"),l.mouseY);
      state::number(layer,CFSTR("MouseWidth"),l.mouseWidth);state::number(layer,CFSTR("MouseHeight"),l.mouseHeight);
      state::number(layer,CFSTR("Radius"),l.radius);
    });
  });
  list(root.get(),CFSTR("Manuals"),i.manuals,[](auto d,const ManualInfo &m){
    state::number(d,CFSTR("Index"),m.index);text(d,CFSTR("Name"),m.name);
    state::number(d,CFSTR("FirstMIDINote"),m.firstMidiNote);state::number(d,CFSTR("KeyCount"),m.keyCount);
  });
  list(root.get(),CFSTR("Switches"),i.switches,[](auto d,const SwitchInfo &s){
    state::number(d,CFSTR("Number"),s.number);text(d,CFSTR("Name"),s.name);boolean(d,CFSTR("ReadOnly"),s.readOnly);
    state::number(d,CFSTR("AssociatedManual"),s.associatedManual);
  });
  list(root.get(),CFSTR("Stops"),i.stops,[](auto d,const StopInfo &s){
    state::number(d,CFSTR("Index"),s.index);state::number(d,CFSTR("Manual"),s.manual);state::number(d,CFSTR("Number"),s.number);
    text(d,CFSTR("Name"),s.name);boolean(d,CFSTR("ReadOnly"),s.readOnly);
  });
  list(root.get(),CFSTR("Couplers"),i.couplers,[](auto d,const CouplerInfo &c){
    state::number(d,CFSTR("Index"),c.index);
    state::number(d,CFSTR("Manual"),c.manual);
    state::number(d,CFSTR("Number"),c.number);
    text(d,CFSTR("Name"),c.name);
    boolean(d,CFSTR("ReadOnly"),c.readOnly);
  });
  list(root.get(),CFSTR("Enclosures"),i.enclosures,[](auto d,const EnclosureInfo &e){
    state::number(d,CFSTR("Index"),e.index);text(d,CFSTR("Name"),e.name);boolean(d,CFSTR("Internal"),e.internal);
    state::number(d,CFSTR("Minimum"),0);state::number(d,CFSTR("Maximum"),127);
  });
  auto result=CFPropertyListCreateDeepCopy(nullptr,root.get(),kCFPropertyListImmutable);
  if(!result)throw std::bad_alloc();return static_cast<CFDictionaryRef>(result);
}
}
