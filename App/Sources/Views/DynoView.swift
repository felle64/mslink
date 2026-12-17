import Charts
import DS2Kit
import SwiftUI

struct DynoView: View {
    @EnvironmentObject var model: AppModel
    @State private var selected: URL?
    @State private var result: DynoResult?
    @State private var message: String?

    var body: some View {
        NavigationStack {
            Form {
                Section {
                    Picker("Log", selection: $selected) {
                        Text("Choose a log").tag(URL?.none)
                        ForEach(model.logs, id: \.self) { Text($0.deletingPathExtension().lastPathComponent).tag(URL?.some($0)) }
                    }
                    Button("Run virtual dyno") { run() }.disabled(selected == nil)
                } footer: {
                    Text("Log one full-throttle pull in a single gear (4th works well) from about 1500 rpm to the limiter, on flat ground. Only somewhere you are allowed to do that.")
                }

                if let message { Section { Text(message).foregroundStyle(Theme.yellow) } }

                if let r = result {
                    Section("Estimated at the crank") {
                        Chart {
                            ForEach(r.points, id: \.rpm) { p in
                                LineMark(x: .value("rpm", p.rpm), y: .value("Power", p.crankHP), series: .value("", "hp"))
                                    .foregroundStyle(by: .value("Curve", "Power (hp)"))
                                    .interpolationMethod(.catmullRom)
                                LineMark(x: .value("rpm", p.rpm), y: .value("Torque", p.crankNm), series: .value("", "Nm"))
                                    .foregroundStyle(by: .value("Curve", "Torque (Nm)"))
                                    .interpolationMethod(.catmullRom)
                            }
                        }
                        .chartForegroundStyleScale(["Power (hp)": Theme.accent, "Torque (Nm)": Theme.yellow])
                        .chartXAxisLabel("rpm")
                        .frame(height: 260)
                        if let p = r.peakPower {
                            LabeledContent("Peak power", value: String(format: "%.0f hp @ %.0f rpm", p.crankHP, p.rpm))
                        }
                        if let t = r.peakTorque {
                            LabeledContent("Peak torque", value: String(format: "%.0f Nm @ %.0f rpm", t.crankNm, t.rpm))
                        }
                        LabeledContent("Pull length", value: String(format: "%.1f s", r.pullEnd - r.pullStart))
                    }
                }

                Section("Car") {
                    number("Mass incl. driver (kg)", $model.dynoParams.massKg, step: 10)
                    number("Gear ratio", $model.dynoParams.gearRatio, step: 0.01)
                    number("Final drive", $model.dynoParams.finalDrive, step: 0.01)
                    number("Tyre circumference (m)", $model.dynoParams.tyreCircumferenceM, step: 0.01)
                    number("Drag area CdA (m²)", $model.dynoParams.cdA, step: 0.01)
                    number("Drivetrain loss", $model.dynoParams.drivetrainLoss, step: 0.01)
                }
            }
            .navigationTitle("Virtual dyno")
            .onChange(of: model.dynoParams) { if result != nil { run() } }
            .onAppear { model.refreshLogs() }
        }
    }

    private func number(_ title: String, _ value: Binding<Double>, step: Double) -> some View {
        LabeledContent(title) {
            TextField(title, value: value, format: .number.precision(.fractionLength(0...3)))
                .keyboardType(.decimalPad)
                .multilineTextAlignment(.trailing)
                .frame(maxWidth: 110)
        }
    }

    private func run() {
        guard let url = selected else { return }
        do {
            let log = try LogFile(name: url.lastPathComponent, csv: String(contentsOf: url, encoding: .utf8))
            let series = log.series(model.profile, channel: "rpm")
            result = Dyno.run(series, params: model.dynoParams)
            message = result == nil ? "No pull found. It needs a steady rise of 1500 rpm or more, starting above 1000 rpm and lasting 2 s or more." : nil
        } catch {
            result = nil
            message = "\(error)"
        }
    }
}
