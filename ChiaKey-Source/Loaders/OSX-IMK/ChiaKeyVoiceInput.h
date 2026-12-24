//
// ChiaKeyVoiceInput.h
//
// Voice input, the input method's side: hold the chosen modifier key, speak,
// release, and the text is typed. Recording and recognition live in the
// BearSparkVoice helper (Contents/SharedSupport/BearSparkVoice.app; see
// Frameworks/BearSparkVoice and Docs/VoiceInput.md), so this process never
// holds the microphone or the models. macOS still files the microphone
// permission under this app, hence NSMicrophoneUsageDescription in
// Takao-Info.plist.
//
// The key only starts recording once held for 0.3 s with nothing else
// pressed: a Command-C or an Option-letter is over long before that, so
// shortcuts never light the microphone indicator. Any key or other modifier
// while held cancels.
//
// Two CFMessagePorts, named after this input method's bundle id, carry it:
//   <id>.voice      the helper listens: start, stop, cancel, quit
//   <id>.voice.ime  we listen: listening, recognizing, text, failed
// The message ids are shared with the helper's main.swift.
//
// Included once, by OpenVanillaController.mm, after OpenVanillaController and
// CVNotifyController are declared. Manual retain/release, like that file.
//

#import <Cocoa/Cocoa.h>
#import <QuartzCore/QuartzCore.h>
#include <sys/sysctl.h>

#import "ChiaKeyDevLog.h"
#import "CVNotifyController.h"
#import "OpenVanillaController.h"

#if __has_feature(objc_arc)
#error ChiaKeyVoiceInput.h is written for manual retain/release
#endif

enum {
  ChiaKeyVoiceStart = 1,
  ChiaKeyVoiceStop = 2,
  ChiaKeyVoiceCancel = 3,
  ChiaKeyVoiceQuit = 4,
  ChiaKeyVoiceListening = 11,
  ChiaKeyVoiceRecognizing = 12,
  ChiaKeyVoiceText = 13,
  ChiaKeyVoiceFailed = 14,
  ChiaKeyVoiceLevel = 15,  // a Float32 RMS while recording
  ChiaKeyVoiceReady = 16,  // ready, after a take was turned away while preparing
};

static const NSTimeInterval ChiaKeyVoiceHoldDelay = 0.3;

// Device-dependent modifier bits (IOLLEvent.h's NX_DEVICE*KEYMASK): which side
// of a pair is down.
static const NSEventModifierFlags ChiaKeyVoiceLeftControl = 0x0001;
static const NSEventModifierFlags ChiaKeyVoiceLeftCommand = 0x0008;
static const NSEventModifierFlags ChiaKeyVoiceRightCommand = 0x0010;
static const NSEventModifierFlags ChiaKeyVoiceLeftOption = 0x0020;
static const NSEventModifierFlags ChiaKeyVoiceRightOption = 0x0040;
static const NSEventModifierFlags ChiaKeyVoiceRightControl = 0x2000;

typedef struct {
  unsigned short keyCode;
  NSEventModifierFlags side;       // this key's own device bit
  NSEventModifierFlags otherSide;  // the same modifier on the other side
  NSEventModifierFlags family;     // NSEventModifierFlagCommand and the like
} ChiaKeyVoiceTrigger;

