import Foundation

/// What the helper's engine is doing, for the Preferences' Voice pane:
/// Voice/EngineState.plist holds State (preparing, ready, missing) and PID,
/// so a state left by a helper that has since quit can be told apart.
enum EngineState: String {
    case preparing, ready, missing

    static let file = modelsDirectory.deletingLastPathComponent().appendingPathComponent("EngineState.plist")

    func write() {
        let state: NSDictionary = ["State": rawValue, "PID": Int(ProcessInfo.processInfo.processIdentifier)]
        state.write(to: EngineState.file, atomically: true)
    }
}

/// The Neural Engine's compiled models, kept by the system under this app's
/// cache folder, one folder per system build. About 3 GB a set: a new set is
/// made for new models or a new system, and the old one is never used again.
enum EngineCache {
    static let root: URL? = Bundle.main.bundleIdentifier.map {
        FileManager.default.urls(for: .cachesDirectory, in: .userDomainMask)[0]
            .appendingPathComponent($0)
            .appendingPathComponent("com.apple.e5rt.e5bundlecache")
    }

    static var systemBuild: String {
        var size = 0
        sysctlbyname("kern.osversion", nil, &size, nil, 0)
        var buffer = [CChar](repeating: 0, count: max(size, 1))
        sysctlbyname("kern.osversion", &buffer, &size, nil, 0)
        return String(cString: buffer)
    }

    /// After a prepare that started at `start`: if it made a new set, removes
    /// what came before it, and any older system's sets. Returns bytes freed.
    @discardableResult
    static func removeStale(preparedSince start: Date) -> Int64 {
        guard let root else { return 0 }
        let fm = FileManager.default
        let keys: [URLResourceKey] = [.contentModificationDateKey]
        var freed: Int64 = 0
        func remove(_ url: URL) {
            freed += size(of: url)
            try? fm.removeItem(at: url)
        }
        let builds = (try? fm.contentsOfDirectory(at: root, includingPropertiesForKeys: nil)) ?? []
        let current = systemBuild
        for build in builds where build.lastPathComponent != current { remove(build) }

        let entries = (try? fm.contentsOfDirectory(at: root.appendingPathComponent(current),
                                                   includingPropertiesForKeys: keys)) ?? []
        func modified(_ url: URL) -> Date {
            (try? url.resourceValues(forKeys: Set(keys)).contentModificationDate) ?? .distantPast
        }
        // A prepare that found its set made nothing new: leave everything.
        guard entries.contains(where: { modified($0) >= start }) else { return freed }
        for entry in entries where modified(entry) < start { remove(entry) }
        return freed
    }

    static func size(of url: URL) -> Int64 {
        var total: Int64 = 0
        let e = FileManager.default.enumerator(at: url, includingPropertiesForKeys: [.totalFileAllocatedSizeKey])
        while let file = e?.nextObject() as? URL {
            total += Int64((try? file.resourceValues(forKeys: [.totalFileAllocatedSizeKey]).totalFileAllocatedSize) ?? 0)
        }
        return total
    }
}
