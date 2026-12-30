cmake_minimum_required(VERSION 3.20)

# Đọc số phiên bản từ file VERSION ở gốc dự án - nguồn DUY NHẤT cho version (trước đây CMakeLists/
# installer/README mỗi nơi tự ghi một con số khác nhau, dễ lệch - xem src/core/update/Version.h.in).
# UpdateChecker so sánh giá trị sinh ra từ đây với tag bản phát hành mới nhất trên GitHub Releases.
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" APP_VERSION_STRING LIMIT_COUNT 1)
string(STRIP "${APP_VERSION_STRING}" APP_VERSION_STRING)

project(OneForAll VERSION ${APP_VERSION_STRING} LANGUAGES C CXX)

configure_file(
    src/core/update/Version.h.in
    ${CMAKE_BINARY_DIR}/generated/core/Version.h
    @ONLY
)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets Multimedia Svg Network Test)

# ---- Quét/dừng cây tiến trình Windows (dùng chung cho ScrcpyLauncher + YtDlpDownloadWorker - cả hai
# đều khởi chạy một tiến trình ngoài tự sinh thêm tiến trình con riêng, xem WinProcessTree.h) - lib RIÊNG
# thay vì liệt kê trùng file nguồn trong cả android_core lẫn downloader_core: hai static lib đó đều được
# link vào cùng OneForAll.exe, trùng một bản dịch độc lập của cùng symbol trong 2 archive hiện ĐANG build
# được nhờ GNU ld trích file .o từ archive theo kiểu "lười" (chỉ lấy bản ĐẦU TIÊN thỏa symbol còn thiếu,
# bản trùng ở archive sau không bao giờ được trích) - nhưng đây là hành vi phụ thuộc THỨ TỰ link, dễ vỡ
# nếu đổi thứ tự target_link_libraries(OneForAll ...) hoặc đổi toolchain/bật LTO. Tách lib riêng để không
# phụ thuộc may rủi đó.
add_library(winprocess_core STATIC
    src/core/WinProcessTree.h
    src/core/WinProcessTree.cpp
)
target_include_directories(winprocess_core PUBLIC src)
target_link_libraries(winprocess_core PUBLIC Qt6::Core)

# ---- Phần lõi dùng chung KHÔNG phụ thuộc widget: đường dẫn dữ liệu người dùng (AppPaths), Logger, kiểm
# tra/nâng quyền Administrator, chạy PowerShell. Trước đây WinElevation.cpp/PowerShellRunner.cpp bị liệt kê
# TRÙNG trong diskcleanup_core + vpn_core + security_core, và Logger.cpp bị thêm tay vào từng *_ui_tests -
# đúng kiểu "cùng một symbol nằm trong nhiều archive, build được nhờ thứ tự link" đã phải sửa cho
# WinProcessTree (xem ghi chú winprocess_core ở trên). Gom về MỘT lib, mọi target khác link vào.
add_library(core_shared STATIC
    src/core/AppPaths.h
    src/core/AppPaths.cpp
    src/core/Logger.h
    src/core/Logger.cpp
    src/core/WinElevation.h
    src/core/WinElevation.cpp
    src/core/PowerShellRunner.h
    src/core/PowerShellRunner.cpp
    src/core/PackageIdentity.h
    src/core/PackageIdentity.cpp
)
target_include_directories(core_shared PUBLIC src)
# winprocess_core: PowerShellRunner dừng cả tiến trình cháu của script khi hủy/hết giờ (WinProcessTree).
target_link_libraries(core_shared PUBLIC Qt6::Core winprocess_core advapi32 shell32)

# ---- InputController (SendInput/SetCursorPos) - dùng cho Auto Click (ActionRunner). Security Gateway từng
# dùng nó để gửi Ctrl+V thật; từ v1.28.1 dán qua bộ đệm nhập của console (ConsolePaste), không cần nữa.
add_library(input_core STATIC
    src/tools/autoclick/engine/InputController.h
    src/tools/autoclick/engine/InputController.cpp
)
target_include_directories(input_core PUBLIC src)
target_link_libraries(input_core PUBLIC Qt6::Core user32)

# ---- Widget dùng chung cho nhiều module: FlowLayout (dãy widget con tự xuống dòng khi hết chỗ ngang -
# dùng cho dãy có SỐ LƯỢNG đổi theo dữ liệu thật như thẻ ổ đĩa Disk Cleanup, hoặc dãy nút cố định nhưng
# nhiều hơn một hàng vừa ở kích thước cửa sổ thường dùng như WiFi NetworksTab - xem CLAUDE.md mục 5),
# ModernMenu (style + icon dùng chung cho context menu chuột phải), DurationInput (ô nhập thời gian:
# số + đơn vị ms/giây/phút/giờ, thay cho QSpinBox-ms thô kèm nút mũi tên - xem PROJECT_OVERVIEW.md v1.19.7).
add_library(ui_widgets STATIC
    src/ui/AppTheme.h
    src/ui/AppTheme.cpp
    src/ui/widgets/FlowLayout.h
    src/ui/widgets/FlowLayout.cpp
    src/ui/widgets/ModernMenu.h
    src/ui/widgets/ModernMenu.cpp
    src/ui/widgets/DurationInput.h
    src/ui/widgets/DurationInput.cpp
)
target_include_directories(ui_widgets PUBLIC src)
target_link_libraries(ui_widgets PUBLIC Qt6::Widgets)

# ---- Lõi QR (không phụ thuộc widget) + thư viện bên thứ ba ----
add_library(qr_core STATIC
    src/tools/qr/QRCodec.h
    src/tools/qr/QRCodec.cpp
    src/tools/qr/QRPayload.h
    src/tools/qr/QRPayload.cpp
    src/tools/qr/Authenticator.h
    src/tools/qr/Authenticator.cpp
    src/third_party/qrcodegen/qrcodegen.cpp
    src/third_party/quirc/quirc.c
    src/third_party/quirc/decode.c
    src/third_party/quirc/identify.c
    src/third_party/quirc/version_db.c
)
target_include_directories(qr_core PUBLIC src)
target_link_libraries(qr_core PUBLIC Qt6::Core Qt6::Gui crypt32) # crypt32: DPAPI cho kho khóa Authenticator
# quirc mặc định chỉ có 254 vùng liên thông (pixel 8-bit) nên mã QR mật độ cao (version >= ~26) không được tìm thấy
target_compile_definitions(qr_core PRIVATE QUIRC_MAX_REGIONS=65534)
# Code bên thứ ba: không cảnh báo
set_source_files_properties(
    src/third_party/quirc/quirc.c src/third_party/quirc/decode.c
    src/third_party/quirc/identify.c src/third_party/quirc/version_db.c
    PROPERTIES COMPILE_FLAGS "-w")

# ---- Kiểm thử lõi QR: cmake --build build --target qr_tests ----
add_executable(qr_tests EXCLUDE_FROM_ALL tests/qr_tests.cpp)
target_link_libraries(qr_tests PRIVATE qr_core Qt6::Svg)

# ---- KIỂM TRA TAY CHỈ ĐỌC: giải mã QR từ tệp ảnh bằng đúng QRCodec::decode() - qr_decode_probe <ảnh>... ----
add_executable(qr_decode_probe EXCLUDE_FROM_ALL tests/qr_decode_probe.cpp)
target_link_libraries(qr_decode_probe PRIVATE qr_core)
target_compile_definitions(qr_decode_probe PRIVATE QUIRC_MAX_REGIONS=65534) # phải khớp qr_core: probe đọc cấu trúc nội bộ của quirc (QR_PROBE_BIN)

# ---- KIỂM TRA TAY CHỈ ĐỌC: dựng mã QR kiểu nhiều ứng dụng (ô tròn, logo, đảo màu, gradient...) + hậu xử lý đời thật rồi đo tỉ lệ đọc được ----
add_executable(qr_style_matrix EXCLUDE_FROM_ALL tests/qr_style_matrix.cpp)
target_link_libraries(qr_style_matrix PRIVATE qr_core)