// The VoiceInputKey setting: off (or missing), leftCommand, rightCommand,
// leftOption, rightOption, leftControl, rightControl, fn.
static BOOL ChiaKeyVoiceTriggerNamed(NSString *name,
                                     ChiaKeyVoiceTrigger *trigger) {
  struct Entry {
    const char *name;
    ChiaKeyVoiceTrigger trigger;
  };
  static const Entry entries[] = {
      {"leftCommand",
       {0x37, ChiaKeyVoiceLeftCommand, ChiaKeyVoiceRightCommand,
        NSEventModifierFlagCommand}},
      {"rightCommand",
       {0x36, ChiaKeyVoiceRightCommand, ChiaKeyVoiceLeftCommand,
        NSEventModifierFlagCommand}},
      {"leftOption",
       {0x3A, ChiaKeyVoiceLeftOption, ChiaKeyVoiceRightOption,
        NSEventModifierFlagOption}},
      {"rightOption",
       {0x3D, ChiaKeyVoiceRightOption, ChiaKeyVoiceLeftOption,
        NSEventModifierFlagOption}},
      {"leftControl",
       {0x3B, ChiaKeyVoiceLeftControl, ChiaKeyVoiceRightControl,
        NSEventModifierFlagControl}},
      {"rightControl",
       {0x3E, ChiaKeyVoiceRightControl, ChiaKeyVoiceLeftControl,
        NSEventModifierFlagControl}},
      {"fn",
       {0x3F, NSEventModifierFlagFunction, 0, NSEventModifierFlagFunction}},
  };
  if (![name length]) return NO;
  const char *n = [name UTF8String];
  for (size_t i = 0; i < sizeof(entries) / sizeof(entries[0]); i++) {
    if (strcmp(n, entries[i].name) == 0) {
      *trigger = entries[i].trigger;
      return YES;
    }
  }
  return NO;
}

// The models need macOS 15 and Apple silicon; elsewhere the feature does not
// exist. Mirrors TakaoVoiceSupported() in Preferences.
static BOOL ChiaKeyVoiceSupported(void) {
  // Apple silicon only: the helper is built for arm64, and the recognizer is
  // made for the Neural Engine. hw.optional.arm64 also answers under Rosetta.
  int arm64 = 0;
  size_t size = sizeof(arm64);
  if (sysctlbyname("hw.optional.arm64", &arm64, &size, NULL, 0) != 0 || !arm64)
    return NO;
  if (@available(macOS 15.0, *)) return YES;
  return NO;
}


#pragma mark - The indicator

// A dark glass capsule under the caret: BearSpark's vermilion dot, ringed by
// a spreading halo while it listens, and bars that follow the voice. While
// recognizing, the bars turn vermilion and a wave runs across them.

typedef enum {
  ChiaKeyVoiceIndicatorPreparing,
  ChiaKeyVoiceIndicatorListening,
  ChiaKeyVoiceIndicatorRecognizing,
} ChiaKeyVoiceIndicatorMode;

enum { ChiaKeyVoiceBarCount = 11 };
static const CGFloat ChiaKeyVoiceIndicatorWidth = 132;
static const CGFloat ChiaKeyVoiceIndicatorHeight = 40;
static const CGFloat ChiaKeyVoiceBarWidth = 3;
static const CGFloat ChiaKeyVoiceBarGap = 3.5;
static const CGFloat ChiaKeyVoiceBarMin = 4;
static const CGFloat ChiaKeyVoiceBarMax = 24;

static CGColorRef ChiaKeyVoiceAccent(CGFloat alpha) {
  // the 注 icon's vermilion, a little brighter on the dark glass
  return [[NSColor colorWithSRGBRed:0.91 green:0.38 blue:0.27 alpha:alpha] CGColor];
}

@interface ChiaKeyVoiceIndicatorView : NSView {
  CALayer *_dot;
  CALayer *_halo;
  NSMutableArray *_bars;
  ChiaKeyVoiceIndicatorMode _mode;
  float _smoothed;
}
- (void)setMode:(ChiaKeyVoiceIndicatorMode)mode;
- (void)setLevel:(float)rms;
@end

@implementation ChiaKeyVoiceIndicatorView

