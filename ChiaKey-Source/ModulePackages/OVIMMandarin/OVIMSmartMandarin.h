//
// OVIMSmartMandarin.h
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

#ifndef OVIMSmartMandarin_h
#define OVIMSmartMandarin_h

#ifndef OV_USE_SQLITE
#define OV_USE_SQLITE
#endif

#if defined(__APPLE__)
#include <OpenVanilla/OpenVanilla.h>
#else
#include "OpenVanilla.h"
#endif

#include "Mandarin.h"
#include "Manjusri.h"
#include "OVAFAssociatedPhrase.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <stdint.h>

// The typing logs keep what is typed, so only macOS dev-install builds
// (CHIAKEY_DEV_LOGGING) compile them; release binaries carry none of the code.
#if CHIAKEY_DEV_LOGGING && defined(__APPLE__)
#define CHIAKEY_TYPING_LOGS 1
#include "OVIMMandarinSentenceLog.h"
#include "OVIMMandarinTypingRepair.h"
#define CHIAKEY_TYPING_LOG(...) __VA_ARGS__
#else
#define CHIAKEY_TYPING_LOGS 0
#define CHIAKEY_TYPING_LOG(...)
#endif

namespace OpenVanilla {
using namespace std;
using namespace Formosa::Mandarin;
using namespace Manjusri;

class OVIMSmartMandarin;

// Text to the extra candidates it brings: a candidate's text to its emoji,
// or parts typed in a row to the character they make (水水水 to 淼).
//
// Kept as the table file's own text plus the rows' offsets, sorted by key: a
// map of strings costs about seven times the file (han-compositions.txt, 1 MB
// on disk, took 7.3 MB as a map; this way it takes 1.2 MB). A row is
// "<key>\t<value> <value> ...", ended by '\n'; a key on several rows has all
// their values, in the order they were added.
class CandidateTable {
 public:
  void clear() {
    string().swap(m_text);
    vector<uint32_t>().swap(m_rows);
  }
  bool empty() const { return m_rows.empty(); }
  size_t size() const { return m_rows.size(); }

  // Takes a whole table file's text; lines without a tab, or starting with
  // '#', are skipped. Replaces what was there.
  void assignText(string& text) {
    clear();
    m_text.swap(text);
    size_t from = 0;
    while (from < m_text.size()) {
      size_t end = m_text.find('\n', from);
      if (end == string::npos) {
        m_text += '\n';
        end = m_text.size() - 1;
      }
      if (m_text[from] != '#' && m_text.find('\t', from) < end)
        m_rows.push_back((uint32_t)from);
      from = end + 1;
    }
    finish();
  }
  // Adds a row; values are separated by spaces. Call finish() after the last.
  void add(const string& key, const string& values) {
    m_rows.push_back((uint32_t)m_text.size());
    m_text += key;
    m_text += '\t';
    m_text += values;
    m_text += '\n';
  }
  void finish() {
    stable_sort(m_rows.begin(), m_rows.end(), RowLess(m_text));
    m_text.shrink_to_fit();
    m_rows.shrink_to_fit();
  }

  bool contains(const string& key) const {
    pair<RowIterator, RowIterator> rows = equalRange(key);
    return rows.first != rows.second;
  }
  // Appends key's values to values; false when the table has no such key.
  bool find(const string& key, vector<string>& values) const {
    pair<RowIterator, RowIterator> rows = equalRange(key);
    for (RowIterator row = rows.first; row != rows.second; ++row) {
      size_t at = *row + key.size() + 1;
      while (at < m_text.size() && m_text[at] != '\n') {
        size_t end = at;
        while (end < m_text.size() && !isspace((unsigned char)m_text[end]))
          end++;
        if (end > at) values.push_back(m_text.substr(at, end - at));
        if (m_text[end] == '\n') break;
        at = end + 1;
      }
    }
    return rows.first != rows.second;
  }

 private:
  typedef vector<uint32_t>::const_iterator RowIterator;

  // A row's key against a string, byte by byte as std::string compares.
  static int compareKey(const string& text, uint32_t row, const char* key,
                        size_t keyLength) {
    size_t length = text.find('\t', row) - row;
    int order = memcmp(text.data() + row, key, min(length, keyLength));
    if (order) return order;
    return length < keyLength ? -1 : (length > keyLength ? 1 : 0);
  }
  struct RowLess {
    const string& m_text;
    explicit RowLess(const string& text) : m_text(text) {}
    bool operator()(uint32_t a, uint32_t b) const {
      size_t length = m_text.find('\t', b) - b;
      return compareKey(m_text, a, m_text.data() + b, length) < 0;
    }
  };
  pair<RowIterator, RowIterator> equalRange(const string& key) const {
    RowIterator low = m_rows.begin(), high = m_rows.end();
    while (low < high) {  // first row not less than key
      RowIterator middle = low + (high - low) / 2;
      if (compareKey(m_text, *middle, key.data(), key.size()) < 0)
        low = middle + 1;
      else
        high = middle;
    }
    RowIterator end = low;
    while (end != m_rows.end() &&
           compareKey(m_text, *end, key.data(), key.size()) == 0)
      ++end;
    return make_pair(low, end);
  }

  string m_text;
  vector<uint32_t> m_rows;
};

class CandidateFilter {
 public:
  virtual bool shouldPass(const string& text) = 0;
};

struct PhraseCompletion {
  Unigram phrase;
  size_t prefixLength = 0;
  string suffix;
};

// Auto spacing: a half-width space between a Han character and an ASCII
// letter or digit (這個 github 還, 我有 3 台), never inside a run of either, so
// a URL, a path or an email stays whole. A number before a date or time unit
// stays attached (12月17日, 3點).
static inline unsigned int ManjusriCodePoint(const string& character) {
  if (character.empty()) return 0;
  unsigned char c = character[0];
  if (c < 0x80) return c;
  size_t extra = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : 1;
  unsigned int value = c & (0x3F >> extra);
  for (size_t i = 1; i <= extra && i < character.size(); i++)
    value = (value << 6) | (character[i] & 0x3F);
  return value;
}

static inline bool ManjusriIsHan(unsigned int c) {
  return (c >= 0x3400 && c <= 0x4DBF) || (c >= 0x4E00 && c <= 0x9FFF) ||
         (c >= 0xF900 && c <= 0xFAFF) || (c >= 0x20000 && c <= 0x3FFFF);
}

static inline bool ManjusriIsAlphanumeric(unsigned int c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
         (c >= '0' && c <= '9');
}

static inline bool ManjusriNeedsSpaceBetween(const string& before,
                                             const string& after) {
  unsigned int a = ManjusriCodePoint(before), b = ManjusriCodePoint(after);
  if (ManjusriIsHan(a)) return ManjusriIsAlphanumeric(b);
  if (!ManjusriIsAlphanumeric(a) || !ManjusriIsHan(b)) return false;
  if (a >= '0' && a <= '9') {
    static const char* const kUnits[] = {"年", "月", "日", "號", "時",
                                         "點", "分", "秒"};
    for (size_t i = 0; i < sizeof(kUnits) / sizeof(kUnits[0]); i++)
      if (after == kUnits[i]) return false;
  }
  return true;
}

class ManjusriComposer {
 public:
  // we don't own lm
  ManjusriComposer(LanguageModel* lm)
      : m_graph(lm /* , 20 */ /* pinyin */),
        m_LM(lm),
        m_cursorLeftBound(0),
        m_cursorRightBound(0),
        m_keysCandidateIndex(string::npos),
        m_keysCandidateBlock(0),
        m_accessoryCandidateCount(0),
        m_latestCandidateSkipsLearning(),
        m_autoSpacing(false) {
    m_pendingStartEnd = 0;
  }