# ---- Giao diện QR (static lib để dùng chung với bộ kiểm thử UI) ----
add_library(qr_ui STATIC
    src/tools/qr/QRWindow.h
    src/tools/qr/QRWindow.cpp
    src/tools/qr/QRGenerateTab.h
    src/tools/qr/QRGenerateTab.cpp
    src/tools/qr/QRScanTab.h
    src/tools/qr/QRScanTab.cpp
    src/tools/qr/QRHistoryTab.h
    src/tools/qr/QRHistoryTab.cpp
    src/tools/qr/QRHistoryStore.h
    src/tools/qr/QRHistoryStore.cpp
    src/tools/qr/AuthenticatorStore.cpp
    src/tools/qr/AuthenticatorTab.h
    src/tools/qr/AuthenticatorTab.cpp
    src/tools/qr/QRImageView.h
    src/tools/qr/QRImageView.cpp
    src/tools/qr/ScreenSnipOverlay.h
    src/tools/qr/ScreenSnipOverlay.cpp
    src/tools/qr/QRUiStyle.h
)
target_include_directories(qr_ui PUBLIC src)
target_link_libraries(qr_ui PUBLIC qr_core Qt6::Widgets Qt6::Multimedia Qt6::Network core_shared)

# ---- Kiểm thử UI QR: cmake --build build --target qr_ui_tests ----
add_executable(qr_ui_tests EXCLUDE_FROM_ALL tests/qr_ui_tests.cpp)
target_link_libraries(qr_ui_tests PRIVATE qr_ui)

# ---- Lõi WiFi (XML hồ sơ WLAN, thuần Qt, không phụ thuộc Win32) ----
add_library(wifi_core STATIC
    src/tools/wifi/model/WifiSecurity.h
    src/tools/wifi/model/WifiNetwork.h
    src/tools/wifi/model/WifiProfile.h
    src/tools/wifi/engine/WlanProfileXml.h
    src/tools/wifi/engine/WlanProfileXml.cpp
)
target_include_directories(wifi_core PUBLIC src)
target_link_libraries(wifi_core PUBLIC Qt6::Core)

# ---- Kiểm thử lõi WiFi: cmake --build build --target wifi_tests ----
add_executable(wifi_tests EXCLUDE_FROM_ALL tests/wifi_tests.cpp)
target_link_libraries(wifi_tests PRIVATE wifi_core)

# ---- Giao diện WiFi + WlanController (gọi Windows WLAN API, chỉ build được trên Windows) ----
add_library(wifi_ui STATIC
    src/tools/wifi/engine/WlanController.h
    src/tools/wifi/engine/WlanController.cpp
    src/tools/wifi/engine/SpeedTestRunner.h
    src/tools/wifi/engine/SpeedTestRunner.cpp
    src/tools/wifi/engine/ConnectionWatcher.h
    src/tools/wifi/engine/ConnectionWatcher.cpp
    src/tools/wifi/WifiUiStyle.h
    src/tools/wifi/ConnectDialog.h
    src/tools/wifi/ConnectDialog.cpp
    src/tools/wifi/NetworksTab.h
    src/tools/wifi/NetworksTab.cpp
    src/tools/wifi/ProfilesTab.h
    src/tools/wifi/ProfilesTab.cpp
    src/tools/wifi/SpeedTestTab.h
    src/tools/wifi/SpeedTestTab.cpp
    src/tools/wifi/SettingsTab.h
    src/tools/wifi/SettingsTab.cpp
    src/tools/wifi/WifiSettings.h
    src/tools/wifi/WifiWindow.h
    src/tools/wifi/WifiWindow.cpp
)
target_include_directories(wifi_ui PUBLIC src)
# qr_core (QRCodec/QRPayload) cho nút "Chia sẻ QR" ở ProfilesTab - CHỈ phần lõi QR (không UI) để tránh phụ
# thuộc vòng: qr_ui đã PUBLIC-link wifi_ui, nên wifi_ui KHÔNG được link qr_ui.
target_link_libraries(wifi_ui PUBLIC wifi_core Qt6::Widgets Qt6::Network wlanapi core_shared ui_widgets qr_core)

# qr_ui dùng lại ConnectDialog/WlanController của wifi_ui cho nút "Kết nối WiFi" khi quét được mã QR WiFi
# (yêu cầu người dùng) - PUBLIC để mọi target link qr_ui (vd qr_ui_tests) tự có luôn wifi_ui, không cần
# khai lại ở từng nơi. Đặt SAU khi wifi_ui đã add_library() (CMake cần target đã tồn tại tại đây).
target_link_libraries(qr_ui PUBLIC wifi_ui)

# ---- Kiểm thử "khói" UI WiFi: cmake --build build --target wifi_ui_tests ----
add_executable(wifi_ui_tests EXCLUDE_FROM_ALL tests/wifi_ui_tests.cpp)
target_link_libraries(wifi_ui_tests PRIVATE wifi_ui)

# ---- Stress test QR + WiFi (hàng chục nghìn đầu vào ngẫu nhiên/bệnh lý + thao tác dồn dập, chạy offscreen,
#      không ra Internet, chỉ gọi API WLAN đọc): cmake --build build --target qrwifi_stress_tests ----
add_executable(qrwifi_stress_tests EXCLUDE_FROM_ALL tests/qrwifi_stress_tests.cpp)
target_link_libraries(qrwifi_stress_tests PRIVATE qr_ui wifi_ui Qt6::Svg psapi)

# ---- Lõi Connect Together (mã hóa, giao thức, mã ghép đôi) - thuần Qt + Windows CNG, test được ----
add_library(connect_core STATIC
    src/tools/connect/model/ScreenSide.h
    src/tools/connect/model/PeerInfo.h
    src/tools/connect/model/PairedPeer.h
    src/tools/connect/model/GridLayout.h
    src/tools/connect/model/GridLayout.cpp
    src/tools/connect/engine/PairingCode.h
    src/tools/connect/engine/PairingCode.cpp
    src/tools/connect/engine/ProtocolMessage.h
    src/tools/connect/engine/ProtocolMessage.cpp
    src/tools/connect/engine/CryptoSession.h
    src/tools/connect/engine/CryptoSession.cpp
    src/tools/connect/engine/PeerStore.h
    src/tools/connect/engine/PeerStore.cpp
    src/tools/connect/engine/NetworkSession.h
    src/tools/connect/engine/NetworkSession.cpp
    src/tools/connect/engine/PeerDiscovery.h
    src/tools/connect/engine/PeerDiscovery.cpp
    src/tools/connect/engine/EdgeDetector.h
    src/tools/connect/engine/EdgeDetector.cpp
    src/tools/connect/engine/InputInjector.h
    src/tools/connect/engine/InputInjector.cpp
    src/tools/connect/engine/InputHook.h
    src/tools/connect/engine/InputHook.cpp
    src/tools/connect/engine/LocalIdentityStore.h
    src/tools/connect/engine/LocalIdentityStore.cpp
    src/tools/connect/engine/ConnectSessionController.h
    src/tools/connect/engine/ConnectSessionController.cpp
)
target_include_directories(connect_core PUBLIC src)
target_link_libraries(connect_core PUBLIC Qt6::Core Qt6::Gui Qt6::Network bcrypt crypt32 core_shared)

# ---- Kiểm thử lõi Connect Together: cmake --build build --target connect_tests ----
add_executable(connect_tests EXCLUDE_FROM_ALL tests/connect_tests.cpp)
target_link_libraries(connect_tests PRIVATE connect_core)

# ---- Kiểm thử sức chịu đựng (stress/fuzz) Connect Together: cmake --build build --target connect_stress_tests ----
add_executable(connect_stress_tests EXCLUDE_FROM_ALL tests/connect_stress_tests.cpp)
target_link_libraries(connect_stress_tests PRIVATE connect_core psapi)

# ---- Giao diện Connect Together ----
add_library(connect_ui STATIC
    src/tools/connect/ConnectUiStyle.h
    src/tools/connect/PairingTab.h
    src/tools/connect/PairingTab.cpp
    src/tools/connect/PeersTab.h
    src/tools/connect/PeersTab.cpp
    src/tools/connect/GridTab.h
    src/tools/connect/GridTab.cpp
    src/tools/connect/ConnectWindow.h
    src/tools/connect/ConnectWindow.cpp
)
target_include_directories(connect_ui PUBLIC src)
target_link_libraries(connect_ui PUBLIC connect_core Qt6::Widgets)

