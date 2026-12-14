# LINE FOLLOWER CONTROL — GUI Xe Dò Line & AI Hỗ Trợ (C++ / Qt6)

Ứng dụng desktop C++17 / Qt6 Widgets (giao diện sáng Light Theme, 1 cửa sổ duy nhất tỷ lệ 16:9), build bằng CMake với target `LineFollowerSim`. Dùng lại `build-vscode` khi cache khớp hệ điều hành, compiler và đường dẫn dự án. Không chạy riêng `main.cpp` bằng nút Run C++.

![Giao diện Line Follower Control](docs/gui_preview.png)

**Chưa có mô hình đã kiểm chứng trên xe.** Có đầy đủ pipeline thu dữ liệu → gán nhãn → huấn luyện cây quyết định → đánh giá theo lượt → lưu JSON → suy luận C++. Dữ liệu mô phỏng chỉ kiểm tra phần mềm. Phần đề xuất PWM là chính sách giảm giới hạn, không phải PWM tối ưu được học.

## Kiến trúc và file

| File/thư mục | Thay đổi / mục đích |
|---|---|
| `main.cpp` | Khởi tạo `QApplication` và mở giao diện chính. |
| `app/simulator.*` | Giao diện 1 cửa sổ Light Theme: thanh điều khiển trên cùng (`Cổng`, `Baud`, `Kết nối`, đồng hồ chạy, `CHẠY`, `DỪNG KHẨN`), khối thông số bên trái (Cảm biến, PWM, PID, AI hỗ trợ) và kiểm thử GUI offscreen (`--smoke-test`). |
| `app/error_plot.*` | Widget `QPainter` vẽ đồ thị sai số PID `e = R − L` dạng bậc thang vuông góc (`-1`, `0`, `+1`) với đường tham chiếu nét đứt tại `e = 0` trong cửa sổ trượt 10 s. |
| `CMakeLists.txt` | Cấu hình Qt6 Widgets + SerialPort, thư viện `line_core` và bộ kiểm thử CTest. |
| `core/engine.*` | CRC16/parser, timestamp rollover, cửa sổ 3 s, 9 đặc trưng, bộ quy tắc nền (`lf::rules`), cây quyết định và chính sách giảm PWM (`lf::Policy`). Không phụ thuộc Qt. |
| `app/source.*` | Nguồn mô phỏng (`DEMO`) hoặc `QSerialPort` bất đồng bộ qua Bluetooth HC-05, dùng chung bộ giải mã frame. |
| `app/controller.*` | Điều phối dữ liệu mới/cũ, heartbeat `PING`, `ACK` + xác nhận telemetry, ghi phiên chạy và suy luận AI. |
| `app/journal.*` | Ghi CSV/JSON trên luồng riêng, hàng đợi giới hạn và báo lỗi ghi. |
| `app/model_io.*` | Kiểm tra JSON/schema/thứ tự đặc trưng/cây trước khi nạp mô hình. |
| `arduino/Control_Hardware/` | Sketch Arduino Uno điều khiển L298N + HC-05, vòng PID 10 ms, `Serial` 9600 baud / telemetry 5 Hz. |
| `arduino/TelemetryDemo/` | Sketch thử riêng không điều khiển motor, phát dữ liệu mô phỏng 38400 baud / 10 Hz. |
| `ml/` | Huấn luyện ngoại tuyến bằng Python (`scikit-learn`), gán nhãn khoảng thời gian và đánh giá sự kiện. |
| `tests/` | Kiểm thử lõi C++, adapter Arduino, đối chiếu Python–C++ và smoke test. |
| `docs/` | Đặc tả giao thức UART CRC16, sơ đồ nối chân Arduino, quy trình thu dữ liệu và kết quả kiểm thử. |

## Cấu trúc giao diện 1 cửa sổ

1. **Thanh điều khiển phía trên**:
   - **Trạng thái kết nối 4 mức (chấm màu + nhãn)**:
     - Xám (`HC-05: Chưa kết nối`): chưa mở cổng serial.
     - Vàng (`HC-05: Chờ dữ liệu...`): đã mở cổng COM nhưng chưa có gói telemetry hợp lệ trong 1 s gần nhất (xe tắt nguồn, lệch baud hoặc mất sóng).
     - Xanh lá (`HC-05: Đã kết nối`): cổng mở và đang nhận telemetry hợp lệ liên tục từ xe thật.
     - Xanh dương (`Chế độ: Giả lập (DEMO)`): đang chạy nguồn giả lập nội bộ.
   - **Cổng & Baud**: Ô `Cổng` tự quét lại danh sách cổng serial mỗi khi bấm mở (hỗ trợ nhập trực tiếp `/dev/rfcomm0` trên Ubuntu và có mục `DEMO (Giả lập)`). Ô `Baud` mặc định `9600` khớp với `Control_Hardware.ino`.
   - **Điều khiển phiên**: Nút `Kết nối / Ngắt kết nối`, đồng hồ thời gian vận hành `HH:MM:SS`, nút `CHẠY` và nút `DỪNG KHẨN`.
