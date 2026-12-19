# Hướng dẫn vận hành và hiệu chuẩn

Đề tài nghiên cứu tưới tại gốc theo ngưỡng và đo thể tích thực cấp. Mục điều khiển chạy trực tiếp trên ESP32 DevKit V1. Raspberry Pi 5 gửi kết quả nhận diện để theo dõi. Máy chủ web ghi số liệu và chuyển yêu cầu của người vận hành. Thuật toán tưới tự động vẫn chạy khi Pi hoặc Wi-Fi mất kết nối.

**Trạng thái bàn giao** — Đã biên dịch và kiểm thử mô phỏng. Chưa nghiệm thu trên bo, rơ-le, đầu dò và bơm thực. Lần đầu khi NVS trống, thiết bị ở OFF. Không có ngưỡng, thể tích hoặc hệ số K mặc định để tự bật bơm.

## 1. Mở project và kiểm tra bo

Mở thư mục chứa `platformio.ini` bằng VS Code và PlatformIO. Chọn `esp32dev`, Arduino-ESP32 2.0.17. Có thể biên dịch và thử hoàn toàn ngoại tuyến. Không dùng pin map này cho ESP32-S3.

| Thiết bị | Chân ESP32 | Vai trò |
|---|---|---|
| Một đầu dò đất điện dung | GPIO34, ADC1_CH6 | Đọc AO, ADC 12 bit, 16 mẫu mỗi 2 giây |
| DHT22 | GPIO25 | Đọc nhiệt độ và độ ẩm không khí, tạm hoãn khi đang đo nước |
| YF-S201 | GPIO27 | Nhận cạnh lên qua mạch chuyển mức phù hợp 3,3 V, đếm ngắt |
| Rơ-le điều khiển bơm | GPIO26 | LOW bật, HIGH tắt. Tiếp điểm thường mở cấp nguồn riêng cho bơm 12 V |
| Pi 5 | RX2 GPIO16, TX2 GPIO17 | TX của Pi sang RX2 của ESP32, GND chung, 115200 8N1 |
| Máy tính cấu hình | USB Serial | 115200 baud, kết dòng LF |

Ngắt nguồn bơm khi đấu dây, nạp firmware hoặc thử ADC. Đo xác nhận mức tín hiệu trước khi nối GPIO. Rơ-le phải tương thích điều khiển 3,3 V, có mức tắt xác định khi ESP32 reset. Kiểm tra trạng thái tắt cả lúc cấp nguồn và lúc nạp. Bảo vệ bằng phần mềm chỉ có tác dụng khi chương trình đã chạy. Chừa cách ngắt nguồn bơm tại chỗ.

```bash
pio run
pio run -t upload
pio device monitor -b 115200
```

Gửi `STATUS`. Kiểm tra raw thay đổi theo độ ẩm, span là hiệu lớn nhất trừ nhỏ nhất trong nhóm 16 mẫu. Giá trị pct bằng −1 hoặc dấu gạch trên web cho biết chỉ số chưa dùng được. Sau khi đã có cấu hình, nạp lại firmware có thể giữ chế độ đã lưu trong NVS. Dùng `DISARM` trước khi bảo trì.

## 2. Hiệu chuẩn tại chậu bằng USB Serial

Mỗi dòng là một lệnh, phân biệt chữ hoa và chữ thường. Chờ phản hồi OK. REJECT nghĩa là lệnh chưa được thực thi. Các số trong bảng chỉ minh họa cú pháp. Các thông số cần được xác định qua thực nghiệm, không dùng các ví dụ làm định mức cho cây.

| Lệnh | Thao tác và ý nghĩa |
|---|---|
| `DISARM` | Tắt bơm và lưu chế độ khóa. Chờ về IDLE để chỉnh cấu hình. |
| `CAL DRY` | Khi đầu dò ổn định ở mốc đất khô, lấy trung bình 8 nhóm 16 mẫu. |
| `CAL WET` | Đặt cùng độ sâu ở đất đã tưới và để nước dư thoát hết. Lấy mốc ẩm. |
| `ZERO` | Bắt đầu đếm xung hiệu chuẩn. DHT tạm nghỉ. Cho nước qua YF-S201 bằng nguồn thử riêng vào ca đong ở lưu lượng làm việc. Rơ-le ESP32 vẫn tắt. |
| `CAL FLOW 500` | Tham số 500 tương ứng với thể tích thực đo 500 mL. Tính K = 1000 × số xung / mL hứng được. Lặp lại để đánh giá sai số. Nếu lưu lượng quá nhỏ để tạo xung ổn định, cần xử lý phần đo trước. |
| `SET WATER 35 100 250 600` | Ngưỡng 35%, liều tự động 100 mL, tối đa 250 mL mỗi phiên cho cả hai chế độ, chờ thấm 600 giây. |
| `SET TIME 5000 3000 60000` | Thời hạn xung đầu, thời hạn giữa hai xung và thời gian chạy tối đa, đều tính bằng ms. Đây cũng là ba giá trị khởi tạo để thử nghiệm. |
| `DRAFT` | Xem tham số tạm. valid 1 chỉ xác nhận định dạng và giới hạn phần mềm. |
| `CANCEL` | Hủy thay đổi tạm và thoát đo lưu lượng. |
| `SAVE` | Lưu cấu hình hợp lệ vào NVS khi đang khóa. Sau đó đợi mẫu đất mới và kiểm tra STATUS. |
| `ARM MANUAL` | Cho phép thử tưới thêm từ web, giữ tự động tắt. |
| `ARM AUTO` | Cho phép tưới theo ngưỡng và tưới thêm. Dùng sau khi đã kiểm tra dừng bơm và lượng cấp thực bằng ca đong. |
| `STOP` | Hủy phiên hiện tại, chờ ngừng chảy rồi chờ thấm. Nếu đang IDLE, hoãn khởi động một khoảng chờ thấm. |
| `RESET` | Chỉ dùng sau khi đã kiểm tra và khắc phục lỗi, dòng nước đã dừng. Trở về OFF, phải mở khóa lại. Lỗi STORE cần sửa bộ nhớ rồi khởi động lại. |

