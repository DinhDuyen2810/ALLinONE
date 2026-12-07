#include "VpnControlWindow.h"

#include "ConnectivityTab.h"
#include "RouteConflictsTab.h"
#include "ThirdPartyVpnTab.h"
#include "VpnGateTab.h"
#include "VpnTab.h"
#include "WireGuardTab.h"
#include "core/AppPaths.h"
#include "core/IconHelper.h"
#include "core/Logger.h"
#include "engine/VpnRouteConflicts.h"
#include "ui/widgets/ComboBoxStyle.h"

#include <QCloseEvent>
#include <QMessageBox>
#include <QTabWidget>
#include <QVBoxLayout>

VpnControlWindow::VpnControlWindow(QWidget* parent)
    : QWidget(parent)
{
    setWindowTitle("One for ALL - VPN & Location");
    setWindowIcon(IconHelper::makeBadgedIcon(":/icons/vpn.jpg", 48, 10, 4));
    resize(820, 700);
    setMinimumSize(680, 560);
    setStyleSheet(
        "QWidget { background-color: #f6f8fa; color: #1f2328; font-family: 'Segoe UI', sans-serif; }"
        "QScrollBar:horizontal { height: 0px; background: transparent; }"
        "QScrollBar:vertical { background: #f0f2f5; width: 8px; margin: 0px; border-radius: 4px; }"
        "QScrollBar::handle:vertical { background: #c0c6cc; min-height: 24px; border-radius: 4px; }"
        "QScrollBar::handle:vertical:hover { background: #9aa0a6; }"
        "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0px; background: none; }"
        "QLabel { background: transparent; }"
        "QToolTip { background-color: #ffffff; color: #1f2328; border: 1px solid #d0d7de; }");

    buildUi();

    Logger::instance().info("Vpn", "Mở cửa sổ VPN & Location");

    ComboBoxStyle::applyCursor(this);
}

VpnControlWindow::~VpnControlWindow() = default;

void VpnControlWindow::forceStopNow()
{
    // requestCancelNoWait() - KHÔNG dùng cancelAndWait(): ở đây không hủy đối tượng gì (chỉ báo
    // phiên RAS dừng sớm), cancelAndWait() có thể chặn tới 45 giây nếu may rủi trúng lúc phiên RAS
    // đang chờ mạng - vô nghĩa và phản tác dụng khi gọi từ một luồng thoát ứng dụng đang cố NHANH.
    if (m_vpnGateTab)
        m_vpnGateTab->requestCancelNoWait();
    if (m_vpnTab)
        m_vpnTab->requestCancelNoWait();
    // Kết nối trực tiếp (FortiGate/GlobalProtect): báo tiến trình phụ ngắt rồi chờ NGẮN - kể cả khi không kịp,
    // đóng kênh điều khiển là đủ: tiến trình phụ tự gỡ tuyến + xóa adapter rồi thoát (xem VpnHelperMain.h).
    // Đóng cửa sổ (chỉ ẩn) thì KHÔNG ngắt - giống VPN hệ thống, đường hầm vẫn chạy khi cửa sổ ẩn.
    if (m_thirdPartyTab)
        m_thirdPartyTab->shutdownDirect(1500);
}

