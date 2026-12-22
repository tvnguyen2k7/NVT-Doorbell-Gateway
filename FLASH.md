# Nạp firmware NVT Doorbell Gateway
Board: ESP32 DevKit cổ điển, USB-C/CH340, flash 4 MB. Không dùng cho STM32, ESP32-C3, S3, S2.
Ngắt các dây module ngoại vi nếu cần; cắm ESP32 vào cổng USB máy tính qua cáp dữ liệu. Chọn đúng cổng COM CH340.

## Nạp lần đầu / khôi phục
Tải firmware.bin và SHA256SUMS.txt từ cùng một release. firmware.bin là ảnh gộp, nạp tại địa chỉ **0x0000**. Việc nạp ảnh gộp có thể ghi đè vùng cấu hình firmware trước đây; hãy sao lưu trước nếu cần giữ Camera Gateway.
Dùng ESP Flash Download Tool (ESP32, UART, DIO, offset 0x0), hoặc:

```sh
python -m pip install esptool
python -m esptool --chip esp32 --port COM5 --baud 460800 write_flash 0x0 firmware.bin
```

Thay COM5 bằng cổng thực tế. Nếu không kết nối được bootloader, thử giữ BOOT, bấm/thả EN, thả BOOT khi bắt đầu nạp. Thử baud 115200 nếu lỗi đường truyền.

## Các lần nâng cấp tiếp theo
Với board đã nạp **NVT Doorbell Gateway** cùng bảng phân vùng mặc định, dùng firmware-update.bin tại **0x10000**, không erase flash. Chỉ dùng khi bảng phân vùng hiện tại xác nhận app factory tại 0x10000; nếu khác dùng ảnh gộp sau khi sao lưu. Chưa hỗ trợ OTA qua web. NVS nằm riêng và firmware không chủ động xóa.
```sh
python -m esptool --chip esp32 --port COM5 --baud 460800 write_flash 0x10000 firmware-update.bin
```
Khởi động lại. Kết nối Wi-Fi NVT-Doorbell-XXXXXX, mật khẩu ban đầu NVTsetup2026. Mở http://192.168.4.1/ . Đổi mật khẩu mặc định.
