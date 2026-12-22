#import "TakaoVoice.h"

#import "TakaoForm.h"
#import "TakaoHelper.h"

// Typing speed the time saved is measured against, in characters a minute;
// EasyType uses the same.
static const double TakaoVoiceTypingSpeed = 40.0;

static NSString *TakaoVoiceStatsPath(void) {
  NSString *support = [NSSearchPathForDirectoriesInDomains(
      NSApplicationSupportDirectory, NSUserDomainMask, YES) firstObject];
  return [support stringByAppendingPathComponent:
                      @"BearSpark/Voice/VoiceStats.plist"];
}

// yyyy-MM-dd of the day and of the Monday its week starts on, as the helper
// writes them.
static NSString *TakaoVoiceDayString(NSDate *date, BOOL weekStart) {
  NSCalendar *calendar = [[[NSCalendar alloc]
      initWithCalendarIdentifier:NSCalendarIdentifierGregorian] autorelease];
  [calendar setTimeZone:[NSTimeZone localTimeZone]];
  [calendar setFirstWeekday:2];
  if (weekStart) {
    NSDate *start = nil;
    if ([calendar rangeOfUnit:NSCalendarUnitWeekOfYear
                    startDate:&start
                     interval:NULL
                      forDate:date])
      date = start;
  }
  NSDateFormatter *format = [[[NSDateFormatter alloc] init] autorelease];
  [format setCalendar:calendar];
  [format setLocale:[NSLocale localeWithLocaleIdentifier:@"en_US_POSIX"]];
  [format setDateFormat:@"yyyy-MM-dd"];
  return [format stringFromDate:date];
}

static NSString *TakaoVoiceNumber(double value) {
  return [NSNumberFormatter localizedStringFromNumber:@((long)llround(value))
                                          numberStyle:NSNumberFormatterDecimalStyle];
}

@implementation TakaoVoice

- (void)dealloc {
  [_view release];
  [_cardValues release];
  [_cardDetails release];
  [_summary release];
  [super dealloc];
}

- (NSView *)_card:(NSString *)title {
  NSTextField *caption = TakaoFormLabel(
      title, [NSFont systemFontOfSize:12 weight:NSFontWeightMedium],
      TakaoFormSecondaryTextColor());
  NSTextField *value = TakaoFormLabel(@"", [NSFont systemFontOfSize:12],
                                      TakaoFormTextColor());
  NSTextField *detail = TakaoFormLabel(@"", [NSFont systemFontOfSize:11],
                                       TakaoFormSecondaryTextColor());
  [_cardValues addObject:value];
  [_cardDetails addObject:detail];

  NSStackView *stack = TakaoFormStack(
      @[ caption, value, detail ], NSUserInterfaceLayoutOrientationVertical, 4);
  [stack setCustomSpacing:2 afterView:value];
  [stack setEdgeInsets:NSEdgeInsetsMake(14, 16, 14, 16)];

  NSBox *card = [[[NSBox alloc] init] autorelease];
  [card setBoxType:NSBoxCustom];
  [card setTitlePosition:NSNoTitle];
  [card setCornerRadius:12];
  [card setBorderWidth:0];
  [card setFillColor:TakaoFormColor(0x000000, 0.035, 0xFFFFFF, 0.055)];
  [card setContentViewMargins:NSZeroSize];
  [card setTranslatesAutoresizingMaskIntoConstraints:NO];
  [[card contentView] addSubview:stack];
  [NSLayoutConstraint activateConstraints:@[
    [[stack leadingAnchor] constraintEqualToAnchor:[[card contentView] leadingAnchor]],
    [[stack trailingAnchor] constraintEqualToAnchor:[[card contentView] trailingAnchor]],
    [[stack topAnchor] constraintEqualToAnchor:[[card contentView] topAnchor]],
    [[stack bottomAnchor] constraintEqualToAnchor:[[card contentView] bottomAnchor]],
  ]];
  return card;
}

- (NSView *)_statsBlock {
  NSStackView *cards = TakaoFormStack(
      @[ [self _card:LFLSTR(@"Today")], [self _card:LFLSTR(@"This week")],
         [self _card:LFLSTR(@"All time")] ],
      NSUserInterfaceLayoutOrientationHorizontal, 10);
  [cards setDistribution:NSStackViewDistributionFillEqually];
  [cards setAlignment:NSLayoutAttributeTop];

  _summary = [[NSTextField wrappingLabelWithString:@""] retain];
  [_summary setFont:[NSFont systemFontOfSize:12]];
  [_summary setTextColor:TakaoFormSecondaryTextColor()];
  [_summary setTranslatesAutoresizingMaskIntoConstraints:NO];

  NSStackView *block = TakaoFormStack(
      @[ cards, _summary ], NSUserInterfaceLayoutOrientationVertical, 10);
  [block setEdgeInsets:NSEdgeInsetsMake(6, 0, 14, 0)];
  [[[cards widthAnchor] constraintEqualToAnchor:[block widthAnchor]] setActive:YES];
  [[[_summary widthAnchor] constraintEqualToAnchor:[block widthAnchor]] setActive:YES];
  return block;
}

