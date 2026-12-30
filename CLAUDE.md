# One for ALL - quy tắc làm việc cho Claude Code

Ứng dụng desktop Windows (C++20, Qt 6 MinGW, CMake + Ninja) gồm 9 công cụ. Kiến trúc và lịch sử quyết định
kỹ thuật: `PROJECT_OVERVIEW.md`. Changelog theo phiên bản: `README.md` mục 6. Thư viện bên thứ ba:
`THIRD_PARTY.md`.

## Quy tắc đứng - áp dụng cho MỌI lần sửa

### 1. Sau mỗi lần sửa code: build đủ → commit → push

Không coi một lần sửa là xong cho tới khi đã làm đủ, theo đúng thứ tự:

1. **Build exe + chạy test liên quan.** `build_app.bat /nopause` ra `build\OneForAll.exe`; build và chạy
   các target `*_tests` / `*_ui_tests` của phần vừa sửa (xem mục "Lệnh" bên dưới). Test fail thì sửa
   trước, không commit.
2. **Build đủ 4 file phát hành** bằng MỘT lệnh: `build_installer.bat /nopause` → trong `dist\`:
   - `OneForAll_Setup.exe` (Inno Setup)
   - `OneForAll_Setup.msi` (WiX Toolset)
   - `OneForAll_Setup_exe.zip` (zip của file .exe)
   - `OneForAll_Setup_msi.zip` (zip của file .msi)
3. **Cập nhật tài liệu đi kèm**: tăng `VERSION` (nguồn DUY NHẤT cho số phiên bản), thêm dòng changelog
   vào `README.md` mục 6 và `PROJECT_OVERVIEW.md` mục 8, sửa mọi chỗ mô tả hành vi đã đổi (kể cả
   `PRIVACY.md`/`THIRD_PARTY.md` nếu liên quan).
4. **Commit** với message mô tả rõ thay đổi.
5. **Push** lên `origin main`, rồi kiểm tra lượt chạy GitHub Actions mới nhất có PASS không (máy này
   không có `gh`; dùng API công khai:
   `https://api.github.com/repos/DinhDuyen2810/ALLinONE/actions/runs?per_page=3`). CI fail thì đọc log
   thật rồi sửa, không đoán. Nếu có sửa `.github/workflows/*.yml` thì kiểm cú pháp TRƯỚC khi push
   (`python -c "import yaml,io; yaml.safe_load(io.open('.github/workflows/build-installer.yml',encoding='utf-8'))"`) -
   tệp workflow sai cú pháp cho ra lượt chạy "failure" với 0 job và không có log nào để đọc.
6. **Gắn tag `vX.Y.Z` (đúng số trong `VERSION`) rồi push tag** để CI tự tạo GitHub Release kèm đủ 4 file -
   LUÔN làm sau khi bước 5 xác nhận CI PASS, không cần hỏi lại mỗi lần (người dùng đã xác nhận muốn vậy
   theo quy trình chuẩn, v1.19.5). `git tag vX.Y.Z <commit>` rồi `git push origin vX.Y.Z` - việc push tag
   có thể bị hệ thống phân quyền tự động chặn ("[Create Public Surface]"); đó là rào chắn có chủ đích,
   KHÔNG tìm cách lách qua - báo lại người dùng rõ ràng (tag đã tạo cục bộ, chỉ còn bước push) để họ tự
   push hoặc xác nhận lại. Sau khi tag lên, đợi CI build-installer cho tag chạy xong rồi xác nhận GitHub
   Release có đủ 4 asset đúng tên qua
   `https://api.github.com/repos/DinhDuyen2810/ALLinONE/releases/tags/vX.Y.Z` - không coi là xong nếu
   chưa xác nhận được.

