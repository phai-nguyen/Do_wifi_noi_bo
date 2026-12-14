import SwiftUI
import UIKit
import Darwin

private let port: UInt16 = 49321
private final class CancelToken {
    let pointer: OpaquePointer
    init?() { guard let p = ll_cancel_new() else { return nil }; pointer = p }
    func cancel() { ll_cancel_set(pointer) }
    deinit { ll_cancel_free(pointer) }
}

private func addresses() -> [String] {
    var first: UnsafeMutablePointer<ifaddrs>?
    guard getifaddrs(&first) == 0, let head = first else { return [] }
    defer { freeifaddrs(first) }
    var result: [String] = []
    var node: UnsafeMutablePointer<ifaddrs>? = head
    while let p = node {
        let a = p.pointee; node = a.ifa_next
        guard let sa = a.ifa_addr, sa.pointee.sa_family == UInt8(AF_INET) else { continue }
        let name = String(cString: a.ifa_name)
        guard name.hasPrefix("en") || name.hasPrefix("bridge") || name.hasPrefix("ap") else { continue }
        var buffer = [CChar](repeating: 0, count: Int(NI_MAXHOST))
        if getnameinfo(sa, socklen_t(sa.pointee.sa_len), &buffer, socklen_t(buffer.count), nil, 0, NI_NUMERICHOST) == 0 {
            result.append("\(String(cString: buffer)) (\(name))")
        }
    }
    return result
}

struct Flow: Codable {
    let bytes: UInt64
    let seconds, mbps, minimumMbps, maxGapMs: Double
    let fullSeconds: UInt32
    init(_ f: ll_flow) { bytes = f.bytes; seconds = f.seconds; mbps = f.mbps; minimumMbps = f.min_full_second_mbps; maxGapMs = f.max_gap_ms; fullSeconds = f.full_seconds }
}
struct Measurement: Codable {
    let date: Date
    let localDevice: String
    let systemVersion: String
    let role: String
    let requestedSeconds: Int?
    let peer: String?
    let upload, download: Flow
    let rttMinMs, rttAvgMs, rttP95Ms, rttMaxMs, jitterMs: Double?
    init(_ r: ll_result, server: Bool, seconds: Int?, peer: String?) {
        date = Date(); localDevice = Self.hardware(); systemVersion = UIDevice.current.systemVersion
        role = server ? "server" : "client"; requestedSeconds = seconds; self.peer = peer
        upload = Flow(r.upload); download = Flow(r.download)
        rttMinMs = server ? nil : r.rtt_min_ms; rttAvgMs = server ? nil : r.rtt_avg_ms
        rttP95Ms = server ? nil : r.rtt_p95_ms; rttMaxMs = server ? nil : r.rtt_max_ms; jitterMs = server ? nil : r.jitter_ms
    }
    static func hardware() -> String {
        var size = 0
        sysctlbyname("hw.machine", nil, &size, nil, 0)
        guard size > 0 else { return "iPhone" }
        var b = [CChar](repeating: 0, count: size)
        sysctlbyname("hw.machine", &b, &size, nil, 0)
        return String(cString: b)
    }
    var budget: Double? { upload.fullSeconds > 0 && download.fullSeconds > 0 ? download.minimumMbps * 0.5 : nil }
}

