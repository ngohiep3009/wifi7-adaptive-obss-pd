# Điều khiển OBSS/PD và công suất AP trong mô hình hai BSS

[Chương trình mô phỏng](joint/wifi7-joint.cc) gọi bộ điều khiển trong [joint.h](joint/joint.h) ở cuối mỗi cửa sổ 200 ms. Mỗi BSS gồm một AP và ba STA. Bộ điều khiển đặt công suất danh định tại AP và cập nhật ngưỡng OBSS/PD cho cả AP và STA.

## Quy tắc điều khiển

Hai AP bắt đầu ở 16,0206 dBm với OBSS/PD bằng −82 dBm. Trong cửa sổ đầu tiên có ít nhất bốn mẫu RSSI liên BSS, bộ điều khiển sắp xếp các mẫu và lấy phần tử có chỉ số ⌊4n/5⌋, tính từ 0. Giá trị này được giữ đến cuối phiên.

| Điều kiện | Công suất hai AP (dBm) | OBSS/PD mỗi BSS (dBm) |
|---|---|---:|
| RSSI từ −78 dBm trở lên | 20 và 20 | −82 |
| RSSI dưới −78 dBm, chưa có BSS được ưu tiên | 13 và 13 | −62 |
| RSSI dưới −78 dBm, một BSS được ưu tiên | 20 cho BSS tải cao, 13 cho BSS tải thấp | −82 |
| Bật chế độ bảo vệ BSS tải thấp | 20 và 20 | −82 |

BSS tải cao được ưu tiên khi tải lớn hơn 1,5 lần tải bên kia và có ít nhất một dấu hiệu quá tải gồm hàng đợi đạt 5%, độ trễ vượt 5 ms hoặc goodput dưới 95% tải. Chế độ bảo vệ được bật nếu trong hai cửa sổ liên tiếp BSS tải thấp có hàng đợi trên 20%, độ trễ trên 10 ms và goodput dưới 90% tải. Trạng thái ưu tiên và bảo vệ được xóa khi hết lệch tải hoặc khi hai BSS đổi vai.

Mốc −78 dBm là tham số phân loại thực nghiệm. [Trace điều khiển](joint/trace.csv) ghi nhận RSSI đại diện −75,46 dBm ở 35 m và −81,11 dBm ở 55 m. Hai bố trí này chưa đủ để xác định mốc tối ưu. Chế độ bảo vệ chưa kích hoạt trong các lượt đã chạy.

## Dữ liệu

- [Bảng tổng hợp](joint/results.txt) và [trung bình theo kịch bản](joint/full_means.csv) so sánh sáu phương pháp trên 36 cặp kịch bản và khoảng cách.
- [Kết quả gốc](joint/runs/1adccc8b2bc9/) chứa bảng full.csv và các thư mục theo khoảng cách, mã kịch bản và RngRun. Mỗi lượt có nhật ký, trace điều khiển, thống kê QoS và XML của FlowMonitor.
- [Chênh lệch giữa Joint và RSSI-QoS V2](joint/full_comparison.csv) và [biểu đồ P95](joint/P95.png) cho thấy mức thay đổi so với phiên bản trước. V2 chỉ điều chỉnh OBSS/PD, còn Joint điều chỉnh cả OBSS/PD và công suất AP.
- [Kết quả chạy lại](joint/rerun/verification.csv) kiểm tra khả năng tái lập với cùng hai giá trị RngRun.
- [Khảo sát công suất](sensitivity/cases.csv) dùng cùng công suất danh định ở hai AP. [Bảng đối chiếu](sensitivity/joint_minus_fixed.csv) tính hiệu số giữa Joint và từng cấu hình cố định.

## Chạy lại thí nghiệm

Các script gốc dùng Linux, Python 3, pandas, matplotlib và ns-3.47 với CMake, Ninja và trình biên dịch C++. Chuẩn bị ns-3 tại ~/wifi7-research/ns-3-dev. Đặt bản sao của ba tệp trong [reference](reference/) theo bảng sau.

| Tệp | Thư mục đích tính từ ~/wifi7-research/ |
|---|---|
| wifi7-shift-r3.cc | ns-3-dev/scratch/ |
| wifi7_report32.py | Thư mục gốc ~/wifi7-research/ |
| versions.json | results/report-r3-32/ |

Cấu hình ns-3 để tạo cmake-cache/compile_commands.json và biên dịch target scratch_wifi7-shift-r3. Script build.py kiểm tra SHA-256 của hai tệp nguồn tham chiếu, tạo lại wifi7-joint.cc từ R3 và dùng cấu hình biên dịch của target này.

Chạy các lệnh sau trong thư mục joint của một bản sao thí nghiệm. Giữ cấu trúc thư mục v2 và power bên cạnh joint vì các script đọc dữ liệu đối chứng từ hai thư mục này.

```bash
python3 build.py
python3 run.py full
python3 analyze.py full
python3 chart.py
```

Script chạy mô phỏng dùng lại các lượt đã có tệp ok trong thư mục ứng với mã băm của chương trình. Để tính lại toàn bộ, dùng bản sao với thư mục runs và thư mục dữ liệu của rerun trống. Giữ các script Python trong rerun. Từ thư mục joint, chạy tiếp hai lệnh sau để kiểm tra khả năng tái lập.

```bash
python3 rerun/run.py full
python3 rerun/verify.py
```
