# Voice input

Hold a chosen modifier key, speak, release: the text appears where the caret is.
Recognition runs on the Mac, with FireRedASR2-AED for speech and FireRedPunc for
punctuation, both on Core ML. Needs macOS 15 (Core ML state and multifunction
models) and Apple silicon (the helper is built for arm64 only, and the encoder
is made for the Neural Engine); elsewhere the feature is hidden
(`ChiaKeyVoiceSupported()`, `TakaoVoiceSupported()`).

## Pieces

| Piece | Where | Does |
| --- | --- | --- |
| `VoiceEngine` | `ChiaKey-Source/Frameworks/BearSparkVoice` | audio → text |
| `voice-cli` | same package | runs the engine on audio files, for testing |
| `BearSparkVoice.app` | same package, built by `Scripts/build-voice-helper.sh` | records while the key is held, runs the engine |
| IME | `Loaders/OSX-IMK/ChiaKeyVoiceInput.h` | watches the key, shows the indicator, inserts the text |

The helper lives in `BearSpark.app/Contents/SharedSupport` and is started by the
input method when voice input is on. The two talk over CFMessagePorts named
after the input method's bundle id (`<id>.voice`, `<id>.voice.ime`).

Settings: `VoiceInputKey` (`off`, `leftCommand` … `fn`) and
`VoiceInputPreferredKey` in the loader's config, set from the General pane.
Models: `~/Library/Application Support/BearSpark/Voice/Models`, downloaded from
the Voice pane (shown there as Model 1, by number, not by name).

**Downloading.** Preferences fetches `manifest.json` from
https://huggingface.co/SEAStudio/FireRedASR2-AED-CoreML, then each file into
`Voice/Download` (one already there with the right size is checked, not fetched
again), checks every SHA-256, unzips into `Voice/Models.new` and swaps it in for
`Models` whole (a symlink there, a developer's local copy, is removed, not its
target). It then sends the helper `reload` (5). The helper never goes online:
on loading it compiles any `.mlpackage` it finds into `.mlmodelc` (about 2.5 s)
and removes the package. The Neural Engine then needs about 90 s the first time,
kept in the helper's cache (`~/Library/Caches/<helper id>`, about 3 GB) until a
system update or new models; 1.5 s after that, reboot included.

The helper writes what it is doing to `Voice/EngineState.plist` (State:
preparing, ready or missing; PID), and the pane shows "getting ready" while
it prepares. After a prepare that made a new cache set, the helper removes the
sets made before it, and those of other system builds (`EngineCache.swift`).
Deleting the model from the pane removes the cache too.

**Microphone permission.** macOS attributes a nested app of the same team to
the outer bundle, so the permission and its `NSMicrophoneUsageDescription`
belong to BearSpark.app (`Takao-Info.plist`), not the helper. Without that key
the helper is killed at its first microphone request.

**Modifier keys.** A flagsChanged event that reaches an input method does not
always carry the left/right device bits; the key code then says which key it
was, and its family flag whether it is down.

## The engine, step by step

1. **Features**: Kaldi fbank, 80 mel bins, on samples at int16 scale, then the
   model's CMVN (`Fbank.swift`). Matches kaldi_native_fbank to about 1e-6 on
   average.
2. **Recognition** (`Recognizer.swift`): the encoder runs on the Neural Engine at a
   fixed length (10, 20, 30 or 60 s, padded and masked); the greedy decoder runs on
   the CPU with its K/V cache in Core ML state. Audio over 60 s is cut at the
   quietest 100 ms between 45 and 55 s into each piece. Output: Simplified
   Chinese, English in capitals, no punctuation.
3. **Punctuation** (`Punctuator.swift`): BERT tokenization, then ，。？！ after
   each token. Each recognized piece is punctuated on its own, and text over 500
   tokens goes through in overlapping windows.
4. **Clean-up** (`TextCleanup.swift`): English casing from
   `DataTables/voice-casing.txt` and `english-words.txt`; OpenCC `s2tw` on the
   dictionaries in `ModulePackages/OVOFHanConvert/OpenCC`, with 臺 written 台;
   `DataTables/voice-replacements.txt` for things said one way and meant
   another or written wrong (賴群主 and live 群組 → LINE 群組, 獵印 → 列印, while 打印 stays;
   English there matches in any case, as a whole word, with or without a
   space next to Han; `Scripts/test-voice-cleanup.sh`); spaces between Han and English or digits, by
   BearSpark's auto-spacing rule, except inside a date or time (2026年12月22日,
   3點15分).
