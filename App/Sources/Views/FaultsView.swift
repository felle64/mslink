import DS2Kit
import SwiftUI

struct FaultsView: View {
    @EnvironmentObject var model: AppModel
    @EnvironmentObject var bridge: BLEBridge
    @State private var memory: FaultMemory?
    @State private var busy = false
    @State private var message: String?
    @State private var confirmClear = false

    var body: some View {
        NavigationStack {
            List {
                Section {
                    Button { Task { await read() } } label: { Label("Read fault memory", systemImage: "doc.text.magnifyingglass") }
                    Button(role: .destructive) { confirmClear = true } label: { Label("Clear fault memory", systemImage: "trash") }
                } footer: {
                    Text("Live data pauses while the DME is asked. Engine off, ignition on is the safest state for clearing.")
                }
                .disabled(busy || !(bridge.isReady || model.isLive))

                if busy { Section { HStack { ProgressView(); Text("Talking to the DME…") } } }
                if let message { Section { Text(message) } }

                if let m = memory {
                    Section("\(m.count) stored fault\(m.count == 1 ? "" : "s")") {
                        if m.count == 0 { Label("No faults stored", systemImage: "checkmark.circle").foregroundStyle(.green) }
                        ForEach(m.entries) { e in
                            HStack {
                                Text(String(format: "%02X", e.code)).font(.title3.monospaced().bold())
                                Text(e.hex).font(.caption.monospaced()).foregroundStyle(Theme.dim)
                            }
                        }
                    }
                    Section {
                        Text(m.raw.hex).font(.caption.monospaced()).textSelection(.enabled)
                    } header: {
                        Text("Raw response")
                    } footer: {
                        Text("Code text is not decoded yet: it depends on the DME's SGBD. Compare with INPA to add descriptions to the profile.")
                    }
                }
            }
            .navigationTitle("Fault codes")
            .confirmationDialog("Clear all stored faults in the DME?", isPresented: $confirmClear, titleVisibility: .visible) {
                Button("Clear faults", role: .destructive) { Task { await clear() } }
            }
        }
    }

    private func read() async {
        busy = true; message = nil
        defer { busy = false }
        do { memory = FaultMemory(response: try await model.oneShot(DS2Service.readFaults)) } catch { message = "\(error)" }
    }

    private func clear() async {
        busy = true; message = nil
        defer { busy = false }
        do {
            _ = try await model.oneShot(DS2Service.clearFaults)
            message = "Fault memory cleared."
            memory = nil
        } catch { message = "\(error)" }
    }
}