- (id)initWithFrame:(NSRect)frame {
  if ((self = [super initWithFrame:frame])) {
    [self setWantsLayer:YES];
    CALayer *root = [self layer];
    [root setCornerRadius:ChiaKeyVoiceIndicatorHeight / 2];
    [root setBorderWidth:0.5];
    [root setBorderColor:[[NSColor colorWithWhite:1 alpha:0.14] CGColor]];
    [root setBackgroundColor:[[NSColor colorWithWhite:0.04 alpha:0.72] CGColor]];

    CGFloat cy = ChiaKeyVoiceIndicatorHeight / 2;
    _halo = [[CALayer layer] retain];
    [_halo setBounds:CGRectMake(0, 0, 12, 12)];
    [_halo setPosition:CGPointMake(22, cy)];
    [_halo setCornerRadius:6];
    [_halo setBorderWidth:1.5];
    [_halo setBorderColor:ChiaKeyVoiceAccent(1)];
    [_halo setOpacity:0];
    [root addSublayer:_halo];

    _dot = [[CALayer layer] retain];
    [_dot setBounds:CGRectMake(0, 0, 10, 10)];
    [_dot setPosition:CGPointMake(22, cy)];
    [_dot setCornerRadius:5];
    [_dot setBackgroundColor:ChiaKeyVoiceAccent(1)];
    [_dot setShadowColor:ChiaKeyVoiceAccent(1)];
    [_dot setShadowOffset:CGSizeZero];
    [_dot setShadowRadius:6];
    [_dot setShadowOpacity:0.9];
    [root addSublayer:_dot];

    _bars = [[NSMutableArray alloc] init];
    CGFloat x = 42;
    for (int i = 0; i < ChiaKeyVoiceBarCount; i++) {
      CALayer *bar = [CALayer layer];
      [bar setBounds:CGRectMake(0, 0, ChiaKeyVoiceBarWidth, ChiaKeyVoiceBarMin)];
      [bar setPosition:CGPointMake(x + ChiaKeyVoiceBarWidth / 2, cy)];
      [bar setCornerRadius:ChiaKeyVoiceBarWidth / 2];
      [bar setBackgroundColor:[[NSColor colorWithWhite:1 alpha:0.92] CGColor]];
      [root addSublayer:bar];
      [_bars addObject:bar];
      x += ChiaKeyVoiceBarWidth + ChiaKeyVoiceBarGap;
    }
    _mode = (ChiaKeyVoiceIndicatorMode)-1;
  }
  return self;
}

- (void)dealloc {
  [_dot release];
  [_halo release];
  [_bars release];
  [super dealloc];
}

- (void)_setBarHeights:(const CGFloat *)heights duration:(CFTimeInterval)duration {
  [CATransaction begin];
  [CATransaction setAnimationDuration:duration];
  [CATransaction setAnimationTimingFunction:
      [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseOut]];
  for (int i = 0; i < ChiaKeyVoiceBarCount; i++) {
    CALayer *bar = [_bars objectAtIndex:i];
    [bar setBounds:CGRectMake(0, 0, ChiaKeyVoiceBarWidth, heights[i])];
  }
  [CATransaction commit];
}

