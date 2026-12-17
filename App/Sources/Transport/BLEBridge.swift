import CoreBluetooth
import DS2Kit
import Foundation

/// The MSLink ESP32 bridge over Bluetooth LE. It implements `DS2Link`, so the
/// rest of the app does not care whether data comes from a car or a log.
@MainActor
final class BLEBridge: NSObject, ObservableObject, DS2Link {
    static let serviceUUID = CBUUID(string: "6B1E0001-6D73-4C6E-8B4B-4D534C494E4B")
    static let rxUUID = CBUUID(string: "6B1E0002-6D73-4C6E-8B4B-4D534C494E4B")
    static let txUUID = CBUUID(string: "6B1E0003-6D73-4C6E-8B4B-4D534C494E4B")

    enum State: Equatable {
        case poweredOff, unauthorized, idle, scanning, connecting(String), ready(String), failed(String)

        var label: String {
            switch self {
            case .poweredOff: "Bluetooth is off"
            case .unauthorized: "Bluetooth not allowed"
            case .idle: "Not connected"
            case .scanning: "Searching…"
            case .connecting(let n): "Connecting to \(n)…"
            case .ready(let n): n
            case .failed(let m): m
            }
        }
    }

    struct Found: Identifiable {
        let id: UUID
        let name: String
        var rssi: Int
        let peripheral: CBPeripheral
    }

    @Published private(set) var state: State = .idle
    @Published private(set) var found: [Found] = []
    @Published private(set) var firmware: String?
    @Published private(set) var bridgeVolts: Double?
    @Published private(set) var adapter: BridgeMessage.Adapter?

    var displayName: String { firmware.map { "MSLink bridge · fw \($0)" } ?? "MSLink bridge" }
    var isReady: Bool { if case .ready = state { true } else { false } }

    private var central: CBCentralManager!
    private var proxy: CBProxy!
    private var peripheral: CBPeripheral?
    private var rx: CBCharacteristic?
    private var reassembler = BridgeReassembler()

    private var pending: CheckedContinuation<BridgeMessage, Error>?
    private var pendingTimer: Task<Void, Never>?
    private var streamContinuation: AsyncStream<Result<TimedFrame, Error>>.Continuation?
    private var setupContinuation: CheckedContinuation<Void, Error>?

    var baud: UInt32 = 9600
    @Published var echo = true

    override init() {
        super.init()
        proxy = CBProxy(owner: self)
        central = CBCentralManager(delegate: proxy, queue: .main)
    }

    // MARK: scanning and connecting

    func startScan() {
        guard central.state == .poweredOn else { return }
        found.removeAll()
        state = .scanning
        central.scanForPeripherals(withServices: [Self.serviceUUID],
                                   options: [CBCentralManagerScanOptionAllowDuplicatesKey: false])
    }

    func stopScan() {
        central.stopScan()
        if state == .scanning { state = .idle }
    }

    /// Connects, finds the characteristics, sets the K-line up and pings.
    func connect(_ f: Found) async throws {
        central.stopScan()
        disconnect()
        state = .connecting(f.name)
        peripheral = f.peripheral
        f.peripheral.delegate = proxy
        UserDefaults.standard.set(f.id.uuidString, forKey: "lastBridge")
        try await withCheckedThrowingContinuation { (c: CheckedContinuation<Void, Error>) in
            setupContinuation = c
            central.connect(f.peripheral)
        }
        _ = try await request(.config(baud: baud, parity: .even, echo: echo), timeout: 2)
        if case let .pong(fw, mv, a) = try await request(.ping, timeout: 2) {
            firmware = fw
            bridgeVolts = Double(mv) / 1000
            adapter = a
        }
        state = .ready(f.name)
    }

    /// Reconnects to the last bridge without scanning, if iOS still knows it.
    func reconnectLast() async {
        guard central.state == .poweredOn,
              let s = UserDefaults.standard.string(forKey: "lastBridge"), let id = UUID(uuidString: s),
              let p = central.retrievePeripherals(withIdentifiers: [id]).first else { return }
        try? await connect(Found(id: id, name: p.name ?? "MSLink", rssi: 0, peripheral: p))
    }

    func disconnect() {
        if let p = peripheral { central.cancelPeripheralConnection(p) }
        teardown(error: LinkError.notConnected)
        state = .idle
    }

    func refreshBattery() async {
        guard isReady, streamContinuation == nil else { return }
        if case let .pong(_, mv, a) = try? await request(.ping, timeout: 1) {
            bridgeVolts = Double(mv) / 1000
            adapter = a
        }
    }

