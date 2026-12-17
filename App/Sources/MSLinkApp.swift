import SwiftUI

@main
struct MSLinkApp: App {
    @StateObject private var model = AppModel()

    var body: some Scene {
        WindowGroup {
            ContentView()
                .environmentObject(model)
                .environmentObject(model.bridge)
                .preferredColorScheme(.dark)
                .tint(Theme.accent)
        }
    }
}

struct ContentView: View {
    var body: some View {
        TabView {
            DashView().tabItem { Label("Gauges", systemImage: "gauge.with.dots.needle.67percent") }
            LogsView().tabItem { Label("Logs", systemImage: "list.bullet.rectangle") }
            FaultsView().tabItem { Label("Faults", systemImage: "exclamationmark.triangle") }
            DynoView().tabItem { Label("Dyno", systemImage: "chart.xyaxis.line") }
            SettingsView().tabItem { Label("Setup", systemImage: "gearshape") }
        }
    }
}
