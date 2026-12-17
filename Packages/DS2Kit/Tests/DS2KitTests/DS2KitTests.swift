import XCTest
@testable import DS2Kit

final class DS2FrameTests: XCTestCase {
    func testMS42LiveRequestMatchesMslive() {
        // mslive sent 12 05 0B 03 plus the XOR checksum.
        XCTAssertEqual(ECUProfile.ms42.liveFrame.bytes, [0x12, 0x05, 0x0B, 0x03, 0x1F])
    }

    func testValidation() throws {
        XCTAssertNoThrow(try DS2Frame(validating: [0x12, 0x05, 0x0B, 0x03, 0x1F]))
        XCTAssertThrowsError(try DS2Frame(validating: [0x12, 0x05, 0x0B, 0x03, 0x00]))
        XCTAssertThrowsError(try DS2Frame(validating: [0x12, 0x06, 0x0B, 0x03, 0x1F]))
    }

    func testHexRoundTrip() {
        XCTAssertEqual(DS2Frame(hex: "12050B031F")?.bytes, [0x12, 0x05, 0x0B, 0x03, 0x1F])
        XCTAssertEqual(DS2Frame(hex: "12 05 0B 03 1F")?.hex, "12 05 0B 03 1F")
    }

    func testFaultParsing() {
        // 2 entries of 3 bytes each
        let f = DS2Frame.request(address: 0x12, data: [0xA0, 0x02, 0x21, 0x01, 0x02, 0x45, 0x03, 0x04])
        let m = FaultMemory(response: f)
        XCTAssertEqual(m.count, 2)
        XCTAssertEqual(m.entries.map(\.code), [0x21, 0x45])
        XCTAssertEqual(FaultMemory(response: .request(address: 0x12, data: [0xA0, 0x00])).entries, [])
    }
}

final class BridgeTests: XCTestCase {
    func testEncodeTransact() {
        let m = BridgeMessage.transact(timeoutMs: 300, frame: ECUProfile.ms42.liveFrame)
        XCTAssertEqual(m.encoded(), [0x03, 0x00, 0x07, 0x01, 0x2C, 0x12, 0x05, 0x0B, 0x03, 0x1F])
    }

    func testReassemblesFragments() {
        let frame = DS2Frame.request(address: 0x12, data: [0xA0] + Array(repeating: 0x55, count: 34))
        let wire = BridgeMessage.streamed(bridgeMillis: 1234, frame: frame).encoded()
            + BridgeMessage.error(.headerTimeout).encoded()
        var r = BridgeReassembler()
        var got: [BridgeMessage] = []
        for chunk in stride(from: 0, to: wire.count, by: 7) {
            got += r.feed(Array(wire[chunk..<min(wire.count, chunk + 7)]))
        }
        XCTAssertEqual(got, [.streamed(bridgeMillis: 1234, frame: frame), .error(.headerTimeout)])
    }

    func testPong() {
        var r = BridgeReassembler()
        XCTAssertEqual(r.feed([0x81, 0x00, 0x04, 1, 0, 0x31, 0x38]), [.pong(firmware: "1.0", vbattMillivolts: 12600)])
        XCTAssertEqual(r.feed([0x81, 0x00, 0x05, 1, 1, 0x31, 0x38, 0x01]),
                       [.pong(firmware: "1.1", vbattMillivolts: 12600, adapter: .ftdi)])
        XCTAssertEqual(r.feed([0x81, 0x00, 0x05, 1, 1, 0x31, 0x38, 0xFE]),
                       [.pong(firmware: "1.1", vbattMillivolts: 12600, adapter: .noCable)])
        XCTAssertEqual(r.feed([0xEE, 0x00, 0x01, 0x09]), [.error(.noAdapter)])
    }

    func testGauge() {
        XCTAssertEqual(BridgeMessage.gauge(screen: .digital, demo: true).encoded(), [0x06, 0x00, 0x02, 1, 1])
        XCTAssertEqual(BridgeMessage.gauge(screen: .classic, demo: false).encoded(), [0x06, 0x00, 0x02, 0, 0])
        var r = BridgeReassembler()
        XCTAssertEqual(r.feed([0x86, 0x00, 0x02, 1, 0]), [.gaugeSet(screen: .digital, demo: false)])
    }
}

final class MS42Tests: XCTestCase {
    func sample() throws -> LogFile {
        let url = try XCTUnwrap(Bundle.module.url(forResource: "ms42_sample", withExtension: "csv"))
        return try LogFile(name: "sample", csv: String(contentsOf: url, encoding: .utf8))
    }

