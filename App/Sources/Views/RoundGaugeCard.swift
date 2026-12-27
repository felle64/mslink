import DS2Kit
import SwiftUI

/// Picks what the round gauge in the car shows. The bridge passes it on over ESP-NOW.
struct RoundGaugeCard: View {
    typealias Screen = BridgeMessage.GaugeScreen

    @EnvironmentObject var bridge: BLEBridge
    /// Last choice the bridge accepted. The gauge itself doesn't report back, so
    /// nothing is highlighted until a button is used.
    @State private var sent: Screen?
    @State private var demo = false
    @State private var sending = false
    @State private var error: String?

    var body: some View {
        Card {
            VStack(alignment: .leading, spacing: 10) {
                Text("Round gauge").font(.caption).foregroundStyle(Theme.dim)
                HStack(spacing: 8) {
                    ForEach(Screen.allCases, id: \.self) { s in
                        button(s.title, on: sent == s) { await send(s, demo: demo) }
                    }
                    button("Demo", on: demo) { await send(sent ?? .classic, demo: !demo) }
                }
                if let note { Text(note).font(.caption2).foregroundStyle(error == nil ? Theme.dim : Theme.yellow) }
            }
            .frame(maxWidth: .infinity, alignment: .leading)
        }
        .disabled(!bridge.isReady || sending)
        .onChange(of: bridge.isReady) { _, _ in
            sent = nil
            demo = false
            error = nil
        }
    }

    private var note: String? {
        if !bridge.isReady { return "Connect the bridge to change the round gauge." }
        if let error { return error }
        return demo ? "The round gauge shows made-up demo values." : nil
    }

    private func button(_ title: String, on: Bool, action: @escaping () async -> Void) -> some View {
        Button { Task { await action() } } label: {
            Text(title).font(.subheadline.weight(.medium)).lineLimit(1).minimumScaleFactor(0.7)
                .frame(maxWidth: .infinity)
        }
        .buttonStyle(.bordered)
        .tint(on ? Theme.accent : Theme.dim)
        .accessibilityAddTraits(on ? .isSelected : [])
    }

    private func send(_ screen: Screen, demo: Bool) async {
        sending = true
        defer { sending = false }
        do {
            try await bridge.setGauge(screen, demo: demo)
            sent = screen
            self.demo = demo
            error = nil
        } catch {
            self.error = "\(error)"
        }
    }
}

private extension BridgeMessage.GaugeScreen {
    var title: String {
        switch self {
        case .classic: "Classic"
        case .digital: "Digital"
        case .rpm: "RPM"
        }
    }
}