Mốc khô và ẩm phải nằm trong 50–4045, cách nhau ít nhất 150 mã ADC. Ngưỡng 1–95%, liều dương không vượt giới hạn từng phiên, giới hạn cấu hình tối đa 5000 mL. Thời gian thấm 30–86400 giây. Thể tích yêu cầu phải tương ứng ít nhất một xung. Các giới hạn kỹ thuật này không đảm bảo một liều an toàn cho mọi chậu.

## 3. Cách ESP32 quyết định tưới

- **INIT và IDLE** — Rơ-le tắt, kiểm tra cấu hình và khôi phục trạng thái. Nếu được mở khóa, AUTO cần 3 mẫu đất mới liên tiếp dưới ngưỡng. MANUAL được tưới thêm cả khi đất trên ngưỡng, nhưng vẫn cần tín hiệu đất hợp lệ. Cả hai cùng chịu khóa lỗi, thời gian chờ và giới hạn mL.
- **START và RUN** — Ghi mã phiên vào NVS trước khi bật. Chụp số xung ban đầu. Mỗi vòng đọc bộ đếm và thời điểm xung cuối cùng trong cùng vùng tới hạn. Thể tích mL bằng 1000 × số xung của phiên / K. Đạt mục tiêu thì ngắt rơ-le ngay. Lưu lượng L/phút cập nhật theo cửa sổ một giây, độc lập với quyết định dừng.
- **STOP và SOAK** — Tiếp tục đếm nước chảy dư đến khi yên 500 ms. Nếu dòng tiếp diễn đến 3 giây thì khóa lỗi. Ghi lượng thực và chờ thấm. Chỉ hoàn tất khi có mẫu đất mới sau thời hạn chờ. Web nhận bản ghi cùng ID và cập nhật độ ẩm sau tưới.
- **FAULT** — Ngắt bơm, khóa khởi động, lưu lý do. Các lỗi gồm thiếu xung đầu, mất xung giữa phiên, quá thời gian, tín hiệu đất lỗi khi chạy, nước vẫn chảy, quá thể tích, mất nguồn giữa phiên và lỗi ghi NVS. Nếu đã tưới tự động ba lần mà đất chưa phục hồi tới ngưỡng cộng 3 điểm phần trăm, thiết bị khóa trước lần tự động tiếp theo khi vẫn khô.

Các giá trị 3 mẫu, độ trễ 3 điểm, 500 ms và 3 giây là lựa chọn ban đầu để kiểm thử. Xem `src/control.cpp`. Không đặt thời gian theo thao tác mạng. Thiết bị không tính toán nhu cầu nước bằng ML ở phiên bản này.

## 4. WebSocket và nhật ký

Không bắt buộc có máy chủ khi tưới tự động. Để dùng Dashboard, chạy các lệnh sau trên máy tính hoặc Pi 5 cùng mạng LAN, từ thư mục gốc. Dùng Python 3.10 trở lên.

```bash
python -m pip install -r server/requirements.txt
python tools/configure.py
python server/app.py
```

Trình cấu hình hỏi SSID, mật khẩu và IPv4 của máy chạy web. Nó tạo `include/local.h` cho ESP32 và `server/keys.json` cho máy chủ. **Chạy `pio run -t clean` rồi build và nạp lại ESP32 sau khi tạo local.h**. Nếu build ở máy khác, chuyển riêng local.h sang máy build. Giữ kín cả hai tệp và firmware đã nhúng thông tin mạng. Mở địa chỉ máy chủ ở cổng 8080, đăng nhập bằng mã operator trong keys.json. Không cần cáp USB cho Dashboard.