    /// Picks the round gauge's screen and demo; the bridge passes it on over ESP-NOW.
    /// Needs bridge firmware 1.4 or later (older ones answer "bad request").
    func setGauge(_ screen: BridgeMessage.GaugeScreen, demo: Bool = false) async throws {
        switch try await request(.gauge(screen: screen, demo: demo), timeout: 1.5) {
        case .gaugeSet: return
        case .error(let e): throw e
        default: throw LinkError.unsupported("Unexpected reply from bridge")
        }
    }

    // MARK: DS2Link

    func transact(_ request: DS2Frame, timeout: TimeInterval) async throws -> DS2Frame {
        let ms = UInt16(min(5000, max(50, timeout * 1000)))
        let reply = try await self.request(.transact(timeoutMs: ms, frame: request), timeout: timeout + 1.5)
        switch reply {
        case .response(let f):
            let frame = try DS2Frame(validating: f.bytes)
            if frame.status != .ok { throw LinkError.status(frame.status) }
            return frame
        case .error(let e): throw e
        default: throw LinkError.unsupported("Unexpected reply from bridge")
        }
    }

    func stream(_ request: DS2Frame, interval: TimeInterval) -> AsyncStream<Result<TimedFrame, Error>> {
        AsyncStream { cont in
            self.streamContinuation?.finish()
            self.streamContinuation = cont
            let ms = UInt16(max(0, min(5000, interval * 1000)))
            self.send(.stream(intervalMs: ms, timeoutMs: 400, frame: request))
            cont.onTermination = { _ in
                Task { @MainActor in self.endStream() }
            }
        }
    }

    func stopStream() async { endStream() }

    private func endStream() {
        guard streamContinuation != nil else { return }
        streamContinuation?.finish()
        streamContinuation = nil
        if isReady { send(.stop) }
    }

    // MARK: request plumbing

    private func request(_ m: BridgeMessage, timeout: TimeInterval) async throws -> BridgeMessage {
        guard peripheral != nil, rx != nil else { throw LinkError.notConnected }
        guard pending == nil else { throw BridgeError.busy }
        return try await withCheckedThrowingContinuation { c in
            pending = c
            pendingTimer = Task { [weak self] in
                try? await Task.sleep(nanoseconds: UInt64(timeout * 1_000_000_000))
                guard !Task.isCancelled else { return }
                self?.resolve(.failure(LinkError.timeout))
            }
            send(m)
        }
    }

    private func resolve(_ r: Result<BridgeMessage, Error>) {
        pendingTimer?.cancel()
        pendingTimer = nil
        let c = pending
        pending = nil
        c?.resume(with: r)
    }

    private func send(_ m: BridgeMessage) {
        guard let p = peripheral, let rx else { return }
        let bytes = m.encoded()
        let max = p.maximumWriteValueLength(for: .withResponse)
        var i = 0
        while i < bytes.count {
            let n = min(max, bytes.count - i)
            p.writeValue(Data(bytes[i..<(i + n)]), for: rx, type: .withResponse)
            i += n
        }
    }

    private func teardown(error: Error) {
        resolve(.failure(error))
        streamContinuation?.yield(.failure(error))
        streamContinuation?.finish()
        streamContinuation = nil
        setupContinuation?.resume(throwing: error)
        setupContinuation = nil
        peripheral = nil
        rx = nil
        reassembler.reset()
        firmware = nil
        bridgeVolts = nil
        adapter = nil
    }

    // MARK: CoreBluetooth events (forwarded by CBProxy on the main queue)

    fileprivate func didUpdateState(_ s: CBManagerState) {
        switch s {
        case .poweredOn:
            state = .idle
            Task { await reconnectLast() }
        case .unauthorized: state = .unauthorized
        default:
            teardown(error: LinkError.notConnected)
            state = .poweredOff
        }
    }

    fileprivate func didDiscover(_ p: CBPeripheral, rssi: Int, name: String?) {
        let n = name ?? p.name ?? "MSLink"
        if let i = found.firstIndex(where: { $0.id == p.identifier }) {
            found[i].rssi = rssi
        } else {
            found.append(Found(id: p.identifier, name: n, rssi: rssi, peripheral: p))
        }
    }

    fileprivate func didConnect(_ p: CBPeripheral) {
        p.discoverServices([Self.serviceUUID])
    }

    fileprivate func didFailOrDisconnect(_ p: CBPeripheral, error: Error?) {
        guard p.identifier == peripheral?.identifier else { return }
        let msg = error?.localizedDescription ?? "Bridge disconnected"
        teardown(error: LinkError.unsupported(msg))
        state = .failed(msg)
    }

