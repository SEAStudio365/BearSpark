//
// OVIMSmartMandarin.cpp
//
// Copyright (c) 2004-2010 The OpenVanilla Project (http://openvanilla.org)
// All rights reserved.
//
// Permission is hereby granted, free of charge, to any person
// obtaining a copy of this software and associated documentation
// files (the "Software"), to deal in the Software without
// restriction, including without limitation the rights to use,
// copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the
// Software is furnished to do so, subject to the following
// conditions:
//
// The above copyright notice and this permission notice shall be
// included in all copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,
// EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES
// OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND
// NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT
// HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY,
// WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
// FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR
// OTHER DEALINGS IN THE SOFTWARE.
//

#include "OVIMSmartMandarin.h"

#include "OVIMMandarinKeyUtils.h"
#include "OVIMMandarinConfig.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <sstream>

//#ifdef OVIMSMARTMANDARIN_USE_SQLITE_CRYPTO
// using namespace std;
// pair<char*, size_t> ObtenirUserDonneCle();
// int sqlite3_rekey(sqlite3 *db, const void *pKey, int nKey);
//#endif

namespace OpenVanilla {

static bool OVIMSmartMandarinShouldCommitShiftedLetter(const OVKey* key) {
  if (!key->isShiftPressed() || key->isCapsLockOn() ||
      key->isDirectTextKey() || key->isCtrlPressed() || key->isOptPressed() ||
      key->isAltPressed() || key->isCommandPressed()) {
    return false;
  }

  unsigned int keyCode = key->keyCode();
  return (keyCode >= 'a' && keyCode <= 'z') ||
         (keyCode >= 'A' && keyCode <= 'Z');
}

// DataTables/emoji-zh-hant.txt and han-compositions.txt, from the generators in
// Scripts/. Both optional: without one, its candidates simply never show.
static void OVIMSmartMandarinLoadCandidateTable(const string& path,
                                                CandidateTable& table) {
  ifstream stream(path.c_str(), ios::in | ios::binary);
  string text((istreambuf_iterator<char>(stream)), istreambuf_iterator<char>());
  table.assignText(text);
}

// rare-readings.txt is keyed by Bopomofo, the lexicon's blocks by the absolute
// order string of their syllable.
static void OVIMSmartMandarinLoadRareReadings(const string& path,
                                              CandidateTable& table) {
  table.clear();
  ifstream stream(path.c_str());
  string line;
  while (getline(stream, line)) {
    if (line.empty() || line[0] == '#') continue;
    size_t tab = line.find('\t');
    if (tab == string::npos) continue;
    BPMF syllable = BPMF::FromComposedString(line.substr(0, tab));
    if (syllable.isEmpty()) continue;
    table.add(syllable.absoluteOrderString(), line.substr(tab + 1));
  }
  table.finish();
}

// english-words.txt lists words under "@<level>" lines; a file without them
// (english-words-supplement.txt) gives every word defaultLevel. Letters only,
// folded to lower case; a word on several lines keeps its lowest level (see
// OVIMSmartMandarin::englishWordLevel()). Optional, like the candidate tables:
// without the files no keys are split. Call words.finish() after the last file.
static void OVIMSmartMandarinLoadEnglishWords(const string& path,
                                              int defaultLevel,
                                              CandidateTable& words) {
  ifstream stream(path.c_str());
  string line;
  int level = defaultLevel;
  char levelText[16];
  snprintf(levelText, sizeof(levelText), "%d", level);
  while (getline(stream, line)) {
    while (line.size() && (line[line.size() - 1] == '\r' ||
                           line[line.size() - 1] == ' '))
      line.erase(line.size() - 1);
    if (line.empty() || line[0] == '#') continue;
    if (line[0] == '@') {
      level = atoi(line.c_str() + 1);
      snprintf(levelText, sizeof(levelText), "%d", level);
      continue;
    }
    bool letters = true;
    for (size_t i = 0; i < line.size() && letters; i++) {
      char c = line[i];
      letters = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
      line[i] = tolower(c);
    }
    if (!letters) continue;
    words.add(line, levelText);
  }
}

// A reading written as Bopomofo syllables joined by '-' (ㄏㄞˊ-ㄇㄢˊ), as the
// lexicon's query string; empty when a syllable does not parse.
static string OVIMSmartMandarinQueryStringForReading(const string& reading) {
  string query;
  size_t from = 0;
  while (from <= reading.size()) {
    size_t to = reading.find('-', from);
    if (to == string::npos) to = reading.size();
    string text = reading.substr(from, to - from);
    BPMF syllable = BPMF::FromComposedString(text);
    if (text.empty() || syllable.isEmpty() || syllable.composedString() != text)
      return string();
    query += syllable.absoluteOrderString();
    from = to + 1;
  }
  return query;
}

// lexicon-patches.txt: corrections kept on top of the lexicon, which comes
// from another project. Tab-separated, # starts a comment:
//   <reading> <word> <score>                    sets or adds a word
//   <reading> <previous> <reading> <word> <score>  sets a bigram; "remove"
//                                                    as the score drops it
// Optional, like the other tables; a line that does not parse is skipped.
static void OVIMSmartMandarinLoadLexiconPatches(const string& path,
                                                LanguageModel* lm) {
  ifstream stream(path.c_str());
  string line;
  while (getline(stream, line)) {
    if (line.size() && line[line.size() - 1] == '\r')
      line.erase(line.size() - 1);
    if (line.empty() || line[0] == '#') continue;
    vector<string> fields;
    size_t from = 0;
    while (from <= line.size()) {
      size_t to = line.find('\t', from);
      if (to == string::npos) to = line.size();
      fields.push_back(line.substr(from, to - from));
      from = to + 1;
    }
    if (fields.size() == 3) {
      string query = OVIMSmartMandarinQueryStringForReading(fields[0]);
      if (query.empty() || fields[1].empty()) continue;
      lm->patchUnigram(query, fields[1], atof(fields[2].c_str()));
    } else if (fields.size() == 5) {
      string previous = OVIMSmartMandarinQueryStringForReading(fields[0]);
      string current = OVIMSmartMandarinQueryStringForReading(fields[2]);
      if (previous.empty() || current.empty()) continue;
      double score = fields[4] == "remove" ? NAN : atof(fields[4].c_str());
      lm->patchBigram(lm->combineBigramQueryString(previous, current),
                      fields[1], fields[3], score);
    }
  }
}

// simplified-characters.txt: one character per line, # starts a comment.
// Optional, like the other tables.
static void OVIMSmartMandarinLoadCharacterList(const string& path,
                                               set<string>& characters) {
  ifstream stream(path.c_str());
  string line;
  while (getline(stream, line)) {
    if (line.size() && line[line.size() - 1] == '\r')
      line.erase(line.size() - 1);
    if (line.empty() || line[0] == '#') continue;
    characters.insert(line);
  }
}

// What a click in the symbol menu sends: private use, so no key types it.
static const unsigned int kOVIMSmartMandarinClickKey = 0xE0F1;

// Marks a punctuation key offers after the lexicon's own, by the key where
// it means the same on every layout, else by the mark it types.
static const CandidateTable& OVIMSmartMandarinSymbols() {
  static const CandidateTable table = [] {
    static const char* const rows[][2] = {
        {"[", "［ ["},      {"]", "］ ]"},     {"{", "{"},
        {"}", "}"},         {"\\", "\\ /"},    {"|", "|"},
        {"，", "《 〈 ＜ <"}, {"。", "… 》 〉 ＞ >"},
        {"：", "； : ;"},   {"；", "： ; :"},
        {"、", "， ‧ “ ” ‘ ’ \" '"},
        {"〈", "《 ＜ <"},  {"〉", "》 ＞ >"},
        {"‘", "`"},         {"’", "'"},        {"＠", "@"},
        {"＃", "#"},        {"＄", "$ ￥ € £"}, {"％", "% ‰ ℃ °"},
        {"︿", "… ^"},      {"＆", "&"},       {"＊", "* × ※ ★"},
        {"＋", "+ = ±"},    {"＝", "= ≠ ≈ ≡"}, {"－", "- _"},
    };
    CandidateTable result;
    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++)
      result.add(rows[i][0], rows[i][1]);
    result.finish();
    return result;
  }();
  return table;
}

// Bracket pairs, opening then closing, as the punctuation keys offer them.
static const char* const kOVIMSmartMandarinBracketPairs[][2] = {
    {"「", "」"}, {"『", "』"}, {"《", "》"}, {"〈", "〉"}, {"【", "】"},
    {"〔", "〕"}, {"｛", "｝"}, {"“", "”"},   {"‘", "’"},   {"﹁", "﹂"},
    {"﹃", "﹄"}, {"（", "）"}, {"︵", "︶"}, {"(", ")"},   {"［", "］"},
    {"︻", "︼"}, {"︽", "︾"}, {"︷", "︸"}, {"︹", "︺"}};

static const size_t kOVIMSmartMandarinBracketPairCount =
    sizeof(kOVIMSmartMandarinBracketPairs) /
    sizeof(kOVIMSmartMandarinBracketPairs[0]);

static const size_t kMaxCommittedOpenings = 8;

// Feeds one character to a stack of opening brackets: an opening one is
// pushed, a closing one pops the innermost of its kind, and the ones above
// it, left open inside it, go too.
static void OVIMSmartMandarinTrackBracket(const string& character,
                                          vector<string>& openings) {
  for (size_t i = 0; i < kOVIMSmartMandarinBracketPairCount; i++) {
    if (character == kOVIMSmartMandarinBracketPairs[i][0]) {
      openings.push_back(character);
      return;
    }
    if (character != kOVIMSmartMandarinBracketPairs[i][1]) continue;
    for (size_t at = openings.size(); at-- > 0;) {
      if (openings[at] == kOVIMSmartMandarinBracketPairs[i][0]) {
        openings.erase(openings.begin() + at, openings.end());
        return;
      }
    }
    return;
  }
}

static string OVIMSmartMandarinClosingBracket(const string& opening) {
  for (size_t i = 0; i < kOVIMSmartMandarinBracketPairCount; i++)
    if (opening == kOVIMSmartMandarinBracketPairs[i][0])
      return kOVIMSmartMandarinBracketPairs[i][1];
  return string();
}

static bool OVIMSmartMandarinReadingShouldComposeAsPassthrough(
    const BopomofoReadingBuffer& reading) {
  BPMF syllable = reading.syllable();
  return syllable.hasConsonant() && !syllable.hasMiddleVowel() &&
         !syllable.hasVowel() && !syllable.hasToneMarker() &&
         !syllable.belongsToZCSRClass();
}

class OVIMSmartMandarinStringFilter : public StringFilter {
 public:
  // hidden: characters no candidate may hold (the simplified-only ones),
  // or null
  OVIMSmartMandarinStringFilter(const string& encoding,
                                OVEncodingService* encodingService,
                                const set<string>* hidden = 0)
      : m_encoding(encoding),
        m_encodingService(encodingService),
        m_hidden(hidden && hidden->size() ? hidden : 0) {}

  virtual bool shouldPass(const string& text) {
    if (m_hidden) {
      vector<string> characters = OVUTF8Helper::SplitStringByCodePoint(text);
      for (size_t i = 0; i < characters.size(); i++)
        if (m_hidden->count(characters[i])) return false;
    }
    if (!m_encodingService) return true;

    return m_encodingService->stringSupportedByEncoding(text, m_encoding);
  }

 protected:
  string m_encoding;
  OVEncodingService* m_encodingService;
  const set<string>* m_hidden;
};

OVIMSmartMandarinContext::OVIMSmartMandarinContext(OVIMSmartMandarin* module)
    : m_module(module),
      m_manjusri(module->m_LM),
      m_cursor(0),
      m_BPMFReading(0),
      m_markMode(false),
      m_markCursor(true),
      m_tabCycleCount(0),
      m_tabCycleAt(0),
      m_tabDigitsFrom(0),
      m_tabNumeralsFrom(0),
      m_mixedASCIIMode(false),
      m_correctedCursor(0) {}

const BopomofoKeyboardLayout*
OVIMSmartMandarinContext::currentKeyboardLayout() {
  const BopomofoKeyboardLayout* layout =
      BopomofoKeyboardLayout::LayoutForName(m_module->m_cfgKeyboardLayout);

  if (!layout) layout = BopomofoKeyboardLayout::StandardLayout();

  return layout;
}

void OVIMSmartMandarinContext::startSession(OVLoaderService* loaderService) {
  m_BPMFReading.setKeyboardLayout(currentKeyboardLayout());
  clearMixedState();
  m_committedOpenings.clear();
  m_manjusri.setPrecedingCharacter(string());
  m_tabCycleCount = 0;
  m_manjusri.clear();
  m_cursor = m_manjusri.cursorLeftBound();
  m_markMode = false;
  m_markCursor = m_cursor;
  m_completions.clear();
  m_completionShiftCyclePending = false;
  m_completionDismissedText.clear();
  m_backtickPending = false;
  m_symbolMenu = false;
#if CHIAKEY_TYPING_LOGS
  m_typingRepairTracker.setLayout(currentKeyboardLayout());
  m_typingRepairTracker.interrupt();
  m_sentenceLogTracker.discarded();
#endif
}

void OVIMSmartMandarinContext::stopSession(OVLoaderService* loaderService) {
  OVBenchmark bench;
  bench.start();

#if CHIAKEY_TYPING_LOGS
  updateTypingRepairSink(loaderService);
  m_typingRepairTracker.interrupt();
  m_module->flushTypingRepairs(false);
  m_sentenceLogTracker.discarded();
  m_module->flushSentenceLog(false);
#endif

  //    loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "Saves user
  //    bigram/candidate override caches" << endl;
  // Forced: this is the last chance before the context goes, which on Windows
  // is every app closing. The 3.5s throttle would drop whatever was learned
  // since the previous save; the dirty check still skips a write when clean.
  if (m_module->m_LM->saveUserBigramCacheAndCandidateOverrideCache(true,
                                                                  true)) {
    // loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "Cache written to disk"
    // << endl;
  }

  bench.stop();
  //    loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "Elapsed time: " <<
  //    bench.elapsedSeconds() << endl;
}

void OVIMSmartMandarinContext::clear(OVLoaderService* loaderService) {
  // OV's default implementation of clear is startSession + stopSession, which
  // in our case will be very slow, so the cut.

  m_BPMFReading.setKeyboardLayout(currentKeyboardLayout());
  clearMixedState();
  m_committedOpenings.clear();
  m_manjusri.setPrecedingCharacter(string());
  m_tabCycleCount = 0;
  m_manjusri.clear();
  m_cursor = m_manjusri.cursorLeftBound();
  m_markMode = false;
  m_markCursor = m_cursor;
  m_completions.clear();
  m_completionShiftCyclePending = false;
  m_completionDismissedText.clear();
  m_backtickPending = false;
  m_symbolMenu = false;
#if CHIAKEY_TYPING_LOGS
  m_typingRepairTracker.setLayout(currentKeyboardLayout());
  m_typingRepairTracker.interrupt();
  m_sentenceLogTracker.discarded();
#endif
}

#if CHIAKEY_TYPING_LOGS
void OVIMSmartMandarinContext::updateSentenceLogSink(
    OVLoaderService* loaderService) {
  const bool secure = loaderService->secureInputMode();
  if (m_module->m_cfgTypingSentenceLog && secure) m_sentenceLogTracker.taint();
  const bool track = m_module->m_cfgTypingSentenceLog && !secure;
  m_sentenceLogTracker.setSink(track ? &m_module->m_sentenceRecords : 0);
}

bool OVIMSmartMandarinContext::updateTypingRepairSink(
    OVLoaderService* loaderService) {
  const bool secure = loaderService->secureInputMode();
  if (m_module->m_cfgTypingRepairLog && secure)
    m_typingRepairTracker.taint();
  else if (m_BPMFReading.isEmpty())
    m_typingRepairTracker.clearTaint();
  const bool track = m_module->m_cfgTypingRepairLog && !secure;
  m_typingRepairTracker.setSink(track ? &m_module->m_typingRepairCounts : 0);
  return track;
}
#endif

void OVIMSmartMandarinContext::refreshPhraseCompletion(
    OVTextBuffer* composingText, OVCandidateService* candidateService,
    OVLoaderService* loaderService) {
  m_completions.clear();
  m_completionShiftCyclePending = false;
  m_completionIndex = 0;
  const bool ghost = m_module->m_cfgPhraseCompletionGhostText;
  if (ghost) composingText->setGhostText(string());
  // while Tab shows the last block as keys or a reading, the composed text
  // is not what is on screen
  if (m_tabCycleCount) return;
  // nor while the keys being typed show as English (我apple)
  if (m_mixedASCIIMode) return;
  if (!m_phraseCompletionEnabled || m_markMode ||
      m_cursor != m_manjusri.cursorRightBound() ||
      composingText->isEmpty()) return;
  string text = m_manjusri.composedString() + m_BPMFReading.composedString();
  if (text == m_completionDismissedText) return;
  m_completionDismissedText.clear();
  OVIMSmartMandarinStringFilter filter(
      m_module->m_cfgUseCharactersSupportedByEncoding,
      loaderService->encodingService());
  m_completions = m_manjusri.phraseCompletions(&filter, m_BPMFReading.syllable());
  if (m_completions.empty()) return;
  if (ghost) {
    composingText->setGhostText(m_completions[0].suffix);
    return;
  }
  OVOneDimensionalCandidatePanel* panel =
      candidateService->useHorizontalCandidatePanel();
  panel->reset();
  vector<string> suffixes;
  for (const PhraseCompletion& completion : m_completions)
    suffixes.push_back(m_BPMFReading.isEmpty() ? completion.suffix
                                               : completion.phrase.current);
  panel->candidateList()->setCandidates(suffixes);
  panel->setCandidatesPerPage(3);
  // No digit bindings: numbers must continue to act as phonetic tone keys.
  OVKeyVector empty;
  panel->setCandidateKeys(empty);
  panel->setNextPageKeys(empty);
  panel->setPreviousPageKeys(empty);
  panel->setNextCandidateKeys(empty);
  panel->setPreviousCandidateKeys(empty);
  panel->setChooseHighlightedCandidateKeys(
      OVKeyVector(1, loaderService->makeOVKey(OVKeyCode::Tab)));
  panel->setCancelKeys(OVKeyVector(1, loaderService->makeOVKey(OVKeyCode::Esc)));
  panel->setPrompt("TAB選取，shift+TAB切換");
  panel->show();
  panel->yieldToCandidateEventHandler();
  panel->updateDisplay();
}

