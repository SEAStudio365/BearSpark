//
// ChiaKeyKeyRepeat.h
//
// Which auto-repeated key events to drop when IgnoreKeyRepeat is on. A key
// held down while the user thinks keeps arriving as fresh keyDowns marked
// isARepeat, and each one used to type again: ㄅㄅㄅ, or a run of letters in
// English. Apple's own ABC layout shows its accent menu instead, so users do
// not expect it.
//
// Dropped: repeats of keys that type something, space included (held while
// composing, it would page through the candidates). Kept: everything that
// edits or moves -- Backspace, Delete, the arrows, Home, End, Page Up and
// Down -- and any key with Command or Control, which belongs to the app.
//

#import <Cocoa/Cocoa.h>

static inline BOOL ChiaKeyShouldDropKeyRepeat(BOOL ignoreKeyRepeat,
                                              BOOL isRepeat,
                                              NSString *characters,
                                              NSEventModifierFlags modifiers) {
  if (!ignoreKeyRepeat || !isRepeat || ![characters length]) return NO;
  if (modifiers & (NSEventModifierFlagCommand | NSEventModifierFlagControl))
    return NO;
  unichar c = [characters characterAtIndex:0];
  // Control characters (Return, Tab, Esc, Backspace) and the function-key
  // range AppKit puts arrows, Delete, Home and the like in.
  if (c < 0x20 || c == 0x7F) return NO;
  if (c >= 0xF700 && c <= 0xF8FF) return NO;
  return YES;
}

static inline BOOL ChiaKeyShouldDropKeyRepeatEvent(BOOL ignoreKeyRepeat,
                                                   NSEvent *event) {
  if ([event type] != NSEventTypeKeyDown) return NO;
  return ChiaKeyShouldDropKeyRepeat(ignoreKeyRepeat, [event isARepeat],
                                    [event characters], [event modifierFlags]);
}

// Holding a punctuation key opens its symbols. Longer than the shortest delay
// the system repeats after (225 ms), which an unhurried press reaches.
static const NSTimeInterval ChiaKeyHoldDelay = 0.4;

typedef enum {
  ChiaKeyHoldNone,  // not a held symbol key: treat the event as usual
  ChiaKeyHoldWait,  // drop this repeat
  ChiaKeyHoldOpen   // held long enough: drop it and open the window
} ChiaKeyHoldAction;

typedef struct {
  unsigned short keyCode;
  NSTimeInterval pressedAt;
  BOOL opened;
} ChiaKeyHoldState;

// For every keyDown. wantsHold: the key just typed has symbols to open.
static inline ChiaKeyHoldAction ChiaKeyTrackHold(ChiaKeyHoldState *state,
                                                 BOOL isRepeat,
                                                 unsigned short keyCode,
                                                 NSTimeInterval timestamp,
                                                 BOOL wantsHold) {
  if (!isRepeat) {
    state->keyCode = keyCode;
    state->pressedAt = timestamp;
    state->opened = NO;
    return ChiaKeyHoldNone;
  }
  if (keyCode != state->keyCode) return ChiaKeyHoldNone;
  // The window is open and the key still down: its repeats are not for it.
  if (state->opened) return ChiaKeyHoldWait;
  if (!wantsHold) return ChiaKeyHoldNone;
  if (timestamp - state->pressedAt < ChiaKeyHoldDelay) return ChiaKeyHoldWait;
  state->opened = YES;
  return ChiaKeyHoldOpen;
}