  // On, the composed text has a space between Han characters and ASCII
  // letters or digits; see ManjusriNeedsSpaceBetween(). preceding is the
  // last character committed before the composed text, which the first one
  // is spaced against. Both take effect at the next update().
  void setAutoSpacing(bool on) { m_autoSpacing = on; }
  void setPrecedingCharacter(const string& character) {
    m_precedingCharacter = character;
  }
  // The layout mixed input types with, or 0 when it is off; see
  // showTypedKeysForLastWord(). Takes effect at the next update().
  void setTypedKeysLayout(const BopomofoKeyboardLayout* layout) {
    m_typedKeysLayout = layout;
  }

  // The composed text without the spaces auto spacing adds.
  const string plainComposedString() { return m_plainComposedString; }

  void clear() {
    m_pendingStartEnd = 0;
    m_graph.clear();
    m_latestCandidate.clear();
    m_latestCandidateContextPicks.clear();
    update();
  }

  bool insertAt(size_t index, const string qstring, StringFilter* filter = 0) {
    // A sentence-start pick made at the end of the input could only be keyed
    // to EOS; the reading typed right after it is the context it belongs to.
    // Learned before the build so the rebuilt node keeps the pick.
    if (m_pendingStartEnd && index == m_pendingStartEnd)
      m_LM->cacheContextOverrideSelection(
          m_LM->sentenceStartContext(qstring), m_pendingStartQString,
          m_pendingStartText);
    m_pendingStartEnd = 0;
    return m_graph.insertQueryBlockAndBuild(qstring, index, filter);
  }

  void deleteAt(size_t index, StringFilter* filter = 0) {
    m_pendingStartEnd = 0;
    m_graph.removeQueryBlockAndBuild(index, filter);
  }

  void backspaceAt(size_t index, StringFilter* filter = 0) {
    m_pendingStartEnd = 0;
    m_graph.removeQueryBlockAndBuild(index - 1, filter);
  }

  bool toggleForcedBreakAt(size_t index, StringFilter* filter = 0) {
    m_pendingStartEnd = 0;
    return m_graph.toggleForcedBreakAt(index, filter);
  }

  size_t cursorLeftBound() { return m_cursorLeftBound; }

  size_t cursorRightBound() { return m_cursorRightBound; }

  const string composedString() { return m_composedString; }

  vector<PhraseCompletion> phraseCompletions(StringFilter* filter = 0,
                                             BPMF partial = BPMF()) {
    struct NextReadingFilter : StringFilter {
      BPMF partial;
      explicit NextReadingFilter(BPMF value) : partial(value) {}
      bool shouldPass(const string& reading) {
        if (reading.size() != 2) return false;
        BPMF full = BPMF::FromAbsoluteOrderString(reading);
        return !full.isEmpty() && full.absoluteOrderString() == reading &&
               full.composedString().compare(0, partial.composedString().size(),
                                             partial.composedString()) == 0;
      }
    } nextReadingFilter(partial);
    vector<PhraseCompletion> results;
    set<string> seen;
    vector<string> chars = OVUTF8Helper::SplitStringByCodePoint(m_composedString);
    StringVector readings = m_graph.queryBlocks();
    // Completion relies on one reading block per Han character.
    if (readings.size() != chars.size() + 2 || chars.empty()) return results;
    // a completion adds at least one syllable to the prefix
    size_t maxPrefix =
        min(chars.size(), m_LM->lexiconParameters().maxPhraseSyllables - 1);
    for (size_t length = maxPrefix; length >= 1; --length) {
      if (m_graph.phraseCrossesForcedBreak(readings.size() - 1 - length,
                                          length)) continue;
      string text, reading;
      bool valid = true;
      for (size_t i = chars.size() - length; i < chars.size(); ++i) {
        unsigned int cp = OVUTF8Helper::CodePointFromSingleUTF8String(chars[i]);
        if (!((cp >= 0x3400 && cp <= 0x9fff) ||
              (cp >= 0x20000 && cp <= 0x323af)) || readings[i + 1].size() != 2) {
          valid = false;
          break;
        }
        text += chars[i];
        reading += readings[i + 1];
      }
      if (!valid) continue;
      // Automatic composition is provisional: a partial next reading may
      // disambiguate the preceding homophones. Preserve existing overrides.
      const size_t prefixStart = readings.size() - 1 - length;
      bool textLocked = false;
      for (auto iter = m_latestFastPath.begin();
           iter + 1 != m_latestFastPath.end(); ++iter) {
        const Node& node = *iter->nodePointer;
        Location location = node.location();
        if (node.isOverridden() && location.first < readings.size() - 1 &&
            location.first + location.second > prefixStart) textLocked = true;
      }
      UnigramVector matches = m_LM->findPhraseCompletions(
          reading, text, filter, partial.isEmpty() ? 0 : &nextReadingFilter,
          !partial.isEmpty() && !textLocked);
      for (const Unigram& phrase : matches) {
        vector<string> full = OVUTF8Helper::SplitStringByCodePoint(phrase.current);
        if (phrase.queryString.size() != full.size() * 2) continue;
        bool validReading = true;
        for (size_t i = 0; i < phrase.queryString.size(); i += 2) {
          string syllable = phrase.queryString.substr(i, 2);
          BPMF bpmf = BPMF::FromAbsoluteOrderString(syllable);
          if (bpmf.isEmpty() || bpmf.absoluteOrderString() != syllable)
            validReading = false;
        }
        if (!validReading) continue;
        string suffix = SVH::Join(SVH::SubVector(full, length, full.size() - length));
        if (!seen.insert(partial.isEmpty() ? suffix : phrase.current).second) continue;
        PhraseCompletion completion;
        completion.phrase = phrase;
        completion.prefixLength = length;
        completion.suffix = suffix;
        results.push_back(completion);
        if (results.size() == 3) return results;
      }
      if (!results.empty()) return results;
    }
    return results;
  }

  bool acceptPhraseCompletion(const PhraseCompletion& completion,
                              StringFilter* filter = 0) {
    if (completion.suffix.empty() || completion.prefixLength >
        m_cursorRightBound - m_cursorLeftBound) return false;
    // Stage the graph so missing readings or a forced break cannot partially
    // insert a completion or disturb the existing selected candidates.
    Graph staged(m_graph);
    size_t end = m_cursorRightBound;
    for (size_t i = completion.prefixLength * 2;
         i < completion.phrase.queryString.size(); i += 2) {
      if (!staged.insertQueryBlockAndBuild(
              completion.phrase.queryString.substr(i, 2), end++, filter))
        return false;
    }
    CandidateVector candidates = staged.candidatesAtIndex(end, true);
    for (const Candidate& candidate : candidates) {
      const Node& node = *candidate.second;
      if (node.location().first == m_cursorRightBound - completion.prefixLength &&
          node.queryString() == completion.phrase.queryString &&
          candidate.first.first == completion.phrase.current) {
        staged.overrideNodeCandidate(node, completion.phrase.current, false);
        m_graph = staged;
        m_latestCandidate.clear();
        m_latestCandidateContextPicks.clear();
        update();
        return true;
      }
    }
    return false;
  }

#if CHIAKEY_TYPING_LOGS
  const SentenceWords onScreenWords() {
    SentenceWords results;
    if (m_latestFastPath.size() < 3) return results;
    const StringVector blocks = m_graph.queryBlocks();
    for (FastPath::const_iterator iter = m_latestFastPath.begin() + 1;
         iter != (m_latestFastPath.end() - 2); ++iter) {
      const Location loc = (*(*iter).nodePointer).location();
      SentenceWord word;
      for (size_t i = loc.first; i < loc.first + loc.second && i < blocks.size();
           ++i)
        word.readings.push_back(blocks[i]);
      word.text = (*iter).text;
      results.push_back(word);
    }
    return results;
  }
#endif

