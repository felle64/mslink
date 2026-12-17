import Foundation

/// The DME's answer to the ident request (`12 04 00 16`). The payload is ASCII
/// and starts with the 7-digit BMW part number, e.g. "7500255" for an MS42.
public struct DMEIdent: Equatable, Sendable {
    public enum Family: String, Sendable { case ms42 = "MS42", ms43 = "MS43" }

    public let partNumber: String
    /// The whole payload as text, unprintable bytes shown as spaces.
    public let text: String

    public init?(_ frame: DS2Frame) {
        guard frame.status == .ok else { return nil }
        let p = Array(frame.payload)
        guard p.count >= 7 else { return nil }
        let pn = String(decoding: p.prefix(7), as: UTF8.self)
        guard pn.allSatisfy(\.isNumber) else { return nil }
        partNumber = pn
        text = String(p.map { (0x20...0x7E).contains($0) ? Character(UnicodeScalar($0)) : " " })
            .trimmingCharacters(in: .whitespaces)
    }

    /// Part numbers from the handmade0octopus/ds2 library's battery-byte table.
    /// Anything else is unknown (the library only guesses MS41 for those).
    static let families: [String: Family] = [
        "1429764": .ms42, "1430844": .ms42, "7526753": .ms42, "7500255": .ms42,
        "7511570": .ms43, "7519308": .ms43, "7545150": .ms43, "7551615": .ms43,
    ]

    public var family: Family? { Self.families[partNumber] }

    /// The built-in profile that fits this DME, if there is one.
    public var suggestedProfile: ECUProfile? {
        switch family {
        case .ms42: return .ms42
        case .ms43: return .ms43
        case nil: return nil
        }
    }
}
