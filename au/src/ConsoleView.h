// SPDX-License-Identifier: GPL-2.0-or-later
#import <AppKit/AppKit.h>
@interface POConsoleView : NSView
@property(nonatomic,copy,readonly) NSString *notice;
- (instancetype)initWithPanel:(NSDictionary *)panel action:(void (^)(unsigned,unsigned,BOOL))action;
- (void)updateMetadata:(NSDictionary *)metadata registration:(NSDictionary *)registration ready:(BOOL)ready;
- (void)fitWidth:(CGFloat)width;
@end
