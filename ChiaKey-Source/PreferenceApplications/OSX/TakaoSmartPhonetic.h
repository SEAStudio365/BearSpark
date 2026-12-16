/*
Copyright (c) 2012, Yahoo! Inc.  All rights reserved.
Copyrights licensed under the New BSD License. See the accompanying LICENSE
file for terms.
*/
// [AUTO_HEADER]

#import <Cocoa/Cocoa.h>

#import "TakaoSettings.h"

/*!
        @header TakaoSmartPhonetic
*/

/*!
        @class TakaoSmartPhonetic
        @abstract The controller to interact with the user interface and the
        settings of The Smart Phonetic Input Method.
*/

@interface TakaoSmartPhonetic : NSObject {
  IBOutlet id _keyboardLayoutPopUpButton;
  IBOutlet id _useCharactersSupportedByEncodingCheckBox;
  IBOutlet id _clearComposingTextWithEscCheckBox;
  IBOutlet id _showCandidateListWithSpaceCheckBox;
  IBOutlet id _shiftKeyAlwaysCommitUppercaseCharactersCheckBox;
  IBOutlet id _mixedAlphanumericalCheckBox;
  IBOutlet id _showEmojiCandidatesCheckBox;
  IBOutlet id _showRareCharactersCheckBox;
  IBOutlet id _showAccessoryRowCheckBox;
  IBOutlet id _candidateCursorAtEndOfTargetBlockMatrix;
  IBOutlet id _selectionKeyComboBox;
  IBOutlet id _composingTextBufferSizeSlider;

  NSMutableDictionary *_phoneticDictionary;
  NSString *_preferenceFilePath;
  NSTextField *_rareCharacterFontNoteLabel;  // not retained: the form owns it
  NSButton *_tabCycleShowsReadingCheckBox;  // made in code, not in the nibs
  NSButton *_optionKeyTypesDigitsCheckBox;  // made in code, not in the nibs
  NSButton *_autoPairBracketsCheckBox;      // made in code, not in the nibs
}
// Whether Tab shows the Bopomofo before the candidates; the form puts it
// under the accessory row's switch.
- (NSButton *)tabCycleShowsReadingCheckBox;
// Whether Option with a number key types the number; the form puts it under
// the mixed input switch.
- (NSButton *)optionKeyTypesDigitsCheckBox;
// Whether a closing bracket key closes the bracket still open; the form puts
// it under the Space key's switch.
- (NSButton *)autoPairBracketsCheckBox;
// The rare characters' font row, which the form builds under their switch:
// its note says whether a font for them is installed.
- (NSString *)rareCharacterFontNote;
- (void)setRareCharacterFontNoteLabel:(NSTextField *)label;
// Downloads the CNS 11643 Kai (tag 0) or Sung (tag 1) fonts.
- (IBAction)downloadRareCharacterFont:(id)sender;
/*!
        @method setSelectionKey:
        @abstract Responding on the candidate selection keys are changed.
        @param sender The sender object.
*/
- (IBAction)setSelectionKey:(id)sender;
/*!
        @method writePreference:
        @abstract Writes the new setting into the plist file while user
        click on any button or check box.
        @param sender The sender object.
*/
- (IBAction)writePreference:(id)sender;
@end
