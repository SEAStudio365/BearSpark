import Foundation

/// Turns the punctuated model text into what BearSpark types: Traditional
/// Chinese as written in Taiwan, English words spelled properly, and a space
/// between Han characters and English or digits, the way BearSpark's own auto
/// spacing writes them.
final class TextCleanup {
    private let converter: S2TWConverter
    private let casing: [String: String]
    private let englishWords: [String: String]
    private let replacements: [Replacement]
    let personal: PersonalLexicon?

    init(openCC: URL, casing casingURL: URL, englishWords englishURL: URL, personal: PersonalLexicon? = nil) throws {
        self.personal = personal
        replacements = TextCleanup.replacements(beside: casingURL)
        converter = try S2TWConverter(directory: openCC)
        var c: [String: String] = [:]
        for w in try TextCleanup.lines(casingURL) { c[w.lowercased()] = w }
        casing = c
        var e: [String: String] = [:]
        for w in try TextCleanup.lines(englishURL) where !w.hasPrefix("@") {
            let key = w.lowercased()
            // SCOWL lists a few words twice (china, China); keep the plain one
            if e[key] == nil || w == key { e[key] = w }
        }
        englishWords = e
    }

    static func lines(_ url: URL) throws -> [String] {
        try String(contentsOf: url, encoding: .utf8).split(separator: "\n").compactMap {
            let t = $0.trimmingCharacters(in: .whitespaces)
            return t.isEmpty || t.hasPrefix("#") ? nil : t
        }
    }

    /// Returns the text and how many of the user's words went into it.
    func clean(_ punctuated: String) -> (text: String, personalWords: Int) {
        // s2tw writes 台 as 臺 (三臺, 臺灣); Taiwan writes 台 day to day
        var text = converter.convert(restoreCasing(punctuated)).replacingOccurrences(of: "臺", with: "台")
        for r in replacements { text = r.apply(text) }
        var replaced = 0
        if let personal {
            personal.refreshIfNeeded()
            (text, replaced) = personal.correct(text)
        }
        // after the user's words, which match on Han readings
        text = ChineseNumbers.convert(text)
        return (TextCleanup.autoSpace(TextCleanup.englishSentences(text)), replaced)
    }

    /// voice-replacements.txt, beside voice-casing.txt: how things are said
    /// that the recognizer writes as something else (賴群主 for LINE 群組).
    /// Optional; one "heard<TAB>meant" per line, applied in order.
    static func replacements(beside casing: URL) -> [Replacement] {
        let url = casing.deletingLastPathComponent().appendingPathComponent("voice-replacements.txt")
        guard let lines = try? lines(url) else { return [] }
        return lines.compactMap { line in
            let parts = line.split(separator: "\t", maxSplits: 1).map(String.init)
            return parts.count == 2 ? Replacement(said: parts[0], meant: parts[1]) : nil
        }
    }

    /// One line of voice-replacements.txt. English in it matches in any case
    /// (live, Live, LIVE), as a whole word (not the live of olive), and with
    /// or without a space where it meets Chinese, which the recognizer
    /// sometimes writes and sometimes not.
    struct Replacement {
        let said: String
        let meant: String
        private let pattern: NSRegularExpression?

        init(said: String, meant: String) {
            self.said = said
            self.meant = meant
            func latin(_ c: Character) -> Bool { c.isASCII && (c.isLetter || c.isNumber) }
            let chars = Array(said)
            guard chars.contains(where: latin) else { pattern = nil; return }
            var p = latin(chars[0]) ? "(?<![A-Za-z0-9])" : ""
            for (k, c) in chars.enumerated() {
                if k > 0, latin(chars[k - 1]) != latin(c), c != " ", chars[k - 1] != " " { p += " ?" }
                p += c == " " ? " ?" : NSRegularExpression.escapedPattern(for: String(c))
            }
            if latin(chars[chars.count - 1]) { p += "(?![A-Za-z0-9])" }
            pattern = try? NSRegularExpression(pattern: p, options: [.caseInsensitive])
        }