# ---- Kiểm thử "khói" UI Connect Together: cmake --build build --target connect_ui_tests ----
add_executable(connect_ui_tests EXCLUDE_FROM_ALL tests/connect_ui_tests.cpp)
target_link_libraries(connect_ui_tests PRIVATE connect_ui)

# ---- Lõi Disk Cleanup (quét/xóa/dung lượng ổ đĩa) ----
add_library(diskcleanup_core STATIC
    src/tools/diskcleanup/model/CleanupCategory.h
    src/tools/diskcleanup/model/CleanupItem.h
    src/tools/diskcleanup/engine/CategoryRegistry.h
    src/tools/diskcleanup/engine/CategoryRegistry.cpp
    src/tools/diskcleanup/engine/CleanupScanner.h
    src/tools/diskcleanup/engine/CleanupScanner.cpp
    src/tools/diskcleanup/engine/RecycleBinOps.h
    src/tools/diskcleanup/engine/RecycleBinOps.cpp
    src/tools/diskcleanup/engine/CleanupExecutor.h
    src/tools/diskcleanup/engine/CleanupExecutor.cpp
    src/tools/diskcleanup/engine/DiskSpaceInfo.h
    src/tools/diskcleanup/engine/DiskSpaceInfo.cpp
    src/tools/diskcleanup/engine/LargeFileScanner.h
    src/tools/diskcleanup/engine/LargeFileScanner.cpp
    src/tools/diskcleanup/engine/DuplicateFinder.h
    src/tools/diskcleanup/engine/DuplicateFinder.cpp
    src/tools/diskcleanup/engine/PartitionManager.h
    src/tools/diskcleanup/engine/PartitionManager.cpp
    src/tools/diskcleanup/engine/PartitionResizer.h
    src/tools/diskcleanup/engine/PartitionResizer.cpp
    src/tools/diskcleanup/engine/DiskLayout.h
    src/tools/diskcleanup/engine/DiskLayout.cpp
    src/tools/diskcleanup/engine/FsSafety.h
    src/tools/diskcleanup/engine/FsSafety.cpp
    src/tools/diskcleanup/engine/FolderTreeScanner.h
    src/tools/diskcleanup/engine/FolderTreeScanner.cpp
    src/tools/diskcleanup/engine/FolderTreeEdit.h
    src/tools/diskcleanup/engine/FolderTreeEdit.cpp
    src/tools/diskcleanup/engine/TreeDeleteGuard.h
    src/tools/diskcleanup/engine/TreeDeleteGuard.cpp
    src/tools/diskcleanup/engine/PartitionMoveCore.h
    src/tools/diskcleanup/engine/PartitionMoveCore.cpp
    src/tools/diskcleanup/engine/PartitionMover.h
    src/tools/diskcleanup/engine/PartitionMover.cpp
    src/tools/diskcleanup/engine/PartitionRelocator.h
    src/tools/diskcleanup/engine/PartitionRelocator.cpp
    src/tools/diskcleanup/engine/ProcessMonitor.h
    src/tools/diskcleanup/engine/ProcessMonitor.cpp
    src/tools/diskcleanup/engine/SafePurge.h
    src/tools/diskcleanup/engine/SafePurge.cpp
    src/tools/diskcleanup/engine/CacheLocator.h
    src/tools/diskcleanup/engine/CacheLocator.cpp
    src/tools/diskcleanup/engine/LeftoverFinder.h
    src/tools/diskcleanup/engine/LeftoverFinder.cpp
    src/tools/diskcleanup/engine/CleanupSystem.h
    src/tools/diskcleanup/engine/CleanupSystem.cpp
    src/tools/diskcleanup/engine/VolumeHolders.h
    src/tools/diskcleanup/engine/VolumeHolders.cpp
    src/tools/diskcleanup/engine/AppInventory.h
    src/tools/diskcleanup/engine/AppInventory.cpp
    src/tools/diskcleanup/engine/AppScanner.h
    src/tools/diskcleanup/engine/AppScanner.cpp
)
target_include_directories(diskcleanup_core PUBLIC src)
target_link_libraries(diskcleanup_core PUBLIC Qt6::Core shell32 shlwapi advapi32 psapi ole32 version msi core_shared)

# ---- Kiểm thử lõi Disk Cleanup: cmake --build build --target diskcleanup_tests ----
add_executable(diskcleanup_tests EXCLUDE_FROM_ALL tests/diskcleanup_tests.cpp)
target_link_libraries(diskcleanup_tests PRIVATE diskcleanup_core)

# ---- Kiểm thử lõi DỜI phân vùng (thiết bị khối giả + giả lập sự cố): cmake --build build --target partition_move_tests ----
add_executable(partition_move_tests EXCLUDE_FROM_ALL tests/partition_move_tests.cpp)
target_link_libraries(partition_move_tests PRIVATE diskcleanup_core)

# ---- KIỂM TRA TAY (cần Administrator/UAC): dời phân vùng THẬT trên ổ VHDX tạm do chính nó tạo - xem đầu tests/partition_move_real_check.cpp ----
add_executable(partition_move_real_check EXCLUDE_FROM_ALL tests/partition_move_real_check.cpp)
target_link_libraries(partition_move_real_check PRIVATE diskcleanup_core)

# ---- KIỂM TRA TAY CHỈ ĐỌC: liệt kê ứng dụng thật + ứng dụng đã xóa còn sót tệp - xem đầu tests/app_inventory_real_check.cpp ----
add_executable(app_inventory_real_check EXCLUDE_FROM_ALL tests/app_inventory_real_check.cpp)
target_link_libraries(app_inventory_real_check PRIVATE diskcleanup_core)

# ---- Giao diện Disk Cleanup ----
add_library(diskcleanup_ui STATIC
    src/tools/diskcleanup/DiskUiStyle.h
    src/tools/diskcleanup/CleanupTab.h
    src/tools/diskcleanup/CleanupTab.cpp
    src/tools/diskcleanup/AppsTab.h
    src/tools/diskcleanup/AppsTab.cpp
    src/tools/diskcleanup/DuplicateFilesTab.h
    src/tools/diskcleanup/DuplicateFilesTab.cpp
    src/tools/diskcleanup/DiskMapWidget.h
    src/tools/diskcleanup/DiskMapWidget.cpp
    src/tools/diskcleanup/PartitionTab.h
    src/tools/diskcleanup/PartitionTab.cpp
    src/tools/diskcleanup/PartitionRunWindow.h
    src/tools/diskcleanup/PartitionRunWindow.cpp
    src/tools/diskcleanup/PartitionRunMain.h
    src/tools/diskcleanup/PartitionRunMain.cpp
    src/tools/diskcleanup/FolderTreeModel.h
    src/tools/diskcleanup/FolderTreeModel.cpp
    src/tools/diskcleanup/FolderTreeTab.h
    src/tools/diskcleanup/FolderTreeTab.cpp
    src/tools/diskcleanup/ProcessTableModel.h
    src/tools/diskcleanup/ProcessTableModel.cpp
    src/tools/diskcleanup/ProcessTab.h
    src/tools/diskcleanup/ProcessTab.cpp
    src/tools/diskcleanup/DiskCleanupWindow.h
    src/tools/diskcleanup/DiskCleanupWindow.cpp
)
target_include_directories(diskcleanup_ui PUBLIC src)
target_link_libraries(diskcleanup_ui PUBLIC diskcleanup_core Qt6::Widgets ui_widgets)

# ---- Kiểm thử "khói" UI Disk Cleanup: cmake --build build --target diskcleanup_ui_tests ----
# PartitionTab.cpp gọi ToolManager::instance() (chặn "chạy lại với quyền Admin" nếu tool khác đang bận
# không an toàn để hủy) - thêm ToolManager.cpp làm nguồn phụ (không nằm trong static lib nào vì cần widget).
add_executable(diskcleanup_ui_tests EXCLUDE_FROM_ALL tests/diskcleanup_ui_tests.cpp src/core/ToolManager.cpp)
target_link_libraries(diskcleanup_ui_tests PRIVATE diskcleanup_ui)