    func testDecodeMatchesMsliveColumns() throws {
        let csv = try String(contentsOf: XCTUnwrap(Bundle.module.url(forResource: "ms42_sample", withExtension: "csv")), encoding: .utf8)
        let lines = csv.split(separator: "\n")
        let header = lines[0].split(separator: ",").map(String.init)
        let log = try sample()
        XCTAssertGreaterThan(log.rows.count, 300)
        // Every row: our profile agrees with what mslive computed at the time.
        for (line, row) in zip(lines.dropFirst(), log.rows) {
            let f = line.split(separator: ",", omittingEmptySubsequences: false).map(String.init)
            func col(_ n: String) -> Double { Double(f[header.firstIndex(of: n)!])! }
            let v = ECUProfile.ms42.decode(row.frame)
            XCTAssertEqual(v["rpm"]!, col("rpm"), accuracy: 0.5)
            XCTAssertEqual(v["coolant"]!, col("coolant_c"), accuracy: 0.01)
            XCTAssertEqual(v["oil"]!, col("oil_c"), accuracy: 0.01)
            XCTAssertEqual(v["iat"]!, col("iat_c"), accuracy: 0.01)
            XCTAssertEqual(v["maf"]!, col("maf_kgph"), accuracy: 0.01)
            XCTAssertEqual(v["vbatt"]!, col("vbatt_v"), accuracy: 0.01)
            XCTAssertEqual(v["load"]!, col("load_pct"), accuracy: 0.01)
        }
    }

    func testLevels() {
        let c = ECUProfile.ms42.channel("coolant")!
        XCTAssertEqual(c.level(100), .normal)
        XCTAssertEqual(c.level(106), .warn)
        XCTAssertEqual(c.level(111), .red)
        let b = ECUProfile.ms42.channel("vbatt")!
        XCTAssertEqual(b.level(11.3), .red)
        XCTAssertEqual(b.level(13.8), .normal)
    }

    func testWriterRoundTrip() throws {
        let url = FileManager.default.temporaryDirectory.appendingPathComponent("mslink-test-\(UUID()).csv")
        defer { try? FileManager.default.removeItem(at: url) }
        let w = try LogWriter(url: url, profile: .ms42)
        for r in try sample().rows.prefix(10) { w.append(TimedFrame(time: r.time, frame: r.frame)) }
        w.close()
        let back = try LogFile(name: "back", csv: String(contentsOf: url, encoding: .utf8))
        XCTAssertEqual(back.rows.count, 10)
        XCTAssertEqual(back.rows[3].frame, try sample().rows[3].frame)
    }

    func testProfileJSONRoundTrip() throws {
        XCTAssertEqual(try ECUProfile.load(json: ECUProfile.ms42.json()), .ms42)
    }
}

final class DynoTests: XCTestCase {
    func testConstantAccelerationGivesMAV() throws {
        var p = DynoParams()
        p.cdA = 0; p.rollingCoeff = 0; p.drivetrainLoss = 0
        let mpr = p.tyreCircumferenceM / (p.gearRatio * p.finalDrive)
        // a = 2 m/s², from 14 m/s, sampled at 10 Hz for 10 s (~1430 -> 3480 rpm)
        let s: [(t: Double, v: Double)] = (0...100).map { i in
            let t = Double(i) / 10
            return (t, (14 + 2 * t) / mpr * 60)
        }
        let r = try XCTUnwrap(Dyno.run(s, params: p))
        for pt in r.points {
            let v = pt.rpm / 60 * mpr
            XCTAssertEqual(pt.wheelKW, p.massKg * 2 * v / 1000, accuracy: p.massKg * 2 * v / 1000 * 0.05)
        }
    }

    func testNoPullInIdleLog() throws {
        let url = try XCTUnwrap(Bundle.module.url(forResource: "ms42_sample", withExtension: "csv"))
        let log = try LogFile(name: "s", csv: String(contentsOf: url, encoding: .utf8))
        XCTAssertNil(Dyno.run(log.series(.ms42, channel: "rpm"), params: DynoParams()))
    }

    // Real MS42 ident reply from the car (bmw_esp/ms42-kline-handoff.md).
    func testIdentFromRealMS42() throws {
        let hex = "12 2e a0 37 35 30 30 32 35 35 31 35 30 30 43 30 36 30 31 33 39 38 30 30 30 30 31 31 35 38 35 32 45 33 30 30 00 38 31 32 32 30 32 39 39 a9"
        let f = try DS2Frame(validating: XCTUnwrap(DS2Frame(hex: hex)).bytes)
        let id = try XCTUnwrap(DMEIdent(f))
        XCTAssertEqual(id.partNumber, "7500255")
        XCTAssertEqual(id.family, .ms42)
        XCTAssertEqual(id.suggestedProfile?.id, "ms42")
        XCTAssertTrue(id.text.hasPrefix("75002551500C"))
        XCTAssertNil(DMEIdent(DS2Frame(unchecked: [0x12, 0x04, 0xA2, 0xB4])))
    }

    // Engine-running frame from the same notes: 13.7 V on MS42 at byte 23.
    func testRealFrameBattery() throws {
        let f = try DS2Frame(validating: XCTUnwrap(DS2Frame(hex:
            "12 26 a0 04 36 00 00 00 00 a3 68 70 62 4e e4 05 13 fe 3c 91 4e 8f 53 89 80 00 80 00 e9 80 00 00 26 b5 06 07 00 70")).bytes)
        XCTAssertEqual(try XCTUnwrap(ECUProfile.ms42.decode(f)["vbatt"]), 13.7, accuracy: 0.001)
        XCTAssertEqual(try XCTUnwrap(ECUProfile.ms42.decode(f)["rpm"]), 1078)
    }
}