- ESP32 kết nối WebSocket `/device`. Máy chủ xác thực bản tin bằng HMAC-SHA256 với thử thách mới mỗi kết nối. Trình duyệt dùng WebSocket riêng `/ui`. Mỗi lệnh tưới có số thứ tự, mã kết nối và hạn 8 giây tính từ mốc uptime ESP32 gần nhất. Lệnh trùng, quá hạn hoặc khác phiên không được dùng để bật bơm. Không xếp hàng chờ thiết bị online.
- Nút tưới gửi số mL nguyên. Phản hồi ACCEPTED chỉ xác nhận đã nhận yêu cầu. Phải có xung khi đang RUN thì giao diện mới hiện đang tưới. Nếu mất kết nối, kiểm tra thiết bị trước khi gửi lại. Lệnh dừng từ web cần mạng. Có thể dùng USB STOP tại chỗ.
- SQLite tại `server/tomato.db` lưu mẫu trực tuyến và từng lần tưới. Xuất hai CSV từ web để chuẩn bị dữ liệu ML. Tính tổng ngày theo giờ Việt Nam, bao gồm tưới thêm. Thể tích có dấu * là số đo có thể thiếu. Phiên chưa rõ ngày không được gán nhầm vào tổng hôm nay.
- NVS giữ tối đa 16 phiên chưa đồng bộ, sau đó ghi đè bản cũ nhất và tăng bộ đếm. Máy chủ cập nhật theo mã phiên, chỉ xác nhận xóa trên ESP32 sau khi đã lưu bản cuối. Khi mất mạng không lưu mọi mẫu định kỳ. Nếu ESP32 khởi động lại trước khi đồng bộ và không có mốc giờ tin cậy, giữ trống ngày giờ gốc. Không tự chạy tiếp phiên bị mất điện.
- Đây là bản dùng trong LAN tin cậy. HTTP và WS chưa mã hóa đường truyền. Không mở cổng ra Internet. HMAC không thay thế TLS. Web hiển thị tổng ngày, firmware chỉ giới hạn từng phiên và chuỗi tưới tự động, chưa có hạn mức cứng theo ngày.

## 5. Dữ liệu nhận diện từ Raspberry Pi 5

Pi gửi mỗi khung một dòng JSON kết thúc LF. Mẫu hợp lệ có hai quả xanh và một quả chín.

```json
{"seq":42,"valid":true,"stage":2,"green":2,"ripe":1,"ripe_pct":33.3}
```

| Trạng thái | Điều kiện phía Pi |
|---|---|
| 0 | Đã xác nhận cây chưa ra quả qua nhiều ảnh hoặc kiểm tra tại chậu. Hai số đếm bằng 0 và tỷ lệ chín là null. |
| 1 | Có quả xanh, chưa có quả chuyển chín. |
| 2 | Có ít nhất một quả chuyển màu hoặc chín. |
| Chưa xác định | Ảnh lỗi, thiếu bằng chứng hoặc bị che. Gửi `{"seq":43,"valid":false,"stage":null}`. |

Loại NotTomato trước khi đếm. ESP32 loại bản tin sai dạng, quá dài, sai quan hệ giữa giai đoạn và số đếm hoặc sai thứ tự trong cửa sổ hiệu lực. Sau 30 giây không có kết quả mới, giai đoạn chuyển sang chưa xác định. Khi Pi khởi động lại và seq quay về đầu, có thể cần chờ tới 30 giây. Không suy ra giai đoạn 0 khi mất camera.

`tools/pi_uart.py` có hàm frame() để nối với model hiện có trên Pi. Chạy `python tools/pi_uart.py` để in ví dụ. Để gửi thử, cài pyserial và dùng `python tools/pi_uart.py --port COM7` hoặc thiết bị UART trên Linux. Dùng bộ USB–UART logic 3,3 V riêng nối vào RX2 của ESP32 nếu chưa có Pi. COM7 chỉ là ví dụ. Đây là bộ gửi thử kết quả, không bao gồm trọng số hay chương trình nhận diện hình ảnh.

## 6. Cấu trúc và kiểm thử

| Tệp | Trách nhiệm |
|---|---|
| `include/board.h` | Sơ đồ chân, chu kỳ đọc, cấu hình mạng tùy chọn |
| `src/main.cpp` | Khởi tạo, vòng lặp, ISR, hiệu chuẩn Serial |
| `src/signals.cpp` | ADC, kiểm tra UART và lệnh từ máy chủ |
| `src/control.cpp` | Máy trạng thái và quyết định tưới |
| `src/storage.cpp` | Điều khiển rơ-le, cấu hình NVS và nhật ký bền vững |
| `src/link.cpp` | Hàng đợi, Wi-Fi, WebSocket và xác thực bản tin |
| `lib/dht22` | Driver DHT22 điều chỉnh từ dự án cũ |
| `server` | Máy chủ, giao diện, SQLite, CSV |
| `tests` | Kiểm thử trên máy tính với GPIO và bộ nhớ giả lập |

Xem [kết quả và giới hạn kiểm thử](verification.md). Dự án này thay cho kiến trúc cũ của [Smart-Irrigation-System tại c98785f](https://github.com/duongdinhtu2006tgdd-art/Smart-Irrigation-System/tree/c98785fe1d7ee187b257c18aec2c2e79858cbed4). Mã điều khiển chỉ quản lý một chậu cà chua.
