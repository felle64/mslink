import DS2Kit
import Foundation
import SwiftUI

/// App state: which link is active, live values, history for graphs, recording.
@MainActor
final class AppModel: ObservableObject {
    enum Source: Equatable { case none, bridge, replay(String) }

    struct Point: Identifiable { let id: Int; let t: Double; let v: Double }

    let bridge = BLEBridge()

    @Published var profile: ECUProfile = .ms42 { didSet { saveSettings() } }
    @Published var customProfiles: [ECUProfile] = [] { didSet { saveSettings() } }
    @Published var gaugeIDs: [String] = ["rpm", "coolant", "oil", "iat", "ign", "maf", "load", "vbatt"] { didSet { saveSettings() } }
    @Published var pollInterval: Double = 0 { didSet { saveSettings() } }  // 0 = as fast as the DME allows
    @Published var dynoParams = DynoParams() { didSet { saveSettings() } }

    @Published private(set) var source: Source = .none
    @Published private(set) var values: [String: Double] = [:]
    @Published private(set) var lastFrame: DS2Frame?
    @Published private(set) var rateHz: Double = 0
    @Published private(set) var errorCount = 0
    @Published private(set) var lastError: String?
    @Published private(set) var history: [String: [Point]] = [:]
    @Published private(set) var recording: LogWriter?
    @Published private(set) var logs: [URL] = []
    /// What the DME said its part number is, read once per app run on the first Start.
    @Published private(set) var dme: DMEIdent?
    @Published private(set) var dmeNote: String?

    var isLive: Bool { source != .none }
    var allProfiles: [ECUProfile] { ECUProfile.builtIn + customProfiles }
    var gauges: [Channel] { gaugeIDs.compactMap { profile.channel($0) } }

    private var link: DS2Link?
    private var identTried = false
    private var streamTask: Task<Void, Never>?
    private var frameTimes: [Double] = []
    private var sampleCounter = 0
    private let historySeconds = 30.0

    init() {
        loadSettings()
        refreshLogs()
    }

    // MARK: live data

    func startBridge() {
        guard bridge.isReady else { return }
        if !identTried {
            // Nothing is polling yet, so the K-line is free for one ident request.
            identTried = true
            Task {
                if let f = try? await bridge.transact(.request(address: profile.address, data: DS2Service.ident),
                                                      timeout: 1.0) {
                    applyIdent(f)
                }
                start(link: bridge, source: .bridge)
            }
            return
        }
        start(link: bridge, source: .bridge)
    }

    /// Setup's "Identify DME" button.
    func identify() async {
        do { applyIdent(try await oneShot(DS2Service.ident)) } catch { dmeNote = "Ident failed: \(error)" }
    }

    private func applyIdent(_ f: DS2Frame) {
        guard let id = DMEIdent(f) else { dmeNote = "Unexpected ident reply: \(f.hex)"; return }
        dme = id
        guard let p = id.suggestedProfile else {
            dmeNote = "Part number \(id.partNumber) isn't in the built-in table. Pick a profile by hand."
            return
        }
        // Only swap between built-in profiles; a custom one was chosen on purpose.
        if p.id != profile.id, ECUProfile.builtIn.contains(where: { $0.id == profile.id }) {
            profile = p
            gaugeIDs = Array(p.channels.prefix(8).map(\.id))
            dmeNote = "Detected \(id.family!.rawValue), switched to the \(p.name) profile."
        } else {
            dmeNote = nil
        }
    }

    func startDemo() {
        guard let url = Bundle.main.url(forResource: "demo_ms42", withExtension: "csv"),
              let csv = try? String(contentsOf: url, encoding: .utf8),
              let log = try? LogFile(name: "Demo (MS42 idle, real car)", csv: csv) else { return }
        if profile.id != "ms42" { profile = .ms42 }
        start(link: ReplayLink(log: log), source: .replay(log.name))
    }

    func startReplay(_ url: URL) {
        do {
            let log = try LogFile(name: url.deletingPathExtension().lastPathComponent,
                                  csv: String(contentsOf: url, encoding: .utf8))
            start(link: ReplayLink(log: log), source: .replay(log.name))
        } catch {
            lastError = "\(error)"
        }
    }

    private func start(link: DS2Link, source: Source) {
        stop()
        self.link = link
        self.source = source
        values = [:]
        history = [:]
        errorCount = 0
        lastError = nil
        frameTimes.removeAll()
        let stream = link.stream(profile.liveFrame, interval: pollInterval)
        streamTask = Task { [weak self] in
            for await r in stream {
                guard let self else { return }
                switch r {
                case .success(let tf): self.ingest(tf)
                case .failure(let e):
                    self.errorCount += 1
                    self.lastError = "\(e)"
                }
            }
            self?.streamEnded()
        }
    }

    func stop() {
        streamTask?.cancel()
        streamTask = nil
        if let link { Task { await link.stopStream() } }
        link = nil
        source = .none
        rateHz = 0
        stopRecording()
    }

