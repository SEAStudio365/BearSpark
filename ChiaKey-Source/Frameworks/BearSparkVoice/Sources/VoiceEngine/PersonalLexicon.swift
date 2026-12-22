import Foundation
import SQLite3

/// The user's own words, from BearSpark's user database: the recognizer knows
/// how a name sounds but not how this user writes it, so a stretch of the
/// result that reads exactly like one of their words becomes that word.
///
/// Two kinds of words, trusted differently:
/// - **added** (user_unigrams, what the phrase editor and contact import add):
///   replaced on any exact homophone. Three characters or more (mostly names)
///   also match with other tones, as long as what was heard is no word the
///   lexicon knows.
/// - **learned** (the candidate, context and bigram caches: words of two
///   characters or more picked while typing): replaced only where what was
///   heard is no lexicon word, or a rarer one than the user's, and the stretch
///   does not cut through a lexicon word. 我在 stays, though the user once
///   picked 我再; 專案的 stays, though 案的 reads like their 按的.
///
/// Readings come from the active lexicon package's unigrams, every reading of
/// a polyphonic character included. Both databases are opened read-only, and
/// reread when the user database changes.
final class PersonalLexicon {
    private struct Word {
        let text: String
        let added: Bool
    }

    private let userDatabase: URL
    private let lexiconRoot: URL
    private var lexicon: OpaquePointer?
    private var lexiconPath = ""
    private var exact: [[UInt16]: Word] = [:]
    private var toneless: [[UInt16]: Word] = [:]
    private var texts: Set<String> = []
    private var longest = 0
    private var readings: [Character: [UInt16]] = [:]
    private var probabilities: [String: Double?] = [:]
    private var loadedStamp: Date?

    /// root: BearSpark's Application Support folder.
    init(root: URL) {
        userDatabase = root.appendingPathComponent("SmartMandarinUserData.db")
        lexiconRoot = root.appendingPathComponent("LexiconV2/f3")
    }

    deinit { sqlite3_close(lexicon) }

    var wordCount: Int { texts.count }

    // MARK: Readings

    /// The 2-character qstring of one syllable (Mandarin.h absoluteOrderString)
    /// as its order number: consonant + 22 × middle vowel + 88 × vowel + 1232 × tone.
    static func order(_ s: Substring) -> UInt16? {
        let u = Array(s.utf8)
        guard u.count == 2, u[0] >= 48, u[1] >= 48 else { return nil }
        return UInt16(u[1] - 48) * 79 + UInt16(u[0] - 48)
    }

    static func syllables(_ qstring: Substring) -> [UInt16]? {
        guard qstring.utf8.count % 2 == 0 else { return nil }
        var out: [UInt16] = []
        var i = qstring.startIndex
        while i < qstring.endIndex {
            let j = qstring.index(i, offsetBy: 2)
            guard let o = order(qstring[i..<j]) else { return nil }
            out.append(o)
            i = j
        }
        return out
    }

    private static func withoutTone(_ s: [UInt16]) -> [UInt16] { s.map { $0 % 1232 } }

    // MARK: Loading

    private func stamp() -> Date? {
        let fm = FileManager.default
        let dates = [userDatabase.path, userDatabase.path + "-wal", lexiconRoot.appendingPathComponent("current.json").path]
            .compactMap { (try? fm.attributesOfItem(atPath: $0))?[.modificationDate] as? Date }
        return dates.max()
    }

    /// Rereads the words if the user database (or the active lexicon) changed.
    func refreshIfNeeded() {
        let now = stamp()
        guard now != loadedStamp else { return }
        loadedStamp = now
        openLexicon()
        loadWords()
    }

    private func openLexicon() {
        guard let data = try? Data(contentsOf: lexiconRoot.appendingPathComponent("current.json")),
              let json = try? JSONSerialization.jsonObject(with: data) as? [String: Any],
              let package = json["package"] as? String
        else { return }
        let path = lexiconRoot.appendingPathComponent("packages/\(package)/lexicon.db").path
        guard path != lexiconPath else { return }
        sqlite3_close(lexicon)
        lexicon = nil
        readings.removeAll()
        probabilities.removeAll()
        if sqlite3_open_v2(path, &lexicon, SQLITE_OPEN_READONLY, nil) == SQLITE_OK {
            lexiconPath = path
        } else {
            sqlite3_close(lexicon)
            lexicon = nil
        }
    }

    private func loadWords() {
        exact.removeAll()
        toneless.removeAll()
        texts.removeAll()
        longest = 0
        var db: OpaquePointer?
        guard sqlite3_open_v2(userDatabase.path, &db, SQLITE_OPEN_READONLY, nil) == SQLITE_OK else {
            sqlite3_close(db)
            return
        }
        defer { sqlite3_close(db) }

        func rows(_ sql: String, _ each: (String, String) -> Void) {
            var stmt: OpaquePointer?
            guard sqlite3_prepare_v2(db, sql, -1, &stmt, nil) == SQLITE_OK else { return }
            defer { sqlite3_finalize(stmt) }
            while sqlite3_step(stmt) == SQLITE_ROW {
                guard let q = sqlite3_column_text(stmt, 0), let c = sqlite3_column_text(stmt, 1) else { continue }
                each(String(cString: q), String(cString: c))
            }
        }

        // learned first, so an added word with the same reading wins
        for table in ["user_bigram_cache", "user_candidate_override_cache", "user_context_override_cache"] {
            rows("SELECT qstring, current FROM \(table)") { q, c in
                // a context or bigram key is "<before> <word>": the word's own reading is last
                let own = q.split(separator: " ").last ?? Substring(q)
                add(c, reading: own, added: false)
            }
        }
        rows("SELECT qstring, current FROM user_unigrams") { q, c in add(c, reading: Substring(q), added: true) }

        func add(_ text: String, reading: Substring, added: Bool) {
            guard text.count >= 2, text.allSatisfy(TextCleanup.isHan),
                  let s = PersonalLexicon.syllables(reading), s.count == text.count
            else { return }
            let word = Word(text: text, added: added)
            exact[s] = word
            texts.insert(text)
            if added && s.count >= 3 { toneless[PersonalLexicon.withoutTone(s)] = word }
            longest = max(longest, s.count)
        }
    }