- (void)setMode:(ChiaKeyVoiceIndicatorMode)mode {
  if (mode == _mode) return;
  _mode = mode;
  _smoothed = 0;
  CFTimeInterval now = CACurrentMediaTime();

  [CATransaction begin];
  [CATransaction setDisableActions:YES];
  [_halo removeAllAnimations];
  [_dot removeAllAnimations];
  for (CALayer *bar in _bars) {
    [bar removeAllAnimations];
    [bar setOpacity:1];
    [bar setBackgroundColor:mode == ChiaKeyVoiceIndicatorRecognizing
                                ? ChiaKeyVoiceAccent(1)
                                : [[NSColor colorWithWhite:1 alpha:0.92] CGColor]];
  }
  [_dot setOpacity:mode == ChiaKeyVoiceIndicatorPreparing ? 0.45 : 1];
  [CATransaction commit];

  CGFloat heights[ChiaKeyVoiceBarCount];
  for (int i = 0; i < ChiaKeyVoiceBarCount; i++) heights[i] = ChiaKeyVoiceBarMin;

  if (mode == ChiaKeyVoiceIndicatorPreparing) {
    // the bars breathe while the microphone comes up
    [self _setBarHeights:heights duration:0.15];
    for (int i = 0; i < ChiaKeyVoiceBarCount; i++) {
      CABasicAnimation *a = [CABasicAnimation animationWithKeyPath:@"opacity"];
      a.fromValue = @0.25;
      a.toValue = @0.7;
      a.duration = 0.6;
      a.autoreverses = YES;
      a.repeatCount = HUGE_VALF;
      a.beginTime = now + i * 0.05;
      a.fillMode = kCAFillModeBackwards;
      [[_bars objectAtIndex:i] addAnimation:a forKey:@"breathe"];
    }
  } else if (mode == ChiaKeyVoiceIndicatorListening) {
    [self _setBarHeights:heights duration:0.12];
    // a halo spreading from the dot, the way a live microphone feels
    CABasicAnimation *grow = [CABasicAnimation animationWithKeyPath:@"transform.scale"];
    grow.fromValue = @1.0;
    grow.toValue = @2.6;
    CABasicAnimation *fade = [CABasicAnimation animationWithKeyPath:@"opacity"];
    fade.fromValue = @0.8;
    fade.toValue = @0.0;
    CAAnimationGroup *pulse = [CAAnimationGroup animation];
    pulse.animations = @[ grow, fade ];
    pulse.duration = 1.3;
    pulse.repeatCount = HUGE_VALF;
    pulse.timingFunction =
        [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseOut];
    [_halo addAnimation:pulse forKey:@"pulse"];
  } else {
    // a wave running left to right while the words are worked out
    for (int i = 0; i < ChiaKeyVoiceBarCount; i++) heights[i] = ChiaKeyVoiceBarMax * 0.75;
    [self _setBarHeights:heights duration:0.0];
    for (int i = 0; i < ChiaKeyVoiceBarCount; i++) {
      CABasicAnimation *a = [CABasicAnimation animationWithKeyPath:@"transform.scale.y"];
      a.fromValue = @0.22;
      a.toValue = @1.0;
      a.duration = 0.42;
      a.autoreverses = YES;
      a.repeatCount = HUGE_VALF;
      a.timingFunction =
          [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseInEaseOut];
      a.beginTime = now + i * 0.07;
      a.fillMode = kCAFillModeBackwards;
      [[_bars objectAtIndex:i] addAnimation:a forKey:@"wave"];
    }
    CABasicAnimation *glow = [CABasicAnimation animationWithKeyPath:@"opacity"];
    glow.fromValue = @1.0;
    glow.toValue = @0.45;
    glow.duration = 0.5;
    glow.autoreverses = YES;
    glow.repeatCount = HUGE_VALF;
    [_dot addAnimation:glow forKey:@"glow"];
  }
}

- (void)setLevel:(float)rms {
  if (_mode != ChiaKeyVoiceIndicatorListening) return;
  // speech sits around -40 to -15 dBFS on a laptop microphone
  float db = 20 * log10f(MAX(rms, 1e-6f));
  float level = MIN(MAX((db + 52) / 36, 0), 1);
  // rise at once, fall gently: bars that drop to nothing between syllables
  // look like a broken meter
  _smoothed = level > _smoothed ? level : _smoothed * 0.6f + level * 0.4f;

  static const CGFloat shape[ChiaKeyVoiceBarCount] = {
      0.35, 0.5, 0.68, 0.85, 0.95, 1.0, 0.95, 0.85, 0.68, 0.5, 0.35};
  CGFloat heights[ChiaKeyVoiceBarCount];
  for (int i = 0; i < ChiaKeyVoiceBarCount; i++) {
    CGFloat jitter = 0.7 + 0.3 * ((CGFloat)arc4random_uniform(1000) / 1000.0);
    heights[i] = ChiaKeyVoiceBarMin +
                 (ChiaKeyVoiceBarMax - ChiaKeyVoiceBarMin) * _smoothed * shape[i] * jitter;
  }
  [self _setBarHeights:heights duration:0.09];
}

@end

typedef enum {
  ChiaKeyVoiceIdle,
  ChiaKeyVoiceArmed,       // the key is down, waiting out the hold delay
  ChiaKeyVoiceStarting,    // start sent, the helper has not confirmed
  ChiaKeyVoiceRecording,   // the helper is listening
  ChiaKeyVoiceWaiting,     // the key is up, the helper is recognizing
} ChiaKeyVoiceState;

