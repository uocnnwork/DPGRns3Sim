# Lệnh nhanh cho bản mô phỏng hiện hành U9

Hướng dẫn đầy đủ, cách đọc metric và giới hạn bằng chứng: [REPRODUCE_U9.md](calibration/three_pi/REPRODUCE_U9.md). Các lệnh N4 cũ không còn là đường chạy mặc định; input/baseline N4 vẫn được U8 đọc để so ghép seed.

## So sánh bốn cơ chế qua nhiều seed

Sửa [campaign_config.json](config/campaign_config.json) trước khi chạy:

```json
{
  "robots": [5, 10, 20],
  "seed_start": 1,
  "seed_end": 10,
  "policies": ["dpgr", "demand_only", "coverage_only", "fixed"],
  "radio_range_m": 22,
  "arena_m_by_robots": {
    "5": [28, 16],
    "10": [39.59797974644666, 22.627416997969522],
    "20": [56, 32]
  },
  "demand_interval_s": [190, 250],
  "demand_lifetime_s": 180,
  "delivery_deadline_s": 120,
  "mobility_speed_mps": [0.15, 0.25],
  "omit_source_image_ack": true,
  "output": "result/test1to10_22m"
}
```

`robots` nhận một số (`10`) hoặc danh sách các cỡ mạng (`[5, 10, 20]`). Hai mốc seed đều được tính; cấu hình mẫu gồm 3 cỡ × 10 seed × 4 cơ chế = 120 run. Để thử nhanh đặt `"robots": [5]`, `"seed_end": 1` và một thư mục `output` khác. `radio_range_m` là bán kính chung của radio/control/data. `arena_m_by_robots` đặt `[chiều rộng, chiều cao]` tính bằng mét riêng cho từng cỡ mạng; khi đổi kích thước, chương trình sinh lại vị trí khởi tạo và waypoint (5 robot giữ bố trí tương đối ban đầu). `demand_interval_s` là khoảng đều ngẫu nhiên (giây) giữa hai lần sinh nhu cầu liên tiếp của mỗi robot, mặc định 190–250 giây. `demand_lifetime_s` là thời gian tồn tại thực của nhu cầu, được ghi vào trường `deadline_ms` lịch sử của đầu vào ns-3 và tiếp tục được thuật toán dùng để quyết định hành vi, giữ chỗ, truyền và hủy nhu cầu. `delivery_deadline_s` là mốc mềm chỉ dùng để tính TDR từ trace, không thay đổi hành vi. Cần `0 < delivery_deadline_s <= demand_lifetime_s < demand_interval_s[0]` để mỗi nguồn chỉ có tối đa một nhu cầu đang mở. Đổi `delivery_deadline_s` có thể vẽ lại với `--plot-only`; đổi `demand_lifetime_s`, tần suất hoặc kích thước vùng cần mô phỏng lại, nên lưu vào thư mục `output` mới. `--plot-only` kiểm tra lifetime của mỗi job với cấu hình nhưng cho phép đổi mốc mềm. `policies` chọn tập con của bốn đối chứng, thứ tự cột luôn là DPGR, chỉ nhu cầu, chỉ vùng phủ, cụm cố định. Mỗi cỡ mạng/seed dùng cùng input quỹ đạo và nhu cầu cho mọi policy. `fixed` khóa tái cấu hình tự nguyện; `demand_only` tắt tối ưu vùng phủ định kỳ; `coverage_only` tắt thương lượng theo nhu cầu, nhưng vẫn truyền khi nguồn và đích đã ở cùng cụm. **Cả bốn cơ chế đều giữ phục hồi mất liên kết ngoài ý muốn**: phát hiện rời vùng GO hoặc timeout, quét GO còn chỗ, xin gia nhập và xác minh ứng dụng; nếu chưa thấy GO phù hợp thì tiếp tục quét. Tất cả dùng cùng mô hình radio và profile Pi; mặc định không trả ACK dữ liệu về nguồn.

Trong mô hình ns-3, địa chỉ IP–MAC của các robot được nạp vào ARP cache khi khởi tạo để tránh lỗi ARP bất đối xứng của mạng ad hoc một subnet. Việc này không tạo liên kết dữ liệu WFD: bộ kiểm vai trò và roster vẫn chặn truyền sai cụm. Đây là giả định mô phỏng; không suy ra một Client WFD chưa gia nhập có thể nhận UDP unicast trên TurtleBot 4. Sau thay đổi này, binary hash khác các run trước; `--resume` sẽ chạy lại run có hash cũ thay vì trộn kết quả.

