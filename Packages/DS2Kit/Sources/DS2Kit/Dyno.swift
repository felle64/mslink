import Foundation

/// Estimates power from an RPM log of a full-throttle pull in one gear.
/// Road speed comes from rpm and gearing: v = rpm/60 * tyre / (gear * final).
/// Power at the wheels = (m·a + rolling + aero) · v. It is an estimate: gearing,
/// mass and drag inputs matter, and a slope or wind changes the result.
public struct DynoParams: Codable, Equatable, Sendable {
    public var massKg: Double = 1450        // car + driver
    public var gearRatio: Double = 1.00     // E46 manual 4th
    public var finalDrive: Double = 3.38
    public var tyreCircumferenceM: Double = 1.98   // 225/45R17
    public var cdA: Double = 0.66            // Cd 0.30 x 2.2 m²
    public var rollingCoeff: Double = 0.013
    public var drivetrainLoss: Double = 0.15
    public init() {}
}

public struct DynoPoint: Equatable, Sendable {
    public var rpm: Double
    public var wheelKW: Double
    public var crankKW: Double
    public var crankNm: Double
    public var crankHP: Double { crankKW * 1.341 }
}

public struct DynoResult: Sendable {
    public var points: [DynoPoint]
    public var pullStart: TimeInterval
    public var pullEnd: TimeInterval
    public var peakPower: DynoPoint? { points.max { $0.crankKW < $1.crankKW } }
    public var peakTorque: DynoPoint? { points.max { $0.crankNm < $1.crankNm } }
}

public enum Dyno {
    /// Finds the longest rising-RPM stretch: starts above `minStartRPM`, rises by
    /// `minSpanRPM` and lasts `minDuration` seconds (so free-revving in neutral does not count).
    public static func findPull(_ s: [(t: Double, v: Double)], minSpanRPM: Double = 1500,
                                minStartRPM: Double = 1000, minDuration: Double = 2) -> Range<Int>? {
        guard s.count > 5 else { return nil }
        var best: Range<Int>?
        var start = 0
        var peak = s[0].v
        for i in 1..<s.count {
            peak = max(peak, s[i].v)
            // Allow small dips from noise; a big drop ends the pull (a gear change or lift).
            if s[i].v < peak - 150 || i == s.count - 1 {
                let end = s[i].v < peak - 150 ? i : i + 1
                // Skip engine start / idle: the pull begins once above minStartRPM,
                // and ends at its highest RPM.
                if let from = s[start..<end].firstIndex(where: { $0.v >= minStartRPM }),
                   let top = s[from..<end].indices.max(by: { s[$0].v < s[$1].v }),
                   s[top].v - s[from].v >= minSpanRPM,
                   s[top].t - s[from].t >= minDuration,
                   top + 1 - from > (best?.count ?? 0) {
                    best = from..<(top + 1)
                }
                start = i
                peak = s[i].v
            }
        }
        return best
    }

    public static func run(_ rpmSeries: [(t: Double, v: Double)], params p: DynoParams,
                           binRPM: Double = 100) -> DynoResult? {
        guard let r = findPull(rpmSeries) else { return nil }
        let pull = Array(rpmSeries[r])
        let metresPerRev = p.tyreCircumferenceM / (p.gearRatio * p.finalDrive)
        let v = pull.map { $0.v / 60 * metresPerRev }
        let t = pull.map(\.t)
        let g = 9.81, rho = 1.2

        // Speed slope from a least-squares fit over a window around each sample.
        let half = 3
        var raw: [(rpm: Double, wheelW: Double)] = []
        for i in pull.indices {
            let lo = max(0, i - half), hi = min(pull.count - 1, i + half)
            guard hi - lo >= 2 else { continue }
            let ts = t[lo...hi], vs = v[lo...hi]
            let n = Double(ts.count)
            let mt = ts.reduce(0, +) / n, mv = vs.reduce(0, +) / n
            var num = 0.0, den = 0.0
            for (tt, vv) in zip(ts, vs) { num += (tt - mt) * (vv - mv); den += (tt - mt) * (tt - mt) }
            guard den > 0 else { continue }
            let a = num / den
            let force = p.massKg * a + p.rollingCoeff * p.massKg * g + 0.5 * rho * p.cdA * v[i] * v[i]
            raw.append((pull[i].v, force * v[i]))
        }

        var bins: [Int: (sum: Double, n: Int)] = [:]
        for s in raw {
            let k = Int((s.rpm / binRPM).rounded())
            bins[k, default: (0, 0)].sum += s.wheelW
            bins[k, default: (0, 0)].n += 1
        }
        let points = bins.keys.sorted().compactMap { k -> DynoPoint? in
            let b = bins[k]!
            let rpm = Double(k) * binRPM
            guard rpm > 0 else { return nil }
            let wheelKW = b.sum / Double(b.n) / 1000
            let crankKW = wheelKW / (1 - p.drivetrainLoss)
            let nm = crankKW * 1000 / (2 * .pi * rpm / 60)
            return DynoPoint(rpm: rpm, wheelKW: wheelKW, crankKW: crankKW, crankNm: nm)
        }
        guard !points.isEmpty else { return nil }
        return DynoResult(points: points, pullStart: t.first!, pullEnd: t.last!)
    }
}
