# Phân tích Kết quả Kịch bản S3 (Fluctuating Multi-Phase Traffic)

## 1. Cấu hình thực nghiệm
- **Thời gian mô phỏng:** `15.0 s` (thời gian phát lưu lượng thực tế `14.0 s`, từ $t = 1.0\text{ s}$ đến $t = 15.0\text{ s}$).
- **Diễn biến lưu lượng 3 pha:**
  1. **Pha 1 ($t = 1.0\text{--}5.0\text{ s}$):** Tải nền nhẹ (`interval = 1.0 ms` cho cả hai BSS).
  2. **Pha 2 ($t = 5.0\text{--}10.0\text{ s}$):** Bùng phát lưu lượng theo 3 dạng: chuyển tải (`Switch_0.35ms`, `Switch_0.25ms`), xung tải đồng thời (`BothPulse_0.35ms`), và xung tải cực đại đơn kênh (`SpikeRelax_0.20ms`).
  3. **Pha 3 ($t = 10.0\text{--}15.0\text{ s}$):** Đảo chiều tải sang BSS 2 (với `Switch`) hoặc hạ tải về mức trung bình/tải nền (`BothPulse`, `SpikeRelax`).
- **Hai cấu hình khoảng cách đối chứng:** Mật độ dày (`apDistance = 35 m`) và khoảng cách trung bình (`apDistance = 55 m`).

## 2. Nhận xét chính
1. **Bảo vệ QoS tuyệt đối tại mật độ dày (`35 m`) qua mọi pha chuyển tải:**
   - Baseline 2 (`-62 dBm`) gây xung đột đồng kênh nặng khi lưu lượng chuyển dịch giữa các BSS, làm thông lượng giảm tới **13.97 Mbps** (`88.05` vs `102.02 Mbps` ở ca `Switch_0.25ms`), mất gói tăng gấp **6.4 lần** (`15.82%` vs `2.46%`) và độ trễ tăng lên **550.64 ms**.
   - Baseline 3 (chỉ dựa vào độ trễ) phản ứng dao động từng giây khi tải chuyển pha, đẩy độ trễ trung bình lên **60.79 ms** ở ca `Switch_0.35ms`.
   - **Baseline 4 (Đề xuất)** nhờ cơ chế xác nhận 2 cửa sổ và `ROLLBACK` tự động giữ ngưỡng ở mức an toàn `-82 dBm`, đạt hiệu năng ngang bằng Baseline 1 trên toàn bộ 4/4 ca (**102.02 Mbps** ở `Switch_0.25ms`; độ trễ **3.55 ms** và mất gói **0.02%** ở `Switch_0.35ms`).

2. **Khai thác hiệu quả Spatial Reuse tại khoảng cách trung bình (`55 m`):**
   - Baseline 1 (`-82 dBm`) kẹt hàng đợi ở các pha xung tải, mất gói lên tới **25.95%** (`SpikeRelax_0.20ms`) và **12.96%** (`Switch_0.25ms`).
   - **Baseline 4** vượt qua Baseline 1 trên toàn bộ 4/4 ca: tăng thông lượng tới **+3.31 Mbps** (`94.35` vs `91.04 Mbps` ở `Switch_0.25ms`), giảm mất gói ở `SpikeRelax_0.20ms` từ **25.95%** xuống **22.37%**, và giảm hơn một nửa độ trễ ở `BothPulse_0.35ms` (**81.86 ms** so với **167.08 ms**).

3. **Tính nhất quán tổng thể qua cả 3 kịch bản (S1, S2, S3):**
   - Trong khi các ngưỡng cố định (`-82 dBm` hoặc `-62 dBm`) chỉ tối ưu ở một mật độ triển khai nhất định và sụp đổ ở mật độ còn lại, Baseline 4 là phương pháp duy nhất duy trì độ ổn định cao, không gây nhiễu chéo khi chuyển tải và tự động thích nghi trên cả `35 m` lẫn `55 m` mà không cần cấu hình trước.