@MainActor final class LinkModel: ObservableObject {
    @Published var running = false
    @Published var status = "Sẵn sàng"
    @Published var ips = addresses()
    @Published var pin = String(format: "%06d", Int.random(in: 0...999999))
    @Published var result: Measurement?
    @Published var history: [Measurement] = []
    @Published var shareURL: URL?
    private var token: CancelToken?
    private let queue = DispatchQueue(label: "wifi.link.worker", qos: .userInitiated)
    private var historyURL: URL { FileManager.default.urls(for: .documentDirectory, in: .userDomainMask)[0].appendingPathComponent("wifi-link-history.json") }
    init() { if let data = try? Data(contentsOf: historyURL), let saved = try? JSONDecoder().decode([Measurement].self, from: data) { history = saved } }
    func refresh() { ips = addresses() }
    func stop() { token?.cancel(); status = "Đang dừng…" }
    private func begin() -> CancelToken? {
        guard !running, let t = CancelToken() else { return nil }; token = t; running = true; result = nil; return t
    }
    private func finish(_ t: CancelToken, raw: ll_result?, server: Bool, seconds: Int?, peer: String?, message: String) {
        guard token === t else { return }
        token = nil; running = false; status = message
        if let raw = raw {
            let m = Measurement(raw, server: server, seconds: seconds, peer: peer); result = m; history.append(m)
            if history.count > 100 { history.removeFirst(history.count - 100) }
            do { try JSONEncoder().encode(history).write(to: historyURL, options: .atomic) } catch { status += " • Không lưu được lịch sử" }
        }
    }
    func startServer() {
        guard let t = begin() else { return }; refresh()
        pin = String(format: "%06d", Int.random(in: 0...999999)); let code = UInt32(pin)!
        status = "Đang mở máy chủ…"
        queue.async { [weak self] in
            var err = [CChar](repeating: 0, count: 256); var r = ll_result()
            let fd = ll_listener(port, &err, err.count)
            if fd < 0 { let msg = String(cString: err); DispatchQueue.main.async { self?.finish(t, raw: nil, server: true, seconds: nil, peer: nil, message: msg) }; return }
            DispatchQueue.main.async { if self?.status != "Đang dừng…" { self?.status = "Đang chờ kết nối / đo hai chiều" } }
            var outcome: Int32 = -1
            while outcome == -1 {
                outcome = ll_serve_once(fd, code, t.pointer, &r, &err, err.count)
                if outcome == -1 { let msg = String(cString: err); DispatchQueue.main.async { if self?.status != "Đang dừng…" { self?.status = "Phiên lỗi: \(msg). Chờ kết nối lại…" } } }
            }
            ll_close(fd)
            let raw = outcome == 1 ? r : nil
            let finalMessage = outcome == 1 ? "Đo hoàn tất" : (outcome == 0 ? "Đã dừng" : String(cString: err))
            DispatchQueue.main.async { self?.finish(t, raw: raw, server: true, seconds: nil, peer: nil, message: finalMessage) }
        }
    }
    func startClient(host: String, enteredPIN: String, seconds: Int) {
        let h = host.trimmingCharacters(in: .whitespacesAndNewlines)
        guard enteredPIN.count == 6, let p = UInt32(enteredPIN), p <= 999999, !h.isEmpty else { status = "Nhập IP và PIN 6 chữ số"; return }
        guard let t = begin() else { return }; status = "Đang đo RTT và hai chiều, khoảng \(seconds * 2) giây…"
        queue.async { [weak self] in
            var err = [CChar](repeating: 0, count: 256); var r = ll_result()
            let code = h.withCString { ll_client($0, port, p, UInt32(seconds), t.pointer, &r, &err, err.count) }
            let msg = code == 0 ? "Đo hoàn tất" : String(cString: err); let raw = code == 0 ? r : nil
            DispatchQueue.main.async { self?.finish(t, raw: raw, server: false, seconds: seconds, peer: h, message: msg) }
        }
    }
    func export() {
        guard !history.isEmpty else { return }
        do {
            let enc = JSONEncoder(); enc.outputFormatting = [.prettyPrinted, .sortedKeys]; enc.dateEncodingStrategy = .iso8601
            let url = FileManager.default.temporaryDirectory.appendingPathComponent("WiFiLinkLab-\(Int(Date().timeIntervalSince1970)).json")
            try enc.encode(history).write(to: url, options: .atomic); shareURL = url
        } catch { status = "Không xuất được log: \(error.localizedDescription)" }
    }
}

