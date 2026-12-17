import DS2Kit
import SwiftUI

/// A 270° dial. The arc and value turn yellow/red at the channel's warning levels.
struct GaugeDial: View {
    let channel: Channel
    let value: Double?
    var selected = false

    private var fraction: Double {
        guard let v = value, channel.max > channel.min else { return 0 }
        return min(1, max(0, (v - channel.min) / (channel.max - channel.min)))
    }

    private var level: Channel.Level { value.map(channel.level) ?? .normal }

    var body: some View {
        let color = Theme.color(level)
        VStack(spacing: 2) {
            ZStack {
                Circle()
                    .trim(from: 0, to: 0.75)
                    .stroke(Theme.border, style: StrokeStyle(lineWidth: 9, lineCap: .round))
                    .rotationEffect(.degrees(135))
                if let w = channel.warn, channel.max > channel.min {
                    tick(at: (w - channel.min) / (channel.max - channel.min), color: Theme.yellow)
                }
                if let r = channel.red, channel.max > channel.min {
                    tick(at: (r - channel.min) / (channel.max - channel.min), color: Theme.red)
                }
                Circle()
                    .trim(from: 0, to: 0.75 * fraction)
                    .stroke(color, style: StrokeStyle(lineWidth: 9, lineCap: .round))
                    .rotationEffect(.degrees(135))
                    .animation(.easeOut(duration: 0.12), value: fraction)
                VStack(spacing: 0) {
                    Text(channel.format(value))
                        .font(.system(size: 26, weight: .semibold, design: .rounded).monospacedDigit())
                        .foregroundStyle(level == .normal ? Theme.text : color)
                        .minimumScaleFactor(0.5)
                        .lineLimit(1)
                    Text(channel.unit).font(.caption2).foregroundStyle(Theme.dim)
                }
                .padding(.horizontal, 14)
            }
            .aspectRatio(1, contentMode: .fit)
            Text(channel.name).font(.caption).foregroundStyle(Theme.dim).lineLimit(1)
        }
        .padding(10)
        .background(level == .red ? Theme.red.opacity(0.18) : Theme.tile, in: RoundedRectangle(cornerRadius: 14))
        .overlay(RoundedRectangle(cornerRadius: 14).stroke(selected ? Theme.accent : Theme.border, lineWidth: selected ? 2 : 1))
    }

    private func tick(at f: Double, color: Color) -> some View {
        let clamped = min(1, max(0, f))
        return Circle()
            .trim(from: max(0, 0.75 * clamped - 0.004), to: 0.75 * clamped + 0.004)
            .stroke(color, style: StrokeStyle(lineWidth: 15))
            .rotationEffect(.degrees(135))
    }
}

/// Wide RPM bar with shift colours.
struct RPMBar: View {
    let channel: Channel
    let value: Double?

    var body: some View {
        let v = value ?? 0
        let f = channel.max > 0 ? min(1, max(0, v / channel.max)) : 0
        let level = channel.level(v)
        VStack(alignment: .leading, spacing: 6) {
            HStack(alignment: .firstTextBaseline) {
                Text(channel.format(value))
                    .font(.system(size: 52, weight: .bold, design: .rounded).monospacedDigit())
                    .foregroundStyle(level == .normal ? Theme.text : Theme.color(level))
                Text("rpm").foregroundStyle(Theme.dim)
            }
            GeometryReader { g in
                ZStack(alignment: .leading) {
                    Capsule().fill(Theme.border)
                    Capsule()
                        .fill(LinearGradient(colors: [Theme.accent, Theme.accent, Theme.yellow, Theme.red],
                                             startPoint: .leading, endPoint: .trailing))
                        .frame(width: g.size.width * f)
                        .animation(.easeOut(duration: 0.1), value: f)
                }
            }
            .frame(height: 14)
        }
    }
}
