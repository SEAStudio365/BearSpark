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