@interface ChiaKeyVoiceInput : NSObject {
  ChiaKeyVoiceState _state;
  NSTimer *_holdTimer;
  NSString *_helperPortName;
  NSString *_ourPortName;
  CFMessagePortRef _ourPort;
  NSPanel *_panel;
  ChiaKeyVoiceIndicatorView *_indicator;
  NSUInteger _panelGeneration;  // a newer show cancels an older hide's fade
  NSDate *_launchedAt;
  CFAbsoluteTime _waitingSince;
}
+ (ChiaKeyVoiceInput *)shared;
- (void)activateWithTriggerName:(NSString *)name;
- (void)handleFlagsChanged:(NSEvent *)event triggerName:(NSString *)name;
- (void)handleKeyDown;
@end

static CFDataRef ChiaKeyVoicePortCallback(CFMessagePortRef port, SInt32 msgid,
                                          CFDataRef data, void *info);

@interface ChiaKeyVoiceInput ()
- (void)_receive:(SInt32)message text:(NSString *)text;
- (void)_level:(float)rms;
- (void)_showPanel:(ChiaKeyVoiceIndicatorMode)mode;
- (void)_hidePanel;
@end

@implementation ChiaKeyVoiceInput

+ (ChiaKeyVoiceInput *)shared {
  static ChiaKeyVoiceInput *shared = nil;
  if (!shared) shared = [[ChiaKeyVoiceInput alloc] init];
  return shared;
}

- (id)init {
  if ((self = [super init])) {
    NSString *base = [[NSBundle mainBundle] bundleIdentifier];
    _helperPortName = [[base stringByAppendingString:@".voice"] retain];
    _ourPortName = [[base stringByAppendingString:@".voice.ime"] retain];
  }
  return self;
}

#pragma mark The helper

- (BOOL)_helperRunning {
  CFMessagePortRef remote =
      CFMessagePortCreateRemote(NULL, (CFStringRef)_helperPortName);
  if (!remote) return NO;
  CFMessagePortInvalidate(remote);
  CFRelease(remote);
  return YES;
}

- (BOOL)_send:(SInt32)message {
  CFMessagePortRef remote =
      CFMessagePortCreateRemote(NULL, (CFStringRef)_helperPortName);
  if (!remote) return NO;
  SInt32 status =
      CFMessagePortSendRequest(remote, message, NULL, 0.5, 0, NULL, NULL);
  CFMessagePortInvalidate(remote);
  CFRelease(remote);
  return status == kCFMessagePortSuccess;
}

- (void)_listen {
  if (_ourPort) return;
  CFMessagePortContext context = {0, self, NULL, NULL, NULL};
  Boolean shouldFree = false;
  _ourPort = CFMessagePortCreateLocal(NULL, (CFStringRef)_ourPortName,
                                      ChiaKeyVoicePortCallback, &context,
                                      &shouldFree);
  if (!_ourPort) {
    CHIAKEY_DEV_LOG_ERROR("voice input: cannot open %s",
                          [_ourPortName UTF8String]);
    return;
  }
  CFRunLoopSourceRef source =
      CFMessagePortCreateRunLoopSource(NULL, _ourPort, 0);
  CFRunLoopAddSource(CFRunLoopGetMain(), source, kCFRunLoopCommonModes);
  CFRelease(source);
}

- (void)_launchHelper {
  // one launch at a time: the helper takes a moment to open its port
  if (_launchedAt && -[_launchedAt timeIntervalSinceNow] < 10) return;
  NSString *path = [[[NSBundle mainBundle] sharedSupportPath]
      stringByAppendingPathComponent:@"BearSparkVoice.app"];
  if (![[NSFileManager defaultManager] fileExistsAtPath:path]) {
    CHIAKEY_DEV_LOG_ERROR("voice input: no helper at %s", [path UTF8String]);
    return;
  }
  [_launchedAt release];
  _launchedAt = [[NSDate date] retain];
  NSWorkspaceOpenConfiguration *configuration =
      [NSWorkspaceOpenConfiguration configuration];
  configuration.activates = NO;
  configuration.addsToRecentItems = NO;
  [[NSWorkspace sharedWorkspace]
      openApplicationAtURL:[NSURL fileURLWithPath:path]
             configuration:configuration
         completionHandler:^(NSRunningApplication *app, NSError *error) {
           if (error)
             CHIAKEY_DEV_LOG_ERROR("voice input: helper launch failed: %s",
                                   [[error description] UTF8String]);
         }];
}

