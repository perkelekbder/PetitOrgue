// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "PetitOrgueAU.h"
#include "petitorgue/Registration.h"
#include "OrganIdentity.h"
#include <filesystem>
#include <memory>
#include <string>
#include <type_traits>
#include <optional>

namespace petitorgue::au::state {
struct Release {void operator()(CFTypeRef p) const noexcept {if(p)CFRelease(p);}};
template<class T> using Owned=std::unique_ptr<std::remove_pointer_t<T>,Release>;
struct Configuration {std::string path,name="Petit Orgue Configuration";Routing routing=defaultRouting();std::optional<Registration> registration;std::optional<OrganIdentity> identity;};
inline bool readValues(CFTypeRef value,std::vector<std::uint8_t> &values,unsigned maximum) {
  if(!value || CFGetTypeID(value)!=CFArrayGetTypeID())return false;
  auto array=static_cast<CFArrayRef>(value);const auto count=CFArrayGetCount(array);
  if(count>65536)return false;
  values.resize(std::size_t(count));
  for(CFIndex n=0;n<count;++n) {
    auto item=CFArrayGetValueAtIndex(array,n);std::int64_t integer=0;
    if(!item || CFGetTypeID(item)!=CFNumberGetTypeID() || CFNumberIsFloatType(static_cast<CFNumberRef>(item)) ||
       !CFNumberGetValue(static_cast<CFNumberRef>(item),kCFNumberSInt64Type,&integer) || integer<0 || integer>maximum)return false;
    values[std::size_t(n)]=std::uint8_t(integer);
  }
  return true;
}
inline bool validRouting(const Routing &r) noexcept {
  for(unsigned c=0;c<16;++c)
    if(r.manual[c]<-1 || r.manual[c]>127 || r.enclosure[c]<-1 || r.enclosure[c]>65535)return false;
  return true;
}
inline bool readText(CFTypeRef object,std::string &result) {
  if(!object || CFGetTypeID(object)!=CFStringGetTypeID())return false;
  const auto value=static_cast<CFStringRef>(object);
  const auto length=CFStringGetLength(value);if(length>16384)return false;
  const auto capacity=CFStringGetMaximumSizeForEncoding(length,kCFStringEncodingUTF8);
  std::string path(std::size_t(capacity),0);CFIndex used=0;
  if(CFStringGetBytes(value,CFRangeMake(0,length),kCFStringEncodingUTF8,0,false,
      reinterpret_cast<UInt8 *>(path.data()),capacity,&used)!=length)return false;
  path.resize(std::size_t(used));
  if(path.find('\0')!=std::string::npos)return false;
  result=std::move(path);return true;
}
inline bool readPath(CFTypeRef object,std::string &result) {
  std::string path;if(!readText(object,path) || (!path.empty() && !std::filesystem::path(path).is_absolute()))return false;
  result=std::move(path);return true;
}
inline bool integer(CFTypeRef value,std::int64_t &result) noexcept {
  return value && CFGetTypeID(value)==CFNumberGetTypeID() && !CFNumberIsFloatType(static_cast<CFNumberRef>(value)) &&
    CFNumberGetValue(static_cast<CFNumberRef>(value),kCFNumberSInt64Type,&result);
}
inline bool equals(CFDictionaryRef dict,CFStringRef key,std::int64_t expected) noexcept {
  std::int64_t value;return integer(CFDictionaryGetValue(dict,key),value) && value==expected;
}
inline bool readChannels(CFTypeRef value,std::int32_t *channels,std::int64_t maximum) noexcept {
  if(!value || CFGetTypeID(value)!=CFArrayGetTypeID())return false;
  auto array=static_cast<CFArrayRef>(value);if(CFArrayGetCount(array)!=16)return false;
  for(unsigned n=0;n<16;++n) {
    std::int64_t item;
    if(!integer(CFArrayGetValueAtIndex(array,n),item) || item<-1 || item>maximum)return false;
    channels[n]=std::int32_t(item);
  }
  return true;
}
inline bool decode(CFTypeRef object,Configuration &result) {
  if(!object || CFGetTypeID(object)!=CFDictionaryGetTypeID())return false;
  auto root=static_cast<CFDictionaryRef>(object);
  if(CFDictionaryContainsKey(root,CFSTR(kAUPresetPartKey)))return false;
  if(!equals(root,CFSTR(kAUPresetVersionKey),0) || !equals(root,CFSTR(kAUPresetTypeKey),description.componentType) ||
     !equals(root,CFSTR(kAUPresetSubtypeKey),description.componentSubType) || !equals(root,CFSTR(kAUPresetManufacturerKey),description.componentManufacturer))return false;
  auto value=CFDictionaryGetValue(root,CFSTR(kAUPresetDataKey));
  if(!value || CFGetTypeID(value)!=CFDictionaryGetTypeID())return false;
  auto data=static_cast<CFDictionaryRef>(value);
  Configuration next;
  if(CFDictionaryContainsKey(root,CFSTR(kAUPresetNameKey)) && !readText(CFDictionaryGetValue(root,CFSTR(kAUPresetNameKey)),next.name))return false;
  const bool legacy=equals(data,CFSTR("PetitOrgueStateVersion"),1);
  const bool identified=equals(data,CFSTR("PetitOrgueStateVersion"),5);
  const bool hasCouplers=identified || equals(data,CFSTR("PetitOrgueStateVersion"),4);
  if(legacy && CFDictionaryContainsKey(data,CFSTR("Registration")))return false;
  if((!legacy && !hasCouplers && !equals(data,CFSTR("PetitOrgueStateVersion"),2) && !equals(data,CFSTR("PetitOrgueStateVersion"),3)) || !readPath(CFDictionaryGetValue(data,CFSTR("OrganPath")),next.path) ||
     !readChannels(CFDictionaryGetValue(data,CFSTR("ManualForChannel")),next.routing.manual,127) ||
     !readChannels(CFDictionaryGetValue(data,CFSTR("EnclosureForChannel")),next.routing.enclosure,65535))return false;
  if(identified) {
    auto object=CFDictionaryGetValue(data,CFSTR("OrganIdentity"));
    if(next.path.empty() || !object || CFGetTypeID(object)!=CFDictionaryGetTypeID())return false;
    auto identity=static_cast<CFDictionaryRef>(object);OrganIdentity value;
    auto algorithm=CFDictionaryGetValue(identity,CFSTR("Algorithm"));
    if(!equals(identity,CFSTR("Version"),1) || !algorithm || !CFEqual(algorithm,CFSTR("SHA-256")) ||
       !readText(CFDictionaryGetValue(identity,CFSTR("DefinitionSHA256")),value.definitionSHA256) ||
       !validIdentityDigest(value.definitionSHA256))return false;
    next.identity=std::move(value);
  }
  if(!legacy) {
    auto value=CFDictionaryGetValue(data,CFSTR("Registration"));
    if(!value)return false;
    if(value!=kCFBooleanFalse) {
      if(next.path.empty() || CFGetTypeID(value)!=CFDictionaryGetTypeID())return false;
      auto dict=static_cast<CFDictionaryRef>(value);Registration r;
      if(!readValues(CFDictionaryGetValue(dict,CFSTR("Switches")),r.switches,1) ||
         !readValues(CFDictionaryGetValue(dict,CFSTR("Expression")),r.expression,127))return false;
      if(hasCouplers || equals(data,CFSTR("PetitOrgueStateVersion"),3)) {
        if(!readValues(CFDictionaryGetValue(dict,CFSTR("Stops")),r.stops,1))return false;
        r.hasStops=true;
      }
      if(hasCouplers) {
        if(!readValues(CFDictionaryGetValue(dict,CFSTR("Couplers")),r.couplers,1))return false;
        r.hasCouplers=true;
      }
      next.registration=std::move(r);
    }
  }
  result=std::move(next);return true;
}
inline void number(CFMutableDictionaryRef dict,CFStringRef key,std::int64_t value) {
  Owned<CFNumberRef> n(CFNumberCreate(kCFAllocatorDefault,kCFNumberSInt64Type,&value));if(!n)throw std::bad_alloc();
  CFDictionarySetValue(dict,key,n.get());
}
inline CFArrayRef channels(const std::int32_t *values) {
  Owned<CFMutableArrayRef> array(CFArrayCreateMutable(kCFAllocatorDefault,16,&kCFTypeArrayCallBacks));if(!array)throw std::bad_alloc();
  for(unsigned c=0;c<16;++c) {
    std::int64_t value=values[c];Owned<CFNumberRef> n(CFNumberCreate(kCFAllocatorDefault,kCFNumberSInt64Type,&value));if(!n)throw std::bad_alloc();
    CFArrayAppendValue(array.get(),n.get());
  }
  auto copy=CFArrayCreateCopy(kCFAllocatorDefault,array.get());if(!copy)throw std::bad_alloc();return copy;
}
inline CFArrayRef values(const std::vector<std::uint8_t> &values) {
  Owned<CFMutableArrayRef> array(CFArrayCreateMutable(kCFAllocatorDefault,values.size(),&kCFTypeArrayCallBacks));if(!array)throw std::bad_alloc();
  for(auto v:values) {std::int64_t value=v;Owned<CFNumberRef> n(CFNumberCreate(kCFAllocatorDefault,kCFNumberSInt64Type,&value));if(!n)throw std::bad_alloc();CFArrayAppendValue(array.get(),n.get());}
  auto result=CFArrayCreateCopy(kCFAllocatorDefault,array.get());if(!result)throw std::bad_alloc();return result;
}
inline CFDictionaryRef encode(const std::string &path,const Routing &routing,const std::optional<Registration> &registration,const std::string &presetName,const std::optional<OrganIdentity> &identity={}) {
  Owned<CFMutableDictionaryRef> root(CFDictionaryCreateMutable(kCFAllocatorDefault,0,&kCFTypeDictionaryKeyCallBacks,&kCFTypeDictionaryValueCallBacks));
  Owned<CFMutableDictionaryRef> data(CFDictionaryCreateMutable(kCFAllocatorDefault,0,&kCFTypeDictionaryKeyCallBacks,&kCFTypeDictionaryValueCallBacks));
  if(!root || !data)throw std::bad_alloc();
  number(root.get(),CFSTR(kAUPresetVersionKey),0);number(root.get(),CFSTR(kAUPresetTypeKey),description.componentType);
  number(root.get(),CFSTR(kAUPresetSubtypeKey),description.componentSubType);number(root.get(),CFSTR(kAUPresetManufacturerKey),description.componentManufacturer);
  Owned<CFStringRef> preset(CFStringCreateWithCString(nullptr,presetName.c_str(),kCFStringEncodingUTF8));if(!preset)throw std::bad_alloc();
  CFDictionarySetValue(root.get(),CFSTR(kAUPresetNameKey),preset.get());
  int stateVersion=4;
  if(registration && !registration->hasCouplers)stateVersion=registration->hasStops ? 3 : 2;
  if(identity)stateVersion=5;
  number(data.get(),CFSTR("PetitOrgueStateVersion"),stateVersion);
  Owned<CFStringRef> name(CFStringCreateWithCString(kCFAllocatorDefault,path.c_str(),kCFStringEncodingUTF8));
  Owned<CFArrayRef> manual(channels(routing.manual)),enclosure(channels(routing.enclosure));if(!name)throw std::bad_alloc();
  CFDictionarySetValue(data.get(),CFSTR("OrganPath"),name.get());CFDictionarySetValue(data.get(),CFSTR("ManualForChannel"),manual.get());
  CFDictionarySetValue(data.get(),CFSTR("EnclosureForChannel"),enclosure.get());
  if(identity) {
    Owned<CFMutableDictionaryRef> value(CFDictionaryCreateMutable(nullptr,0,&kCFTypeDictionaryKeyCallBacks,&kCFTypeDictionaryValueCallBacks));
    Owned<CFStringRef> digest(CFStringCreateWithCString(nullptr,identity->definitionSHA256.c_str(),kCFStringEncodingUTF8));
    if(!value || !digest)throw std::bad_alloc();
    number(value.get(),CFSTR("Version"),1);CFDictionarySetValue(value.get(),CFSTR("Algorithm"),CFSTR("SHA-256"));
    CFDictionarySetValue(value.get(),CFSTR("DefinitionSHA256"),digest.get());CFDictionarySetValue(data.get(),CFSTR("OrganIdentity"),value.get());
  }
  if(registration) {
    Owned<CFMutableDictionaryRef> r(CFDictionaryCreateMutable(kCFAllocatorDefault,0,&kCFTypeDictionaryKeyCallBacks,&kCFTypeDictionaryValueCallBacks));if(!r)throw std::bad_alloc();
    Owned<CFArrayRef> switches(values(registration->switches)),expression(values(registration->expression));
    if(registration->hasCouplers) {
      Owned<CFArrayRef> couplers(values(registration->couplers));
      CFDictionarySetValue(r.get(),CFSTR("Couplers"),couplers.get());
    }
    if(registration->hasStops){Owned<CFArrayRef> stops(values(registration->stops));CFDictionarySetValue(r.get(),CFSTR("Stops"),stops.get());}
    CFDictionarySetValue(r.get(),CFSTR("Switches"),switches.get());CFDictionarySetValue(r.get(),CFSTR("Expression"),expression.get());
    Owned<CFDictionaryRef> copy(CFDictionaryCreateCopy(kCFAllocatorDefault,r.get()));if(!copy)throw std::bad_alloc();
    CFDictionarySetValue(data.get(),CFSTR("Registration"),copy.get());
  } else CFDictionarySetValue(data.get(),CFSTR("Registration"),kCFBooleanFalse);
  Owned<CFDictionaryRef> payload(CFDictionaryCreateCopy(kCFAllocatorDefault,data.get()));if(!payload)throw std::bad_alloc();
  CFDictionarySetValue(root.get(),CFSTR(kAUPresetDataKey),payload.get());
  auto copy=CFDictionaryCreateCopy(kCFAllocatorDefault,root.get());if(!copy)throw std::bad_alloc();return copy;
}
}
