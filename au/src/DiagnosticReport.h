// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#import <AppKit/AppKit.h>
#include <mach/mach.h>
#include <sys/sysctl.h>

// UI/control lane only. System queries and text formatting never run in render.
static NSString *diagnosticReport(NSDictionary *d,NSBundle *bundle) {
  auto bytes=[](unsigned long long value){return [NSString stringWithFormat:@"%llu bytes (%.2f GiB)",value,double(value)/(1024.0*1024*1024)];};
  auto yes=[](id value){return [value boolValue] ? @"yes" : @"no";};
  char model[256]{};size_t size=sizeof(model);
  NSString *machine=sysctlbyname("hw.model",model,&size,nullptr,0)==0 ? [NSString stringWithUTF8String:model] : @"unavailable";
  NSBundle *host=NSBundle.mainBundle;
  NSMutableArray<NSString *> *lines=[NSMutableArray arrayWithArray:@[
    @"Petit Orgue playback diagnostics (report 1)",
    [NSString stringWithFormat:@"Version: %@ (build %@)",[bundle objectForInfoDictionaryKey:@"CFBundleShortVersionString"] ?: @"unknown",[bundle objectForInfoDictionaryKey:@"CFBundleVersion"] ?: @"unknown"],
    [NSString stringWithFormat:@"macOS: %@",NSProcessInfo.processInfo.operatingSystemVersionString],
    [NSString stringWithFormat:@"Mac model: %@",machine ?: @"unavailable"],
    [NSString stringWithFormat:@"Physical RAM: %@",bytes(NSProcessInfo.processInfo.physicalMemory)],
    [NSString stringWithFormat:@"Host process (may be an AU bridge): %@",NSProcessInfo.processInfo.processName],
    [NSString stringWithFormat:@"Host process bundle: %@; version %@",host.bundleIdentifier ?: @"unavailable",[host objectForInfoDictionaryKey:@"CFBundleShortVersionString"] ?: @"unavailable"]
  ]];
  task_vm_info_data_t vm{};mach_msg_type_number_t count=TASK_VM_INFO_COUNT;
  if(task_info(mach_task_self(),TASK_VM_INFO,reinterpret_cast<task_info_t>(&vm),&count)==KERN_SUCCESS){
    [lines addObject:[NSString stringWithFormat:@"Host process footprint (may include other instances): %@",bytes(vm.phys_footprint)]];
    [lines addObject:[NSString stringWithFormat:@"Host process compressed memory: %@",bytes(vm.compressed)]];
  }
  const auto hostPort=mach_host_self();vm_size_t page=0;vm_statistics64_data_t memory{};count=HOST_VM_INFO64_COUNT;
  if(host_page_size(hostPort,&page)==KERN_SUCCESS && host_statistics64(hostPort,HOST_VM_INFO64,reinterpret_cast<host_info64_t>(&memory),&count)==KERN_SUCCESS)
    [lines addObject:[NSString stringWithFormat:@"System free RAM (excludes reclaimable caches): %@",bytes(std::uint64_t(memory.free_count)*page)]];
  mach_port_deallocate(mach_task_self(),hostPort);
  [lines addObjectsFromArray:@[
    @"",[NSString stringWithFormat:@"Initialized: %@; background loading: %@",yes(d[@"Initialized"]),yes(d[@"Loading"])],
    [NSString stringWithFormat:@"Configured organ: %@",[d[@"OrganName"] length] ? d[@"OrganName"] : @"none / not prepared"],
    [NSString stringWithFormat:@"Definition filename only: %@",[d[@"OrganDefinition"] length] ? d[@"OrganDefinition"] : @"none"],
    [NSString stringWithFormat:@"Session: %@; configured generation: %@; installed generation: %@",d[@"ControlSession"],d[@"ConfiguredGeneration"],d[@"InstalledGeneration"]],
    [NSString stringWithFormat:@"Sample rate: %@ Hz; offline render mode: %@",d[@"SampleRate"],yes(d[@"OfflineRender"])],
    [NSString stringWithFormat:@"Host maximum frames per slice: %@ (a limit, not the device buffer setting)",d[@"MaximumFramesPerSlice"]],
    [NSString stringWithFormat:@"Observed render frames: last %@; minimum %@; maximum %@ (0 = none)",d[@"ObservedLastFrames"],d[@"ObservedMinimumFrames"],d[@"ObservedMaximumFrames"]],
    @"Processing: 64-sample blocks; MIDI/control changes rounded to this grid",
    [NSString stringWithFormat:@"Reported latency: %@ samples; engine master gain: 0 dB",d[@"LatencyFrames"]],
    [NSString stringWithFormat:@"Sample pool: %@; resident: %@; status: %@",bytes([d[@"SampleMemoryBytes"] unsignedLongLongValue]),bytes([d[@"ResidentSampleBytes"] unsignedLongLongValue]),d[@"SampleMemoryStatus"]]
  ]];
  if([d[@"RegistrationAvailable"] boolValue]){
    [lines addObject:[NSString stringWithFormat:@"Enabled stops: %@; couplers: %@; switches: %@ (includes derived controls)",d[@"EnabledStops"],d[@"EnabledCouplers"],d[@"EnabledSwitches"]]];
    [lines addObject:[NSString stringWithFormat:@"Enabled stop indices (zero-based): %@",d[@"EnabledStopIndices"]]];
    [lines addObject:[NSString stringWithFormat:@"Enabled coupler indices (zero-based): %@",d[@"EnabledCouplerIndices"]]];
    [lines addObject:[NSString stringWithFormat:@"Enabled switch numbers (one-based): %@",d[@"EnabledSwitchNumbers"]]];
    [lines addObject:[NSString stringWithFormat:@"Expression index:value (0-127): %@",d[@"ExpressionValues"]]];
  } else [lines addObject:@"Registration snapshot: unavailable / waiting for organ adoption"];
  for(unsigned channel=0;channel<16;++channel){
    NSNumber *manual=d[@"ManualForChannel"][channel],*expression=d[@"EnclosureForChannel"][channel];
    if(manual.intValue<0 && expression.intValue<0)continue;
    [lines addObject:[NSString stringWithFormat:@"MIDI channel %u: manual %@; CC11 expression index %@ (-1 = disconnected)",channel+1,manual,expression]];
  }
  const BOOL current=[d[@"Initialized"] boolValue] && [d[@"OrganPrepared"] boolValue] && [d[@"VoiceGenerationStable"] boolValue] &&
    ![d[@"VoiceGeneration"] isEqual:@"0"] && [d[@"VoiceGeneration"] isEqual:d[@"InstalledGeneration"]] && [d[@"VoiceGeneration"] isEqual:d[@"ConfiguredGeneration"]];
  if(current){
    [lines addObject:[NSString stringWithFormat:@"Voice pool limit: %@; active at last slice: %@; peak since organ preparation: %@",d[@"VoiceLimit"],d[@"ActiveVoices"],d[@"PeakVoices"]]];
    [lines addObject:[NSString stringWithFormat:@"Voice allocation rejections since organ preparation: %@",d[@"VoiceAllocationRejections"]]];
  } else [lines addObject:[NSString stringWithFormat:@"Voice statistics: unavailable for current selection (last observed generation %@)",d[@"VoiceGeneration"]]];
  [lines addObjectsFromArray:@[
    @"",@"Instance counters since last initialization (including time without an organ):",
    [NSString stringWithFormat:@"Processed slices: %@; frames: %@ (excludes repeated cached pulls)",d[@"RenderedSlices"],d[@"RenderedFrames"]],
    [NSString stringWithFormat:@"Event enqueue rejections: %@; queue capacity: %@",d[@"EventEnqueueRejections"],d[@"EventCapacity"]],
    [NSString stringWithFormat:@"Render errors: %@; last failure OSStatus: %@",d[@"RenderErrors"],d[@"LastRenderFailure"]],
    @"",@"Counters are observational snapshots. Enqueue rejection can mean capacity or contention.",
    @"Voice rejections include release/transition voices; they do not directly count lost MIDI notes.",
    @"Render errors include rejected host requests; this is not a host dropout counter.",
    @"Callback timing, CPU usage, output peak and host xruns are not measured by this report.",
    @"Personal file paths, file-access errors and console artwork paths are omitted. Nothing is uploaded."
  ]];
  return [[lines componentsJoinedByString:@"\n"] stringByAppendingString:@"\n"];
}