// Called on every activation: starts the helper ahead of the first use, so
// its models are loaded by then, and stops it once the feature is turned off.
- (void)activateWithTriggerName:(NSString *)name {
  ChiaKeyVoiceTrigger trigger;
  BOOL on = ChiaKeyVoiceSupported() && ChiaKeyVoiceTriggerNamed(name, &trigger);
  CHIAKEY_DEV_LOG("voice: activate with key %{public}s, %s", [name UTF8String],
                  on ? "on" : "off");
  if (on) {
    [self _listen];
    if (![self _helperRunning]) [self _launchHelper];
  } else if (_ourPort || [self _helperRunning]) {
    [self _send:ChiaKeyVoiceQuit];
  }
}

#pragma mark Keys

- (void)_cancelHold {
  [_holdTimer invalidate];
  [_holdTimer release];
  _holdTimer = nil;
}

- (void)_cancel {
  [self _cancelHold];
  if (_state == ChiaKeyVoiceStarting || _state == ChiaKeyVoiceRecording)
    [self _send:ChiaKeyVoiceCancel];
  if (_state != ChiaKeyVoiceWaiting) {
    _state = ChiaKeyVoiceIdle;
    [self _hidePanel];
  }
}

- (void)handleFlagsChanged:(NSEvent *)event triggerName:(NSString *)name {
  ChiaKeyVoiceTrigger t;
  if (!ChiaKeyVoiceSupported() || !ChiaKeyVoiceTriggerNamed(name, &t)) {
    if (_state != ChiaKeyVoiceIdle) [self _cancel];
    return;
  }
  NSEventModifierFlags flags = [event modifierFlags];
  NSEventModifierFlags modifiers =
      NSEventModifierFlagCommand | NSEventModifierFlagOption |
      NSEventModifierFlagControl | NSEventModifierFlagShift |
      NSEventModifierFlagFunction;
  // The device bits say which side is down, but not every event that reaches
  // an input method carries them; without them, this key's own flag is all
  // there is (and the other side of the pair cannot be told apart).
  const NSEventModifierFlags deviceBits =
      ChiaKeyVoiceLeftControl | ChiaKeyVoiceLeftCommand |
      ChiaKeyVoiceRightCommand | ChiaKeyVoiceLeftOption |
      ChiaKeyVoiceRightOption | ChiaKeyVoiceRightControl;
  BOOL hasDeviceBits = (flags & deviceBits) != 0 || t.otherSide == 0;
  BOOL down = hasDeviceBits ? (flags & t.side) != 0 : (flags & t.family) != 0;
  BOOL othersHeld = (flags & modifiers & ~t.family) != 0 ||
                    (hasDeviceBits && t.otherSide && (flags & t.otherSide));
  CHIAKEY_DEV_LOG("voice: flags key=0x%x flags=0x%llx down=%d others=%d state=%d",
                  [event keyCode], (unsigned long long)flags, down, othersHeld,
                  (int)_state);

  if ([event keyCode] != t.keyCode) {
    // another modifier: the user is reaching for a shortcut
    if (_state == ChiaKeyVoiceArmed || _state == ChiaKeyVoiceStarting ||
        _state == ChiaKeyVoiceRecording)
      [self _cancel];
    return;
  }

  if (down) {
    // a helper that died mid-recognition never answers; do not wait forever
    if (_state == ChiaKeyVoiceWaiting &&
        CFAbsoluteTimeGetCurrent() - _waitingSince > 30) {
      _state = ChiaKeyVoiceIdle;
      [self _hidePanel];
    }
    if (_state == ChiaKeyVoiceIdle && !othersHeld) {
      _state = ChiaKeyVoiceArmed;
      [self _cancelHold];
      _holdTimer = [[NSTimer
          scheduledTimerWithTimeInterval:ChiaKeyVoiceHoldDelay
                                  target:self
                                selector:@selector(_holdElapsed:)
                                userInfo:nil
                                 repeats:NO] retain];
    }
    return;
  }

  switch (_state) {
    case ChiaKeyVoiceArmed:
      [self _cancelHold];
      _state = ChiaKeyVoiceIdle;
      break;
    case ChiaKeyVoiceStarting:
    case ChiaKeyVoiceRecording:
      if ([self _send:ChiaKeyVoiceStop]) {
        _state = ChiaKeyVoiceWaiting;
        _waitingSince = CFAbsoluteTimeGetCurrent();
        [self _showPanel:ChiaKeyVoiceIndicatorRecognizing];
      } else {
        _state = ChiaKeyVoiceIdle;
        [self _hidePanel];
      }
      break;
    default:
      break;
  }
}