4b. **Numbers** (`ChineseNumbers.swift`, after the user's words): decimals and
   versions (二點零 → 2.0), numbers with 十百千萬 (125), percentages (50%),
   digit runs (0912345678, 2026年), a digit 2–9 before a measure (3 台, 5 分鐘),
   一 only before a unit (1 樓, 1 公斤), clock times (3點半, 下午 2點), a
   letters and numbers in a name or size: a number then one letter together
   (3D, 4K), one or two letters then a number together in capitals (A4, PS5,
   H1N1), a longer word then a number with a space (iPhone 15, USB 3.0); a
   word then one numeral and Chinese is counting (Google 一下, PDF 2 份).
   Ordinals, weekdays, fractions, approximations (三四個) and idioms (三三兩兩,
   千萬, 萬一) stay in Han.
5. **The user's own words** (`PersonalLexicon.swift`): a stretch that reads like
   one of the user's words becomes that word, so a name comes out as they write
   it. Words come from `SmartMandarinUserData.db` (read-only, reread when it
   changes); readings from the active LexiconV2 package's unigrams, each
   character's everyday readings only (within 1.5 log10 of its commonest; 有 as
   ㄧㄡˋ would make 有希望 a name).
   - *Added* words (`user_unigrams`): any exact homophone; three characters or
     more also with other tones, where what was heard is no lexicon word.
   - *Learned* words (two characters or more from the candidate, context and
     bigram caches): only where what was heard is no lexicon word or a rarer
     one, and the stretch cuts through no lexicon word (專案的 keeps 案, though
     the user once picked 按的).

## Models

| File | Size | Runs on |
| --- | --- | --- |
| `FireRedEncoder` | 824 MB (int8 weights) | Neural Engine |
| `FireRedDecoder` | 364 MB (int8 weights) | CPU |
| `FireRedPunc` | about 100 MB (int8 weights) | CPU |

Encoder and decoder are multifunction packages, one function per length
(`f1000` … `f6000`), sharing one copy of the weights. The 10 and 20 s lengths
stay loaded (about 150–250 MB in all); 30 and 60 s are loaded for a take that
needs them and released after it.

The scripts that convert the upstream PyTorch checkpoint live outside the repo for
now (`artifacts/voice-coreml/scripts`).

## Measured (M4 Pro)

| Speech | Waits |
| --- | --- |
| 5–7 s | 0.3–0.4 s |
| 11–13 s | 0.75–0.9 s |
| 38 s | 3.3 s |
| 52 s | 4.1 s |
| 77 s (two pieces) | about 5.5 s |

Clean-up adds 5–30 ms. The Neural Engine compiles each length the first time it is
loaded, 13–25 s apiece; the system keeps the result, so the helper should compile
all of them in the background right after the models arrive (`prepare()`).

## Dead ends

- **GPU**: MPSGraph never finished compiling the full encoder (over 20 minutes).
  Fixed-length one-layer models work on the GPU; the full model does not.
- **Decoder on the Neural Engine**: refused at load (error -14), so it runs on the CPU.
- **Flexible input lengths**: fail on both GPU and Neural Engine; hence the fixed lengths.
- **Punctuation on the GPU**: a new graph for every input length; memory went past 7 GB.
- **coremltools' Python runtime** crashes at random with multifunction stateful
  models; Core ML from Swift does not.
- **ONNX Runtime (sherpa-onnx)**: 2–3 GB resident, growing with audio length, and
  about twice as slow.
- **OpenCC s2twp**: also swaps vocabulary (文件 → 檔案), rewriting what was said.

## Usage statistics

The helper adds each take's counts to
`~/Library/Application Support/BearSpark/Voice/VoiceStats.plist`
(`UsageStats.swift`): characters (a Han character, an English word or a run of
digits is one), takes, seconds of speech and seconds waiting for the text, for
today, this week (from Monday) and all time. Never the text itself.

The Preferences' Voice pane (`TakaoVoice.m`, macOS 15 and later) shows the time
saved against typing 40 characters a minute: characters × 1.5 s, less the
speech and waiting. Reset deletes the file. The pane also holds voice input's
switch and key, moved from General.

