#import "TakaoVoice.h"

#import <CommonCrypto/CommonDigest.h>
#import <signal.h>

#import "TakaoForm.h"
#import "TakaoHelper.h"

NSString *const TakaoVoicePaneDidResizeNotification =
    @"TakaoVoicePaneDidResizeNotification";
NSString *const TakaoVoiceInputTurnedOnNotification =
    @"TakaoVoiceInputTurnedOnNotification";

// Where the model comes from: SEAStudio's Core ML conversion of
// FireRedASR2-AED and FireRedPunc. manifest.json there lists every file with
// its size and SHA-256.
static NSString *const TakaoVoiceModelURL =
    @"https://huggingface.co/SEAStudio/FireRedASR2-AED-CoreML/resolve/main/";

enum {
  TakaoVoiceModelMissing,
  TakaoVoiceModelDownloading,
  TakaoVoiceModelInstalling,
  TakaoVoiceModelInstalled,
  TakaoVoiceModelFailed,
};

static NSString *TakaoVoiceDirectory(NSString *name) {
  NSString *support = [NSSearchPathForDirectoriesInDomains(
      NSApplicationSupportDirectory, NSUserDomainMask, YES) firstObject];
  NSString *voice = [support stringByAppendingPathComponent:@"BearSpark/Voice"];
  return name ? [voice stringByAppendingPathComponent:name] : voice;
}

// What the engine needs: each model compiled, or still a package the helper
// compiles on loading, and the three text files.
static BOOL TakaoVoiceModelPresent(void) {
  NSString *models = TakaoVoiceDirectory(@"Models");
  NSFileManager *fm = [NSFileManager defaultManager];
  for (NSString *name in @[ @"FireRedEncoder", @"FireRedDecoder", @"FireRedPunc" ]) {
    NSString *base = [models stringByAppendingPathComponent:name];
    if (![fm fileExistsAtPath:[base stringByAppendingPathExtension:@"mlmodelc"]] &&
        ![fm fileExistsAtPath:[base stringByAppendingPathExtension:@"mlpackage"]])
      return NO;
  }
  for (NSString *name in @[ @"dict.txt", @"cmvn.txt", @"punc-vocab.txt" ])
    if (![fm fileExistsAtPath:[models stringByAppendingPathComponent:name]])
      return NO;
  return YES;
}

static long long TakaoVoiceDirectorySize(NSString *path) {
  path = [path stringByResolvingSymlinksInPath];
  long long total = 0;
  NSDirectoryEnumerator *e = [[NSFileManager defaultManager] enumeratorAtPath:path];
  for (NSString *each in e) total += [[e fileAttributes] fileSize];
  return total;
}

static NSString *TakaoVoiceBytes(long long bytes) {
  return [NSByteCountFormatter stringFromByteCount:bytes
                                        countStyle:NSByteCountFormatterCountStyleFile];
}

static NSString *TakaoVoiceSHA256(NSString *path) {
  NSFileHandle *file = [NSFileHandle fileHandleForReadingAtPath:path];
  if (!file) return nil;
  CC_SHA256_CTX context;
  CC_SHA256_Init(&context);
  for (;;) {
    NSAutoreleasePool *pool = [[NSAutoreleasePool alloc] init];
    NSData *chunk = [file readDataOfLength:4 << 20];
    NSUInteger length = [chunk length];
    if (length) CC_SHA256_Update(&context, [chunk bytes], (CC_LONG)length);
    [pool drain];
    if (!length) break;
  }
  [file closeFile];
  unsigned char digest[CC_SHA256_DIGEST_LENGTH];
  CC_SHA256_Final(digest, &context);
  NSMutableString *hex = [NSMutableString string];
  for (int i = 0; i < CC_SHA256_DIGEST_LENGTH; i++)
    [hex appendFormat:@"%02x", digest[i]];
  return hex;
}

// The input method this app sits in (…/BearSpark.app/Contents/SharedSupport).
static NSString *TakaoVoiceOuterBundlePath(void) {
  return [[[[NSBundle mainBundle] bundlePath] stringByDeletingLastPathComponent]
      stringByDeletingLastPathComponent].stringByDeletingLastPathComponent;
}

