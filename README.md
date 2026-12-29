# Tối ưu thích nghi cho mạng Wi-Fi 7 với yêu cầu chất lượng dịch vụ

Đồ án khảo sát cách điều chỉnh ngưỡng OBSS/PD và công suất phát của AP khi hai BSS dùng chung kênh. Mục tiêu là giảm độ trễ và tỷ lệ mất gói trong khi duy trì goodput của ứng dụng.

## Mô hình

Mô phỏng dùng ns-3.47 với IEEE 802.11be đơn liên kết. Hai AP cách nhau 35 m hoặc 55 m, cùng dùng kênh 36 ở băng tần 5 GHz, độ rộng 20 MHz. Mỗi AP gửi lưu lượng UDP xuống ba STA. Hai BSS có BSS Color khác nhau.

Bộ điều khiển [Joint](experiments/2ap/joint/joint.h) dùng RSSI liên BSS ở đầu phiên để phân loại điều kiện truyền. Cứ 200 ms, bộ điều khiển xét tải, goodput, độ trễ và hàng đợi để chọn công suất danh định của từng AP và ngưỡng OBSS/PD cho các thiết bị trong hai BSS.

## Kết quả mô phỏng

Mỗi phương pháp được đánh giá trên 18 kịch bản tải ở hai khoảng cách, với RngRun 1 và 2. Bảng trình bày trung bình của 72 lượt cho mỗi phương pháp. Cột P95 là trung bình các phân vị 95 của từng lượt.

| Phương pháp | Goodput (Mbps) | Trễ trung bình (ms) | P95 (ms) | Mất gói (%) |
|---|---:|---:|---:|---:|
| B1, cố định −82 dBm | 84,76 | 231,98 | 575,74 | 8,99 |
| B2, cố định −62 dBm | 83,24 | 252,72 | 597,15 | 10,10 |
| B3, điều chỉnh theo độ trễ | 85,92 | 214,28 | 538,44 | 7,76 |
| Joint | 88,96 | 164,11 | 352,49 | 5,05 |

[Bảng theo từng kịch bản](experiments/2ap/joint/full_means.csv) gồm cả hai phiên bản R3 và V2. [Khảo sát công suất](experiments/2ap/sensitivity/overall.csv) tổng hợp 22 cấu hình cố định với hai ngưỡng OBSS/PD và 11 mức công suất từ 10 đến 20 dBm.

## Mã nguồn và dữ liệu

- [Thí nghiệm Joint](experiments/2ap/README.md) gồm mã mô phỏng, cấu hình chạy, dữ liệu từng lượt và cách kiểm tra kết quả.
- [Mô hình hai BSS ban đầu](simulations/wifi7-two-bss.cc) dùng cho các thí nghiệm OBSS/PD trước Joint. Để chạy mô hình này, chép tệp vào thư mục scratch của ns-3 rồi chạy `./ns3 run scratch/wifi7-two-bss` từ thư mục gốc ns-3.
- [Các script phân tích](analysis/) và [kết quả ban đầu](results/) được lưu theo nhóm thí nghiệm, gồm tải ổn định (S1), tải tăng đột ngột (S2) và tải biến động (S3).
