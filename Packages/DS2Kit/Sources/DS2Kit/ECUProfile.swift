import Foundation

/// How to pull one value out of a DS2 response: `value = raw * scale + add`.
public struct Channel: Codable, Hashable, Sendable, Identifiable {
    public enum Kind: String, Codable, Sendable { case u8, s8, u16be, s16be }

    public var id: String
    public var name: String
    public var unit: String
    public var index: Int
    public var kind: Kind
    public var scale: Double
    public var add: Double
    /// Gauge range.
    public var min: Double
    public var max: Double
    /// Optional warning levels. The value is "high" when it reaches them; use
    /// `lowIsBad` for things like battery voltage.
    public var warn: Double?
    public var red: Double?
    public var lowIsBad: Bool
    public var decimals: Int

    public init(id: String, name: String, unit: String, index: Int, kind: Kind = .u8,
                scale: Double = 1, add: Double = 0, min: Double, max: Double,
                warn: Double? = nil, red: Double? = nil, lowIsBad: Bool = false, decimals: Int = 0) {
        self.id = id; self.name = name; self.unit = unit; self.index = index; self.kind = kind
        self.scale = scale; self.add = add; self.min = min; self.max = max
        self.warn = warn; self.red = red; self.lowIsBad = lowIsBad; self.decimals = decimals
    }

    public func decode(_ f: DS2Frame) -> Double? {
        let raw: Double
        switch kind {
        case .u8:
            guard let b = f[index] else { return nil }
            raw = Double(b)
        case .s8:
            guard let b = f[index] else { return nil }
            raw = Double(Int8(bitPattern: b))
        case .u16be:
            guard let h = f[index], let l = f[index + 1] else { return nil }
            raw = Double(UInt16(h) << 8 | UInt16(l))
        case .s16be:
            guard let h = f[index], let l = f[index + 1] else { return nil }
            raw = Double(Int16(bitPattern: UInt16(h) << 8 | UInt16(l)))
        }
        return raw * scale + add
    }

    public enum Level: Sendable { case normal, warn, red }

    public func level(_ v: Double) -> Level {
        func hit(_ t: Double?) -> Bool {
            guard let t else { return false }
            return lowIsBad ? v <= t : v >= t
        }
        if hit(red) { return .red }
        if hit(warn) { return .warn }
        return .normal
    }

    public func format(_ v: Double?) -> String {
        guard let v else { return "—" }
        return String(format: "%.\(decimals)f", v)
    }
}

/// One engine computer: its DS2 address, the live-data request and how to read it.
public struct ECUProfile: Codable, Hashable, Sendable, Identifiable {
    public var id: String
    public var name: String
    public var engines: String
    public var address: UInt8
    /// Data bytes of the live-data request (without address, length and checksum).
    public var liveRequest: [UInt8]
    public var baud: UInt32
    public var channels: [Channel]
    /// True when every channel has been checked against INPA or a real car.
    public var verified: Bool
    public var notes: String

    public var liveFrame: DS2Frame { .request(address: address, data: liveRequest) }

    public func decode(_ f: DS2Frame) -> [String: Double] {
        var out: [String: Double] = [:]
        for c in channels { if let v = c.decode(f) { out[c.id] = v } }
        return out
    }

    public func channel(_ id: String) -> Channel? { channels.first { $0.id == id } }

    public static func load(json: Data) throws -> ECUProfile {
        try JSONDecoder().decode(ECUProfile.self, from: json)
    }

    public func json() throws -> Data {
        let e = JSONEncoder()
        e.outputFormatting = [.prettyPrinted, .sortedKeys]
        return try e.encode(self)
    }
}

public extension ECUProfile {
    /// MS42 (M52TU). The mapping comes from mslive's dash decoder, checked
    /// against INPA traces and real logs (Jan 2026). Load is still an approximation.
    static let ms42 = ECUProfile(
        id: "ms42",
        name: "Siemens MS42",
        engines: "M52TU · E46 320i–328i, E39 520i–528i, E38 728i, Z3",
        address: 0x12,
        liveRequest: [0x0B, 0x03],
        baud: 9600,
        channels: [
            Channel(id: "rpm", name: "Engine speed", unit: "rpm", index: 3, kind: .u16be,
                    min: 0, max: 7000, warn: 6200, red: 6500),
            Channel(id: "coolant", name: "Coolant", unit: "°C", index: 11, scale: 0.75, add: -48,
                    min: 40, max: 130, warn: 105, red: 110, decimals: 1),
            Channel(id: "oil", name: "Oil", unit: "°C", index: 12, scale: 0.79607843, add: -48,
                    min: 40, max: 150, warn: 120, red: 125, decimals: 1),
            Channel(id: "iat", name: "Intake air", unit: "°C", index: 22, scale: 0.75, add: -48,
                    min: -20, max: 80, warn: 55, red: 65, decimals: 1),
            Channel(id: "ign", name: "Timing", unit: "°", index: 14, scale: -0.375, add: 72,
                    min: -10, max: 50, decimals: 1),
            Channel(id: "maf", name: "Air mass", unit: "kg/h", index: 8, kind: .u16be, scale: 0.1,
                    min: 0, max: 800, decimals: 1),
            Channel(id: "load", name: "Load", unit: "%", index: 19, scale: 1 / 2.55,
                    min: 0, max: 100, decimals: 0),
            Channel(id: "vbatt", name: "Battery", unit: "V", index: 23, scale: 0.1,
                    min: 10, max: 15, warn: 12.0, red: 11.4, lowIsBad: true, decimals: 1),
            Channel(id: "thr1", name: "Throttle raw 1", unit: "", index: 6, min: 0, max: 255),
            Channel(id: "thr2", name: "Throttle raw 2", unit: "", index: 7, min: 0, max: 255),
        ],
        verified: true,
        notes: "Load is raw/2.55; throttle bytes are not scaled yet."
    )

    /// For DMEs without a checked map yet (MS41, MS43, MS45, MSS54). It shows
    /// RPM and raw bytes. Copy it, map channels from logs, and import the JSON.
    static let rawDS2 = ECUProfile(
        id: "raw",
        name: "Generic DS2 (raw bytes)",
        engines: "Start here for MS41 / MS45 / MSS54",
        address: 0x12,
        liveRequest: [0x0B, 0x03],
        baud: 9600,
        channels: [
            Channel(id: "rpm", name: "Engine speed (guess)", unit: "rpm", index: 3, kind: .u16be,
                    min: 0, max: 7000),
        ],
        verified: false,
        notes: "Unverified. Use the raw byte view and logs to find each channel, like mslive did for MS42."
    )

    /// MS43 (M54). Only the battery byte is known, from the ds2 library's
    /// part-number table (it sits two bytes later than on MS42). RPM is a guess.
    static let ms43 = ECUProfile(
        id: "ms43",
        name: "Siemens MS43 (partial)",
        engines: "M54 · E46 / E39 / E53 / Z3 / Z4, 2000–2006",
        address: 0x12,
        liveRequest: [0x0B, 0x03],
        baud: 9600,
        channels: [
            Channel(id: "rpm", name: "Engine speed (guess)", unit: "rpm", index: 3, kind: .u16be,
                    min: 0, max: 7000),
            Channel(id: "vbatt", name: "Battery", unit: "V", index: 25, scale: 0.1,
                    min: 10, max: 15, warn: 12.0, red: 11.4, lowIsBad: true, decimals: 1),
        ],
        verified: false,
        notes: "Battery byte from the ds2 library (handmade0octopus/ds2). Map the rest from logs."
    )

    static let builtIn: [ECUProfile] = [.ms42, .ms43, .rawDS2]
}
