import Foundation

public struct TimedFrame: Sendable {
    /// Seconds. Wall-clock for live data; the log's own timestamps for replay.
    public var time: TimeInterval
    public var frame: DS2Frame
    public init(time: TimeInterval, frame: DS2Frame) { self.time = time; self.frame = frame }
}

/// Anything that can carry DS2 frames: the BLE bridge, or a replayed log.
@MainActor
public protocol DS2Link: AnyObject {
    var displayName: String { get }
    /// Sends one request and waits for the validated response.
    func transact(_ request: DS2Frame, timeout: TimeInterval) async throws -> DS2Frame
    /// Polls one request over and over. Errors on single polls arrive as
    /// `.failure` values; the stream only ends when stopped or the link drops.
    func stream(_ request: DS2Frame, interval: TimeInterval) -> AsyncStream<Result<TimedFrame, Error>>
    func stopStream() async
}

public enum LinkError: Error, CustomStringConvertible {
    case notConnected, timeout, unsupported(String), status(DS2Status)
    public var description: String {
        switch self {
        case .notConnected: "Not connected"
        case .timeout: "Timed out"
        case .unsupported(let s): s
        case .status(let s): "DME answered \(s)"
        }
    }
}

/// Plays back a log as if it were a car. Used for demo mode and for reviewing logs.
@MainActor
public final class ReplayLink: DS2Link {
    public let log: LogFile
    public var speed: Double
    public var loops: Bool
    public var displayName: String { "Replay: \(log.name)" }
    private var task: Task<Void, Never>?

    public init(log: LogFile, speed: Double = 1, loops: Bool = true) {
        self.log = log; self.speed = speed; self.loops = loops
    }

    public func transact(_ request: DS2Frame, timeout: TimeInterval) async throws -> DS2Frame {
        let service = request[2]
        switch service {
        case DS2Service.readFaults[0]:
            // Demo: an empty fault memory.
            return .request(address: request.address, data: [0xA0, 0x00])
        case DS2Service.clearFaults[0]:
            return .request(address: request.address, data: [0xA0])
        default:
            if let f = log.rows.first?.frame { return f }
            throw LinkError.unsupported("Nothing to replay")
        }
    }

    public func stream(_ request: DS2Frame, interval: TimeInterval) -> AsyncStream<Result<TimedFrame, Error>> {
        task?.cancel()
        let rows = log.rows
        let speed = max(0.05, self.speed)
        let loops = self.loops
        return AsyncStream { cont in
            let t = Task {
                guard !rows.isEmpty else { cont.finish(); return }
                repeat {
                    for (i, row) in rows.enumerated() {
                        if Task.isCancelled { break }
                        if i > 0 {
                            let dt = min(2, max(0, row.time - rows[i - 1].time)) / speed
                            try? await Task.sleep(nanoseconds: UInt64(dt * 1_000_000_000))
                        }
                        cont.yield(.success(TimedFrame(time: Date().timeIntervalSince1970, frame: row.frame)))
                    }
                } while loops && !Task.isCancelled
                cont.finish()
            }
            self.task = t
            cont.onTermination = { _ in t.cancel() }
        }
    }

    public func stopStream() async { task?.cancel(); task = nil }
}
