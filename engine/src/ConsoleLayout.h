// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "petitorgue/InstrumentInfo.h"
#include <wx/string.h>
#include <map>
#include <filesystem>
#include <charconv>
#include <algorithm>

namespace petitorgue {
using ConsoleSection=std::map<std::string,std::string>;
inline std::vector<ConsolePanelInfo> consoleLayout(
    const std::filesystem::path &path,
    const std::map<wxString,std::map<wxString,wxString>> &source) {
  std::map<std::string,ConsoleSection> sections;
  for(const auto &[name,entries]:source)
    for(const auto &[key,value]:entries)
      sections[name.ToStdString(wxConvUTF8)][key.ToStdString(wxConvUTF8)]=value.ToStdString(wxConvUTF8);
  auto text=[](const ConsoleSection &s,const std::string &key) {
    auto i=s.find(key);return i==s.end() ? std::string() : i->second;
  };
  auto isNo=[&](const ConsoleSection &s,const std::string &key) {
    auto value=text(s,key);return value=="N" || value=="n";
  };
  auto number=[&](const ConsoleSection &s,const std::string &key,int fallback=0) {
    auto value=text(s,key);int result=0;
    auto parsed=std::from_chars(value.data(),value.data()+value.size(),result);
    return parsed.ec==std::errc() && parsed.ptr==value.data()+value.size() && result>=0 && result<=16384 ? result : fallback;
  };
  auto key=[](const std::string &prefix,unsigned index) {
    auto n=std::to_string(index);return prefix+std::string(n.size()<3 ? 3-n.size() : 0,'0')+n;
  };
  auto asset=[&](std::string value) {
    if(value.empty())return value;
    std::replace(value.begin(),value.end(),'\\','/');
    return (path.parent_path()/value).lexically_normal().string();
  };
  const auto &organ=sections["Organ"];
  struct Binding {unsigned kind,index;};
  std::map<std::string,Binding> bindings;
  std::map<std::pair<unsigned,unsigned>,Binding> stops,couplers;
  for(unsigned n=1;n<=unsigned(number(organ,"NumberOfSwitches"));++n)
    bindings[key("Switch",n)]={1,n-1};
  unsigned stopIndex=0,couplerIndex=0;
  unsigned first=(text(organ,"HasPedals")=="Y" || text(organ,"HasPedals")=="y") ? 0 : 1;
  for(unsigned m=first;m<=unsigned(number(organ,"NumberOfManuals"));++m){
    const auto &manual=sections[key("Manual",m)];
    for(unsigned n=1;n<=unsigned(number(manual,"NumberOfStops"));++n){
      Binding b{2,stopIndex++};stops[{m,n}]=b;bindings[key("Stop",number(manual,key("Stop",n)))]=b;
    }
    for(unsigned n=1;n<=unsigned(number(manual,"NumberOfCouplers"));++n){
      Binding b{3,couplerIndex++};couplers[{m,n}]=b;bindings[key("Coupler",number(manual,key("Coupler",n)))]=b;
    }
  }
  const bool modern=sections.contains("Panel000");
  std::vector<ConsolePanelInfo> result;
  for(unsigned panel=0;panel<=unsigned(number(organ,"NumberOfPanels"));++panel){
    std::string group=panel ? key("Panel",panel) : "Organ";
    if(!panel && modern)group="Panel000";
    const auto &definition=sections[group];
    int width=number(definition,"DispScreenSizeHoriz"),height=number(definition,"DispScreenSizeVert");
    if(!width || !height)continue; // Automatic legacy layouts require GrandOrgue's built-in artwork.
    ConsolePanelInfo info;
    info.name=text(definition,"Name");if(info.name.empty())info.name=panel ? group : "Console";
    info.width=width;info.height=height;
    auto layer=[&](const ConsoleSection &s,Binding binding,const std::string &name){
      if(isNo(s,"Displayed"))return;
      ConsoleLayerInfo item;
      item.offImage=asset(text(s,binding.kind ? "ImageOff" : "Image"));
      item.onImage=asset(text(s,"ImageOn"));
      if(item.offImage.empty() || (binding.kind && item.onImage.empty()))return;
      item.x=number(s,"PositionX",binding.kind ? -1 : 0);item.y=number(s,"PositionY",binding.kind ? -1 : 0);
      if(item.x<0 || item.y<0)return;
      item.width=number(s,"Width");item.height=number(s,"Height");
      item.mouseX=number(s,"MouseRectLeft");item.mouseY=number(s,"MouseRectTop");
      item.mouseWidth=number(s,"MouseRectWidth");item.mouseHeight=number(s,"MouseRectHeight");
      item.radius=number(s,"MouseRadius",-1);
      item.kind=binding.kind;item.index=binding.index;item.name=name;
      item.offMask=asset(text(s,binding.kind ? "MaskOff" : "Mask"));item.onMask=asset(text(s,"MaskOn"));
      // Tiled/cropped artwork needs separate rendering support. Do not misplace it.
      item.tiled=number(s,"TileOffsetX") || number(s,"TileOffsetY");
      info.layers.push_back(std::move(item));
    };
    for(unsigned n=1;n<=unsigned(number(definition,"NumberOfImages"));++n){
      std::string name=(panel || modern) ? key("Panel",panel)+key("Image",n) : key("Image",n);
      layer(sections[name],{0,0},name);
    }
    if(modern){
      for(unsigned n=1;n<=unsigned(number(definition,"NumberOfGUIElements"));++n){
        const auto &s=sections[key("Panel",panel)+key("Element",n)];
        auto type=text(s,"Type");Binding b{0,0};bool valid=false;
        if(type=="Image"){valid=true;}
        else if(type=="Switch"){int index=number(s,"Switch");if(index>0){b={1,unsigned(index-1)};valid=true;}}
        else if(type=="Stop" || type=="Coupler"){
          auto &mapping=type=="Stop" ? stops : couplers;
          auto i=mapping.find({unsigned(number(s,"Manual")),unsigned(number(s,type))});
          if(i!=mapping.end()){b=i->second;valid=true;}
        }
        if(valid)layer(s,b,text(s,"DispLabelText"));
      }
    } else {
      if(!panel){
        for(const auto &[name,binding]:bindings)
          layer(sections[name],binding,text(sections[name],"Name"));
      } else {
        for(unsigned n=1;n<=unsigned(number(definition,"NumberOfSwitches"));++n){
          auto name=key("Switch",number(definition,key("Switch",n)));
          auto found=bindings.find(name);
          if(found!=bindings.end())layer(sections[key("Panel",panel)+name],found->second,text(sections[name],"Name"));
        }
        for(const auto &type:{std::string("Stop"),std::string("Coupler")}){
          const auto &mapping=type=="Stop" ? stops : couplers;
          for(unsigned n=1;n<=unsigned(number(definition,"NumberOf"+type+"s"));++n){
            auto name=key(type,n);
            auto found=mapping.find({unsigned(number(definition,name+"Manual")),unsigned(number(definition,name))});
            if(found!=mapping.end())layer(sections[key("Panel",panel)+name],found->second,name);
          }
        }
      }
    }
    if(!info.layers.empty())result.push_back(std::move(info));
  }
  return result;
}
}