# ---- Lõi Android Phone Control (gọi adb.exe/scrcpy.exe đóng gói kèm - xem vendor/scrcpy, THIRD_PARTY.md) ----
add_library(android_core STATIC
    src/tools/android/model/AndroidDeviceInfo.h
    src/tools/android/engine/AdbController.h
    src/tools/android/engine/AdbController.cpp
    src/tools/android/engine/AdbDeviceLister.h
    src/tools/android/engine/AdbDeviceLister.cpp
    src/tools/android/engine/AdbPairer.h
    src/tools/android/engine/AdbPairer.cpp
    src/tools/android/engine/ScrcpyLauncher.h
    src/tools/android/engine/ScrcpyLauncher.cpp
    src/tools/android/engine/ControlPrefs.h
    src/tools/android/engine/ControlPrefs.cpp
)
target_include_directories(android_core PUBLIC src)
target_link_libraries(android_core PUBLIC Qt6::Core winprocess_core core_shared)

# ---- Kiểm thử lõi Android: cmake --build build --target android_tests ----
add_executable(android_tests EXCLUDE_FROM_ALL tests/android_tests.cpp)
target_link_libraries(android_tests PRIVATE android_core)

# ---- Giao diện Android Phone Control ----
add_library(android_ui STATIC
    src/tools/android/AndroidUiStyle.h
    src/tools/android/WirelessPairDialog.h
    src/tools/android/WirelessPairDialog.cpp
    src/tools/android/WirelessQrPairDialog.h
    src/tools/android/WirelessQrPairDialog.cpp
    src/tools/android/DevicesTab.h
    src/tools/android/DevicesTab.cpp
    src/tools/android/AndroidControlWindow.h
    src/tools/android/AndroidControlWindow.cpp
)
target_include_directories(android_ui PUBLIC src)
# qr_core (QRCodec) cho nút "Ghép bằng QR..." - chỉ lõi QR, không phụ thuộc UI nào khác.
target_link_libraries(android_ui PUBLIC android_core Qt6::Widgets qr_core)

# ---- Kiểm thử "khói" UI Android: cmake --build build --target android_ui_tests ----
add_executable(android_ui_tests EXCLUDE_FROM_ALL tests/android_ui_tests.cpp)
target_link_libraries(android_ui_tests PRIVATE android_ui)

# ---- Lõi VPN & Location (quản lý kết nối VPN hệ thống Windows qua PowerShell + RAS API/rasapi32) ----
add_library(vpn_core STATIC
    src/tools/vpn/model/VpnProfile.h
    src/tools/vpn/engine/VpnController.h
    src/tools/vpn/engine/VpnController.cpp
    src/tools/vpn/engine/VpnConnector.h
    src/tools/vpn/engine/VpnConnector.cpp
    src/tools/vpn/engine/PublicIpChecker.h
    src/tools/vpn/engine/PublicIpChecker.cpp
    # Chặn rò rỉ IPv6 khi đổi IP bằng VPN của Windows: bộ lọc WFP động trong tiến trình phụ nâng quyền "--ipv6-guard".
    src/tools/vpn/engine/PublicIpv6Checker.h
    src/tools/vpn/engine/PublicIpv6Checker.cpp
    src/tools/vpn/engine/Ipv6LeakGuard.h
    src/tools/vpn/engine/Ipv6LeakGuard.cpp
    src/tools/vpn/engine/Ipv6GuardHelper.h
    src/tools/vpn/engine/Ipv6GuardHelper.cpp
    src/tools/vpn/engine/Ipv6GuardSession.h
    src/tools/vpn/engine/Ipv6GuardSession.cpp
    src/tools/vpn/model/WireGuardTunnel.h
    src/tools/vpn/engine/WireGuardController.h
    src/tools/vpn/engine/WireGuardController.cpp
    src/tools/vpn/model/VpnGateServer.h
    src/tools/vpn/engine/VpnGateClient.h
    src/tools/vpn/engine/VpnGateClient.cpp
    src/tools/vpn/engine/VpnGateCache.h
    src/tools/vpn/engine/VpnGateCache.cpp
    src/tools/vpn/engine/ConnectivityTester.h
    src/tools/vpn/engine/ConnectivityTester.cpp
    src/tools/vpn/model/ThirdPartyVpnProfile.h
    src/tools/vpn/model/DirectVpnProfile.h
    src/tools/vpn/engine/DirectProfileStore.h
    src/tools/vpn/engine/DirectProfileStore.cpp
    src/tools/vpn/engine/ThirdPartyVpnScanner.h
    src/tools/vpn/engine/ThirdPartyVpnScanner.cpp
    src/tools/vpn/engine/VpnRouteConflicts.h
    src/tools/vpn/engine/VpnRouteConflicts.cpp
    # Quét route của VPN của phần mềm khác từ bảng định tuyến thật (v1.37.0) - đưa vào mô hình "route trùng".
    src/tools/vpn/engine/VpnRouteScanner.h
    src/tools/vpn/engine/VpnRouteScanner.cpp
    # Kết nối TRỰC TIẾP tới FortiGate SSL-VPN / GlobalProtect (client giao thức tự viết + adapter wintun.dll,
    # tầng mạng chạy trong tiến trình phụ nâng quyền "--vpn-helper").
    src/tools/vpn/direct/DirectVpnTypes.h
    src/tools/vpn/direct/DirectVpnTypes.cpp
    src/tools/vpn/direct/PppSession.h
    src/tools/vpn/direct/PppSession.cpp
    src/tools/vpn/direct/FortinetProtocol.h
    src/tools/vpn/direct/FortinetProtocol.cpp
    src/tools/vpn/direct/GlobalProtectProtocol.h
    src/tools/vpn/direct/GlobalProtectProtocol.cpp
    src/tools/vpn/direct/GpEsp.h
    src/tools/vpn/direct/GpEsp.cpp
    src/tools/vpn/direct/IkeCrypto.h
    src/tools/vpn/direct/IkeCrypto.cpp
    src/tools/vpn/direct/IsakmpMessage.h
    src/tools/vpn/direct/IsakmpMessage.cpp
    src/tools/vpn/direct/IkeKeys.h
    src/tools/vpn/direct/IkeKeys.cpp
    src/tools/vpn/direct/IkeSession.h
    src/tools/vpn/direct/IkeSession.cpp
    # DNS tách miền khi DNS của VPN không phân giải được tên miền công cộng (v1.37.1): dò DNS + luật NRPT.
    src/tools/vpn/direct/SplitDns.h
    src/tools/vpn/direct/SplitDns.cpp
    src/tools/vpn/direct/WintunAdapter.h
    src/tools/vpn/direct/WintunAdapter.cpp
    src/tools/vpn/direct/TunnelEngine.h
    src/tools/vpn/direct/TunnelEngine.cpp
    src/tools/vpn/direct/VpnHelperMain.h
    src/tools/vpn/direct/VpnHelperMain.cpp
    src/tools/vpn/direct/DirectVpnSession.h
    src/tools/vpn/direct/DirectVpnSession.cpp
    src/tools/vpn/direct/CredentialStore.h
    src/tools/vpn/direct/CredentialStore.cpp
)
target_include_directories(vpn_core PUBLIC src)
target_link_libraries(vpn_core PUBLIC Qt6::Core Qt6::Network advapi32 shell32 rasapi32 iphlpapi ws2_32 bcrypt fwpuclnt rpcrt4 core_shared)

# qr_ui dùng lại PublicIpChecker của vpn_core cho nút "Lấy vị trí hiện tại" (ước lượng gần đúng theo IP
# công khai) ở trang tạo mã QR Vị trí (Geo) - cùng lý do/khuôn mẫu đã thêm cho wifi_ui ở trên.
target_link_libraries(qr_ui PUBLIC vpn_core)

# ---- Kiểm thử lõi VPN: cmake --build build --target vpn_tests ----
add_executable(vpn_tests EXCLUDE_FROM_ALL tests/vpn_tests.cpp)
target_link_libraries(vpn_tests PRIVATE vpn_core)

