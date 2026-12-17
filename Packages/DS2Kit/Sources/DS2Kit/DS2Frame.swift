import Foundation

/// A BMW DS2 frame: `[address][total length][data...][xor checksum]`.
/// The length byte counts the whole frame, including itself and the checksum.
public struct DS2Frame: Equatable, Sendable, CustomStringConvertible {
    public let bytes: [UInt8]

    public enum FrameError: Error, Equatable, CustomStringConvertible {
        case tooShort(Int)
        case lengthMismatch(declared: Int, actual: Int)
        case badChecksum(expected: UInt8, actual: UInt8)

        public var description: String {
            switch self {
            case .tooShort(let n): return "Frame too short (\(n) bytes)"
            case let .lengthMismatch(d, a): return "Length byte says \(d), got \(a) bytes"
            case let .badChecksum(e, a): return String(format: "Bad checksum: expected %02X, got %02X", e, a)
            }
        }
    }

    /// Builds a request: adds the length byte and the checksum.
    public static func request(address: UInt8, data: [UInt8]) -> DS2Frame {
        var b: [UInt8] = [address, UInt8(data.count + 3)]
        b += data
        b.append(xorChecksum(b))
        return DS2Frame(unchecked: b)
    }

    /// Validates the length byte and checksum.
    public init(validating bytes: [UInt8]) throws {
        guard bytes.count >= 3 else { throw FrameError.tooShort(bytes.count) }
        guard Int(bytes[1]) == bytes.count else {
            throw FrameError.lengthMismatch(declared: Int(bytes[1]), actual: bytes.count)
        }
        let expected = DS2Frame.xorChecksum(bytes.dropLast())
        guard expected == bytes.last! else { throw FrameError.badChecksum(expected: expected, actual: bytes.last!) }
        self.bytes = bytes
    }

    /// No validation. Used for replaying logs that stored only part of a frame.
    public init(unchecked bytes: [UInt8]) { self.bytes = bytes }

    public var address: UInt8 { bytes.first ?? 0 }

    /// For responses, byte 2 is the status: A0 = OK, A1 = busy, A2 = rejected, FF = error.
    public var status: DS2Status { bytes.count > 2 ? DS2Status(rawValue: bytes[2]) : .unknown(0) }

    /// Bytes between the status byte and the checksum.
    public var payload: ArraySlice<UInt8> {
        guard bytes.count > 4 else { return [] }
        return bytes[3..<(bytes.count - 1)]
    }

    public subscript(i: Int) -> UInt8? { i >= 0 && i < bytes.count ? bytes[i] : nil }

    public var hex: String { bytes.map { String(format: "%02X", $0) }.joined(separator: " ") }
    public var description: String { hex }

    public init?(hex: String) {
        let parts = hex.split(whereSeparator: { $0 == " " || $0 == ":" })
        var out: [UInt8] = []
        if parts.count == 1, parts[0].count > 2 {
            var s = Substring(parts[0])
            while s.count >= 2 {
                guard let v = UInt8(s.prefix(2), radix: 16) else { return nil }
                out.append(v); s = s.dropFirst(2)
            }
        } else {
            for p in parts { guard let v = UInt8(p, radix: 16) else { return nil }; out.append(v) }
        }
        self.init(unchecked: out)
    }

    public static func xorChecksum<S: Sequence>(_ s: S) -> UInt8 where S.Element == UInt8 {
        s.reduce(0, ^)
    }
}

public enum DS2Status: Equatable, Sendable {
    case ok, busy, rejected, error, unknown(UInt8)
    init(rawValue: UInt8) {
        switch rawValue {
        case 0xA0: self = .ok
        case 0xA1: self = .busy
        case 0xA2: self = .rejected
        case 0xFF: self = .error
        default: self = .unknown(rawValue)
        }
    }
}

/// DS2 services used by the app. All read-only, except clearFaults.
public enum DS2Service {
    public static let ident: [UInt8] = [0x00]
    public static let readFaults: [UInt8] = [0x04]
    public static let clearFaults: [UInt8] = [0x05]
}
