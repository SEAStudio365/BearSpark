#import "ChiaKeyKeyRepeat.h"

static int failures = 0;

static void Check(BOOL condition, NSString *message) {
  if (!condition) {
    NSLog(@"FAIL: %@", message);
    failures++;
  }
}

static NSEvent *Key(NSString *characters, unsigned short keyCode,
                    NSEventModifierFlags modifiers, BOOL repeat) {
  return [NSEvent keyEventWithType:NSEventTypeKeyDown
                          location:NSZeroPoint
                     modifierFlags:modifiers
                         timestamp:0
                      windowNumber:0
                           context:nil
                        characters:characters
       charactersIgnoringModifiers:characters
                         isARepeat:repeat
                           keyCode:keyCode];
}

static NSString *Unichar(unichar c) {
  return [NSString stringWithCharacters:&c length:1];
}

int main(void) {
  @autoreleasepool {
    // Keys that type: a held one types once.
    NSArray *typing = @[ @"a", @"1", @"3", @",", @"/", @"-", @";", @"A", @" " ];
    for (NSString *c in typing) {
      Check(ChiaKeyShouldDropKeyRepeatEvent(YES, Key(c, 0, 0, YES)),
            [NSString stringWithFormat:@"a repeated %@ is dropped", c]);
      Check(!ChiaKeyShouldDropKeyRepeatEvent(YES, Key(c, 0, 0, NO)),
            [NSString stringWithFormat:@"the first %@ is typed", c]);
      Check(!ChiaKeyShouldDropKeyRepeatEvent(NO, Key(c, 0, 0, YES)),
            [NSString stringWithFormat:@"with the option off, %@ repeats", c]);
    }
    Check(ChiaKeyShouldDropKeyRepeatEvent(
              YES, Key(@"A", 0, NSEventModifierFlagShift, YES)),
          @"Shift does not let a letter repeat");

    // Keys that edit or move keep repeating.
    unichar kept[] = {0x08, 0x7F, 0x0D, 0x03, 0x09, 0x1B, NSLeftArrowFunctionKey,
                      NSRightArrowFunctionKey, NSUpArrowFunctionKey,
                      NSDownArrowFunctionKey, NSDeleteFunctionKey,
                      NSHomeFunctionKey, NSEndFunctionKey,
                      NSPageUpFunctionKey, NSPageDownFunctionKey};
    for (size_t i = 0; i < sizeof(kept) / sizeof(kept[0]); i++)
      Check(!ChiaKeyShouldDropKeyRepeatEvent(YES, Key(Unichar(kept[i]), 0, 0, YES)),
            [NSString stringWithFormat:@"U+%04X keeps repeating", kept[i]]);

    // Shortcuts belong to the app.
    Check(!ChiaKeyShouldDropKeyRepeatEvent(
              YES, Key(@"z", 6, NSEventModifierFlagCommand, YES)),
          @"Command-Z keeps repeating");
    Check(!ChiaKeyShouldDropKeyRepeatEvent(
              YES, Key(@"h", 4, NSEventModifierFlagControl, YES)),
          @"Control-H keeps repeating");

    // Not a key at all.
    Check(!ChiaKeyShouldDropKeyRepeat(YES, YES, @"", 0),
          @"an event without characters is left alone");
  }
  if (failures) return 1;
  NSLog(@"TestKeyRepeat: OK");
  return 0;
}