`dist\`, `obj\`, `build\`, `OneForAll_Release\`, `vendor\`, `logs\` không commit (xem `.gitignore`).

### 2. Xác nhận thật, không đoán

Báo "đã sửa" chỉ khi đã build và chạy được. Điều gì không kiểm chứng được trên máy này (cần 2 máy LAN,
điện thoại Android, tài khoản VPN, hộp thoại UAC...) thì ghi rõ là CHƯA kiểm chứng, trong cả câu trả lời
lẫn tài liệu.

### 3. Không tự ký số (code-signing)

Không ký `.exe`/`.msi`, không thêm chứng chỉ vào kho tin cậy của máy. Việc ký chỉ do chủ dự án làm, hoặc
qua SignPath trong CI khi chứng chỉ được cấp.

### 4. Giữ đầy đủ metadata phiên bản Win32 (VERSIONINFO) khi phát hành

`assets/app_icon.rc` (cho `OneForAll.exe`), `installer/OneForAll.iss` (cho `OneForAll_Setup.exe`),
`installer/Product.wxs` (cho `OneForAll_Setup.msi`) đều có khối VERSIONINFO/properties đầy đủ
(CompanyName/FileDescription/ProductName/LegalCopyright/...) - KHÔNG xóa hay để rỗng lại khi sửa các file
này. Lý do và bằng chứng thật: `PROJECT_OVERVIEW.md` mục 4r. Đây là thực hành Microsoft khuyến nghị để
cải thiện uy tín SmartScreen, nhưng KHÔNG đảm bảo tắt hẳn cảnh báo trên mọi máy - đặc biệt CHƯA kiểm chứng
trên máy Windows 11 có Smart App Control ở chế độ "On". Nếu tăng `VERSION`, nhớ `OBJECT_DEPENDS` trong
`CMakeLists.txt` đã khai cho `app_icon.rc` - không tự dò lại, Ninja không phát hiện `#include` trong `.rc`.

### 5. Không thao tác hệ thống thật khi kiểm thử

Test tự động không được: đổi kích thước phân vùng, sửa file hosts thật, `Set-MpPreference`, kết nối VPN
thật, đổi cấu hình WiFi của máy, tiêm chuột/phím thật, xóa gì ngoài thư mục tạm do test tự tạo. Test đụng
tới dữ liệu người dùng phải dùng `TestDataDir` (`tests/TestDataDir.h`) ngay đầu `main`: nó tạo thư mục tạm, gọi
`AppPaths::setDataDirOverride()` và đóng tệp log trước khi xóa - `QTemporaryDir` trần sẽ để sót thư mục trong
`%TEMP%` vì `Logger` giữ tệp log mở trong đó.

## Lệnh

```bat
:: Build nhanh + đóng gói bản chạy thử (OneForAll_Release\)
build_app.bat /nopause
run_app.bat

:: Build + chạy một bộ test (PATH cần Qt/MinGW/CMake/Ninja như đầu build_app.bat)
set "PATH=D:\Qt\Tools\mingw1310_64\bin;D:\Qt\Tools\CMake_64\bin;D:\Qt\Tools\Ninja;D:\Qt\6.11.1\mingw_64\bin;%PATH%"
cmake --build build --target connect_tests connect_ui_tests
build\connect_tests.exe

:: Dọn .exe thừa - CHỈ GIỮ MỘT bản chạy thật OneForAll_Release\OneForAll.exe (yêu cầu người dùng): xóa exe test/công cụ trong build\,
:: bản sao công cụ bên thứ ba trong build\, thư mục tạm MSI; thêm /dist để xóa cả bộ cài trong dist\ (đã có trên GitHub Release)
clean_exes.bat

:: Đủ 4 file phát hành
build_installer.bat /nopause

:: Gói MSIX nộp Microsoft Store (KHÔNG ký, KHÔNG phải file phát hành GitHub; danh tính gói ở installer\msix\store_identity.txt)
:: - chỉ dựng khi chuẩn bị nộp Store. Chi tiết: PROJECT_OVERVIEW.md mục 4zzi
build_msix.bat /nobuild /nopause
```

