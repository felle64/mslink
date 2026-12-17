import DS2Kit
import SwiftUI

struct SettingsView: View {
    @EnvironmentObject var model: AppModel
    @EnvironmentObject var bridge: BLEBridge
    @State private var importing = false
    @State private var message: String?

    var body: some View {
        NavigationStack {
            Form {
                Section {
                    Picker("Engine computer", selection: Binding(
                        get: { model.profile.id },
                        set: { id in
                            if let p = model.allProfiles.first(where: { $0.id == id }) {
                                model.stop()
                                model.profile = p
                                model.gaugeIDs = Array(p.channels.prefix(8).map(\.id))
                            }
                        })) {
                        ForEach(model.allProfiles) { Text($0.name).tag($0.id) }
                    }
                    Text(model.profile.engines).font(.caption).foregroundStyle(Theme.dim)
                    if let d = model.dme {
                        LabeledContent("Part number", value: d.family.map { "\(d.partNumber) · \($0.rawValue)" } ?? d.partNumber)
                    }
                    if let n = model.dmeNote { Text(n).font(.caption).foregroundStyle(Theme.yellow) }
                    Label(model.profile.verified ? "Channels checked on a real car" : "Unverified mapping",
                          systemImage: model.profile.verified ? "checkmark.seal" : "questionmark.diamond")
                        .foregroundStyle(model.profile.verified ? .green : Theme.yellow)
                    if !model.profile.notes.isEmpty { Text(model.profile.notes).font(.caption) }
                    Button("Import profile JSON…") { importing = true }
                    if let url = model.exportProfileURL() {
                        ShareLink("Export this profile", item: url)
                    }
                } header: { Text("DME") } footer: {
                    Text("A profile says where each value sits in the DS2 response. Export one, edit the byte indexes and scales, and import it to add MS41, MS43 or others.")
                }

                Section("Gauges") {
                    ForEach(model.profile.channels) { c in
                        Toggle(isOn: Binding(
                            get: { model.gaugeIDs.contains(c.id) },
                            set: { on in
                                if on { model.gaugeIDs.append(c.id) } else { model.gaugeIDs.removeAll { $0 == c.id } }
                            })) {
                            VStack(alignment: .leading) {
                                Text(c.name)
                                Text("byte \(c.index) · \(c.kind.rawValue)").font(.caption2).foregroundStyle(Theme.dim)
                            }
                        }
                    }
                }

                Section {
                    LabeledContent("Poll gap", value: model.pollInterval == 0 ? "none (fastest)" : "\(Int(model.pollInterval * 1000)) ms")
                    Slider(value: $model.pollInterval, in: 0...0.5, step: 0.05)
                } header: { Text("Polling") } footer: {
                    Text("At 9600 baud one MS42 status frame takes about 45 ms, so expect roughly 10–15 Hz. Applies the next time live data starts.")
                }

                Section("Bridge") {
                    LabeledContent("Status", value: bridge.state.label)
                    if let fw = bridge.firmware { LabeledContent("Firmware", value: fw) }
                    if let v = bridge.bridgeVolts { LabeledContent("OBD voltage", value: String(format: "%.2f V", v)) }
                    if let a = bridge.adapter {
                        LabeledContent("K-line via", value: a.description)
                            .foregroundStyle(a == .noCable ? Theme.yellow : Theme.text)
                    }
                    Toggle("Transceiver echoes TX", isOn: Binding(get: { bridge.echo }, set: { bridge.echo = $0 }))
                    if bridge.isReady {
                        Button("Refresh status") { Task { await bridge.refreshBattery() } }
                        Button("Identify DME") { Task { await model.identify() } }
                        Button("Disconnect", role: .destructive) { model.stop(); bridge.disconnect() }
                    }
                }

                if let message { Section { Text(message).foregroundStyle(Theme.yellow) } }

                Section("About") {
                    Text("MSLink reads live data and fault memory from Siemens DMEs over DS2 / K-line, through an ESP32 BLE bridge. It does not write maps or flash the DME, and has no emissions-related functions.")
                        .font(.footnote)
                    Text("Not affiliated with BMW AG or Siemens.").font(.footnote).foregroundStyle(Theme.dim)
                }
            }
            .navigationTitle("Setup")
            .fileImporter(isPresented: $importing, allowedContentTypes: [.json]) { r in
                do { try model.importProfile(r.get()); message = nil } catch { message = "\(error)" }
            }
        }
    }
}
