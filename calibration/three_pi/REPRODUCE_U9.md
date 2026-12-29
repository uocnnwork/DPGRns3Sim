# Tái lập bản DPGR U9 (ns-3, Pi-informed)

Các lệnh dưới chạy từ project `scratch/DPGR` trong cây ns-3.41 của repository này. Cần ns-3.41 đã cấu hình CMake, Python 3 và `matplotlib` để sinh hình. Dữ liệu Pi, workload N4 và baseline N4 đã nằm trong project; chạy mô phỏng không cần SSH hay TurtleBot 4. Xem [phương pháp và giới hạn](../../archive/p6/role_dynamic/integrated/U9_METHOD_AND_LIMITS.md) trước khi diễn giải kết quả.

```bash
cd /home/nguyenngocuoc/ns3-workspace/ns-allinone-3.41/ns-3.41
./ns3 build
cd scratch/DPGR
```

## Một run 5 robot/2 GO, hai luồng cùng hoạt động

Lệnh dưới dùng **input N4 đã khóa** cho 5 robot/2 GO, seed 101, 900 giây mô phỏng. Robot tự có mục tiêu di chuyển và nhu cầu ảnh riêng; GO chỉ thấy nhu cầu/STATUS/snapshot khi gói tới. `run_u8.py` tự kiểm hash input, profile, N0 và audit, rồi ghi trace nén. Tập seed đã khóa là 101–105 với 5 robot, 101–103 với 10 hoặc 20 robot. Seed khác, chẳng hạn `--sizes 10 --seeds 200`, được tạo từ cùng bộ sinh đầu vào N4 và lưu tại `<out>/n10_s200/input`; `report.json` ghi `input_kind=generated_exploratory`. Có thể phát lại và vẽ lượt đó, nhưng không dùng nó làm cặp so sánh với baseline N4 đã khóa.

```bash
python3 calibration/three_pi/run_u8.py \
  --sizes 5 --seeds 101 --policies new_full \
  --out /tmp/dpgr-u9-demo

python3 scripts/replay_window.py \
  /tmp/dpgr-u9-demo/n5_s101/new_full/run --validate

# Cửa sổ phát lại tương tác; yêu cầu desktop/Tkinter.
python3 scripts/phase_d_replay.py \
  /tmp/dpgr-u9-demo/n5_s101/new_full/run --window --range-m 22 --speed 5

# Hoặc xuất HTML offline, không cần giao diện đồ họa lúc tạo.
python3 scripts/phase_d_replay.py \
  /tmp/dpgr-u9-demo/n5_s101/new_full/run \
  --out /tmp/dpgr-u9-demo/replay.html
```

Mốc đích nhận đủ ảnh nằm ở cột `received_at_ms` trong `run-jobs.csv`. `run-u7-lifecycle.csv` lưu các sự kiện giao dịch. `report.json` và `run-u7-metrics.json` lưu kiểm toán và chỉ số ACK của chiến dịch U8 đã khóa.

Để vẽ kết quả của một lượt đã lưu, chạy:

```bash
python3 scripts/plot_single_run.py \
  /tmp/dpgr-u9-demo/n5_s101/new_full --show
```

`--show` mở hai cửa sổ Matplotlib có thanh công cụ phóng to và di chuyển. Cần desktop và Tkinter. Bỏ `--show` nếu chỉ muốn lưu hình hoặc đang chạy qua SSH không có màn hình đồ họa.

Thư mục `figures/` chứa `tong_quan_u9.png/pdf`, `dien_bien_u9.png/pdf` và `delivery_u9.json`. Một nhu cầu được tính đã giao ngay khi đích nhận đủ ảnh, kể cả khi không có ACK ở nguồn hoặc mốc nhận vượt deadline. Độ trễ là `received_at_ms - release_ms`, từ lúc ảnh sẵn sàng đến khi đích nhận đủ. p50/p95 tính trên mọi ảnh nhận đủ. Nhu cầu chưa nhận đủ được chia theo deadline đã qua hay chưa tại cuối mô phỏng. Có thể dùng `--out` để chọn vị trí lưu. Nhóm “Không gắn giao dịch” gồm các nhu cầu U7 ghi case 0.

## Campaign, đối chứng và độ nhạy

Để khảo sát chế độ giảm ACK ảnh, thêm `--omit-source-image-ack` vào lệnh `run_u8.py` và chọn `--out` riêng, như [lệnh chạy nhanh](../../run.md). Nguồn dùng danh sách thành viên hiện có để phát một lượt khi đích cùng cụm và giữ nguyên ACK Wi-Fi MAC. Với đích là Client, GO vẫn nhận thông báo hoàn tất để nhả khóa dữ liệu. Với relay, giữ ACK bàn giao custody và bỏ thông báo giao xong gửi về relay. SD và xác nhận JOIN vẫn hoạt động. Một lượt gửi thiếu mảnh được tính là chưa giao, vì chế độ này không thử lại cả ảnh bằng ACK ứng dụng. Dùng `figures/delivery_u9.json` để đọc tỷ lệ giao, không dùng tỷ lệ ACK trong báo cáo tương thích U8.