# Công cụ kiểm tra TAY của DNS tách miền (v1.37.1): dò máy chủ DNS THẬT (chỉ đọc) và, nếu có Administrator, thử luật NRPT trên miền giả rồi gỡ.
add_executable(split_dns_real_check EXCLUDE_FROM_ALL tests/split_dns_real_check.cpp)
target_link_libraries(split_dns_real_check PRIVATE vpn_core)

# Công cụ kiểm tra TAY CHỈ ĐỌC: quét bảng định tuyến THẬT, in card nào được coi là VPN + route trùng giữa các VPN ngoài (v1.37.0).
add_executable(vpn_route_scan_real_check EXCLUDE_FROM_ALL tests/vpn_route_scan_real_check.cpp)
target_link_libraries(vpn_route_scan_real_check PRIVATE vpn_core)

# ---- Kiểm thử kết nối VPN trực tiếp (FortiGate SSL-VPN / GlobalProtect): lõi thuần + máy chủ GIẢ trên
# 127.0.0.1 + tiến trình phụ thật (không nâng quyền) - không mạng thật, không adapter, không đổi tuyến:
# cmake --build build --target vpn_direct_tests ----
add_executable(vpn_direct_tests EXCLUDE_FROM_ALL tests/vpn_direct_tests.cpp)
target_link_libraries(vpn_direct_tests PRIVATE vpn_core)

# ---- Test nền IKEv1 crypto (DH/HMAC/AES theo vector chuẩn): cmake --build build --target ike_crypto_check ----
add_executable(ike_crypto_check EXCLUDE_FROM_ALL tests/ike_crypto_check.cpp)
target_link_libraries(ike_crypto_check PRIVATE vpn_core)

# ---- Test bắt tay IKEv1 trọn vẹn offline (IkeSession vs responder giả): cmake --build build --target ike_session_check ----
add_executable(ike_session_check EXCLUDE_FROM_ALL tests/ike_session_check.cpp)
target_link_libraries(ike_session_check PRIVATE vpn_core)

# ---- KIỂM TRA TAY (chỉ đọc): quét THẬT một thư mục/ổ bằng FolderTreeScanner + đối chiếu "chiếm trên đĩa" với AllocationSize thật ----
add_executable(folder_tree_real_check EXCLUDE_FROM_ALL tests/folder_tree_real_check.cpp)
target_link_libraries(folder_tree_real_check PRIVATE diskcleanup_core)

# ---- KIEM TRA TAY - CHI DOC: quet THAT cac hang muc don dep cua may nay (khong xoa gi) - xem dau tests/cleanup_scan_real_check.cpp ----
add_executable(cleanup_scan_real_check EXCLUDE_FROM_ALL tests/cleanup_scan_real_check.cpp)
target_link_libraries(cleanup_scan_real_check PRIVATE diskcleanup_core)

# ---- KIEM TRA TAY - CHI DOC: liet ke chuong trinh/dich vu dang GIU mot o (khong dung gi) - xem dau tests/volume_holders_real_check.cpp ----
add_executable(volume_holders_real_check EXCLUDE_FROM_ALL tests/volume_holders_real_check.cpp)
target_link_libraries(volume_holders_real_check PRIVATE diskcleanup_core)

# ---- KIEM TRA TAY (can Admin) - CHI DOC: chan doan vi sao o khong khoa duoc - hoi "PID nao dang mo" MOI tep tren o, fltmc, vssadmin ----
add_executable(volume_lock_diagnose EXCLUDE_FROM_ALL tests/volume_lock_diagnose.cpp)
target_link_libraries(volume_lock_diagnose PRIVATE diskcleanup_core)

# ---- KIỂM TRA TAY (chỉ đọc): lấy mẫu THẬT tiến trình/RAM/CPU bằng ProcessSampler để đối chiếu với Get-Process ----
add_executable(process_monitor_real_check EXCLUDE_FROM_ALL tests/process_monitor_real_check.cpp)
target_link_libraries(process_monitor_real_check PRIVATE diskcleanup_core)

# ---- KIỂM TRA TAY: dò IKEv1 tới gateway FortiGate THẬT (không đăng nhập): cmake --build build --target ike_real_probe ----
add_executable(ike_real_probe EXCLUDE_FROM_ALL tests/ike_real_probe.cpp)
target_link_libraries(ike_real_probe PRIVATE vpn_core Qt6::Network)

# ---- KIỂM TRA TAY: bắt tay IKEv1 đầu-cuối + thử ESP tới gateway THẬT (có đăng nhập, không tạo adapter): ike_real_connect ----
add_executable(ike_real_connect EXCLUDE_FROM_ALL tests/ike_real_connect.cpp)
target_link_libraries(ike_real_connect PRIVATE vpn_core Qt6::Network)

# ---- KIỂM TRA TAY: chạy CHÍNH TunnelEngine (FortiGate IPsec) với gateway THẬT, chế độ noAdapterForTest (không Admin): tunnel_engine_real_check ----
add_executable(tunnel_engine_real_check EXCLUDE_FROM_ALL tests/tunnel_engine_real_check.cpp)
target_link_libraries(tunnel_engine_real_check PRIVATE vpn_core Qt6::Network)

# ---- KIỂM TRA TAY (cần Administrator, KHÔNG chạy tự động): bộ lọc chặn rò rỉ IPv6 chặn THẬT + tự gỡ khi phiên/tiến
# trình giữ nó kết thúc (dùng [::1] làm vật thử vì máy build không có IPv6): ipv6_guard_real_check <log> ----
add_executable(ipv6_guard_real_check EXCLUDE_FROM_ALL tests/ipv6_guard_real_check.cpp)
target_link_libraries(ipv6_guard_real_check PRIVATE vpn_core)

# ---- KIỂM TRA TAY đầu-cuối với ADAPTER THẬT (UAC): DirectVpnSession + helper nâng quyền + ping/curl của HĐH: directvpn_real_e2e ----
add_executable(directvpn_real_e2e EXCLUDE_FROM_ALL tests/directvpn_real_e2e.cpp)
target_link_libraries(directvpn_real_e2e PRIVATE vpn_core Qt6::Network)

# ---- KIỂM TRA TAY: dò đăng nhập FortiGate SSL-VPN THẬT (in nguyên văn phản hồi): forti_login_probe ----
add_executable(forti_login_probe EXCLUDE_FROM_ALL tests/forti_login_probe.cpp)
target_link_libraries(forti_login_probe PRIVATE vpn_core Qt6::Network)

# ---- KIỂM TRA TAY (cần quyền Administrator - tạo adapter wintun THẬT, chỉ dùng dải thử nghiệm 198.18.0.0/15,
# không đổi tuyến mặc định/DNS): lớp adapter + định tuyến của kết nối trực tiếp, hai chiều gói tin:
# cmake --build build --target vpn_wintun_real_check ----
add_executable(vpn_wintun_real_check EXCLUDE_FROM_ALL tests/vpn_wintun_real_check.cpp)
target_link_libraries(vpn_wintun_real_check PRIVATE vpn_core)

# ---- KIỂM TRA TAY (CẦN Administrator, tạo HAI adapter THẬT, chỉ dải 198.18/15-198.19/16): nhiều VPN cùng lúc + đổi metric tuyến trùng - xem đầu tests/vpn_multi_route_real_check.cpp ----
add_executable(vpn_multi_route_real_check EXCLUDE_FROM_ALL tests/vpn_multi_route_real_check.cpp)
target_link_libraries(vpn_multi_route_real_check PRIVATE vpn_core)

# ---- KIỂM TRA TAY (gọi máy chủ VPN THẬT trong hồ sơ, KHÔNG gửi thông tin đăng nhập): TLS + vân tay chứng chỉ +
# endpoint không cần đăng nhập của FortiGate/GlobalProtect: cmake --build build --target vpn_direct_real_probe ----
add_executable(vpn_direct_real_probe EXCLUDE_FROM_ALL tests/vpn_direct_real_probe.cpp)
target_link_libraries(vpn_direct_real_probe PRIVATE vpn_core)