void OVIMSmartMandarinContext::refreshComposingText(
    OVTextBuffer* composingText) {
  composingText->setText(m_manjusri.composedString());
  composingText->setCursorPosition(m_manjusri.characterOffsetForCursor(m_cursor));
  composingText->setWordSegments(m_manjusri.wordSegments());
  composingText->updateDisplay();
}

static const size_t kTabDigitsEntry = (size_t)-1;
// m_tabNumerals[i] is entry kTabNumeralEntry - i.
static const size_t kTabNumeralEntry = (size_t)-2;
static const size_t kTabNumeralEntryCount = 3;

static bool OVIMSmartMandarinIsTabNumeralEntry(size_t entry) {
  return entry <= kTabNumeralEntry &&
         entry > kTabNumeralEntry - kTabNumeralEntryCount;
}

// A number read out in Chinese numerals: 2026 as 兩千零二十六, or with
// financial characters as 貳仟零貳拾陸. One 零 stands for each run of zeros
// between digits (10005 一萬零五, 102003000 一億零兩百萬三千 -- a group's
// trailing zeros are not read). Ten leads as 十 (12 十二, but 112 一百一十二);
// 2 is 兩 before 千 and 百 and as a whole 萬, 億 or 兆 group (兩萬, 十二萬).
static string OVIMSmartMandarinReadNumber(const string& digits,
                                          bool financial) {
  static const char* const kPlainDigits[] = {"零", "一", "二", "三", "四",
                                             "五", "六", "七", "八", "九"};
  static const char* const kFinancialDigits[] = {"零", "壹", "貳", "參", "肆",
                                                 "伍", "陸", "柒", "捌", "玖"};
  static const char* const kPlainUnits[] = {"千", "百", "十", ""};
  static const char* const kFinancialUnits[] = {"仟", "佰", "拾", ""};
  static const char* const kGroups[] = {"", "萬", "億", "兆"};

  size_t groups = (digits.size() + 3) / 4;
  string padded = string(groups * 4 - digits.size(), '0') + digits;
  string result;
  bool started = false;
  bool zero = false;
  for (size_t g = 0; g < groups; g++) {
    string group = padded.substr(g * 4, 4);
    size_t groupUnit = groups - 1 - g;
    if (group == "0000") {
      if (started) zero = true;
      continue;
    }
    for (size_t p = 0; p < 4; p++) {
      int value = group[p] - '0';
      if (!value) {
        if (started) zero = true;
        continue;
      }
      if (zero) result += "零";
      zero = false;
      if (financial)
        result += kFinancialDigits[value];
      else if (value == 2 && (p < 2 || (group == "0002" && groupUnit)))
        result += "兩";
      else if (!(value == 1 && p == 2 && !started))
        result += kPlainDigits[value];
      result += financial ? kFinancialUnits[p] : kPlainUnits[p];
      started = true;
    }
    result += kGroups[groupUnit];
    zero = false;
  }
  return started ? result : string("零");
}

// What Tab offers for a run of digits: digit by digit (二〇二六), read out
// (兩千零二十六) and financial (貳仟零貳拾陸), each once. A number with a
// leading zero (0912) or past 兆 (16 digits) is offered digit by digit only.
static vector<string> OVIMSmartMandarinChineseNumerals(const string& digits) {
  static const char* const kDigits[] = {"〇", "一", "二", "三", "四",
                                        "五", "六", "七", "八", "九"};
  vector<string> result;
  if (digits.empty()) return result;
  string plain;
  for (size_t i = 0; i < digits.size(); i++) {
    if (digits[i] < '0' || digits[i] > '9') return result;
    plain += kDigits[digits[i] - '0'];
  }
  result.push_back(plain);
  if ((digits[0] == '0' && digits.size() > 1) || digits.size() > 16)
    return result;
  string readings[] = {OVIMSmartMandarinReadNumber(digits, false),
                       OVIMSmartMandarinReadNumber(digits, true)};
  for (size_t i = 0; i < 2; i++)
    if (find(result.begin(), result.end(), readings[i]) == result.end())
      result.push_back(readings[i]);
  return result;
}

// Candidates on a page of the candidate window, as handleKey sets it up.
size_t OVIMSmartMandarinContext::candidatesPerPage() {
  if (m_module->m_cfgCandidateSelectionKeys.size())
    return m_module->m_cfgCandidateSelectionKeys.size();
  const BopomofoKeyboardLayout* layout =
      BopomofoKeyboardLayout::LayoutForName(m_module->m_cfgKeyboardLayout);
  if (layout == BopomofoKeyboardLayout::HsuLayout() ||
      layout == BopomofoKeyboardLayout::ETen26Layout())
    return 8;
  return 9;
}

// Shows the next of the last block's Tab entries. False when there is none
// left (or none at all): the caller opens the candidate window instead.
bool OVIMSmartMandarinContext::cycleWithTab(OVTextBuffer* composingText) {
  if (!m_tabCycleCount) {
    // The block the candidate window would open on, with the same list.
    size_t candidateCursor = m_cursor;
    if (!m_module->m_cfgCandidateCursorAtEndOfTargetBlock &&
        candidateCursor == m_manjusri.cursorRightBound())
      candidateCursor--;
    vector<string> candidates = collectCandidatesAt(candidateCursor);
    m_compositionLengths.clear();
    size_t count = m_manjusri.accessoryCandidateCount();
    if (count > candidates.size()) count = 0;
    size_t firstAccessory = candidates.size() - count;
    m_tabDigits = mixedAlphanumericActive()
                      ? m_manjusri.trailingDigitKeys(currentKeyboardLayout(),
                                                     &m_tabDigitsFrom)
                      : string();

    // The number in Chinese numerals: of the digit run, or else of the
    // digits that typed the last block (巴 as 18), right after those keys.
    string numeralDigits = m_tabDigits;
    m_tabNumeralsFrom = m_tabDigitsFrom;
    if (numeralDigits.empty()) {
      numeralDigits = m_manjusri.lastBlockDigits(currentKeyboardLayout());
      m_tabNumeralsFrom = m_manjusri.cursorRightBound() - 1;
    }
    m_tabNumerals = OVIMSmartMandarinChineseNumerals(numeralDigits);
    bool numeralsPending = m_tabNumerals.size() > 0;

    m_tabCycleEntries.clear();
    if (m_tabDigits.size()) {
      // Digits typed as digits already show as themselves (2026).
      vector<string> chars =
          OVUTF8Helper::SplitStringByCodePoint(m_manjusri.composedString());
      size_t from = min(m_manjusri.characterOffsetForCursor(m_tabDigitsFrom),
                        chars.size());
      string shownTail;
      for (size_t i = from; i < chars.size(); i++) shownTail += chars[i];
      if (shownTail != m_tabDigits)
        m_tabCycleEntries.push_back(kTabDigitsEntry);
      for (size_t i = 0; i < m_tabNumerals.size(); i++)
        m_tabCycleEntries.push_back(kTabNumeralEntry - i);
      numeralsPending = false;
    }
    for (size_t i = firstAccessory; i < candidates.size(); i++)
      if (i == m_manjusri.keysCandidateIndex() ||
          m_module->m_cfgTabCycleShowsReading) {
        m_tabCycleEntries.push_back(i);
        if (numeralsPending && i == m_manjusri.keysCandidateIndex()) {
          for (size_t n = 0; n < m_tabNumerals.size(); n++)
            m_tabCycleEntries.push_back(kTabNumeralEntry - n);
          numeralsPending = false;
        }
      }
    if (numeralsPending)
      for (size_t n = 0; n < m_tabNumerals.size(); n++)
        m_tabCycleEntries.push_back(kTabNumeralEntry - n);
    const string& shown = m_manjusri.composedString();
    size_t pageEnd = min(firstAccessory, candidatesPerPage());
    for (size_t i = 0; i < pageEnd; i++) {
      size_t end;
      if (m_manjusri.composedStringWithCandidate(i, &end) != shown)
        m_tabCycleEntries.push_back(i);
    }
    if (m_tabCycleEntries.empty()) return false;
    m_tabCycleCount = m_tabCycleEntries.size();
    m_tabCycleAt = 0;
  } else if (++m_tabCycleAt >= m_tabCycleCount) {
    m_tabCycleCount = 0;
    refreshComposingText(composingText);
    return false;
  }

  size_t entry = m_tabCycleEntries[m_tabCycleAt];
  if (entry == kTabDigitsEntry || OVIMSmartMandarinIsTabNumeralEntry(entry)) {
    bool digits = entry == kTabDigitsEntry;
    const string& shown =
        digits ? m_tabDigits : m_tabNumerals[kTabNumeralEntry - entry];
    vector<string> chars =
        OVUTF8Helper::SplitStringByCodePoint(m_manjusri.composedString());
    size_t from = min(m_manjusri.characterOffsetForCursor(
                          digits ? m_tabDigitsFrom : m_tabNumeralsFrom),
                      chars.size());
    string text;
    for (size_t i = 0; i < from; i++) text += chars[i];
    text += shown;
    composingText->setText(text);
    composingText->setCursorPosition(
        from + OVUTF8Helper::SplitStringByCodePoint(shown).size());
    composingText->setWordSegments(vector<pair<size_t, size_t> >());
    composingText->updateDisplay();
    return true;
  }
  size_t end;
  composingText->setText(m_manjusri.composedStringWithCandidate(entry, &end));
  composingText->setCursorPosition(end);
  composingText->setWordSegments(vector<pair<size_t, size_t> >());
  composingText->updateDisplay();
  return true;
}

// Tab at the end: the next Tab entry, or the candidate window once there is
// none left, opened as Down opens it.
bool OVIMSmartMandarinContext::cycleWithTabOrOpenWindow(
    OVTextBuffer* readingText, OVTextBuffer* composingText,
    OVCandidateService* candidateService, OVLoaderService* loaderService) {
  // a completion drawn for the text Tab is about to swap out is stale
  m_completions.clear();
  composingText->setGhostText(string());
  if (cycleWithTab(composingText)) return true;
  OVKey down = loaderService->makeOVKey(OVKeyCode::Down);
  return handleKey(&down, readingText, composingText, candidateService,
                   loaderService);
}

// Ends a Tab cycle, choosing the entry it shows.
void OVIMSmartMandarinContext::finishTabCycle(
    OVTextBuffer* readingText, OVTextBuffer* composingText,
    OVCandidateService* candidateService, OVLoaderService* loaderService) {
  size_t at = m_tabCycleAt;
  size_t count = m_tabCycleCount;
  m_tabCycleCount = 0;
  if (at >= count) return;
  size_t entry = m_tabCycleEntries[at];
  bool digits = entry == kTabDigitsEntry;
  if (!digits && !OVIMSmartMandarinIsTabNumeralEntry(entry)) {
    candidateSelected(candidateService, string(), entry, readingText,
                      composingText, loaderService);
    return;
  }

  // The digit run becomes its digits, or the number its numerals, one
  // passthru per character like any number.
  OVIMSmartMandarinStringFilter filter(
      m_module->m_cfgUseCharactersSupportedByEncoding,
      loaderService->encodingService(), m_module->hiddenCharacters());
  size_t from = digits ? m_tabDigitsFrom : m_tabNumeralsFrom;
  vector<string> chars = OVUTF8Helper::SplitStringByCodePoint(
      digits ? m_tabDigits : m_tabNumerals[kTabNumeralEntry - entry]);
  for (size_t i = m_manjusri.cursorRightBound(); i > from; i--)
    m_manjusri.deleteAt(from, &filter);
  m_cursor = from;
  for (size_t i = 0; i < chars.size(); i++)
    if (m_manjusri.insertAt(m_cursor, string("_passthru_") + chars[i] + " ",
                            &filter))
      m_cursor++;
  m_manjusri.update();
  m_manjusri.forgetKeysCandidate();
  refreshComposingText(composingText);
}

// Commits the head of the composing text once it outgrows the configured
// buffer size.
void OVIMSmartMandarinContext::popOverflowingComposition(
    OVTextBuffer* composingText, OVLoaderService* loaderService) {
  if (m_BPMFReading.isEmpty() &&
      m_manjusri.cursorRightBound() >
          (m_module->m_cfgComposingTextBufferSize + 1) /* 31 */) {
    // loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "popping" << endl;

    string popped;
    string nextComposed;
    bool continuePop;

    // we need to pop up the half-width spaces that come after the popped-up
    // chars, otherwise some Windows app (e.g. Outlook Express) will act with
    // quirks (e.g. repeated commit of present composing buffer)
    do {
      continuePop = false;
#if CHIAKEY_TYPING_LOGS
      const SentenceWords before = m_manjusri.onScreenWords();
#endif
      pair<bool, string> shifted = m_manjusri.shift();
      if (!shifted.first) break;
      popped += shifted.second;
#if CHIAKEY_TYPING_LOGS
      if (before.size()) {
        SentenceWord head = before[0];
        head.text = shifted.second;
        m_sentenceLogTracker.shifted(head);
      }
#endif
      if (m_cursor != m_manjusri.cursorLeftBound()) {
        // The cursor counts blocks; a space auto spacing added before the
        // shifted text is not one.
        const size_t shiftedLength =
            OVUTF8Helper::SplitStringByCodePoint(shifted.second).size() -
            (m_manjusri.lastShiftAddedSpace() ? 1 : 0);
        const size_t cursorOffset = m_cursor - m_manjusri.cursorLeftBound();
        m_cursor = shiftedLength >= cursorOffset ? m_manjusri.cursorLeftBound()
                                                 : m_cursor - shiftedLength;
      }
      m_manjusri.update();
      m_manjusri.logStats(loaderService);

      nextComposed = m_manjusri.plainComposedString();
      if (nextComposed.size()) {
        if (nextComposed[0] == ' ') {
          continuePop = true;
        }
      }
    } while (continuePop);

    composingText->setText(popped);
    composingText->commitAsTextSegment();
  }
}

#pragma mark - Mixed alphanumeric input

// Only layouts where each key fills one fixed slot can tell "one syllable"
// from "several keys" by comparing key sequences; Hsu and ETen26 reuse keys
// across slots, and Pinyin has no slots at all.
bool OVIMSmartMandarinContext::mixedAlphanumericActive() {
  if (!m_module->m_cfgMixedAlphanumericalEnabled) return false;
  const BopomofoKeyboardLayout* layout = currentKeyboardLayout();
  return layout == BopomofoKeyboardLayout::StandardLayout() ||
         layout == BopomofoKeyboardLayout::ETenLayout() ||
         layout == BopomofoKeyboardLayout::IBMLayout();
}

// Keys stay Bopomofo only while the reading, read back as keys, is exactly
// what was typed. A key that overwrites a filled slot or arrives out of slot
// order turns the whole run into ASCII.
void OVIMSmartMandarinContext::appendMixedCharacter(char c, bool forceASCII) {
  m_mixedASCIIBuffer += c;
  m_mixedASCIIForced.push_back(forceASCII);
  if (m_mixedASCIIMode) return;

  bool phonetic = !forceASCII && m_BPMFReading.isValidKey(c);
  if (phonetic) {
    m_BPMFReading.combineKey(c);
    BPMF syllable = m_BPMFReading.syllable();
    // A tone with nothing before it is a digit (3, 4, 6 and 7 on Standard).
    phonetic = (syllable.hasConsonant() || syllable.hasMiddleVowel() ||
                syllable.hasVowel()) &&
               m_BPMFReading.keyboardLayout()->keySequenceFromSyllable(
                   syllable) == m_mixedASCIIBuffer;
  }
  if (!phonetic) {
    m_mixedASCIIMode = true;
    m_BPMFReading.clear();
  }
}