Các lệnh tái lập bên dưới thuộc gói U8 lịch sử. Để tái lập đúng các hash đã khóa, dùng binary và nguồn của lần chốt U8. Binary sau khi bổ sung cờ giảm ACK có hash mới.

Đây là gói số liệu U8 đã chốt: 5 robot × 5 seed, 10/20 robot × 3 seed, ba policy mới trên cùng input mỗi seed, tổng 33 run. Baseline N4 cũ được **đọc lại** từ report và trace khóa trước đó; không tự chạy lại N4. Dùng `--resume` khi binary, profile và input không đổi. Nếu vừa sửa C++/binary, runner sẽ chạy lại các report không còn cùng hash. Các run 20 robot tốn thời gian và trace lớn; không dùng lệnh campaign cho một kiểm tra nhanh.

```bash
python3 archive/p6/role_dynamic/integrated/verify_u8_matrix.py
python3 calibration/three_pi/run_u8.py --resume
python3 calibration/three_pi/analyze_u8.py

python3 calibration/three_pi/run_u8_sensitivity.py --resume
python3 calibration/three_pi/analyze_u8_sensitivity.py

python3 calibration/three_pi/run_u8_static.py
python3 calibration/three_pi/finalize_u8.py
python3 calibration/three_pi/verify_u9_release.py
python3 calibration/three_pi/finalize_u9.py
```

`analyze_u8.py` tạo [summary.md](evidence_u8_sim/summary.md), [paired.csv](evidence_u8_sim/paired.csv), [analysis.json](evidence_u8_sim/analysis.json) và [paired.png](evidence_u8_sim/paired.png). So sánh dùng **seed ghép cặp**, không coi mỗi job/gói là một mẫu độc lập. `run_u8_sensitivity.py` chỉ thêm 7 mức stress mới × 3 seed 5 robot; bảng N5 cũ được giữ ở [N5_STATUS.md](N5_STATUS.md). Hồi quy tĩnh U8 đọc hai holdout Pi đã khóa và **không** fit lại profile. [U8_RESULT.md](../../archive/p6/role_dynamic/integrated/U8_RESULT.md) giải thích cả ca bất lợi và residual Pi–ns-3.

`finalize_u8.py` thất bại nếu thiếu một trong 33 report chính, 21 sensitivity, kiểm chức năng hoặc hồi quy Pi, nếu hash binary/profile không thống nhất, hoặc có vi phạm audit. Nó tạo [manifest](evidence_u8_sim/U8_RELEASE_MANIFEST.json) chứa hash report/hình/bảng/source. `verify_u9_release.py` chạy lại seed 101 của 5 robot vào thư mục tạm, so SHA-256 bốn trace then chốt, metric, audit và thử replay. Kết quả kiểm nằm ở `evidence_u8_sim/U9_REPRO_CHECK.json`.

`finalize_u9.py` đối chiếu lại mọi hash trong manifest U8, kiểm các liên kết Markdown nội bộ, bổ sung hash tài liệu U9, binary hiện tại, profile, N0, 11 báo cáo N4 đối chứng, hai lock/score holdout và bảng provenance Pi vào [U9_RELEASE_MANIFEST.json](U9_RELEASE_MANIFEST.json). Chạy nó **sau cùng** nếu sửa tài liệu hoặc biểu đồ, để hash gói kết quả đúng với nội dung hiện tại.

## Dữ liệu, giới hạn và cách kiểm bằng tay

Mỗi `n{N}_s{seed}/{policy}/` có `report.json`, `run-manifest.json`, job/summary/violation CSV và trace `events/packets/motion/state/series/robots` nén `.csv.gz`; replay và bộ phân tích đọc trực tiếp file nén. Không sửa input trong `evidence_n4_sim/*/input` hoặc profile `fits/three_pi_direct_minimal_idle_v1.json` nếu muốn tái lập cùng run. `--out` tới thư mục mới giúp giữ nguyên bằng chứng đã chốt.

Gói này chứng minh một mô hình ns-3 tự vận hành phân tán, có case 1–5, hai luồng quyết định và bất biến kiểm được. Nó **không** chứng minh WFD MAC/SD thực hỗ trợ mọi nhánh, không có số đo camera/mobility TurtleBot 4, không có Pi cho case 3/4 và chưa có khoảng tin cậy hiệu năng phần cứng ở quy mô 5–20 robot. Bán kính 22 m và các mức stress độ nhạy là giả định mô phỏng. N4 và U8 khác binary/mô hình thương lượng, vì thế chỉ có thể so kết quả trong điều kiện đã ghi, không quy mọi khác biệt cho một thành phần duy nhất.