Các bộ test: `qr`, `wifi`, `connect`, `diskcleanup`, `android`, `vpn`, `security`, `downloader` (mỗi bộ có
`_tests` và `_ui_tests`), `vpn_direct_tests`, `ike_crypto_check`, `ike_session_check`, `autoclick_tests`, `update_tests`, `partition_move_tests`, `command_launcher_tests`.
Chúng là target `EXCLUDE_FROM_ALL`, phải gọi tên. `vpn_direct_tests` cần `OneForAll.exe` đã build (thử tiến trình phụ
`--vpn-helper`). `command_launcher_tests` mở powershell.exe THẬT với console ẨN để kiểm "Mở PowerShell & dán lệnh" của Security
Gateway (dán qua tiến trình phụ `--console-paste`, kiểm lệnh KHÔNG bị chạy bằng tệp đánh dấu; tự khôi phục Clipboard - ~1 phút; build
`OneForAll.exe` trước vì có một ca dùng nó làm tiến trình phụ); `command_launcher_tests --visible` là kiểm tra TAY đúng đường của app
(cửa sổ PowerShell thật hiện lên). `ike_crypto_check`/`ike_session_check` kiểm client IKEv1 của FortiGate IPsec (crypto theo vector chuẩn +
bắt tay trọn vẹn offline với responder giả). Hai target
`vpn_gate_sstp_real_check` (nối VPN thật), `vpn_wintun_real_check` (tạo adapter thật, cần Admin), `vpn_multi_route_real_check <tệp-kết-quả>` (cần Admin, tạo HAI adapter thật dải 198.18/15-198.19/16 rồi kiểm nhiều VPN cùng lúc + đổi metric tuyến trùng bằng `GetBestRoute2`; tự dọn; chạy lại khi sửa `NetConfigurator`/`WintunAdapter`/`RouteConflictModel`),
`vpn_direct_real_probe` (gọi máy chủ VPN thật, không đăng nhập), `ike_real_probe` (gửi IKEv1 msg1 tới gateway
FortiGate IPsec thật để xem nhóm DH/thuật toán gateway chấp nhận, không đăng nhập) và `ike_real_connect <ip> <user>
<pass> <psk> [pfs]` (chạy ĐÚNG lớp IkeSession với tài khoản thật để kiểm bắt tay IKEv1 đầu-cuối + thử ESP, không tạo
adapter nên không cần Admin; bí mật truyền qua tham số, không ghi tệp/log; in nội dung gói ESP trả về - ICMP/DNS/TCP - nên chứng minh được lưu lượng hai chiều; tham số/biến môi trường `IKE_*` xem đầu `tests/ike_real_connect.cpp`), `tunnel_engine_real_check <ip> <user> <pass> <psk> [giây]` (chạy CHÍNH `TunnelEngine` ở chế độ `noAdapterForTest`: không adapter/Admin, bơm ICMP/DNS/TCP SYN rồi đọc gói trả về - kiểm đường dữ liệu của chính app), `directvpn_real_e2e ipsec <ip> <user> <pass> <psk> [đích]` (đầu-cuối với ADAPTER THẬT qua `DirectVpnSession` + helper nâng quyền: cần bấm Yes ở UAC, rồi `ping`/`curl` của HĐH và kiểm dọn sạch) là công cụ KIỂM TRA TAY - không chạy như test tự động
(quy tắc 5). Công cụ kiểm tra tay CHỈ ĐỌC của "Route trùng": `vpn_route_scan_real_check [--all-routes]` (quét bảng định tuyến THẬT bằng đúng `VpnRouteScanner`: in card nào được coi là VPN/không, tuyến + metric tổng sau khi lọc nhiễu, route trùng giữa các VPN ngoài - chạy lại khi sửa `vpnKind`/`isNoiseRoute`/`declaredRoutes` hoặc người dùng báo "VPN X không hiện ở Route trùng"; không đổi gì trên máy). Công cụ kiểm tra tay của DNS tách miền (v1.37.1): `split_dns_real_check <ip-DNS> [--timeout <ms>]` (CHỈ ĐỌC: dò máy chủ DNS thật bằng đúng `SplitDns::probeServer` - in có trả lời tên công cộng không, miền nội bộ suy ra từ PTR; chạy với DNS mà VPN đẩy xuống lúc VPN đang nối khi người dùng báo "nối VPN xong Internet chậm") và `split_dns_real_check --nrpt` (CẦN Administrator: đặt/hỏi/gỡ luật NRPT thử trên miền giả `oneforall-splitdns-test.invalid`, tự dọn). Hai công cụ kiểm tra tay CHỈ ĐỌC của Disk Cleanup: `folder_tree_real_check <đường dẫn> [--top N] [--verify N]` (quét thật bằng `FolderTreeScanner`, in thư mục lớn nhất, `--verify` so "chiếm trên đĩa" với `AllocationSize` thật của mẫu tệp) và `process_monitor_real_check [giây] [--all]` (lấy mẫu thật bằng `ProcessSampler` để so với `Get-Process`). Công cụ kiểm tra tay CHỈ ĐỌC của dọn dẹp theo hạng mục: `cleanup_scan_real_check [--sources] [--items N]` (quét thật bằng đúng `CategoryRegistry` + `CleanupScanner`, in từng hạng mục/nguồn/mục "xem kỹ" - KHÔNG xóa, không làm trống Thùng rác, không tắt ngủ đông; chạy lại khi sửa `CategoryRegistry`/`CacheLocator`/`LeftoverFinder`). Công cụ kiểm tra tay CHỈ ĐỌC khi dời phân vùng báo "Không khóa được ổ": `volume_holders_real_check <ổ> [--all] [--quick]` (liệt kê thứ đang giữ ổ bằng đúng `VolumeHolders::scan` - handle tệp toàn hệ thống, DLL, dịch vụ, pagefile, WSL, hive, và bước KIỂM KỸ hỏi "PID nào đang mở" cho tệp có khả năng bị giữ - thấy cả nhân Windows/tiến trình được bảo vệ, ~10 giây ổ D:, ~75 giây ổ C:; `--quick` bỏ kiểm kỹ; thấy cả handle mở thẳng cả ổ (đọc thô), tệp ánh xạ bộ nhớ, driver từ ổ; KHÔNG dừng gì; chạy với Admin mới thấy dịch vụ/tài khoản khác) và `volume_lock_diagnose <ổ> <log>` (cần Admin: thử khóa rồi mở khóa ngay, hỏi "PID nào đang mở" cho MỌI tệp của ổ - ổ D: ~13 phút, `fltmc instances`, bản sao bóng, `fsutil dirty` - dùng khi bảng không thấy ai mà vẫn không khóa được; KHÔNG tháo/dời/dừng gì). Công cụ kiểm tra tay CHỈ ĐỌC của tab Ứng dụng: `app_inventory_real_check [--all] [--sizes] [--min-mb N] [--explain] [--only <chuỗi>]` (đúng `AppInventory` trên máy THẬT: ứng dụng registry/Store, kiểm chéo bằng tiến trình đang chạy/lối tắt/Run/App Paths/Windows Installer, chạy thẳng, mục gỡ hỏng, ứng dụng đã xóa còn sót kèm bằng chứng; `--explain` in vì sao từng thư mục được/không được coi là sót; `--only viber` in CHI TIẾT đầy đủ của mọi mục khớp - dùng khi người dùng báo "ứng dụng X hiện ở hai chỗ/bị gắn nhãn đã xóa/hỏng" để thấy bằng chứng và mục gỡ cài đặt trùng; chạy lại khi sửa `AppInventory`/danh sách thư mục tên đã biết). Quy tắc của tab Ứng dụng: chỉ gọi là "hỏng/đã xóa" khi KHÔNG có bằng chứng độc lập nào ứng dụng còn (`verifyInstalled`), và luôn kiểm lại bằng `deleteBlockReason` NGAY trước khi xóa phần sót. Công cụ kiểm tra tay CHỈ ĐỌC của QR: `qr_style_matrix [lọc]` (dựng mã theo kiểu nhiều ứng dụng + hậu xử lý đời thật rồi đo tỉ lệ đọc được; `QR_MATRIX_RANDOM=N` (+`QR_MATRIX_ANYANGLE=1` xoay 0-360°), `QR_MATRIX_SWEEP=<bước°>` quét xoay mọi góc, `QR_MATRIX_FORMATS=1` định dạng ảnh dán, `QR_MATRIX_SAVE=<thư mục>` - chạy lại khi sửa `QRCodec::decode`) và `qr_decode_probe <ảnh>...` (giải mã tệp ảnh bằng đúng `QRCodec::decode`; biến môi trường `QR_PROBE_RAW/SWEEP/SNIP/JPEG/NOISE` xem đầu `tests/qr_decode_probe.cpp` - dùng khi một ảnh QR "không đọc được" để thấy quirc báo gì). Công cụ kiểm tra tay của Downloader (mạng thật, yt-dlp + trình duyệt ẩn thật): `link_resolve_probe <url> [--dom <tệp>] [--download <thư mục> [--audio|--music]]` (in đúng kết quả `LinkResolver`; `--dom` lưu DOM trình duyệt ẩn; `--download` tải thật MỘT link qua chính `DownloadQueue` vào thư mục người kiểm chọn; cần `build\yt-dlp\` chép từ `OneForAll_Release\yt-dlp` - dùng khi người dùng báo "dán link X mà ra toàn ảnh/không ra video"). Công cụ kiểm tra tay GHI THẬT xuống đĩa (CHỈ trên đĩa ảo VHDX do chính nó tạo, từ chối nếu đĩa không phải "File Backed Virtual"): `partition_move_real_check <tệp-nhật-ký.txt> [gpt|mbr]` - dời phân vùng THẬT bằng đúng mã của ứng dụng (`PartitionMover`), mặc định 2 lượt GPT + MBR x 9 kịch bản (gồm [8] 4 tiến trình con giữ ổ: dò + dừng, [9] buộc tháo ổ; ~20 phút; đã PASS 218/0 hai đợt liền 24/11/2026), cần Administrator (`Start-Process <exe> -ArgumentList <log> -Verb RunAs -Wait`, bấm Yes ở UAC), tự dọn VHDX; KHÔNG chạy như test tự động (quy tắc 5). Ứng dụng có các chế độ khởi chạy phụ cần giữ nguyên khi sửa `main.cpp`: `--open-tool <id>` (relaunch Admin chỉ mở một tiện ích), `--run-partition-plan ...` (bản sao tạm chạy kế hoạch dời phân vùng, có `--selftest` mà `partition_move_tests` chạy thật), `--vpn-helper`, `--ipv6-guard <kênh> <mã>` (tiến trình phụ NÂNG QUYỀN giữ bộ lọc WFP động chặn rò rỉ IPv6 khi đổi IP bằng VPN của Windows - giữ chặn tới khi VPN ngắt kể cả khi app đã đóng; `vpn_tests` chạy thật KHÔNG Admin, `ipv6_guard_real_check <log>` là công cụ kiểm tra tay CẦN Admin: chặn thật `[::1]` làm vật thử rồi kiểm tự gỡ khi release/app đóng/tiến trình phụ bị giết) và `--console-paste <pid>` (Security Gateway: dán lệnh vào đúng console PowerShell rồi đọc lại màn hình xác nhận - `command_launcher_tests` chạy thật). `PartitionMover` là phần DUY NHẤT ghi thẳng xuống đĩa vật lý - sửa nó phải chạy lại `partition_move_tests` (có giả lập sự cố ở mọi điểm ghi) và công cụ tay này. Rà giao diện: `ui_snapshot <thư mục ảnh> [công cụ,...]` chụp PNG mọi tab; đặt `UI_SNAPSHOT_NATIVE=1` để
vẽ đúng kiểu gốc Windows (không hiện cửa sổ); `UI_SNAPSHOT_CLEANUP_SCAN=1` bấm Quét (chỉ đọc) ở tab dọn dẹp theo hạng mục và `UI_SNAPSHOT_APPS_SCAN=1` bấm Quét (chỉ đọc) ở tab Ứng dụng trước khi chụp, `UI_SNAPSHOT_VPN_ROUTES=1` nạp 3 phiên VPN GIẢ + chụp cửa sổ phụ "Route trùng", `UI_SNAPSHOT_VPN_CONNECTIVITY=1` chụp cửa sổ phụ "Kiểm tra kết nối" (cửa sổ phụ là cửa sổ riêng: test phải đặt `WA_DontShowOnScreen` cho chúng) - nền offscreen không vẽ được ô tích kiểu gốc.

Năm bộ stress/fuzz (mỗi bộ 2-5 phút, chạy khi máy RẢNH - chúng có ngưỡng thời gian): `core_stress_tests`,
`qrwifi_stress_tests`, `connect_stress_tests`, `disk_vpn_stress_tests`, `secdl_stress_tests`. Chạy lại bộ của
phần vừa sửa trước khi commit. Bộ có dựng widget phải chọn nền tảng qua `tests/OffscreenPlatform.h`, KHÔNG
ép thẳng `QT_QPA_PLATFORM=offscreen` (thư mục `build\` đã windeployqt không có plugin đó - Qt sẽ bật hộp
thoại lỗi lên màn hình người dùng và treo).

## Kiến trúc cần nhớ khi sửa

- Mỗi công cụ là một `ITool` (`src/core/Tool.h`) đăng ký trong `MainWindow::registerTools()`; cửa sổ công
  cụ không có cha, giữ qua `QPointer`, đóng chỉ ẨN và được tái dùng - mọi thứ cần dừng khi đóng phải làm
  trong `closeEvent`, mọi thứ cần dừng khi thoát app phải làm trong `stopBackgroundWorkForQuit()`.
- Mỗi công cụ tách `*_core` (không widget, test được) và `*_ui`. Phần dùng chung nằm trong lib
  `core_shared` (`AppPaths`, `Logger`, `WinElevation`, `PowerShellRunner`), `input_core`
  (`InputController`), `winprocess_core`. Không liệt kê trùng một file `.cpp` trong hai target.
- Dữ liệu người dùng (hồ sơ JSON, log) nằm ở `%LOCALAPPDATA%\OneForAll\` qua `AppPaths` - không dùng
  đường dẫn tương đối `profiles/...` hay `logs/...`.
- Chuỗi không tự kiểm soát đưa vào script PowerShell phải qua `PowerShellRunner::quoteLiteral()`. Tiến
  trình hệ thống gọi bằng đường dẫn tuyệt đối (`AppPaths::systemExecutable`).
- Cờ hủy dùng chung giữa hai luồng là `std::atomic_bool` và phải được đặt lại mỗi lần bắt đầu thao tác mới.
- Giao diện chung: `AppTheme::apply(app)` (`src/ui/AppTheme.*`, gọi ở `main`) đặt kiểu Fusion + bảng màu sáng + stylesheet toàn ứng dụng + con trỏ tay cho mọi thứ bấm được. Widget mới KHÔNG cần tự viết hover/pressed/focus cho nút, tab, ô tích, bảng, thanh cuộn - đã có; nút nhấn mạnh dùng `setProperty("variant","primary"|"danger")`. Stylesheet riêng của widget (các `*UiStyle.h`) vẫn thắng ở thuộc tính trùng. Combo và ô số luôn ẩn mũi tên (yêu cầu người dùng). Đừng viết luật `QFrame {...}` trần trong stylesheet của một khung chứa nhãn (khớp cả `QLabel` con) - dùng `#tenDoiTuong`. Sửa giao diện: chạy `ui_theme_tests`, và `ui_snapshot` để xem ảnh.
- VPN trực tiếp nhiều phiên cùng lúc (từ v1.35.0): mỗi hồ sơ một `DirectVpnSession` + tiến trình phụ + adapter wintun TÊN RIÊNG (`DirectVpn::adapterNameForProfile`); tuyến mỗi VPN báo qua `TunnelEngine::routesReady` vào `RouteConflictModel` (nút/cửa sổ phụ "Route trùng" của tab "VPN đã cài sẵn" từ v1.36.0 - không còn tab riêng; cửa sổ VPN có 4 tab, `ConnectivityPanel`/`RouteConflictsPanel` mở bằng nút trong cửa sổ phụ), từ v1.37.0 mô hình xét CẢ VPN của phần mềm khác trên máy: `VpnRouteScanner` (CHỈ ĐỌC bảng định tuyến thật; `VpnControlWindow` quét mỗi 4 giây khi hiện) đưa vào qua `RouteConflictModel::setExternalVpns` thành phiên "ngoài" CHỈ ĐỌC (không bao giờ phát `metricsChanged`; người thắng THẬT theo metric tổng ở `Conflict::leaders`) - mọi test dựng `VpnControlWindow`/`ui_snapshot` PHẢI gọi `VpnRouteScan::setProviderForTest(...)` kẻo kết quả phụ thuộc VPN đang chạy trên máy kiểm; metric đổi bằng `NetConfigurator::setRouteMetric` - lệnh đổi metric KHÔNG được chặn theo "up" (tuyến báo TRƯỚC up). Test phiên dùng `DirectVpnSession::setHelperLauncherForTest` (tiến trình phụ giả, không UAC).
- DNS của VPN chia tuyến (v1.37.1, `SplitDns` + `NetConfigurator::applySplitDns`): adapter VPN có metric 1 nên Windows hỏi DNS của nó TRƯỚC cho mọi tên miền; DNS nội bộ không phân giải được tên công cộng (forwarder hỏng) làm mỗi tên mất 5-12 giây dù định tuyến đúng. Sau khi đường hầm lên, `TunnelEngine::startSplitDnsCheck` dò DNS đầu tiên (nếu là địa chỉ dải riêng) ở LUỒNG PHỤ - không bao giờ dò ở luồng bộ máy vì gói DNS đi qua adapter cần luồng đó chuyển; DNS hỏng thì đặt luật NRPT (nhãn `OneForAll VPN|<tên adapter>` trong Comment, gỡ ở `revert()`) cho miền nội bộ + gỡ DNS khỏi adapter; DNS khỏe thì KHÔNG đổi gì. VPN toàn phần không đụng tới. KHÔNG đổi InterfaceMetric của adapter (lệch metric tổng của "Route trùng" so với VPN ngoài). Test dựng máy chủ DNS giả trên 127.0.0.1 phải bỏ qua datagram rỗng (ICMP "cổng đóng" trên Windows).
- IKE/ESP của FortiGate IPsec (`TunnelEngine`): KHÔNG bind cổng UDP cục bộ 4500 - Windows chặn ESP-in-UDP đến cổng đó nên app mất mọi gói trả về (đã gây lỗi "kết nối được nhưng không truy cập được" v1.19.39-42). Dùng một socket cổng tạm cho cả IKE lẫn ESP. Khi một giao thức "im lặng", bắt gói tầng NIC bằng Npcap (`AdminOnly=0`, không cần Admin) để xem gói có VÀO máy không.
- V2-VPN-Client (V2Secure, từ v1.37.2): `ThirdPartyVpnScanner::scanV2Vpn` CHỈ dò tên tệp exe + hồ sơ `*.v2vpn` trong `Documents\VPN`/`Documents`/`Desktop` rồi gọi `ShellExecuteW` không tham số để mở client thật - KHÔNG được tự giải mã `.v2vpn` (base64, tiêu đề `V2VPNC01`, dữ liệu entropy cao coi như đã mã hóa) hay tự làm lại OTP/MFA của client, đó là dịch ngược giao thức riêng của phần mềm khác. Card `v2vpn0` của nó dùng chung driver wintun nên phải khớp `"v2vpn"` TRƯỚC `"wireguard"` trong `VpnRouteScanner::vpnKind` kẻo bị gọi nhầm thành "WireGuard". Hồ sơ `.conf` WireGuard chuẩn mà V2Secure cũng cấp (có cả MTU/PresharedKey/nhiều AllowedIPs) đã dùng được từ trước qua tab WireGuard - không cần code riêng.
- Connect Together (điều khiển chuột/phím nhiều máy, từ v1.38.0): máy `BeingControlled` tự trả quyền khi con trỏ ảo chạm lại ĐÚNG cạnh đã đi vào (`onEdgeTimerTickBeingControlled()` + `m_controlledEntrySide`), không chỉ bằng Ctrl+Alt+Home. Điều khiển xuyên máy giữa (nhiều chặng) qua `m_relayTargetPeerId`: máy giữa chuyển tiếp MÙ (không tiêm) mọi gói Mouse/Key giữa hai máy hai đầu, dùng lại đúng khung `ControlHandoff`; chỉ máy KHÔNG có `m_relayTargetPeerId` mới thật sự tiêm. Tab "🔲 Lưới máy" (`GridTab`) đẩy bố cục 3x3 qua mạng bằng `ConnectSessionController::pushGridLayout()` (`GridLayoutPush`/`GridNeighborIntroduce`, `ProtocolMessage::kVersion=3`, thêm trường `blob`): với cặp máy liền kề CHƯA từng ghép đôi (cả hai đều không phải máy gọi), tạo một khóa 32 byte MỚI gửi cho cả hai để chúng tự ghép đôi + nối thẳng, bỏ qua máy đẩy lưới - đây là cách "đặt máy khác làm master điều khiển xuyên máy giữa". Nhãn "master" trong `GridCell::isMaster` CHỈ để hiển thị, không có trọng số bảo mật/chức năng. Bên nhận `GridNeighborIntroduce` khóa RỖNG chỉ đổi nhãn vị trí nếu đã quen máy đó từ trước - từ chối tạo quan hệ tin cậy mới từ dữ liệu không kèm khóa xác thực đúng máy. Đẩy lưới KHÔNG tự gỡ máy bị loại khỏi lưới ở lần sau (phải "Đưa về chưa xếp" bằng tay). Chi tiết: `PROJECT_OVERVIEW.md` mục 4zzw.
