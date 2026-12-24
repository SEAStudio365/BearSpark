import Foundation

/// Spoken numbers in digits. The recognizer writes every number in Han
/// characters (二點零, 一百二十五元); BearSpark writes the ones that are plainly
/// numbers in digits, the way they are typed:
///
/// - decimals and versions: 二點零 → 2.0, 一點六點三 → 1.6.3
/// - numbers with 十百千萬億: 一百二十五 → 125, 十二月二十二日 → 12月22日,
///   兩萬五 → 25000
/// - percentages: 百分之五十 → 50%
/// - runs of digits read one by one: 零九一二三四五六七八 → 0912345678, and
///   shorter ones before 年 or 折, or with a zero (二零二六年 → 2026年, 七五折 → 75折)
/// - a single digit before a measure word: 三台 → 3台, 五分鐘 → 5分鐘
/// - clock times: 三點半 → 3點半, 下午兩點 → 下午2點, 三點十五分 → 3點15分
/// - letters and numbers in a name or size, the way they are typed:
///   - a number then one letter, together: 三D → 3D, 四K → 4K, 五G → 5G
///   - one or two letters then a number, together and in capitals:
///     a四 → A4, b五 → B5, ps五 → PS5, m二 → M2, h一n一 → H1N1
///   - a longer English word then a number, with a space between:
///     iPhone十五 → iPhone 15, Windows十一 → Windows 11, USB三點零 → USB 3.0
///   - except a word then one numeral and Chinese, which is everyday counting
///     and follows the rules here: Google一下 stays, PDF兩份 → PDF 2份
///
/// Left as written: 一 before an everyday measure (一個, 一次, 一天), ordinals
/// (第一, 第三名), weekdays (星期三), fractions (三分之一), approximations
/// (三四個), and idioms (三三兩兩, 千萬, 萬一).
enum ChineseNumbers {
    static let digits: [Character: Int] = [
        "零": 0, "〇": 0, "一": 1, "幺": 1, "二": 2, "兩": 2, "三": 3, "四": 4,
        "五": 5, "六": 6, "七": 7, "八": 8, "九": 9,
    ]
    static let smallUnits: [Character: Int] = ["十": 10, "百": 100, "千": 1000]
    static let bigUnits: [Character: Int] = ["萬": 10_000, "億": 100_000_000]

    /// Measures that make a single digit (2–9) a number. Longest first.
    static let measures: [String] = [
        "分鐘", "小時", "個月", "公斤", "公克", "公里", "公分", "公尺", "公升", "毫升", "塊錢",
        "台", "樓", "層", "個", "次", "天", "年", "月", "日", "號", "歲", "元", "塊", "人", "位",
        "張", "本", "支", "間", "件", "杯", "瓶", "份", "頁", "章", "碗", "隻", "條", "雙", "輛",
        "度", "倍", "折", "秒", "項", "種", "題", "週", "周", "顆", "片", "包", "盒", "把",
    ]
    /// Measures that make even 一 a number: units, not everyday counting.
    static let numericMeasures: [String] = [
        "公斤", "公克", "公里", "公分", "公尺", "公升", "毫升", "塊錢", "樓", "號", "歲", "元", "度",
    ]
    static let timeOfDay = ["早上", "上午", "中午", "下午", "晚上", "凌晨", "傍晚", "半夜", "清晨",
                            "今天", "明天", "後天", "昨天", "今晚", "明早"]
    /// A number right after one of these stays as written.
    static let keepAfter: Set<Character> = ["統", "唯", "之", "初", "老", "週", "周", "期", "拜"]
    static let idioms = [
        "三三兩兩", "七七八八", "一五一十", "千千萬萬", "萬萬", "千萬", "萬一", "一一",
        "三天兩頭", "三番兩次", "三言兩語", "十全十美", "一心一意", "三心二意", "一石二鳥",
        "五花八門", "七上八下", "七嘴八舌", "四面八方", "九死一生", "一舉兩得", "兩全其美",
        "三五成群", "一年四季", "十有八九", "十之八九", "三不五時", "百分百",
    ]

    static func isNumeral(_ c: Character) -> Bool {
        digits[c] != nil || smallUnits[c] != nil || bigUnits[c] != nil
    }