# ---- KIỂM TRA TAY giao diện: chụp ảnh PNG mọi tab của các cửa sổ công cụ trên nền offscreen (không hiện lên
# màn hình), dữ liệu ở thư mục tạm: cmake --build build --target ui_snapshot ----
add_executable(ui_snapshot EXCLUDE_FROM_ALL tests/ui_snapshot.cpp src/core/ToolManager.cpp assets/ui_theme.qrc)
target_include_directories(ui_snapshot PRIVATE src tests ${CMAKE_BINARY_DIR}/generated)
target_link_libraries(ui_snapshot PRIVATE qr_ui wifi_ui connect_ui diskcleanup_ui android_ui security_ui downloader_ui vpn_ui
                      update_core input_core core_shared ui_widgets Qt6::Widgets)

# ---- KIỂM TRA TAY (không phải test tự động - KẾT NỐI VPN THẬT): VPN Gate qua SSTP bằng đúng code của tab
# "Đổi IP theo quốc gia", đo IP trước/sau rồi ngắt + xóa hồ sơ tạm. Chỉ chạy tay khi cần xác nhận trên máy thật:
# cmake --build build --target vpn_gate_sstp_real_check ----
add_executable(vpn_gate_sstp_real_check EXCLUDE_FROM_ALL tests/vpn_gate_sstp_real_check.cpp)
target_link_libraries(vpn_gate_sstp_real_check PRIVATE vpn_core)

# ---- Giao diện VPN & Location ----
add_library(vpn_ui STATIC
    src/tools/vpn/VpnUiStyle.h
    src/tools/vpn/AddVpnProfileDialog.h
    src/tools/vpn/AddVpnProfileDialog.cpp
    src/tools/vpn/VpnTab.h
    src/tools/vpn/VpnTab.cpp
    src/tools/vpn/WireGuardTab.h
    src/tools/vpn/WireGuardTab.cpp
    src/tools/vpn/VpnGateTab.h
    src/tools/vpn/VpnGateTab.cpp
    src/tools/vpn/ConnectivityPanel.h
    src/tools/vpn/ConnectivityPanel.cpp
    src/tools/vpn/ThirdPartyVpnTab.h
    src/tools/vpn/ThirdPartyVpnTab.cpp
    src/tools/vpn/RouteConflictsPanel.h
    src/tools/vpn/RouteConflictsPanel.cpp
    src/tools/vpn/VpnControlWindow.h
    src/tools/vpn/VpnControlWindow.cpp
)
target_include_directories(vpn_ui PUBLIC src)
target_link_libraries(vpn_ui PUBLIC vpn_core Qt6::Widgets)

# ---- Kiểm thử giao diện chung AppTheme (Fusion, con trỏ tay, hover/pressed, ô tích SVG; nền offscreen): cmake --build build --target ui_theme_tests ----
add_executable(ui_theme_tests EXCLUDE_FROM_ALL tests/ui_theme_tests.cpp assets/ui_theme.qrc)
target_include_directories(ui_theme_tests PRIVATE src tests)
target_link_libraries(ui_theme_tests PRIVATE ui_widgets Qt6::Widgets Qt6::Test)

# ---- Kiểm thử "khói" UI VPN: cmake --build build --target vpn_ui_tests ----
# WireGuardTab.cpp gọi ToolManager::instance() (chặn "chạy lại với quyền Admin" nếu tool khác đang bận
# không an toàn để hủy, cùng mẫu WebProtectionTab/MalwareScanTab) - thêm ToolManager.cpp làm nguồn phụ.
add_executable(vpn_ui_tests EXCLUDE_FROM_ALL tests/vpn_ui_tests.cpp src/core/ToolManager.cpp)
target_link_libraries(vpn_ui_tests PRIVATE vpn_ui)

# ---- Stress test lõi Disk Cleanup + VPN (cây thư mục tạm hàng chục nghìn tệp, bật/dừng quét ngẫu nhiên, xóa
# trong lúc luồng khác khóa tệp, fuzz các hàm kiểm an toàn; chỉ đụng QTemporaryDir, không đổi phân vùng,
# không kết nối VPN): cmake --build build --target disk_vpn_stress_tests ----
add_executable(disk_vpn_stress_tests EXCLUDE_FROM_ALL tests/disk_vpn_stress_tests.cpp)
target_link_libraries(disk_vpn_stress_tests PRIVATE diskcleanup_core vpn_core)

# ---- Lõi Security Gateway (cổng lệnh PowerShell + bảo vệ web + quét mã độc qua Windows Defender) ----
# CommandLauncher mở powershell.exe + ConsolePaste dán vào ĐÚNG console đó (WriteConsoleInputW, không SendInput).
add_library(security_core STATIC
    src/tools/security/model/ThreatRecord.h
    src/tools/security/engine/CommandAnalyzer.h
    src/tools/security/engine/CommandAnalyzer.cpp
    src/tools/security/engine/CommandLauncher.h
    src/tools/security/engine/CommandLauncher.cpp
    src/tools/security/engine/ConsolePaste.h
    src/tools/security/engine/ConsolePaste.cpp
    src/tools/security/engine/DefenderController.h
    src/tools/security/engine/DefenderController.cpp
    src/tools/security/engine/DefenderScanWorker.h
    src/tools/security/engine/DefenderScanWorker.cpp
    src/tools/security/engine/HostsBlocklist.h
    src/tools/security/engine/HostsBlocklist.cpp
)
target_include_directories(security_core PUBLIC src)
target_link_libraries(security_core PUBLIC Qt6::Core Qt6::Gui advapi32 shell32 user32 core_shared)

# ---- Kiểm thử lõi Security Gateway: cmake --build build --target security_tests ----
add_executable(security_tests EXCLUDE_FROM_ALL tests/security_tests.cpp)
target_link_libraries(security_tests PRIVATE security_core)

# ---- Kiểm thử ĐẦU-CUỐI "Mở PowerShell & dán lệnh": cmake --build build --target command_launcher_tests ----
# Mở powershell.exe THẬT nhưng console ẨN (CREATE_NO_WINDOW - không hiện gì lên màn hình), dán qua chính
# CommandLauncher + tiến trình phụ "--console-paste" (tệp test tự đóng vai tiến trình phụ; có thêm một ca dùng
# đúng build\OneForAll.exe nếu đã build), đọc lại màn hình console và kiểm lệnh KHÔNG bị chạy (tệp đánh dấu
# không xuất hiện). Không SendInput, không đổi cấu hình máy; Clipboard của người dùng được chụp lại và khôi
# phục nguyên vẹn (mọi định dạng). Thêm "--visible" để chạy đúng đường của ứng dụng (cửa sổ thật + profile).
add_executable(command_launcher_tests EXCLUDE_FROM_ALL tests/command_launcher_tests.cpp)
target_link_libraries(command_launcher_tests PRIVATE security_core Qt6::Gui user32)

# ---- Giao diện Security Gateway ----
add_library(security_ui STATIC
    src/tools/security/SecurityUiStyle.h
    src/tools/security/CommandGatewayTab.h
    src/tools/security/CommandGatewayTab.cpp
    src/tools/security/WebProtectionTab.h
    src/tools/security/WebProtectionTab.cpp
    src/tools/security/MalwareScanTab.h
    src/tools/security/MalwareScanTab.cpp
    src/tools/security/SecurityGatewayWindow.h
    src/tools/security/SecurityGatewayWindow.cpp
)
target_include_directories(security_ui PUBLIC src)
target_link_libraries(security_ui PUBLIC security_core Qt6::Widgets)

# ---- Kiểm thử "khói" UI Security Gateway: cmake --build build --target security_ui_tests ----
# WebProtectionTab.cpp/MalwareScanTab.cpp gọi ToolManager::instance() (chặn "chạy lại với quyền Admin"
# nếu tool khác đang bận không an toàn để hủy) - thêm ToolManager.cpp làm nguồn phụ.
add_executable(security_ui_tests EXCLUDE_FROM_ALL tests/security_ui_tests.cpp src/core/ToolManager.cpp)
target_link_libraries(security_ui_tests PRIVATE security_ui)

