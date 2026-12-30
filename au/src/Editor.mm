// SPDX-License-Identifier: GPL-2.0-or-later
#import <AppKit/AppKit.h>
#import <AudioToolbox/AUCocoaUIView.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#include "Editor.h"
#import "ConsoleView.h"
#include "PetitOrgueAU.h"
#include "DiagnosticReport.h"
#include <cstdlib>
namespace api=petitorgue::au;

@interface POEditorDocument : NSView @end
@implementation POEditorDocument
- (BOOL)isFlipped{return YES;}
- (BOOL)isOpaque{return YES;}
- (void)drawRect:(NSRect)dirty {[NSColor.windowBackgroundColor setFill];NSRectFill(dirty);}
@end
@interface POEditorSwitch : NSButton
@property(nonatomic) uint64_t session;
@property(nonatomic) uint64_t generation;
@end
@implementation POEditorSwitch @end
@interface POEditorSlider : NSSlider
@property(nonatomic) uint64_t session;
@property(nonatomic) uint64_t generation;
@end
@implementation POEditorSlider @end
@interface POEditorRouting : NSPopUpButton
@property(nonatomic) uint64_t session;
@property(nonatomic) uint64_t generation;
@property(nonatomic) unsigned channel;
@property(nonatomic) BOOL expression;
@end
@implementation POEditorRouting @end