// The Neural Engine's compiled models, which the system keeps in the voice
// helper's cache folder: about 3 GB, made in the first minute or two.
static NSString *TakaoVoiceEngineCachePath(void) {
  NSString *helper = [TakaoVoiceOuterBundlePath()
      stringByAppendingPathComponent:@"Contents/SharedSupport/BearSparkVoice.app"];
  NSString *identifier = [[NSBundle bundleWithPath:helper] bundleIdentifier];
  if (!identifier) return nil;
  NSString *caches = [NSSearchPathForDirectoriesInDomains(
      NSCachesDirectory, NSUserDomainMask, YES) firstObject];
  return [[caches stringByAppendingPathComponent:identifier]
      stringByAppendingPathComponent:@"com.apple.e5rt.e5bundlecache"];
}

// Whether the helper says it is preparing the models (EngineState.swift), and
// is still running to do it.
static BOOL TakaoVoiceHelperPreparing(NSDate **written) {
  NSString *path = TakaoVoiceDirectory(@"EngineState.plist");
  NSDictionary *state = [NSDictionary dictionaryWithContentsOfFile:path];
  if (written)
    *written = [[[NSFileManager defaultManager] attributesOfItemAtPath:path
                                                                 error:NULL]
        fileModificationDate];
  pid_t pid = [[state objectForKey:@"PID"] intValue];
  return [[state objectForKey:@"State"] isEqualToString:@"preparing"] && pid > 0 &&
         kill(pid, 0) == 0;
}

// Tells the running helper (BearSparkVoice, beside this app in the input
// method's SharedSupport) to load the models again. NO if it is not running:
// it loads them when it starts.
static BOOL TakaoVoiceTellHelperToReload(void) {
  NSString *identifier =
      [[NSBundle bundleWithPath:TakaoVoiceOuterBundlePath()] bundleIdentifier];
  if (!identifier) return NO;
  CFMessagePortRef port = CFMessagePortCreateRemote(
      NULL, (CFStringRef)[identifier stringByAppendingString:@".voice"]);
  if (!port) return NO;
  SInt32 result = CFMessagePortSendRequest(port, 5 /* reload */, NULL, 1, 0, NULL, NULL);
  CFRelease(port);
  return result == kCFMessagePortSuccess;
}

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
  [[NSNotificationCenter defaultCenter] removeObserver:self];
  [_session invalidateAndCancel];
  [_session release];
  [_manifestData release];
  [_files release];
  [_modelError release];
  [_installedAt release];
  [_preparingTimer invalidate];
  [_preparingTimer release];
  [_modelStatus release];
  [_modelButton release];
  [_modelProgress release];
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
  [[NSNotificationCenter defaultCenter]
      addObserver:self
         selector:@selector(_voiceInputTurnedOn:)
             name:TakaoVoiceInputTurnedOnNotification
           object:nil];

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
  [rows addObject:TakaoFormHeading(LFLSTR(@"Model download"))];
  [rows addObject:[self _modelRow]];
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

#pragma mark The model

- (NSView *)_modelRow {
  _modelButton = [[NSButton buttonWithTitle:LFLSTR(@"Download")
                                     target:self
                                     action:@selector(modelAction:)] retain];
  _modelProgress = [[NSProgressIndicator alloc] init];
  [_modelProgress setStyle:NSProgressIndicatorStyleBar];
  [_modelProgress setIndeterminate:NO];
  [_modelProgress setMinValue:0];
  [_modelProgress setMaxValue:1];
  [_modelProgress setHidden:YES];
  [[[_modelProgress widthAnchor] constraintEqualToConstant:110] setActive:YES];

  // The row makes its own note label; a mark finds it to keep it current.
  NSString *mark = @"\u2063";
  // Models are offered by number, not by name: Model 1, Model 2 and on.
  NSView *row = TakaoFormRowWithContent(LFLSTR(@"Model 1"), mark,
                                        @[ _modelProgress, _modelButton ], nil);
  NSMutableArray *views = [NSMutableArray arrayWithObject:row];
  while ([views count] && !_modelStatus) {
    NSView *view = [views objectAtIndex:0];
    [views removeObjectAtIndex:0];
    if ([view isKindOfClass:[NSTextField class]] &&
        [[(NSTextField *)view stringValue] isEqualToString:mark])
      _modelStatus = [(NSTextField *)view retain];
    [views addObjectsFromArray:[view subviews]];
  }
  [self _refreshModel];
  return row;
}

