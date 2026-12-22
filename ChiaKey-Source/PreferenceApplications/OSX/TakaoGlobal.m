/*
Copyright (c) 2012, Yahoo! Inc.  All rights reserved.
Copyrights licensed under the New BSD License. See the accompanying LICENSE
file for terms.
*/
// [AUTO_HEADER]

#import "TakaoGlobal.h"
#import "TakaoVoice.h"

#import "../../Frameworks/ChiakiSupport/Headers/ChiakiTextInputSource.h"
#import "../../Loaders/OSX-IMK/CVCapsLockDelayOverride.h"
#import "TakaoForm.h"
#import "TakaoHelper.h"



@interface TakaoGlobal (Private)
- (NSString *)_shortenedFilename:(NSString *)filename maxLength:(int)maxLength;
- (NSArray *)_enumeratePath:(NSString *)path withExtension:(NSString *)ext;
- (NSImage *)_smallIconForKeyboardLayout:(NSImage *)sourceImage;
@end

#pragma mark -

@implementation TakaoGlobal (Private)
- (NSString *)_shortenedFilename:(NSString *)filename maxLength:(int)maxLength {
  NSString *shortenedFilename = filename;
  if ([filename length] > (size_t)maxLength) {
    NSArray *pathComponents = [filename pathComponents];
    if ([pathComponents count] > 2) {
      shortenedFilename = [NSString
          stringWithFormat:@"%@%@/.../%@", [pathComponents objectAtIndex:0],
                           [pathComponents objectAtIndex:1],
                           [pathComponents
                               objectAtIndex:[pathComponents count] - 1]];
    }
  }
  return shortenedFilename;
}
- (NSArray *)_enumeratePath:(NSString *)path withExtension:(NSString *)ext {
  NSString *stdpath = [path stringByStandardizingPath];
  NSMutableArray *array = [NSMutableArray array];
  NSDirectoryEnumerator *direnum =
      [[NSFileManager defaultManager] enumeratorAtPath:stdpath];
  NSString *pname;
  while (pname = [direnum nextObject]) {
    if ([pname hasSuffix:ext])
      [array addObject:[stdpath stringByAppendingPathComponent:pname]];
    [direnum skipDescendants];
  }
  return array;
}
- (NSImage *)_smallIconForKeyboardLayout:(NSImage *)sourceImage {
  NSImage *image =
      [[[NSImage alloc] initWithSize:NSMakeSize(16, 16)] autorelease];
  [image lockFocus];
  [sourceImage drawInRect:NSMakeRect(0, 0, 16, 16)
                fromRect:NSZeroRect
                operation:NSCompositingOperationSourceOver
                 fraction:1.0];
  [image unlockFocus];
  return image;
}
@end

#pragma mark -

@implementation TakaoGlobal

- (void)dealloc {
  if (_sound) {
    if ([_sound isPlaying]) [_sound stop];
  }
  [_sound release];
  [_customSoundFilePath release];
  [_preferenceFilePath release];
  [_takaoDictionary release];
  [_keyboardLayoutIdentifierArray release];
  [_inputMethods release];
  [_nibGeneralViews release];
  [_candidateStylePopUpButton release];
  [_resetTemporaryEnglishOnApplicationSwitchCheckBox release];
  [_ignoreKeyRepeatCheckBox release];
  [_candidateFontSizePopUpButton release];
  [_voiceInputCheckBox release];
  [_voiceInputKeyPopUpButton release];
  [super dealloc];
}

#pragma mark Modern layout

// The Voice pane's settings rows (TakaoVoice.m); the controls stay here, as
// they write to this controller's preference file.
- (NSArray *)voiceSettingRows {
  [[[_voiceInputKeyPopUpButton widthAnchor] constraintEqualToConstant:150]
      setActive:YES];
  return @[
    [self _switchRowFor:_voiceInputCheckBox
                   note:LFLSTR(@"Hold the key below, speak, and let go to type "
                               @"what you said. Recognized on this Mac; "
                               @"nothing is uploaded.")],
    TakaoFormRow(LFLSTR(@"Voice input key"),
                 LFLSTR(@"Starts once held for a moment, so a quick press "
                        @"still works as a shortcut. For Fn, set Keyboard "
                        @"settings' Press Globe key to Do Nothing."),
                 @[ _voiceInputKeyPopUpButton ]),
  ];
}

- (NSView *)_switchRowFor:(NSButton *)checkBox note:(NSString *)note {
  return TakaoFormRow([checkBox title], note,
                      @[ [TakaoSwitch switchMirroring:checkBox] ]);
}

