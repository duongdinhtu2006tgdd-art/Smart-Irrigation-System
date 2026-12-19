# Kiểm thử trước khi đưa lên chậu

Đã kiểm tra ngày 16/12/2026. Toàn bộ số liệu và phiên tưới trong ảnh là dữ liệu giả lập.

## Kết quả trên máy tính

- PlatformIO 6.2.0, espressif32 7.0.1, Arduino-ESP32 2.0.17, Xtensa GCC 8.4.0. Biên dịch riêng phiên bản không có thông tin Wi-Fi và phiên bản có thông tin thử. Dùng bộ công cụ Espressif cài cục bộ vì máy chủ tải gói PlatformIO ban đầu bị lỗi.
- 147 phép kiểm tra bằng assert trong bộ C++ dùng logic điều khiển, kiểm tra bản tin và mã lưu trữ của project. Các lần lặp kiểm tra ghi bộ nhớ cũng được tính vào con số này. GPIO và Preferences được giả lập.
- Máy chủ thật chạy cục bộ trên aiohttp, SQLite trong RAM. Mô phỏng ESP32 kết nối bằng WebSocket. Xác nhận từ chối sai mã, từ chối lệnh mất kết nối, không nhận thể tích sai, chuyển lệnh thủ công và phản hồi, kết nối lại không phát lại lệnh, cập nhật cùng mã phiên không cộng trùng, tải hai loại CSV.
- Chromium thử màn hình 1240 × 900 và 390 × 850. Thử đăng nhập, gửi yêu cầu, chờ dòng chảy, xác nhận xung và dừng. Không có bo hoặc cổng UART vật lý trong phép thử này.

[Nhật ký tóm tắt](test-output.txt) · [Giao diện máy tính](desktop.png) · [Giao diện điện thoại](mobile.png)

## Cách chạy lại

Từ thư mục gốc trên Linux, cài g++, libcjson-dev và các gói trong server/requirements.txt.

```bash
bash tests/run.sh
python tests/web_test.py
```

Nếu đã có header cJSON từ SDK, đặt biến CJSON_INCLUDE trỏ đến thư mục chứa cJSON.h. Liên kết thư viện libcjson.so.1 của máy tính. Để chạy phần giao diện tùy chọn, cài Playwright và Chromium, chạy `python tests/web_test.py --browser`. Có thể đặt CHROMIUM trỏ tới file thực thi.

## Nghiệm thu phần cứng còn cần thực hiện

| Phép thử | Kết quả cần quan sát |
|---|---|
| Tắt nguồn bơm, reset ESP32 | Không có kích rơ-le ngoài ý muốn, không tự nối tiếp phiên dang dở. |
| Đầu dò ở hai mốc, cùng vị trí | Raw thay đổi ổn định, hai dải phân tách rõ, đo được mốc trung gian. Chân analog hở có thể trả số trong dải hợp lệ, không dùng kiểm tra biên để kết luận dây còn tốt. |
| Đếm xung và đo thể tích bằng ca đong | K ổn định ở lưu lượng thực. Chọn dung sai trước khi kiểm tra nhiều lần, tính cả nước chảy dư. |
| Mô phỏng xung với bơm ngắt nguồn | Không có xung đầu, mất xung giữa phiên, quá thời gian hoặc xung kéo dài khi đã ngắt đều chuyển về FAULT. Không chạy khô bơm thật để thử lỗi. |
| Ngắt Pi và Wi-Fi có chủ đích | AUTO vẫn hoạt động tại chậu. Web không bật bơm khi ngoại tuyến. Khôi phục mạng không chạy lại lệnh cũ. |
| Thử liều thủ công có giám sát | Kiểm tra lượng đặt, lượng thực, độ ẩm trước và sau chờ thấm, mã phiên duy nhất trong lịch sử. |
| Thử tự động có giám sát | Chỉ tưới khi đã xác nhận khô. Đối chiếu thời gian ngấm và liều nhỏ nhất phù hợp với chính chậu đang nghiên cứu. |

Các rủi ro chưa thể đo trên máy tính gồm nhiễu từ tải, mức dòng chảy tối thiểu, xung mất do điện, trễ đóng ngắt, thời gian đáp ứng rơ-le, sai số ADC, mất điện và nhiễu nguồn. Hệ thống chưa có cảm biến mực nước hoặc tiếp điểm phản hồi rơ-le. Không suy ra bình cạn chỉ từ lỗi mất xung.