# ---- Lõi Downloader (tải trực tiếp HTTP + quét media trang web + yt-dlp cho video nền tảng) ----
add_library(downloader_core STATIC
    src/tools/downloader/model/DownloadItem.h
    src/tools/downloader/model/MediaLink.h
    src/tools/downloader/model/VideoFormatInfo.h
    src/tools/downloader/model/VideoInfo.h
    src/tools/downloader/model/ResolvedMedia.h
    src/tools/downloader/engine/FileDownloader.h
    src/tools/downloader/engine/FileDownloader.cpp
    src/tools/downloader/engine/CookieFile.h
    src/tools/downloader/engine/CookieFile.cpp
    src/tools/downloader/engine/PageMediaScanner.h
    src/tools/downloader/engine/PageMediaScanner.cpp
    src/tools/downloader/engine/LinkResolverCore.h
    src/tools/downloader/engine/LinkResolverCore.cpp
    src/tools/downloader/engine/LinkResolver.h
    src/tools/downloader/engine/LinkResolver.cpp
    src/tools/downloader/engine/HeadlessBrowser.h
    src/tools/downloader/engine/HeadlessBrowser.cpp
    src/tools/downloader/engine/ImagePdf.h
    src/tools/downloader/engine/ImagePdf.cpp
    src/tools/downloader/engine/CdpClient.h
    src/tools/downloader/engine/CdpClient.cpp
    src/tools/downloader/engine/DriveViewerCapture.h
    src/tools/downloader/engine/DriveViewerCapture.cpp
    src/tools/downloader/engine/DownloadQueue.h
    src/tools/downloader/engine/DownloadQueue.cpp
    src/tools/downloader/DownloaderSettings.h
    src/tools/downloader/DownloaderSettings.cpp
    src/tools/downloader/DownloadHistoryStore.h
    src/tools/downloader/DownloadHistoryStore.cpp
    src/tools/downloader/engine/YtDlpController.h
    src/tools/downloader/engine/YtDlpController.cpp
    src/tools/downloader/engine/YtDlpInfoWorker.h
    src/tools/downloader/engine/YtDlpInfoWorker.cpp
    src/tools/downloader/engine/YtDlpDownloadWorker.h
    src/tools/downloader/engine/YtDlpDownloadWorker.cpp
)
target_include_directories(downloader_core PUBLIC src)
target_link_libraries(downloader_core PUBLIC Qt6::Core Qt6::Network winprocess_core core_shared)

# ---- Kiểm thử lõi Downloader: cmake --build build --target downloader_tests ----
add_executable(downloader_tests EXCLUDE_FROM_ALL tests/downloader_tests.cpp)
target_link_libraries(downloader_tests PRIVATE downloader_core)
# Công cụ KIỂM TRA TAY (mạng thật + yt-dlp + trình duyệt ẩn): link_resolve_probe <url> - in đúng những gì LinkResolver trả về.
add_executable(link_resolve_probe EXCLUDE_FROM_ALL tests/link_resolve_probe.cpp)
target_link_libraries(link_resolve_probe PRIVATE downloader_core)

# ---- Lõi tự cập nhật (hỏi GitHub Releases API + tải/cài bản mới) - dùng lại FileDownloader của
# downloader_core thay vì viết lại logic tải HTTP, xem UpdateInstaller.h ----
add_library(update_core STATIC
    src/core/update/UpdateChecker.h
    src/core/update/UpdateChecker.cpp
    src/core/update/UpdateInstaller.h
    src/core/update/UpdateInstaller.cpp
)
target_include_directories(update_core PUBLIC src ${CMAKE_BINARY_DIR}/generated)
target_link_libraries(update_core PUBLIC downloader_core core_shared Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Network)

# ---- Kiểm thử lõi tự cập nhật: cmake --build build --target update_tests ----
# update_core (khác các *_core thuần khác) có gọi Logger::instance() (ghi log kiểm tra cập nhật) VÀ
# ToolManager::instance() (UpdateInstaller tự kiểm tra "có tool nào đang bận không an toàn để hủy" trước
# khi âm thầm chạy trình cài đặt) - Logger đã nằm trong core_shared, ToolManager.cpp thêm làm nguồn phụ.
add_executable(update_tests EXCLUDE_FROM_ALL tests/update_tests.cpp src/core/ToolManager.cpp)
target_link_libraries(update_tests PRIVATE update_core)

# ---- Giao diện Downloader ----
add_library(downloader_ui STATIC
    src/tools/downloader/DownloaderUiStyle.h
    src/tools/downloader/DownloadTab.h
    src/tools/downloader/DownloadTab.cpp
    src/tools/downloader/DownloadHistoryTab.h
    src/tools/downloader/DownloadHistoryTab.cpp
    src/tools/downloader/DownloaderSettingsTab.h
    src/tools/downloader/DownloaderSettingsTab.cpp
    src/tools/downloader/DownloaderWindow.h
    src/tools/downloader/DownloaderWindow.cpp
)
target_include_directories(downloader_ui PUBLIC src)
target_link_libraries(downloader_ui PUBLIC downloader_core Qt6::Widgets ui_widgets)

# ---- Kiểm thử "khói" UI Downloader: cmake --build build --target downloader_ui_tests ----
add_executable(downloader_ui_tests EXCLUDE_FROM_ALL tests/downloader_ui_tests.cpp)
target_link_libraries(downloader_ui_tests PRIVATE downloader_ui)

# ---- Stress test lõi Security Gateway + Downloader (đầu vào rất lớn/ngẫu nhiên, FileDownloader với máy
# chủ HTTP "khó chịu" trên 127.0.0.1): cmake --build build --target secdl_stress_tests ----
add_executable(secdl_stress_tests EXCLUDE_FROM_ALL tests/secdl_stress_tests.cpp)
target_link_libraries(secdl_stress_tests PRIVATE security_core downloader_core)

set(SOURCES
    src/main.cpp
    src/core/Tool.h
    src/core/ToolManager.h
    src/core/ToolManager.cpp
    src/core/IconHelper.h
    src/ui/MainWindow.h
    src/ui/MainWindow.cpp
    src/tools/qr/QRTool.h
    src/tools/qr/QRTool.cpp
    src/tools/wifi/WifiTool.h
    src/tools/wifi/WifiTool.cpp
    src/tools/connect/ConnectTool.h
    src/tools/connect/ConnectTool.cpp
    src/tools/diskcleanup/DiskCleanupTool.h
    src/tools/diskcleanup/DiskCleanupTool.cpp
    src/tools/android/AndroidControlTool.h
    src/tools/android/AndroidControlTool.cpp
    src/tools/vpn/VpnControlTool.h
    src/tools/vpn/VpnControlTool.cpp
    src/tools/security/SecurityGatewayTool.h
    src/tools/security/SecurityGatewayTool.cpp
    src/tools/downloader/DownloaderTool.h
    src/tools/downloader/DownloaderTool.cpp
    src/tools/autoclick/AutoClickTool.h
    src/tools/autoclick/AutoClickTool.cpp
    src/tools/autoclick/AutoClickWindow.h
    src/tools/autoclick/AutoClickWindow.cpp
    src/tools/autoclick/model/Action.h
    src/tools/autoclick/model/Action.cpp
    src/tools/autoclick/model/ActionChain.h
    src/tools/autoclick/model/ActionChain.cpp
    src/tools/autoclick/storage/ActionSerializer.h
    src/tools/autoclick/storage/ActionSerializer.cpp
    src/tools/autoclick/engine/ActionRunner.h
    src/tools/autoclick/engine/ActionRunner.cpp
    src/tools/autoclick/engine/StopHotkey.h
    src/tools/autoclick/engine/StopHotkey.cpp
    src/tools/autoclick/capture/CoordinateOverlay.h
    src/tools/autoclick/capture/CoordinateOverlay.cpp
    src/tools/autoclick/capture/MouseCapture.h
    src/tools/autoclick/capture/MouseCapture.cpp
    src/tools/autoclick/capture/HotkeyCapture.h
    src/tools/autoclick/capture/HotkeyCapture.cpp
    src/tools/autoclick/capture/DragGestureCapture.h
    src/tools/autoclick/capture/DragGestureCapture.cpp
    src/tools/autoclick/capture/ActionRecorder.h
    src/tools/autoclick/capture/ActionRecorder.cpp
    src/tools/autoclick/overlay/RuntimeOverlay.h
    src/tools/autoclick/overlay/RuntimeOverlay.cpp
    src/tools/autoclick/widgets/ChainListWidget.h
    src/tools/autoclick/widgets/ChainListWidget.cpp
    src/tools/autoclick/widgets/ActionListWidget.h
    src/tools/autoclick/widgets/ActionListWidget.cpp
    src/tools/autoclick/widgets/ActionEditorWidget.h
    src/tools/autoclick/widgets/ActionEditorWidget.cpp
    assets/resources.qrc
    assets/ui_theme.qrc
    assets/app_icon.rc
)

