#pragma once

#include <QList>
#include <QMap>
#include <QPointer>
#include <QWidget>

#include "direct/DirectVpnTypes.h"
#include "model/ThirdPartyVpnProfile.h"

class QDialog;
class QLabel;
class QPushButton;
class QTableWidget;
class DirectVpnSession;
class RouteConflictModel;
class RouteConflictsPanel;

/// Tab "VPN đã cài sẵn": phát hiện các hồ sơ VPN đã cấu hình bởi phần mềm bên thứ ba (FortiClient,
/// GlobalProtect, OpenVPN, Cisco Secure Client). Hồ sơ FortiClient SSL-VPN và GlobalProtect KẾT NỐI TRỰC TIẾP
/// được ngay trong ứng dụng (nhập tài khoản ở đây, không cần mở phần mềm của họ - xem direct/); mọi hồ sơ
/// vẫn "Mở phần mềm" được. Chỉ đọc tên + địa chỉ máy chủ, KHÔNG đọc/giải mã mật khẩu đã lưu của phần mềm đó.
/// Ngoài ra liệt kê cả hồ sơ NGƯỜI DÙNG TỰ THÊM ở chế độ GlobalProtect/FortiClient của hộp thoại "Thêm hồ sơ VPN"
/// (kho engine/DirectProfileStore.h) - đánh dấu "tự thêm", xóa được tại đây.
///
/// Từ v1.35.0 NỐI ĐƯỢC NHIỀU VPN CÙNG LÚC: mỗi hồ sơ một phiên riêng (một tiến trình phụ nâng quyền + một adapter ảo tên riêng
/// "OneForAll - <tên hồ sơ>"). Các tuyến mỗi VPN đặt lên adapter được báo vào RouteConflictModel (tab "Route trùng"); khi hai VPN
/// khai cùng một mạng đích, metric tuyến được đẩy xuống đúng phiên theo lựa chọn ưu tiên của người dùng.
/// Từ v1.36.0 "Route trùng" (RouteConflictsPanel, trước đó là tab riêng) mở bằng nút "Route trùng" của tab này, trong một cửa sổ phụ không
/// chặn (tab đã kín chỗ ở cỡ cửa sổ mặc định - hiện inline sẽ ép mất bảng hồ sơ); nút đổi sang "⚠ Route trùng (N)" màu hổ phách khi có
/// route trùng, và số route trùng báo qua duplicateRouteCountChanged() để cửa sổ gắn cảnh báo lên tiêu đề tab.
class ThirdPartyVpnTab : public QWidget
{
    Q_OBJECT

public:
    explicit ThirdPartyVpnTab(QWidget* parent = nullptr);
    ~ThirdPartyVpnTab() override;

    /// Mô hình route trùng (cửa sổ VPN tạo và truyền vào): tab dựng cửa sổ phụ "Route trùng" từ mô hình này. Gọi MỘT lần ngay sau khi tạo tab.
    void setRouteModel(RouteConflictModel* model);
    /// Nội dung + cửa sổ phụ "Route trùng" (nullptr nếu chưa gọi setRouteModel) - cho test/ảnh chụp.
    RouteConflictsPanel* routePanel() const { return m_routePanel; }
    QDialog* routeDialog() const { return m_routeDialog; }
    /// Ẩn các cửa sổ phụ của tab (khi cửa sổ VPN đóng - cửa sổ phụ độc lập, không tự ẩn theo cửa sổ cha).
    void hideSubWindows();

    /// Đang có ít nhất một phiên kết nối trực tiếp (đang nối hoặc đã nối).
    bool isDirectActive() const;
    /// Số phiên đang nối/đã nối.
    int activeSessionCount() const { return static_cast<int>(m_active.size()); }
    /// Quét lại rồi chọn hồ sơ TỰ THÊM (chế độ GlobalProtect/FortiClient của hộp thoại "Thêm hồ sơ VPN") có tên + giao thức này.
    void reloadAndSelect(const QString& name, int protocol);
    /// Ngắt MỌI phiên trực tiếp và chờ các tiến trình phụ gỡ tuyến/adapter (đóng cửa sổ/thoát ứng dụng).
    void shutdownDirect(int waitMs);