- (void)_refreshModel {
  if (_modelState != TakaoVoiceModelDownloading &&
      _modelState != TakaoVoiceModelInstalling &&
      _modelState != TakaoVoiceModelFailed)
    _modelState = TakaoVoiceModelPresent() ? TakaoVoiceModelInstalled
                                           : TakaoVoiceModelMissing;
  NSString *status = nil, *button = nil;
  BOOL busy = NO;
  switch (_modelState) {
    case TakaoVoiceModelMissing:
      status = LFLSTR(@"Speech recognition with punctuation. About 1.2 GB "
                      @"to download; after that, everything runs on this "
                      @"Mac.");
      button = LFLSTR(@"Download");
      break;
    case TakaoVoiceModelDownloading:
      status = _bytesTotal
          ? [NSString stringWithFormat:LFLSTR(@"Downloading: %@ of %@."),
                                       TakaoVoiceBytes(_bytesDone + _taskBytes),
                                       TakaoVoiceBytes(_bytesTotal)]
          : LFLSTR(@"Getting the file list.");
      button = LFLSTR(@"Cancel");
      [_modelProgress setDoubleValue:_bytesTotal
          ? (double)(_bytesDone + _taskBytes) / _bytesTotal : 0];
      break;
    case TakaoVoiceModelInstalling:
      status = LFLSTR(@"Checking and installing.");
      busy = YES;
      break;
    case TakaoVoiceModelInstalled: {
      // Just installed: the helper may not have written that it is
      // preparing yet.
      NSDate *written = nil;
      BOOL preparing = TakaoVoiceHelperPreparing(&written);
      if (!preparing && _installedAt && [_installedAt timeIntervalSinceNow] > -30 &&
          (!written || [written compare:_installedAt] == NSOrderedAscending))
        preparing = YES;
      if (preparing) {
        status = LFLSTR(@"Getting ready on this Mac: about a minute or two, "
                        @"the first time only.");
        busy = YES;
        break;
      }
      NSString *models = TakaoVoiceDirectory(@"Models");
      NSDictionary *manifest = [NSJSONSerialization
          JSONObjectWithData:[NSData dataWithContentsOfFile:
              [models stringByAppendingPathComponent:@"manifest.json"]]
              ?: [NSData data]
                     options:0
                       error:NULL];
      NSString *version = [manifest isKindOfClass:[NSDictionary class]]
          ? [manifest objectForKey:@"version"] : nil;
      long long cache = TakaoVoiceEngineCachePath()
          ? TakaoVoiceDirectorySize(TakaoVoiceEngineCachePath()) : 0;
      NSString *size = TakaoVoiceBytes(TakaoVoiceDirectorySize(models) + cache);
      if (cache > 0)
        size = [NSString stringWithFormat:LFLSTR(@"%@ (%@ of it cache)"), size,
                                          TakaoVoiceBytes(cache)];
      status = [NSString stringWithFormat:
          version ? LFLSTR(@"Installed, version %@; %@ on this Mac.")
                  : LFLSTR(@"Installed (a local copy)%@; %@ on this Mac."),
          version ? version : @"", size];
      button = LFLSTR(@"Delete");
      break;
    }
    case TakaoVoiceModelFailed:
      status = [NSString stringWithFormat:
          LFLSTR(@"Download failed: %@ Try again to go on from where it "
                 @"stopped."), _modelError ? _modelError : @""];
      button = LFLSTR(@"Download");
      break;
  }
  [_modelStatus setStringValue:status];
  BOOL spinning = busy;
  [_modelProgress setIndeterminate:spinning];
  if (spinning) [_modelProgress startAnimation:nil];
  else [_modelProgress stopAnimation:nil];
  [_modelProgress setHidden:_modelState != TakaoVoiceModelDownloading && !spinning];
  [_modelButton setHidden:busy];
  // While the helper prepares, look again every two seconds.
  if (busy && _modelState == TakaoVoiceModelInstalled && !_preparingTimer) {
    _preparingTimer = [[NSTimer scheduledTimerWithTimeInterval:2
                                                        target:self
                                                      selector:@selector(_preparingTick:)
                                                      userInfo:nil
                                                       repeats:YES] retain];
  } else if (!(busy && _modelState == TakaoVoiceModelInstalled) && _preparingTimer) {
    [_preparingTimer invalidate];
    [_preparingTimer release];
    _preparingTimer = nil;
  }
  if (button) [_modelButton setTitle:button];
  [self _refit];
}

- (void)_preparingTick:(NSTimer *)timer {
  [self _refreshModel];
}

