// SPDX-License-Identifier: GPL-2.0-or-later
#import "ConsoleView.h"
#include <cmath>
@interface POConsoleView () {
  NSSize _panelSize;
  NSMutableArray<NSDictionary *> *_layers;
  NSDictionary *_metadata,*_registration;
  BOOL _ready;
  void (^_action)(unsigned,unsigned,BOOL);
}
@property(nonatomic,copy,readwrite) NSString *notice;
@end
@implementation POConsoleView
- (BOOL)isFlipped{return YES;}
- (instancetype)initWithPanel:(NSDictionary *)panel action:(void (^)(unsigned,unsigned,BOOL))action {
  NSSize size=NSMakeSize([panel[@"Width"] doubleValue],[panel[@"Height"] doubleValue]);
  if(!(self=[super initWithFrame:NSMakeRect(0,0,size.width,size.height)]))return nil;
  _panelSize=size;self.identifier=@"organConsole";
  _layers=[NSMutableArray array];_action=[action copy];
  self.accessibilityLabel=panel[@"Name"];
  for(NSDictionary *layer in panel[@"Layers"]){
    if([layer[@"OffMask"] length] || [layer[@"OnMask"] length]){
      self.notice=@"This panel uses separate image masks. Open Settings for this organ.";
      [_layers removeAllObjects];break;
    }
    NSImage *off=[[NSImage alloc] initWithContentsOfFile:layer[@"OffImage"]];
    NSImage *on=[layer[@"Kind"] unsignedIntValue] ? [[NSImage alloc] initWithContentsOfFile:layer[@"OnImage"]] : off;
    if(!off || !on || off.size.width<=0 || off.size.height<=0 ||
       off.size.width>16384 || off.size.height>16384 ||
       on.size.width!=off.size.width || on.size.height!=off.size.height){
      self.notice=@"Could not load matching console images. Check the image files and open Settings.";
      [_layers removeAllObjects];break;
    }
    if([layer[@"Tiled"] boolValue] || ([layer[@"Width"] doubleValue]>0 && [layer[@"Width"] doubleValue]!=off.size.width) ||
       ([layer[@"Height"] doubleValue]>0 && [layer[@"Height"] doubleValue]!=off.size.height)){
      self.notice=@"This panel requires tiled images. Open Settings for this organ.";
      [_layers removeAllObjects];break;
    }
    [_layers addObject:@{@"Layout":layer,@"Off":off,@"On":on}];
  }
  return self;
}
- (void)fitInRect:(NSRect)rect {
  const CGFloat scale=MAX(0,MIN(rect.size.width/MAX(1,_panelSize.width),rect.size.height/MAX(1,_panelSize.height)));
  const NSSize size=NSMakeSize(_panelSize.width*scale,_panelSize.height*scale);
  self.frame=NSMakeRect(rect.origin.x+(rect.size.width-size.width)/2,rect.origin.y+(rect.size.height-size.height)/2,size.width,size.height);
  self.bounds=NSMakeRect(0,0,_panelSize.width,_panelSize.height);
}
- (NSString *)keyForKind:(unsigned)kind {
  switch(kind){case 1:return @"Switches";case 2:return @"Stops";case 3:return @"Couplers";default:return nil;}
}
- (NSRect)rectForItem:(NSDictionary *)item {
  NSDictionary *layout=item[@"Layout"];NSImage *image=item[@"Off"];
  CGFloat width=[layout[@"Width"] doubleValue],height=[layout[@"Height"] doubleValue];
  return NSMakeRect([layout[@"X"] doubleValue],[layout[@"Y"] doubleValue],
    width>0 ? width : image.size.width,height>0 ? height : image.size.height);
}
- (void)updateMetadata:(NSDictionary *)metadata registration:(NSDictionary *)registration ready:(BOOL)ready {
  _metadata=metadata;_registration=registration;_ready=ready;
  self.needsDisplay=YES;
}
- (void)drawRect:(NSRect)dirty {
  [NSColor.windowBackgroundColor setFill];NSRectFill(dirty);
  for(NSDictionary *item in _layers){
    NSDictionary *layout=item[@"Layout"];unsigned kind=[layout[@"Kind"] unsignedIntValue],index=[layout[@"Index"] unsignedIntValue];
    NSArray *values=kind ? _registration[[self keyForKind:kind]] : nil;
    BOOL on=kind && index<values.count && [values[index] boolValue];
    NSImage *image=item[on ? @"On" : @"Off"];
    [image drawInRect:[self rectForItem:item] fromRect:NSZeroRect operation:NSCompositingOperationSourceOver fraction:1 respectFlipped:YES hints:nil];
  }
}
- (void)mouseDown:(NSEvent *)event {
  if(!_ready || !_action)return;
  NSPoint point=[self convertPoint:event.locationInWindow fromView:nil];
  for(NSDictionary *item in _layers.reverseObjectEnumerator){
    NSDictionary *layout=item[@"Layout"];unsigned kind=[layout[@"Kind"] unsignedIntValue],index=[layout[@"Index"] unsignedIntValue];
    if(!kind)continue;
    NSString *key=[self keyForKind:kind];NSArray *descriptors=_metadata[key],*values=_registration[key];
    if(index>=descriptors.count || index>=values.count || [descriptors[index][@"ReadOnly"] boolValue])continue;
    NSRect rect=[self rectForItem:item];
    CGFloat x=[layout[@"MouseX"] doubleValue],y=[layout[@"MouseY"] doubleValue];
    CGFloat width=[layout[@"MouseWidth"] doubleValue],height=[layout[@"MouseHeight"] doubleValue];
    NSRect hit=NSIntersectionRect(rect,NSMakeRect(rect.origin.x+x,rect.origin.y+y,
      width>0 ? width : rect.size.width-x,height>0 ? height : rect.size.height-y));
    if(!NSPointInRect(point,hit))continue;
    NSInteger radius=[layout[@"Radius"] integerValue];
    CGFloat effectiveRadius=radius<0 ? MIN(hit.size.width,hit.size.height)/2 : radius;
    if(effectiveRadius>0 && std::hypot(point.x-hit.origin.x-effectiveRadius,point.y-hit.origin.y-effectiveRadius)>effectiveRadius)continue;
    _action(kind,index,![values[index] boolValue]);return;
  }
}
@end