- (void)layoutGeneralView:(NSView *)generalView
             keyboardView:(NSView *)keyboardView {
  if (_nibGeneralViews) return;
  // Moving a view out of its superview would free it; outlets do not retain.
  NSMutableArray *keep = [NSMutableArray arrayWithArray:[generalView subviews]];
  [keep addObjectsFromArray:[keyboardView subviews]];
  _nibGeneralViews = [keep copy];

  NSArray *fields = TakaoFormTextFields(generalView);
  NSArray *keyboardFields = TakaoFormTextFields(keyboardView);
  NSMutableArray *rows = [NSMutableArray array];

  // Keyboard layout: the pop-up and its reset button.
  NSButton *resetButton = nil;
  for (NSView *view in [keyboardView subviews])
    if ([view isKindOfClass:[NSButton class]] &&
        ![view isKindOfClass:[NSPopUpButton class]])
      resetButton = (NSButton *)view;
  [[[_keyboardLayoutPopUpButton widthAnchor] constraintEqualToConstant:150]
      setActive:YES];
  NSMutableArray *keyboardControls =
      [NSMutableArray arrayWithObject:_keyboardLayoutPopUpButton];
  if (resetButton) {
    [resetButton setControlSize:NSControlSizeRegular];
    [resetButton setBezelStyle:NSBezelStyleRounded];
    [keyboardControls addObject:resetButton];
  }
  [rows addObject:TakaoFormRow(
                      TakaoFormLabelLeftOf(_keyboardLayoutPopUpButton,
                                           keyboardFields),
                      LFLSTR(@"Only needed for a non-US keyboard, or to type "
                             @"with Hanyu Pinyin and the like."),
                      keyboardControls)];

  // Candidate window.
  _candidateStylePopUpButton =
      [[TakaoMatrixPopUpButton popUpMirroring:_candidateWindowStyleMatrix] retain];
  [rows addObject:TakaoFormRow(
                      TakaoFormLabelLeftOf(_candidateWindowStyleMatrix, fields),
                      LFLSTR(@"Candidates in one row across, or one column "
                             @"down; Down (across) or Right (down) opens the "
                             @"full list."),
                      @[ _candidateStylePopUpButton ])];
  [[[_candidateFontSizePopUpButton widthAnchor] constraintEqualToConstant:80]
      setActive:YES];
  [rows addObject:TakaoFormRow(
                      LFLSTR(@"Candidate font size"),
                      LFLSTR(@"How large the candidates are drawn, in points."),
                      @[ _candidateFontSizePopUpButton ])];

  // Switching.
  if (![_useCtrlBackSlashToggleInputMethod isHidden])
    [rows addObject:[self _switchRowFor:_useCtrlBackSlashToggleInputMethod
                                   note:LFLSTR(@"Cycles through the input "
                                               @"methods built into "
                                               @"BearSpark, such as Smart "
                                               @"Phonetic and Cangjie.")]];
  [rows addObject:[self _switchRowFor:_shiftTogglesTemporaryEnglishCheckBox
                                 note:LFLSTR(@"Tap Shift on its own to type "
                                             @"English without switching "
                                             @"input methods.")]];
  [rows addObject:[self _switchRowFor:_resetTemporaryEnglishOnApplicationSwitchCheckBox
                                 note:LFLSTR(@"Off keeps English mode on as "
                                             @"you move between apps.")]];
  [rows addObject:[self _switchRowFor:_ignoreKeyRepeatCheckBox
                                 note:LFLSTR(@"Holding a key types it once, "
                                             @"so a pause on the keyboard "
                                             @"adds nothing. Backspace, "
                                             @"Delete and the arrows still "
                                             @"repeat.")]];
  [rows addObject:[self _switchRowFor:_applyCapsLockDelayOverrideCheckBox
                                 note:LFLSTR(@"macOS normally wants Caps Lock "
                                             @"held a moment; with this on, a "
                                             @"quick press is enough.")]];

  // Alert sound: on/off, then the sound with its play and stop buttons.
  [rows addObject:[self _switchRowFor:_soundCheckBox
                                 note:LFLSTR(@"Beeps when the keys typed do "
                                             @"not make a syllable.")]];
  NSButton *playButton = nil;
  for (NSView *view in [generalView subviews])
    if ([view isKindOfClass:[NSButton class]] &&
        [(NSButton *)view action] == @selector(testSound:))
      playButton = (NSButton *)view;
  [[[_soundListPopUpButton widthAnchor] constraintEqualToConstant:140]
      setActive:YES];
  NSMutableArray *soundControls =
      [NSMutableArray arrayWithObject:_soundListPopUpButton];
  for (NSButton *button in @[ playButton ? playButton : (id)[NSNull null],
                              _stopPlayiongButton ]) {
    if (![button isKindOfClass:[NSButton class]]) continue;
    [button setBezelStyle:NSBezelStyleRegularSquare];
    [button setBordered:NO];
    [[[button widthAnchor] constraintEqualToConstant:20] setActive:YES];
    [[[button heightAnchor] constraintEqualToConstant:20] setActive:YES];
    [soundControls addObject:button];
  }
  [rows addObject:TakaoFormRow(
                      TakaoFormLabelAbove(_soundListPopUpButton, fields),
                      LFLSTR(@"A system sound, or a sound file of your own."),
                      soundControls)];

  // Input method modules: the table under its row.
  NSScrollView *moduleScrollView = [_moduleListTableView enclosingScrollView];
  [moduleScrollView setBorderType:NSNoBorder];
  [moduleScrollView setDrawsBackground:NO];
  [_moduleListTableView setBackgroundColor:[NSColor clearColor]];
  [_moduleListTableView setUsesAlternatingRowBackgroundColors:NO];
  [_moduleListTableView setStyle:NSTableViewStylePlain];
  [_moduleListTableView setHeaderView:nil];
  [_moduleListTableView setIntercellSpacing:NSMakeSize(6, 6)];
  NSTableColumn *enabledColumn =
      [_moduleListTableView tableColumnWithIdentifier:@"enabled"];
  [enabledColumn setMinWidth:20];
  [enabledColumn setWidth:20];
  CGFloat tableHeight = [_moduleListTableView numberOfRows] *
                        ([_moduleListTableView rowHeight] + 6);
  [[[moduleScrollView heightAnchor]
      constraintEqualToConstant:MIN(MAX(tableHeight, 60), 150)] setActive:YES];
  // First: which input methods show up at all.
  [rows insertObject:TakaoFormRowWithContent(
                      TakaoFormLabelLeftOf(moduleScrollView, fields),
                      LFLSTR(@"Unchecked input methods stay out of the input "
                             @"menu."),
                      @[], moduleScrollView)
             atIndex:0];

  TakaoFormInstall(generalView, rows);
  [TakaoSwitch syncMirroredControls];
}

#if (MAC_OS_X_VERSION_MAX_ALLOWED >= MAC_OS_X_VERSION_10_5)
- (void)setKeyboardLayoutUI {
  [_keyboardLayoutIdentifierArray release];
  _keyboardLayoutIdentifierArray = [[NSMutableArray alloc] init];
  NSString *keyboardLayout = [_takaoDictionary valueForKey:@"KeyboardLayout"];
  NSMenu *menu = [[[NSMenu alloc] initWithTitle:@"menu"] autorelease];
  CFArrayRef list = TISCreateInputSourceList(NULL, true);
  if (!list) {
    [_keyboardLayoutPopUpButton setMenu:menu];
    return;
  }

  CFIndex i = 0;
  NSInteger selectedIndex = -1;
  NSInteger indexOfEnUS = -1;
  for (i = 0; i < CFArrayGetCount(list); i++) {
    TISInputSourceRef source =
        (TISInputSourceRef)CFArrayGetValueAtIndex(list, i);

    CFStringRef type =
        TISGetInputSourceProperty(source, kTISPropertyInputSourceType);
    if (CFStringCompare(type, kTISTypeKeyboardLayout, kCFCompareEqualTo)) {
      continue;
    }

    CFURLRef iconURL = TISGetInputSourceProperty(source, kTISPropertyIconImageURL);
    NSImage *iconImage = nil;
    if (iconURL) {
      NSImage *sourceImage =
          [[[NSImage alloc] initWithContentsOfURL:(NSURL *)iconURL] autorelease];
      if (sourceImage) iconImage = [self _smallIconForKeyboardLayout:sourceImage];
    }

    CFStringRef sourceName =
        TISGetInputSourceProperty(source, kTISPropertyLocalizedName);
    NSString *sourceNameString = (NSString *)sourceName;

    NSMenuItem *menuItem = [[NSMenuItem alloc] initWithTitle:sourceNameString
                                                      action:nil
                                               keyEquivalent:@""];
    if (iconImage) [menuItem setImage:iconImage];

    CFStringRef sourceId =
        TISGetInputSourceProperty(source, kTISPropertyInputSourceID);
    NSString *sourceIdString = (NSString *)sourceId;
    NSInteger menuIndex = (NSInteger)[_keyboardLayoutIdentifierArray count];
    if ([sourceIdString isEqualToString:@"com.apple.keylayout.US"])
      indexOfEnUS = menuIndex;

    if ([sourceIdString isEqualToString:keyboardLayout])
      selectedIndex = menuIndex;

    [_keyboardLayoutIdentifierArray addObject:sourceIdString];
    [menu addItem:menuItem];
  }
  [_keyboardLayoutPopUpButton setMenu:menu];

  if (selectedIndex < 0) {
    if (indexOfEnUS >= 0) {
      selectedIndex = indexOfEnUS;
      [_takaoDictionary setValue:@"com.apple.keylayout.US"
                          forKey:@"KeyboardLayout"];
    } else if ([_keyboardLayoutIdentifierArray count]) {
      selectedIndex = 0;
      [_takaoDictionary setValue:[_keyboardLayoutIdentifierArray objectAtIndex:0]
                          forKey:@"KeyboardLayout"];
    }
  }
  if (selectedIndex >= 0)
    [_keyboardLayoutPopUpButton selectItemAtIndex:selectedIndex];
  CFRelease(list);
}
#endif