        func apply(_ text: String) -> String {
            guard let pattern else { return text.replacingOccurrences(of: said, with: meant) }
            return pattern.stringByReplacingMatches(
                in: text, range: NSRange(text.startIndex..., in: text),
                withTemplate: NSRegularExpression.escapedTemplate(for: meant))
        }
    }

    /// Short words that are words, not acronyms. A word of one or two letters
    /// is otherwise left in capitals, as AI, PC and TV are (the English word
    /// list knows those too, so it cannot tell).
    static let shortWords: Set<String> = [
        "a", "am", "an", "as", "at", "be", "by", "do", "go", "he", "hi", "if", "in",
        "is", "it", "me", "my", "no", "of", "oh", "on", "or", "so", "to", "up", "us", "we",
    ]

    /// don't, can't, it's, you're, we'll, I'm: the part before the apostrophe
    /// decides. Nil when it is not a contraction we know.
    private func contraction(_ key: String) -> String? {
        let parts = key.split(separator: "'", omittingEmptySubsequences: false)
        guard parts.count == 2, ["t", "s", "re", "ve", "ll", "d", "m"].contains(parts[1]) else { return nil }
        let base = String(parts[0])
        if base == "i" { return "I'" + parts[1] }
        let known = TextCleanup.shortWords.contains(base) || englishWords[base] != nil || casing[base] != nil
            || (parts[1] == "t" && base.hasSuffix("n"))   // isn't, doesn't, couldn't
        return known ? key : nil
    }

    /// A sentence (up to 。？！) that is all English gets English punctuation
    /// (. , ? !) with a space after. One with any Han in it keeps the Chinese
    /// marks. Either way a sentence that starts with an English word starts
    /// with a capital.
    static func englishSentences(_ text: String) -> String {
        let marks: [Character: String] = ["，": ",", "。": ".", "？": "?", "！": "!"]
        let ends: Set<Character> = ["。", "？", "！"]
        var out = ""
        var sentence = ""
        func flush(more: Bool) {
            guard !sentence.isEmpty else { return }
            // iPhone and iOS keep their small i
            let firstWord = sentence.prefix { $0.isASCII && $0.isLetter }
            if let first = sentence.first, first.isASCII, first.isLowercase,
               !firstWord.dropFirst().contains(where: { $0.isUppercase }) {
                sentence.replaceSubrange(sentence.startIndex...sentence.startIndex, with: first.uppercased())
            }
            let english = sentence.unicodeScalars.contains { ("a"..."z").contains($0) || ("A"..."Z").contains($0) }
                && !sentence.contains(where: isHan)
            if english {
                var line = ""
                var rest = Substring(sentence)
                while let c = rest.first {
                    rest = rest.dropFirst()
                    if let mark = marks[c] {
                        line += mark
                        if !rest.isEmpty || more { line += " " }
                    } else {
                        line.append(c)
                    }
                }
                out += line
            } else {
                out += sentence
            }
            sentence = ""
        }
        var rest = Substring(text)
        while let c = rest.first {
            rest = rest.dropFirst()
            sentence.append(c)
            if ends.contains(c) { flush(more: !rest.isEmpty) }
        }
        flush(more: false)
        // a space before the next sentence only, not at the very end
        return out.hasSuffix(" ") ? String(out.dropLast()) : out
    }

    /// The recognizer hears every English word in capitals and the punctuator
    /// lower-cases them. A listed word takes the listed spelling; a word of three
    /// letters or more that the English word list knows, a short word in
    /// `shortWords` or a known contraction (don't, I'm) is an ordinary word;
    /// anything else (USB, AI, PDF) is an acronym and stays in capitals.
    func restoreCasing(_ text: String) -> String {
        var out = ""
        var word = ""
        func flush() {
            guard !word.isEmpty else { return }
            let key = word.lowercased()
            if let listed = casing[key] {
                out += listed
            } else if key.count >= 3, let known = englishWords[key] {
                out += known
            } else if TextCleanup.shortWords.contains(key) {
                out += key
            } else if key.contains("'"), let spelled = contraction(key) {
                out += spelled
            } else {
                out += word.uppercased()
            }
            word = ""
        }
        for s in text.unicodeScalars {
            if Punctuator.isAsciiAlphanumeric(s) || (s == "'" && !word.isEmpty) {
                word.unicodeScalars.append(s)
            } else {
                flush()
                out.unicodeScalars.append(s)
            }
        }
        flush()
        return out
    }

