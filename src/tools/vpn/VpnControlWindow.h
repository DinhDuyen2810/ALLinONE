#pragma once

#include <QWidget>

class QTabWidget;
class QTimer;
class RouteConflictModel;
class ThirdPartyVpnTab;
class VpnGateTab;
class VpnTab;
class WireGuardTab;

/// Cửa sổ VPN & Location, 4 tab (từ v1.36.0; trước đó 6 tab): "Đổi IP theo quốc gia" (VPN Gate; kèm nút "Kiểm tra kết nối"),
/// "VPN hệ thống" (IKEv2/L2TP/SSTP/PPTP tích hợp sẵn Windows, nhiều máy chủ/quốc gia), "WireGuard" (tunnel nhập từ .conf, dùng
/// WireGuard for Windows đã cài trên máy - xem WireGuardTab.h) và "VPN đã cài sẵn" (nối trực tiếp nhiều VPN cùng lúc; kèm nút
/// "Route trùng"), và hiển thị vị trí IP hiện tại (xem VpnTab.h để biết vì sao không giả lập GPS thiết bị).
class VpnControlWindow : public QWidget
{
    Q_OBJECT

public:
    explicit VpnControlWindow(QWidget* parent = nullptr);
    ~VpnControlWindow() override;

    /// Dừng NGAY phiên RAS (VpnConnector) đang kết nối/ngắt kết nối (nếu có), KHÔNG hỏi xác nhận - khác
    /// closeEvent() bên dưới (có hộp thoại hỏi, dành cho người dùng chủ động bấm X). Gọi từ
    /// VpnControlTool::stopBackgroundWorkForQuit() khi ứng dụng thoát qua qApp->quit() ở nơi khác -
    /// hỏi xác nhận giữa một luồng thoát không thể hủy là vô nghĩa, chỉ cần dừng êm tiến trình ngoài.
    void forceStopNow();

    /// Quét bảng định tuyến thật của Windows tìm route của các VPN KHÁC (FortiClient, WireGuard, VPN của Windows...) rồi đưa vào mô hình
    /// "route trùng" (VpnRouteScanner). Tự chạy mỗi vài giây khi cửa sổ đang hiện; công khai để test/nút gọi ngay.
    void refreshExternalRoutes();

protected:
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;
    /// Chặn đóng cửa sổ (hỏi xác nhận) nếu đang kết nối/ngắt kết nối VPN - tránh hủy QThread đang thực
    /// sự chạy (hành vi KHÔNG XÁC ĐỊNH theo tài liệu Qt), vì bắt tay VPN có thể mất tới 45 giây. Tab
    /// WireGuard chỉ có thao tác NGẮN (wireguard.exe/sc.exe, timeout 15s, không hủy giữa chừng được) nên
    /// ở đó chỉ CHẶN đóng cho tới khi xong, không hỏi hủy.
    void closeEvent(QCloseEvent* event) override;

private:
    void buildUi();

    QTabWidget* m_tabs{nullptr};
    VpnGateTab* m_vpnGateTab{nullptr};
    VpnTab* m_vpnTab{nullptr};
    WireGuardTab* m_wireGuardTab{nullptr};
    ThirdPartyVpnTab* m_thirdPartyTab{nullptr};
    RouteConflictModel* m_routeModel{nullptr}; ///< route của các VPN trực tiếp đang nối + của VPN phần mềm khác - chia sẻ với cửa sổ "Route trùng" của tab "VPN đã cài sẵn"
    QTimer* m_routeScanTimer{nullptr};         ///< quét route VPN ngoài định kỳ (chỉ chạy khi cửa sổ hiện)
    bool m_scanErrorLogged{false};
};
