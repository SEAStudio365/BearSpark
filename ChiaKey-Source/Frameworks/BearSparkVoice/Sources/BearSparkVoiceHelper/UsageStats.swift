import Foundation

/// How much dictation has been done, for the Preferences' Voice pane: counts
/// and seconds only, never what was said. Kept in VoiceStats.plist beside the
/// models' folder; read and rewritten whole on every take, so the Preferences
/// app may delete it to reset.
///
/// Layout (TakaoVoice.m reads the same keys):
///   Total, Today, Week: { Characters, Takes, SpeechSeconds, WaitSeconds }
///   Day: yyyy-MM-dd that Today counts; WeekStart: yyyy-MM-dd that Week counts.
enum UsageStats {
    static let file = FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0]
        .appendingPathComponent("BearSpark/Voice/VoiceStats.plist")

    /// What typing the text would take: a Han character, an English word or
    /// a run of digits is one; punctuation and spaces are none.
    static func characters(in text: String) -> Int {
        var count = 0
        var inWord = false
        for c in text {
            if c.unicodeScalars.contains(where: { (0x3400...0x9FFF).contains($0.value) || (0x20000...0x3FFFF).contains($0.value) }) {
                count += 1
                inWord = false
            } else if c.isLetter || c.isNumber {
                if !inWord { count += 1 }
                inWord = true
            } else {
                inWord = false
            }
        }
        return count
    }

    static func record(text: String, speechSeconds: Double, waitSeconds: Double, at date: Date = Date()) {
        let chars = characters(in: text)
        guard chars > 0 else { return }
        var calendar = Calendar(identifier: .gregorian)
        calendar.timeZone = .current
        calendar.firstWeekday = 2  // weeks start on Monday
        let format = DateFormatter()
        format.calendar = calendar
        format.locale = Locale(identifier: "en_US_POSIX")
        format.dateFormat = "yyyy-MM-dd"
        let day = format.string(from: date)
        let weekStart = format.string(from: calendar.dateInterval(of: .weekOfYear, for: date)?.start ?? date)

        var stats = (NSDictionary(contentsOf: file) as? [String: Any]) ?? [:]
        if stats["Day"] as? String != day { stats["Today"] = nil; stats["Day"] = day }
        if stats["WeekStart"] as? String != weekStart { stats["Week"] = nil; stats["WeekStart"] = weekStart }
        for key in ["Total", "Today", "Week"] {
            var bucket = (stats[key] as? [String: Any]) ?? [:]
            bucket["Characters"] = ((bucket["Characters"] as? Int) ?? 0) + chars
            bucket["Takes"] = ((bucket["Takes"] as? Int) ?? 0) + 1
            bucket["SpeechSeconds"] = ((bucket["SpeechSeconds"] as? Double) ?? 0) + speechSeconds
            bucket["WaitSeconds"] = ((bucket["WaitSeconds"] as? Double) ?? 0) + waitSeconds
            stats[key] = bucket
        }
        try? FileManager.default.createDirectory(at: file.deletingLastPathComponent(), withIntermediateDirectories: true)
        (stats as NSDictionary).write(to: file, atomically: true)
    }
}