// A toned reading that is no word (ui3, ㄧㄛˇ) has just turned the run into
// English. Without mixed input the reading stays and the next key overwrites
// its slot, so ui3 then . reads ㄧㄡˇ, 有; this keeps that fix. The key has to
// replace a consonant, medial or vowel already typed, keeping the tone, and
// the result has to be a word: anything else (ui3.js, v2.0) stays English.
bool OVIMSmartMandarinContext::correctMistypedReading(char c,
                                                       StringFilter* filter) {
  if (!m_mixedASCIIMode || m_mixedASCIIBuffer.size() < 2) return false;
  for (size_t i = 0; i < m_mixedASCIIForced.size(); i++)
    if (m_mixedASCIIForced[i]) return false;

  const BopomofoKeyboardLayout* layout = currentKeyboardLayout();
  BopomofoReadingBuffer reading(layout);
  const string& raw = m_mixedASCIIBuffer;
  for (size_t i = 0; i < raw.size(); i++) {
    if (!reading.isValidKey(raw[i])) return false;
    // Only the last key may be the tone.
    if (reading.hasToneMarker()) return false;
    reading.combineKey(raw[i]);
  }
  BPMF typed = reading.syllable();
  if (!typed.hasToneMarker() ||
      !(typed.hasConsonant() || typed.hasMiddleVowel() || typed.hasVowel()) ||
      layout->keySequenceFromSyllable(typed) != raw)
    return false;

  if (!reading.isValidKey(c)) return false;
  reading.combineKey(c);
  BPMF corrected = reading.syllable();
  if (corrected == typed ||
      corrected.toneMarkerComponent() != typed.toneMarkerComponent() ||
      corrected.hasConsonant() != typed.hasConsonant() ||
      corrected.hasMiddleVowel() != typed.hasMiddleVowel() ||
      corrected.hasVowel() != typed.hasVowel())
    return false;

  if (OVIMSmartMandarinReadingShouldComposeAsPassthrough(reading) ||
      !m_module->m_LM->isInDictionary(corrected.absoluteOrderString(), true,
                                      filter))
    return false;

  if (!m_manjusri.insertAt(m_cursor, corrected.absoluteOrderString(), filter))
    return false;
  m_cursor++;
  m_correctedKeys = raw + c;
  m_correctedCursor = m_cursor;
  clearMixedState();
  return true;
}

void OVIMSmartMandarinContext::rebuildMixedState() {
  string raw = m_mixedASCIIBuffer;
  vector<bool> forced = m_mixedASCIIForced;
  bool wasASCII = m_mixedASCIIMode;
  clearMixedState();
  for (size_t i = 0; i < raw.size(); i++)
    appendMixedCharacter(raw[i], forced[i]);

  // A tone key ends a reading; one left in the buffer was not a word.
  if (wasASCII && !m_mixedASCIIMode && m_BPMFReading.hasToneMarker()) {
    m_mixedASCIIMode = true;
    m_BPMFReading.clear();
  }
}

bool OVIMSmartMandarinContext::mixedReadingIsComposable(StringFilter* filter) {
  if (m_mixedASCIIMode || m_BPMFReading.isEmpty()) return false;
  if (OVIMSmartMandarinReadingShouldComposeAsPassthrough(m_BPMFReading))
    return false;
  return m_module->m_LM->isInDictionary(
      m_BPMFReading.syllable().absoluteOrderString(), true, filter);
}

// An ASCII run that is a number and then a reading (3x.6, or 3wu0 and Space)
// is the number as typed followed by the word: 3樓, 3天. The number ends at the
// first key that is not a digit. Space finishes only readings of two keys or
// more, so 5g and 3m stay as typed.
bool OVIMSmartMandarinContext::composeAfterLeadingDigits(
    StringFilter* filter, bool finishedBySpace) {
  string raw = m_mixedASCIIBuffer;
  vector<bool> forced = m_mixedASCIIForced;
  size_t digits = 0;
  while (digits < raw.size() && raw[digits] >= '0' && raw[digits] <= '9')
    digits++;
  if (!m_mixedASCIIMode || digits == 0 || digits == raw.size()) return false;
  if (finishedBySpace && raw.size() - digits < 2) return false;

  clearMixedState();
  for (size_t i = digits; i < raw.size(); i++)
    appendMixedCharacter(raw[i], forced[i]);
  bool composable =
      !m_mixedASCIIMode &&
      m_BPMFReading.hasToneMarker() != finishedBySpace &&
      mixedReadingIsComposable(filter);
  if (!composable) {
    clearMixedState();
    m_mixedASCIIBuffer = raw;
    m_mixedASCIIForced = forced;
    m_mixedASCIIMode = true;
    return false;
  }

  string reading = m_BPMFReading.syllable().absoluteOrderString();
  for (size_t i = 0; i < digits; i++) {
    string query = string("_passthru_") + raw[i] + " ";
    if (m_manjusri.insertAt(m_cursor, query, filter)) m_cursor++;
  }
  if (m_manjusri.insertAt(m_cursor, reading, filter)) m_cursor++;
  clearMixedState();
  return true;
}

// An ASCII run that is an English word and then a reading (iphone283, or
// iphoneru8 and Space) is the word as typed followed by the Chinese word:
// iphone打, iphone家. The word, three letters or more, has to be in
// m_englishWords; where the keys split more than one way, the most common
// word wins, then the longer one. Left as typed when the keys before a tone
// already spell a word (room4). A reading finished by Space needs a letter
// key and another key: English typed in full (teamwork) is never cut, nor a
// name with a number (covid19).
bool OVIMSmartMandarinContext::composeAfterLeadingWord(StringFilter* filter,
                                                       bool finishedBySpace) {
  static const size_t kMinWordLength = 3;
  const CandidateTable& words = m_module->m_englishWords;
  const string raw = m_mixedASCIIBuffer;
  const vector<bool> forced = m_mixedASCIIForced;
  // Shifted letters then only unshifted keys: the change of case marks where
  // an acronym ends (AI工, PM會), whether or not it is a word. The rest still
  // has to spell one syllable, which Zoom's oom never does.
  size_t capitals = 0;
  while (capitals < raw.size() && forced[capitals] && isalpha(raw[capitals]))
    capitals++;
  for (size_t i = capitals; i < raw.size() && capitals; i++)
    if (forced[i]) capitals = 0;
  if (capitals == raw.size()) capitals = 0;
  if (!m_mixedASCIIMode ||
      (!capitals && (words.empty() || raw.size() < kMinWordLength + 2)))
    return false;

  string folded = raw;
  for (size_t i = 0; i < folded.size(); i++) folded[i] = tolower(folded[i]);
  if (!capitals && words.contains(finishedBySpace
                                   ? folded
                                   : folded.substr(0, folded.size() - 1)))
    return false;

  const BopomofoKeyboardLayout* layout = currentKeyboardLayout();
  size_t best = 0;
  int bestLevel = 0;
  string bestReading;
  for (size_t split = 1; split < raw.size(); split++) {
    char c = folded[split - 1];
    if (c < 'a' || c > 'z') break;
    bool acronym = split == capitals;
    int level = -1;  // an acronym's edge comes before any word
    if (!acronym) {
      if (split < kMinWordLength) continue;
      level = m_module->englishWordLevel(folded.substr(0, split));
      if (level < 0) continue;
    }
    // Later splits are longer, so a tie goes to them.
    if (best && level > bestLevel) continue;

    bool letterKey = false, otherKey = false, forcedKey = false;
    for (size_t i = split; i < raw.size(); i++) {
      forcedKey = forcedKey || forced[i];
      if (folded[i] >= 'a' && folded[i] <= 'z')
        letterKey = true;
      else
        otherKey = true;
    }
    if (forcedKey ||
        (finishedBySpace && !acronym && !(letterKey && otherKey)))
      continue;

    // Typed as mixed input types a syllable: each key fills its own slot.
    BopomofoReadingBuffer reading(layout);
    bool spelled = true;
    for (size_t i = split; i < raw.size() && spelled; i++) {
      if (!reading.isValidKey(raw[i]) || reading.hasToneMarker()) {
        spelled = false;
        break;
      }
      reading.combineKey(raw[i]);
      BPMF syllable = reading.syllable();
      spelled = (syllable.hasConsonant() || syllable.hasMiddleVowel() ||
                 syllable.hasVowel()) &&
                layout->keySequenceFromSyllable(syllable) ==
                    raw.substr(split, i - split + 1);
    }
    if (!spelled || reading.hasToneMarker() == finishedBySpace ||
        OVIMSmartMandarinReadingShouldComposeAsPassthrough(reading))
      continue;
    string query = reading.syllable().absoluteOrderString();
    if (!m_module->m_LM->isInDictionary(query, true, filter)) continue;

    best = split;
    bestLevel = level;
    bestReading = query;
  }
  if (!best) return false;

  for (size_t i = 0; i < best; i++) {
    string query = string("_passthru_") + raw[i] + " ";
    if (m_manjusri.insertAt(m_cursor, query, filter)) m_cursor++;
  }
  if (m_manjusri.insertAt(m_cursor, bestReading, filter)) m_cursor++;
  clearMixedState();
  return true;
}

// One passthru node per character keeps the composing cursor in step with
// the text it shows.
void OVIMSmartMandarinContext::flushMixedASCII(bool appendSpace,
                                               StringFilter* filter) {
  for (size_t i = 0; i < m_mixedASCIIBuffer.size(); i++) {
    string query = string("_passthru_") + m_mixedASCIIBuffer[i] + " ";
    if (m_manjusri.insertAt(m_cursor, query, filter)) m_cursor++;
  }
  if (appendSpace &&
      m_manjusri.insertAt(m_cursor, "_passthru_space ", filter))
    m_cursor++;
  clearMixedState();
}

void OVIMSmartMandarinContext::clearMixedState() {
  m_mixedASCIIBuffer.clear();
  m_mixedASCIIForced.clear();
  m_mixedASCIIMode = false;
  m_BPMFReading.clear();
}

void OVIMSmartMandarinContext::finishMixedEdit(OVTextBuffer* readingText,
                                               OVTextBuffer* composingText,
                                               bool commitNow,
                                               OVLoaderService* loaderService) {
  m_manjusri.update();
  m_manjusri.logStats(loaderService);
  if (m_cursor < m_manjusri.cursorLeftBound())
    m_cursor = m_manjusri.cursorLeftBound();
  if (m_cursor > m_manjusri.cursorRightBound())
    m_cursor = m_manjusri.cursorRightBound();

  readingText->setText(m_mixedASCIIMode ? m_mixedASCIIBuffer
                                        : m_BPMFReading.composedString());
  readingText->updateDisplay();

  if (commitNow) {
    vector<string> textSegments = m_manjusri.composedStringAsTextSegments();
    for (vector<string>::const_iterator tsiter = textSegments.begin();
         tsiter != textSegments.end(); ++tsiter) {
      composingText->setText(*tsiter);
      composingText->commitAsTextSegment();
    }
    m_manjusri.clear();
    m_cursor = m_manjusri.cursorLeftBound();
    m_markMode = false;
    m_markCursor = m_cursor;
    return;
  }

  composingText->clear();
  popOverflowingComposition(composingText, loaderService);
  refreshComposingText(composingText);
}

// Returns true when the key has been fully handled here; otherwise the
// regular key handling runs, with any ASCII run already flushed.
bool OVIMSmartMandarinContext::handleMixedAlphanumericKey(
    OVKey* key, OVTextBuffer* readingText, OVTextBuffer* composingText,
    OVLoaderService* loaderService) {
  if (!mixedAlphanumericActive()) {
    if (m_mixedASCIIMode || m_mixedASCIIBuffer.size()) clearMixedState();
    return false;
  }

  // The regular path may have composed or cleared the reading since.
  if (!m_mixedASCIIMode && m_BPMFReading.isEmpty()) clearMixedState();

  OVIMSmartMandarinStringFilter filter(
      m_module->m_cfgUseCharactersSupportedByEncoding,
      loaderService->encodingService(), m_module->hiddenCharacters());
  bool pending = m_mixedASCIIBuffer.size() > 0;
  bool modified = key->isCtrlPressed() || key->isOptPressed() ||
                  key->isAltPressed() || key->isCommandPressed() ||
                  key->isCapsLockOn() || key->isNumLockOn() ||
                  key->isDirectTextKey();
  unsigned int keyCode = key->keyCode();
  string received = key->receivedString();

  if (!modified && received.size() == 1 && received[0] > ' ' &&
      received[0] <= '~') {
    char c = received[0];
    bool isLetter = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
    // A shifted letter is English on purpose; its case follows the existing
    // ShiftKeyAlwaysCommitUppercaseCharacters setting.
    bool forceASCII = (c >= 'A' && c <= 'Z') ||
                      (isLetter && key->isShiftPressed());
    if (isLetter && key->isShiftPressed())
      c = m_module->m_cfgShiftKeyAlwaysCommitUppercaseCharacters ? toupper(c)
                                                                  : tolower(c);
    bool phoneticCandidate = !forceASCII && m_BPMFReading.isValidKey(c);
    // Outside a run punctuation keeps its usual meaning. A shifted letter
    // starts one, so a capitalized word splits from the syllable after it
    // (Zoom會) as a lowercase one does.
    if (!pending && !phoneticCandidate && !(isLetter && forceASCII))
      return false;

    // Shifted letters on their own then an unshifted key: only one capital
    // with lowercase after it is a word (Zoom, Google). An acronym (AI, ISO)
    // or a capital before a digit (M3) goes out as typed, and the key starts
    // a run of its own, as it did before a shifted letter could start one.
    if (pending && !forceASCII && m_mixedASCIIMode &&
        (m_mixedASCIIBuffer.size() >= 2 || !isLetter)) {
      bool capitalsOnly = true;
      for (size_t i = 0; i < m_mixedASCIIBuffer.size() && capitalsOnly; i++)
        capitalsOnly = m_mixedASCIIForced[i] && isalpha(m_mixedASCIIBuffer[i]);
      if (capitalsOnly) {
        flushMixedASCII(false, &filter);
        pending = false;
      }
    }

    // Only a run started right after a correction can take it back.
    if (m_correctedKeys.size() && !pending &&
        (m_cursor != m_correctedCursor ||
         m_cursor != m_manjusri.cursorRightBound()))
      m_correctedKeys.clear();
    if (!forceASCII && correctMistypedReading(c, &filter)) {
      finishMixedEdit(readingText, composingText, false, loaderService);
      return true;
    }

    appendMixedCharacter(c, forceASCII);
    if (m_correctedKeys.size() && m_mixedASCIIMode) {
      // The keys after the correction are English, so it was English all
      // along (ui3.js): the corrected block goes back to its keys.
      m_manjusri.deleteAt(m_cursor - 1, &filter);
      m_cursor--;
      string raw = m_correctedKeys + m_mixedASCIIBuffer;
      clearMixedState();
      m_mixedASCIIBuffer = raw;
      m_mixedASCIIForced.assign(raw.size(), false);
      m_mixedASCIIMode = true;
      m_correctedKeys.clear();
      finishMixedEdit(readingText, composingText, false, loaderService);
      return true;
    }

    if (!m_mixedASCIIMode && m_BPMFReading.hasToneMarker()) {
      if (mixedReadingIsComposable(&filter)) {
        if (m_manjusri.insertAt(m_cursor,
                                m_BPMFReading.syllable().absoluteOrderString(),
                                &filter))
          m_cursor++;
        clearMixedState();
      } else {
        m_mixedASCIIMode = true;
        m_BPMFReading.clear();
      }
    }
    if (!composeAfterLeadingDigits(&filter, false))
      composeAfterLeadingWord(&filter, false);
    finishMixedEdit(readingText, composingText, false, loaderService);
    return true;
  }

  m_correctedKeys.clear();
  if (!pending) return false;

  switch (keyCode) {
    case OVKeyCode::Space:
      if (modified || mixedReadingIsComposable(&filter)) break;
      {
        // Like an English word, a run on its own commits at once; within a
        // sentence it stays in the composing buffer.
        bool composingWasEmpty = m_manjusri.composedString().empty();
        if (!m_mixedASCIIMode) {
          // Still read as Bopomofo but not a word (the bare ㄅ the key 1
          // types): Space types the Bopomofo, Return the keys.
          if (m_manjusri.insertAt(m_cursor,
                                  string("_passthru_") +
                                      m_BPMFReading.composedString() + " ",
                                  &filter))
            m_cursor++;
          clearMixedState();
          finishMixedEdit(readingText, composingText, composingWasEmpty,
                          loaderService);
          return true;
        }
        if (composeAfterLeadingDigits(&filter, true) ||
            composeAfterLeadingWord(&filter, true)) {
          finishMixedEdit(readingText, composingText, false, loaderService);
          return true;
        }
        flushMixedASCII(true, &filter);
        finishMixedEdit(readingText, composingText, composingWasEmpty,
                        loaderService);
      }
      return true;

    case OVKeyCode::Return:
      // A reading not finished with a tone is the keys, even one that spells
      // a syllable on its own (g reads ㄕ, a word as 師): Space finishes it.
      flushMixedASCII(false, &filter);
      finishMixedEdit(readingText, composingText, true, loaderService);
      return true;

    case OVKeyCode::Backspace:
      m_mixedASCIIBuffer.erase(m_mixedASCIIBuffer.size() - 1);
      m_mixedASCIIForced.pop_back();
      rebuildMixedState();
      finishMixedEdit(readingText, composingText, false, loaderService);
      return true;

    case OVKeyCode::Esc:
      clearMixedState();
      finishMixedEdit(readingText, composingText, false, loaderService);
      return true;
  }

  // Any other key ends an ASCII run as typed, then is handled as usual.
  if (m_mixedASCIIMode) {
    flushMixedASCII(false, &filter);
    finishMixedEdit(readingText, composingText, false, loaderService);
  }
  return false;
}

#pragma mark - Option with a digit

