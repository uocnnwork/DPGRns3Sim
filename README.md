# DPGR — mạng robot tái phân cụm theo di chuyển và nhu cầu dữ liệu

Thư mục này chứa nghiên cứu và mô phỏng ns-3 cho mạng robot có topology thay đổi. **Bản mô phỏng hiện hành là U9**, dùng engine ở [`src/`](src/), profile đo từ ba Pi và workload N4 đã khóa. Từng robot có nhu cầu di chuyển/dữ liệu riêng; GO quan sát gói đã nhận, trao đổi SD trực tiếp, xét nguồn chuyển/đích chuyển/relay mang ảnh hoặc HOLD, đồng thời tối ưu vùng phủ. Đây là mô hình ns-3 Pi-informed với WFD ở mức logic/giao thức, chưa phải Wi-Fi Direct native hay chứng minh vận hành trên TurtleBot 4.

Để **chạy chiến dịch, phát lại và xem thống kê**, dùng [run.md](run.md); quy trình U9 chi tiết ở [REPRODUCE_U9.md](calibration/three_pi/REPRODUCE_U9.md). [Phương pháp và giới hạn](archive/p6/role_dynamic/integrated/U9_METHOD_AND_LIMITS.md) giải thích chính xác giả định radio, case, metric và phần nào được đo trên Pi. [Kết quả U8](archive/p6/role_dynamic/integrated/U8_RESULT.md), [bảng/hình ghép seed](calibration/three_pi/evidence_u8_sim/summary.md) và [manifest U9](calibration/three_pi/U9_RELEASE_MANIFEST.json) được giữ làm chứng cứ trước khi tái cấu trúc. Manifest này chứa hash cây nguồn cũ; muốn phát hành kết quả mới cần chạy lại chiến dịch và tạo manifest mới.

## Bắt đầu từ đâu

| Phần | Vai trò | Điểm vào |
|---|---|---|
| [`src/`](src/) | Engine C++ DPGR được build mặc định | `engine.cc`, `components/` |
| [`config/`](config/) | Cấu hình chiến dịch và profile Pi danh định | `campaign_config.json` |
| [`result/`](result/README.md) | Kết quả chiến dịch mới | `campaign/` mặc định |
| [`scripts/`](scripts/) | Chạy bốn đối chứng, replay và vẽ số liệu | `run_campaign.py`, `phase_d_replay.py`, `plot_single_run.py` |
| [`calibration/three_pi/REPRODUCE_U9.md`](calibration/three_pi/REPRODUCE_U9.md) | Chạy một run, replay, thống kê, campaign U8 và kiểm tái lập U9 | `run_u8.py`, `analyze_u8.py`, `verify_u9_release.py` |
| [`archive/`](archive/README.md) | Tài liệu và chiến dịch pha A–D lịch sử; liên kết tương thích tới mã hiện hành | `run_phase_d.py`, `reproduce_phase_d.py` |
| [`archive/p6/multi_agent/`](archive/p6/multi_agent/README.md) | Nhánh đối chứng trước engine tích hợp; ba policy, 52 ca ghép cặp và biểu đồ | `multi_robot_network.cc`, `run_campaign.py`, `report.json` |
| [`archive/p6/scenarios/`](archive/p6/scenarios/README.md) | Kiểm các nhánh chuyển cụm AP/STA của mô hình một robot | `scenario_network.cc`, `verify_scenarios.py` |
| [`archive/p6/preview/`](archive/p6/preview/README.md) | Xem trước chuỗi giao thức và lỗi phục hồi | `integrated_preview.cc`, `run_preview.py` |
| [`archive/p6/datapath/`](archive/p6/datapath/README.md) | Kiểm đường truyền AP/STA một radio | `wifi_datapath.cc`, `verify_p6.py`, `results.json` |
| [`archive/p5/`](archive/p5/README.md) | Lõi policy và khảo sát thời điểm từ giai đoạn trước | `policy_core.h`, `verify_p5.py` |
| [`archive/p0/`–`archive/p4/`](KEHOACH0611.md) | Hợp đồng workload, bằng chứng Pi và checkpoint | README từng giai đoạn |