2. **Khối thông tin và cấu hình bên trái** (gom trong 1 khung duy nhất chia 4 phần):
   - **Cảm biến dò line**: 2 ô nhỏ gọn hiển thị mức logic `0 / 1` của cảm biến `Trái` và `Phải`.
   - **PWM động cơ**: Hiển thị trực tiếp giá trị số `PWM trái` và `PWM phải` (`0..255`).
   - **Tham số PID**: 3 ô nhập `Kp` (`0..200`), `Ki` (`0..50`), `Kd` (`0..100`) và nút `CẬP NHẬT PID` (gửi trực tiếp xuống bộ mô phỏng `DEMO` hoặc xuống xe thật qua lệnh `PID` có CRC16 + ACK + xác nhận telemetry).
   - **AI hỗ trợ**: Hiển thị nguồn phân tích (`Bộ quy tắc` hoặc tên mô hình ML), huy hiệu trạng thái dự đoán (`Ổn định` / `Dao động` / `Nguy cơ mất line`), `PWM nền hiện tại`, `PWM nền đề xuất`, hộp nhận xét kèm chỉ số cửa sổ 3.0 s và nút `ÁP DỤNG ĐỀ XUẤT`.
3. **Khối đồ thị bên phải (`ĐỒ THỊ SAI SỐ PID (ERROR e)`)**:
   - Chiếm ~70% diện tích, chỉ vẽ duy nhất một đường bậc thang màu xanh dương của sai số rời rạc `e = R − L` (`-1`, `0`, `+1`) theo thời gian thực với đường tham chiếu nét đứt tại `e = 0`.

## Ubuntu / VS Code

Cần CMake, compiler C++17, Qt6 Widgets và Qt6 SerialPort (`build-essential cmake qt6-base-dev libqt6serialport6-dev`):

```bash
cmake -S . -B build-vscode
cmake --build build-vscode --parallel 4
ctest --test-dir build-vscode --output-on-failure
./build-vscode/LineFollowerSim
```

`gui_smoke` chạy Qt offscreen, kiểm tra trạng thái ngắt kết nối, kết nối `DEMO`, `CHẠY`, cập nhật `PID`, đồ thị bậc thang `e(t)`, đề xuất & áp dụng `PWM` của AI, khóa an toàn khi dữ liệu cũ, `DỪNG KHẨN` và co giãn kích thước tối thiểu; ảnh chụp nằm trong `build-vscode/ui-smoke/`:

```bash
QT_QPA_PLATFORM=offscreen ./build-vscode/LineFollowerSim --smoke-test /tmp/linefollower-ui
```

## Build Windows / VS Code / G++

1. Đóng chương trình đang chạy, giữ nguyên `.vscode/` và `build-vscode/` tương thích với compiler đang dùng (`UCRT64` hoặc `MINGW64`, không trộn hai loại). Cài gói SerialPort nếu thiếu:

```bash
# UCRT64:
pacman -S --needed mingw-w64-ucrt-x86_64-qt6-serialport
# MINGW64:
# pacman -S --needed mingw-w64-x86_64-qt6-serialport
```

2. Build và chạy kiểm thử trong `build-vscode`:

```powershell
cmake -S . -B build-vscode
cmake --build build-vscode --parallel 4
.\build-vscode\LineFollowerSim.exe
ctest --test-dir build-vscode --output-on-failure
```

Firmware xe nằm trong `arduino/Control_Hardware/`, nạp riêng bằng Arduino IDE/CLI; không đưa vào target GUI Qt.

## Vận hành theo 3 giai đoạn

