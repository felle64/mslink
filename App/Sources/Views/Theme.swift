import DS2Kit
import SwiftUI

/// Same palette as the mslive pygame dash.
enum Theme {
    static let bg = Color(red: 18 / 255, green: 18 / 255, blue: 20 / 255)
    static let tile = Color(red: 26 / 255, green: 26 / 255, blue: 30 / 255)
    static let border = Color(red: 40 / 255, green: 40 / 255, blue: 46 / 255)
    static let text = Color(red: 245 / 255, green: 245 / 255, blue: 245 / 255)
    static let dim = Color(red: 170 / 255, green: 170 / 255, blue: 170 / 255)
    static let yellow = Color(red: 1, green: 210 / 255, blue: 70 / 255)
    static let red = Color(red: 1, green: 80 / 255, blue: 80 / 255)
    static let accent = Color(red: 90 / 255, green: 200 / 255, blue: 250 / 255)

    static func color(_ level: Channel.Level) -> Color {
        switch level {
        case .normal: accent
        case .warn: yellow
        case .red: red
        }
    }
}

struct Card<Content: View>: View {
    @ViewBuilder var content: Content
    var body: some View {
        content
            .padding(12)
            .frame(maxWidth: .infinity, alignment: .leading)
            .background(Theme.tile, in: RoundedRectangle(cornerRadius: 14))
            .overlay(RoundedRectangle(cornerRadius: 14).stroke(Theme.border))
    }
}