Mặc định CMake **chỉ build engine tích hợp hiện tại**; đặt `-DDPGR_BUILD_LEGACY=ON` khi cần tái lập các executable P5/P6 cũ. Từ gốc `ns-3.41`, build engine bằng `./ns3 build`. Từ `scratch/DPGR`, chạy một seed hoặc toàn campaign theo [lệnh hiện hành](run.md). `verify_u9_release.py` dành cho gói hash U9 đã khóa trước lần chuyển mã; `reproduce_phase_d.py` chỉ phát lại kết quả pha D lịch sử. [Kế hoạch P0–P11](KEHOACH0611.md) ghi các gate giai đoạn đầu.

[Timeline cải tiến GO relay SD và chọn thời điểm chuyển](docs/design-history/ROADMAP_GO_SD_RELAY_AND_HANDOVER_SCHEDULING.md) chia công việc T0–T8 từ cổng khả thi trên Pi, mô phỏng định danh/relay, tối ưu thời điểm chuyển đến kiểm tra trên 5 TurtleBot 4 và hiệu chuẩn lại ns‑3.

[Thiết kế mở rộng chọn vai GO động](docs/design-history/DYNAMIC_GO_ROLE_RECONFIGURATION.md) mô tả cách tách/gộp nhóm, thay GO, chọn vai theo vùng phủ và nhu cầu dữ liệu, cùng điều kiện an toàn một radio. Đây là đề xuất sau T6; vai trò trong mã T6 hiện vẫn cố định.