    // Same rule as ManjusriNeedsSpaceBetween in OVIMSmartMandarin.h.
    private static let unitsAfterNumbers: Set<Character> = ["年", "月", "日", "號", "時", "點", "分", "秒"]

    static func isHan(_ c: Character) -> Bool {
        guard let v = c.unicodeScalars.first?.value else { return false }
        return (0x3400...0x4DBF).contains(v) || (0x4E00...0x9FFF).contains(v)
            || (0xF900...0xFAFF).contains(v) || (0x20000...0x3FFFF).contains(v)
    }

    static func isAsciiAlphanumeric(_ c: Character) -> Bool {
        c.unicodeScalars.count == 1 && Punctuator.isAsciiAlphanumeric(c.unicodeScalars.first)
    }

    static func autoSpace(_ text: String) -> String {
        var out = ""
        var previous: Character?
        var beforePrevious: Character?
        for c in text {
            if let p = previous {
                // 2026年12月22日, 3點15分: a date or time stays in one piece
                // (voice only; typing spaces 年 12 as before)
                let datePart = c.isNumber && unitsAfterNumbers.contains(p) && beforePrevious?.isNumber == true
                if isHan(p) && isAsciiAlphanumeric(c) && !datePart {
                    out.append(" ")
                } else if isAsciiAlphanumeric(p) && isHan(c) && !(p.isNumber && unitsAfterNumbers.contains(c)) {
                    out.append(" ")
                }
            }
            out.append(c)
            beforePrevious = previous
            previous = c
        }
        return out
    }
}

/// OpenCC's s2tw on its own dictionaries: forward longest match over STPhrases and
/// STCharacters, then over TWVariantsPhrases and TWVariants on the result.
/// Not s2twp: that one also swaps vocabulary (文件 → 檔案), which rewrites what
/// the speaker said.
struct S2TWConverter {
    private struct Table {
        var map: [String: String] = [:]
        var longest = 1

        mutating func add(_ url: URL) throws {
            for line in try String(contentsOf: url, encoding: .utf8).split(separator: "\n") where !line.hasPrefix("#") {
                let parts = line.split(separator: "\t", maxSplits: 1)
                guard parts.count == 2, let first = parts[1].split(separator: " ").first else { continue }
                let key = String(parts[0])
                if map[key] == nil { map[key] = String(first) }
                longest = max(longest, key.count)
            }
        }

        func convert(_ text: String) -> String {
            let chars = Array(text)
            var out = ""
            var i = 0
            while i < chars.count {
                var matched = false
                var n = min(longest, chars.count - i)
                while n > 0 {
                    if let v = map[String(chars[i..<(i + n)])] {
                        out += v; i += n; matched = true
                        break
                    }
                    n -= 1
                }
                if !matched { out.append(chars[i]); i += 1 }
            }
            return out
        }
    }

    private var simplifiedToTraditional = Table()
    private var taiwanVariants = Table()

    init(directory: URL) throws {
        try simplifiedToTraditional.add(directory.appendingPathComponent("STPhrases.txt"))
        try simplifiedToTraditional.add(directory.appendingPathComponent("STCharacters.txt"))
        try taiwanVariants.add(directory.appendingPathComponent("TWVariantsPhrases.txt"))
        try taiwanVariants.add(directory.appendingPathComponent("TWVariants.txt"))
    }

    func convert(_ text: String) -> String {
        taiwanVariants.convert(simplifiedToTraditional.convert(text))
    }
}