- (void)setSoundUI {
  NSArray *aiffFiles = [self _enumeratePath:@"/System/Library/Sounds"
                              withExtension:@".aiff"];
  [_soundListPopUpButton removeAllItems];
  [_soundListPopUpButton addItemWithTitle:LFLSTR(@"Default")];
  NSEnumerator *e = [aiffFiles objectEnumerator];
  NSString *filePath;
  while (filePath = [e nextObject]) {
    [_soundListPopUpButton addItemWithTitle:[[filePath lastPathComponent]
                                                stringByDeletingPathExtension]];
  }
  NSString *soundFilePath = [_takaoDictionary valueForKey:@"SoundFilename"];
  if ([soundFilePath length]) {
    if ([soundFilePath isEqualToString:@"Default"]) {
      [_soundListPopUpButton selectItemAtIndex:0];
    } else {
      if ([soundFilePath hasPrefix:@"/System/Library/Sounds"]) {
        NSString *soundFilename =
            [[soundFilePath lastPathComponent] stringByDeletingPathExtension];
        [_soundListPopUpButton selectItemWithTitle:soundFilename];
      }
    }
    if (![_soundListPopUpButton selectedItem]) {
      if (![[NSFileManager defaultManager] fileExistsAtPath:soundFilePath]) {
        [_soundListPopUpButton selectItemAtIndex:0];
      } else {
        NSString *title = [NSString
            stringWithFormat:@"%@ (%@)", LFLSTR(@"Customized..."),
                             [self _shortenedFilename:[soundFilePath
                                                          lastPathComponent]
                                            maxLength:20]];
        [_soundListPopUpButton addItemWithTitle:title];
        [_soundListPopUpButton selectItem:[_soundListPopUpButton lastItem]];
        LFRetainAssign(_customSoundFilePath, soundFilePath);
      }
    } else {
      [_soundListPopUpButton addItemWithTitle:LFLSTR(@"Customized...")];
    }
  }
}

// From ChiaKey 2.0.
- (void)setCandidateFontSizeUI {
  static const int sizes[] = {16, 18, 20, 22, 24, 28, 32, 36};
  [_candidateFontSizePopUpButton removeAllItems];
  for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
    [_candidateFontSizePopUpButton
        addItemWithTitle:[NSString stringWithFormat:@"%d", sizes[i]]];
    [[_candidateFontSizePopUpButton lastItem] setTag:sizes[i]];
  }

  // same range and fallback as OpenVanillaController
  int size = [[_takaoDictionary valueForKey:@"CandidateTextFontHeight"]
      intValue];
  if (size < 16 || size > 96) size = 18;
  if (![_candidateFontSizePopUpButton selectItemWithTag:size]) {
    [_candidateFontSizePopUpButton
        addItemWithTitle:[NSString stringWithFormat:@"%d", size]];
    [[_candidateFontSizePopUpButton lastItem] setTag:size];
    [_candidateFontSizePopUpButton selectItemWithTag:size];
  }
}

// The keys ChiaKeyVoiceInput.h knows, in the order offered.
- (void)setVoiceInputUI {
  static NSString *const keys[] = {@"rightCommand", @"leftCommand",
                                   @"rightOption",  @"leftOption",
                                   @"rightControl", @"leftControl",
                                   @"fn"};
  static NSString *const titles[] = {@"Right Command", @"Left Command",
                                     @"Right Option",  @"Left Option",
                                     @"Right Control", @"Left Control",
                                     @"Fn (Globe)"};
  [_voiceInputKeyPopUpButton removeAllItems];
  for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
    [_voiceInputKeyPopUpButton addItemWithTitle:LFLSTR(titles[i])];
    [[_voiceInputKeyPopUpButton lastItem] setRepresentedObject:keys[i]];
  }

  NSString *key = [_takaoDictionary valueForKey:@"VoiceInputKey"];
  NSInteger index = [_voiceInputKeyPopUpButton
      indexOfItemWithRepresentedObject:key];
  [_voiceInputCheckBox setIntValue:index >= 0];
  if (index < 0)
    index = [_voiceInputKeyPopUpButton
        indexOfItemWithRepresentedObject:
            [_takaoDictionary valueForKey:@"VoiceInputPreferredKey"]];
  [_voiceInputKeyPopUpButton selectItemAtIndex:MAX(index, 0)];
  [_voiceInputKeyPopUpButton setEnabled:[_voiceInputCheckBox intValue]];
}

- (void)setUI {
  [_applyCapsLockDelayOverrideCheckBox
      setTitle:LFLSTR(@"Remove Caps Lock delay")];

  if ([[_takaoDictionary valueForKey:@"ShouldPlaySoundOnTypingError"]
          isEqualToString:@"true"])
    [_soundCheckBox setIntValue:1];
  else
    [_soundCheckBox setIntValue:0];

  if ([[_takaoDictionary valueForKey:@"ShouldCheckUpdateOnLaunch"]
          isEqualToString:@"true"])
    [_useUpdateCheckBox setIntValue:1];
  else
    [_useUpdateCheckBox setIntValue:0];

  if ([[_takaoDictionary valueForKey:@"ApplyCapsLockDelayOverride"]
          isEqualToString:@"true"])
    [_applyCapsLockDelayOverrideCheckBox setIntValue:1];
  else
    [_applyCapsLockDelayOverrideCheckBox setIntValue:0];

  if ([[_takaoDictionary valueForKey:@"ShiftTogglesTemporaryEnglish"]
          isEqualToString:@"true"])
    [_shiftTogglesTemporaryEnglishCheckBox setIntValue:1];
  else
    [_shiftTogglesTemporaryEnglishCheckBox setIntValue:0];

  [_resetTemporaryEnglishOnApplicationSwitchCheckBox
      setIntValue:![[_takaoDictionary
                       valueForKey:@"ResetTemporaryEnglishOnApplicationSwitch"]
                       isEqualToString:@"false"]];

  [_ignoreKeyRepeatCheckBox
      setIntValue:![[_takaoDictionary valueForKey:@"IgnoreKeyRepeat"]
                       isEqualToString:@"false"]];

  [self setCandidateFontSizeUI];
  [self setVoiceInputUI];

#if (MAC_OS_X_VERSION_MAX_ALLOWED >= MAC_OS_X_VERSION_10_5)
  if ([[_takaoDictionary valueForKey:@"ToggleInputMethodWithControlBackslash"]
          isEqualToString:@"true"])
    [_useCtrlBackSlashToggleInputMethod setIntValue:1];
  else
    [_useCtrlBackSlashToggleInputMethod setIntValue:0];
#else
  [_useCtrlBackSlashToggleInputMethod setHidden:YES];
//	[_useCtrlBackSlashToggleInputMethod setEnabled:NO];
//	NSString *title = [_useCtrlBackSlashToggleInputMethod title];
//	[_useCtrlBackSlashToggleInputMethod setTitle:[NSString
// stringWithFormat:@"%@ (10.5 only)", title]];
#endif

  if ([[_takaoDictionary valueForKey:@"OneDimensionalCandidatePanelStyle"]
          isEqualToString:@"horizontal"])
    [_candidateWindowStyleMatrix selectCellAtRow:0 column:1];
  else
    [_candidateWindowStyleMatrix selectCellAtRow:0 column:0];

  [self setSoundUI];
#if (MAC_OS_X_VERSION_MAX_ALLOWED >= MAC_OS_X_VERSION_10_5)
  [self setKeyboardLayoutUI];
#endif
  [_highlightColorPopUpButton
      setColorSelection:[_takaoDictionary valueForKey:@"HighlightColor"]];
  [TakaoSwitch syncMirroredControls];
}