- (void)handleKeyDown {
  if (_state == ChiaKeyVoiceArmed || _state == ChiaKeyVoiceStarting ||
      _state == ChiaKeyVoiceRecording)
    [self _cancel];
}

- (void)_holdElapsed:(NSTimer *)timer {
  [self _cancelHold];
  if (_state != ChiaKeyVoiceArmed) return;
  [self _listen];
  if (![self _send:ChiaKeyVoiceStart]) {
    CHIAKEY_DEV_LOG_ERROR("voice: the helper is not answering; launching it");
    _state = ChiaKeyVoiceIdle;
    [self _launchHelper];
    [CVNotifyController notify:@"語音輸入正在啟動，第一次要花一點時間準備模型，請稍候再試。"];
    return;
  }
  _state = ChiaKeyVoiceStarting;
  [self _showPanel:ChiaKeyVoiceIndicatorPreparing];
}

#pragma mark From the helper

- (void)_level:(float)rms {
  if (_state == ChiaKeyVoiceRecording) [_indicator setLevel:rms];
}

- (void)_receive:(SInt32)message text:(NSString *)text {
  CHIAKEY_DEV_LOG("voice: helper says %d (%lu characters) in state %d",
                  (int)message, (unsigned long)[text length], (int)_state);
  switch (message) {
    case ChiaKeyVoiceListening:
      if (_state == ChiaKeyVoiceStarting) {
        _state = ChiaKeyVoiceRecording;
        [self _showPanel:ChiaKeyVoiceIndicatorListening];
      }
      break;
    case ChiaKeyVoiceRecognizing:
      if (_state == ChiaKeyVoiceWaiting)
        [self _showPanel:ChiaKeyVoiceIndicatorRecognizing];
      break;
    case ChiaKeyVoiceText:
      if (_state != ChiaKeyVoiceWaiting) break;
      _state = ChiaKeyVoiceIdle;
      [self _hidePanel];
      if ([text length])
        [OpenVanillaController sendComposedStringToCurrentlyActiveContext:text];
      break;
    case ChiaKeyVoiceFailed:
      _state = ChiaKeyVoiceIdle;
      [self _hidePanel];
      if ([text length]) [CVNotifyController notify:text];
      break;
    case ChiaKeyVoiceReady:
      [CVNotifyController notify:@"語音輸入準備好了，按住語音鍵就能說話。"];
      break;
    default:
      break;
  }
}

#pragma mark The indicator

