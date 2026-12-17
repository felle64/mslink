import Foundation

/// A log of DS2 frames. Reads mslive CSVs (`ts`, `b0`...`bN` columns) and
/// MSLink CSVs (`t`, `frame` hex column, then decoded channels).
public struct LogFile: Sendable {
    public struct Row: Sendable { public var time: TimeInterval; public var frame: DS2Frame }

    public var name: String
    public var rows: [Row]

    public init(name: String, rows: [Row]) { self.name = name; self.rows = rows }

    public enum ParseError: Error, CustomStringConvertible {
        case empty, noFrameColumns
        public var description: String {
            switch self {
            case .empty: "The log is empty"
            case .noFrameColumns: "No raw frame columns (need `frame` or b0, b1, …)"
            }
        }
    }

    public init(name: String, csv: String) throws {
        let lines = csv.split(whereSeparator: \.isNewline)
        guard let headerLine = lines.first else { throw ParseError.empty }
        let header = headerLine.split(separator: ",", omittingEmptySubsequences: false).map { $0.trimmingCharacters(in: .whitespaces) }
        let timeCol = header.firstIndex(of: "t") ?? header.firstIndex(of: "ts") ?? 0
        let frameCol = header.firstIndex(of: "frame")
        var byteCols: [Int] = []
        var i = 0
        while let c = header.firstIndex(of: "b\(i)") { byteCols.append(c); i += 1 }
        guard frameCol != nil || !byteCols.isEmpty else { throw ParseError.noFrameColumns }

        var rows: [Row] = []
        rows.reserveCapacity(lines.count)
        for line in lines.dropFirst() {
            let f = line.split(separator: ",", omittingEmptySubsequences: false)
            guard timeCol < f.count, let t = Double(f[timeCol]) else { continue }
            let frame: DS2Frame?
            if let fc = frameCol, fc < f.count {
                frame = DS2Frame(hex: String(f[fc]))
            } else {
                let bytes = byteCols.compactMap { $0 < f.count ? UInt8(f[$0].trimmingCharacters(in: .whitespaces)) : nil }
                frame = bytes.count == byteCols.count ? DS2Frame(unchecked: bytes) : nil
            }
            if let frame { rows.append(Row(time: t, frame: frame)) }
        }
        guard !rows.isEmpty else { throw ParseError.empty }
        self.name = name
        self.rows = rows
    }

    public var duration: TimeInterval { (rows.last?.time ?? 0) - (rows.first?.time ?? 0) }

    /// One decoded series per channel, with time relative to the start.
    public func series(_ profile: ECUProfile, channel: String) -> [(t: Double, v: Double)] {
        guard let c = profile.channel(channel), let t0 = rows.first?.time else { return [] }
        return rows.compactMap { r in c.decode(r.frame).map { (r.time - t0, $0) } }
    }
}

/// Writes MSLink CSV logs: `t,frame,<channel ids...>`.
public final class LogWriter {
    public let url: URL
    private let handle: FileHandle
    private let profile: ECUProfile
    public private(set) var rowCount = 0

    public init(url: URL, profile: ECUProfile) throws {
        self.url = url
        self.profile = profile
        let header = (["t", "frame"] + profile.channels.map(\.id)).joined(separator: ",") + "\n"
        try Data(header.utf8).write(to: url)
        handle = try FileHandle(forWritingTo: url)
        handle.seekToEndOfFile()
    }

    public func append(_ tf: TimedFrame) {
        let values = profile.decode(tf.frame)
        var cols = [String(format: "%.3f", tf.time), tf.frame.bytes.map { String(format: "%02X", $0) }.joined()]
        cols += profile.channels.map { c in values[c.id].map { String(format: "%.3f", $0) } ?? "" }
        handle.write(Data((cols.joined(separator: ",") + "\n").utf8))
        rowCount += 1
    }

    public func close() { try? handle.close() }
    deinit { close() }
}