// Option with a top-row digit types the digit, and with Shift the symbol above
// it, never a Bopomofo key: 18 is 18, not ㄅㄚ. Typed alone it goes straight
// out; within a sentence it joins the composing text, where Tab can still
// turn the number into Chinese numerals. Keys still pending in mixed input
// are kept as typed (1 then Option-2 is 12, ab then Option-2 is ab2); a
// Bopomofo reading still open otherwise has to be finished first.
bool OVIMSmartMandarinContext::handleOptionDigitKey(
    OVKey* key, OVTextBuffer* readingText, OVTextBuffer* composingText,
    OVLoaderService* loaderService) {
  static const char kShiftedDigits[] = ")!@#$%^&*(";
  if (!m_module->m_cfgOptionKeyTypesDigits || !key->isOptPressed() ||
      key->isCtrlPressed() || key->isCommandPressed())
    return false;
  unsigned int keyCode = key->keyCode();
  if (keyCode < '0' || keyCode > '9') return false;
  char c = key->isShiftPressed() ? kShiftedDigits[keyCode - '0'] : (char)keyCode;

  OVIMSmartMandarinStringFilter filter(
      m_module->m_cfgUseCharactersSupportedByEncoding,
      loaderService->encodingService(), m_module->hiddenCharacters());
  bool composingWasEmpty = m_manjusri.composedString().empty();
  if (mixedAlphanumericActive() && m_mixedASCIIBuffer.size()) {
    flushMixedASCII(false, &filter);
  } else if (!m_BPMFReading.isEmpty()) {
    loaderService->beep();
    return true;
  }

  if (m_manjusri.insertAt(m_cursor, string("_passthru_") + c + " ", &filter))
    m_cursor++;
  finishMixedEdit(readingText, composingText, composingWasEmpty, loaderService);
  return true;
}

bool OVIMSmartMandarinContext::addUserUnigram(
    size_t from, size_t to, OVTextBuffer* composingText,
    OVLoaderService* loaderService) {
  bool secureInputMode = loaderService->secureInputMode();
  pair<bool, string> result =
      secureInputMode ? pair<bool, string>(
                            false, m_manjusri.currentlyMarkedUnigram(from, to))
                      : m_manjusri.addUserUnigram(from, to);
  string& current = result.second;

  composingText->clear();

  if (secureInputMode) {
    if (loaderService->locale() == "zh_TW" ||
        loaderService->locale() == "zh-Hant")
      composingText->showToolTip(
          string("\xE5\xAE\x89\xE5\x85\xA8\xE8\xBC\xB8\xE5\x85\xA5"
                 "\xE6\xA8\xA1\xE5\xBC\x8F\xE4\xB8\x8D\xE6\x9C\x83"
                 "\xE5\xAD\xB8\xE7\xBF\x92\xE6\x96\xB0\xE8\xA9\x9E"));
    else if (loaderService->locale() == "zh_CN" ||
             loaderService->locale() == "zh-Hans")
      composingText->showToolTip(
          string("\xE5\xAE\x89\xE5\x85\xA8\xE8\xBE\x93\xE5\x85\xA5"
                 "\xE6\xA8\xA1\xE5\xBC\x8F\xE4\xB8\x8D\xE4\xBC\x9A"
                 "\xE5\xAD\xA6\xE4\xB9\xA0\xE6\x96\xB0\xE8\xAF\x8D"));
    else
      composingText->showToolTip(
          "Secure input mode does not learn new phrases.");
  } else if (result.first) {
    if (loaderService->locale() == "zh_TW" ||
        loaderService->locale() == "zh-Hant")
      composingText->showToolTip(
          string("\xE5\x8A\xA0\xE5\x85\xA5\xE6\x96\xB0\xE8\xA9\x9E\xEF"
                 "\xBC\x9A\xE3\x80\x8C") +
          current + string("\xE3\x80\x8D"));
    else if (loaderService->locale() == "zh_CN" ||
             loaderService->locale() == "zh-Hans")
      composingText->showToolTip(
          string("\xE5\x8A\xA0\xE5\x85\xA5\xE6\x96\xB0\xE8\xAF\x8D\xEF"
                 "\xBC\x9A\xE2\x80\x9C") +
          current + string("\xE2\x80\x9D"));
    else
      composingText->showToolTip(string("New phrase \"") + current +
                                 string("\" added."));
  } else {
    if (loaderService->locale() == "zh_TW" ||
        loaderService->locale() == "zh-Hant")
      composingText->showToolTip(
          string("\xE3\x80\x8C") + current +
          string("\xe3\x80\x8d\xe7\x84\xa1\xe6\xb3\x95\xe5\x8a\xa0\xe5"
                 "\x85\xa5\xef\xbc\x8c\xe8\xa9\xb2\xe8\xa9\x9e\xe5\xb7"
                 "\xb2\xe7\xb6\x93\xe5\xad\x98\xe5\x9c\xa8\xe6\x96\xbc"
                 "\xe8\xb3\x87\xe6\x96\x99\xe5\xba\xab\xe4\xb8\xad"));
    else if (loaderService->locale() == "zh_CN" ||
             loaderService->locale() == "zh-Hans")
      composingText->showToolTip(
          string("\xE2\x80\x9C") + current +
          string("\xE2\x80\x9D\xe6\x97\xa0\xe6\xb3\x95\xe5\x8a\xa0\xe5"
                 "\x85\xa5\xef\xbc\x8c\xe8\xaf\xa5\xe8\xa9\x9e\xe5\xb7"
                 "\xb2\xe7\xb6\x93\xe5\xad\x98\xe5\x9c\xa8\xe4\xba\x8e"
                 "\xe6\x95\xb0\xe6\x8d\xae\xe5\xba\x93\xe4\xb8\xad"));
    else
      composingText->showToolTip(
          string("Cannot add \"") + current +
          string("\". It may already exist in the database."));
  }

  refreshComposingText(composingText);
  return true;
}

bool OVIMSmartMandarinContext::handleQuickUserUnigramKey(
    const OVKey* key, OVTextBuffer* composingText,
    OVLoaderService* loaderService) {
  if (!key->isCtrlPressed() || key->isAltPressed() || key->isOptPressed() ||
      key->isCommandPressed() || key->isShiftPressed()) {
    return false;
  }

  string keyString = key->receivedString();
  if (keyString.size() != 1 && key->keyCode() >= '1' && key->keyCode() <= '9') {
    keyString = string(1, static_cast<char>(key->keyCode()));
  }

  if (keyString.size() != 1 || keyString[0] < '1' || keyString[0] > '9') {
    return false;
  }

  if (!m_BPMFReading.isEmpty() || composingText->isEmpty()) {
    return false;
  }

  const size_t phraseLength = keyString[0] - '0';
  if (m_cursor < m_manjusri.cursorLeftBound() + phraseLength) {
    loaderService->beep();
    return true;
  }

  const size_t from = m_cursor - phraseLength;
  return addUserUnigram(from, m_cursor, composingText, loaderService);
}

bool OVIMSmartMandarinContext::handleKey(OVKey* key, OVTextBuffer* readingText,
                                         OVTextBuffer* composingText,
                                         OVCandidateService* candidateService,
                                         OVLoaderService* loaderService) {
  OVSQLiteReadBatch readBatch(m_module->m_LM ? m_module->m_LM->connection()
                                             : 0);
  // With nothing composing these keys reach the app, which may then change
  // the text before the cursor; what was committed can no longer be trusted.
  if (readingText->isEmpty() && composingText->isEmpty()) {
    unsigned int keyCode = key->keyCode();
    if (keyCode == OVKeyCode::Return || keyCode == OVKeyCode::Backspace ||
        keyCode == OVKeyCode::Delete || keyCode == OVKeyCode::Left ||
        keyCode == OVKeyCode::Right || keyCode == OVKeyCode::Up ||
        keyCode == OVKeyCode::Down || keyCode == OVKeyCode::Home ||
        keyCode == OVKeyCode::End || keyCode == OVKeyCode::PageUp ||
        keyCode == OVKeyCode::PageDown || keyCode == OVKeyCode::Esc) {
      m_committedOpenings.clear();
      m_manjusri.setPrecedingCharacter(string());
    }
  }
  m_manjusri.setAutoSpacing(m_module->m_cfgAutoSpacing);
  m_manjusri.setTypedKeysLayout(mixedAlphanumericActive() ? currentKeyboardLayout()
                                                          : 0);
  bool handled = handleKeyUntracked(key, readingText, composingText,
                                    candidateService, loaderService);
  trackCommittedText(composingText);
  // A key left to the app types into it (Space after a committed word) or
  // does something we cannot see (Command-V): only the first is known.
  if (!handled && readingText->isEmpty() && composingText->isEmpty()) {
    string typed = key->receivedString();
    bool printable = typed.size() && (unsigned char)typed[0] >= ' ' &&
                     typed[0] != 0x7F && !key->isCtrlPressed() &&
                     !key->isCommandPressed() && !key->isOptPressed();
    m_manjusri.setPrecedingCharacter(
        printable ? OVUTF8Helper::SplitStringByCodePoint(typed).back()
                  : string());
  }
  return handled;
}

// What was just committed decides what the next composition is spaced
// against and which brackets it may close.
void OVIMSmartMandarinContext::trackCommittedText(OVTextBuffer* composingText) {
  string committed = composingText->composedCommittedText();
  if (committed.empty()) return;
  vector<string> characters = OVUTF8Helper::SplitStringByCodePoint(committed);
  m_manjusri.setPrecedingCharacter(characters.back());
  for (size_t i = 0; i < characters.size(); i++)
    OVIMSmartMandarinTrackBracket(characters[i], m_committedOpenings);
  if (m_committedOpenings.size() > kMaxCommittedOpenings)
    m_committedOpenings.erase(
        m_committedOpenings.begin(),
        m_committedOpenings.end() - kMaxCommittedOpenings);
}

// The punctuation just typed at block closes the innermost bracket still
// open that one of its candidates closes: those composing before it, on top
// of those committed earlier. ] after 【標題 shows 】; 「他說『你好 then ] and
// ] show 』 then 」. Not learned, so ] still starts with 」 next time; with
// nothing open it shows what it always did.
void OVIMSmartMandarinContext::pairClosingBracket(size_t block) {
  if (!m_module->m_cfgAutoPairBrackets) return;
  vector<string> candidates = m_manjusri.blockCandidates(block);
  if (candidates.size() < 2) return;

  vector<string> openings = m_committedOpenings;
  vector<string> composed =
      OVUTF8Helper::SplitStringByCodePoint(m_manjusri.composedString());
  size_t before = min(m_manjusri.characterOffsetForCursor(block), composed.size());
  for (size_t i = 0; i < before; i++)
    OVIMSmartMandarinTrackBracket(composed[i], openings);

  for (size_t at = openings.size(); at-- > 0;) {
    string closing = OVIMSmartMandarinClosingBracket(openings[at]);
    if (find(candidates.begin(), candidates.end(), closing) == candidates.end())
      continue;
    if (closing != candidates[0]) m_manjusri.overrideBlockText(block, closing);
    return;
  }
}