// A longer status may need another line; the window follows the pane.
- (void)_refit {
  NSView *stack = [[_view subviews] firstObject];
  if (!stack) return;
  [_view layoutSubtreeIfNeeded];
  CGFloat height = ceil([stack fittingSize].height);
  if (fabs(height - NSHeight([_view frame])) < 1) return;
  [_view setFrameSize:NSMakeSize(TakaoFormPaneWidth, height)];
  [[NSNotificationCenter defaultCenter]
      postNotificationName:TakaoVoicePaneDidResizeNotification
                    object:_view];
}

- (void)_fail:(NSString *)message {
  [_session invalidateAndCancel];
  [_session release];
  _session = nil;
  [_modelError release];
  _modelError = [message copy];
  _modelState = TakaoVoiceModelFailed;
  [self _refreshModel];
}

- (IBAction)modelAction:(id)sender {
  switch (_modelState) {
    case TakaoVoiceModelDownloading:
      [_session invalidateAndCancel];
      [_session release];
      _session = nil;
      _modelState = TakaoVoiceModelMissing;
      [self _refreshModel];
      break;
    case TakaoVoiceModelInstalled:
      [self _confirmDelete];
      break;
    case TakaoVoiceModelMissing:
    case TakaoVoiceModelFailed:
      [self _startDownload];
      break;
  }
}

- (void)_startDownload {
  // The zips, then what they unzip to, side by side for a moment.
  NSDictionary *volume = [[NSURL fileURLWithPath:NSHomeDirectory()]
      resourceValuesForKeys:@[ NSURLVolumeAvailableCapacityForImportantUsageKey ]
                      error:NULL];
  long long free = [[volume objectForKey:
      NSURLVolumeAvailableCapacityForImportantUsageKey] longLongValue];
  if (free && free < 3000000000LL) {
    [self _fail:[NSString stringWithFormat:
        LFLSTR(@"it needs about 3 GB free, and this Mac has %@."),
        TakaoVoiceBytes(free)]];
    return;
  }
  [[NSFileManager defaultManager] createDirectoryAtPath:TakaoVoiceDirectory(@"Download")
                            withIntermediateDirectories:YES
                                             attributes:nil
                                                  error:NULL];
  _modelState = TakaoVoiceModelDownloading;
  _bytesDone = _bytesTotal = _taskBytes = 0;
  _fileIndex = 0;
  [self _refreshModel];

  _session = [[NSURLSession
      sessionWithConfiguration:[NSURLSessionConfiguration defaultSessionConfiguration]
                      delegate:self
                 delegateQueue:[NSOperationQueue mainQueue]] retain];
  NSURL *url = [NSURL URLWithString:[TakaoVoiceModelURL
                                        stringByAppendingString:@"manifest.json"]];
  NSURLSession *session = _session;
  [[_session dataTaskWithURL:url
           completionHandler:^(NSData *data, NSURLResponse *response,
                               NSError *error) {
             if (session != _session) return;  // cancelled meanwhile
             NSDictionary *manifest = data
                 ? [NSJSONSerialization JSONObjectWithData:data options:0 error:NULL]
                 : nil;
             NSArray *files = [manifest isKindOfClass:[NSDictionary class]]
                 ? [manifest objectForKey:@"files"] : nil;
             if (![files isKindOfClass:[NSArray class]] || ![files count]) {
               [self _fail:error ? [error localizedDescription]
                                 : LFLSTR(@"the file list could not be read.")];
               return;
             }
             [_manifestData release];
             _manifestData = [data copy];
             [_files release];
             _files = [files retain];
             for (NSDictionary *file in _files)
               _bytesTotal += [[file objectForKey:@"size"] longLongValue];
             [self _nextFile];
           }] resume];
}

- (NSString *)_downloadPath:(NSDictionary *)file {
  return [TakaoVoiceDirectory(@"Download")
      stringByAppendingPathComponent:[[file objectForKey:@"name"] lastPathComponent]];
}

