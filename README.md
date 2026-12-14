# WiFi Link Lab v0.1.0

Ứng dụng đo tốc độ Wi-Fi nội bộ dùng chung trên iPhone 8 Plus (A11, iOS 15.6.1) và iPhone 12 Pro Max (A14, iOS 18.7). Deployment target iOS 15.0. Độc lập với TrollVNC.

## Cách dùng
1. Kết nối hai iPhone vào cùng một Wi-Fi, tắt VPN nếu có, cấp quyền Mạng cục bộ.
2. A11: chọn Máy chủ, Bật máy chủ, xem IP và PIN 6 chữ số.
3. A14: chọn Máy đo, nhập IP và PIN, chọn thời gian 5, 10 hoặc 20 giây mỗi chiều; bắt đầu đo.
4. Giữ hai ứng dụng ở foreground. Máy chủ tự dừng sau phiên thành công.
5. Xuất log JSON hai đầu. Log máy đo có RTT; máy chủ không có RTT. Thử ít nhất ba lần.

## Phép đo
TCP/IPv4 cổng 49321, đo tuần tự hai chiều bằng số byte thực nhận, Mbps và MB/s, tốc độ giây đầy đủ thấp nhất, khoảng ngừng nhận khối, 20 TCP echo RTT trước khi tải. Ngân sách bitrate tham khảo bằng 50% tốc độ giây đầy đủ thấp nhất của chiều máy chủ → máy đo, không phải bảo đảm chất lượng H.264. Không đo PHY, UDP packet loss hay RTT khi chịu tải. Không gửi dữ liệu lên Internet. Chỉ dùng mạng tin cậy; PIN không mã hóa. Không ép route theo giao diện Wi-Fi. Hotspot chưa được xác nhận trên thiết bị thật.

## Build IPA
GitHub Actions: Build unsigned IPA, chạy khi push main hoặc chạy thủ công. Artifact chứa IPA chưa ký, cần ký/cài bằng công cụ sideload phù hợp. Có thể build trên macOS với Xcode và XcodeGen bằng bash build-ipa.sh.

## Kiểm thử
bash Tests/run.sh (Linux loopback). Kiểm tra hai chiều, byte khớp, PIN sai, địa chỉ công cộng bị từ chối, hủy truyền và hủy chờ. Loopback không đại diện cho tốc độ Wi-Fi. Cần build với iOS SDK và kiểm thử thiết bị thật.