bool OVIMSmartMandarinContext::handleKeyUntracked(
    OVKey* key, OVTextBuffer* readingText, OVTextBuffer* composingText,
    OVCandidateService* candidateService, OVLoaderService* loaderService) {
  OVIMSmartMandarinStringFilter filter(
      m_module->m_cfgUseCharactersSupportedByEncoding,
      loaderService->encodingService(), m_module->hiddenCharacters());

  composingText->clearToolTip();
  m_symbolMenu = false;
  // the gray completion's keys, before the key clears it
  if (handleGhostCompletionKey(key, readingText, composingText, loaderService))
    return true;
  m_completions.clear();
  m_completionShiftCyclePending = false;
  // drawn again by refreshPhraseCompletion() when it still applies
  composingText->setGhostText(string());

  string backtickQuery;
  if (m_backtickPending) {
    unsigned int code = key->keyCode();
    if (code == OVKeyCode::LeftShift || code == OVKeyCode::RightShift) {
      return true;
    }

    m_backtickPending = false;
    readingText->clear();
    readingText->updateDisplay();

    if (code == OVKeyCode::Esc || code == OVKeyCode::Backspace) {
      return true;
    }

    string text;
    bool replayBacktick = code == '`' && !key->isShiftPressed() &&
                          !key->isCombinedFunctionKey();
    if (code == OVKeyCode::Space && !key->isCombinedFunctionKey()) {
      text = "`";
    } else if (!replayBacktick && !key->isDirectTextKey()) {
      text = OVIMMandarinBacktickPunctuationForKey(key);
    }

    if (text.size()) {
      backtickQuery = string("_passthru_") + text + " ";
    } else if (!replayBacktick) {
      // the key still does what it would have done; the beep marks the lost `
      loaderService->beep();
      // with nothing left to edit it would go to the app, though it was ours
      if (!key->receivedString().size() && composingText->isEmpty()) {
        return true;
      }
    }
  } else if (m_module->m_cfgBacktickPunctuationPrefix &&
             key->keyCode() == '`' && !key->isShiftPressed() &&
             !key->isCombinedFunctionKey() && !key->isCapsLockOn() &&
             !key->isDirectTextKey() && m_BPMFReading.isEmpty() &&
             !m_markMode && !m_BPMFReading.isValidKey('`')) {
    m_backtickPending = true;
    readingText->setText("`");
    readingText->updateDisplay();
    return true;
  }

  if (0) {
    loaderService->logger("OVIMSmartMandarinContext")
        << "key code: " << key->keyCode()
        << (key->isCtrlPressed() ? ", ctrl" : "")
        << (key->isAltPressed() ? ", alt" : "")
        << (key->isOptPressed() ? ", opt" : "")
        << (key->isCommandPressed() ? ", cmd" : "")
        << (key->isCombinedFunctionKey() ? ", combied" : "") << endl;
  }

  bool plainTab = key->keyCode() == OVKeyCode::Tab && !key->isShiftPressed() &&
                  !key->isCtrlPressed() && !key->isOptPressed() &&
                  !key->isCommandPressed();
  if (m_tabCycleCount && !plainTab)
    finishTabCycle(readingText, composingText, candidateService, loaderService);

  // if it's non-printable key and the composing text is empty, we return the
  // event
  if (!key->receivedString().size() && readingText->isEmpty() &&
      composingText->isEmpty()) {
    return false;
  }

  // flush cache key
  if ((key->receivedString() == "2") && key->isCtrlPressed() &&
      readingText->isEmpty() && composingText->isEmpty()) {
    m_module->m_cacheFlushKeyCounter++;

    if (m_module->m_cacheFlushKeyCounter > 10) {
      m_module->m_cacheFlushKeyCounter = 0;
      m_module->m_LM->flushCache();

      if (m_module->m_LM->flushUserCache()) {
        m_module->m_LM->saveUserBigramCacheAndCandidateOverrideCache(true, true);
        composingText->showToolTip("All caches flushed.");
      } else {
        // The user tables were left alone -- almost always because the Phrase
        // Editor holds its editing lock -- so saying otherwise would be a lie.
        composingText->showToolTip(
            "Query caches flushed; personal learning kept (in use elsewhere).");
      }
    }
    return false;
  } else {
    m_module->m_cacheFlushKeyCounter = 0;
  }

  if (handleQuickUserUnigramKey(key, composingText, loaderService)) {
    return true;
  }

  bool capsLockFilter = true;

#if defined(__APPLE__)
  capsLockFilter = !key->isCapsLockOn();
#endif

  bool ctrlOptX =
      capsLockFilter &&
      (key->isCtrlPressed() && (key->isOptPressed() || key->isAltPressed()) &&
       key->isPrintable());
  bool ctrl0or1 =
      capsLockFilter &&
      ((key->receivedString() == "0" || key->receivedString() == "1") &&
       key->isCtrlPressed());
  bool ctrlX = capsLockFilter &&
               (key->isCtrlPressed() && key->isPrintable() && !ctrl0or1);
  bool punctuationListLongJump = false;
  bool punctuationTyped = false;

  // if (ctrlOptX || ctrl0or1) {
  //  loaderService->logger("SmartMandarin") << "Typed CTRL-OPT-x or
  //  CTRL-0/CTRL-1" << endl;
  // }

  if (handleOptionDigitKey(key, readingText, composingText, loaderService))
    return true;

  // filter out combined function keys
  if (key->isCombinedFunctionKey() && !(ctrlOptX || ctrl0or1 || ctrlX)) {
    if (readingText->isEmpty() && composingText->isEmpty())
      return false;
    else {
      loaderService->beep();
      return true;
    }
  }

  if ((!key->keyCode() || key->isDirectTextKey()) &&
      key->receivedString().size()) {
    if (readingText->isEmpty() && composingText->isEmpty()) {
      composingText->setText(key->receivedString());
      composingText->commitAsTextSegment();
      return true;
    } else {
      m_BPMFReading.clear();
      readingText->clear();
      readingText->updateDisplay();
    }
  }

  if (handleMixedAlphanumericKey(key, readingText, composingText,
                                 loaderService)) {
    // The mixed path composes without reaching the end of this function, so
    // the gray completion would wait for the next key. (It opens no panel,
    // so there is none for a completion to be mistaken for.)
    if (m_module->m_cfgPhraseCompletionGhostText)
      refreshPhraseCompletion(composingText, candidateService, loaderService);
    return true;
  }

  unsigned int keyCode = 0;
  bool translatedCandidateKey = false;

  bool readingOnly = false;
  bool shouldCompose = false;
  bool shouldCommitReadingIfNoCandidate = false;
  bool shouldCommit = false;
  // loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "cursor before: " <<
  // m_cursor << endl;

  const bool isReadingKey =
      backtickQuery.empty() &&
      m_BPMFReading.isValidKey(key->keyCode()) && !key->isCapsLockOn() &&
      !key->isNumLockOn() && !key->isDirectTextKey() &&
      !OVIMSmartMandarinShouldCommitShiftedLetter(key) &&
      !(ctrlOptX || ctrl0or1 || ctrlX);

#if CHIAKEY_TYPING_LOGS
  const bool trackTypingRepairs = updateTypingRepairSink(loaderService);
  updateSentenceLogSink(loaderService);
  // Keys that can still finish a repair; the rest end it.
  const bool composesReading =
      !m_BPMFReading.isEmpty() && (key->keyCode() == OVKeyCode::Space ||
                                   key->keyCode() == OVKeyCode::Return ||
                                   key->keyCode() == OVKeyCode::Down);
  if (!isReadingKey && !composesReading &&
      key->keyCode() != OVKeyCode::Backspace &&
      key->keyCode() != OVKeyCode::Esc)
    m_typingRepairTracker.interrupt();
#endif

  if (backtickQuery.size()) {
    bool composingBufferEmpty = composingText->isEmpty();
    if (m_manjusri.insertAt(m_cursor, backtickQuery, &filter)) {
      m_cursor++;
      if (composingBufferEmpty) {
        m_manjusri.update();
        shouldCommit = true;
      }
    } else {
      loaderService->beep();
    }
  } else if (isReadingKey) {
    // composing can commit the head of the buffer and leave the mark past its end
    m_markMode = false;
    CHIAKEY_TYPING_LOG(const BPMF readingBefore = m_BPMFReading.syllable();)
    m_BPMFReading.combineKey(key->keyCode());
    CHIAKEY_TYPING_LOG(m_typingRepairTracker.readingKey(
        key->keyCode(), readingBefore, m_BPMFReading.syllable());)
    if (m_BPMFReading.hasToneMarker())
      shouldCompose = true;
    else
      readingOnly = true;
  }

  // @pinyin
  // if (key->keyCode() >= 'a' && key->keyCode() <= 'z') {
  //     shouldCompose = true;
  // }
  // @pinyin
  else {
    // mark mode processing
    if (m_BPMFReading.isEmpty() && key->isShiftPressed() &&
        (key->keyCode() == OVKeyCode::Left ||
         key->keyCode() == OVKeyCode::Right ||
         key->keyCode() == OVKeyCode::Home ||
         key->keyCode() == OVKeyCode::End)) {
      // loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "SHIFT MODE" << endl;

      if (!m_markMode) {
        m_markMode = true;
        m_markCursor = m_cursor;
      }

      if (key->keyCode() == OVKeyCode::Right)
        m_cursor++;
      else if (key->keyCode() == OVKeyCode::Left)
        m_cursor--;
      else if (key->keyCode() == OVKeyCode::Home)
        m_cursor = m_manjusri.cursorLeftBound();
      else if (key->keyCode() == OVKeyCode::End)
        m_cursor = m_manjusri.cursorRightBound();

      if (m_markCursor > m_cursor && m_markCursor - m_cursor > 6)
        m_cursor = m_markCursor - 6;
      if (m_markCursor < m_cursor && m_markCursor - m_cursor < -6)
        m_cursor = m_markCursor + 6;

      if (m_cursor < m_manjusri.cursorLeftBound())
        m_cursor = m_manjusri.cursorLeftBound();
      if (m_cursor > m_manjusri.cursorRightBound())
        m_cursor = m_manjusri.cursorRightBound();

      size_t from = m_markCursor;
      size_t to = m_cursor;

      if (from > to) swap(from, to);

      composingText->clear();
      composingText->setText(m_manjusri.composedString());
      composingText->setCursorPosition(m_manjusri.characterOffsetForCursor(m_cursor));

      if (!(to - from)) {
        m_markMode = false;
        loaderService->beep();
      } else {
        string current = m_manjusri.currentlyMarkedUnigram(from, to);

        size_t fromOffset = m_manjusri.characterOffsetForCursor(from);
        size_t toOffset = m_manjusri.characterOffsetForCursor(to);
        composingText->setHighlightMark(
            OVTextBuffer::RangePair(fromOffset, toOffset - fromOffset));

        if (loaderService->locale() == "zh_TW" ||
            loaderService->locale() == "zh-Hant")
          composingText->showToolTip(
              string("\xe6\xad\xa3\xe5\x9c\xa8\xe9\x81\xb8\xe5\x8f\x96\xe5\xad"
                     "\x97\xe8\xa9\x9e\xe7\xb5\x84\xef\xbc\x9a") +
              current + string("\xef\xbc\x8c\xe8\xab\x8b\xe6\x8c\x89") +
              string("ENTER\xe9\x8d\xb5\xe5\x8a\xa0\xe5\x85\xa5\xe8\xb3\x87\xe6"
                     "\x96\x99\xe5\xba\xab"));
        else if (loaderService->locale() == "zh_CN" ||
                 loaderService->locale() == "zh-Hans")
          composingText->showToolTip(
              string("\xe6\xad\xa3\xe5\x9c\xa8\xe9\x80\x89\xe5\x8f\x96\xe5\xad"
                     "\x97\xe8\xaf\x8d\xe7\xbb\x84\xef\xbc\x9a") +
              current + string("\xef\xbc\x8c\xe8\xaf\xb7\xE6\x8C\x89") +
              string("ENTER\xe9\x94\xae\xe5\x8a\xa0\xe5\x85\xa5\xe6\x95\xb0\xe6"
                     "\x8d\xae\xe5\xba\x93"));
        else
          composingText->showToolTip(
              string("Currently marked: \"") + current +
              string("\", press ENTER to add into the database."));
      }
      composingText->updateDisplay();
      return true;
    } else {
      if (m_markMode && key->keyCode() == OVKeyCode::Return) {
        m_markMode = false;

        size_t from = m_markCursor;
        size_t to = m_cursor;

        if (from > to) swap(from, to);

        return addUserUnigram(from, to, composingText, loaderService);
      }

      if (m_markMode && (key->keyCode() == OVKeyCode::Esc ||
                         key->keyCode() == OVKeyCode::Left ||
                         key->keyCode() == OVKeyCode::Right)) {
        m_markMode = false;
        composingText->clear();
        composingText->setText(m_manjusri.composedString());
        composingText->setCursorPosition(
            m_manjusri.characterOffsetForCursor(m_cursor));
        composingText->updateDisplay();
        return true;
      }

      if (m_markMode) {
        loaderService->beep();
        m_cursor = m_markCursor;
        m_markMode = false;
      }
    }

    keyCode = key->keyCode();

    if (keyCode == OVKeyCode::Space) {
      if (m_module->m_cfgShowCandidateListWithSpace &&
          m_BPMFReading.isEmpty() && !key->isCapsLockOn()) {
        keyCode = OVKeyCode::Down;
      } else {
        if (!m_BPMFReading.isEmpty()) {
          shouldCompose = true;
          shouldCommitReadingIfNoCandidate = true;
        }
      }
    } else if (keyCode == 'q') {
      // translates q key if in Hsu layout
      const BopomofoKeyboardLayout* layout =
          BopomofoKeyboardLayout::LayoutForName(m_module->m_cfgKeyboardLayout);
      if (layout == BopomofoKeyboardLayout::HsuLayout()) {
        if (!key->isCapsLockOn() && !key->isShiftPressed() &&
            !key->isDirectTextKey() && !composingText->isEmpty()) {
          keyCode = OVKeyCode::Down;
          translatedCandidateKey = true;
        }
      }
    }

    switch (keyCode) {
      case OVKeyCode::Home:
      case OVKeyCode::End:
        if (!m_BPMFReading.isEmpty()) {
          loaderService->beep();
        } else {
          if (composingText->isEmpty()) return false;

          if (key->keyCode() == OVKeyCode::Home) {
            if (m_cursor > m_manjusri.cursorLeftBound())
              m_cursor = m_manjusri.cursorLeftBound();
            else
              loaderService->beep();
          } else {
            if (m_cursor < m_manjusri.cursorRightBound())
              m_cursor = m_manjusri.cursorRightBound();
            else
              loaderService->beep();
          }
        }
        break;
      case OVKeyCode::Left:
      case OVKeyCode::Right:
        if (!m_BPMFReading.isEmpty()) {
          loaderService->beep();
        } else {
          if (composingText->isEmpty()) return false;

          if (key->keyCode() == OVKeyCode::Left) {
            if (m_cursor > m_manjusri.cursorLeftBound())
              m_cursor--;
            else
              loaderService->beep();
          } else {
            if (m_cursor < m_manjusri.cursorRightBound())
              m_cursor++;
            else
              loaderService->beep();
          }
        }
        break;

      case OVKeyCode::Tab:
        // Shift+Tab is the app's (phrase completions cycle with it first).
        if (key->isShiftPressed()) return false;
        if (!m_BPMFReading.isEmpty() && plainTab) {
          // A reading still being typed (ai as ㄇㄛ) is finished as Space
          // finishes it, then cycles like any last block. One that is no
          // word (go as ㄕㄟ) becomes its keys, kept in the composing text.
          // Digits (2026, or 8 as ㄚ after 淡淡 typed with digits) stay
          // digits, and the whole run is offered as one number, then in
          // Chinese numerals.
          if (mixedAlphanumericActive() && m_mixedASCIIBuffer.size() &&
              m_mixedASCIIBuffer.find_first_not_of("0123456789") ==
                  string::npos &&
              m_cursor == m_manjusri.cursorRightBound() &&
              (m_mixedASCIIMode ||
               m_manjusri.lastBlockDigits(currentKeyboardLayout()).size())) {
            flushMixedASCII(false, &filter);
            finishMixedEdit(readingText, composingText, false, loaderService);
            return cycleWithTabOrOpenWindow(readingText, composingText,
                                            candidateService, loaderService);
          }
          if (mixedAlphanumericActive() && m_mixedASCIIBuffer.size() &&
              !mixedReadingIsComposable(&filter)) {
            flushMixedASCII(false, &filter);
            finishMixedEdit(readingText, composingText, false, loaderService);
            return true;
          }
          OVKey space = loaderService->makeOVKey(OVKeyCode::Space);
          handleKey(&space, readingText, composingText, candidateService,
                    loaderService);
          if (m_BPMFReading.isEmpty() &&
              composingText->composedCommittedText().empty() &&
              !m_manjusri.composedString().empty() &&
              m_cursor == m_manjusri.cursorRightBound())
            return cycleWithTabOrOpenWindow(readingText, composingText,
                                            candidateService, loaderService);
          return true;
        } else if (!m_BPMFReading.isEmpty()) {
          loaderService->beep();
        } else {
          if (composingText->isEmpty()) return false;

          // At the end, the last block's Tab entries, then the candidate
          // window; inside, a break.
          if (plainTab && m_cursor == m_manjusri.cursorRightBound()) {
            return cycleWithTabOrOpenWindow(readingText, composingText,
                                            candidateService, loaderService);
          } else if (!m_manjusri.toggleForcedBreakAt(m_cursor, &filter)) {
            loaderService->beep();
          }
        }
        break;

      // case OVKeyCode::Space:
      case OVKeyCode::Return:
      case OVKeyCode::Down:
      CallForthCandidateWindow:
        if (!m_BPMFReading.isEmpty()) {
          shouldCompose = true;
          if (key->keyCode() == OVKeyCode::Return) {
            shouldCommitReadingIfNoCandidate = true;
          }
        } else if (!composingText->isEmpty()) {
          if (key->keyCode() == OVKeyCode::Return) {
            shouldCommit = true;
          } else if (key->keyCode() == OVKeyCode::Space ||
                     key->keyCode() == OVKeyCode::Down ||
                     punctuationListLongJump || translatedCandidateKey) {
            // we use the original key code to determine the key

            size_t candidateCursor = m_cursor;
            if (!m_module->m_cfgCandidateCursorAtEndOfTargetBlock &&
                candidateCursor == m_manjusri.cursorRightBound())
              candidateCursor--;

            if (m_module->m_cfgCandidateCursorAtEndOfTargetBlock &&
                candidateCursor == m_manjusri.cursorLeftBound())
              candidateCursor++;

            // Space after a mark with nothing else in the lexicon only beeps,
            // as before the symbols: it is typed there by habit.
            const size_t block =
                m_module->m_cfgCandidateCursorAtEndOfTargetBlock &&
                        candidateCursor
                    ? candidateCursor - 1
                    : candidateCursor;
            vector<string> candidates = collectCandidatesAt(
                candidateCursor, key->keyCode() != OVKeyCode::Space ||
                                     m_manjusri.blockCandidates(block).size() > 1);

            // Characters the parts right before the cursor make (水水水 to
            // 淼) lead the list, longest run of parts first.
            vector<string> composed;
            m_compositionLengths.clear();
            for (size_t parts = 4; parts >= 2; parts--) {
              string key = m_manjusri.charactersBeforeCursor(m_cursor, parts);
              vector<string> found;
              if (key.empty() ||
                  !m_module->m_compositionTable.find(key, found))
                continue;
              for (vector<string>::const_iterator c = found.begin();
                   c != found.end(); ++c) {
                if (find(composed.begin(), composed.end(), *c) != composed.end())
                  continue;
                composed.push_back(*c);
                m_compositionLengths.push_back(parts);
              }
            }
            candidates.insert(candidates.begin(), composed.begin(),
                              composed.end());

            if (candidates.size() < 2) {
              loaderService->beep();
            } else {
              OVOneDimensionalCandidatePanel* panel =
                  candidateService->useOneDimensionalCandidatePanel();
              OVCandidateList* candidateList = panel->candidateList();
              candidateList->setCandidates(candidates);
              panel->setAccessoryCount(m_manjusri.accessoryCandidateCount());
              panel->setAccessoriesHidden(!m_module->m_cfgShowAccessoryRow);
              OVKeyVector nextPageKeys = panel->defaultNextPageKeys();
              OVKeyVector previousPageKeys = panel->defaultPreviousPageKeys();
              nextPageKeys.push_back(
                  loaderService->makeOVKey('>', false, false, false, true));
              previousPageKeys.push_back(
                  loaderService->makeOVKey('<', false, false, false, true));
              panel->setNextPageKeys(nextPageKeys);
              panel->setPreviousPageKeys(previousPageKeys);

              if (m_module->m_cfgCandidateSelectionKeys.size()) {
                panel->setCandidateKeys(m_module->m_cfgCandidateSelectionKeys,
                                        loaderService);
                panel->setCandidatesPerPage(
                    m_module->m_cfgCandidateSelectionKeys.size());
              } else {
                const BopomofoKeyboardLayout* layout =
                    BopomofoKeyboardLayout::LayoutForName(
                        m_module->m_cfgKeyboardLayout);

                if (layout == BopomofoKeyboardLayout::HsuLayout()) {
                  panel->setCandidateKeys("asdfzxcv", loaderService);
                  panel->setCandidatesPerPage(8);
                } else if (layout == BopomofoKeyboardLayout::ETen26Layout()) {
                  panel->setCandidateKeys("asdfjkl;", loaderService);
                  panel->setCandidatesPerPage(8);
                } else {
                  panel->setCandidateKeys("123456789", loaderService);
                  panel->setCandidatesPerPage(9);
                }
              }

              panel->updateDisplay();
              panel->show();
              panel->yieldToCandidateEventHandler();
              return true;
            }
          } else {
            loaderService->beep();
            return true;
          }
        } else {
          return false;
        }
        break;

      case OVKeyCode::Esc:
        if (!m_BPMFReading.isEmpty()) {
          CHIAKEY_TYPING_LOG(m_typingRepairTracker.readingDiscarded();)
          m_BPMFReading.clear();
        } else {
          CHIAKEY_TYPING_LOG(m_typingRepairTracker.interrupt();)
          if (!composingText->isEmpty()) {
            if (!m_module->m_cfgClearComposingTextWithEsc) {
              loaderService->beep();
              return true;
            } else {
              CHIAKEY_TYPING_LOG(m_sentenceLogTracker.discarded();)
              m_manjusri.clear();
            }
          } else {
            return false;
          }
        }
        break;

      case OVKeyCode::Backspace:
        if (!m_BPMFReading.isEmpty()) {
          CHIAKEY_TYPING_LOG(m_typingRepairTracker.readingBackspace();)
          m_BPMFReading.backspace();
        } else {
          if (!composingText->isEmpty()) {
            if (m_cursor > m_manjusri.cursorLeftBound()) {
              m_manjusri.backspaceAt(m_cursor, &filter);
              m_cursor--;
              CHIAKEY_TYPING_LOG(m_typingRepairTracker.composedBackspace(true);)
            } else {
              CHIAKEY_TYPING_LOG(m_typingRepairTracker.composedBackspace(false);)
              loaderService->beep();
            }
          } else {
            CHIAKEY_TYPING_LOG(m_typingRepairTracker.interrupt();)
            return false;
          }
        }
        break;

      case OVKeyCode::Delete:
        if (!m_BPMFReading.isEmpty()) {
          loaderService->beep();
          return true;
        } else {
          if (!composingText->isEmpty()) {
            if (m_cursor < m_manjusri.cursorRightBound()) {
              m_manjusri.deleteAt(m_cursor, &filter);
            } else {
              loaderService->beep();
            }
          } else {
            return false;
          }
        }
        break;

        /*
                        case 'q':
                                {
                            const BopomofoKeyboardLayout* layout =
           BopomofoKeyboardLayout::LayoutForName(m_module->m_cfgKeyboardLayout);
                            if (layout == BopomofoKeyboardLayout::HsuLayout())
                                        {
                                                if (!key->isCapsLockOn() &&
           !key->isShiftPressed() && !key->isDirectTextKey() &&
           (!composingText->isEmpty() || !readingText->isEmpty())) { return
           true;
                                                }
                                        }
                                }
        */
      default:
        if (!m_BPMFReading.isEmpty()) {
          // ignores space (shouldCompose == true)
          if (!shouldCompose) {
            loaderService->beep();
          }
        } else {
          if (ctrlOptX || ctrl0or1 || ctrlX) {
            // handles ctrl-opt-[x] or ctrl-alt-[x]
            string queryString;
            //					loaderService->logger("debug") << "blah"
            //<< endl;

            string keyString = key->receivedString();
            if (keyString.length() > 1) {
              // if received, say full-width character
              unsigned int kc = key->keyCode();
              if (kc && kc < 128) {
                if (kc >= 'A' && kc <= 'Z') {
                  keyString = string(1, kc - 'A' + 'a');
                } else {
                  keyString = string(1, kc);
                }
              }
            }

            if (ctrlOptX) {
              queryString = string("_ctrl_opt_") + keyString;
            } else if (ctrlX) {
              queryString = string("_ctrl_") + keyString;
            } else {
              queryString = string("_punctuation_list");
            }

            if (!queryString.size()) {
              loaderService->beep();
            } else if (!m_module->m_LM->isInDictionary(queryString, true,
                                                       &filter)) {
              //						loaderService->logger("debug")
              //<< "didn't find!" << endl;

#if defined(__APPLE__)
              if (readingText->isEmpty() && composingText->isEmpty()) {
                // don't eat up ctrl keys if not a punctuation key
                return false;
              } else {
                loaderService->beep();
              }
#else
              loaderService->beep();
#endif
            } else {
              if (m_manjusri.insertAt(m_cursor, queryString, &filter)) {
                m_cursor++;
                m_manjusri.update();

                UnigramVector univec =
                    m_module->m_LM->findUnigrams(queryString, true, &filter);

                // see if we need to call forth composition window for now
                if (univec.size() > 1) {
                  punctuationListLongJump = true;
                }
              }
            }
          } else {
            bool composingBufferEmpty = composingText->isEmpty();

            string prefix = "_punctuation_";
            string punctuation;
            bool found = false;
            bool byPassPunctuation =
                (key->isCapsLockOn() || key->isDirectTextKey() ||
                 !key->keyCode());

            if (!byPassPunctuation) {
              vector<string> punctuationQueries =
                  OVIMMandarinPunctuationQueriesForKey(currentKeyboardLayout(),
                                                       key);
              for (vector<string>::const_iterator iter =
                       punctuationQueries.begin();
                   iter != punctuationQueries.end(); ++iter) {
                if (!m_module->m_LM->isInDictionary(*iter, true, &filter))
                  continue;

                punctuation = *iter;
                found = true;
                break;
              }
            }

            string keystr = key->receivedString();
            if (!found && keystr.size()) {

              if (keystr.size() == 1 &&
                  (key->isCapsLockOn() || key->isShiftPressed())) {
                char c = keystr[0];

                if (key->isShiftPressed()) {
                  if (m_module->m_cfgShiftKeyAlwaysCommitUppercaseCharacters)
                    c = toupper(c);
                  else
                    c = tolower(c);
                } else if (key->isCapsLockOn()) {
                  c = toupper(c);
                }

                keystr = string(1, c);
              }

              prefix = "_passthru_";

              if (keystr == " ") keystr = "space";

              punctuation = string("_passthru_") + keystr + " ";
              found = true;
            }

            if (!found) {
              loaderService->beep();
            } else {
              if (m_manjusri.insertAt(m_cursor, punctuation, &filter)) {
                m_cursor++;
                if (prefix == "_punctuation_") {
                  m_manjusri.update();
                  pairClosingBracket(m_cursor - 1);
                  punctuationTyped = true;
                }

                UnigramVector univec =
                    m_module->m_LM->findUnigrams(punctuation, true, &filter);
                if (composingBufferEmpty && univec.size() == 1) {
                  m_manjusri.update();
                  m_manjusri.logStats(loaderService);

                  if (prefix != "_punctuation_") shouldCommit = true;
                }
              } else {
                loaderService->beep();
              }
            }
          }
        }
    }  // switch
  }

  if (shouldCommit) {
    CHIAKEY_TYPING_LOG(m_sentenceLogTracker.committed(m_manjusri.onScreenWords());
                       m_module->flushSentenceLog(true);)
    vector<string> textSegments = m_manjusri.composedStringAsTextSegments();
    for (vector<string>::const_iterator tsiter = textSegments.begin();
         tsiter != textSegments.end(); ++tsiter) {
      composingText->setText(*tsiter);
      composingText->commitAsTextSegment();
    }

    m_manjusri.clear();
    m_cursor = m_manjusri.cursorLeftBound();
    m_markMode = false;
    m_markCursor = m_cursor;
    return true;
  }

  if (shouldCompose) {
    string BPMFQueryString = m_BPMFReading.syllable().absoluteOrderString();
    if (shouldCommitReadingIfNoCandidate &&
        (OVIMSmartMandarinReadingShouldComposeAsPassthrough(m_BPMFReading) ||
         !m_module->m_LM->isInDictionary(BPMFQueryString, true, &filter))) {
      BPMFQueryString = string("_passthru_") + m_BPMFReading.composedString() +
                        string(" ");
    }

    if (m_manjusri.insertAt(m_cursor, BPMFQueryString, &filter)) {
      m_cursor++;
#if CHIAKEY_TYPING_LOGS
      if (trackTypingRepairs) {
        const BPMF syllable = m_BPMFReading.syllable();
        m_typingRepairTracker.syllableComposed(
            syllable, key->keyCode() == OVKeyCode::Space,
            m_module->m_LM->isInDictionary(syllable.absoluteOrderString(),
                                           true, &filter));
        m_module->flushTypingRepairs(true);
      }
#endif
      m_BPMFReading.clear();
    }
    // @pinyin
    // if (m_manjusri.insertAt(m_cursor, key->receivedString())) {
    //     m_cursor++;
    // }
    // @pinyin
    else
      loaderService->beep();
  }

  // loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "cursor after: " <<
  // m_cursor << endl;

  if (!readingOnly) {
    m_manjusri.update();
    m_manjusri.logStats(loaderService);

    if (m_cursor < m_manjusri.cursorLeftBound())
      m_cursor = m_manjusri.cursorLeftBound();

    if (m_cursor > m_manjusri.cursorRightBound())
      m_cursor = m_manjusri.cursorRightBound();

#if CHIAKEY_TYPING_LOGS
    // deleted down to nothing: whatever comes next is another sentence
    if (m_manjusri.cursorRightBound() <= m_manjusri.cursorLeftBound() &&
        m_BPMFReading.isEmpty())
      m_sentenceLogTracker.discarded();
#endif
  }

  // comment out the two lines below for Pinyin
  readingText->setText(m_BPMFReading.composedString());
  readingText->updateDisplay();

  composingText->clear();

  // loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "Cursor bound: " <<
  // m_manjusri.cursorRightBound() << endl;
  popOverflowingComposition(composingText, loaderService);

  vector<pair<size_t, size_t> > wordsegs = m_manjusri.wordSegments();
  // for (vector<pair<size_t, size_t> >::iterator vpiter = wordsegs.begin() ;
  // vpiter != wordsegs.end() ; ++vpiter) {
  //     cerr << "word seg: (" << (*vpiter).first << ", " << (*vpiter).second <<
  //     ")" << endl;
  // }

  composingText->setText(m_manjusri.composedString());
  composingText->setCursorPosition(m_manjusri.characterOffsetForCursor(m_cursor));
  composingText->setWordSegments(wordsegs);
  composingText->updateDisplay();

  refreshPhraseCompletion(composingText, candidateService, loaderService);

  if (punctuationListLongJump) {
    goto CallForthCandidateWindow;
  }

  if (punctuationTyped && m_module->m_cfgShowSymbolMenu)
    showSymbolMenu(candidateService, loaderService);

  return true;
}

