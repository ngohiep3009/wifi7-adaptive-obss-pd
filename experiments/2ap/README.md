# Joint trên mô hình Wi-Fi 7 hai AP

Đọc bảng tổng hợp trong [results.txt](joint/results.txt), [so sánh từng trường hợp](joint/full_means.csv) và [biểu đồ P95](joint/P95.png). Thuật toán nằm ở [joint.h](joint/joint.h), phần tích hợp ns-3 ở [wifi7-joint.cc](joint/wifi7-joint.cc).

18 trường hợp × 2 khoảng cách (35 và 55 m) × 2 RngRun = 72 lượt Joint. Kết quả gốc từng lượt gồm nhật ký, trace điều khiển, FlowMonitor XML và bảng QoS trong joint/runs. Thư mục joint/rerun chứa lần chạy kiểm chứng cùng RngRun và verification.csv. Bảng sensitivity/overall.csv đối chiếu 22 cấu hình cố định. Đây là mô hình đơn liên kết.

Các script lịch sử dùng thư mục ~/wifi7-research với ns-3-dev đã cấu hình và biên dịch target scratch_wifi7-shift-r3 bằng Ninja. Thư mục reference chứa các đầu vào cần đặt tại ~/wifi7-research/wifi7_report32.py, ~/wifi7-research/ns-3-dev/scratch/wifi7-shift-r3.cc và ~/wifi7-research/results/report-r3-32/versions.json tương ứng. Các bản tổng hợp V2 và power dùng cho đối chiếu được đặt cạnh joint.

Trên môi trường đã cấu hình, chạy từ thư mục joint:

    python3 build.py
    python3 run.py full
    python3 analyze.py full

Run sử dụng lại kết quả có dấu ok. Để chạy một lần độc lập hãy dùng bản sao thư mục thí nghiệm có thư mục đầu ra trống. Binary và object lưu kèm là sản phẩm của môi trường ban đầu. Có thể đọc toàn bộ CSV trực tiếp mà không cần cài ns-3.
