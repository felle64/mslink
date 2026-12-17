import Foundation

/// Result of a DS2 "read fault memory" (service 0x04).
///
/// The meaning of each entry depends on the DME's SGBD, so this stays close to
/// the raw bytes: entries are listed as hex, with the first byte as the code.
/// Text lookups can be added per profile once checked against INPA.
public struct FaultMemory: Equatable, Sendable {
    public struct Entry: Equatable, Sendable, Identifiable {
        public var id: Int
        public var code: UInt8
        public var bytes: [UInt8]
        public var hex: String { bytes.map { String(format: "%02X", $0) }.joined(separator: " ") }
    }

    public var raw: DS2Frame
    public var count: Int
    public var entries: [Entry]

    public init(response: DS2Frame) {
        raw = response
        let p = Array(response.payload)
        let n = Int(p.first ?? 0)
        count = n
        let body = Array(p.dropFirst())
        if n > 0, !body.isEmpty, body.count % n == 0 {
            let size = body.count / n
            entries = (0..<n).map { i in
                let chunk = Array(body[(i * size)..<((i + 1) * size)])
                return Entry(id: i, code: chunk[0], bytes: chunk)
            }
        } else {
            entries = []
        }
    }
}
