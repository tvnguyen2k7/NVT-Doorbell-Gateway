# NVT Doorbell Gateway v0.1.0

Firmware nhận chuông không dây cho ESP32 DevKit cổ điển (CH340/USB-C, 30 chân, flash 4 MB). Tách riêng khỏi ESP32 Camera Gateway. TX3 Mini chạy NVT Home Server sẽ xử lý video và phân phối sự kiện cho Smarthome Dashboard. ESP32 chỉ nhận tín hiệu RF và báo sự kiện; không điều khiển cổng, không truyền RF.

## Phần cứng cần xác nhận

- Bộ chuông CACAZI hiện có: cần xem chính xác mã model, tần số và dạng điều chế. Phiên bản này thử nghiệm mẫu xung OOK/ASK cố định có khung lặp lại, không bảo đảm mọi model CACAZI.
- Một module thu RF 433.92 MHz (ví dụ RXB6 nếu đúng tần số, loại tín hiệu). Không phải module phát.
- ESP32 cấp nguồn bằng USB-C. Nối GND module thu với GND ESP32; DATA module thu vào GPIO27 **chỉ khi DATA tương thích logic 3.3 V**. Cấp VCC module theo tài liệu module; nếu DATA 5 V cần chuyển mức phù hợp, không đưa 5 V trực tiếp vào GPIO. Không đấu nối với mạch chuông cắm điện 220 V; giữ nguyên chuông hiện có.
- Dây anten phù hợp module. Tần số/model cụ thể chưa được xác minh trên thiết bị của người dùng.

## Cấu hình lần đầu

1. Nạp firmware theo [FLASH.md](FLASH.md).
2. Kết nối Wi-Fi `NVT-Doorbell-XXXXXX`, mật khẩu ban đầu `NVTsetup2026`. Mở http://192.168.4.1/ .
3. Có thể học chuông ngay cả khi chưa có Wi-Fi gia đình hoặc Home Server. Chọn **Bắt đầu học**, nhấn và thả chuông 3 lần riêng biệt, mỗi lần cách khoảng 2 giây. Mỗi lần cần ít nhất 2 khung RF giống nhau. Sau thành công, NVS lưu mẫu. Học lại nếu ghi sai; nếu hết thời gian, mẫu cũ vẫn được giữ.
4. Quét Wi-Fi 2.4 GHz, chọn mạng; nhập mật khẩu và địa chỉ MQTT broker (TX3 Mini), port, tài khoản MQTT. Đổi mật khẩu AP thiết lập. Lưu; ESP32 khởi động lại.
5. Trang LAN chỉ xem trạng thái. Khi Wi-Fi gia đình ổn định, AP sẽ tắt sau 15 phút kể từ lúc bật; khởi động lại để mở AP hoặc chờ khi Wi-Fi gia đình mất 60 giây. ESP32 tự kết nối lại.
6. Theo dõi JSON ở /status: captures, valid_frames, rings, sent, offline_drop, mqtt, learned, rf_saved. Nhấn thử 10 lần, giữ nút, thử remote khác, tắt/bật Wi-Fi rồi kiểm tra lại. Không nhấn liên tục trong lúc học. Nếu captures tăng mà valid_frames không tăng, kiểm tra dạng xung và phần cứng trước khi sửa thuật toán.

## MQTT

Broker nội bộ LAN, mặc định 1883; không mở port MQTT ra Internet. Nên cấu hình tài khoản và ACL chỉ cho thiết bị ghi hai topic này. MQTT hiện chưa mã hóa TLS nên chỉ dùng mạng tin cậy.

- `nvt/doorbell/front/event`: sự kiện thật hoặc thử, QoS 0, không retain; sự kiện khi mất mạng bị bỏ, không phát lại để tránh hiện camera muộn. `sent` là số lần gửi được client MQTT chấp nhận, không phải xác nhận Dashboard nhận.
- `nvt/doorbell/front/status`: online/offline retained QoS 1, LWT offline (sau timeout khi mất kết nối).
- Topic gốc có thể cấu hình.

```json
{"type":"doorbell.ring","device":"doorbell-123abc","id":"doorbell-123abc-87654321-1","source":"rf","test":false,"uptime_ms":10000}
```

NVT Home Server cần subscribe topic event, chống trùng theo id, bỏ test nếu không ở chế độ kiểm tra. Dashboard đang mở sẽ nhận sự kiện từ Home Server và bật camera, đếm ngược, giữ nút mở cổng/đóng camera như hiện tại. Tích hợp Home Server/Dashboard chưa nằm trong firmware riêng này.

## Build

ESP-IDF 5.3.2, target esp32. GitHub Actions chạy kiểm thử C host rồi build, kiểm tra app image và phát hành file .bin.

```sh
idf.py set-target esp32
idf.py build
idf.py merge-bin -o firmware.bin
```

Bản thử nghiệm phần cứng: kiểm thử thuật toán thực hiện bằng xung giả lập, chưa xác nhận tương thích chuông CACAZI thật, độ nhạy thu, tỷ lệ bỏ nhấn hoặc hành vi RMT với nhiễu liên tục. Không sử dụng làm thiết bị an ninh duy nhất.