// Checks a downloaded file off the main thread, then goes on or stops.
- (void)_verify:(NSDictionary *)file thenDownloadIfBad:(BOOL)retry {
  NSString *path = [self _downloadPath:file];
  NSURLSession *session = _session;
  dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
    NSString *sha = TakaoVoiceSHA256(path);
    dispatch_async(dispatch_get_main_queue(), ^{
      if (session != _session) return;
      if ([sha isEqualToString:[file objectForKey:@"sha256"]]) {
        _bytesDone += [[file objectForKey:@"size"] longLongValue];
        _taskBytes = 0;
        _fileIndex++;
        [self _nextFile];
      } else if (retry) {
        [[NSFileManager defaultManager] removeItemAtPath:path error:NULL];
        [self _download:file];
      } else {
        [[NSFileManager defaultManager] removeItemAtPath:path error:NULL];
        [self _fail:[NSString stringWithFormat:
            LFLSTR(@"%@ arrived damaged."), [file objectForKey:@"name"]]];
      }
    });
  });
}

- (void)_download:(NSDictionary *)file {
  NSURL *url = [NSURL URLWithString:[TakaoVoiceModelURL
      stringByAppendingString:[file objectForKey:@"name"]]];
  [[_session downloadTaskWithURL:url] resume];
}

- (void)_nextFile {
  if (_fileIndex >= [_files count]) {
    [self _install];
    return;
  }
  NSDictionary *file = [_files objectAtIndex:_fileIndex];
  NSString *path = [self _downloadPath:file];
  NSDictionary *attributes =
      [[NSFileManager defaultManager] attributesOfItemAtPath:path error:NULL];
  // One finished before a cancel or a failure need not come again.
  if ([attributes fileSize] == [[file objectForKey:@"size"] unsignedLongLongValue])
    [self _verify:file thenDownloadIfBad:YES];
  else
    [self _download:file];
  [self _refreshModel];
}

- (void)URLSession:(NSURLSession *)session
                 downloadTask:(NSURLSessionDownloadTask *)task
                 didWriteData:(int64_t)written
            totalBytesWritten:(int64_t)totalWritten
    totalBytesExpectedToWrite:(int64_t)expected {
  if (session != _session) return;
  _taskBytes = totalWritten;
  [self _refreshModel];
}

- (void)URLSession:(NSURLSession *)session
                 downloadTask:(NSURLSessionDownloadTask *)task
    didFinishDownloadingToURL:(NSURL *)location {
  if (session != _session || _fileIndex >= [_files count]) return;
  NSDictionary *file = [_files objectAtIndex:_fileIndex];
  NSInteger code = [(NSHTTPURLResponse *)[task response] statusCode];
  if (code != 200) {
    [self _fail:[NSString stringWithFormat:LFLSTR(@"the server answered %ld."),
                                           (long)code]];
    return;
  }
  // The file is gone once this returns: move it now.
  NSString *path = [self _downloadPath:file];
  [[NSFileManager defaultManager] removeItemAtPath:path error:NULL];
  NSError *error = nil;
  if (![[NSFileManager defaultManager] moveItemAtURL:location
                                               toURL:[NSURL fileURLWithPath:path]
                                               error:&error]) {
    [self _fail:[error localizedDescription]];
    return;
  }
  [self _verify:file thenDownloadIfBad:NO];
}

- (void)URLSession:(NSURLSession *)session
                    task:(NSURLSessionTask *)task
    didCompleteWithError:(NSError *)error {
  if (session != _session || !error) return;
  if ([error code] == NSURLErrorCancelled) return;
  [self _fail:[error localizedDescription]];
}