    static func convert(_ text: String) -> String {
        let chars = Array(text)
        var out = ""
        var i = 0
        func starts(_ s: String, at k: Int) -> Bool {
            let p = Array(s)
            return k + p.count <= chars.count && Array(chars[k..<(k + p.count)]) == p
        }
        while i < chars.count {
            if let idiom = idioms.first(where: { starts($0, at: i) }) {
                out += idiom; i += idiom.count; continue
            }
            // 百分之五十 → 50%, 百分之百 → 100%
            if starts("百分之", at: i) {
                let (run, end) = numeralRun(chars, from: i + 3)
                if let n = run == ["百"] ? "100" : (run.isEmpty ? nil : decimal(run)) {
                    out += n + "%"; i = end; continue
                }
            }
            guard isNumeral(chars[i]) else { out.append(chars[i]); i += 1; continue }
            let (run, end) = numeralRun(chars, from: i)
            let before = String(chars[..<i])
            // 三D, 四K: a number and one letter are a single word, written
            // together; the recognizer puts a space between them
            var letter = end
            while letter < chars.count, chars[letter] == " " { letter += 1 }
            if isLone(chars, letter), before.last != "第", !run.contains("點"),
               let n = run.contains(where: { smallUnits[$0] != nil || bigUnits[$0] != nil })
                   ? integer(run).map(String.init)
                   : String(run.map { Character(String(digits[$0]!)) }) {
                out += n; i = letter; continue
            }
            let after = String(chars[end...])
            if let written = afterWord(run, out: &out, before: before, after: after) {
                out += written; i = end; continue
            }
            if let written = write(run, before: before, after: after) {
                out += written
            } else {
                out += String(run)
            }
            i = end
        }
        return out
    }

    /// A number right after an English word (A4, PS5, iPhone 15), in digits;
    /// the word in `out` gets the spacing and capitals the pair is typed with.
    /// nil when there is no word, or for everyday counting after one.
    static func afterWord(_ run: [Character], out: inout String, before: String, after: String) -> String? {
        var trimmed = out
        while trimmed.last == " " { trimmed.removeLast() }
        let word = String(trimmed.reversed().prefix { $0.isASCII && $0.isLetter }.reversed())
        guard !word.isEmpty else { return nil }

        let n: String?
        let next = after.first
        if word.count > 2, run.count == 1, let c = next, isHan(c) {
            // Google一下, LINE三個: counting, so the usual rules decide
            n = write(run, before: String(trimmed), after: after)
        } else if run.contains("點") {
            n = decimal(run)
        } else if run.contains(where: { smallUnits[$0] != nil || bigUnits[$0] != nil }) {
            n = integer(run).map(String.init)
        } else {
            n = String(run.map { Character(String(digits[$0]!)) })
        }
        guard let n else { return nil }

        if word.count <= 2 {
            out = String(trimmed.dropLast(word.count)) + word.uppercased()
        } else {
            out = trimmed + " "
        }
        return n
    }

    static func isHan(_ c: Character) -> Bool {
        c.unicodeScalars.allSatisfy { $0.properties.isUnifiedIdeograph }
    }

    /// An ASCII letter at k with no letter after it: the D of 3D, not the i of iPhone.
    static func isLone(_ chars: [Character], _ k: Int) -> Bool {
        func letter(_ c: Character) -> Bool { c.isASCII && c.isLetter }
        return k < chars.count && letter(chars[k]) && (k + 1 == chars.count || !letter(chars[k + 1]))
    }

    /// Numerals from k on, taking 點 only between two numerals.
    static func numeralRun(_ chars: [Character], from k: Int) -> ([Character], Int) {
        var j = k
        while j < chars.count {
            if isNumeral(chars[j]) { j += 1; continue }
            if chars[j] == "點", j > k, j + 1 < chars.count, isNumeral(chars[j + 1]) { j += 1; continue }
            break
        }
        return (Array(chars[k..<j]), j)
    }