void VpnControlWindow::closeEvent(QCloseEvent* event)
{
    const bool vpnBusy = m_vpnTab && m_vpnTab->isBusy();
    const bool gateBusy = m_vpnGateTab && m_vpnGateTab->isBusy();
    if (vpnBusy || gateBusy)
    {
        const auto reply = QMessageBox::question(
            this, "Đang xử lý VPN",
            "Đang kết nối/ngắt kết nối VPN. Đóng cửa sổ sẽ HỦY thao tác này giữa chừng (an toàn). Bạn "
            "có muốn tiếp tục đóng?",
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (reply != QMessageBox::Yes)
        {
            event->ignore();
            return;
        }
        if (vpnBusy)
            m_vpnTab->cancelAndWait();
        if (gateBusy)
            m_vpnGateTab->cancelAndWait();
    }
    // Tab WireGuard chỉ chạy tiến trình NGẮN (wireguard.exe/sc.exe, timeout 15s) không có đường hủy an
    // toàn giữa chừng (QProcess::kill() lúc này có thể bỏ lại dịch vụ ở trạng thái dở dang) - CHẶN đóng
    // cho tới khi xong thay vì hỏi hủy, khác VPN hệ thống ở trên.
    if (m_wireGuardTab && m_wireGuardTab->isBusy())
    {
        QMessageBox::information(this, "Đang xử lý WireGuard",
                                 "Đang có thao tác WireGuard đang chạy (thường vài giây). Vui lòng đợi xong rồi đóng cửa sổ.");
        event->ignore();
        return;
    }
    event->accept();
}

void VpnControlWindow::buildUi()
{
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(14, 12, 14, 14);
    root->setSpacing(10);

    m_tabs = new QTabWidget(this);
    m_vpnGateTab = new VpnGateTab(this);
    m_connectivityTab = new ConnectivityTab(this);
    m_vpnTab = new VpnTab(this);
    m_wireGuardTab = new WireGuardTab(this);
    m_thirdPartyTab = new ThirdPartyVpnTab(this);
    // Nhiều VPN trực tiếp cùng lúc: tab "VPN đã cài sẵn" báo tuyến của từng VPN vào mô hình; tab "Route trùng" hiển thị + cho chọn VPN ưu tiên.
    m_routeModel = new RouteConflictModel(this);
    m_routeModel->setStoreFile(AppPaths::profileFile(QStringLiteral("vpn_route_prefs.json")));
    m_thirdPartyTab->setRouteModel(m_routeModel);
    m_routeTab = new RouteConflictsTab(m_routeModel, this);
    // Tab đầu: "Đổi IP theo quốc gia" (máy chủ công cộng VPN Gate) - đúng trải nghiệm người dùng mong muốn
    // (chọn quốc gia rồi kết nối). Tab "Kiểm tra kết nối" lọc nhanh máy chủ còn sống. Hai tab sau dành cho
    // máy chủ người dùng tự khai báo/nhập cấu hình.
    m_tabs->addTab(m_vpnGateTab, "🌍  Đổi IP theo quốc gia");
    m_tabs->addTab(m_connectivityTab, "🔎  Kiểm tra kết nối");
    m_tabs->addTab(m_vpnTab, "🔌  VPN hệ thống");
    m_tabs->addTab(m_wireGuardTab, "🔒  WireGuard");
    // VPN doanh nghiệp đã cài sẵn (FortiClient/GlobalProtect/OpenVPN/Cisco): phát hiện + mở client để kết nối.
    m_tabs->addTab(m_thirdPartyTab, "🏢  VPN đã cài sẵn");
    m_tabs->addTab(m_routeTab, "🔀  Route trùng");
    // Cảnh báo ngay trên tiêu đề tab khi có route trùng giữa các VPN đang nối.
    connect(m_routeTab, &RouteConflictsTab::duplicateCountChanged, this, [this](int count) {
        const int idx = m_tabs->indexOf(m_routeTab);
        if (idx >= 0)
            m_tabs->setTabText(idx, count > 0 ? QStringLiteral("⚠  Route trùng (%1)").arg(count) : QStringLiteral("🔀  Route trùng"));
    });
    root->addWidget(m_tabs, 1);

    // Thêm hồ sơ chế độ GlobalProtect/FortiClient ở tab "VPN hệ thống" -> chuyển sang tab "VPN đã cài sẵn" và chọn hồ sơ đó.
    connect(m_vpnTab, &VpnTab::directProfileAdded, this, [this](QString name, int protocol) {
        m_thirdPartyTab->reloadAndSelect(name, protocol);
        m_tabs->setCurrentWidget(m_thirdPartyTab);
    });

    // Bấm "Kiểm tra kết nối" ở tab VPN Gate -> chuyển sang tab Kiểm tra kết nối với địa chỉ điền sẵn.
    connect(m_vpnGateTab, &VpnGateTab::checkConnectivityRequested, this, [this](QString host, quint16 port) {
        m_connectivityTab->setTarget(host, port);
        m_tabs->setCurrentWidget(m_connectivityTab);
    });
}