struct ShareSheet: UIViewControllerRepresentable {
    let url: URL
    func makeUIViewController(context: Context) -> UIActivityViewController { UIActivityViewController(activityItems: [url], applicationActivities: nil) }
    func updateUIViewController(_ uiViewController: UIActivityViewController, context: Context) {}
}
struct ContentView: View {
    @StateObject private var model = LinkModel()
    @Environment(\.scenePhase) private var scenePhase
    @State private var server = false
    @State private var host = ""
    @State private var code = ""
    @State private var duration = 10
    var body: some View {
        NavigationView {
            Form {
                Section(header: Text("Thiết bị")) {
                    Text("\(Measurement.hardware()) • iOS \(UIDevice.current.systemVersion)")
                    Picker("Vai trò", selection: $server) { Text("Máy đo").tag(false); Text("Máy chủ").tag(true) }.pickerStyle(.segmented).disabled(model.running)
                    Text("Kết nối hai máy vào cùng Wi-Fi. Không cần Internet.").font(.footnote).foregroundColor(.secondary)
                }
                Section(header: Text("Kết nối")) {
                    if server {
                        ForEach(model.ips, id: \.self) { Text($0).textSelection(.enabled) }
                        if model.ips.isEmpty { Text("Chưa thấy địa chỉ Wi-Fi. Kiểm tra mạng.") }
                        Button("Làm mới địa chỉ IP") { model.refresh() }
                        HStack { Text("PIN phiên"); Spacer(); Text(model.pin).font(.system(.title2, design: .monospaced)).textSelection(.enabled) }
                        Text("Cổng TCP \(port)").foregroundColor(.secondary)
                    } else {
                        TextField("IP máy chủ, ví dụ 192.168.1.20", text: $host).keyboardType(.decimalPad).autocapitalization(.none).disableAutocorrection(true).disabled(model.running)
                        TextField("PIN 6 chữ số", text: $code).keyboardType(.numberPad).disabled(model.running)
                        Picker("Thời gian mỗi chiều", selection: $duration) { Text("5 s").tag(5); Text("10 s").tag(10); Text("20 s").tag(20) }.pickerStyle(.segmented).disabled(model.running)
                    }
                    if model.running { Button("Dừng", role: .destructive) { model.stop() } }
                    else { Button(server ? "Bật máy chủ" : "Bắt đầu đo") { if server { model.startServer() } else { model.startClient(host: host, enteredPIN: code, seconds: duration) } } }
                    HStack { if model.running { ProgressView() }; Text(model.status).font(.footnote).fixedSize(horizontal: false, vertical: true) }
                }
                if let m = model.result {
                    Section(header: Text("Kết quả TCP")) {
                        flow("Máy chủ → Máy đo", m.download)
                        flow("Máy đo → Máy chủ", m.upload)
                    }
                    if let avg = m.rttAvgMs, let p95 = m.rttP95Ms, let jitter = m.jitterMs, let low = m.rttMinMs, let high = m.rttMaxMs {
                        Section(header: Text("Độ trễ TCP (20 lần khi chưa tải)")) {
                            metric("RTT trung bình", avg, "ms"); metric("RTT thấp nhất", low, "ms"); metric("RTT p95", p95, "ms"); metric("RTT cao nhất", high, "ms"); metric("Dao động RTT", jitter, "ms")
                        }
                    }
                    if let budget = m.budget {
                        Section(header: Text("Tham khảo bitrate video")) {
                            metric("Ngân sách dự phòng 50%", budget, "Mbps")
                            ForEach([5,10,20], id: \.self) { rate in HStack { Text("\(rate) Mbps"); Spacer(); Text(budget >= Double(rate) ? "Có thể thử" : "Chưa đủ dự phòng").foregroundColor(budget >= Double(rate) ? .green : .secondary) } }
                            Text("Ước lượng theo giây trọn vẹn chậm nhất của chiều máy chủ → máy đo; chưa đo encoder hay decoder.").font(.footnote).foregroundColor(.secondary)
                        }
                    }
                }
                Section(header: Text("Nhật ký")) {
                    Text("Đã lưu \(model.history.count) phiên thành công")
                    Button("Xuất log JSON") { model.export() }.disabled(model.history.isEmpty)
                }
                Section { Text("Giữ cả hai ứng dụng ở foreground và màn hình sáng. Bản này đo TCP qua IPv4 nội bộ, không phải tốc độ PHY Wi-Fi, không đo mất gói UDP.").font(.footnote).foregroundColor(.secondary) }
            }.navigationTitle("WiFi Link Lab")
        }.navigationViewStyle(.stack)
        .onChange(of: model.running) { running in UIApplication.shared.isIdleTimerDisabled = running }
        .onChange(of: scenePhase) { phase in if phase == .background && model.running { model.stop() }; if phase == .active { model.refresh() } }
        .sheet(isPresented: Binding(get: { model.shareURL != nil }, set: { if !$0 { model.shareURL = nil } })) { if let url = model.shareURL { ShareSheet(url: url) } }
    }
    func metric(_ title: String, _ number: Double, _ unit: String) -> some View { HStack { Text(title); Spacer(); Text(String(format: "%.2f %@", number, unit)).monospacedDigit() } }
    func flow(_ title: String, _ f: Flow) -> some View {
        VStack(alignment: .leading, spacing: 6) {
            Text(title).font(.headline)
            Text(String(format: "%.1f Mbps", f.mbps)).font(.system(.largeTitle, design: .rounded)).bold()
            metric("Tốc độ trung bình", f.mbps / 8, "MB/s")
            metric("Giây trọn vẹn thấp nhất", f.minimumMbps, "Mbps")
            metric("Khoảng ngừng nhận khối lớn nhất", f.maxGapMs, "ms")
            Text(String(format: "%.1f MB • %.2f s • %u giây trọn vẹn", Double(f.bytes)/1e6, f.seconds, f.fullSeconds)).font(.footnote).foregroundColor(.secondary)
        }.padding(.vertical, 4)
    }
}
@main struct WiFiLinkLabApp: App { var body: some Scene { WindowGroup { ContentView() } } }
