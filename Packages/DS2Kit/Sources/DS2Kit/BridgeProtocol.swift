import Foundation

/// Messages exchanged with the MSLink ESP32 bridge (see firmware/src/main.cpp).
/// Wire format: `[type u8][len u16 BE][payload]`, possibly split across BLE packets.
public enum BridgeMessage: Equatable, Sendable {
    // phone -> bridge
    case ping
    case config(baud: UInt32, parity: Parity, echo: Bool)
    case transact(timeoutMs: UInt16, frame: DS2Frame)
    case stream(intervalMs: UInt16, timeoutMs: UInt16, frame: DS2Frame)
    case stop
    /// Round gauge screen / demo, passed on over ESP-NOW (firmware 1.4+).
    case gauge(screen: GaugeScreen, demo: Bool)
    // bridge -> phone
    case pong(firmware: String, vbattMillivolts: UInt16, adapter: Adapter = .transceiver)
    case configured
    case response(DS2Frame)
    case streamed(bridgeMillis: UInt32, frame: DS2Frame)
    case stopped
    case gaugeSet(screen: GaugeScreen, demo: Bool)
    case error(BridgeError)
    case unknown(type: UInt8, payload: [UInt8])

    public enum Parity: UInt8, Sendable { case none = 0, even = 1, odd = 2 }

    /// Screens of the round ESP-NOW gauge.
    public enum GaugeScreen: UInt8, Sendable, CaseIterable {
        /// BMW-style coolant needle with the temperature below.
        case classic = 0
        /// Coolant, oil, intake air and battery as numbers.
        case digital = 1
        /// Engine speed on a ring, rpm and road speed as numbers.
        case rpm = 2
    }

    /// What the bridge drives the K-line with.
    public enum Adapter: Equatable, Sendable, CustomStringConvertible {
        case transceiver, ftdi, ch340, cp210x, noCable, other(UInt8)

        init(code: UInt8) {
            switch code {
            case 0: self = .transceiver
            case 1: self = .ftdi
            case 2: self = .ch340
            case 3: self = .cp210x
            case 0xFE: self = .noCable
            default: self = .other(code)
            }
        }

        var code: UInt8 {
            switch self {
            case .transceiver: 0
            case .ftdi: 1
            case .ch340: 2
            case .cp210x: 3
            case .noCable: 0xFE
            case .other(let c): c
            }
        }

        public var description: String {
            switch self {
            case .transceiver: "K-line transceiver"
            case .ftdi: "USB cable (FTDI)"
            case .ch340: "USB cable (CH340)"
            case .cp210x: "USB cable (CP210x)"
            case .noCable: "No USB cable plugged in"
            case .other(let c): "Adapter \(c)"
            }
        }
    }

    public func encoded() -> [UInt8] {
        let (type, payload): (UInt8, [UInt8])
        switch self {
        case .ping: (type, payload) = (0x01, [])
        case let .config(baud, parity, echo):
            (type, payload) = (0x02, be32(baud) + [parity.rawValue, echo ? 1 : 0])
        case let .transact(t, f): (type, payload) = (0x03, be16(t) + f.bytes)
        case let .stream(i, t, f): (type, payload) = (0x04, be16(i) + be16(t) + f.bytes)
        case .stop: (type, payload) = (0x05, [])
        case let .gauge(s, d): (type, payload) = (0x06, [s.rawValue, d ? 1 : 0])
        case let .pong(fw, mv, adapter):
            let parts = fw.split(separator: ".").compactMap { UInt8($0) }
            (type, payload) = (0x81, [parts.first ?? 0, parts.dropFirst().first ?? 0] + be16(mv) + [adapter.code])
        case .configured: (type, payload) = (0x82, [])
        case let .response(f): (type, payload) = (0x83, f.bytes)
        case let .streamed(ms, f): (type, payload) = (0x84, be32(ms) + f.bytes)
        case .stopped: (type, payload) = (0x85, [])
        case let .gaugeSet(s, d): (type, payload) = (0x86, [s.rawValue, d ? 1 : 0])
        case let .error(e): (type, payload) = (0xEE, [e.code])
        case let .unknown(t, p): (type, payload) = (t, p)
        }
        return [type] + be16(UInt16(payload.count)) + payload
    }