    /// The run in digits, or nil to leave it as written.
    static func write(_ run: [Character], before: String, after: String) -> String? {
        let previous = before.last
        if let p = previous, keepAfter.contains(p) { return nil }
        if before.hasSuffix("星期") || before.hasSuffix("禮拜") { return nil }
        let hasUnit = run.contains { smallUnits[$0] != nil || bigUnits[$0] != nil }

        if run.contains("點") {
            let parts = run.split(separator: "點").map(Array.init)
            // 三點十五分: a clock time keeps its 點
            if parts.count == 2, after.hasPrefix("分") || after.hasPrefix("秒"),
               let h = integer(parts[0]), let m = integer(parts[1]) {
                return "\(h)點\(m)"
            }
            // 三點十五 with no 分: also a time
            if parts.count == 2, parts[1].contains(where: { smallUnits[$0] != nil }),
               let h = integer(parts[0]), let m = integer(parts[1]) {
                return "\(h)點\(m)"
            }
            return decimal(run)
        }

        let measured = measure(after, in: measures) != nil
        let clock = isClock(before: before, after: after)

        if hasUnit {
            // 十 alone is a number only before a measure (十分鐘, not 十分好看)
            if !run.contains(where: { digits[$0] != nil }) {
                return run == ["十"] && (measured || clock) ? "10" : nil
            }
            if previous == "第" && run.count == 1 { return nil }
            return integer(run).map(String.init)
        }

        // digits only
        if run.count > 1 {
            if run.contains("兩") { return nil }
            let zero = run.contains { digits[$0] == 0 }
            if run.count >= 4 || zero || after.hasPrefix("年") || after.hasPrefix("折") {
                return String(run.map { Character(String(digits[$0]!)) })
            }
            return nil   // 三四個: about three or four
        }
        let d = digits[run[0]]!
        if previous == "第" { return nil }
        if clock { return String(d) }
        if d <= 1 {
            return measure(after, in: numericMeasures) != nil ? String(d) : nil
        }
        return measured ? String(d) : nil
    }

    static func measure(_ after: String, in list: [String]) -> String? {
        list.first { after.hasPrefix($0) }
    }

    /// 三點半, 兩點鐘, 下午三點: 點 as o'clock, not as a point being made.
    static func isClock(before: String, after: String) -> Bool {
        guard after.hasPrefix("點") else { return false }
        let next = after.dropFirst().first
        if let n = next, "半鐘整多".contains(n) { return true }
        return timeOfDay.contains { before.hasSuffix($0) }
    }

    /// 一百二十五 → 125, 兩萬五 → 25000, 一百零五 → 105. Nil when it does not
    /// read as one number (三四, 百).
    static func integer(_ run: [Character]) -> Int? {
        var total = 0, section = 0
        var pending: Int?
        var lastSmall = 0, lastBig = 0
        var zero = false
        for (k, c) in run.enumerated() {
            if let d = digits[c] {
                if pending != nil { return nil }
                if d == 0 { zero = true; continue }
                pending = d
            } else if let u = smallUnits[c] {
                let n = pending ?? (u == 10 && (k == 0 || zero || lastBig > 0) ? 1 : -1)
                if n < 0 { return nil }
                section += n * u
                lastSmall = u; pending = nil; zero = false
            } else if let u = bigUnits[c] {
                section += pending ?? 0
                if section == 0 && total == 0 { return nil }
                if u > 10_000 { total = (total + section) * u } else { total += section * u }
                section = 0; pending = nil; lastSmall = 0; lastBig = u; zero = false
            } else {
                return nil
            }
        }
        if let p = pending {
            if zero || (lastSmall == 0 && lastBig == 0) || lastSmall == 10 {
                section += p
            } else if lastSmall > 10 {
                section += p * lastSmall / 10        // 一百五 → 150
            } else {
                section += p * lastBig / 10          // 兩萬五 → 25000
            }
        }
        return total + section
    }

    /// 二點零 → 2.0, 一點六點三 → 1.6.3, 五十 → 50.
    static func decimal(_ run: [Character]) -> String? {
        let parts = run.split(separator: "點", omittingEmptySubsequences: false).map(Array.init)
        guard let first = parts.first, let whole = integer(first) else { return nil }
        if parts.count == 1 { return String(whole) }
        var out = String(whole)
        if parts.count == 2 {
            // decimals read digit by digit: 三點一四 → 3.14
            guard parts[1].allSatisfy({ digits[$0] != nil && $0 != "兩" }) else { return nil }
            return out + "." + parts[1].map { String(digits[$0]!) }.joined()
        }
        for p in parts.dropFirst() {
            guard let n = integer(p) else { return nil }
            out += ".\(n)"
        }
        return out
    }
}