    fileprivate func didDiscoverServices(_ p: CBPeripheral) {
        guard let s = p.services?.first(where: { $0.uuid == Self.serviceUUID }) else {
            return failSetup("This device is not an MSLink bridge")
        }
        p.discoverCharacteristics([Self.rxUUID, Self.txUUID], for: s)
    }

    fileprivate func didDiscoverCharacteristics(_ p: CBPeripheral, service: CBService) {
        let chars = service.characteristics ?? []
        guard let rx = chars.first(where: { $0.uuid == Self.rxUUID }),
              let tx = chars.first(where: { $0.uuid == Self.txUUID }) else {
            return failSetup("Bridge firmware is missing its characteristics")
        }
        self.rx = rx
        p.setNotifyValue(true, for: tx)
    }

    fileprivate func didUpdateNotify(_ c: CBCharacteristic, error: Error?) {
        guard c.uuid == Self.txUUID else { return }
        if let error { return failSetup(error.localizedDescription) }
        setupContinuation?.resume()
        setupContinuation = nil
    }

    fileprivate func didReceive(_ data: Data) {
        for m in reassembler.feed([UInt8](data)) {
            switch m {
            case let .streamed(_, frame):
                let r: Result<TimedFrame, Error> = Result {
                    TimedFrame(time: Date().timeIntervalSince1970, frame: try DS2Frame(validating: frame.bytes))
                }
                streamContinuation?.yield(r)
            case .error(let e) where streamContinuation != nil && pending == nil:
                streamContinuation?.yield(.failure(e))
            case .stopped:  // reply to the fire-and-forget STOP
                break
            default:
                resolve(.success(m))
            }
        }
    }

    private func failSetup(_ msg: String) {
        if let p = peripheral { central.cancelPeripheralConnection(p) }
        teardown(error: LinkError.unsupported(msg))
        state = .failed(msg)
    }
}

/// CoreBluetooth delegates are nonisolated; this forwards them to the main actor.
/// The manager runs on the main queue, so `assumeIsolated` holds.
private final class CBProxy: NSObject, CBCentralManagerDelegate, CBPeripheralDelegate {
    weak var owner: BLEBridge?
    init(owner: BLEBridge) { self.owner = owner }

    func centralManagerDidUpdateState(_ central: CBCentralManager) {
        let s = central.state
        MainActor.assumeIsolated { owner?.didUpdateState(s) }
    }

    func centralManager(_ central: CBCentralManager, didDiscover peripheral: CBPeripheral,
                        advertisementData: [String: Any], rssi RSSI: NSNumber) {
        let name = advertisementData[CBAdvertisementDataLocalNameKey] as? String
        let rssi = RSSI.intValue
        MainActor.assumeIsolated { owner?.didDiscover(peripheral, rssi: rssi, name: name) }
    }

    func centralManager(_ central: CBCentralManager, didConnect peripheral: CBPeripheral) {
        MainActor.assumeIsolated { owner?.didConnect(peripheral) }
    }

    func centralManager(_ central: CBCentralManager, didFailToConnect peripheral: CBPeripheral, error: Error?) {
        MainActor.assumeIsolated { owner?.didFailOrDisconnect(peripheral, error: error) }
    }

    func centralManager(_ central: CBCentralManager, didDisconnectPeripheral peripheral: CBPeripheral, error: Error?) {
        MainActor.assumeIsolated { owner?.didFailOrDisconnect(peripheral, error: error) }
    }

    func peripheral(_ peripheral: CBPeripheral, didDiscoverServices error: Error?) {
        MainActor.assumeIsolated { owner?.didDiscoverServices(peripheral) }
    }

    func peripheral(_ peripheral: CBPeripheral, didDiscoverCharacteristicsFor service: CBService, error: Error?) {
        MainActor.assumeIsolated { owner?.didDiscoverCharacteristics(peripheral, service: service) }
    }

    func peripheral(_ peripheral: CBPeripheral, didUpdateNotificationStateFor characteristic: CBCharacteristic, error: Error?) {
        MainActor.assumeIsolated { owner?.didUpdateNotify(characteristic, error: error) }
    }

    func peripheral(_ peripheral: CBPeripheral, didUpdateValueFor characteristic: CBCharacteristic, error: Error?) {
        guard let data = characteristic.value else { return }
        MainActor.assumeIsolated { owner?.didReceive(data) }
    }
}
