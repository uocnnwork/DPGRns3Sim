# Cấu trúc DPGR

| Thư mục | Nội dung |
|---|---|
| `src/` | Mã C++ của engine DPGR hiện hành: `engine.cc`, các header và `components/`. Đây là nguồn được CMake build mặc định. |
| `config/` | Cấu hình chiến dịch bốn cơ chế, hợp đồng thí nghiệm N0 và profile danh định đo từ ba Pi. |
| `scripts/` | Chạy chiến dịch, vẽ biểu đồ, kiểm trace và phát lại trạng thái mạng. |
| `calibration/three_pi/` | Phép đo Pi, fitting, input/đối chứng N4, số liệu U8/U9 và script tái lập. Những dữ liệu đã khóa ở đây không bị ghi đè bởi việc dọn mã. |
| `archive/p0/`–`archive/p6/` | Mã, tài liệu, fixture và báo cáo của các pha cũ; không còn thư mục hay liên kết `p0`–`p6` ở gốc. |
| `legacy/mobility_cluster/` | Phiên bản mobility-cluster trước engine tích hợp. |
| `docs/` | Lịch sử thiết kế, ghi chú phương pháp và tài liệu lưu trữ. |
| `result/` | Nơi lưu kết quả mới; mặc định chiến dịch ghi vào `result/campaign/`. |
| `run.md` | Lệnh chạy bản hiện hành. |

`CMakeLists.txt` ở gốc chỉ build `src/engine.cc` mặc định và giữ tên binary `role_integrated_phase_a` để các runner đã hiệu chuẩn tiếp tục dùng được. Các executable cũ chỉ build khi bật `DPGR_BUILD_LEGACY`. Script ở vị trí cũ có liên kết sang `scripts/`; cấu hình ở vị trí cũ có liên kết sang `config/`.

## Dữ liệu đã dọn

Ngày 25-11-2026, 18 thư mục `raw/` trong `archive/p6/role_dynamic/integrated/evidence_phase_d*` được xóa, trừ `evidence_phase_d_repro/raw`. Chúng là trace thô của chiến dịch pha D lịch sử, chiếm khoảng 3,1 GB và không được runner U8/U9 hiện hành đọc. Các tệp summary, input, manifest và bộ trace tái lập nhỏ còn nguyên. Muốn phân tích lại từng gói của các lượt pha D đã xóa trace thì phải chạy lại những lượt đó. Số liệu hiệu chuẩn Pi và các gói `calibration/three_pi/evidence_*` không bị xóa.

Các manifest U9 được tạo trước khi chuyển mã nguồn vẫn ghi hash và đường dẫn của cây nguồn cũ. Chúng là chứng cứ lịch sử; trước khi công bố một gói kết quả mới theo cây nguồn hiện tại, cần chạy lại chiến dịch và tạo manifest mới. Không coi hash lịch sử là xác minh cho binary mới.