- (void)_addToModuleArrayWithIdentifer:(NSString *)identifer
                         localizedName:(NSString *)name {
  NSMutableDictionary *dictionary = [NSMutableDictionary
      dictionaryWithObjectsAndKeys:identifer, @"identifer", name, @"name", nil];
  NSArray *array = [_takaoDictionary objectForKey:@"ModulesSuppressedFromUI"];
  BOOL enabled = YES;

  NSEnumerator *enumerator = [array objectEnumerator];
  NSString *moduleName = nil;
  while (moduleName = [enumerator nextObject]) {
    if ([moduleName isEqualToString:identifer]) {
      enabled = NO;
      break;
    }
  }

  [dictionary setObject:[NSNumber numberWithBool:enabled] forKey:@"enabled"];
  [_inputMethods addObject:dictionary];
}
- (void)setInputMethods:(NSArray *)modules {
  [self awakeFromNib];

  if (!_inputMethods) {
    _inputMethods = [[NSMutableArray alloc] init];
  } else {
    [_inputMethods removeAllObjects];
  }
  [self _addToModuleArrayWithIdentifer:@"SmartMandarin"
                         localizedName:LFLSTR(@"Smart Phonetic")];
  [self _addToModuleArrayWithIdentifer:@"TraditionalMandarin"
                         localizedName:LFLSTR(@"Traditional Phonetic")];
  [self _addToModuleArrayWithIdentifer:@"Generic-cj-cin"
                         localizedName:LFLSTR(@"Cangjie")];
  [self _addToModuleArrayWithIdentifer:@"Generic-simplex-cin"
                         localizedName:LFLSTR(@"Simplex")];

  NSEnumerator *moduleEnumeartor = [modules objectEnumerator];
  NSArray *itemArray = nil;
  while (itemArray = [moduleEnumeartor nextObject]) {
    NSString *identifier = [itemArray objectAtIndex:0];
    NSString *localizedName = [itemArray objectAtIndex:1];
    [self _addToModuleArrayWithIdentifer:identifier
                           localizedName:localizedName];
  }

  [_moduleListTableView setDataSource:self];
  [_moduleListTableView setDelegate:(id)self];
  [_moduleListTableView reloadData];
}
- (void)awakeFromNib {
  if (_init) return;
  _init = YES;

  _takaoDictionary = [[NSMutableDictionary alloc] init];

  [_takaoDictionary setValue:@"true" forKey:@"ShouldPlaySoundOnTypingError"];
  [_takaoDictionary setValue:@"Default" forKey:@"SoundFilename"];
  [_takaoDictionary setValue:@"true" forKey:@"ShouldCheckUpdateOnLaunch"];
  [_takaoDictionary setValue:@"true" forKey:@"ShouldAutoUpdateLexicon"];
  [_takaoDictionary setValue:@"Default" forKey:@"HighlightColor"];
  [_takaoDictionary setValue:@"com.apple.keylayout.US"
                      forKey:@"KeyboardLayout"];
  [_takaoDictionary setValue:[NSArray array] forKey:@"ModulesSuppressedFromUI"];
  [_takaoDictionary setValue:@"vertical"
                      forKey:@"OneDimensionalCandidatePanelStyle"];
  [_takaoDictionary setValue:@"true"
                      forKey:@"ToggleInputMethodWithControlBackslash"];
  [_takaoDictionary setValue:@"false" forKey:@"ApplyCapsLockDelayOverride"];
  [_takaoDictionary setValue:@"true" forKey:@"ShiftTogglesTemporaryEnglish"];
  [_takaoDictionary setValue:@"true"
                      forKey:@"ResetTemporaryEnglishOnApplicationSwitch"];
  [_takaoDictionary setValue:@"true" forKey:@"IgnoreKeyRepeat"];
  [_takaoDictionary setValue:@"18" forKey:@"CandidateTextFontHeight"];

  _resetTemporaryEnglishOnApplicationSwitchCheckBox = [[NSButton
      checkboxWithTitle:LFLSTR(@"Reset Shift English mode when switching apps")
                 target:self
                 action:@selector(writePreference:)] retain];
  _ignoreKeyRepeatCheckBox = [[NSButton
      checkboxWithTitle:LFLSTR(@"Holding a key types it once")
                 target:self
                 action:@selector(writePreference:)] retain];
  _candidateFontSizePopUpButton =
      [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
  [_candidateFontSizePopUpButton setTarget:self];
  [_candidateFontSizePopUpButton setAction:@selector(writePreference:)];
  _voiceInputCheckBox = [[NSButton
      checkboxWithTitle:LFLSTR(@"Voice input")
                 target:self
                 action:@selector(writePreference:)] retain];
  _voiceInputKeyPopUpButton =
      [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
  [_voiceInputKeyPopUpButton setTarget:self];
  [_voiceInputKeyPopUpButton setAction:@selector(writePreference:)];

  LFRetainAssign(_preferenceFilePath,
                 [TakaoHelper plistFilePath:PLIST_GLOBAL_FILENAME]);

  _sound = nil;
  _customSoundFilePath = nil;

  NSData *data = [NSData dataWithContentsOfFile:_preferenceFilePath
                                        options:0
                                          error:nil];
  if (data) {
    NSPropertyListFormat format;

    NSMutableDictionary *d = [NSPropertyListSerialization
        propertyListWithData:data
                      options:0
                       format:&format
                        error:nil];
    if (d) [_takaoDictionary addEntriesFromDictionary:d];
  }

  [self setUI];
  [self writePreference:self];
}

#pragma mark Write Preferece file

- (void)updateDictionary {
  if ([_soundCheckBox intValue])
    [_takaoDictionary setValue:@"true" forKey:@"ShouldPlaySoundOnTypingError"];
  else
    [_takaoDictionary setValue:@"false" forKey:@"ShouldPlaySoundOnTypingError"];

  if ([_useUpdateCheckBox intValue])
    [_takaoDictionary setValue:@"true" forKey:@"ShouldCheckUpdateOnLaunch"];
  else
    [_takaoDictionary setValue:@"false" forKey:@"ShouldCheckUpdateOnLaunch"];

  if ([_applyCapsLockDelayOverrideCheckBox intValue]) {
    [_takaoDictionary setValue:@"true" forKey:@"ApplyCapsLockDelayOverride"];
    [CVCapsLockDelayOverride applyIfEnabled:YES];
  } else {
    [_takaoDictionary setValue:@"false" forKey:@"ApplyCapsLockDelayOverride"];
    [CVCapsLockDelayOverride reset];
  }

  if ([_shiftTogglesTemporaryEnglishCheckBox intValue])
    [_takaoDictionary setValue:@"true"
                        forKey:@"ShiftTogglesTemporaryEnglish"];
  else
    [_takaoDictionary setValue:@"false"
                        forKey:@"ShiftTogglesTemporaryEnglish"];

  [_takaoDictionary
      setValue:([_resetTemporaryEnglishOnApplicationSwitchCheckBox intValue]
                    ? @"true"
                    : @"false")
        forKey:@"ResetTemporaryEnglishOnApplicationSwitch"];
  [_takaoDictionary
      setValue:([_ignoreKeyRepeatCheckBox intValue] ? @"true" : @"false")
        forKey:@"IgnoreKeyRepeat"];

  if ([_candidateFontSizePopUpButton selectedItem])
    [_takaoDictionary
        setValue:[NSString
                     stringWithFormat:@"%ld",
                                      (long)[_candidateFontSizePopUpButton
                                                 selectedTag]]
          forKey:@"CandidateTextFontHeight"];

  // The key is kept while voice input is off, so turning it back on
  // returns to the same one.
  NSString *voiceKey =
      [[_voiceInputKeyPopUpButton selectedItem] representedObject];
  if (voiceKey) {
    [_takaoDictionary setValue:voiceKey forKey:@"VoiceInputPreferredKey"];
    [_takaoDictionary
        setValue:([_voiceInputCheckBox intValue] ? voiceKey : @"off")
          forKey:@"VoiceInputKey"];
  }
  [_voiceInputKeyPopUpButton setEnabled:[_voiceInputCheckBox intValue]];

  if ([_useCtrlBackSlashToggleInputMethod intValue])
    [_takaoDictionary setValue:@"true"
                        forKey:@"ToggleInputMethodWithControlBackslash"];
  else
    [_takaoDictionary setValue:@"false"
                        forKey:@"ToggleInputMethodWithControlBackslash"];

  if ([_candidateWindowStyleMatrix selectedColumn] == 1)
    [_takaoDictionary setValue:@"horizontal"
                        forKey:@"OneDimensionalCandidatePanelStyle"];
  else
    [_takaoDictionary setValue:@"vertical"
                        forKey:@"OneDimensionalCandidatePanelStyle"];
}
- (void)doWrite {
  NSData *currentData = [NSData dataWithContentsOfFile:_preferenceFilePath
                                               options:0
                                                 error:nil];
  if (currentData) {
    NSPropertyListFormat format;

    NSMutableDictionary *d = [NSPropertyListSerialization
        propertyListWithData:currentData
                      options:0
                       format:&format
                        error:nil];
    if (d) {
      id ActivatedOutputFilters = [d valueForKey:@"ActivatedOutputFilters"];
      if (ActivatedOutputFilters)
        [_takaoDictionary setValue:ActivatedOutputFilters
                            forKey:@"ActivatedOutputFilters"];

      id ActivatedAroundFilters = [d valueForKey:@"ActivatedAroundFilters"];
      if (ActivatedAroundFilters)
        [_takaoDictionary setValue:ActivatedAroundFilters
                            forKey:@"ActivatedAroundFilters"];

      id PrimaryInputMethod = [d valueForKey:@"PrimaryInputMethod"];
      if (PrimaryInputMethod)
        [_takaoDictionary setValue:PrimaryInputMethod
                            forKey:@"PrimaryInputMethod"];
    }
  }

  NSData *data = [NSPropertyListSerialization
      dataWithPropertyList:_takaoDictionary
                    format:NSPropertyListXMLFormat_v1_0
                   options:0
                     error:nil];

  if (data) {
    [data writeToFile:_preferenceFilePath atomically:YES];
  }
}

#pragma mark Interface Builder actions

- (IBAction)writePreference:(id)sender {
  [self updateDictionary];
  [self doWrite];
  // The Voice pane offers the model when there is none yet.
  if (sender == _voiceInputCheckBox && [_voiceInputCheckBox intValue])
    [[NSNotificationCenter defaultCenter]
        postNotificationName:TakaoVoiceInputTurnedOnNotification
                      object:self];
}
- (IBAction)testSound:(id)sender {
  if (_sound) {
    if ([_sound isPlaying]) [_sound stop];
  }
  if ([[_soundListPopUpButton objectValue] intValue] == 0) {
    NSBeep();
    return;
  }
  if (_sound) {
    [_sound release];
    _sound = nil;
  }
  if ([[_soundListPopUpButton objectValue] intValue] ==
      ([[_soundListPopUpButton itemArray] count] - 1)) {
    if ([_customSoundFilePath length]) {
      _sound = [[NSSound alloc] initWithContentsOfFile:_customSoundFilePath
                                           byReference:YES];
    }
  } else {
    NSString *t = [_soundListPopUpButton titleOfSelectedItem];
    LFRetainAssign(_sound, [NSSound soundNamed:t]);
  }

  if (_sound) {
    [_sound setDelegate:(id)self];
    [_sound play];
    [_stopPlayiongButton setEnabled:YES];
  }
}
- (IBAction)changeSound:(id)sender {
  if (_sound) {
    if ([_sound isPlaying]) [_sound stop];
  }

  if ([[_soundListPopUpButton objectValue] intValue] == 0) {
    [_takaoDictionary setValue:@"Default" forKey:@"SoundFilename"];
    NSBeep();
    [self doWrite];
    return;
  }

  NSString *t = [sender titleOfSelectedItem];
  if ([[_soundListPopUpButton objectValue] intValue] ==
      ([[_soundListPopUpButton itemArray] count] - 1)) {
    NSOpenPanel *openPanel = [NSOpenPanel openPanel];
    NSArray *filetypes = [NSArray
        arrayWithObjects:@"aiff", @"aif", @"aifc", @"wav", @"wave", @"snd",
                         @"au", @"mp3", @"ulw", @"mp4", @"m4a", nil];
    [openPanel setAllowsMultipleSelection:FALSE];
    [openPanel setCanCreateDirectories:NO];
    [openPanel
        setMessage:LFLSTR(
                       @"Please choose the audio clip which you want to use:")];
    [openPanel setTitle:LFLSTR(@"Choose Audio Clip...")];
    [openPanel setPrompt:LFLSTR(@"Choose")];
    [openPanel setAllowedFileTypes:filetypes];
    if ([openPanel runModal] == NSModalResponseOK) {
      NSString *soundFile = [[openPanel URL] path];
      if (![[NSFileManager defaultManager] fileExistsAtPath:soundFile]) {
        [_soundListPopUpButton selectItemAtIndex:0];
        _customSoundFilePath = nil;
      } else {
        NSString *title = [NSString
            stringWithFormat:@"%@ (%@)", LFLSTR(@"Customized..."),
                             [self _shortenedFilename:[soundFile
                                                          lastPathComponent]
                                            maxLength:20]];
        [[sender lastItem] setTitle:title];
        [_takaoDictionary setValue:soundFile forKey:@"SoundFilename"];
        _customSoundFilePath = [soundFile retain];
      }
    } else {
      [sender selectItemWithTitle:LFLSTR(@"Default")];
      [[sender lastItem] setTitle:LFLSTR(@"Customized...")];
      _customSoundFilePath = nil;
    }
    if ([_customSoundFilePath length])
      _sound = [[NSSound alloc] initWithContentsOfFile:_customSoundFilePath
                                           byReference:YES];
  } else {
    NSString *soundFilePath =
        [NSString stringWithFormat:@"/System/Library/Sounds/%@.aiff", t];
    [_takaoDictionary setValue:soundFilePath forKey:@"SoundFilename"];
    [[sender lastItem] setTitle:LFLSTR(@"Customized...")];
    _sound = [[NSSound soundNamed:t] retain];
  }

  [self doWrite];

  if (_sound) {
    [_sound setDelegate:(id)self];
    [_sound play];
    [_stopPlayiongButton setEnabled:YES];
  }
}
- (IBAction)stopSound:(id)sender {
  if (_sound) {
    if ([_sound isPlaying]) [_sound stop];
  }
  [_stopPlayiongButton setEnabled:NO];
}
- (IBAction)setKeyboardLayout:(id)sender {
  NSInteger selectedIndex = [sender indexOfSelectedItem];
  if (selectedIndex < 0 ||
      (NSUInteger)selectedIndex >= [_keyboardLayoutIdentifierArray count])
    return;

  NSString *keyboardLayout =
      [_keyboardLayoutIdentifierArray objectAtIndex:(NSUInteger)selectedIndex];
  if (!keyboardLayout) return;
  [_takaoDictionary setValue:keyboardLayout forKey:@"KeyboardLayout"];
  [self doWrite];
}
- (IBAction)resetKeyboardLayout:(id)sender {
  NSString *keyboardLayout = @"com.apple.keylayout.US";
  [_takaoDictionary setValue:keyboardLayout forKey:@"KeyboardLayout"];
  NSUInteger selectedIndex =
      [_keyboardLayoutIdentifierArray indexOfObject:keyboardLayout];
  if (selectedIndex != NSNotFound)
    [_keyboardLayoutPopUpButton selectItemAtIndex:selectedIndex];
  [self doWrite];
}
- (IBAction)setHighlightColor:(id)sender {
  NSString *colorString = [sender colorString];
  [_takaoDictionary setValue:colorString forKey:@"HighlightColor"];
  [self doWrite];
}

#pragma mark -
#pragma mark NSSound delegate

- (void)sound:(NSSound *)sound didFinishPlaying:(BOOL)finishedPlaying {
  [_stopPlayiongButton setEnabled:NO];
}

#pragma mark NSTableView datasource and delegate
#if MAC_OS_X_VERSION_MAX_ALLOWED > MAC_OS_X_VERSION_10_4
- (NSInteger)numberOfRowsInTableView:(NSTableView *)aTableView
#else
- (int)numberOfRowsInTableView:(NSTableView *)aTableView
#endif

{
  return [_inputMethods count];
}

#if MAC_OS_X_VERSION_MAX_ALLOWED > MAC_OS_X_VERSION_10_4
- (id)tableView:(NSTableView *)aTableView
    objectValueForTableColumn:(NSTableColumn *)aTableColumn
                          row:(NSInteger)rowIndex
#else
- (id)tableView:(NSTableView *)aTableView
    objectValueForTableColumn:(NSTableColumn *)aTableColumn
                          row:(int)rowIndex
#endif

{
  NSDictionary *d = [_inputMethods objectAtIndex:rowIndex];
  if ([[aTableColumn identifier] isEqualToString:@"name"]) {
    return [d valueForKey:@"name"];
  } else if ([[aTableColumn identifier] isEqualToString:@"enabled"]) {
    return [d valueForKey:@"enabled"];
  }

  return nil;
}

#if MAC_OS_X_VERSION_MAX_ALLOWED > MAC_OS_X_VERSION_10_4
- (void)tableView:(NSTableView *)aTableView
    setObjectValue:(id)anObject
    forTableColumn:(NSTableColumn *)aTableColumn
               row:(NSInteger)rowIndex
#else
- (void)tableView:(NSTableView *)aTableView
    setObjectValue:(id)anObject
    forTableColumn:(NSTableColumn *)aTableColumn
               row:(int)rowIndex
#endif
{
  int suppressedCount = 0;
  if ([[aTableColumn identifier] isEqualToString:@"enabled"]) {
    NSDictionary *d = [_inputMethods objectAtIndex:rowIndex];
    [d setValue:anObject forKey:@"enabled"];
    NSEnumerator *enumerator = [_inputMethods objectEnumerator];
    while (d = [enumerator nextObject]) {
      if (![[d valueForKey:@"enabled"] boolValue]) {
        suppressedCount++;
      }
    }
    if (suppressedCount == [_inputMethods count]) {
      d = [_inputMethods objectAtIndex:rowIndex];
      [d setValue:[NSNumber numberWithBool:YES] forKey:@"enabled"];
      NSBeep();
    }
  }

  NSMutableArray *a = [NSMutableArray array];
  NSEnumerator *enumerator = [_inputMethods objectEnumerator];
  NSDictionary *d = nil;

  while (d = [enumerator nextObject]) {
    if (![[d valueForKey:@"enabled"] boolValue]) {
      [a addObject:[d valueForKey:@"identifer"]];
    }
  }

  [_takaoDictionary setValue:a forKey:@"ModulesSuppressedFromUI"];
  [self doWrite];
}

@end

#pragma mark -

@implementation TakaoColorPopUpButton

- (void)dealloc {
  [_colorMenu release];
  [_colors release];
  [_initString release];
  [_customizedColorMenuItem release];
  [super dealloc];
}

- (NSImage *)imageForColor:(NSColor *)aColor {
  NSImage *image =
      [[[NSImage alloc] initWithSize:NSMakeSize(30, 13)] autorelease];
  NSColor *fromColor = nil;
  NSColor *toColor = nil;

  //#if MAC_OS_X_VERSION_MAX_ALLOWED > MAC_OS_X_VERSION_10_4
  //	if ([aColor colorSpaceName] == NSDeviceWhiteColorSpace || [aColor
  // colorSpaceName] ==NSCalibratedWhiteColorSpace) { 		fromColor =
  // [NSColor colorWithCalibratedRed:1.0 green:1.0 blue:1.0 alpha:[aColor
  // alphaComponent]];
  //	}
  //	else if ([aColor colorSpaceName] == NSDeviceBlackColorSpace || [aColor
  // colorSpaceName] ==NSCalibratedBlackColorSpace) { 		fromColor =
  // [NSColor colorWithCalibratedRed:0.0 green:0.0 blue:0.0 alpha:[aColor
  // alphaComponent]];
  //	}
  //	else {
  //		fromColor = aColor;
  //	}
  //
  //	float hue = [fromColor hueComponent];
  //	float saturation = [fromColor saturationComponent];
  //	float brightness = [fromColor brightnessComponent] / 3.0;
  //	toColor = [NSColor colorWithCalibratedHue:hue saturation:saturation
  // brightness:brightness alpha:1.0]; #endif

  [image lockFocus];
  //#if MAC_OS_X_VERSION_MAX_ALLOWED > MAC_OS_X_VERSION_10_4
  //	NSGradient *g = [[[NSGradient alloc] initWithStartingColor:fromColor
  // endingColor:toColor] autorelease]; 	[g drawInRect:NSMakeRect(0, 0,
  // [image size].width, [image size].height) angle:270.0]; #else
  [aColor setFill];
  [NSBezierPath
      fillRect:NSMakeRect(0, 0, [image size].width, [image size].height)];
  //#endif
  [[NSColor blackColor] setStroke];
  [NSBezierPath
      strokeRect:NSMakeRect(0, 0, [image size].width, [image size].height)];
  [image unlockFocus];

  return image;
}

- (void)awakeFromNib {
  // this, because awakeFromNib's order is not guaranteed in Tiger, and if
  // setColorSelection is called prior (so awakeFromNib is called there if we
  // aren't yet properly "awaken"), we do this trick
  if (_colors) {
    return;
  }

  _colors = [[NSMutableArray alloc] init];
  _colorMenu = [[NSMenu alloc] initWithTitle:@"Colors"];

  NSMenuItem *purpleItem = [[[NSMenuItem alloc] initWithTitle:LFLSTR(@"Purple")
                                                       action:nil
                                                keyEquivalent:@""] autorelease];
  [purpleItem setImage:[self imageForColor:[NSColor purpleColor]]];
  NSMenuItem *greenItem = [[[NSMenuItem alloc] initWithTitle:LFLSTR(@"Green")
                                                      action:nil
                                               keyEquivalent:@""] autorelease];
  NSColor *greenColor = [NSColor colorWithCalibratedRed:0.23
                                                  green:0.68
                                                   blue:0.12
                                                  alpha:1.00];
  [greenItem setImage:[self imageForColor:greenColor]];
  NSMenuItem *yellowItem = [[[NSMenuItem alloc] initWithTitle:LFLSTR(@"Yellow")
                                                       action:nil
                                                keyEquivalent:@""] autorelease];
  [yellowItem setImage:[self imageForColor:[NSColor yellowColor]]];
  NSMenuItem *redItem = [[[NSMenuItem alloc] initWithTitle:LFLSTR(@"Red")
                                                    action:nil
                                             keyEquivalent:@""] autorelease];
  NSColor *redColor = [NSColor colorWithCalibratedRed:0.75
                                                green:0.00
                                                 blue:0.16
                                                alpha:1.00];
  [redItem setImage:[self imageForColor:redColor]];

  [_colorMenu addItem:purpleItem];
  [_colorMenu addItem:greenItem];
  [_colorMenu addItem:yellowItem];
  [_colorMenu addItem:redItem];
  [_colorMenu addItem:[NSMenuItem separatorItem]];

  [_colors addObject:@"Default"];
  [_colors addObject:@"Green"];
  [_colors addObject:@"Yellow"];
  [_colors addObject:@"Red"];
  [_colors addObject:@""];
  [_colors addObject:@"1.000000 1.000000 1.000000"];

  _customizedColorMenuItem = [[NSMenuItem alloc] init];
  [_customizedColorMenuItem setTitle:LFLSTR(@"Customized...")];
  [_customizedColorMenuItem setTarget:self];
  [_customizedColorMenuItem setImage:[self imageForColor:[NSColor whiteColor]]];
  [_customizedColorMenuItem setAction:@selector(customize:)];

  [_colorMenu addItem:_customizedColorMenuItem];
  [self setMenu:_colorMenu];

  if (_initString) {
    [self setColorSelection:_initString];
  }
}

- (IBAction)customize:(id)sender {
  [[NSColorPanel sharedColorPanel] orderFront:self];
  [[NSColorPanel sharedColorPanel] setTarget:self];
  [[NSColorPanel sharedColorPanel]
      setAction:@selector(changeCustomizedColorFromColorPicker:)];

  if (_controller) {
    [_controller setHighlightColor:self];
  }
}
- (void)changeCustomizedColorFromColorPicker:(id)sender {
  NSColor *color = [[NSColorPanel sharedColorPanel] color];
  [_customizedColorMenuItem setImage:[self imageForColor:color]];
  [self selectItem:_customizedColorMenuItem];

  NSString *newString = [NSString stringByColor:color];
  [_colors replaceObjectAtIndex:([_colors count] - 1) withObject:newString];

  if (_controller) {
    [_controller setHighlightColor:self];
  }
}
- (NSString *)colorString {
  NSInteger index = [self indexOfSelectedItem];
  return [_colors objectAtIndex:index];
}
- (void)setColorSelection:(NSString *)aString {
  if (![[self itemArray] count]) {
    [self awakeFromNib];
  }

  LFRetainAssign(_initString, aString);

  if ([_initString isEqualToString:@"Default"] ||
      [_initString isEqualToString:@"Purple"]) {
    [self selectItemAtIndex:0];
  } else if ([_initString isEqualToString:@"Green"]) {
    [self selectItemAtIndex:1];
  } else if ([_initString isEqualToString:@"Yellow"]) {
    [self selectItemAtIndex:2];
  } else if ([_initString isEqualToString:@"Red"]) {
    [self selectItemAtIndex:3];
  } else {
    NSColor *customColor = [_initString colorByString];
    if (!customColor) {
      [self selectItemAtIndex:0];
    } else {
      [self selectItem:_customizedColorMenuItem];
      [_customizedColorMenuItem setImage:[self imageForColor:customColor]];
      if (_colors) {
        [_colors replaceObjectAtIndex:([_colors count] - 1)
                           withObject:_initString];
      }
    }
  }
}

@end

#pragma mark -

// Every control standing in for a nib control, for syncMirroredControls.
static NSMutableArray *TakaoMirroringControls = nil;

static void TakaoRegisterMirroringControl(NSControl *control) {
  if (!TakaoMirroringControls)
    TakaoMirroringControls = [[NSMutableArray alloc] init];
  [TakaoMirroringControls addObject:control];
}

@implementation TakaoSwitch

static const CGFloat TakaoSwitchWidth = 38.0;
static const CGFloat TakaoSwitchHeight = 22.0;

+ (TakaoSwitch *)switchMirroring:(NSButton *)button {
  TakaoSwitch *control = [[[TakaoSwitch alloc] init] autorelease];
  control->_mirroredButton = [button retain];
  [control setAccessibilityLabel:[button title]];
  [control setState:[button state]];
  [control setEnabled:[button isEnabled]];
  TakaoRegisterMirroringControl(control);
  return control;
}

+ (void)syncMirroredControls {
  for (NSControl *control in TakaoMirroringControls) {
    if ([control isKindOfClass:[TakaoSwitch class]]) {
      TakaoSwitch *mirror = (TakaoSwitch *)control;
      [mirror setState:[mirror->_mirroredButton state]];
      [mirror setEnabled:[mirror->_mirroredButton isEnabled]];
      [mirror setHidden:[mirror->_mirroredButton isHidden]];
    } else if ([control respondsToSelector:@selector(_syncFromMatrix)]) {
      [control performSelector:@selector(_syncFromMatrix)];
    }
  }
}

- (void)dealloc {
  [_mirroredButton release];
  [super dealloc];
}

- (id)initWithFrame:(NSRect)frame {
  self = [super initWithFrame:NSMakeRect(NSMinX(frame), NSMinY(frame),
                                         TakaoSwitchWidth, TakaoSwitchHeight)];
  if (self) [self setEnabled:YES];
  return self;
}
- (NSSize)intrinsicContentSize {
  return NSMakeSize(TakaoSwitchWidth, TakaoSwitchHeight);
}
- (NSControlStateValue)state {
  return _state;
}
- (void)setState:(NSControlStateValue)state {
  NSControlStateValue newState = state == NSControlStateValueOn
                                     ? NSControlStateValueOn
                                     : NSControlStateValueOff;
  if (newState == _state) return;
  _state = newState;
  [self setNeedsDisplay:YES];
}
- (BOOL)acceptsFirstMouse:(NSEvent *)event {
  return YES;
}
- (BOOL)acceptsFirstResponder {
  return [self isEnabled];
}
- (void)setEnabled:(BOOL)enabled {
  if (enabled == [self isEnabled]) return;
  [super setEnabled:enabled];
  [self setNeedsDisplay:YES];
}
- (void)_flip {
  if (![self isEnabled]) return;
  [self setState:_state == NSControlStateValueOn ? NSControlStateValueOff
                                                 : NSControlStateValueOn];
  if (_mirroredButton) {
    // As a click on the check box would; its action may change others (the
    // Cangjie options exclude each other), so everything is resynced.
    [_mirroredButton setState:_state];
    [NSApp sendAction:[_mirroredButton action]
                   to:[_mirroredButton target]
                 from:_mirroredButton];
    [TakaoSwitch syncMirroredControls];
  } else {
    [self sendAction:[self action] to:[self target]];
  }
}
- (void)mouseDown:(NSEvent *)event {
  [self _flip];
}
- (void)keyDown:(NSEvent *)event {
  if ([[event characters] isEqualToString:@" "])
    [self _flip];
  else
    [super keyDown:event];
}
- (void)drawRect:(NSRect)dirtyRect {
  NSRect bounds = NSMakeRect(0, (NSHeight([self bounds]) - TakaoSwitchHeight) / 2,
                             TakaoSwitchWidth, TakaoSwitchHeight);
  BOOL on = _state == NSControlStateValueOn;
  CGFloat alpha = [self isEnabled] ? 1.0 : 0.4;

  NSColor *track = on ? TakaoFormAccentColor()
                      : TakaoFormColor(0x000000, 0.15, 0xFFFFFF, 0.18);
  [[track colorWithAlphaComponent:[track alphaComponent] * alpha] setFill];
  [[NSBezierPath bezierPathWithRoundedRect:bounds
                                   xRadius:TakaoSwitchHeight / 2
                                   yRadius:TakaoSwitchHeight / 2] fill];

  CGFloat knob = TakaoSwitchHeight - 4;
  NSRect knobRect = NSMakeRect(on ? NSMaxX(bounds) - knob - 2 : NSMinX(bounds) + 2,
                               NSMinY(bounds) + 2, knob, knob);
  [NSGraphicsContext saveGraphicsState];
  NSShadow *shadow = [[[NSShadow alloc] init] autorelease];
  [shadow setShadowColor:[NSColor colorWithWhite:0 alpha:0.25]];
  [shadow setShadowOffset:NSMakeSize(0, -0.5)];
  [shadow setShadowBlurRadius:1.5];
  [shadow set];
  [[NSColor colorWithWhite:1 alpha:alpha] setFill];
  [[NSBezierPath bezierPathWithOvalInRect:knobRect] fill];
  [NSGraphicsContext restoreGraphicsState];

  if ([[self window] firstResponder] == self && [[self window] isKeyWindow]) {
    NSSetFocusRingStyle(NSFocusRingOnly);
    [[NSBezierPath bezierPathWithRoundedRect:bounds
                                     xRadius:TakaoSwitchHeight / 2
                                     yRadius:TakaoSwitchHeight / 2] fill];
  }
}

#pragma mark Accessibility

- (BOOL)isAccessibilityElement {
  return YES;
}
- (NSAccessibilityRole)accessibilityRole {
  return NSAccessibilityCheckBoxRole;
}
- (NSAccessibilitySubrole)accessibilitySubrole {
  return NSAccessibilitySwitchSubrole;
}
- (id)accessibilityValue {
  return @(_state == NSControlStateValueOn);
}
- (BOOL)accessibilityPerformPress {
  [self _flip];
  return YES;
}

@end

@implementation TakaoMatrixPopUpButton

+ (TakaoMatrixPopUpButton *)popUpMirroring:(NSMatrix *)matrix {
  TakaoMatrixPopUpButton *popUp =
      [[[TakaoMatrixPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO]
          autorelease];
  popUp->_matrix = [matrix retain];
  for (NSCell *cell in [matrix cells]) [popUp addItemWithTitle:[cell title]];
  [popUp setTarget:popUp];
  [popUp setAction:@selector(_selectInMatrix:)];
  [popUp _syncFromMatrix];
  TakaoRegisterMirroringControl(popUp);
  return popUp;
}

- (void)dealloc {
  [_matrix release];
  [super dealloc];
}

- (void)_syncFromMatrix {
  NSUInteger index = [[_matrix cells] indexOfObject:[_matrix selectedCell]];
  if (index != NSNotFound && (NSInteger)index != [self indexOfSelectedItem])
    [self selectItemAtIndex:index];
  if ([self isEnabled] != [_matrix isEnabled]) [self setEnabled:[_matrix isEnabled]];
}

- (void)_selectInMatrix:(id)sender {
  NSArray *cells = [_matrix cells];
  NSInteger index = [self indexOfSelectedItem];
  if (index < 0 || index >= (NSInteger)[cells count]) return;
  [_matrix selectCell:[cells objectAtIndex:index]];
  [NSApp sendAction:[_matrix action] to:[_matrix target] from:_matrix];
  [TakaoSwitch syncMirroredControls];
}

@end
