# Tối ưu thích nghi cho mạng Wi-Fi 7 với yêu cầu chất lượng dịch vụ

Hai điểm truy cập Wi-Fi (AP) dùng chung kênh để gửi dữ liệu xuống sáu thiết bị. Khi AP1 nghe thấy AP2 đang truyền, AP1 nên chờ hay tiếp tục tranh quyền phát? Chờ quá lâu khiến gói tích lại trong hàng đợi. Nếu hai AP phát đồng thời và gây nhiễu cho nhau tại máy thu, gói có thể phải truyền lại.

Đồ án đánh giá **Joint**, bộ điều khiển phối hợp ngưỡng phát hiện tín hiệu từ mạng lân cận (OBSS/PD) và công suất phát của hai AP. Mục tiêu là giảm độ trễ và tỷ lệ mất gói trong khi duy trì tốc độ dữ liệu ứng dụng nhận được.

## Mô hình hai mạng dùng chung kênh

Mỗi AP cùng ba thiết bị đầu cuối (STA) tạo thành một nhóm dịch vụ cơ bản (BSS). Hai nhóm có BSS Color khác nhau để thiết bị nhận biết khung đến từ mạng bên cạnh.

```text
       BSS 1                               BSS 2
        AP1  ······· 35 m hoặc 55 m ······· AP2
         │                                   │
  ┌──────┼──────┐                     ┌──────┼──────┐
  │      │      │                     │      │      │
STA1   STA2   STA3                  STA4   STA5   STA6
```

Hai AP cách nhau 35 m hoặc 55 m. Mỗi AP gửi dữ liệu xuống ba STA trong BSS của mình.

| Thành phần | Cấu hình mô phỏng |
|---|---|
| Nền tảng | ns-3.47, Wi-Fi 7 (IEEE 802.11be) đơn liên kết |
| Kênh chung | Kênh 36, băng tần 5 GHz, độ rộng 20 MHz |
| Vị trí | Các thiết bị đứng yên trong mỗi lượt chạy |
| Lưu lượng | UDP đường xuống, 1.024 byte mỗi gói ứng dụng |
| Kịch bản tải | 8 tải ổn định (S1), 5 tải tăng đột ngột (S2), 5 tải biến động (S3) |

## Joint điều khiển hai AP như thế nào?

**Ngưỡng OBSS/PD** ảnh hưởng đến việc thiết bị có thể bỏ qua một lần truyền của BSS khác để tiếp tục tranh quyền sử dụng kênh hay phải chờ. Ví dụ, tín hiệu −75 dBm mạnh hơn ngưỡng −82 dBm nhưng yếu hơn ngưỡng −62 dBm. Với ngưỡng −62 dBm, thiết bị có thêm cơ hội truyền đồng thời. **Công suất phát** ảnh hưởng đến cả tín hiệu tại máy nhận của mình và nhiễu tại máy nhận bên cạnh.

1. **Đầu phiên**, hai AP dùng công suất 16,02 dBm và hai BSS đặt OBSS/PD ở −82 dBm. Joint đo mức tín hiệu nhận được từ BSS khác (RSSI) và giữ giá trị đại diện này trong suốt phiên.
2. **Mỗi 200 ms**, Joint so sánh tải gửi vào, tốc độ nhận dữ liệu, độ trễ và mức sử dụng hàng đợi của hai BSS.
3. **Theo điều kiện quan sát được**, Joint đặt công suất danh định cho từng AP và cập nhật ngưỡng OBSS/PD cho cả AP lẫn STA của mỗi BSS.

| Điều kiện | Công suất danh định của hai AP | OBSS/PD của hai BSS |
|---|---|---|
| Tín hiệu mạng bên cạnh mạnh (RSSI ≥ −78 dBm) | 20 và 20 dBm | −82 dBm |
| Tín hiệu yếu hơn, chưa cần ưu tiên BSS nào | 13 và 13 dBm | −62 dBm |
| Tín hiệu yếu hơn, một BSS tải cao cần ưu tiên | 20 dBm cho AP tải cao, 13 dBm cho AP tải thấp | −82 dBm |
| BSS tải thấp bị suy giảm dịch vụ kéo dài trong chế độ ưu tiên | 20 và 20 dBm | −82 dBm |

Mốc −78 dBm dùng để phân loại RSSI ban đầu. Trong các lượt đã chạy, Joint đo được khoảng −75,46 dBm ở 35 m và −81,11 dBm ở 55 m. Bộ điều khiển chọn chế độ dựa trên tín hiệu đo được và tình trạng tải. Khoảng cách giữa hai AP chỉ là tham số bố trí thí nghiệm.

## Kết quả mô phỏng

Ba phương pháp đối chứng dùng công suất AP mặc định 16,02 dBm. B1 và B2 giữ ngưỡng cố định, còn B3 thay đổi ngưỡng theo độ trễ. Mỗi phương pháp chạy 18 kịch bản × 2 khoảng cách × 2 giá trị `RngRun` (1 và 2), tổng cộng 72 lượt.

**Goodput** là tốc độ dữ liệu hữu ích mà các ứng dụng nhận được. **P95** là mức trễ mà 95% số gói nhận được có độ trễ thấp hơn hoặc bằng trong một lượt. Bảng lấy trung bình từng chỉ số trên 72 lượt.

| Phương pháp | Goodput (Mbps) | Trễ trung bình (ms) | P95 (ms) | Mất gói (%) |
|---|---:|---:|---:|---:|
| B1, cố định −82 dBm | 84,76 | 231,98 | 575,74 | 8,99 |
| B2, cố định −62 dBm | 83,24 | 252,72 | 597,15 | 10,10 |
| B3, điều chỉnh theo độ trễ | 85,92 | 214,28 | 538,44 | 7,76 |
| Joint | 88,96 | 164,11 | 352,49 | 5,05 |

So với B3, Joint giảm P95 trung bình từ 538,44 xuống 352,49 ms và giảm tỷ lệ mất gói từ 7,76% xuống 5,05%. Các số liệu phản ánh hai bố trí tĩnh đã thử với hai giá trị `RngRun`.

[Bảng theo từng kịch bản](experiments/2ap/joint/full_means.csv) so sánh **Joint** với B1, B2 và B3. Bảng cũng lưu kết quả của hai thuật toán trước đây (R3 và RSSI-QoS V2) để đối chiếu. [Khảo sát công suất](experiments/2ap/sensitivity/overall.csv) tổng hợp 22 cấu hình cố định với hai ngưỡng OBSS/PD và 11 mức công suất từ 10 đến 20 dBm.

## Mã nguồn và dữ liệu

- [Mã mô phỏng](experiments/2ap/joint/wifi7-joint.cc) thiết lập mạng và thu thập số liệu. [Bộ điều khiển Joint](experiments/2ap/joint/joint.h) quy định cách chọn chế độ.
- [Thí nghiệm Joint](experiments/2ap/README.md) gồm mã mô phỏng, cấu hình chạy, dữ liệu từng lượt và cách kiểm tra kết quả.
- [Mô hình hai BSS ban đầu](simulations/wifi7-two-bss.cc) dùng cho các thí nghiệm OBSS/PD trước Joint. Để chạy mô hình này, chép tệp vào thư mục scratch của ns-3 rồi chạy `./ns3 run scratch/wifi7-two-bss` từ thư mục gốc ns-3.
- [Các script phân tích](analysis/) và [kết quả ban đầu](results/) được lưu theo nhóm thí nghiệm, gồm tải ổn định (S1), tải tăng đột ngột (S2) và tải biến động (S3).
