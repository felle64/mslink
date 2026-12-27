import Charts
import DS2Kit
import SwiftUI

struct DashView: View {
    @EnvironmentObject var model: AppModel
    @EnvironmentObject var bridge: BLEBridge
    @State private var showConnect = false
    @State private var selected = "coolant"
    @State private var showRaw = false

    private let columns = [GridItem(.adaptive(minimum: 150), spacing: 10)]

    var body: some View {
        NavigationStack {
            ScrollView {
                VStack(spacing: 12) {
                    statusBar
                    alerts
                    if let rpm = model.profile.channel("rpm") {
                        Card { RPMBar(channel: rpm, value: model.values["rpm"]) }
                    }
                    LazyVGrid(columns: columns, spacing: 10) {
                        ForEach(model.gauges.filter { $0.id != "rpm" }) { c in
                            GaugeDial(channel: c, value: model.values[c.id], selected: c.id == selected)
                                .onTapGesture { selected = c.id }
                        }
                    }
                    graph
                    RoundGaugeCard()
                    if showRaw { rawBytes }
                }
                .padding()
            }
            .background(Theme.bg)
            .navigationTitle(model.profile.name)
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .topBarLeading) {
                    Button { showRaw.toggle() } label: { Image(systemName: "number") }
                }
                ToolbarItem(placement: .topBarTrailing) { recordButton }
            }
            .sheet(isPresented: $showConnect) { ConnectSheet() }
        }
    }

    // MARK: pieces

    private var statusBar: some View {
        Card {
            HStack(spacing: 10) {
                Circle().fill(model.isLive ? Color.green : Theme.dim).frame(width: 10, height: 10)
                VStack(alignment: .leading, spacing: 2) {
                    Text(sourceLabel).font(.subheadline.weight(.semibold))
                    HStack(spacing: 10) {
                        if model.isLive { Text(String(format: "%.1f Hz", model.rateHz)) }
                        if model.errorCount > 0 { Text("\(model.errorCount) errors").foregroundStyle(Theme.yellow) }
                        if let v = bridge.bridgeVolts { Text(String(format: "OBD %.1f V", v)) }
                    }
                    .font(.caption.monospacedDigit())
                    .foregroundStyle(Theme.dim)
                }
                Spacer()
                if model.isLive {
                    Button("Stop", role: .destructive) { model.stop() }.buttonStyle(.bordered)
                } else if bridge.isReady {
                    Button("Start") { model.startBridge() }.buttonStyle(.borderedProminent)
                } else {
                    Menu {
                        Button("Connect bridge…", systemImage: "antenna.radiowaves.left.and.right") { showConnect = true }
                        Button("Demo (real MS42 log)", systemImage: "play.circle") { model.startDemo() }
                    } label: {
                        Text("Connect").padding(.horizontal, 4)
                    }
                    .buttonStyle(.borderedProminent)
                }
            }
        }
        .overlay(alignment: .bottomLeading) {
            if let e = model.lastError, model.isLive {
                Text(e).font(.caption2).foregroundStyle(Theme.yellow).lineLimit(1)
                    .padding(.horizontal, 12).offset(y: 16)
            }
        }
        .padding(.bottom, model.lastError != nil && model.isLive ? 12 : 0)
    }

    private var sourceLabel: String {
        switch model.source {
        case .none: bridge.isReady ? "Bridge ready · \(bridge.state.label)" : bridge.state.label
        case .bridge: bridge.displayName
        case .replay(let n): n
        }
    }

    /// mslive-style HOT / LOW warnings, for any channel at its red level.
    @ViewBuilder private var alerts: some View {
        let reds = model.gauges.filter { c in model.values[c.id].map { c.level($0) == .red } ?? false }
        if !reds.isEmpty {
            TimelineView(.periodic(from: .now, by: 0.25)) { ctx in
                let on = Int(ctx.date.timeIntervalSince1970 * 4) % 2 == 0
                HStack {
                    Image(systemName: "exclamationmark.triangle.fill")
                    Text(reds.map { "\($0.name) \($0.lowIsBad ? "LOW" : "HOT")" }.joined(separator: " · "))
                        .fontWeight(.bold)
                }
                .frame(maxWidth: .infinity)
                .padding(10)
                .background(on ? Theme.red : Theme.red.opacity(0.35), in: RoundedRectangle(cornerRadius: 12))
                .foregroundStyle(.white)
            }
        }
    }

    private var graph: some View {
        Card {
            let c = model.profile.channel(selected)
            let pts = model.history[selected] ?? []
            let t0 = pts.last?.t ?? 0
            VStack(alignment: .leading) {
                Text("\(c?.name ?? selected) · last 30 s").font(.caption).foregroundStyle(Theme.dim)
                Chart(pts) { p in
                    LineMark(x: .value("s", p.t - t0), y: .value(c?.unit ?? "", p.v))
                        .interpolationMethod(.monotone)
                        .foregroundStyle(Theme.accent)
                }
                .chartXScale(domain: -30...0)
                .chartXAxisLabel("seconds")
                .frame(height: 150)
            }
        }
    }

    private var rawBytes: some View {
        Card {
            VStack(alignment: .leading, spacing: 6) {
                Text("Raw response · tap a gauge, compare with these to map new channels")
                    .font(.caption).foregroundStyle(Theme.dim)
                let bytes = model.lastFrame?.bytes ?? []
                LazyVGrid(columns: Array(repeating: GridItem(.flexible(), spacing: 4), count: 8), spacing: 4) {
                    ForEach(Array(bytes.enumerated()), id: \.offset) { i, b in
                        VStack(spacing: 0) {
                            Text("\(i)").font(.system(size: 8)).foregroundStyle(Theme.dim)
                            Text(String(format: "%02X", b)).font(.system(.caption, design: .monospaced))
                        }
                        .frame(maxWidth: .infinity)
                        .padding(.vertical, 3)
                        .background(Theme.bg, in: RoundedRectangle(cornerRadius: 4))
                    }
                }
            }
        }
    }

    private var recordButton: some View {
        Button {
            model.toggleRecording()
        } label: {
            if let r = model.recording {
                Label("\(r.rowCount)", systemImage: "stop.circle.fill").foregroundStyle(Theme.red)
            } else {
                Label("Record", systemImage: "record.circle")
            }
        }
        .disabled(!model.isLive && model.recording == nil)
    }
}