    private func streamEnded() {
        if source != .none { stop() }
    }

    private func ingest(_ tf: TimedFrame) {
        let v = profile.decode(tf.frame)
        values = v
        lastFrame = tf.frame
        recording?.append(tf)

        let now = tf.time
        frameTimes.append(now)
        frameTimes.removeAll { now - $0 > 2 }
        if let first = frameTimes.first, now > first { rateHz = Double(frameTimes.count - 1) / (now - first) }

        sampleCounter += 1
        for (k, x) in v {
            var h = history[k, default: []]
            h.append(Point(id: sampleCounter, t: now, v: x))
            if let i = h.firstIndex(where: { now - $0.t <= historySeconds }), i > 0 { h.removeFirst(i) }
            history[k] = h
        }
    }

    // MARK: recording

    static var logsDir: URL {
        let d = FileManager.default.urls(for: .documentDirectory, in: .userDomainMask)[0].appendingPathComponent("Logs")
        try? FileManager.default.createDirectory(at: d, withIntermediateDirectories: true)
        return d
    }

    func toggleRecording() {
        if recording != nil { stopRecording(); return }
        let f = DateFormatter()
        f.dateFormat = "yyyyMMdd_HHmmss"
        let url = Self.logsDir.appendingPathComponent("\(profile.id)_\(f.string(from: Date())).csv")
        do { recording = try LogWriter(url: url, profile: profile) } catch { lastError = "\(error)" }
    }

    func stopRecording() {
        guard let r = recording else { return }
        r.close()
        recording = nil
        refreshLogs()
    }

    func refreshLogs() {
        let urls = (try? FileManager.default.contentsOfDirectory(at: Self.logsDir, includingPropertiesForKeys: [.creationDateKey])) ?? []
        logs = urls.filter { $0.pathExtension.lowercased() == "csv" }.sorted { $0.lastPathComponent > $1.lastPathComponent }
    }

    func deleteLog(_ url: URL) {
        try? FileManager.default.removeItem(at: url)
        refreshLogs()
    }

    func importLog(_ url: URL) {
        let ok = url.startAccessingSecurityScopedResource()
        defer { if ok { url.stopAccessingSecurityScopedResource() } }
        let dest = Self.logsDir.appendingPathComponent(url.lastPathComponent)
        try? FileManager.default.removeItem(at: dest)
        do { try FileManager.default.copyItem(at: url, to: dest) } catch { lastError = "\(error)" }
        refreshLogs()
    }

    // MARK: one-off DS2 requests (fault memory)

    /// Live polling holds the K-line, so it pauses for one-off requests.
    func oneShot(_ data: [UInt8]) async throws -> DS2Frame {
        let resumeBridge = source == .bridge
        let l: DS2Link
        if let link { l = link } else if bridge.isReady { l = bridge } else { throw LinkError.notConnected }
        if resumeBridge {
            stop()
            try? await Task.sleep(nanoseconds: 150_000_000)  // let the bridge finish its last poll
        }
        defer { if resumeBridge { startBridge() } }
        return try await l.transact(.request(address: profile.address, data: data), timeout: 1.0)
    }

    // MARK: profiles

    func importProfile(_ url: URL) throws {
        let ok = url.startAccessingSecurityScopedResource()
        defer { if ok { url.stopAccessingSecurityScopedResource() } }
        var p = try ECUProfile.load(json: Data(contentsOf: url))
        if ECUProfile.builtIn.contains(where: { $0.id == p.id }) { p.id += "-custom" }
        customProfiles.removeAll { $0.id == p.id }
        customProfiles.append(p)
        profile = p
        gaugeIDs = Array(p.channels.prefix(8).map(\.id))
    }

    func exportProfileURL() -> URL? {
        let url = FileManager.default.temporaryDirectory.appendingPathComponent("\(profile.id).json")
        guard let d = try? profile.json() else { return nil }
        try? d.write(to: url)
        return url
    }

    // MARK: persistence

    private struct Settings: Codable {
        var profileID: String
        var custom: [ECUProfile]
        var gauges: [String]
        var poll: Double
        var dyno: DynoParams
    }

    private var loading = false

    private func saveSettings() {
        guard !loading else { return }
        let s = Settings(profileID: profile.id, custom: customProfiles, gauges: gaugeIDs, poll: pollInterval, dyno: dynoParams)
        if let d = try? JSONEncoder().encode(s) { UserDefaults.standard.set(d, forKey: "settings") }
    }

    private func loadSettings() {
        guard let d = UserDefaults.standard.data(forKey: "settings"),
              let s = try? JSONDecoder().decode(Settings.self, from: d) else { return }
        loading = true
        defer { loading = false }
        customProfiles = s.custom
        profile = (ECUProfile.builtIn + s.custom).first { $0.id == s.profileID } ?? .ms42
        gaugeIDs = s.gauges
        pollInterval = s.poll
        dynoParams = s.dyno
    }
}