vector<string> OVIMSmartMandarinContext::collectCandidatesAt(size_t cursor,
                                                             bool withSymbols) {
  return m_manjusri.collectCandidates(
      cursor, m_module->m_cfgCandidateCursorAtEndOfTargetBlock,
      m_module->m_cfgShowEmojiCandidates ? &m_module->m_emojiTable : 0,
      mixedAlphanumericActive() ? currentKeyboardLayout() : 0,
      m_module->m_cfgShowRareCharacters ? &m_module->m_rareReadingTable : 0,
      withSymbols ? &OVIMSmartMandarinSymbols() : 0);
}

void OVIMSmartMandarinContext::showSymbolMenu(
    OVCandidateService* candidateService, OVLoaderService* loaderService) {
  // a phrase completion already has the panel
  if (!m_completions.empty() && !m_module->m_cfgPhraseCompletionGhostText)
    return;
  if (m_cursor <= m_manjusri.cursorLeftBound()) return;
  const bool atEnd = m_module->m_cfgCandidateCursorAtEndOfTargetBlock;
  vector<string> candidates = collectCandidatesAt(atEnd ? m_cursor : m_cursor - 1);
  candidates.resize(candidates.size() - min(candidates.size(),
                                            m_manjusri.accessoryCandidateCount()));
  if (candidates.size() < 2) return;
  m_compositionLengths.clear();

  // the one on screen: what Tab reached, or else what the block shows
  size_t shown = 0;
  if (m_tabCycleCount) {
    shown = m_tabCycleEntries[m_tabCycleAt];
  } else {
    size_t end;
    while (shown < candidates.size() &&
           m_manjusri.composedStringWithCandidate(shown, &end) !=
               m_manjusri.composedString())
      shown++;
  }
  if (shown >= candidates.size()) shown = 0;

  OVOneDimensionalCandidatePanel* panel =
      candidateService->useOneDimensionalCandidatePanel();
  panel->reset();
  panel->candidateList()->setCandidates(candidates);
  // a page may be no longer than its keys, so the keys go after it is set
  static const size_t kPerPage = 9;
  panel->setCandidatesPerPage(kPerPage);
  // No key is the menu's own: digits are Bopomofo, and Shift with a digit is
  // the next mark (！！). A click arrives as a key no keyboard has.
  OVKeyVector empty;
  panel->setCandidateKeys(empty);
  panel->setNextPageKeys(empty);
  panel->setPreviousPageKeys(empty);
  panel->setNextCandidateKeys(empty);
  panel->setPreviousCandidateKeys(empty);
  panel->setChooseHighlightedCandidateKeys(
      OVKeyVector(1, loaderService->makeOVKey(kOVIMSmartMandarinClickKey)));
  panel->setCancelKeys(OVKeyVector(1, loaderService->makeOVKey(OVKeyCode::Esc)));
  panel->show();
  panel->yieldToCandidateEventHandler();
  panel->goToPage(shown / kPerPage);
  panel->setHighlightIndex(shown % kPerPage);
  panel->updateDisplay();
  m_symbolMenu = true;
}

void OVIMSmartMandarinContext::candidateCanceled(
    OVCandidateService* candidateService, OVTextBuffer* readingText,
    OVTextBuffer* composingText, OVLoaderService* loaderService) {
  composingText->clearToolTip();
  if (m_symbolMenu) {
    m_symbolMenu = false;
    m_tabCycleCount = 0;
  }
  if (!m_completions.empty()) {
    m_completionDismissedText =
        m_manjusri.composedString() + m_BPMFReading.composedString();
    m_completions.clear();
    m_completionShiftCyclePending = false;
  }
  // Puts back the candidate a hidden accessory stood in for.
  refreshComposingText(composingText);
}

void OVIMSmartMandarinContext::candidateAccessoryHighlighted(
    OVCandidateService* candidateService, size_t index,
    OVTextBuffer* readingText, OVTextBuffer* composingText,
    OVLoaderService* loaderService) {
  if (index == string::npos || index < m_compositionLengths.size()) {
    refreshComposingText(composingText);
    return;
  }
  size_t end;
  string text = m_manjusri.composedStringWithCandidate(
      index - m_compositionLengths.size(), &end);
  composingText->setText(text);
  composingText->setCursorPosition(end);
  composingText->setWordSegments(vector<pair<size_t, size_t> >());
  composingText->updateDisplay();
}

bool OVIMSmartMandarinContext::acceptCompletionAt(
    size_t index, OVTextBuffer* readingText, OVTextBuffer* composingText,
    OVLoaderService* loaderService) {
  OVIMSmartMandarinStringFilter filter(
      m_module->m_cfgUseCharactersSupportedByEncoding,
      loaderService->encodingService());
#if CHIAKEY_TYPING_LOGS
  updateSentenceLogSink(loaderService);
  m_sentenceLogTracker.beforePick(m_manjusri.onScreenWords());
  const size_t pickedAt = m_cursor - m_manjusri.cursorLeftBound();
#endif
  composingText->setGhostText(string());
  if (index < m_completions.size() &&
      m_manjusri.acceptPhraseCompletion(m_completions[index], &filter)) {
#if CHIAKEY_TYPING_LOGS
    m_sentenceLogTracker.picked("completion", pickedAt, index,
                                m_completions[index].phrase.current);
#endif
    m_BPMFReading.clear();
    readingText->clear();
    readingText->updateDisplay();
    m_cursor = m_manjusri.cursorRightBound();
    refreshComposingText(composingText);
  } else {
    loaderService->beep();
  }
  m_completions.clear();
  m_completionShiftCyclePending = false;
  m_completionIndex = 0;
  CHIAKEY_TYPING_LOG(updateTypingRepairSink(loaderService);
                     m_typingRepairTracker.interrupt());
  return true;
}

bool OVIMSmartMandarinContext::handleGhostCompletionKey(
    OVKey* key, OVTextBuffer* readingText, OVTextBuffer* composingText,
    OVLoaderService* loaderService) {
  if (!m_module->m_cfgPhraseCompletionGhostText || m_completions.empty())
    return false;
  if (key->isCtrlPressed() || key->isOptPressed() || key->isCommandPressed())
    return false;
  if (key->keyCode() == OVKeyCode::Right && !key->isShiftPressed()) {
    return acceptCompletionAt(m_completionIndex, readingText, composingText,
                              loaderService);
  }
  if (key->keyCode() == OVKeyCode::Tab && key->isShiftPressed()) {
    m_completionIndex = (m_completionIndex + 1) % m_completions.size();
    composingText->setGhostText(m_completions[m_completionIndex].suffix);
    composingText->updateDisplay();
    return true;
  }
  if (key->keyCode() == OVKeyCode::Esc) {
    m_completionDismissedText =
        m_manjusri.composedString() + m_BPMFReading.composedString();
    m_completions.clear();
    m_completionIndex = 0;
    composingText->setGhostText(string());
    composingText->updateDisplay();
    return true;
  }
  return false;
}

bool OVIMSmartMandarinContext::candidateSelected(
    OVCandidateService* candidateService, const string& text, size_t index,
    OVTextBuffer* readingText, OVTextBuffer* composingText,
    OVLoaderService* loaderService) {
  OVSQLiteReadBatch readBatch(m_module->m_LM ? m_module->m_LM->connection()
                                             : 0);
  if (m_symbolMenu) {
    // a click may come while Tab shows another one
    m_symbolMenu = false;
    m_tabCycleCount = 0;
  } else if (!m_completions.empty()) {
    return acceptCompletionAt(index, readingText, composingText, loaderService);
  }
#if CHIAKEY_TYPING_LOGS
  if (updateTypingRepairSink(loaderService))
    m_typingRepairTracker.candidatePicked(index);
  updateSentenceLogSink(loaderService);
  m_sentenceLogTracker.beforePick(m_manjusri.onScreenWords());
  m_sentenceLogTracker.picked("candidate",
                              m_cursor - m_manjusri.cursorLeftBound(), index,
                              text);
#endif
  OVIMSmartMandarinStringFilter filter(
      m_module->m_cfgUseCharactersSupportedByEncoding,
      loaderService->encodingService(), m_module->hiddenCharacters());
  if (index < m_compositionLengths.size()) {
    // A composed character replaces the parts it was made from.
    for (size_t i = 0; i < m_compositionLengths[index]; i++) {
      m_manjusri.backspaceAt(m_cursor, &filter);
      m_cursor--;
    }
    if (m_manjusri.insertAt(m_cursor, "_passthru_" + text + " ", &filter))
      m_cursor++;
    m_manjusri.update();
  } else if (index - m_compositionLengths.size() ==
             m_manjusri.keysCandidateIndex()) {
    // The keys replace the syllable they typed, one passthru per letter like
    // any English run, so the cursor stays in step with the text.
    size_t block = m_manjusri.keysCandidateBlock();
    string keys = m_manjusri.keysCandidate();
    m_manjusri.deleteAt(block, &filter);
    size_t inserted = 0;
    for (size_t i = 0; i < keys.size(); i++)
      if (m_manjusri.insertAt(block + inserted,
                              string("_passthru_") + keys[i] + " ", &filter))
        inserted++;
    // Like any pick: New Phonetic style moves past it, the other keeps place.
    if (!m_module->m_cfgCandidateCursorAtEndOfTargetBlock)
      m_cursor = block + inserted;
    else if (m_cursor > block)
      m_cursor = m_cursor - 1 + inserted;
    m_manjusri.update();
  } else {
    size_t newCursorPosition = m_manjusri.chooseCandidate(
        index - m_compositionLengths.size(), true,
        !loaderService->secureInputMode());

    // if it's New Phonetic style, we move the cursor
    if (!m_module->m_cfgCandidateCursorAtEndOfTargetBlock) {
      m_cursor = newCursorPosition;
    }
  }
  m_compositionLengths.clear();
  m_manjusri.forgetKeysCandidate();
  composingText->setText(m_manjusri.composedString());

  if (m_cursor < m_manjusri.cursorLeftBound())
    m_cursor = m_manjusri.cursorLeftBound();

  if (m_cursor > m_manjusri.cursorRightBound())
    m_cursor = m_manjusri.cursorRightBound();

  composingText->setCursorPosition(m_manjusri.characterOffsetForCursor(m_cursor));
  vector<pair<size_t, size_t> > wordsegs = m_manjusri.wordSegments();
  composingText->setWordSegments(wordsegs);

  composingText->updateDisplay();
  composingText->clearToolTip();
  refreshPhraseCompletion(composingText, candidateService, loaderService);
  return true;
}