    static func decode(type: UInt8, payload p: [UInt8]) -> BridgeMessage {
        switch type {
        case 0x81 where p.count >= 4:
            // Firmware 1.0 sent 4 bytes; the adapter byte was added for USB-cable bridges.
            return .pong(firmware: "\(p[0]).\(p[1])", vbattMillivolts: UInt16(p[2]) << 8 | UInt16(p[3]),
                         adapter: p.count >= 5 ? Adapter(code: p[4]) : .transceiver)
        case 0x82: return .configured
        case 0x83: return .response(DS2Frame(unchecked: p))
        case 0x84 where p.count >= 4:
            let ms = UInt32(p[0]) << 24 | UInt32(p[1]) << 16 | UInt32(p[2]) << 8 | UInt32(p[3])
            return .streamed(bridgeMillis: ms, frame: DS2Frame(unchecked: Array(p[4...])))
        case 0x85: return .stopped
        case 0x86 where p.count >= 2:
            return .gaugeSet(screen: GaugeScreen(rawValue: p[0]) ?? .classic, demo: p[1] & 1 != 0)
        case 0xEE where !p.isEmpty: return .error(BridgeError(code: p[0]))
        default: return .unknown(type: type, payload: p)
        }
    }
}

public enum BridgeError: Error, Equatable, Sendable, CustomStringConvertible {
    case echoTimeout, echoMismatch, headerTimeout, badLength, bodyTimeout, checksum, badRequest, busy, noAdapter
    case other(UInt8)

    init(code: UInt8) {
        switch code {
        case 1: self = .echoTimeout
        case 2: self = .echoMismatch
        case 3: self = .headerTimeout
        case 4: self = .badLength
        case 5: self = .bodyTimeout
        case 6: self = .checksum
        case 7: self = .badRequest
        case 8: self = .busy
        case 9: self = .noAdapter
        default: self = .other(code)
        }
    }

    var code: UInt8 {
        switch self {
        case .echoTimeout: 1
        case .echoMismatch: 2
        case .headerTimeout: 3
        case .badLength: 4
        case .bodyTimeout: 5
        case .checksum: 6
        case .badRequest: 7
        case .busy: 8
        case .noAdapter: 9
        case .other(let c): c
        }
    }

    public var description: String {
        switch self {
        case .echoTimeout: "No echo from the K-line transceiver (check wiring and the 12 V supply)"
        case .echoMismatch: "Echo did not match (another tester on the bus, or wrong baud)"
        case .headerTimeout: "DME did not answer (ignition on? right ECU address?)"
        case .badLength: "DME sent an invalid length byte"
        case .bodyTimeout: "DME response was cut off"
        case .checksum: "Checksum error on the K-line"
        case .badRequest: "The bridge rejected the request"
        case .busy: "The bridge is streaming; stop it first"
        case .noAdapter: "No K+DCAN cable on the bridge's USB port (FTDI, CH340 or CP210x)"
        case .other(let c): "Bridge error \(c)"
        }
    }
}

/// Reassembles bridge messages from BLE notification fragments.
public struct BridgeReassembler: Sendable {
    private var buffer: [UInt8] = []
    public init() {}

    public mutating func feed(_ bytes: [UInt8]) -> [BridgeMessage] {
        buffer += bytes
        var out: [BridgeMessage] = []
        while buffer.count >= 3 {
            let len = Int(buffer[1]) << 8 | Int(buffer[2])
            guard len <= 1024 else { buffer.removeAll(); break }  // garbage: resync
            guard buffer.count >= 3 + len else { break }
            out.append(.decode(type: buffer[0], payload: Array(buffer[3..<(3 + len)])))
            buffer.removeFirst(3 + len)
        }
        return out
    }

    public mutating func reset() { buffer.removeAll() }
}

@inline(__always) func be16(_ v: UInt16) -> [UInt8] { [UInt8(v >> 8), UInt8(v & 0xFF)] }
@inline(__always) func be32(_ v: UInt32) -> [UInt8] {
    [UInt8(v >> 24), UInt8((v >> 16) & 0xFF), UInt8((v >> 8) & 0xFF), UInt8(v & 0xFF)]
}