[Checkpoint R0a vai GO động](archive/p6/role_dynamic/README.md) đã khóa T6 và kiểm trace nhu cầu độc lập vai (18 trace, 36 replay). [R0b chọn giờ chuyển](archive/p6/role_dynamic/r0b/README.md) đã chạy 141 lượt ghép cặp. [R1 engine phân tán](archive/p6/role_dynamic/r1/README.md) đã kiểm 27 lượt promotion/demotion: mỗi robot tự sinh job và gửi nhu cầu qua gói, GO quyết định từ quan sát nhận được. [R2 chọn KEEP/REASSIGN/ADD_GO](archive/p6/role_dynamic/r2/README.md) đã kiểm 45 lượt chức năng. [R3 thay/hạ GO và bảo vệ relay](archive/p6/role_dynamic/r3/README.md) đã kiểm 51 lượt chức năng, gồm verify trước hạ GO, partial, lock và đường A–B–S. [R4](archive/p6/role_dynamic/r4/REPORT_R4.md) đã đánh giá 348 run trên sáu policy, ghi rõ các ca đổi vai không đem lại lợi ích. R5 phần cứng vẫn mở tại [timeline §9](docs/design-history/DYNAMIC_GO_ROLE_RECONFIGURATION.md#9-timeline-triển-khai-chi-tiết-và-checkpoint).

[Khảo sát mở rộng GO động](docs/design-history/DYNAMIC_GO_RESEARCH_REVIEW.md) đối chiếu thêm dynamic clustering, GO handover, topology theo luồng dữ liệu, ANN và giao tiếp gián đoạn; ghi rõ mức chứng cứ và các thay đổi thiết kế ngày 08-11-2026.

[Engine tích hợp sau R4](archive/p6/role_dynamic/integrated/README.md) đã đạt I0–I2/Gate A, I3–I7/Gate B và kiểm chức năng pha C trong ns-3: hồi quy R2/R3, đối chứng B0–B5, nhu cầu riêng từng robot, relay GO control/data, chọn vai theo cache phân tán và thương lượng slot. Pha D có [báo cáo cuối](archive/p6/role_dynamic/integrated/PHASE_D_RESULTS_V2.md): I0–I15/Gate D PASS trong mô hình ns-3 với 5.328 run, 52 fault/fuzz và 90 ca đối chiếu binary; các ca kém baseline được công bố. C chưa chứng minh vượt trội Pareto; Wi-Fi Direct/TurtleBot 4 vẫn phải xác minh ở R5.

## Nguồn gốc và kết quả cũ

`legacy/mobility_cluster/`, `tools/` và `tests/` là mô hình **mobility_cluster trước P6**. Chúng vẫn được giữ vì checkpoint P0/P5, đối chứng và traceability tham chiếu trực tiếp đến mã/hash này; chúng không phải implementation của policy `joint` nhiều robot. Các tài liệu tương ứng là [thiết kế cũ](docs/legacy-mobility/MOBILITY_CLUSTER_PROPOSAL.md), [protocol](docs/legacy-mobility/MOBILITY_STUDY_PROTOCOL.md), [đối chứng](docs/legacy-mobility/REACTIVE_BASELINE.md), [kết quả](docs/legacy-mobility/REACTIVE_BASELINE_RESULTS.md). Bản thảo TeX cũ ở [docs/archive](docs/archive/main.before_journal_revision_2026-11-10.tex); khóa luận hiện được quản lý ngoài project mô phỏng. Khi cần kiểm mô hình cũ, build target `scratch_DPGR_dpgr` và chạy `python3 -B -m unittest discover -s tests -v`.

Các trace số lượng lớn dưới `out/` là sản phẩm sinh ra của khảo sát cũ; **11.294 tệp** đã được lưu trong bản nén ngoài cây nguồn `~/Documents/Codex/DPGR-legacy-out-2026-11-08.tar.gz` (SHA-256 `80956bcaf9957e0f94bd95fea6f2cb508e5a482a9eac1e4c7a9b659ceacccac9`). `out/` và `__pycache__/` được bỏ qua bởi Git và có thể tạo lại. Bằng chứng P0–P6 có manifest/checkpoint riêng vẫn ở thư mục giai đoạn tương ứng.

## Ranh giới kết luận

Engine tích hợp dùng 802.11a ad hoc và GO/WFD logic ở ứng dụng. Thời gian SD trực tiếp, join và truyền blob danh định được gắn với phép thử ba Pi, nhưng bán kính 22 m, snapshot GO động, case đích chuyển/relay và MAC WFD thật vẫn là giả định hoặc kiểm chức năng mô phỏng. U8 không chứng minh cải thiện tổng quát so N4: CI ghép seed với N4 đều cắt 0, và trung bình ở 10/20 robot thấp hơn N4. Phạm vi định lượng, residual holdout Pi và các trường hợp thua nằm ở [tài liệu phương pháp U9](archive/p6/role_dynamic/integrated/U9_METHOD_AND_LIMITS.md). Nhánh `archive/p6/multi_agent` cũ chỉ dùng làm đối chứng lịch sử.

[Cấu trúc và quy tắc lưu trữ](PROJECT_STRUCTURE.md) phân biệt mã hiện hành, các phase lịch sử và dữ liệu gốc chiến dịch.

Chiến dịch mô phỏng hiện hành sau hiệu chuẩn ba Pi nằm ở [`calibration/three_pi/`](calibration/three_pi/README.md); [hướng dẫn tái lập N5](calibration/three_pi/REPRODUCE_N5.md) chỉ rõ lệnh chạy và replay. Trace lớn của N4/N5 và pha D cuối đã được nén `.csv.gz` lossless; bộ phân tích và visualize đọc trực tiếp, còn input/báo cáo/log Pi vẫn giữ nguyên. [Nhật ký dọn dữ liệu](docs/DATA_CLEANUP_2026-11-18.md) ghi phạm vi xóa, hash archive cũ và dung lượng trước/sau.

[N0 protocol](calibration/three_pi/N0_PROTOCOL.md), [N5_STATUS.md](calibration/three_pi/N5_STATUS.md) và [timeline U0–U9](TASK_CAP_NHAT_CHON_ROBOT_CHUYEN_VA_RELAY_ANH.md) lưu nguồn tham số, holdout và campaign trước U8. Bản U9 tái sử dụng chứng cứ này; không fit lại vào hai holdout.

[Pilot chuyển sớm khi Client rảnh](calibration/three_pi/C3_MINIMAL_IDLE_RESULT.md) ghi cả hai lượt thất bại và cặp đối chứng PASS trên ba Pi. Engine tích hợp có cờ `minimalIdleMove` **tắt mặc định** để khảo sát riêng; tập kết quả C5/pha D lịch sử không bị thay thế. Project `DPGR_TB4` có guard thuần Python cho nhánh này, chưa kích hoạt chuyển cụm thật trên robot.