bool OVIMSmartMandarinContext::candidateNonPanelKeyReceived(
    OVCandidateService* candidateService, const OVKey* key,
    OVTextBuffer* readingText, OVTextBuffer* composingText,
    OVLoaderService* loaderService) {
  if (m_symbolMenu) {
    // Shift let go after ？ is not a key typed.
    if (key->keyCode() == OVKeyCode::LeftShift ||
        key->keyCode() == OVKeyCode::RightShift)
      return true;
    m_symbolMenu = false;
    candidateService->useOneDimensionalCandidatePanel()->reset();
    bool handled = handleKey(const_cast<OVKey*>(key), readingText,
                             composingText, candidateService, loaderService);
    // Tab stepped to the next symbol: the menu follows it.
    if (m_tabCycleCount) showSymbolMenu(candidateService, loaderService);
    return handled;
  }
  if (m_completions.empty()) {
    // Backspace or Delete while choosing closes the candidate window and edits
    // the composing text as if the window had not been there, so a typo can be
    // erased without first dismissing the window with Esc.
    if (key->keyCode() == OVKeyCode::Backspace ||
        key->keyCode() == OVKeyCode::Delete) {
      OVOneDimensionalCandidatePanel* panel =
          candidateService->useOneDimensionalCandidatePanel();
      panel->cancelEventHandler();
      panel->hide();
      panel->updateDisplay();
      return handleKey(const_cast<OVKey*>(key), readingText, composingText,
                       candidateService, loaderService);
    }
    return false;
  }
  OVOneDimensionalCandidatePanel* panel =
      candidateService->useHorizontalCandidatePanel();
  if ((key->keyCode() == OVKeyCode::LeftShift ||
       key->keyCode() == OVKeyCode::RightShift) && !key->isShiftPressed()) {
    if (!m_completionShiftCyclePending) return true;
    if (key->isCtrlPressed() || key->isOptPressed() || key->isAltPressed() ||
        key->isCommandPressed() || key->isCapsLockOn()) {
      m_completionShiftCyclePending = false;
      return true;
    }
    const size_t index = panel->currentHightlightIndex();
    PhraseCompletion completion = m_completions[index];
    panel->reset();
    m_completions.clear();
    m_completionShiftCyclePending = false;
    OVIMSmartMandarinStringFilter filter(
        m_module->m_cfgUseCharactersSupportedByEncoding,
        loaderService->encodingService());
#if CHIAKEY_TYPING_LOGS
    updateSentenceLogSink(loaderService);
    m_sentenceLogTracker.beforePick(m_manjusri.onScreenWords());
    const size_t pickedAt = m_cursor - m_manjusri.cursorLeftBound();
#endif
    if (!m_manjusri.acceptPhraseCompletion(completion, &filter)) {
      loaderService->beep();
      return true;
    }
#if CHIAKEY_TYPING_LOGS
    m_sentenceLogTracker.picked("completion", pickedAt, index,
                                completion.phrase.current);
#endif
    m_BPMFReading.clear();
    readingText->clear();
    readingText->updateDisplay();
    m_cursor = m_manjusri.cursorRightBound();
    refreshComposingText(composingText);
    // Commit through the usual key path so text segments and output filters
    // behave exactly as they do for Enter.
    OVKey commitKey = loaderService->makeOVKey(OVKeyCode::Return);
    handleKey(&commitKey, readingText, composingText, candidateService,
              loaderService);
    return true;
  }
  if (key->keyCode() == OVKeyCode::Tab && key->isShiftPressed() &&
      !key->isCtrlPressed() && !key->isOptPressed() && !key->isAltPressed() &&
      !key->isCommandPressed() && !key->isCapsLockOn()) {
    m_completionShiftCyclePending = true;
    panel->setHighlightIndex((panel->currentHightlightIndex() + 1) %
                             m_completions.size());
    panel->updateDisplay();
    return true;
  }
  // Hand editing/phonetic keys back to Smart Mandarin instead of allowing the
  // candidate handler to consume arrows, Enter or tone digits.
  panel->reset();
  m_completions.clear();
  m_completionShiftCyclePending = false;
  if (key->keyCode() == OVKeyCode::Right)
    m_completionDismissedText =
        m_manjusri.composedString() + m_BPMFReading.composedString();
  OVKey forwardedKey = *key;
  handleKey(&forwardedKey, readingText, composingText, candidateService,
            loaderService);
  return true;
}

OVIMSmartMandarin::OVIMSmartMandarin()
    : m_LM(0),
      m_cacheFlushKeyCounter(0)
      //    , m_BPMFDB(0)
      ,
      m_cfgCandidateCursorAtEndOfTargetBlock(false),
      m_cfgMixedAlphanumericalEnabled(false),
      m_cfgShowEmojiCandidates(false),
      m_cfgShowRareCharacters(false),
      m_cfgHideSimplifiedCharacters(false),
      m_cfgUserPhrasesFirst(true),
      m_cfgShowAccessoryRow(true),
      m_cfgTabCycleShowsReading(false),
      m_cfgPhraseCompletionGhostText(true),
      m_cfgOptionKeyTypesDigits(true),
      m_cfgAutoPairBrackets(true),
      m_cfgAutoSpacing(true),
      m_rareReadingsLoaded(false),
      m_cfgComposingTextBufferSize(20)
#ifndef WIN32
      ,
      m_cfgShowCandidateListWithSpace(true),
      m_cfgClearComposingTextWithEsc(false)
#else
      ,
      m_cfgShowCandidateListWithSpace(false),
      m_cfgClearComposingTextWithEsc(true)
#endif
      ,
      m_cfgShiftKeyAlwaysCommitUppercaseCharacters(false) {
}

OVIMSmartMandarin::~OVIMSmartMandarin() {
#if CHIAKEY_TYPING_LOGS
  flushTypingRepairs(false);
  delete m_typingRepairStore;
  flushSentenceLog(false);
  delete m_sentenceLogStore;
#endif

  if (m_LM) {
    // A loader reload deletes contexts without stopSession(), so this is the
    // only save for anything learned since the last one. Both hosts destroy
    // modules before the database service, so the connection is still live.
    m_LM->saveUserBigramCacheAndCandidateOverrideCache(true, true);
    delete m_LM;
  }

  // if (m_BPMFDB)
  //     delete m_BPMFDB;
}

OVEventHandlingContext* OVIMSmartMandarin::createContext() {
  return new OVIMSmartMandarinContext(this);
}

const string OVIMSmartMandarin::identifier() const {
  return string(OVIMSMARTMANDARIN_IDENTIFIER);
}

const string OVIMSmartMandarin::localizedName(const string& locale) {
#ifndef _MSC_VER
  string tcname = "智慧注音";
  string scname = "智慧注音";
#else
  string tcname = "\xE6\x99\xBA\xE6\x85\xA7\xE6\xB3\xA8\xE9\x9F\xB3";
  string scname = "\xE6\x99\xBA\xE6\x85\xA7\xE6\xB3\xA8\xE9\x9F\xB3";
#endif

  if (locale == "zh_TW" || locale == "zh-Hant")
    return tcname;
  else if (locale == "zh_CN" || locale == "zh-Hans")
    return scname;
  else
    return string("Smart Mandarin");
}

bool OVIMSmartMandarin::initialize(OVPathInfo* pathInfo,
                                   OVLoaderService* loaderService) {
  string dataTables =
      OVPathHelper::PathCat(pathInfo->resourcePath, "DataTables");
  m_dataTablesPath = dataTables;
  OVIMSmartMandarinLoadCandidateTable(
      OVPathHelper::PathCat(dataTables, "han-compositions.txt"),
      m_compositionTable);
  m_englishWords.clear();
  OVIMSmartMandarinLoadEnglishWords(
      OVPathHelper::PathCat(dataTables, "english-words.txt"), 100,
      m_englishWords);
  OVIMSmartMandarinLoadEnglishWords(
      OVPathHelper::PathCat(dataTables, "english-words-supplement.txt"), 0,
      m_englishWords);
  m_englishWords.finish();
  // emoji-zh-hant.txt and simplified-characters.txt wait for their options;
  // see loadConfig().

  OVSQLiteDatabaseService* dbService = dynamic_cast<OVSQLiteDatabaseService*>(
      loaderService->SQLiteDatabaseService());
  if (!dbService) {
    loaderService->logger(OVIMMANDARIN_IDENTIFIER)
        << "cannot obtain SQLite-backed DB service" << endl;
    return false;
  }

  // string dbPath = OVPathHelper::PathCat(pathInfo->resourcePath,
  // "OpenVanilla.db"); string dbPath = dbService->filename();
  //
  //     if (!OVPathHelper::PathExists(dbPath)) {
  //         loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "db not found: "
  //         << dbPath << endl; return false;
  //     }
  // else {
  //  loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "attempting to open: "
  //  << dbPath << endl;
  // }

  OVSQLiteConnection* lmdb = dbService->connection();

  // lmdb = OVSQLiteConnection::Open(dbPath);
  // if (!lmdb) {
  //     loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "cannot open: " <<
  //     dbPath << endl; return false;
  // }

  // A V2 lexicon has no bigrams table by design and must not be given one.
  if (lmdb->hasTable("parameters")) {
  } else if (!lmdb->hasTable("bigrams") || !lmdb->hasTable("unigrams")) {
    // The lexicon database isn't ready yet (e.g. on first launch before the
    // bundled/downloaded lexicon is in place). Instead of failing to
    // initialize -- which would mark Smart Mandarin as an unusable module, grey
    // it out in the menu, and make the loader fall back to another input method
    // such as Cangjie -- start in a degraded mode backed by empty placeholder
    // tables. Smart Mandarin then stays selectable and becomes the default;
    // once a real lexicon database is installed and the loader reloads, the
    // populated tables take over.
    loaderService->logger(OVIMMANDARIN_IDENTIFIER)
        << "required lexicon tables missing; starting in degraded mode with "
           "empty placeholder tables."
        << endl;
    if (!lmdb->hasTable("unigrams")) {
      lmdb->createTable("unigrams", "qstring, current, probability, backoff");
      lmdb->createIndexOnTable("unigrams_index", "unigrams", "qstring");
    }
    if (!lmdb->hasTable("bigrams")) {
      lmdb->createTable("bigrams", "qstring, previous, current, probability");
      lmdb->createIndexOnTable("bigrams_index", "bigrams", "qstring");
    }
  }

  //    loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "using: " << dbPath <<
  //    endl;

  OVKeyValueDataTableInterface* externalBPMFTable = 0;

  externalBPMFTable =
      loaderService->SQLiteDatabaseService()->createKeyValueDataTableInterface(
          "Mandarin-bpmf-cin");

  // dbPath = OVPathHelper::PathCat(pathInfo->resourcePath, "BPMF.db");
  // m_BPMFDB = OVSQLiteConnection::Open(dbPath);
  //
  // if (m_BPMFDB) {
  //     if (m_BPMFDB->hasTable("Manjusri-bpmf-cin")) {
  //         OVSQLiteDatabaseService* dbService =
  //         OVSQLiteDatabaseService::ServiceWithExistingConnection(m_BPMFDB);
  //         externalBPMFTable =
  //         dbService->createKeyValueDataTableInterface("Manjusri-bpmf-cin");
  //         if (externalBPMFTable)
  //             loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "using: " <<
  //             dbPath << endl;
  //     }
  // }

  if (!externalBPMFTable)
    loaderService->logger(OVIMMANDARIN_IDENTIFIER)
        << "no external BPMF table is used" << endl;

  bool useUserTable = false;

  OVDirectoryHelper::CheckDirectory(pathInfo->writablePath);

#if CHIAKEY_TYPING_LOGS
  // Opened on the first flush, so nothing is created unless logging is on.
  m_typingRepairStore = new TypingRepairStore(
      OVPathHelper::PathCat(pathInfo->writablePath, "TypingRepairLog.db"));
  m_sentenceLogStore = new SentenceLogStore(
      OVPathHelper::PathCat(pathInfo->writablePath, "TypingSentenceLog.db"),
      CHIAKEY_BUILD_COMMIT);
#endif

  string dbPath;
  dbPath =
      OVPathHelper::PathCat(pathInfo->writablePath, "SmartMandarinUserData.db");
  // loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "attempting to open " <<
  // dbPath << endl;

  OVSQLiteConnection* userDB = OVSQLiteConnection::Open(dbPath);
  // another process saving right now would otherwise turn learning off here
  if (userDB) userDB->setBusyTimeout(1000);

  // attempt to open the DB clear, if it's readable, we must rekey it
  //     if (userDB) {
  //         OVSQLiteStatement* tryStatement = userDB->prepare("SELECT * FROM
  //         sqlite_master"); if (tryStatement) {
  //             while (tryStatement->step() == SQLITE_ROW) {}
  //             loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "DB is in
  //             clear text, we must rekey" << endl;
  //
  //             char* key = UserDonnecle();
  //             int result = sqlite3_rekey(userDB->connection(), key,
  //             strlen(key)); free(key);
  // loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "Rekey returns: " <<
  // result << endl;
  //         }
  //         else {
  //             loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "DB is
  //             probably not in clear text" << endl;
  //         }
  //     }

  if (userDB) {
    //        pair<char*, size_t> cle = ObtenirUserDonneCle();
    //        if (cle.first) {
    //            sqlite3_key(userDB->connection(), cle.first, (int)cle.second);
    //            free(cle.first);
    //        }

    OVSQLiteStatementRef tryStatement;

    tryStatement = userDB->prepare("SELECT * FROM sqlite_master");
    if (tryStatement) {
      // loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "DB opened with the
      // new key" << endl;
      while (tryStatement->step() == SQLITE_ROW) {
      }
    } else {
      delete userDB;
      userDB = OVSQLiteConnection::Open(dbPath);
      if (userDB) userDB->setBusyTimeout(1000);
      // loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "DB is not openable,
      // retrying with the old key" << endl;

      //            pair<char*, size_t> cle = ObtenirUserDonneCle();
      //            if (cle.first) {
      //                sqlite3_key(userDB->connection(), cle.first,
      //                (int)cle.second); free(cle.first);
      //            }

      tryStatement = userDB->prepare("SELECT * FROM sqlite_master");
      if (!tryStatement) {
        delete userDB;
        userDB = 0;
        loaderService->logger(OVIMMANDARIN_IDENTIFIER)
            << "DB is not openable" << endl;
      } else {
        // loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "DB opened with the
        // old key, rekeying" << endl;
        //                while (tryStatement->step() == SQLITE_ROW) {}
        //                sqlite3_rekey(userDB->connection(), "", 0);
        //                delete tryStatement;
      }
    }
  }

  if (userDB) {
    if (!userDB->hasTable("user_unigrams")) {
      userDB->createTable("user_unigrams",
                          "qstring, current, probability, backoff");
      userDB->createIndexOnTable("user_unigrams_index", "user_unigrams",
                                 "qstring");
    }

    if (!userDB->hasTable("user_bigram_cache")) {
      userDB->createTable("user_bigram_cache",
                          "qstring, previous, current, probability");
      userDB->createIndexOnTable("user_bigram_cache_index", "user_bigram_cache",
                                 "qstring");
    }

    if (!userDB->hasTable("user_candidate_override_cache")) {
      userDB->createTable("user_candidate_override_cache", "qstring, current");
      userDB->createIndexOnTable("user_candidate_override_cache_index",
                                 "user_candidate_override_cache", "qstring");
    }

    LanguageModel::MigrateUserLearningTables(userDB);

    // import and remove the old database
    string oldDBPath;
    oldDBPath = OVPathHelper::PathCat(pathInfo->writablePath, "UserPhrase.db");
    //        loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "attempting to
    //        open old database: " << dbPath << endl;
    OVSQLiteConnection* oldUserDB;
    bool done = false;

    if (OVPathHelper::PathExists(oldDBPath)) {
      oldUserDB = OVSQLiteConnection::Open(oldDBPath);
    } else {
      //			loaderService->logger(OVIMMANDARIN_IDENTIFIER)
      //<< "Doesn't exist" << endl;
      oldUserDB = 0;
    }

    if (oldUserDB) {
      // loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "old db opened,
      // importing" << endl;

      if (userDB->execute("BEGIN") == SQLITE_OK) {
        OVSQLiteStatementRef fetch =
            oldUserDB->prepare("SELECT * FROM user_unigrams");

        if (fetch) {
          while (fetch->step() == SQLITE_ROW) {
            // loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "qstring " <<
            // fetch->textOfColumn(0) << endl;

            // #warning do we need to free textOfColumn()'s return value?
            // look-it up at SQLite doc
            userDB->execute("INSERT INTO user_unigrams VALUES(%Q, %Q, %Q, %f)",
                            fetch->textOfColumn(0), fetch->textOfColumn(1),
                            fetch->textOfColumn(2), fetch->doubleOfColumn(3));
          }
        } else {
          // loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "prepare failed"
          // << endl;
        }

        if (userDB->execute("COMMIT") == SQLITE_OK) done = true;
      }

      if (done) {
        delete oldUserDB;
        OVPathHelper::RemoveEverythingAtPath(oldDBPath);
      } else {
        delete oldUserDB;
      }
    }

    if (userDB->execute("PRAGMA synchronous = OFF") == SQLITE_OK) {
      // loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "pragma executed" <<
      // endl;
    } else {
      // loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "pragma execution
      // failed" << endl;
    }

    // close userDB, now we'll attach the new stuff
    delete userDB;

    //        #ifndef OVIMSMARTMANDARIN_USE_SQLITE_CRYPTO
    if (lmdb->execute("ATTACH DATABASE %Q AS userdb", dbPath.c_str()) ==
        SQLITE_OK) {
      useUserTable = true;
      // Saves run on the input thread, so this stays short enough not to be
      // felt; a save that still times out is rolled back and retried later.
      lmdb->setBusyTimeout(200);
    }
    //        #else
    //            pair<char*, size_t> cle = ObtenirUserDonneCle();
    //            if (cle.first) {
    //                char* key = (char*)calloc(1, cle.second + 1);
    //                memcpy(key, cle.first, cle.second);
    //                if (lmdb->execute("ATTACH DATABASE %Q AS userdb KEY %Q",
    //                dbPath.c_str(), key) == SQLITE_OK)
    //                    useUserTable = true;
    //                free(key);
    //                free(cle.first);
    //            }
    //        #endif
  }

  // if (useUserTable)
  //     loaderService->logger(OVIMMANDARIN_IDENTIFIER) <<  "using user table: "
  //     << dbPath << endl;
  // else
  //     loaderService->logger(OVIMMANDARIN_IDENTIFIER) <<  "no user table is
  //     being used" << endl;

  // important! set ownsDBConnection to false!
  m_LM = new LanguageModel(lmdb, externalBPMFTable, useUserTable, false, false,
                           useUserTable, useUserTable);

  Node::ApplyLexiconParameters(m_LM->lexiconParameters());
  if (m_LM->lexiconParameters().realProbabilities) {
    // No bigram table to fall back on: failing here lets the host move to
    // another lexicon rather than run on single-word frequencies alone.
    string storeError;
    if (!m_LM->openPairedBigramStore(&storeError)) {
      loaderService->logger(OVIMMANDARIN_IDENTIFIER)
          << "V2 lexicon has no usable bigram store: " << storeError << endl;
      delete m_LM;
      m_LM = 0;
      return false;
    }
    if (!m_LM->lexiconParameters().rejected.empty())
      loaderService->logger(OVIMMANDARIN_IDENTIFIER)
          << "lexicon parameters ignored: "
          << m_LM->lexiconParameters().rejected << endl;
    // optional: the walk runs on unigrams and bigrams alone without them
    const string contextStores = m_LM->openPairedContextStores();
    if (!contextStores.empty())
      loaderService->logger(OVIMMANDARIN_IDENTIFIER)
          << "context stores: " << contextStores << endl;
  }

  // Suspend user-DB writes while the Phrase Editor holds its editing lock
  // (see ChiaKeyUserPhraseCoordination.h).
  m_LM->setUserPhraseEditingLockPath(OVPathHelper::PathCat(
      pathInfo->writablePath, "SmartMandarinUserData.editing"));

  // Phrases added before the p99 prior still carry the lexicon maximum or -1.0.
  m_LM->migrateUserPhrasePriors();
  m_LM->setUserPhrasesFirst(m_cfgUserPhrasesFirst);

  // loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "loading user bigram
  // cache" << endl;
  m_LM->loadUserBigramCache();

  // loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "loading user candidate
  // override cache" << endl;
  m_LM->loadUserCandidateOverrideCache();

  OVIMSmartMandarinLoadLexiconPatches(
      OVPathHelper::PathCat(m_dataTablesPath, "lexicon-patches.txt"), m_LM);

  Node::SetUNK(m_LM->UNKUnigram().probability, m_LM->UNKUnigram().backoff);

  // loaderService->logger(OVIMMANDARIN_IDENTIFIER) << OVIMMANDARIN_IDENTIFIER
  // << " initialized." << endl;
  return true;
}

