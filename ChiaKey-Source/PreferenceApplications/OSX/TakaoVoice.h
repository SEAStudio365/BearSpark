// The Voice pane (macOS 15 and later): how much time dictation has saved, and
// voice input's settings. The counts come from VoiceStats.plist, which the
// voice helper (BearSparkVoiceHelper/UsageStats.swift) keeps.

#import <Cocoa/Cocoa.h>

@interface TakaoVoice : NSObject {
  NSView *_view;
  NSMutableArray *_cardValues;    // per card: the big figure
  NSMutableArray *_cardDetails;   // per card: the line under it
  NSTextField *_summary;
}
- (id)initWithSettingRows:(NSArray *)settingRows;
- (NSView *)view;
// Rereads the counts; the helper adds to them as the user speaks.
- (void)refresh;
@end