  const vector<string> composedStringAsTextSegments() {
    vector<string> results;
    for (size_t i = 0; i < m_latestFastPath.size(); i++) {
      const string& text = m_latestFastPath[i].text;
      if (text.empty()) continue;
      results.push_back(spaceBefore(i) ? " " + text : text);
    }
    return results;
  }

  const vector<pair<size_t, size_t> > wordSegments() {
    vector<pair<size_t, size_t> > results;

    if (m_latestFastPath.size() < 3) return results;

    // In characters, not reading blocks; see characterOffsetForCursor().
    size_t offset = 0;
    for (FastPath::const_iterator iter = m_latestFastPath.begin() + 1;
         iter != (m_latestFastPath.end() - 2); ++iter) {
      if (spaceBefore(iter - m_latestFastPath.begin())) offset++;
      size_t length = OVUTF8Helper::SplitStringByCodePoint((*iter).text).size();
      results.push_back(pair<size_t, size_t>(offset, length));
      offset += length;
    }

    /*
                if (m_latestPath.size() < 3)
                    return results;

                for (Path::const_iterator iter = m_latestPath.begin() + 1; iter
       != (m_latestPath.end() - 2); ++iter) { Location loc =
       (*(*iter).second).location();

                    results.push_back(pair<size_t, size_t>(loc.first -
       m_cursorLeftBound, loc.second));
                }
    */

    return results;
  }

  const pair<bool, string> shift() {
    if (m_latestFastPath.size() < 3) return pair<bool, string>(false, "");

    const Node& node = *(m_latestFastPath[1].nodePointer);
    const Node& node2 = *(m_latestFastPath[2].nodePointer);

    /*
                if (m_latestPath.size() < 3)
                    return string();

                const StringScoreNodeSetIteratorPair& ssnsip = m_latestPath[1];
                const Node& node = *(ssnsip.second);
                Location loc = node.location(); */

    bool spaced = spaceBefore(1);
    m_lastShiftAddedSpace = false;
    pair<bool, string> shifted = m_graph.shiftNodeAndMaintainPathWalk(
        node, node2, m_latestFastPath[1].text, m_latestFastPath[2].text);
    if (shifted.first && shifted.second.size()) {
      vector<string> characters =
          OVUTF8Helper::SplitStringByCodePoint(shifted.second);
      m_precedingCharacter = characters.back();
      if (spaced) {
        shifted.second = " " + shifted.second;
        m_lastShiftAddedSpace = true;
      }
    }
    return shifted;
  }

  // Whether the text the last shift() returned starts with a space auto
  // spacing put there: one more character than the blocks it took.
  bool lastShiftAddedSpace() const { return m_lastShiftAddedSpace; }

  // A node's text can run longer than its reading -- a reading picked as the
  // text itself shows two or more characters for one block -- so cursor
  // positions are mapped through the walked path instead of being used as
  // character offsets.
  size_t characterOffsetForCursor(size_t cursor) {
    size_t offset = 0;
    if (m_latestFastPath.size() < 3) return 0;
    for (FastPath::const_iterator iter = m_latestFastPath.begin() + 1;
         iter != (m_latestFastPath.end() - 2); ++iter) {
      Location loc = (*(*iter).nodePointer).location();
      size_t length = OVUTF8Helper::SplitStringByCodePoint((*iter).text).size();
      if (loc.first < cursor && spaceBefore(iter - m_latestFastPath.begin()))
        offset++;
      if (loc.first + loc.second <= cursor) {
        offset += length;
      } else {
        if (loc.first < cursor) offset += min(length, cursor - loc.first);
        break;
      }
    }
    return offset;
  }

  // The last count characters before cursor, or empty when an emoji, reading
  // or passthru word is among them. Characters walked together as one word
  // count too: 大區 is a word yet still makes 奩.
  string charactersBeforeCursor(size_t cursor, size_t count) {
    vector<string> characters;
    if (m_latestFastPath.size() < 3) return string();
    for (FastPath::const_iterator iter = m_latestFastPath.begin() + 1;
         iter != (m_latestFastPath.end() - 2); ++iter) {
      Location loc = (*(*iter).nodePointer).location();
      if (loc.first >= cursor) break;
      vector<string> text = OVUTF8Helper::SplitStringByCodePoint((*iter).text);
      if (text.size() != loc.second) return string();
      size_t take = min(loc.second, cursor - loc.first);
      for (size_t i = 0; i < take; i++) characters.push_back(text[i]);
    }
    if (characters.size() < count) return string();
    size_t from = characters.size() - count;
    string result;
    for (size_t i = from; i < characters.size(); i++) result += characters[i];
    return result;
  }

  void update() {
    StringVector qblocks = m_graph.queryBlocks();
    if (!qblocks.size()) {
      clear();
      return;
    }

    /*
    // use aggressive walk
    vector<Path> paths = m_graph.walk("", Location(0, 0), true);
    if (!paths.size()) {
        clear();
        return;
    }

    m_latestPath = paths[0];

    */

    m_latestFastPath = m_graph.fastWalk("", Location(0, 0));
    if (!m_latestFastPath.size()) {
      clear();
      return;
    }

    m_cursorLeftBound = 1;
    m_cursorRightBound = qblocks.size() - 1;

    showTypedKeysForLastWord();

    m_plainComposedString = FastPathAsString(m_latestFastPath);
    m_spaceBefore.assign(m_latestFastPath.size(), false);
    m_composedString.clear();
    string previous = m_precedingCharacter;
    for (size_t i = 0; i < m_latestFastPath.size(); i++) {
      const string& text = m_latestFastPath[i].text;
      if (text.empty()) continue;
      vector<string> characters = OVUTF8Helper::SplitStringByCodePoint(text);
      if (m_autoSpacing && previous.size() &&
          ManjusriNeedsSpaceBetween(previous, characters.front())) {
        m_spaceBefore[i] = true;
        m_composedString += " ";
      }
      m_composedString += text;
      previous = characters.back();
    }

    // cerr << "update result: " << m_latestFastPath << endl;
  }