void OVIMSmartMandarin::finalize() {}

#if CHIAKEY_TYPING_LOGS
// A failed write waits a minute before the next due attempt, so a locked
// file never costs a busy timeout on every key.
void OVIMSmartMandarin::flushSentenceLog(bool onlyIfDue) {
  if (onlyIfDue && (m_sentenceRecords.size() < 10 ||
                    time(NULL) < m_sentenceLogRetryAt))
    return;
  if (m_sentenceLogStore && !m_sentenceLogStore->flush(&m_sentenceRecords))
    m_sentenceLogRetryAt = time(NULL) + 60;
}

void OVIMSmartMandarin::flushTypingRepairs(bool onlyIfDue) {
  if (onlyIfDue && (++m_typingRepairSyllablesSinceFlush < 200 ||
                    time(NULL) < m_typingRepairRetryAt))
    return;
  if (!m_typingRepairStore) return;
  if (m_typingRepairStore->flush(&m_typingRepairCounts))
    m_typingRepairSyllablesSinceFlush = 0;
  else
    m_typingRepairRetryAt = time(NULL) + 60;
}
#endif

void OVIMSmartMandarin::loadConfig(OVKeyValueMap* moduleConfig,
                                   OVLoaderService* loaderService) {
  // loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "loading config" << endl;

  if (moduleConfig->hasKey("KeyboardLayout"))
    m_cfgKeyboardLayout = moduleConfig->stringValueForKey("KeyboardLayout");
  else
    m_cfgKeyboardLayout = "Standard";

  if (moduleConfig->hasKey("CandidateSelectionKeys"))
    m_cfgCandidateSelectionKeys =
        moduleConfig->stringValueForKey("CandidateSelectionKeys");
  else
    m_cfgCandidateSelectionKeys = "";

  if (moduleConfig->hasKey("CandidateCursorAtEndOfTargetBlock"))
    m_cfgCandidateCursorAtEndOfTargetBlock =
        moduleConfig->isKeyTrue("CandidateCursorAtEndOfTargetBlock");

  if (moduleConfig->hasKey("UseCharactersSupportedByEncoding")) {
    string encoding =
        moduleConfig->stringValueForKey("UseCharactersSupportedByEncoding");

    // if (encoding != m_cfgUseCharactersSupportedByEncoding)
    //     m_LM->flushCache();

    m_cfgUseCharactersSupportedByEncoding = encoding;
  }

  if (moduleConfig->hasKey("ShowCandidateListWithSpace")) {
    m_cfgShowCandidateListWithSpace =
        moduleConfig->isKeyTrue("ShowCandidateListWithSpace");
  }

  if (moduleConfig->hasKey("ClearComposingTextWithEsc")) {
    m_cfgClearComposingTextWithEsc =
        moduleConfig->isKeyTrue("ClearComposingTextWithEsc");
  }

  if (moduleConfig->hasKey("ComposingTextBufferSize")) {
    size_t s = (size_t)moduleConfig->intValueForKey("ComposingTextBufferSize");

    if (s > 0) m_cfgComposingTextBufferSize = s;
  }

  if (moduleConfig->hasKey("ShiftKeyAlwaysCommitUppercaseCharacters")) {
    m_cfgShiftKeyAlwaysCommitUppercaseCharacters =
        moduleConfig->isKeyTrue("ShiftKeyAlwaysCommitUppercaseCharacters");
  } else {
    m_cfgShiftKeyAlwaysCommitUppercaseCharacters = false;
  }

  m_cfgBacktickPunctuationPrefix =
      moduleConfig->hasKey("BacktickPunctuationPrefix") &&
      moduleConfig->isKeyTrue("BacktickPunctuationPrefix");

  m_cfgShowSymbolMenu = !moduleConfig->hasKey("ShowSymbolMenu") ||
                        moduleConfig->isKeyTrue("ShowSymbolMenu");

  m_cfgLearningPaused = moduleConfig->hasKey("LearningPaused") &&
                        moduleConfig->isKeyTrue("LearningPaused");
  m_LM->setLearningPaused(m_cfgLearningPaused);

  // BearSpark: a phrase the user added comes first, as it did on 1.6.3.
  m_cfgUserPhrasesFirst = !moduleConfig->hasKey("UserPhrasesFirst") ||
                          moduleConfig->isKeyTrue("UserPhrasesFirst");
  m_LM->setUserPhrasesFirst(m_cfgUserPhrasesFirst);

#if CHIAKEY_TYPING_LOGS
  m_cfgTypingRepairLog = moduleConfig->hasKey("TypingRepairLog") &&
                         moduleConfig->isKeyTrue("TypingRepairLog");
  if (!m_cfgTypingRepairLog) m_typingRepairCounts.clear();

  m_cfgTypingSentenceLog = moduleConfig->hasKey("TypingSentenceLog") &&
                           moduleConfig->isKeyTrue("TypingSentenceLog");
  if (!m_cfgTypingSentenceLog) m_sentenceRecords.clear();
#endif
  if (moduleConfig->hasKey("ShowEmojiCandidates")) {
    m_cfgShowEmojiCandidates = moduleConfig->isKeyTrue("ShowEmojiCandidates");
  } else {
    m_cfgShowEmojiCandidates = false;
  }
  // About 0.5 MB once read, so it waits until someone wants emoji.
  if (m_cfgShowEmojiCandidates && !m_emojiLoaded) {
    OVIMSmartMandarinLoadCandidateTable(
        OVPathHelper::PathCat(m_dataTablesPath, "emoji-zh-hant.txt"),
        m_emojiTable);
    m_emojiLoaded = true;
  }

  m_cfgShowRareCharacters = moduleConfig->hasKey("ShowRareCharacters") &&
                            moduleConfig->isKeyTrue("ShowRareCharacters");
  bool hideSimplified =
      moduleConfig->hasKey("HideSimplifiedCharacters") &&
      moduleConfig->isKeyTrue("HideSimplifiedCharacters");
  if (hideSimplified && !m_simplifiedCharactersLoaded) {
    OVIMSmartMandarinLoadCharacterList(
        OVPathHelper::PathCat(m_dataTablesPath, "simplified-characters.txt"),
        m_simplifiedCharacters);
    m_simplifiedCharactersLoaded = true;
  }
  // The lexicon caches each reading's filtered answer.
  if (hideSimplified != m_cfgHideSimplifiedCharacters && m_LM)
    m_LM->flushCache();
  m_cfgHideSimplifiedCharacters = hideSimplified;
  m_cfgShowAccessoryRow = !moduleConfig->hasKey("ShowAccessoryRow") ||
                          moduleConfig->isKeyTrue("ShowAccessoryRow");
  m_cfgTabCycleShowsReading = moduleConfig->hasKey("TabCycleShowsReading") &&
                              moduleConfig->isKeyTrue("TabCycleShowsReading");
  m_cfgPhraseCompletionGhostText =
      !moduleConfig->hasKey("PhraseCompletionGhostText") ||
      moduleConfig->isKeyTrue("PhraseCompletionGhostText");
  m_cfgOptionKeyTypesDigits = !moduleConfig->hasKey("OptionKeyTypesDigits") ||
                              moduleConfig->isKeyTrue("OptionKeyTypesDigits");
  m_cfgAutoPairBrackets = !moduleConfig->hasKey("AutoPairBrackets") ||
                          moduleConfig->isKeyTrue("AutoPairBrackets");
  m_cfgAutoSpacing = !moduleConfig->hasKey("AutoSpaceBetweenChineseAndEnglish") ||
                     moduleConfig->isKeyTrue("AutoSpaceBetweenChineseAndEnglish");
  // About 100 KB, so it is read only once someone wants it.
  if (m_cfgShowRareCharacters && !m_rareReadingsLoaded) {
    OVIMSmartMandarinLoadRareReadings(
        OVPathHelper::PathCat(m_dataTablesPath, "rare-readings.txt"),
        m_rareReadingTable);
    m_rareReadingsLoaded = true;
  }

  if (moduleConfig->hasKey("MixedAlphanumericalEnabled")) {
    m_cfgMixedAlphanumericalEnabled =
        moduleConfig->isKeyTrue("MixedAlphanumericalEnabled");
  } else {
    m_cfgMixedAlphanumericalEnabled = false;
  }

  if (m_cfgUseCharactersSupportedByEncoding.length())
    if (!loaderService->encodingService()->isEncodingSupported(
            m_cfgUseCharactersSupportedByEncoding))
      m_cfgUseCharactersSupportedByEncoding = "";

  // loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "Using keyboard layout: "
  // << m_cfgKeyboardLayout << endl;
  // loaderService->logger(OVIMMANDARIN_IDENTIFIER) << "Candidate cursor
  // precesdes block: " << m_cfgCandidateCursorAtEndOfTargetBlock << endl;

  m_LM->flushCache();
  m_LM->loadUserBigramCache();
  m_LM->loadUserCandidateOverrideCache();
}

void OVIMSmartMandarin::saveConfig(OVKeyValueMap* moduleConfig,
                                   OVLoaderService* loaderService) {
  moduleConfig->setKeyStringValue("KeyboardLayout", m_cfgKeyboardLayout);
  moduleConfig->setKeyBoolValue("CandidateCursorAtEndOfTargetBlock",
                                m_cfgCandidateCursorAtEndOfTargetBlock);
  moduleConfig->setKeyStringValue("UseCharactersSupportedByEncoding",
                                  m_cfgUseCharactersSupportedByEncoding);
  moduleConfig->setKeyBoolValue("ShowCandidateListWithSpace",
                                m_cfgShowCandidateListWithSpace);
  moduleConfig->setKeyBoolValue("ClearComposingTextWithEsc",
                                m_cfgClearComposingTextWithEsc);
  moduleConfig->setKeyBoolValue("ShiftKeyAlwaysCommitUppercaseCharacters",
                                m_cfgShiftKeyAlwaysCommitUppercaseCharacters);
  moduleConfig->setKeyBoolValue("BacktickPunctuationPrefix",
                                m_cfgBacktickPunctuationPrefix);
  moduleConfig->setKeyBoolValue("ShowSymbolMenu", m_cfgShowSymbolMenu);
  moduleConfig->setKeyBoolValue("LearningPaused", m_cfgLearningPaused);
#if CHIAKEY_TYPING_LOGS
  moduleConfig->setKeyBoolValue("TypingRepairLog", m_cfgTypingRepairLog);
  moduleConfig->setKeyBoolValue("TypingSentenceLog", m_cfgTypingSentenceLog);
#endif
  moduleConfig->setKeyBoolValue("MixedAlphanumericalEnabled",
                                m_cfgMixedAlphanumericalEnabled);
  moduleConfig->setKeyBoolValue("ShowEmojiCandidates",
                                m_cfgShowEmojiCandidates);
  moduleConfig->setKeyBoolValue("ShowRareCharacters", m_cfgShowRareCharacters);
  moduleConfig->setKeyBoolValue("HideSimplifiedCharacters",
                                m_cfgHideSimplifiedCharacters);
  moduleConfig->setKeyBoolValue("UserPhrasesFirst", m_cfgUserPhrasesFirst);
  moduleConfig->setKeyBoolValue("ShowAccessoryRow", m_cfgShowAccessoryRow);
  moduleConfig->setKeyBoolValue("TabCycleShowsReading",
                                m_cfgTabCycleShowsReading);
  moduleConfig->setKeyBoolValue("OptionKeyTypesDigits",
                                m_cfgOptionKeyTypesDigits);
  moduleConfig->setKeyBoolValue("AutoPairBrackets", m_cfgAutoPairBrackets);
  moduleConfig->setKeyBoolValue("AutoSpaceBetweenChineseAndEnglish",
                                m_cfgAutoSpacing);

  moduleConfig->setKeyIntValue("ComposingTextBufferSize",
                               (int)m_cfgComposingTextBufferSize);

  if (m_cfgCandidateSelectionKeys.size())
    moduleConfig->setKeyStringValue("CandidateSelectionKeys",
                                    m_cfgCandidateSelectionKeys);
}

};  // namespace OpenVanilla