### Giai đoạn 1 — Kiểm tra phần mềm với chế độ Giả lập (`DEMO`)
- Ở thanh trên cùng, chọn `Cổng: DEMO (Giả lập)` → nhấn **Kết nối**.
- Nhấn **CHẠY**: đồng hồ bắt đầu đếm, đồ thị vẽ sai số `e` bậc thang (`-1, 0, +1`), dữ liệu lượt chạy tự động ghi vào `Documents/LineFollowerRuns/<run_id>/`.
- Sau cửa sổ 3 s và 3 kết luận liên tiếp (mỗi 0,5 s), nếu phát hiện `Dao động` hoặc `Nguy cơ mất line`, nút **ÁP DỤNG ĐỀ XUẤT** sáng lên (giảm 5 với dao động, tối đa 10 với nguy cơ, trong giới hạn PWM `20..180`, cách nhau ≥ 3 s).
- Nhấn **DỪNG KHẨN** để dừng mô phỏng và đóng file tổng kết lượt chạy (`summary.json`).

### Giai đoạn 2 — Kết nối Bluetooth HC-05 và thu dữ liệu xe thật
- Đọc kỹ [docs/PROTOCOL.md](docs/PROTOCOL.md) và [docs/ARDUINO.md](docs/ARDUINO.md).
- Nạp [`arduino/Control_Hardware/Control_Hardware.ino`](arduino/Control_Hardware/Control_Hardware.ino) (PWM nền 70, `Kp=25, Ki=0, Kd=0`, `Serial` **9600 baud**, telemetry **5 Hz**).
- Ghép đôi HC-05 với máy tính, chọn đúng cổng COM / `/dev/rfcomm0`, để `Baud: 9600` và nhấn **Kết nối**. Khi nhận được gói tin thật, chấm trạng thái chuyển **xanh lá (`HC-05: Đã kết nối`)**.
- Nhấn **CHẠY** trên thanh điều khiển để bắt đầu ghi log CSV cho lượt chạy và cho phép gửi lệnh giảm PWM qua nút **ÁP DỤNG ĐỀ XUẤT**. Có thể chỉnh `Kp/Ki/Kd` và bấm **CẬP NHẬT PID** trực tiếp khi đang kết nối HC-05. (Giao thức v1 nhận `PING`/`PWM`/`PID`; việc bật/tắt nguồn động cơ vật lý thực hiện trực tiếp trên xe.)

### Giai đoạn 3 — Huấn luyện ngoại tuyến và nạp mô hình JSON
Xem chi tiết tại [docs/VALIDATION.md](docs/VALIDATION.md). Python chỉ dùng huấn luyện ngoại tuyến; GUI và bộ suy luận vẫn chạy trên C++/Qt:

```powershell
py -m pip install -r ml/requirements.txt
# Gán nhãn khoảng thời gian đã quan sát (ms theo t_ms trong samples.csv):
py ml/pipeline.py label "C:/Users/USER/Documents/LineFollowerRuns/RUN_ID" 10000 20000 stable
# Huấn luyện từ các lượt dữ liệu thật:
py ml/pipeline.py train "C:/Users/USER/Documents/LineFollowerRuns" trained-model
# Kiểm tra kết quả Python khớp 100% bộ suy luận C++:
.\build-vscode\model_check.exe trained-model/model.json trained-model/parity.csv
```

## File dữ liệu xuất tự động (`Documents/LineFollowerRuns/<run_id>/`)

- `metadata.json`: run ID, nguồn (`real` / `simulation`), thời điểm UTC, cấu hình cửa sổ và PID/PWM ban đầu.
- `samples.csv`: toàn bộ mẫu hợp lệ + nguyên frame gốc + nhãn dự đoán tại thời điểm nhận.
- `features.csv`: các cửa sổ hợp lệ và 9 đặc trưng dùng cho huấn luyện.
- `events.csv`: lịch sử đề xuất, gửi lệnh PWM, `ACK`, `applied_confirmed`, ngắt kết nối.
- `labels.csv`: nhãn gán phục vụ huấn luyện.
- `summary.json`: tổng kết thời gian phiên, thời gian từng trạng thái dự đoán và lịch sử thay đổi PID/PWM.

## Kiểm thử có thể chạy lại

```bash
ctest --test-dir build-vscode --output-on-failure
python3 tests/smoke_ml.py /tmp/lf-ml-smoke ./build-vscode/model_check
QT_QPA_PLATFORM=offscreen ./build-vscode/LineFollowerSim --smoke-test /tmp/lf-ui-smoke
```

Xem [docs/TEST_RESULTS.md](docs/TEST_RESULTS.md) cho kết quả kiểm thử chi tiết.