add_executable(OneForAll WIN32 ${SOURCES})

# assets/app_icon.rc #include "core/Version.h" (khối VERSIONINFO - xem ghi chú trong chính tệp .rc) - CMake/
# Ninja KHÔNG tự dò phụ thuộc #include bên trong tệp .rc như vẫn làm cho .cpp/.h, nên đổi nội dung
# generated/core/Version.h (vd bump VERSION rồi chạy lại cmake để configure_file sinh lại header - KHÔNG
# đổi chính app_icon.rc) không khiến Ninja biên dịch lại app_icon.rc.obj: bản .exe link ra số phiên bản CŨ
# trong VERSIONINFO dù APP_VERSION runtime (hiển thị trong app/log) đã đúng số mới - ĐÃ XÁC NHẬN THẬT khi
# tăng VERSION từ 1.19.2 lên 1.19.3 rồi build_installer.bat: OneForAll.exe chạy lên đúng "v1.19.3" trong
# log nhưng (Get-Item OneForAll.exe).VersionInfo.FileVersionRaw vẫn báo "1.19.2.0" - đúng kiểu lỗi "giá trị
# tĩnh trôi dần không ai hay" mà dự án đã nhiều lần gặp phải ở nơi khác (xem PROJECT_OVERVIEW.md mục 4l).
# OBJECT_DEPENDS khai một cạnh phụ thuộc TƯỜNG MINH cho Ninja: Version.h mới hơn rc.obj thì rc.obj bị biên
# dịch lại, không cần CMake tự phân tích nội dung #include của .rc.
set_source_files_properties(assets/app_icon.rc PROPERTIES OBJECT_DEPENDS ${CMAKE_BINARY_DIR}/generated/core/Version.h)

target_include_directories(OneForAll PRIVATE
    src
    ${CMAKE_BINARY_DIR}/generated
)

target_link_libraries(OneForAll PRIVATE
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    Qt6::Network
    qr_ui
    wifi_ui
    connect_ui
    diskcleanup_ui
    android_ui
    security_ui
    downloader_ui
    vpn_ui
    update_core
    input_core
    core_shared
    ui_widgets
    user32
    dwmapi
)

# ---- Kiểm thử Auto Click (lõi thuần + "khói" giao diện): cmake --build build --target autoclick_tests ----
# Auto Click không đóng gói thành static lib riêng (nguồn nằm thẳng trong SOURCES của exe), nên bộ test tự
# liệt kê lại đúng các tệp nó cần - EXCLUDE_FROM_ALL, không ảnh hưởng tới lần build thường của OneForAll.
# KHÔNG gửi chuột/phím thật và KHÔNG cài hook thật: chỉ dựng cửa sổ, bấm nút Qt và gọi hàm thuần.
add_executable(autoclick_tests EXCLUDE_FROM_ALL
    tests/autoclick_tests.cpp
    src/tools/autoclick/AutoClickWindow.h
    src/tools/autoclick/AutoClickWindow.cpp
    src/tools/autoclick/model/Action.cpp
    src/tools/autoclick/model/ActionChain.cpp
    src/tools/autoclick/storage/ActionSerializer.cpp
    src/tools/autoclick/engine/ActionRunner.h
    src/tools/autoclick/engine/ActionRunner.cpp
    src/tools/autoclick/engine/StopHotkey.cpp
    src/tools/autoclick/capture/CoordinateOverlay.h
    src/tools/autoclick/capture/CoordinateOverlay.cpp
    src/tools/autoclick/capture/MouseCapture.h
    src/tools/autoclick/capture/MouseCapture.cpp
    src/tools/autoclick/capture/HotkeyCapture.h
    src/tools/autoclick/capture/HotkeyCapture.cpp
    src/tools/autoclick/capture/DragGestureCapture.h
    src/tools/autoclick/capture/DragGestureCapture.cpp
    src/tools/autoclick/capture/ActionRecorder.h
    src/tools/autoclick/capture/ActionRecorder.cpp
    src/tools/autoclick/overlay/RuntimeOverlay.h
    src/tools/autoclick/overlay/RuntimeOverlay.cpp
    src/tools/autoclick/widgets/ChainListWidget.h
    src/tools/autoclick/widgets/ChainListWidget.cpp
    src/tools/autoclick/widgets/ActionListWidget.h
    src/tools/autoclick/widgets/ActionListWidget.cpp
    src/tools/autoclick/widgets/ActionEditorWidget.h
    src/tools/autoclick/widgets/ActionEditorWidget.cpp
)
target_include_directories(autoclick_tests PRIVATE src)
target_link_libraries(autoclick_tests PRIVATE Qt6::Widgets input_core core_shared ui_widgets user32)

# ---- Kiểm thử CHỊU TẢI phần lõi dùng chung + Auto Click + Android: cmake --build build --target core_stress_tests ----
# Nhiều luồng/dữ liệu ngẫu nhiên số lượng lớn/lặp hàng nghìn lần cho AppPaths, Logger, PowerShellRunner (chạy
# powershell.exe THẬT với lệnh vô hại), WinProcessTree, tự cập nhật, ActionSerializer/ActionRunner, adb parse,
# và cửa sổ Auto Click/Android (nền tảng offscreen). Tự liệt kê nguồn Auto Click như autoclick_tests ở trên.
# KHÔNG gửi chuột/phím thật, không cài hook, không chạy script cập nhật - xem ghi chú đầu tệp test.
add_executable(core_stress_tests EXCLUDE_FROM_ALL
    tests/core_stress_tests.cpp
    src/core/ToolManager.cpp
    src/tools/android/AndroidControlTool.cpp
    src/tools/autoclick/AutoClickTool.cpp
    src/tools/autoclick/AutoClickWindow.h
    src/tools/autoclick/AutoClickWindow.cpp
    src/tools/autoclick/model/Action.cpp
    src/tools/autoclick/model/ActionChain.cpp
    src/tools/autoclick/storage/ActionSerializer.cpp
    src/tools/autoclick/engine/ActionRunner.h
    src/tools/autoclick/engine/ActionRunner.cpp
    src/tools/autoclick/engine/StopHotkey.cpp
    src/tools/autoclick/capture/CoordinateOverlay.h
    src/tools/autoclick/capture/CoordinateOverlay.cpp
    src/tools/autoclick/capture/MouseCapture.h
    src/tools/autoclick/capture/MouseCapture.cpp
    src/tools/autoclick/capture/HotkeyCapture.h
    src/tools/autoclick/capture/HotkeyCapture.cpp
    src/tools/autoclick/capture/DragGestureCapture.h
    src/tools/autoclick/capture/DragGestureCapture.cpp
    src/tools/autoclick/capture/ActionRecorder.h
    src/tools/autoclick/capture/ActionRecorder.cpp
    src/tools/autoclick/overlay/RuntimeOverlay.h
    src/tools/autoclick/overlay/RuntimeOverlay.cpp
    src/tools/autoclick/widgets/ChainListWidget.h
    src/tools/autoclick/widgets/ChainListWidget.cpp
    src/tools/autoclick/widgets/ActionListWidget.h
    src/tools/autoclick/widgets/ActionListWidget.cpp
    src/tools/autoclick/widgets/ActionEditorWidget.h
    src/tools/autoclick/widgets/ActionEditorWidget.cpp
)
target_include_directories(core_stress_tests PRIVATE src)
target_link_libraries(core_stress_tests PRIVATE update_core android_ui android_core input_core core_shared ui_widgets Qt6::Widgets user32)