// Unzips into Models.new and swaps it in whole, so the helper never finds
// half a model.
- (void)_install {
  [_session finishTasksAndInvalidate];
  [_session release];
  _session = nil;
  _modelState = TakaoVoiceModelInstalling;
  [self _refreshModel];
  NSArray *files = [[_files retain] autorelease];
  NSData *manifest = [[_manifestData retain] autorelease];
  dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
    NSFileManager *fm = [NSFileManager defaultManager];
    NSString *download = TakaoVoiceDirectory(@"Download");
    NSString *staging = TakaoVoiceDirectory(@"Models.new");
    NSString *models = TakaoVoiceDirectory(@"Models");
    NSString *failure = nil;
    [fm removeItemAtPath:staging error:NULL];
    [fm createDirectoryAtPath:staging withIntermediateDirectories:YES
                   attributes:nil error:NULL];
    for (NSDictionary *file in files) {
      NSString *name = [[file objectForKey:@"name"] lastPathComponent];
      NSString *path = [download stringByAppendingPathComponent:name];
      if ([[name pathExtension] isEqualToString:@"zip"]) {
        NSTask *task = [NSTask launchedTaskWithLaunchPath:@"/usr/bin/ditto"
                                                arguments:@[ @"-x", @"-k", path, staging ]];
        [task waitUntilExit];
        if ([task terminationStatus] != 0) {
          failure = [NSString stringWithFormat:LFLSTR(@"%@ could not be unzipped."), name];
          break;
        }
      } else if (![fm copyItemAtPath:path
                              toPath:[staging stringByAppendingPathComponent:name]
                               error:NULL]) {
        failure = [NSString stringWithFormat:LFLSTR(@"%@ could not be unzipped."), name];
        break;
      }
    }
    if (!failure) {
      [manifest writeToFile:[staging stringByAppendingPathComponent:@"manifest.json"]
                 atomically:YES];
      // A link (a developer's local copy) goes, not what it points to.
      NSString *old = TakaoVoiceDirectory(@"Models.old");
      [fm removeItemAtPath:old error:NULL];
      if ([[[fm attributesOfItemAtPath:models error:NULL] fileType]
              isEqualToString:NSFileTypeSymbolicLink])
        [fm removeItemAtPath:models error:NULL];
      else
        [fm moveItemAtPath:models toPath:old error:NULL];
      NSError *error = nil;
      if ([fm moveItemAtPath:staging toPath:models error:&error]) {
        [fm removeItemAtPath:old error:NULL];
        [fm removeItemAtPath:download error:NULL];
      } else {
        failure = [error localizedDescription];
      }
    }
    dispatch_async(dispatch_get_main_queue(), ^{
      if (failure) {
        [self _fail:failure];
        return;
      }
      _modelState = TakaoVoiceModelInstalled;
      [_installedAt release];
      _installedAt = TakaoVoiceTellHelperToReload() ? [[NSDate date] retain] : nil;
      [self _refreshModel];
    });
  });
}

// Switching voice input on is when the model is wanted: offer it then,
// rather than let the first take find out it is missing.
- (void)_voiceInputTurnedOn:(NSNotification *)note {
  if (TakaoVoiceModelPresent()) return;
  if (_modelState != TakaoVoiceModelMissing && _modelState != TakaoVoiceModelFailed)
    return;
  NSAlert *alert = [[[NSAlert alloc] init] autorelease];
  [alert setMessageText:LFLSTR(@"Download the voice model now?")];
  [alert setInformativeText:LFLSTR(@"Voice input needs it first: about 1.2 GB "
                                   @"to download. After that, everything runs "
                                   @"on this Mac and nothing you say is uploaded.")];
  [alert addButtonWithTitle:LFLSTR(@"Download")];
  [alert addButtonWithTitle:LFLSTR(@"Later")];
  void (^answer)(NSModalResponse) = ^(NSModalResponse response) {
    if (response == NSAlertFirstButtonReturn &&
        (_modelState == TakaoVoiceModelMissing || _modelState == TakaoVoiceModelFailed))
      [self _startDownload];
  };
  NSWindow *window = [_view window];
  if (window)
    [alert beginSheetModalForWindow:window completionHandler:answer];
  else
    answer([alert runModal]);
}

- (void)_confirmDelete {
  NSAlert *alert = [[[NSAlert alloc] init] autorelease];
  [alert setMessageText:LFLSTR(@"Delete the voice model?")];
  [alert setInformativeText:LFLSTR(@"Voice input stops working until it is "
                                   @"downloaded again.")];
  [alert addButtonWithTitle:LFLSTR(@"Delete")];
  [alert addButtonWithTitle:LFLSTR(@"Cancel")];
  [[[alert buttons] firstObject] setHasDestructiveAction:YES];
  [alert beginSheetModalForWindow:[_view window]
                completionHandler:^(NSModalResponse response) {
                  if (response != NSAlertFirstButtonReturn) return;
                  // A link goes, not what it points to.
                  [[NSFileManager defaultManager]
                      removeItemAtPath:TakaoVoiceDirectory(@"Models")
                                 error:NULL];
                  if (TakaoVoiceEngineCachePath())
                    [[NSFileManager defaultManager]
                        removeItemAtPath:TakaoVoiceEngineCachePath()
                                   error:NULL];
                  [_installedAt release];
                  _installedAt = nil;
                  _modelState = TakaoVoiceModelMissing;
                  TakaoVoiceTellHelperToReload();
                  [self _refreshModel];
                }];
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
  if (_modelStatus) [self _refreshModel];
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