static NSDictionary *readDictionary(AudioUnit unit,AudioUnitPropertyID property){
  CFDictionaryRef value=nullptr;UInt32 size=sizeof(value);
  if(AudioUnitGetProperty(unit,property,kAudioUnitScope_Global,0,&value,&size))return nil;
  return CFBridgingRelease(value);
}
static NSTextField *label(NSString *text,NSRect frame,CGFloat size=13){
  NSTextField *v=[NSTextField labelWithString:text];v.frame=frame;v.font=[NSFont systemFontOfSize:size];v.autoresizingMask=NSViewWidthSizable;return v;
}
@interface PetitOrgueEditorV1 : NSView {
  AudioUnit _unit;
  NSTextField *_path,*_status,*_empty;
  NSView *_footer;
  NSButton *_select,*_load,*_unload,*_settings;
  NSPopover *_settingsPopover;
  NSScrollView *_scroll;
  NSPopUpButton *_panelChoice;
  POConsoleView *_console;
  NSDictionary *_consoleMetadata;
  POEditorDocument *_document;
  NSMutableArray<POEditorSwitch *> *_switches;
  NSMutableArray<POEditorSwitch *> *_stops;
  NSMutableArray<POEditorSwitch *> *_couplers;
  NSMutableArray<POEditorSlider *> *_sliders;
  NSMutableArray<POEditorRouting *> *_routing;
  NSTimer *_timer;
  NSOpenPanel *_panel;
  NSPanel *_about;
  NSString *_identity,*_error,*_selectedPath;
  NSString *_loadToken;
  NSProgressIndicator *_progress;
  NSButton *_cancel;
}
- (instancetype)initWithUnit:(AudioUnit)unit;
- (void)refresh;
- (void)loadPath:(NSString *)path;
- (void)submit:(api::BoundControlEvent)event;
- (void)rebuild:(NSDictionary *)metadata;
- (void)cancelLoad:(id)sender;
@end
@implementation PetitOrgueEditorV1
- (BOOL)isFlipped{return YES;}
- (BOOL)isOpaque{return YES;}
- (void)drawRect:(NSRect)dirty { [NSColor.windowBackgroundColor setFill];NSRectFill(dirty); }
- (instancetype)initWithUnit:(AudioUnit)unit {
  if(!(self=[super initWithFrame:NSMakeRect(0,0,960,576)]))return nil;
  _unit=unit;_switches=[NSMutableArray array];_stops=[NSMutableArray array];_couplers=[NSMutableArray array];_sliders=[NSMutableArray array];_routing=[NSMutableArray array];
  _empty=label(@"Select and load an organ to show its console.",NSZeroRect,14);
  _empty.alignment=NSTextAlignmentCenter;_empty.maximumNumberOfLines=3;_empty.lineBreakMode=NSLineBreakByWordWrapping;_empty.textColor=NSColor.secondaryLabelColor;
  _empty.identifier=@"consolePlaceholder";[self addSubview:_empty];
  _footer=[[NSView alloc] initWithFrame:NSZeroRect];_footer.identifier=@"footer";[self addSubview:_footer];
  _select=[NSButton buttonWithTitle:@"Select" target:self action:@selector(browse:)];_select.identifier=@"browse";
  _load=[NSButton buttonWithTitle:@"Load" target:self action:@selector(load:)];_load.identifier=@"load";
  _unload=[NSButton buttonWithTitle:@"Unload" target:self action:@selector(unload:)];_unload.identifier=@"unload";
  _settings=[NSButton buttonWithTitle:@"Settings" target:self action:@selector(showSettings:)];_settings.identifier=@"settings";
  for(NSButton *button in @[_select,_load,_unload,_settings]){
    button.controlSize=NSControlSizeSmall;button.font=[NSFont systemFontOfSize:NSFont.smallSystemFontSize];[_footer addSubview:button];
  }
  _status=label(@"No organ selected.",NSZeroRect,11);_status.identifier=@"status";
  _status.lineBreakMode=NSLineBreakByTruncatingMiddle;[_footer addSubview:_status];
  _progress=[[NSProgressIndicator alloc] initWithFrame:NSZeroRect];_progress.minValue=0;_progress.maxValue=1;_progress.hidden=YES;[_footer addSubview:_progress];
  _cancel=[NSButton buttonWithTitle:@"Cancel" target:self action:@selector(cancelLoad:)];
  _cancel.controlSize=NSControlSizeSmall;_cancel.font=[NSFont systemFontOfSize:NSFont.smallSystemFontSize];
  _cancel.identifier=@"cancelLoad";_cancel.hidden=YES;[_footer addSubview:_cancel];

  // Routing and fallback controls live in a separate transient settings surface.
  // The main console is a direct child: no clip view, border or scrollers.
  NSViewController *controller=[[NSViewController alloc] init];
  controller.view=[[POEditorDocument alloc] initWithFrame:NSMakeRect(0,0,640,560)];
  [controller.view addSubview:label(@"Settings",NSMakeRect(16,12,350,24),16)];
  NSButton *diagnostics=[NSButton buttonWithTitle:@"Copy diagnostics" target:self action:@selector(copyDiagnostics:)];
  diagnostics.frame=NSMakeRect(380,10,154,26);diagnostics.controlSize=NSControlSizeSmall;diagnostics.identifier=@"copyDiagnostics";
  diagnostics.toolTip=@"Copy playback information and failure counters without personal file paths. Nothing is uploaded.";
  [controller.view addSubview:diagnostics];
  NSButton *about=[NSButton buttonWithTitle:@"About…" target:self action:@selector(showAbout:)];
  about.frame=NSMakeRect(540,10,84,26);about.controlSize=NSControlSizeSmall;about.identifier=@"about";
  [controller.view addSubview:about];
  _path=[[NSTextField alloc] initWithFrame:NSMakeRect(16,44,608,24)];
  _path.placeholderString=@"Select an .organ file";_path.identifier=@"organPath";
  _path.cell.usesSingleLineMode=YES;_path.cell.scrollable=YES;_path.lineBreakMode=NSLineBreakByTruncatingMiddle;
  [controller.view addSubview:_path];
  [controller.view addSubview:label(@"Console panel",NSMakeRect(16,80,108,24))];
  _panelChoice=[[NSPopUpButton alloc] initWithFrame:NSMakeRect(128,76,496,26) pullsDown:NO];
  _panelChoice.target=self;_panelChoice.action=@selector(panelChanged:);_panelChoice.identifier=@"consolePanel";
  [controller.view addSubview:_panelChoice];
  _scroll=[[NSScrollView alloc] initWithFrame:NSMakeRect(0,114,640,446)];
  _scroll.hasVerticalScroller=YES;_scroll.autohidesScrollers=YES;_scroll.borderType=NSNoBorder;
  _document=[[POEditorDocument alloc] initWithFrame:NSMakeRect(0,0,640,446)];
  _document.autoresizingMask=NSViewWidthSizable;_scroll.documentView=_document;[controller.view addSubview:_scroll];
  _settingsPopover=[[NSPopover alloc] init];_settingsPopover.behavior=NSPopoverBehaviorTransient;
  _settingsPopover.contentViewController=controller;_settingsPopover.contentSize=controller.view.frame.size;
  [self refresh];return self;
}
- (void)viewDidMoveToWindow {
  [super viewDidMoveToWindow];[_timer invalidate];_timer=nil;
  if(self.window){__weak PetitOrgueEditorV1 *weakSelf=self;_timer=[NSTimer timerWithTimeInterval:0.25 repeats:YES block:^(NSTimer *){[weakSelf refresh];}];[NSRunLoop.mainRunLoop addTimer:_timer forMode:NSRunLoopCommonModes];[self refresh];}
  else {[self closeAbout:nil];[_settingsPopover close];[_panel cancel:nil];_panel=nil;[_progress stopAnimation:nil];[self cancelLoad:nil];}
}
- (void)dealloc {[_timer invalidate];[_panel cancel:nil];if(_about.sheetParent)[_about.sheetParent endSheet:_about];[_about orderOut:nil];}
- (void)layout {
  [super layout];
  const CGFloat width=self.bounds.size.width,height=self.bounds.size.height,footer=36;
  const CGFloat consoleHeight=MAX(0,height-footer);
  [_console fitInRect:NSMakeRect(0,0,width,consoleHeight)];
  _empty.frame=NSMakeRect(16,MAX(0,(consoleHeight-60)/2),MAX(0,width-32),60);
  _footer.frame=NSMakeRect(0,consoleHeight,width,footer);
  _select.frame=NSMakeRect(6,6,58,24);_load.frame=NSMakeRect(66,6,46,24);_unload.frame=NSMakeRect(114,6,60,24);
  _settings.frame=NSMakeRect(MAX(176,width-78),6,72,24);
  const CGFloat end=MAX(180,width-88);
  _cancel.frame=NSMakeRect(MAX(180,end-62),6,62,24);
  const CGFloat statusEnd=_cancel.hidden ? end : MAX(180,end-68);
  _status.frame=NSMakeRect(184,10,MAX(0,statusEnd-184),16);
  _progress.frame=NSMakeRect(184,29,MAX(0,statusEnd-184),3);
}
- (void)showSettings:(id)sender {
  if(_settingsPopover.shown){[_settingsPopover close];return;}
  [self refresh];
  [_settingsPopover showRelativeToRect:_settings.bounds ofView:_settings preferredEdge:NSMinYEdge];
}
- (void)closeAbout:(id)sender {
  if(_about.sheetParent)[_about.sheetParent endSheet:_about];
  [_about orderOut:nil];_about=nil;
}
- (void)copyDiagnostics:(NSButton *)sender {
  NSDictionary *snapshot=readDictionary(_unit,api::playbackDiagnostics);
  BOOL copied=NO;
  if(snapshot){
    NSString *report=diagnosticReport(snapshot,[NSBundle bundleForClass:self.class]);
    [NSPasteboard.generalPasteboard clearContents];copied=[NSPasteboard.generalPasteboard writeObjects:@[report]];
  }
  sender.title=copied ? @"Copied" : @"Copy failed";
  __weak NSButton *button=sender;
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW,2*NSEC_PER_SEC),dispatch_get_main_queue(),^{button.title=@"Copy diagnostics";});
}
- (void)showAbout:(id)sender {
  if(!self.window || _about.sheetParent)return;
  [_settingsPopover close];
  _about=[[NSPanel alloc] initWithContentRect:NSMakeRect(0,0,420,300) styleMask:NSWindowStyleMaskTitled backing:NSBackingStoreBuffered defer:NO];
  _about.releasedWhenClosed=NO;_about.title=@"About Petit Orgue";
  POEditorDocument *content=[[POEditorDocument alloc] initWithFrame:NSMakeRect(0,0,420,300)];_about.contentView=content;
  NSBundle *bundle=[NSBundle bundleForClass:self.class];
  NSString *version=[bundle objectForInfoDictionaryKey:@"CFBundleShortVersionString"] ?: @"";
  NSArray *lines=@[@"Petit Orgue",@"A virtual pipe organ for your DAW.",
    [NSString stringWithFormat:@"Version %@",version],@"Cuck coded by Yevhenii Zhytniuk",
    @"Powered by the GrandOrgue engine.",@"Free and open source · GPL v3 or later."];
  const CGFloat positions[]={22,60,89,130,173,195};
  for(NSUInteger n=0;n<lines.count;++n){
    NSTextField *text=label(lines[n],NSMakeRect(20,positions[n],380,n ? 22 : 32),n ? (n==3 ? 13 : 12) : 24);
    text.alignment=NSTextAlignmentCenter;
    if(!n)text.font=[NSFont systemFontOfSize:24 weight:NSFontWeightSemibold];
    else if(n!=3)text.textColor=NSColor.secondaryLabelColor;
    if(n==3)text.identifier=@"aboutCredit";
    [content addSubview:text];
  }
  NSButton *github=[NSButton buttonWithTitle:@"GitHub" target:self action:@selector(openGitHub:)];
  github.frame=NSMakeRect(20,250,80,28);github.identifier=@"aboutGitHub";[content addSubview:github];
  NSButton *licenses=[NSButton buttonWithTitle:@"Credits & Licenses" target:self action:@selector(showCredits:)];
  licenses.frame=NSMakeRect(106,250,168,28);licenses.identifier=@"aboutLicenses";[content addSubview:licenses];
  NSButton *done=[NSButton buttonWithTitle:@"Done" target:self action:@selector(closeAbout:)];
  done.frame=NSMakeRect(320,250,80,28);done.keyEquivalent=@"\r";done.identifier=@"aboutDone";[content addSubview:done];
  [self.window beginSheet:_about completionHandler:nil];
}
- (void)openGitHub:(id)sender {
  [NSWorkspace.sharedWorkspace openURL:[NSURL URLWithString:@"https://github.com/perkelekbder/PetitOrgue"]];
}
- (void)showCredits:(id)sender {
  if(!_about)return;
  NSBundle *bundle=[NSBundle bundleForClass:self.class];
  NSMutableString *text=[NSMutableString stringWithString:@"Petit Orgue\nCuck coded by Yevhenii Zhytniuk\n\nPowered by GrandOrgue, based on MyOrgan.\n\n"];
  NSURL *resources=bundle.resourceURL;
  NSMutableArray<NSURL *> *files=[NSMutableArray array];
  for(NSString *name in @[@"LICENSE",@"UPSTREAM_AUTHORS",@"GRANDORGUE_LICENSE",@"ZITACONVOLVER_LICENSE"])
    [files addObject:[resources URLByAppendingPathComponent:name]];
  NSURL *thirdParty=[resources URLByAppendingPathComponent:@"ThirdPartyLicenses"];
  NSDirectoryEnumerator *enumerator=[NSFileManager.defaultManager enumeratorAtURL:thirdParty includingPropertiesForKeys:@[NSURLIsRegularFileKey] options:NSDirectoryEnumerationSkipsHiddenFiles errorHandler:nil];
  NSMutableArray<NSURL *> *dependencies=[NSMutableArray array];
  for(NSURL *url in enumerator){NSNumber *regular=nil;[url getResourceValue:&regular forKey:NSURLIsRegularFileKey error:nil];if(regular.boolValue)[dependencies addObject:url];}
  [dependencies sortUsingComparator:^NSComparisonResult(NSURL *a,NSURL *b){return [a.path compare:b.path];}];[files addObjectsFromArray:dependencies];
  for(NSURL *url in files){
    NSString *body=[NSString stringWithContentsOfURL:url encoding:NSUTF8StringEncoding error:nil];
    NSString *name=[url.path substringFromIndex:resources.path.length+1];
    [text appendFormat:@"%@\n%@\n\n",name,body ?: @"This notice could not be read from the plug-in bundle."];
  }
  _about.title=@"Credits & Licenses";
  [_about setContentSize:NSMakeSize(600,440)];
  POEditorDocument *content=[[POEditorDocument alloc] initWithFrame:NSMakeRect(0,0,600,440)];_about.contentView=content;
  NSScrollView *scroll=[[NSScrollView alloc] initWithFrame:NSMakeRect(16,16,568,366)];scroll.hasVerticalScroller=YES;scroll.autohidesScrollers=YES;scroll.borderType=NSNoBorder;
  NSTextView *notices=[[NSTextView alloc] initWithFrame:NSMakeRect(0,0,scroll.contentSize.width,366)];
  notices.editable=NO;notices.richText=NO;notices.font=[NSFont systemFontOfSize:12];notices.string=text;notices.identifier=@"licenseNotices";
  notices.textContainerInset=NSMakeSize(8,8);notices.verticallyResizable=YES;notices.horizontallyResizable=NO;
  notices.autoresizingMask=NSViewWidthSizable;notices.textContainer.widthTracksTextView=YES;
  scroll.documentView=notices;[content addSubview:scroll];
  NSButton *done=[NSButton buttonWithTitle:@"Done" target:self action:@selector(closeAbout:)];
  done.frame=NSMakeRect(504,398,80,28);done.keyEquivalent=@"\r";done.identifier=@"aboutDone";[content addSubview:done];
}
- (void)panelChanged:(id)sender {
  NSArray *panels=_consoleMetadata[@"Panels"];
  NSInteger selected=_panelChoice.indexOfSelectedItem;
  if(selected<0 || NSUInteger(selected)>=panels.count)return;
  uint64_t session=std::strtoull([_consoleMetadata[@"ControlSession"] UTF8String],nullptr,10);
  uint64_t generation=std::strtoull([_consoleMetadata[@"ConfiguredGeneration"] UTF8String],nullptr,10);
  __weak PetitOrgueEditorV1 *weakSelf=self;
  [_console removeFromSuperview];
  _console=[[POConsoleView alloc] initWithPanel:panels[selected] action:^(unsigned kind,unsigned index,BOOL enabled){
    PetitOrgueEditorV1 *owner=weakSelf;if(!owner)return;
    UInt32 control=kind==1 ? api::switchControl : kind==2 ? api::stopControl : api::couplerControl;
    api::BoundControlEvent event{session,generation,0,control,kind==1 ? index+1 : index,UInt32(enabled)};
    [owner submit:event];
  }];
  [self addSubview:_console positioned:NSWindowBelow relativeTo:_empty];
  _empty.hidden=!_console.notice;_empty.stringValue=_console.notice ?: @"";
  self.needsLayout=YES;
  if(sender)[self refresh];
}
- (void)browse:(id)sender {
  if(_panel || !self.window)return;
  [_settingsPopover close];
  _panel=[NSOpenPanel openPanel];_panel.canChooseDirectories=NO;_panel.allowsMultipleSelection=NO;
  _panel.allowedContentTypes=@[[UTType typeWithFilenameExtension:@"organ"] ?: UTTypeData];
  __weak PetitOrgueEditorV1 *weakSelf=self;
  [_panel beginSheetModalForWindow:self.window completionHandler:^(NSModalResponse response){
    PetitOrgueEditorV1 *view=weakSelf;if(!view)return;
    NSURL *url=view->_panel.URL;view->_panel=nil;
    if(response==NSModalResponseOK && view.window && url){
      [view selectPath:url.path];
    }
  }];
}
- (void)selectPath:(NSString *)path {
  _selectedPath=[path copy];_path.stringValue=path;_error=nil;[self refresh];
}
- (void)load:(id)sender {[self loadPath:_path.stringValue];}
- (void)unload:(id)sender {[self loadPath:@""];}
- (void)loadPath:(NSString *)path {
  _selectedPath=nil;
  NSString *token=NSUUID.UUID.UUIDString;
  NSDictionary *request=@{@"Path":path,@"Token":token};CFDictionaryRef value=(__bridge CFDictionaryRef)request;
  const auto status=AudioUnitSetProperty(_unit,api::asyncOrganRequest,kAudioUnitScope_Global,0,&value,sizeof(value));
  _error=status ? [NSString stringWithFormat:@"Could not load the organ (error %d). The previous selection is kept.",int(status)] : nil;
  if(!status){_path.stringValue=path;_loadToken=token;}
  [self refresh];
}
- (void)cancelLoad:(id)sender {
  if(!_loadToken)return;CFStringRef token=(__bridge CFStringRef)_loadToken;
  const auto result=AudioUnitSetProperty(_unit,api::cancelAsyncLoad,kAudioUnitScope_Global,0,&token,sizeof(token));
  _loadToken=nil;if(!result)_error=@"Loading cancelled. The previous selection is kept.";
  if(self.window)[self refresh];
}
- (void)switchChanged:(POEditorSwitch *)sender {
  api::BoundControlEvent e{sender.session,sender.generation,0,api::switchControl,UInt32(sender.tag),UInt32(sender.state==NSControlStateValueOn)};
  [self submit:e];
}
- (void)stopChanged:(POEditorSwitch *)sender {
  api::BoundControlEvent e{sender.session,sender.generation,0,api::stopControl,UInt32(sender.tag),UInt32(sender.state==NSControlStateValueOn)};
  [self submit:e];
}
- (void)couplerChanged:(POEditorSwitch *)sender {
  api::BoundControlEvent event{sender.session,sender.generation,0,api::couplerControl,
    UInt32(sender.tag),UInt32(sender.state==NSControlStateValueOn)};
  [self submit:event];
}
- (void)expressionChanged:(POEditorSlider *)sender {
  api::BoundControlEvent e{sender.session,sender.generation,0,api::expressionControl,UInt32(sender.tag),UInt32(sender.integerValue)};
  [self submit:e];
}
- (void)routingChanged:(POEditorRouting *)sender {
  api::Routing current;
  UInt32 size=sizeof(current);
  OSStatus status=AudioUnitGetProperty(_unit,api::midiRouting,kAudioUnitScope_Global,0,&current,&size);
  if(!status && size==sizeof(current)){
    api::BoundMidiRouting route{sender.session,sender.generation,sender.channel,
      current.manual[sender.channel],current.enclosure[sender.channel],0};
    if(sender.expression)route.enclosure=std::int32_t(sender.selectedItem.tag);
    else route.manual=std::int32_t(sender.selectedItem.tag);
    status=AudioUnitSetProperty(_unit,api::boundMidiRouting,kAudioUnitScope_Global,0,&route,sizeof(route));
  }
  _error=status ? @"Could not change MIDI routing. Wait for the organ to be ready and try again." : nil;
  [self refresh];
}
- (void)submit:(api::BoundControlEvent)event {
  const auto status=AudioUnitSetProperty(_unit,api::boundControlEvent,kAudioUnitScope_Global,0,&event,sizeof(event));
  _error=status ? @"The organ changed or is busy. Wait for it to be ready, then try again." : nil;
  [self refresh];
}
- (void)rebuild:(NSDictionary *)metadata {
  for(NSView *v in _document.subviews.copy)[v removeFromSuperview];[_switches removeAllObjects];[_stops removeAllObjects];[_couplers removeAllObjects];[_sliders removeAllObjects];[_routing removeAllObjects];
  const uint64_t session=std::strtoull([metadata[@"ControlSession"] UTF8String],nullptr,10),generation=std::strtoull([metadata[@"ConfiguredGeneration"] UTF8String],nullptr,10);
  _consoleMetadata=metadata;
  [_panelChoice removeAllItems];
  for(NSDictionary *panel in metadata[@"Panels"])
    [_panelChoice.menu addItemWithTitle:panel[@"Name"] action:nil keyEquivalent:@""];
  _panelChoice.enabled=_panelChoice.numberOfItems>0;
  if(!_panelChoice.numberOfItems){
    [_console removeFromSuperview];_console=nil;_empty.hidden=NO;
    _empty.stringValue=[metadata[@"OrganPath"] length] ? @"No console artwork available. Open Settings for organ controls." : @"Select and load an organ to show its console.";
  } else [self panelChanged:nil];
  self.needsLayout=YES;
  CGFloat y=14,width=_scroll.contentSize.width-28;
  [_document addSubview:label(@"MIDI Routing",NSMakeRect(14,y,width,24),15)];
  y+=30;
  [_document addSubview:label(@"Channel",NSMakeRect(14,y,70,22))];
  [_document addSubview:label(@"Manual / pedal",NSMakeRect(90,y,240,22))];
  [_document addSubview:label(@"Expression (CC11)",NSMakeRect(350,y,240,22))];
  y+=26;
  for(unsigned channel=0;channel<16;++channel){
    [_document addSubview:label([NSString stringWithFormat:@"%u",channel+1],NSMakeRect(14,y,70,26))];
    for(unsigned kind=0;kind<2;++kind){
      POEditorRouting *popup=[[POEditorRouting alloc] initWithFrame:NSMakeRect(kind ? 350 : 90,y,240,26) pullsDown:NO];
      popup.session=session;
      popup.generation=generation;
      popup.channel=channel;
      popup.expression=kind!=0;
      popup.target=self;
      popup.action=@selector(routingChanged:);
      popup.identifier=[NSString stringWithFormat:@"routing-%@-%u",kind ? @"expression" : @"manual",channel+1];
      popup.accessibilityLabel=[NSString stringWithFormat:@"Channel %u %@",channel+1,kind ? @"expression" : @"manual"];
      [popup addItemWithTitle:@"Disconnected"];
      popup.lastItem.tag=-1;
      NSArray *choices=kind ? metadata[@"Enclosures"] : metadata[@"Manuals"];
      for(NSDictionary *choice in choices){
        [popup addItemWithTitle:[NSString stringWithFormat:@"%@ (%@)",choice[@"Name"],choice[@"Index"]]];
        popup.lastItem.tag=[choice[@"Index"] integerValue];
      }
      [_document addSubview:popup];
      [_routing addObject:popup];
    }
    y+=32;
  }
  y+=14;
  for(NSDictionary *m in metadata[@"Manuals"]){NSString *text=[NSString stringWithFormat:@"%@ · MIDI %@–%ld",m[@"Name"],m[@"FirstMIDINote"],[m[@"FirstMIDINote"] integerValue]+[m[@"KeyCount"] integerValue]-1];[_document addSubview:label(text,NSMakeRect(14,y,width,22))];y+=26;}
  for(NSDictionary *manual in metadata[@"Manuals"]){
    NSArray *couplers=[metadata[@"Couplers"] filteredArrayUsingPredicate:
      [NSPredicate predicateWithBlock:^BOOL(NSDictionary *coupler,NSDictionary *bindings){
        return [coupler[@"Manual"] isEqual:manual[@"Index"]];
      }]];
    if(!couplers.count)continue;
    y+=10;
    [_document addSubview:label([NSString stringWithFormat:@"%@ · Couplers",manual[@"Name"]],NSMakeRect(14,y,width,24),15)];
    y+=30;
    for(NSDictionary *coupler in couplers){
      POEditorSwitch *button=[[POEditorSwitch alloc] initWithFrame:NSMakeRect(14,y,width,26)];
      [button setButtonType:NSButtonTypeSwitch];
      button.title=coupler[@"Name"];
      button.tag=[coupler[@"Index"] integerValue];
      button.session=session;
      button.generation=generation;
      button.target=self;
      button.action=@selector(couplerChanged:);
      button.autoresizingMask=NSViewWidthSizable;
      button.identifier=[NSString stringWithFormat:@"coupler-%ld",button.tag];
      if([coupler[@"ReadOnly"] boolValue])button.toolTip=@"Derived from other controls";
      [_document addSubview:button];
      [_couplers addObject:button];
      y+=30;
    }
  }
  for(NSDictionary *manual in metadata[@"Manuals"]){
    NSArray *stops=[metadata[@"Stops"] filteredArrayUsingPredicate:[NSPredicate predicateWithBlock:^BOOL(NSDictionary *stop,NSDictionary *bindings){return [stop[@"Manual"] isEqual:manual[@"Index"]];}]];
    if(!stops.count)continue;
    y+=10;[_document addSubview:label([NSString stringWithFormat:@"%@ · Stops",manual[@"Name"]],NSMakeRect(14,y,width,24),15)];y+=30;
    for(NSDictionary *s in stops){
      POEditorSwitch *b=[[POEditorSwitch alloc] initWithFrame:NSMakeRect(14,y,width,26)];[b setButtonType:NSButtonTypeSwitch];b.title=s[@"Name"];b.tag=[s[@"Index"] integerValue];b.session=session;b.generation=generation;b.target=self;b.action=@selector(stopChanged:);b.autoresizingMask=NSViewWidthSizable;b.identifier=[NSString stringWithFormat:@"stop-%ld",b.tag];b.toolTip=[s[@"ReadOnly"] boolValue] ? @"Derived from other controls" : nil;
      [_document addSubview:b];[_stops addObject:b];y+=30;
    }
  }
  y+=10;[_document addSubview:label(@"Switches",NSMakeRect(14,y,width,24),15)];y+=30;
  if(![metadata[@"Switches"] count]){[_document addSubview:label(@"This organ has no exposed switch controls.",NSMakeRect(14,y,width,22))];y+=30;}
  for(NSDictionary *s in metadata[@"Switches"]){
    POEditorSwitch *b=[[POEditorSwitch alloc] initWithFrame:NSMakeRect(14,y,width,26)];[b setButtonType:NSButtonTypeSwitch];b.title=s[@"Name"];b.tag=[s[@"Number"] integerValue];b.session=session;b.generation=generation;b.target=self;b.action=@selector(switchChanged:);b.autoresizingMask=NSViewWidthSizable;b.identifier=[NSString stringWithFormat:@"switch-%ld",b.tag];b.toolTip=[s[@"ReadOnly"] boolValue] ? @"Derived from other controls" : nil;
    [_document addSubview:b];[_switches addObject:b];y+=30;
  }
  y+=12;[_document addSubview:label(@"Expression",NSMakeRect(14,y,width,24),15)];y+=30;
  for(NSDictionary *e in metadata[@"Enclosures"]){
    [_document addSubview:label(e[@"Name"],NSMakeRect(14,y,width,22))];y+=24;
    POEditorSlider *s=[[POEditorSlider alloc] initWithFrame:NSMakeRect(14,y,width,24)];s.minValue=0;s.maxValue=127;s.continuous=NO;s.tag=[e[@"Index"] integerValue];s.session=session;s.generation=generation;s.target=self;s.action=@selector(expressionChanged:);s.autoresizingMask=NSViewWidthSizable;s.identifier=[NSString stringWithFormat:@"expression-%ld",s.tag];s.accessibilityLabel=e[@"Name"];
    [_document addSubview:s];[_sliders addObject:s];y+=38;
  }
  _document.frame=NSMakeRect(0,0,_scroll.contentSize.width,MAX(y+14,_scroll.contentSize.height));
}
- (void)refresh {
  NSDictionary *load=readDictionary(_unit,api::asyncLoadStatus);
  BOOL finalizing=[load[@"State"] isEqual:@"Finalizing"];
  BOOL loading=finalizing || [load[@"State"] isEqual:@"Queued"] || [load[@"State"] isEqual:@"Preparing"];
  if(_loadToken && !loading && ![load[@"State"] isEqual:@"Selected"] && [_loadToken isEqual:load[@"Token"]]) {
    if([load[@"State"] isEqual:@"Failed"]){
      NSString *detail=[load[@"Message"] isKindOfClass:NSString.class] ? load[@"Message"] : @"";
      _error=detail.length ? [NSString stringWithFormat:@"Could not load: %@ (error %@). The previous selection is kept.",detail,load[@"Error"]] : [NSString stringWithFormat:@"Could not load the organ (error %@). The previous selection is kept.",load[@"Error"]];
    }
    else if([load[@"State"] isEqual:@"Cancelled"])_error=@"Loading cancelled. The previous selection is kept.";
    _loadToken=nil;
  }
  _progress.hidden=!loading;_cancel.hidden=!loading;_cancel.enabled=loading && !finalizing && [_loadToken isEqual:load[@"Token"]];
  if(loading){double total=[load[@"Total"] doubleValue];_progress.indeterminate=total<=0;if(total>0){[_progress stopAnimation:nil];_progress.doubleValue=MIN(1.0,[load[@"Completed"] doubleValue]/total);}else [_progress startAnimation:nil];}
  else [_progress stopAnimation:nil];
  NSDictionary *m=readDictionary(_unit,api::organMetadata);if(!m)return;
  NSString *identity=[NSString stringWithFormat:@"%@/%@/%@",m[@"ControlSession"],m[@"ConfiguredGeneration"],m[@"OrganPath"]];
  if(![_identity isEqual:identity]){_identity=identity;[self rebuild:m];if(!_path.currentEditor && !loading && !_selectedPath)_path.stringValue=m[@"OrganPath"] ?: @"";}
  BOOL ready=[m[@"Loaded"] boolValue] && ![m[@"ConfiguredGeneration"] isEqual:@"0"] && [m[@"ConfiguredGeneration"] isEqual:m[@"InstalledGeneration"]];
  _status.textColor=(!loading && _error) ? NSColor.systemRedColor : NSColor.secondaryLabelColor;
  _status.stringValue=loading ? (finalizing ? (ready ? @"Securing sample RAM… Finishing the organ switch." : @"Finishing organ switch… Play a note if the audio host is idle.") : @"Preparing organ… You can keep playing or cancel this load.") : (_error ?: (ready ? ([m[@"Name"] length] ? m[@"Name"] : @"Ready") : ([m[@"OrganPath"] length] ? @"Waiting for the audio host to initialize or adopt the organ…" : @"Select an .organ file to begin.")));
  if(_console.notice && ready && !loading && !_error)_status.stringValue=_console.notice;
  if(ready && !loading && !_error && [m[@"SampleMemoryBytes"] unsignedLongLongValue]){
    const double gib=[m[@"SampleMemoryBytes"] doubleValue]/(1024.0*1024*1024);
    const BOOL resident=[m[@"ResidentSampleBytes"] unsignedLongLongValue]>=[m[@"SampleMemoryBytes"] unsignedLongLongValue];
    NSString *amount=gib>=1 ? [NSString stringWithFormat:@"%.1f GiB",gib] : [NSString stringWithFormat:@"%.0f MiB",gib*1024];
    NSString *memory=resident ? [NSString stringWithFormat:@"Sample RAM: %@ resident.",amount] :
      [NSString stringWithFormat:@"Sample RAM: %@; residency unavailable (%@). Paging may interrupt playback.",amount,m[@"SampleMemoryStatus"] ?: @"system limit"];
    _status.stringValue=[_status.stringValue stringByAppendingFormat:@" %@",memory];
    if(!resident && gib>=1)_status.textColor=NSColor.systemOrangeColor;
  }
  if(_selectedPath && !loading && !_error){
    _status.stringValue=[NSString stringWithFormat:@"Selected: %@ — click Load.",_selectedPath.lastPathComponent];
    _status.textColor=NSColor.secondaryLabelColor;
  }
  _status.toolTip=_selectedPath && !loading && !_error ? _selectedPath : _status.stringValue;
  _load.toolTip=_path.stringValue.length ? _path.stringValue : @"Select an organ first";
  self.needsLayout=YES;
  NSDictionary *state=readDictionary(_unit,kAudioUnitProperty_ClassInfo);NSDictionary *registration=state[@"data"][@"Registration"];
  NSDictionary *configuration=state[@"data"];
  for(POEditorRouting *popup in _routing){
    NSArray *channels=configuration[popup.expression ? @"EnclosureForChannel" : @"ManualForChannel"];
    popup.enabled=ready && !loading && channels.count==16;
    if(channels.count!=16)continue;
    NSInteger destination=[channels[popup.channel] integerValue];
    if(![popup.menu itemWithTag:destination]){
      [popup addItemWithTitle:[NSString stringWithFormat:@"Unavailable (%ld)",destination]];
      popup.lastItem.tag=destination;
      popup.lastItem.enabled=NO;
    }
    if(popup.selectedItem.tag!=destination)[popup selectItemWithTag:destination];
  }
  NSArray *switchValues=[registration isKindOfClass:NSDictionary.class] ? registration[@"Switches"] : nil;
  NSArray *expressionValues=[registration isKindOfClass:NSDictionary.class] ? registration[@"Expression"] : nil;
  [_console updateMetadata:m registration:[registration isKindOfClass:NSDictionary.class] ? registration : @{} ready:ready && !loading];
  NSArray *couplerValues=[registration isKindOfClass:NSDictionary.class] ? registration[@"Couplers"] : nil;
  for(POEditorSwitch *button in _couplers){
    NSUInteger index=NSUInteger(button.tag);
    button.enabled=ready && index<couplerValues.count && ![m[@"Couplers"][index][@"ReadOnly"] boolValue];
    if(index<couplerValues.count)button.state=[couplerValues[index] boolValue] ? NSControlStateValueOn : NSControlStateValueOff;
  }
  NSArray *stopValues=[registration isKindOfClass:NSDictionary.class] ? registration[@"Stops"] : nil;
  for(POEditorSwitch *b in _stops){NSUInteger n=NSUInteger(b.tag);b.enabled=ready && ![m[@"Stops"][n][@"ReadOnly"] boolValue];if(n<stopValues.count)b.state=[stopValues[n] boolValue] ? NSControlStateValueOn : NSControlStateValueOff;}
  NSArray *descriptors=m[@"Switches"];
  for(NSUInteger n=0;n<_switches.count;++n){POEditorSwitch *b=_switches[n];b.enabled=ready && ![descriptors[n][@"ReadOnly"] boolValue];if(n<switchValues.count)b.state=[switchValues[n] boolValue] ? NSControlStateValueOn : NSControlStateValueOff;}
  for(POEditorSlider *s in _sliders){s.enabled=ready;if(NSUInteger(s.tag)<expressionValues.count)s.integerValue=[expressionValues[s.tag] integerValue];}
}
@end

@interface PetitOrgueViewFactoryV1 : NSObject <AUCocoaUIBase> @end
@implementation PetitOrgueViewFactoryV1
- (unsigned)interfaceVersion{return 0;}
- (NSString *)description{return [@"Petit Orgue organ controls" copy];}
- (NSView *)uiViewForAudioUnit:(AudioUnit)unit withSize:(NSSize)size {
  if(!NSThread.isMainThread || !unit)return nil;return [[PetitOrgueEditorV1 alloc] initWithUnit:unit];
}
@end
OSStatus petitOrgueCopyEditorInfo(AudioUnitCocoaViewInfo &info){
  @autoreleasepool {
    NSURL *url=[NSBundle bundleForClass:PetitOrgueViewFactoryV1.class].bundleURL;if(!url)return kAudioUnitErr_InvalidPropertyValue;
    info.mCocoaAUViewBundleLocation=(CFURLRef)CFBridgingRetain(url);
    info.mCocoaAUViewClass[0]=(CFStringRef)CFBridgingRetain(NSStringFromClass(PetitOrgueViewFactoryV1.class));return noErr;
  }
}