  // emoji, when given, adds each of the first few candidates' emoji right
  // after that candidate. keyLayout, when given, offers the keys a toneless
  // syllable was typed with, for English that read as Bopomofo (ai as 摸).
  // rare, when given, adds the rare characters read like the block on its own
  // after every word (ㄗㄞ: 栽 災 哉 … then 𢦏).
  // symbols, when given, adds the marks related to a punctuation key's own
  // (。: … 》 > and so on), looked up by the key, then by its marks.
  vector<string> collectCandidates(size_t cursor,
                                   bool candidateCursorAtEndOfTargetBlock,
                                   const CandidateTable* emoji = 0,
                                   const BopomofoKeyboardLayout* keyLayout = 0,
                                   const CandidateTable* rare = 0,
                                   const CandidateTable* symbols = 0) {
    static const size_t kEmojiSourceCandidates = 5;
    static const size_t kMaxEmojiCandidates = 10;
    vector<string> results;

    // the annotated form lists the same candidates in the same order, so the
    // picks stay aligned by construction rather than by a text lookup
    AnnotatedCandidateVector annotated = m_graph.annotatedCandidatesAtIndex(
        cursor, m_latestFastPath, candidateCursorAtEndOfTargetBlock);

    m_latestCandidate.clear();
    m_latestCandidateContextPicks.clear();
    m_latestCandidateSkipsLearning.clear();
    set<string> offeredEmoji;
    for (AnnotatedCandidateVector::iterator iter = annotated.begin();
         iter != annotated.end(); ++iter) {
      results.push_back((*iter).text);
      m_latestCandidate.push_back(Candidate(
          pair<string, size_t>((*iter).text, (*iter).indexInNode),
          (*iter).node));
      m_latestCandidateContextPicks.push_back((*iter).origin ==
                                              kCandidateOriginBigram);
      m_latestCandidateSkipsLearning.push_back(false);

      if (!emoji || iter - annotated.begin() >= (ptrdiff_t)kEmojiSourceCandidates)
        continue;
      vector<string> found;
      if (!emoji->find((*iter).text, found)) continue;
      for (vector<string>::const_iterator e = found.begin();
           e != found.end() &&
           offeredEmoji.size() < kMaxEmojiCandidates;
           ++e) {
        if (!offeredEmoji.insert(*e).second) continue;
        // Takes the place of the text it was found for.
        results.push_back(*e);
        m_latestCandidate.push_back(
            Candidate(pair<string, size_t>(*e, 0), (*iter).node));
        m_latestCandidateContextPicks.push_back(false);
        m_latestCandidateSkipsLearning.push_back(true);
      }
    }

    // Like an emoji, a rare character takes the place of the block it was
    // found for and is never learned.
    if (rare) {
      for (AnnotatedCandidateVector::iterator iter = annotated.begin();
           iter != annotated.end(); ++iter) {
        const Node& node = *(*iter).node;
        if (node.location().second != 1) continue;
        vector<string> found;
        if (!rare->find(node.queryString(), found)) break;
        for (vector<string>::const_iterator c = found.begin();
             c != found.end(); ++c) {
          if (find(results.begin(), results.end(), *c) != results.end())
            continue;
          results.push_back(*c);
          m_latestCandidate.push_back(
              Candidate(pair<string, size_t>(*c, 0), (*iter).node));
          m_latestCandidateContextPicks.push_back(false);
          m_latestCandidateSkipsLearning.push_back(true);
        }
        break;
      }
    }

    // Neither is a symbol: 。 stays what the key types next time.
    if (symbols && !annotated.empty()) {
      static const string prefix = "_punctuation_";
      NodeSet::const_iterator node = annotated.front().node;
      const string query = (*node).queryString();
      vector<string> found;
      if (query.compare(0, prefix.size(), prefix) == 0 &&
          query != "_punctuation_list") {
        symbols->find(query.substr(query.size() - 1), found);
        for (AnnotatedCandidateVector::iterator iter = annotated.begin();
             found.empty() && iter != annotated.end(); ++iter)
          if ((*iter).node == node) symbols->find((*iter).text, found);
      }
      for (vector<string>::const_iterator c = found.begin(); c != found.end();
           ++c) {
        if (find(results.begin(), results.end(), *c) != results.end()) continue;
        results.push_back(*c);
        m_latestCandidate.push_back(
            Candidate(pair<string, size_t>(*c, 0), node));
        m_latestCandidateContextPicks.push_back(false);
        m_latestCandidateSkipsLearning.push_back(true);
      }
    }

    // The reading itself comes last, for when the Bopomofo is what should be
    // typed. It belongs to the block the first candidate replaces.
    bool readingOffered = false;
    if (!annotated.empty()) {
      string reading = ComposedReading((*annotated.front().node).queryString());
      if (reading.size() &&
          find(results.begin(), results.end(), reading) == results.end()) {
        results.push_back(reading);
        m_latestCandidate.push_back(Candidate(pair<string, size_t>(reading, 0),
                                              annotated.front().node));
        m_latestCandidateContextPicks.push_back(false);
        m_latestCandidateSkipsLearning.push_back(true);
        readingOffered = true;
      }
    }

    // The keys go just before the reading. Choosing them is not an override
    // of the node: the caller swaps the block for one passthru per letter, so
    // the entry here only keeps the vectors aligned.
    m_keysCandidateIndex = string::npos;
    m_accessoryCandidateCount = readingOffered ? 1 : 0;
    if (keyLayout && !annotated.empty()) {
      const Node& node = *annotated.front().node;
      string keys = KeysForBlock(node.queryString(), keyLayout);
      if (node.location().second == 1 && keys.size() &&
          find(results.begin(), results.end(), keys) == results.end()) {
        size_t at = results.size() - (readingOffered ? 1 : 0);
        results.insert(results.begin() + at, keys);
        m_latestCandidate.insert(
            m_latestCandidate.begin() + at,
            Candidate(pair<string, size_t>(keys, 0), annotated.front().node));
        m_latestCandidateContextPicks.insert(
            m_latestCandidateContextPicks.begin() + at, false);
        m_latestCandidateSkipsLearning.insert(
            m_latestCandidateSkipsLearning.begin() + at, true);
        m_keysCandidateIndex = at;
        m_keysCandidateBlock = node.location().first;
        m_keysCandidate = keys;
        m_accessoryCandidateCount++;
      }
    }

    return results;
  }

  // The candidates of the node that covers block index alone (a punctuation
  // mark just typed), in the lexicon's order; empty when there is none.
  vector<string> blockCandidates(size_t index) const {
    vector<string> results;
    CandidateVector candidates = m_graph.candidatesAtIndex(index + 1, true);
    for (CandidateVector::const_iterator iter = candidates.begin();
         iter != candidates.end(); ++iter) {
      Location loc = (*(*iter).second).location();
      if (loc.first == index && loc.second == 1)
        results.push_back((*iter).first.first);
    }
    return results;
  }

  // Shows text for block index, as choosing it in the candidate window would,
  // but learns nothing from it.
  bool overrideBlockText(size_t index, const string& text) {
    CandidateVector candidates = m_graph.candidatesAtIndex(index + 1, true);
    for (CandidateVector::const_iterator iter = candidates.begin();
         iter != candidates.end(); ++iter) {
      const Node& node = *(*iter).second;
      if (node.location().first != index || node.location().second != 1 ||
          (*iter).first.first != text)
        continue;
      if (!m_graph.overrideNodeCandidate(node, text, false)) return false;
      update();
      return true;
    }
    return false;
  }

  // The keys candidate of the last collectCandidates() result: its index (npos
  // when there is none), the block it replaces and the keys themselves.
  size_t keysCandidateIndex() const { return m_keysCandidateIndex; }
  size_t keysCandidateBlock() const { return m_keysCandidateBlock; }
  const string& keysCandidate() const { return m_keysCandidate; }
  void forgetKeysCandidate() { m_keysCandidateIndex = string::npos; }

  // The digits that typed the run of blocks ending at the last one, when
  // two blocks or more were each typed with digits alone (淡淡 is 204204);
  // from gets the run's first block. Empty otherwise.
  string trailingDigitKeys(const BopomofoKeyboardLayout* keyLayout,
                           size_t* from) const {
    StringVector blocks = m_graph.queryBlocks();
    string digits;
    size_t count = 0;
    for (size_t i = blocks.size() - 1; i-- > 1;) {
      string keys = DigitsForBlock(blocks[i], keyLayout);
      if (keys.empty()) break;
      digits = keys + digits;
      count++;
      *from = i;
    }
    return count >= 2 ? digits : string();
  }

  // The digits that typed the last block, or empty.
  string lastBlockDigits(const BopomofoKeyboardLayout* keyLayout) const {
    StringVector blocks = m_graph.queryBlocks();
    if (blocks.size() < 3) return string();
    return DigitsForBlock(blocks[blocks.size() - 2], keyLayout);
  }
  // How many of the last collectCandidates() result close it as accessories:
  // the keys and the reading, never a word.
  size_t accessoryCandidateCount() const { return m_accessoryCandidateCount; }

  // The composed string as it would read with candidate index of the last
  // collectCandidates() result in its block, without choosing it; end gets
  // the character offset just past it.
  string composedStringWithCandidate(size_t index, size_t* end) {
    vector<string> chars = OVUTF8Helper::SplitStringByCodePoint(m_composedString);
    *end = chars.size();
    if (index >= m_latestCandidate.size()) return m_composedString;
    const Candidate& candi = m_latestCandidate[index];
    Location loc = (*candi.second).location();
    size_t from = min(characterOffsetForCursor(loc.first), chars.size());
    size_t to = max(from, min(characterOffsetForCursor(loc.first + loc.second),
                              chars.size()));
    string result;
    for (size_t i = 0; i < from; i++) result += chars[i];
    result += candi.first.first;
    for (size_t i = to; i < chars.size(); i++) result += chars[i];
    *end = from + OVUTF8Helper::SplitStringByCodePoint(candi.first.first).size();
    return result;
  }