    // MARK: Lexicon lookups

    private func query(_ sql: String, _ text: String, _ each: (OpaquePointer) -> Void) {
        guard let lexicon else { return }
        var stmt: OpaquePointer?
        guard sqlite3_prepare_v2(lexicon, sql, -1, &stmt, nil) == SQLITE_OK else { return }
        defer { sqlite3_finalize(stmt) }
        let SQLITE_TRANSIENT = unsafeBitCast(-1, to: sqlite3_destructor_type.self)
        sqlite3_bind_text(stmt, 1, text, -1, SQLITE_TRANSIENT)
        while sqlite3_step(stmt) == SQLITE_ROW { each(stmt!) }
    }

    /// A character's everyday readings: those within 1.5 (log10) of its most
    /// common one. The rare ones left out are what made 有 (ㄧㄡˋ, a thousand
    /// times rarer than ㄧㄡˇ) a homophone of 宥, and 有希望 into a name; the
    /// real second readings (還, 差, 都, 種) sit within 1.5.
    private static let readingSpread = 1.5

    private func readings(of c: Character) -> [UInt16] {
        if let r = readings[c] { return r }
        var found: [(UInt16, Double)] = []
        query("SELECT qstring, max(probability) FROM unigrams WHERE current = ?1 AND length(qstring) = 2 GROUP BY qstring",
              String(c)) { stmt in
            if let q = sqlite3_column_text(stmt, 0), let o = PersonalLexicon.order(Substring(String(cString: q))) {
                found.append((o, sqlite3_column_double(stmt, 1)))
            }
        }
        let best = found.map(\.1).max() ?? 0
        let r = found.filter { $0.1 >= best - PersonalLexicon.readingSpread }.map(\.0)
        readings[c] = r
        return r
    }

    /// The lexicon's log probability of a word, or nil when it is no lexicon word.
    private func probability(_ text: String) -> Double? {
        if let p = probabilities[text] { return p }
        var p: Double?
        query("SELECT max(probability) FROM unigrams WHERE current = ?1", text) { stmt in
            if sqlite3_column_type(stmt, 0) != SQLITE_NULL { p = sqlite3_column_double(stmt, 0) }
        }
        probabilities[text] = p
        return p
    }

    // MARK: Correction

    /// Every reading of a run of characters, capped: a stretch of polyphonic
    /// characters multiplies out fast.
    private func combinations(_ chars: ArraySlice<Character>) -> [[UInt16]] {
        var out: [[UInt16]] = [[]]
        for c in chars {
            let r = readings(of: c)
            if r.isEmpty { return [] }
            out = out.flatMap { prefix in r.map { prefix + [$0] } }
            if out.count > 256 { out = Array(out.prefix(256)) }
        }
        return out
    }

    /// Whether a lexicon word of two or three characters straddles position
    /// `boundary` of the text (專案 straddles the start of 案的 in 專案的).
    private func straddled(_ chars: [Character], at boundary: Int) -> Bool {
        guard boundary > 0, boundary < chars.count else { return false }
        for start in max(0, boundary - 2)..<boundary {
            for end in (boundary + 1)...min(chars.count, boundary + 2) where (2...3).contains(end - start) {
                let piece = chars[start..<end]
                if piece.allSatisfy(TextCleanup.isHan), probability(String(piece)) != nil { return true }
            }
        }
        return false
    }

    private func accepts(_ word: Word, heard: String, tonesDiffer: Bool,
                         chars: [Character], at i: Int) -> Bool {
        if word.text == heard { return false }
        if word.added { return !tonesDiffer || probability(heard) == nil }
        if let heardP = probability(heard), (probability(word.text) ?? -.infinity) < heardP { return false }
        return !straddled(chars, at: i) && !straddled(chars, at: i + heard.count)
    }

    /// Replaces homophones of the user's words, longest first, left to right.
    func correct(_ text: String) -> (text: String, replaced: Int) {
        guard longest >= 2, lexicon != nil else { return (text, 0) }
        let chars = Array(text)
        var out = ""
        var replaced = 0
        var i = 0
        outer: while i < chars.count {
            if TextCleanup.isHan(chars[i]) {
                var n = min(longest, chars.count - i)
                while n >= 2 {
                    let window = chars[i..<(i + n)]
                    if window.allSatisfy(TextCleanup.isHan) {
                        let heard = String(window)
                        // already one of the user's words: keep it whole
                        if texts.contains(heard) {
                            out += heard
                            i += n
                            continue outer
                        }
                        let combos = combinations(window)
                        var match: Word?
                        for s in combos {
                            if let w = exact[s], accepts(w, heard: heard, tonesDiffer: false, chars: chars, at: i) { match = w; break }
                        }
                        if match == nil {
                            for s in combos {
                                if let w = toneless[PersonalLexicon.withoutTone(s)],
                                   accepts(w, heard: heard, tonesDiffer: true, chars: chars, at: i) { match = w; break }
                            }
                        }
                        if let w = match {
                            out += w.text
                            replaced += 1
                            i += n
                            continue outer
                        }
                    }
                    n -= 1
                }
            }
            out.append(chars[i])
            i += 1
        }
        return (out, replaced)
    }
}
