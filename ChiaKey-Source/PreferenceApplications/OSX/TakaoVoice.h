// The Voice pane (macOS 15 and later): how much time dictation has saved, and
// voice input's settings. The counts come from VoiceStats.plist, which the
// voice helper (BearSparkVoiceHelper/UsageStats.swift) keeps.

#import <Cocoa/Cocoa.h>
#include <sys/sysctl.h>

// macOS 15 and Apple silicon; elsewhere there is no Voice pane. Mirrors
// ChiaKeyVoiceSupported() in the input method.
static inline BOOL TakaoVoiceSupported(void) {
  // Apple silicon only: the helper is built for arm64, and the recognizer is
  // made for the Neural Engine. hw.optional.arm64 also answers under Rosetta.
  int arm64 = 0;
  size_t size = sizeof(arm64);
  if (sysctlbyname("hw.optional.arm64", &arm64, &size, NULL, 0) != 0 || !arm64)
    return NO;
  if (@available(macOS 15.0, *)) return YES;
  return NO;
}

@interface TakaoVoice : NSObject <NSURLSessionDownloadDelegate> {
  NSView *_view;
  NSMutableArray *_cardValues;    // per card: the big figure
  NSMutableArray *_cardDetails;   // per card: the line under it
  NSTextField *_summary;

  // The model: downloaded by this app from Hugging Face, checked against
  // the manifest's SHA-256 and unzipped into Voice/Models; the helper
  // compiles it there and never goes online itself.
  NSInteger _modelState;
  NSTextField *_modelStatus;
  NSButton *_modelButton;
  NSProgressIndicator *_modelProgress;
  NSURLSession *_session;
  NSData *_manifestData;
  NSArray *_files;          // the manifest's entries: name, size, sha256
  NSUInteger _fileIndex;
  long long _bytesDone;     // in the files finished
  long long _bytesTotal;
  long long _taskBytes;     // in the file downloading
  NSString *_modelError;
  NSDate *_installedAt;     // when this app last asked the helper to reload
  NSTimer *_preparingTimer; // rereads the helper's state while it prepares
}
- (id)initWithSettingRows:(NSArray *)settingRows;
- (NSView *)view;
// Rereads the counts; the helper adds to them as the user speaks.
- (void)refresh;
@end

// Posted with the pane as object when its height changed.
extern NSString *const TakaoVoicePaneDidResizeNotification;
// Posted by the general settings when voice input is switched on.
extern NSString *const TakaoVoiceInputTurnedOnNotification;