struct ConnectSheet: View {
    @EnvironmentObject var model: AppModel
    @EnvironmentObject var bridge: BLEBridge
    @Environment(\.dismiss) private var dismiss
    @State private var error: String?

    var body: some View {
        NavigationStack {
            List {
                Section {
                    if bridge.found.isEmpty {
                        HStack { ProgressView(); Text("Looking for MSLink bridges…").foregroundStyle(Theme.dim) }
                    }
                    ForEach(bridge.found) { f in
                        Button {
                            Task {
                                do {
                                    try await bridge.connect(f)
                                    model.startBridge()
                                    dismiss()
                                } catch { self.error = "\(error)" }
                            }
                        } label: {
                            HStack {
                                Image(systemName: "antenna.radiowaves.left.and.right")
                                Text(f.name)
                                Spacer()
                                Text("\(f.rssi) dBm").font(.caption.monospacedDigit()).foregroundStyle(Theme.dim)
                            }
                        }
                    }
                } footer: {
                    Text("Ignition on, bridge plugged into the OBD port. The bridge's LED blinks while it waits for the phone.")
                }
                if let error { Section { Text(error).foregroundStyle(Theme.red) } }
                Section { Text(bridge.state.label).foregroundStyle(Theme.dim) }
            }
            .navigationTitle("Connect")
            .toolbar { ToolbarItem(placement: .cancellationAction) { Button("Close") { dismiss() } } }
            .onAppear { bridge.startScan() }
            .onDisappear { bridge.stopScan() }
        }
        .presentationDetents([.medium, .large])
    }
}