```bash
cd /home/nguyenngocuoc/ns3-workspace/ns-allinone-3.41/ns-3.41
./ns3 build
cd scratch/DPGR
python3 scripts/run_campaign.py --resume --show
```

Nếu không có desktop, bỏ `--show`. Để chỉ vẽ lại các run đã có: `python3 scripts/run_campaign.py --plot-only --show`. Kết quả gồm `campaign_comparison.png/pdf`, `campaign_summary.json` và `campaign_per_seed.csv` trong thư mục `output`. Hình 2×2 gồm bốn chỉ số đánh giá của khóa luận: **DDR** (tỷ lệ nhu cầu giao đủ), **TDR** (tỷ lệ giao đủ đúng hạn), **MDL** (trung vị độ trễ đến đích trên nhu cầu thành công) và **ARDT** (tổng thời gian mất kết nối cộng theo robot rồi chia số robot, giây). ARDT cộng thời gian robot rời cụm, bị phân mảnh và Client ngoài vùng phủ GO; khi nhiều robot mất kết nối đồng thời, thời gian của từng robot đều được tính. Trục ngang là số robot; bốn cột lần lượt xanh lá/đỏ/vàng/xanh dương cho DPGR/chỉ nhu cầu/chỉ vùng phủ/cụm cố định. Mỗi cột biểu diễn trung bình qua seed, thanh sai số là **giá trị nhỏ nhất–lớn nhất**, không phải khoảng tin cậy. Sự kiện giao dữ liệu dùng `received_at_ms` của đích, không dùng ACK về nguồn.

Runner cũng tạo `campaign_intergroup_comparison.png/pdf` và `campaign_intergroup_summary.json`. Hình này có DDR và MDL cho những nhu cầu mà **nguồn và đích thuộc hai GO khác nhau đúng lúc `JOB_RELEASE` ở từng đối chứng**. Robot chưa thuộc cụm được thống kê riêng, không gán nhầm thành ngoại cụm. Do tái phân cụm, tập nhu cầu và mẫu số DDR có thể khác nhau giữa bốn đối chứng. Trên ô DDR, một đường màu đen dùng trục phải, nối các điểm đặt tại từng cột đối chứng để biểu diễn số nhu cầu ngoại cụm trung bình mỗi seed của chính đối chứng đó. Cột và thanh sai số vẫn là trung bình và min–max qua seed. `mobility_speed_mps` là khoảng tốc độ đều ngẫu nhiên `[min, max]` m/s của từng waypoint; đổi giá trị này phải mô phỏng lại, không áp dụng được cho `--plot-only` với dữ liệu cũ.

## Một run để phát lại chi tiết

`--seeds` nhận cả seed ngoài tập N4 đã khóa, ví dụ `200`. Runner sẽ tạo input ngẫu nhiên có thể tái lập trong thư mục output và ghi `input_kind=generated_exploratory` vào `report.json`; seed này không có đối chứng N4 ghép cặp. Với 10 robot, dùng `--sizes 10 --seeds 200` và đặt `RUN=<out>/n10_s200/new_full` trước các lệnh replay/vẽ bên dưới.

```bash
cd /home/nguyenngocuoc/ns3-workspace/ns-allinone-3.41/ns-3.41
./ns3 build
cd scratch/DPGR

# Một run 5 robot/2 GO, hai luồng nhu cầu và vùng phủ, không trả ACK ảnh về nguồn.
python3 calibration/three_pi/run_u8.py \
  --sizes 5 --seeds 101 --policies new_full --omit-source-image-ack \
  --out result/u9-demo-noack

RUN=result/u9-demo-noack/n5_s101/new_full
# Kiểm trace và xem trạng thái mạng.
python3 scripts/replay_window.py \
  "$RUN/run" --validate
python3 scripts/phase_d_replay.py \
  "$RUN/run" --window --range-m 22 --speed 5
# Mở hai cửa sổ biểu đồ Python và lưu PNG/PDF. Bỏ --show khi chạy không có desktop.
python3 scripts/plot_single_run.py \
  "$RUN" --show
python3 -m json.tool \
  "$RUN/figures/delivery_u9.json"
```

Bảng và hình toàn campaign đã sinh: [summary.md](calibration/three_pi/evidence_u8_sim/summary.md), [paired.png](calibration/three_pi/evidence_u8_sim/paired.png), [sensitivity](calibration/three_pi/evidence_u8_sensitivity/summary.md). Chạy lại toàn campaign và đối chứng theo [REPRODUCE_U9.md](calibration/three_pi/REPRODUCE_U9.md). `--range-m` trong replay chỉ điều chỉnh vòng phủ hiển thị; nó không sửa trace hoặc cấu hình đã dùng khi mô phỏng.