- (id)initWithSettingRows:(NSArray *)settingRows {
  if (!(self = [super init])) return nil;
  _cardValues = [[NSMutableArray alloc] init];
  _cardDetails = [[NSMutableArray alloc] init];

  NSButton *reset = [NSButton buttonWithTitle:LFLSTR(@"Reset")
                                       target:self
                                       action:@selector(resetStatistics:)];
  NSMutableArray *rows = [NSMutableArray array];
  [rows addObject:TakaoFormHeadingWithNote(
                      LFLSTR(@"Time saved"),
                      LFLSTR(@"Against typing 40 characters a minute, less the "
                             @"time spent speaking and waiting for the text. "
                             @"Only counts are kept, never what you said."))];
  [rows addObject:[self _statsBlock]];
  [rows addObject:TakaoFormHeading(LFLSTR(@"Settings"))];
  [rows addObjectsFromArray:settingRows];
  [rows addObject:TakaoFormRow(LFLSTR(@"Reset statistics"),
                               LFLSTR(@"Starts the counts above over from zero."),
                               @[ reset ])];

  _view = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, TakaoFormPaneWidth, 400)];
  [self refresh];
  TakaoFormInstall(_view, rows);
  return self;
}

- (NSView *)view {
  return _view;
}

// The big figure: numbers large, units small.
- (NSAttributedString *)_figureForSeconds:(double)seconds {
  long s = MAX(0, (long)llround(seconds));
  NSArray *parts;
  if (s < 60)
    parts = @[ @(s), LFLSTR(@"sec") ];
  else if (s < 3600)
    parts = @[ @(s / 60), LFLSTR(@"min") ];
  else
    parts = @[ @(s / 3600), LFLSTR(@"hr"), @(s % 3600 / 60), LFLSTR(@"min") ];

  NSMutableAttributedString *text =
      [[[NSMutableAttributedString alloc] init] autorelease];
  NSDictionary *big = @{
    NSFontAttributeName : [NSFont monospacedDigitSystemFontOfSize:28
                                                           weight:NSFontWeightSemibold],
    NSForegroundColorAttributeName : TakaoFormTextColor(),
  };
  NSDictionary *small = @{
    NSFontAttributeName : [NSFont systemFontOfSize:13 weight:NSFontWeightMedium],
    NSForegroundColorAttributeName : TakaoFormSecondaryTextColor(),
  };
  for (id part in parts) {
    BOOL number = [part isKindOfClass:[NSNumber class]];
    NSString *string = number ? TakaoVoiceNumber([part doubleValue])
                              : [NSString stringWithFormat:@" %@ ", part];
    [text appendAttributedString:[[[NSAttributedString alloc]
                                     initWithString:string
                                         attributes:number ? big : small]
                                     autorelease]];
  }
  return text;
}

static double TakaoVoiceSaved(NSDictionary *bucket) {
  double chars = [[bucket objectForKey:@"Characters"] doubleValue];
  return chars * 60.0 / TakaoVoiceTypingSpeed -
         [[bucket objectForKey:@"SpeechSeconds"] doubleValue] -
         [[bucket objectForKey:@"WaitSeconds"] doubleValue];
}

- (void)refresh {
  NSDictionary *stats =
      [NSDictionary dictionaryWithContentsOfFile:TakaoVoiceStatsPath()];
  NSDate *now = [NSDate date];
  NSDictionary *today =
      [[stats objectForKey:@"Day"] isEqualToString:TakaoVoiceDayString(now, NO)]
          ? [stats objectForKey:@"Today"] : nil;
  NSDictionary *week =
      [[stats objectForKey:@"WeekStart"] isEqualToString:TakaoVoiceDayString(now, YES)]
          ? [stats objectForKey:@"Week"] : nil;
  NSDictionary *total = [stats objectForKey:@"Total"];

  NSArray *buckets = @[ today ? today : @{}, week ? week : @{}, total ? total : @{} ];
  for (NSUInteger i = 0; i < [buckets count] && i < [_cardValues count]; i++) {
    NSDictionary *bucket = [buckets objectAtIndex:i];
    [[_cardValues objectAtIndex:i]
        setAttributedStringValue:[self _figureForSeconds:TakaoVoiceSaved(bucket)]];
    [[_cardDetails objectAtIndex:i]
        setStringValue:[NSString stringWithFormat:LFLSTR(@"%@ characters spoken"),
                                 TakaoVoiceNumber([[bucket objectForKey:@"Characters"]
                                     doubleValue])]];
  }

  double takes = [[total objectForKey:@"Takes"] doubleValue];
  double speech = [[total objectForKey:@"SpeechSeconds"] doubleValue];
  double chars = [[total objectForKey:@"Characters"] doubleValue];
  if (takes < 1 || speech <= 0) {
    [_summary setStringValue:LFLSTR(@"Nothing yet: hold the voice input key "
                                    @"and speak to start counting.")];
  } else {
    [_summary setStringValue:[NSString stringWithFormat:
        LFLSTR(@"%@ times in all, %@ seconds a time on average; you speak "
               @"about %@ characters a minute, %@ times as fast as typing."),
        TakaoVoiceNumber(takes), TakaoVoiceNumber(speech / takes),
        TakaoVoiceNumber(chars / speech * 60),
        [NSString stringWithFormat:@"%.1f",
                                   chars / speech * 60 / TakaoVoiceTypingSpeed]]];
  }
}

- (IBAction)resetStatistics:(id)sender {
  [[NSFileManager defaultManager] removeItemAtPath:TakaoVoiceStatsPath()
                                             error:NULL];
  [self refresh];
}

@end