    /// CHỈ test: dựng/bỏ một phiên giả (không khởi chạy tiến trình phụ) để kiểm cột trạng thái, nút và mô hình route.
    void addFakeSessionForTest(const QString& profileKey, const QString& displayName, bool connected);
    void removeFakeSessionForTest(const QString& profileKey);

signals:
    /// Số route trùng giữa các VPN đang nối thay đổi (cửa sổ dùng để gắn "⚠" + số lên tiêu đề tab "VPN đã cài sẵn").
    void duplicateRouteCountChanged(int count);

private slots:
    void onRefreshClicked();
    void onOpenClicked();
    void onDirectConnectClicked();
    void onDirectDisconnectClicked();
    void onDisconnectAllClicked();
    void onForgetCredentialsClicked();
    void onRemoveCustomClicked();
    void onRowSelectionChanged();

private:
    /// Một phiên VPN trực tiếp đang chạy + ngữ cảnh đăng nhập của nó (mỗi hồ sơ một bản).
    struct Active
    {
        QString key;     ///< clientName|name - khóa hồ sơ (cũng là mã phiên trong mô hình route)
        QString name;
        QString server;
        DirectProtocol protocol{DirectProtocol::None};
        QString adapterName;
        DirectVpnSession* session{nullptr};
        bool usingSaved{false};       ///< phiên này dùng tài khoản đã lưu trong Windows Credential Manager
        bool ipsec{false};            ///< cần lưu/đọc PSK
        /// Người dùng tích "Lưu": CHỈ lưu sau khi đăng nhập THÀNH CÔNG (không lưu mật khẩu sai) - giữ tạm trong bộ nhớ tới lúc đó rồi xóa trắng.
        bool pendingSave{false};
        QString pendingUser, pendingPass, pendingPsk;
        bool connected{false};
        bool fake{false};             ///< CHỈ test
    };

    void buildUi();
    void reload();
    void updateButtons();
    const ThirdPartyVpnProfile* selected() const;
    static QString keyOf(const ThirdPartyVpnProfile& p) { return p.clientName + QLatin1Char('|') + p.name; }
    bool isProfileActive(const ThirdPartyVpnProfile& p) const { return m_active.contains(keyOf(p)); }
    bool askCredentials(const ThirdPartyVpnProfile& p, QString* user, QString* pass, QString* psk, bool* save);
    void clearPending(Active* a);
    void wireSession(Active* a);
    void finishActive(const QString& key);
    QString uniqueAdapterName(const QString& profileName) const;
    QString stateText(const QString& key) const;

    QTableWidget* m_table{nullptr}; // [Phần mềm][Tên hồ sơ][Máy chủ / Portal][Kết nối trực tiếp][Trạng thái]
    QPushButton* m_refreshBtn{nullptr};
    QPushButton* m_openBtn{nullptr};
    QPushButton* m_directBtn{nullptr};
    QPushButton* m_directStopBtn{nullptr};
    QPushButton* m_stopAllBtn{nullptr};
    QPushButton* m_forgetBtn{nullptr};
    QPushButton* m_removeCustomBtn{nullptr}; ///< xóa hồ sơ tự thêm (chỉ hiện khi dòng chọn là hồ sơ tự thêm)
    QLabel* m_statusLabel{nullptr};
    QLabel* m_directLabel{nullptr};
    QPushButton* m_routeBtn{nullptr};   ///< "Route trùng" - ẩn tới khi có mô hình route
    QDialog* m_routeDialog{nullptr};    ///< cửa sổ phụ không chặn chứa m_routePanel
    RouteConflictsPanel* m_routePanel{nullptr};

    QList<ThirdPartyVpnProfile> m_profiles;
    QMap<QString, Active*> m_active; ///< khóa hồ sơ -> phiên (sở hữu)
    QPointer<RouteConflictModel> m_routeModel;
};