  // aligned with the last collectCandidates() result
  const vector<bool>& latestCandidateContextPicks() const {
    return m_latestCandidateContextPicks;
  }

  // The reading on either side of a node, as LanguageModel::cacheSegmentPick
  // keys them; false when nothing follows it yet.
  bool segmentNeighbours(const Location& location, string* previous,
                         string* next) {
    const StringVector blocks = m_graph.queryBlocks();
    const size_t end = location.first + location.second;
    if (!location.second || end >= blocks.size() ||
        blocks[end] == m_LM->EOSQueryString())
      return false;
    *previous =
        location.first ? blocks[location.first - 1] : m_LM->BOSQueryString();
    *next = blocks[end];
    return true;
  }

  // A pick of a word the walk did not take changes how the readings split:
  // 我們再 over 我們 + 在做. The ordinary stores cannot carry that, since they
  // only change the text a node shows, never which nodes the walk takes, so
  // it is kept between the same two neighbouring readings. A learned split
  // the pick overrules is forgotten, so the last pick in a context wins.
  void learnSegmentFromPick(const Node& node, const string& text,
                            bool onPath) {
    const Location& location = node.location();
    for (size_t i = 1; i + 1 < m_latestFastPath.size(); i++) {
      const Node& other = *(m_latestFastPath[i].nodePointer);
      if (!other.hasLearnedSegment()) continue;
      const Location& at = other.location();
      const bool same = at == location && other.queryString() == node.queryString();
      const bool overlaps = at.first < location.first + location.second &&
                            location.first < at.first + at.second;
      if (same || !overlaps) continue;
      string previous, next;
      if (segmentNeighbours(at, &previous, &next))
        m_LM->removeSegmentPick(previous, other.queryString(), next);
    }

    string previous, next;
    if (!segmentNeighbours(location, &previous, &next)) return;
    if (!onPath)
      m_LM->cacheSegmentPick(previous, node.queryString(), next, text);
    else if (node.hasLearnedSegment())
      // another text for a word already learned here replaces it
      m_LM->cacheSegmentPick(previous, node.queryString(), next, text);
  }

  size_t chooseCandidate(size_t index,
                         bool shouldUpdate = true,
                         bool shouldLearnFromSelection = true) {
    if (index >= m_latestCandidate.size()) return 0;

    // Typing the reading or an emoji says nothing about which word was meant.
    if (index < m_latestCandidateSkipsLearning.size() &&
        m_latestCandidateSkipsLearning[index])
      shouldLearnFromSelection = false;

    bool shouldCacheSelection = shouldLearnFromSelection;
    Candidate& candi = m_latestCandidate[index];
    const Node& node = *(candi.second);

    // we disallow BPMF symbols
    BPMF bpmf = BPMF::FromComposedString(candi.first.first);
    if (!bpmf.isEmpty()) shouldCacheSelection = false;

    // picking the lexicon's text over a bigram's revision is a correction too
    bool keepLexiconFirst = false;
    bool onPath = false;
    for (FastPath::const_iterator fpiter = m_latestFastPath.begin();
         fpiter + 1 < m_latestFastPath.end(); ++fpiter)
      if ((*fpiter).nodePointer == candi.second) {
        const bool shown = (*fpiter).text == candi.first.first;
        keepLexiconFirst = node.carriesUserCorrection() ? shown : !shown;
        onPath = true;
        break;
      }

    // BearSpark: segmentation learning, before the path moves under us.
    if (shouldCacheSelection && !node.isBypassableOverridden() &&
        !OVWildcard::Match(node.queryString(), "_punctuation_*") &&
        !OVWildcard::Match(node.queryString(), "_passthru_*") &&
        !OVWildcard::Match(node.queryString(), "_ctrl_*"))
      learnSegmentFromPick(node, candi.first.first, onPath);

    // a pick must not change the words to its left
    vector<pair<NodeSet::const_iterator, string> > left;
    for (size_t i = 1; i + 1 < m_latestFastPath.size(); i++) {
      const Node& leftNode = *(m_latestFastPath[i].nodePointer);
      if (leftNode.location().first + leftNode.location().second <=
              node.location().first &&
          !leftNode.isOverridden())
        left.push_back(pair<NodeSet::const_iterator, string>(
            m_latestFastPath[i].nodePointer, m_latestFastPath[i].text));
    }

    m_graph.overrideNodeCandidate(node /*.location() */, candi.first.first,
                                  shouldCacheSelection);

    for (size_t i = 0; i < left.size(); i++)
      m_graph.pinNodeText(*(left[i].first), left[i].second);

    if (shouldUpdate) update();

    // remember MSC is more strict on undefined iterator pointer, so we can't go
    // to this path's end, whose node pointer points to graph's m_set's end(),
    // which is a "bad ptr" for MSC
    for (FastPath::iterator fpiter = m_latestFastPath.begin();
         fpiter + 1 != m_latestFastPath.end(); ++fpiter) {
      if ((*(*fpiter).nodePointer).isPreceding(node.location())) {
        string previous = (*(*fpiter).nodePointer).queryString();

        // don't learn from punctuation and friends
        if (!shouldLearnFromSelection ||
            OVWildcard::Match(node.queryString(), "_punctuation_*") ||
            OVWildcard::Match(node.queryString(), "_passthru_*") ||
            OVWildcard::Match(node.queryString(), "_ctrl_*")) {
          continue;
        }

        // The context-keyed override has to be learned here rather than in
        // overrideNodeCandidate(): only the walked path knows which node
        // actually precedes this one. Unlike the bigram below this accepts a
        // BOS predecessor -- "at the start of a sentence" is a real context,
        // and skipping it would leave sentence-initial picks unlearnable,
        // since they could never accumulate the breadth the context-free
        // store now requires. Mirrors the context-free store otherwise: a
        // pick the lexicon would have made anyway needs no override, and
        // clears any stale one.
        if (shouldCacheSelection) {
          string context = previous;
          bool atEnd = false;
          const bool atStart = previous == m_LM->BOSQueryString();
          if (atStart) {
            const StringVector blocks = m_graph.queryBlocks();
            const size_t next = node.location().first + node.location().second;
            if (next < blocks.size()) {
              context = m_LM->sentenceStartContext(blocks[next]);
              atEnd = blocks[next] == m_LM->EOSQueryString();
            }
          }
          m_pendingStartEnd = 0;
          // A 1.x pick kept under the start alone still applies when no pick
          // under the 2.0 key does (Graph::build). Corrected to anything else
          // it has been disowned: a revert to the lexicon's answer writes no
          // 2.0 row to outrank it, so unless it goes it wins again next time.
          if (atStart) {
            const string legacy = m_LM->fetchCachedContextOverrideSelection(
                previous, node.queryString());
            if (legacy.size() && legacy != candi.first.first)
              m_LM->removeCachedContextSelection(previous, node.queryString());
          }
          if (node.isTextLexiconFirstCandidate(candi.first.first) &&
              !keepLexiconFirst) {
            m_LM->removeCachedContextSelection(context, node.queryString());
            // and the pick made when this was still the end of the input
            if (atStart)
              m_LM->removeCachedContextSelection(
                  m_LM->sentenceStartContext(m_LM->EOSQueryString()),
                  node.queryString());
          } else {
            m_LM->cacheContextOverrideSelection(context, node.queryString(),
                                                candi.first.first);
            // queued only when learning: an unpause before the next key would
            // otherwise learn a pick made while paused
            if (atEnd && !m_LM->learningPaused()) {
              m_pendingStartEnd =
                  node.location().first + node.location().second;
              m_pendingStartQString = node.queryString();
              m_pendingStartText = candi.first.first;
            }
          }
        }

        if (previous != m_LM->BOSQueryString()) {
          // cerr << "caching user bigram, preceeding text = " << (*fpiter).text
          // << ", our text = " << candi.first.first << ", so qstring: "
          //     << previous << " + " << node.queryString() << endl;
          m_LM->cacheUserBigram(
              m_LM->combineBigramQueryString(previous, node.queryString()),
              (*fpiter).text, candi.first.first);
        }
      }
    }

    return node.location().first + node.location().second;
  }

