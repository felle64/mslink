import DS2Kit
import SwiftUI
import UniformTypeIdentifiers

struct LogsView: View {
    @EnvironmentObject var model: AppModel
    @State private var importing = false

    var body: some View {
        NavigationStack {
            List {
                if model.logs.isEmpty {
                    ContentUnavailableView("No logs yet", systemImage: "record.circle",
                                           description: Text("Tap Record on the Gauges tab while live, or import an mslive CSV."))
                }
                ForEach(model.logs, id: \.self) { url in
                    HStack {
                        VStack(alignment: .leading) {
                            Text(url.deletingPathExtension().lastPathComponent).font(.body.monospaced())
                            Text(size(url)).font(.caption).foregroundStyle(Theme.dim)
                        }
                        Spacer()
                        Button { model.startReplay(url) } label: { Image(systemName: "play.circle.fill").font(.title2) }
                            .buttonStyle(.borderless)
                        ShareLink(item: url) { Image(systemName: "square.and.arrow.up") }
                            .buttonStyle(.borderless)
                    }
                    .swipeActions { Button("Delete", role: .destructive) { model.deleteLog(url) } }
                }
            }
            .navigationTitle("Logs")
            .toolbar {
                Button { importing = true } label: { Image(systemName: "square.and.arrow.down") }
            }
            .fileImporter(isPresented: $importing, allowedContentTypes: [.commaSeparatedText, .plainText]) { r in
                if case .success(let url) = r { model.importLog(url) }
            }
            .onAppear { model.refreshLogs() }
            .refreshable { model.refreshLogs() }
        }
    }

    private func size(_ url: URL) -> String {
        let bytes = (try? url.resourceValues(forKeys: [.fileSizeKey]).fileSize) ?? 0
        return ByteCountFormatter.string(fromByteCount: Int64(bytes), countStyle: .file)
    }
}