- (void)_showPanel:(ChiaKeyVoiceIndicatorMode)mode {
  NSSize size = NSMakeSize(ChiaKeyVoiceIndicatorWidth, ChiaKeyVoiceIndicatorHeight);
  if (!_panel) {
    _panel = [[NSPanel alloc]
        initWithContentRect:NSMakeRect(0, 0, size.width, size.height)
                  styleMask:NSWindowStyleMaskBorderless |
                            NSWindowStyleMaskNonactivatingPanel
                    backing:NSBackingStoreBuffered
                      defer:YES];
    [_panel setLevel:NSPopUpMenuWindowLevel];
    [_panel setOpaque:NO];
    [_panel setBackgroundColor:[NSColor clearColor]];
    [_panel setHasShadow:YES];
    [_panel setIgnoresMouseEvents:YES];
    [_panel setCollectionBehavior:NSWindowCollectionBehaviorCanJoinAllSpaces |
                                  NSWindowCollectionBehaviorFullScreenAuxiliary];
    // the same dark glass in light mode and dark
    [_panel setAppearance:[NSAppearance appearanceNamed:NSAppearanceNameDarkAqua]];

    NSRect bounds = NSMakeRect(0, 0, size.width, size.height);
    NSVisualEffectView *glass =
        [[[NSVisualEffectView alloc] initWithFrame:bounds] autorelease];
    [glass setMaterial:NSVisualEffectMaterialHUDWindow];
    [glass setBlendingMode:NSVisualEffectBlendingModeBehindWindow];
    [glass setState:NSVisualEffectStateActive];
    CGFloat radius = size.height / 2;
    NSImage *capsule = [NSImage
        imageWithSize:size
              flipped:NO
       drawingHandler:^BOOL(NSRect rect) {
         [[NSColor blackColor] setFill];
         [[NSBezierPath bezierPathWithRoundedRect:rect
                                          xRadius:radius
                                          yRadius:radius] fill];
         return YES;
       }];
    [glass setMaskImage:capsule];
    [_panel setContentView:glass];

    _indicator = [[ChiaKeyVoiceIndicatorView alloc] initWithFrame:bounds];
    [glass addSubview:_indicator];
  }
  [_indicator setMode:mode];

  // just below the caret's line, or the middle of the screen's lower part
  // when the client cannot say where its caret is
  NSRect caret = [OpenVanillaController currentCaretLineRect];
  NSPoint origin;
  if (caret.size.height > 0) {
    origin = NSMakePoint(NSMinX(caret) - 14, NSMinY(caret) - size.height - 8);
  } else {
    NSRect screen = [[NSScreen mainScreen] visibleFrame];
    origin = NSMakePoint(NSMidX(screen) - size.width / 2, NSMinY(screen) + 80);
  }
  for (NSScreen *screen in [NSScreen screens]) {
    NSRect frame = [screen visibleFrame];
    if (!NSPointInRect(NSMakePoint(NSMinX(caret), NSMinY(caret)),
                       [screen frame]))
      continue;
    if (origin.y < NSMinY(frame)) origin.y = NSMaxY(caret) + 8;
    origin.x = MIN(MAX(origin.x, NSMinX(frame)), NSMaxX(frame) - size.width);
  }
  NSRect target = NSMakeRect(origin.x, origin.y, size.width, size.height);

  _panelGeneration++;
  if ([_panel isVisible] && [_panel alphaValue] > 0.99) return;
  // in: a short rise and fade, from wherever a fading-out one has got to
  if (![_panel isVisible]) {
    [_panel setAlphaValue:0];
    [_panel setFrame:NSOffsetRect(target, 0, -6) display:NO];
    [_panel orderFrontRegardless];
  }
  [NSAnimationContext runAnimationGroup:^(NSAnimationContext *context) {
    context.duration = 0.18;
    context.timingFunction =
        [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseOut];
    [[_panel animator] setAlphaValue:1];
    [[_panel animator] setFrame:target display:YES];
  }
                      completionHandler:nil];
}

- (void)_hidePanel {
  if (![_panel isVisible]) return;
  NSUInteger generation = ++_panelGeneration;
  NSPanel *panel = _panel;
  [NSAnimationContext runAnimationGroup:^(NSAnimationContext *context) {
    context.duration = 0.2;
    [[panel animator] setAlphaValue:0];
  }
      completionHandler:^{
        if (generation == _panelGeneration) [panel orderOut:nil];
      }];
}

@end

static CFDataRef ChiaKeyVoicePortCallback(CFMessagePortRef port, SInt32 msgid,
                                          CFDataRef data, void *info) {
  if (msgid == ChiaKeyVoiceLevel) {
    float rms = 0;
    if (data && CFDataGetLength(data) == sizeof(rms)) {
      CFDataGetBytes(data, CFRangeMake(0, sizeof(rms)), (UInt8 *)&rms);
      [(ChiaKeyVoiceInput *)info _level:rms];
    }
    return NULL;
  }
  NSString *text = @"";
  if (data && CFDataGetLength(data) > 0)
    text = [[[NSString alloc] initWithData:(NSData *)data
                                  encoding:NSUTF8StringEncoding] autorelease];
  [(ChiaKeyVoiceInput *)info _receive:msgid text:text ?: @""];
  return NULL;
}