  const string currentlyMarkedUnigram(size_t from, size_t to) {
    return SVH::Join(
        SVH::SubVector(OVUTF8Helper::SplitStringByCodePoint(m_plainComposedString),
                       from - m_cursorLeftBound, to - from));
  }

  const pair<bool, string> addUserUnigram(size_t from, size_t to) {
    string qstring =
        SVH::Join(SVH::SubVector(m_graph.queryBlocks(), from, to - from));
    string current = SVH::Join(
        SVH::SubVector(OVUTF8Helper::SplitStringByCodePoint(m_plainComposedString),
                       from - m_cursorLeftBound, to - from));

    // cerr << "adding unigram, qstring: " << qstring << ", current: " <<
    // current << endl;
    bool result = m_LM->addUserUnigram(qstring, current);
    return pair<bool, string>(result, current);
  }

  void logStats(OVLoaderService* loaderService) {
    static double accuBuildTime = 0.0;
    static double accuBuildCount = 0;

    // loaderService->logger("ManjusriComposer") << "LM SQL query count: " <<
    // m_LM->queryCount() << ", cached query: " << m_LM->cachedQueryCount() <<
    // ", hit rate: " << (double)m_LM->cachedQueryCount() /
    // (double)(m_LM->queryCount() + m_LM->cachedQueryCount()) * 100.0 << "%" <<
    // endl; loaderService->logger("ManjusriComposer") << "Last build time: " <<
    // m_graph.lastBuildTime() << " secs, walk time: " << m_graph.lastWalkTime()
    // << " secs" << ", build/walk ratio = " << m_graph.lastBuildTime() /
    // m_graph.lastWalkTime() << endl;

    accuBuildTime += m_graph.lastBuildTime();
    accuBuildCount += 1.0;
    // loaderService->logger("ManjusriComposer") << "Avg build time: " <<
    // accuBuildTime / accuBuildCount << " secs" << endl;

    m_LM->resetQueryCount();
  }

 protected:
  Graph m_graph;
  // a sentence-start pick made at the end of the input, waiting for the
  // reading that follows it; 0 when there is none
  size_t m_pendingStartEnd;
  string m_pendingStartQString;
  string m_pendingStartText;
  //      Path m_latestPath;
  FastPath m_latestFastPath;

  // Composed Bopomofo for a node made of syllable blocks, or empty when any
  // block is something else (punctuation, passthru text and the like).
  static string ComposedReading(const string& queryString) {
    if (queryString.empty() || queryString.size() % 2 || queryString[0] == '_')
      return string();
    string result;
    for (size_t at = 0; at < queryString.size(); at += 2) {
      BPMF syllable = BPMF::FromAbsoluteOrderString(queryString.substr(at, 2));
      if (syllable.isEmpty()) return string();
      result += syllable.composedString();
    }
    return result;
  }

  // The keys keyLayout types a block's lone syllable with, when they are all
  // letters of a toneless syllable (摸 is ai) or all digits, tone or not (但 is
  // 204); empty for anything else (天 is wu0). Covers both a syllable block
  // and the Bopomofo a non-word reading was typed as (ㄕㄟ for go).
  static string KeysForBlock(const string& queryString,
                             const BopomofoKeyboardLayout* keyLayout) {
    static const string kPassthru = "_passthru_";
    BPMF syllable;
    if (queryString.compare(0, kPassthru.size(), kPassthru) == 0) {
      string text = queryString.substr(kPassthru.size());
      while (text.size() && text[text.size() - 1] == ' ')
        text.erase(text.size() - 1);
      syllable = BPMF::FromComposedString(text);
      if (syllable.composedString() != text) return string();
    } else if (queryString.size() == 2 && queryString[0] != '_') {
      syllable = BPMF::FromAbsoluteOrderString(queryString);
    }
    if (syllable.isEmpty()) return string();

    string keys = keyLayout->keySequenceFromSyllable(syllable);
    if (keys.size() < 2) return string();
    bool letters = true, digits = true;
    for (size_t i = 0; i < keys.size(); i++) {
      letters = letters && keys[i] >= 'a' && keys[i] <= 'z';
      digits = digits && keys[i] >= '0' && keys[i] <= '9';
    }
    if (digits || (letters && !syllable.hasToneMarker())) return keys;
    return string();
  }

  // The keys of one block when they are all digits: a passthru digit, or a
  // syllable or its Bopomofo typed with digit keys (但 is 204).
  static string DigitsForBlock(const string& queryString,
                               const BopomofoKeyboardLayout* keyLayout) {
    static const string kPassthru = "_passthru_";
    BPMF syllable;
    if (queryString.compare(0, kPassthru.size(), kPassthru) == 0) {
      string text = queryString.substr(kPassthru.size());
      while (text.size() && text[text.size() - 1] == ' ')
        text.erase(text.size() - 1);
      if (text.size() == 1 && text[0] >= '0' && text[0] <= '9') return text;
      syllable = BPMF::FromComposedString(text);
      if (syllable.composedString() != text) return string();
    } else if (queryString.size() == 2 && queryString[0] != '_') {
      syllable = BPMF::FromAbsoluteOrderString(queryString);
    }
    if (syllable.isEmpty()) return string();
    string keys = keyLayout->keySequenceFromSyllable(syllable);
    for (size_t i = 0; i < keys.size(); i++)
      if (keys[i] < '0' || keys[i] > '9') return string();
    return keys;
  }

  bool spaceBefore(size_t pathIndex) const {
    return pathIndex < m_spaceBefore.size() && m_spaceBefore[pathIndex];
  }

  // A last word of one syllable shows the keys that typed it when the lexicon
  // has those keys as one of its words: mp3 is ㄩㄣˇ on the Standard layout,
  // and lexicon-patches.txt adds mp3 there. Typed alone or last, such keys
  // are almost always the English; before more syllables the lexicon decides,
  // so 運動 and 好運 keep 運. A pick in the candidate window wins, and
  // nothing is learned from this.
  void showTypedKeysForLastWord() {
    // The path ends with two nodes past the last word, as wordSegments() reads
    // it.
    if (!m_typedKeysLayout || m_latestFastPath.size() < 4) return;
    PathNode& last = m_latestFastPath[m_latestFastPath.size() - 3];
    const Node& node = *last.nodePointer;
    const string& queryString = node.queryString();
    if (node.location().second != 1 || node.isOverridden() ||
        queryString.size() != 2 || queryString[0] == '_')
      return;
    BPMF syllable = BPMF::FromAbsoluteOrderString(queryString);
    if (syllable.isEmpty()) return;
    string keys = m_typedKeysLayout->keySequenceFromSyllable(syllable);
    if (keys.size() < 3 || keys == last.text) return;
    // After a lone character the two are more likely a word the lexicon
    // lacks: 維運 and 疏運 come out 維 + 運. Not when that character opens
    // the text, as in 用 mp3 or 聽 mp3.
    if (m_latestFastPath.size() >= 6) {
      const PathNode& previous = m_latestFastPath[m_latestFastPath.size() - 4];
      vector<string> characters =
          OVUTF8Helper::SplitStringByCodePoint(previous.text);
      if (characters.size() == 1 &&
          OVUTF8Helper::CodePointFromSingleUTF8String(characters[0]) >= 0x2e80)
        return;
    }
    vector<string> words = node.candidates();
    if (find(words.begin(), words.end(), keys) != words.end()) last.text = keys;
  }

  const BopomofoKeyboardLayout* m_typedKeysLayout = 0;

  bool m_autoSpacing;
  bool m_lastShiftAddedSpace = false;
  string m_precedingCharacter;
  // aligned with m_latestFastPath: a space goes before that node's text
  vector<bool> m_spaceBefore;
  string m_plainComposedString;

  CandidateVector m_latestCandidate;
  size_t m_keysCandidateIndex;
  size_t m_keysCandidateBlock;
  string m_keysCandidate;
  size_t m_accessoryCandidateCount;
  vector<bool> m_latestCandidateContextPicks;
  // aligned with m_latestCandidate: the reading and emoji, never learned
  vector<bool> m_latestCandidateSkipsLearning;
  string m_composedString;

  LanguageModel* m_LM;

  size_t m_cursorLeftBound;
  size_t m_cursorRightBound;
};

class OVIMSmartMandarinContext : public OVEventHandlingContext {
 public:
  OVIMSmartMandarinContext(OVIMSmartMandarin* module);

  virtual bool wantsShiftRelease() const {
    return m_completionShiftCyclePending && !m_completions.empty();
  }

  virtual bool activateReplacingAroundFilter(const string& identifier) {
    if (identifier != OVAFASSOCIATEDPHRASE_IDENTIFIER) return false;
    m_phraseCompletionEnabled = true;
    return true;
  }

  virtual void startSession(OVLoaderService* loaderService);
  virtual void stopSession(OVLoaderService* loaderService);
  virtual void clear(OVLoaderService* loaderService);
  // Both track the brackets they commit; see m_committedOpenings.
  virtual bool handleKey(OVKey* key, OVTextBuffer* readingText,
                         OVTextBuffer* composingText,
                         OVCandidateService* candidateService,
                         OVLoaderService* loaderService);

  virtual void candidateCanceled(OVCandidateService* candidateService,
                                 OVTextBuffer* readingText,
                                 OVTextBuffer* composingText,
                                 OVLoaderService* loaderService);
  virtual bool candidateSelected(OVCandidateService* candidateService,
                                 const string& text, size_t index,
                                 OVTextBuffer* readingText,
                                 OVTextBuffer* composingText,
                                 OVLoaderService* loaderService);
  virtual bool candidateNonPanelKeyReceived(
      OVCandidateService* candidateService, const OVKey* key,
      OVTextBuffer* readingText, OVTextBuffer* composingText,
      OVLoaderService* loaderService);
  virtual void candidateAccessoryHighlighted(OVCandidateService* candidateService,
                                             size_t index,
                                             OVTextBuffer* readingText,
                                             OVTextBuffer* composingText,
                                             OVLoaderService* loaderService);

  bool hasPhraseCompletions() const { return !m_completions.empty(); }

  // aligned with the candidate list last opened, composed characters first;
  // empty while phrase completions are shown
  vector<bool> latestCandidateContextPicks() const {
    if (!m_completions.empty()) return vector<bool>();
    vector<bool> picks(m_compositionLengths.size(), false);
    const vector<bool>& collected = m_manjusri.latestCandidateContextPicks();
    picks.insert(picks.end(), collected.begin(), collected.end());
    return picks;
  }

 protected:
  const BopomofoKeyboardLayout* currentKeyboardLayout();
  bool addUserUnigram(size_t from, size_t to, OVTextBuffer* composingText,
                      OVLoaderService* loaderService);
  bool handleQuickUserUnigramKey(const OVKey* key, OVTextBuffer* composingText,
                                 OVLoaderService* loaderService);
  void refreshComposingText(OVTextBuffer* composingText);
  void refreshPhraseCompletion(OVTextBuffer* composingText,
                               OVCandidateService* candidateService,
                               OVLoaderService* loaderService);
  bool acceptCompletionAt(size_t index, OVTextBuffer* readingText,
                          OVTextBuffer* composingText,
                          OVLoaderService* loaderService);
  // the gray-text keys: Right takes, Shift+Tab cycles, Esc dismisses
  bool handleGhostCompletionKey(OVKey* key, OVTextBuffer* readingText,
                                OVTextBuffer* composingText,
                                OVLoaderService* loaderService);
#if CHIAKEY_TYPING_LOGS
  bool updateTypingRepairSink(OVLoaderService* loaderService);
  void updateSentenceLogSink(OVLoaderService* loaderService);
#endif
  bool cycleWithTab(OVTextBuffer* composingText);
  bool cycleWithTabOrOpenWindow(OVTextBuffer* readingText,
                                OVTextBuffer* composingText,
                                OVCandidateService* candidateService,
                                OVLoaderService* loaderService);
  size_t candidatesPerPage();
  void finishTabCycle(OVTextBuffer* readingText, OVTextBuffer* composingText,
                      OVCandidateService* candidateService,
                      OVLoaderService* loaderService);
  void popOverflowingComposition(OVTextBuffer* composingText,
                                 OVLoaderService* loaderService);
  bool handleOptionDigitKey(OVKey* key, OVTextBuffer* readingText,
                            OVTextBuffer* composingText,
                            OVLoaderService* loaderService);

  // Mixed alphanumeric input: keys are read as Bopomofo until the sequence can
  // no longer be one syllable, then the raw keys fall back to ASCII.
  bool mixedAlphanumericActive();
  bool handleMixedAlphanumericKey(OVKey* key, OVTextBuffer* readingText,
                                  OVTextBuffer* composingText,
                                  OVLoaderService* loaderService);
  void appendMixedCharacter(char c, bool forceASCII);
  void rebuildMixedState();
  bool correctMistypedReading(char c, StringFilter* filter);
  bool mixedReadingIsComposable(StringFilter* filter);
  bool composeAfterLeadingDigits(StringFilter* filter, bool finishedBySpace);
  bool composeAfterLeadingWord(StringFilter* filter, bool finishedBySpace);
  void flushMixedASCII(bool appendSpace, StringFilter* filter);
  void clearMixedState();
  void finishMixedEdit(OVTextBuffer* readingText, OVTextBuffer* composingText,
                       bool commitNow, OVLoaderService* loaderService);

  // Closing brackets: a punctuation key whose candidates close the innermost
  // bracket still open shows that closing one ( 【標題 then ] gives 】 ).
  bool handleKeyUntracked(OVKey* key, OVTextBuffer* readingText,
                                 OVTextBuffer* composingText,
                                 OVCandidateService* candidateService,
                                 OVLoaderService* loaderService);
  void pairClosingBracket(size_t block);

  // The candidates at cursor, with everything the options add.
  vector<string> collectCandidatesAt(size_t cursor, bool withSymbols = true);
  // The symbol menu: a punctuation key just typed shows what else it can be,
  // without taking the keyboard. Down opens it as the candidate window, Tab
  // steps through it, a click picks, and any other key carries on typing.
  void showSymbolMenu(OVCandidateService* candidateService,
                      OVLoaderService* loaderService);
  void trackCommittedText(OVTextBuffer* composingText);

  OVIMSmartMandarin* m_module;
#if CHIAKEY_TYPING_LOGS
  TypingRepairTracker m_typingRepairTracker;
  SentenceLogTracker m_sentenceLogTracker;
#endif

  BopomofoReadingBuffer m_BPMFReading;
  ManjusriComposer m_manjusri;
  size_t m_cursor;

  bool m_markMode;
  size_t m_markCursor;
  vector<PhraseCompletion> m_completions;
  bool m_phraseCompletionEnabled = false;
  bool m_completionShiftCyclePending = false;
  size_t m_completionIndex = 0;
  string m_completionDismissedText;
  // a lone ` waiting for the key it turns into full-width punctuation
  bool m_backtickPending = false;

  // the panel on screen is the symbol menu
  bool m_symbolMenu = false;

  // Parts each composed candidate replaces, for the composed candidates that
  // lead the open candidate list; see handleKey's candidate window.
  vector<size_t> m_compositionLengths;

  // Tab at the end of the composing text cycles the last block through its
  // Tab entries, shown in the composing text only; the next other key first
  // chooses the one shown, and Tab after the last opens the candidate window.
  // The entries index the list collected for the block: the keys, the reading
  // (when TabCycleShowsReading is on), then the words of the window's first
  // page that change the text. kTabDigitsEntry stands for a run of blocks
  // typed with digits alone, shown as its digits (m_tabDigits, from block
  // m_tabDigitsFrom), and comes first. The number those digits (or the last
  // block's, 巴 typed as 18) spell follows in Chinese numerals
  // (m_tabNumerals, replacing the blocks from m_tabNumeralsFrom), entries
  // kTabNumeralEntry and on. m_tabCycleCount is the number of entries (0: no
  // cycle), m_tabCycleAt the one shown.
  vector<size_t> m_tabCycleEntries;
  size_t m_tabCycleCount;
  size_t m_tabCycleAt;
  string m_tabDigits;
  size_t m_tabDigitsFrom;
  vector<string> m_tabNumerals;
  size_t m_tabNumeralsFrom;

  string m_mixedASCIIBuffer;
  // Parallel to m_mixedASCIIBuffer: characters typed as English on purpose
  // (shifted letters), which never count as Bopomofo.
  vector<bool> m_mixedASCIIForced;
  bool m_mixedASCIIMode;
  // The keys correctMistypedReading() last turned into the block before
  // m_correctedCursor (ui3. as 有); empty once anything else happens. A run
  // typed right after it that turns English takes it back (ui3.js).
  string m_correctedKeys;
  size_t m_correctedCursor;

  // Opening brackets already committed and not closed since, innermost last
  // (at most kMaxCommittedOpenings): 【 sent with Return still pairs with the
  // ] typed after it. Only what this context committed counts; text in the
  // app is never read. Forgotten when the app may have moved on without us:
  // clear() (focus, a click on the composing text), Return, Backspace or the
  // arrows with nothing composing.
  vector<string> m_committedOpenings;
};

class OVIMSmartMandarin : public OVInputMethod {
 public:
  OVIMSmartMandarin();
  ~OVIMSmartMandarin();

  virtual OVEventHandlingContext* createContext();
  virtual const string identifier() const;
  virtual const string localizedName(const string& locale);
  virtual bool initialize(OVPathInfo* pathInfo, OVLoaderService* loaderService);
  virtual void finalize();
  virtual void loadConfig(OVKeyValueMap* moduleConfig,
                          OVLoaderService* loaderService);
  virtual void saveConfig(OVKeyValueMap* moduleConfig,
                          OVLoaderService* loaderService);

  // see LanguageModel::hasUnsavedLearning()
  bool hasUnsavedLearning() { return m_LM && m_LM->hasUnsavedLearning(); }
  // the save this module's destructor makes; true once nothing is left unsaved
  bool saveLearning() {
    if (!m_LM) return true;
    m_LM->saveUserBigramCacheAndCandidateOverrideCache(true, true);
    return !m_LM->hasUnsavedLearning();
  }

 protected:
  friend class OVIMSmartMandarinContext;

#if CHIAKEY_TYPING_LOGS
  void flushTypingRepairs(bool onlyIfDue);
  void flushSentenceLog(bool onlyIfDue);
#endif

 protected:
  LanguageModel* m_LM;

#if CHIAKEY_TYPING_LOGS
  TypingRepairStore* m_typingRepairStore = 0;
  TypingRepairCounts m_typingRepairCounts;
  size_t m_typingRepairSyllablesSinceFlush = 0;
  time_t m_typingRepairRetryAt = 0;
  time_t m_sentenceLogRetryAt = 0;
  SentenceLogStore* m_sentenceLogStore = 0;
  vector<SentenceRecord> m_sentenceRecords;
#endif
  // OVSQLiteConnection* m_BPMFDB;

  size_t m_cacheFlushKeyCounter;

  // configurable items
  string m_cfgKeyboardLayout;
  string m_cfgCandidateSelectionKeys;
  string m_cfgUseCharactersSupportedByEncoding;
  bool m_cfgShowCandidateListWithSpace;
  bool m_cfgClearComposingTextWithEsc;
  bool m_cfgCandidateCursorAtEndOfTargetBlock;
  bool m_cfgShiftKeyAlwaysCommitUppercaseCharacters;
  bool m_cfgBacktickPunctuationPrefix = false;
  bool m_cfgShowSymbolMenu = true;
  bool m_cfgLearningPaused = false;
#if CHIAKEY_TYPING_LOGS
  bool m_cfgTypingRepairLog = false;
  bool m_cfgTypingSentenceLog = false;
#endif
  bool m_cfgMixedAlphanumericalEnabled;
  bool m_cfgShowEmojiCandidates;
  bool m_cfgShowRareCharacters;
  // On, no candidate holds a character only simplified Chinese writes.
  bool m_cfgHideSimplifiedCharacters;
  set<string> m_simplifiedCharacters;  // simplified-characters.txt
  // On, the user's own phrases score above every lexicon word.
  bool m_cfgUserPhrasesFirst;
  const set<string>* hiddenCharacters() const {
    return m_cfgHideSimplifiedCharacters ? &m_simplifiedCharacters : 0;
  }
  // Off, the keys and the reading leave the candidate window; Tab still
  // reaches the keys (and the reading, with m_cfgTabCycleShowsReading).
  bool m_cfgShowAccessoryRow;
  // On, Tab shows the block's reading (ㄇㄛ) before its other candidates.
  bool m_cfgTabCycleShowsReading;
  // BearSpark (Mac): a phrase completion is drawn as gray text after the
  // composing text and taken with Right, leaving Tab to the Tab cycle; off,
  // it is the horizontal panel taken with Tab, as ChiaKey has it.
  bool m_cfgPhraseCompletionGhostText;
  // On, Option with a top-row digit types the digit (with Shift, the symbol
  // above it) instead of the keyboard layout's Option character.
  bool m_cfgOptionKeyTypesDigits;
  // On, a closing bracket key closes the bracket still open; see
  // OVIMSmartMandarinContext::pairClosingBracket().
  bool m_cfgAutoPairBrackets;
  // On, a space goes between Chinese and English or digits; see
  // ManjusriNeedsSpaceBetween().
  bool m_cfgAutoSpacing;
  // english-words.txt (SCOWL) and english-words-supplement.txt: each word, in
  // lower case, to its SCOWL size level (supplement words 0); lower is more
  // common. Mixed input splits keys into such a word and a syllable. Kept as
  // a CandidateTable whose values are the levels; see englishWordLevel().
  CandidateTable m_englishWords;
  // The word's lowest level, or -1 when it is no word.
  int englishWordLevel(const string& word) const {
    vector<string> levels;
    if (!m_englishWords.find(word, levels)) return -1;
    int lowest = atoi(levels[0].c_str());
    for (size_t i = 1; i < levels.size(); i++)
      lowest = min(lowest, atoi(levels[i].c_str()));
    return lowest;
  }
  // Read the first time ShowEmojiCandidates is on.
  CandidateTable m_emojiTable;
  bool m_emojiLoaded = false;
  // Read the first time HideSimplifiedCharacters is on.
  bool m_simplifiedCharactersLoaded = false;
  CandidateTable m_compositionTable;
  // Rare characters (CJK Extension B on) the lexicon lacks, by the absolute
  // order string of their reading; loaded the first time the option is on.
  CandidateTable m_rareReadingTable;
  bool m_rareReadingsLoaded;
  string m_dataTablesPath;

  size_t m_cfgComposingTextBufferSize;
};
};  // namespace OpenVanilla

#endif
