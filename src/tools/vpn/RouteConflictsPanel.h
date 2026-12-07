#pragma once

#include <QPointer>
#include <QWidget>

class QGroupBox;
class QLabel;
class QPushButton;
class QTableWidget;
class QTimer;
class RouteConflictModel;

/**
 * @brief Nội dung của cửa sổ phụ "Route trùng" (v1.35.0 là tab riêng; từ v1.36.0 mở bằng nút "Route trùng" của tab "VPN đã cài sẵn" - xem
 * ThirdPartyVpnTab::routeDialog()): khi nối NHIỀU VPN cùng lúc, hai VPN có thể cùng khai một mạng đích (vd 172.16.6.0/24) -
 * Windows chỉ dùng một route. Mục liệt kê các route trùng Ở TRÊN (mỗi hàng một mạng đích, mỗi VPN một cột ô tích: ô đang tích
 * = VPN mà máy đang dùng cho route đó; tích VPN khác để chuyển ngay, không cần nối lại) và các route không trùng Ở DƯỚI
 * (kèm ghi chú chồng lấn: route dài hơn thắng). Mặc định ưu tiên VPN nối trước; lựa chọn được nhớ cho lần sau.
 * Chỉ HIỂN THỊ + chọn: việc đổi metric thật do tab "VPN đã cài sẵn" chuyển xuống tiến trình phụ của từng VPN (xem RouteConflictModel).
 * Số route trùng báo qua duplicateCountChanged() để tab chủ gắn cảnh báo lên nút/tiêu đề tab.
 * Từ v1.37.0 các "VPN" gồm CẢ VPN của phần mềm khác trên máy (FortiClient, WireGuard, VPN của Windows... - VpnRouteScanner đọc bảng định tuyến
 * thật): cột của chúng có nhãn "(ngoài app)", ô tích bị khóa khi route chỉ có VPN ngoài (One for ALL không đổi được), và cột "Đang dùng" nêu
 * VPN thắng THẬT theo metric (khác lựa chọn nếu VPN ngoài có metric thấp hơn).
 */
class RouteConflictsPanel : public QWidget
{
    Q_OBJECT

public:
    explicit RouteConflictsPanel(RouteConflictModel* model, QWidget* parent = nullptr);

    int duplicateRowCount() const;
    int uniqueRowCount() const;

signals:
    /// Số route trùng thay đổi (tab chủ dùng để gắn cảnh báo lên nút "Route trùng" và tiêu đề tab).
    void duplicateCountChanged(int count);

private:
    void buildUi();
    void scheduleRebuild();
    void rebuild();

    QPointer<RouteConflictModel> m_model;
    QLabel* m_summary{nullptr};
    QLabel* m_dupHint{nullptr};
    QGroupBox* m_dupGroup{nullptr};
    QGroupBox* m_uniqueGroup{nullptr};
    QTableWidget* m_dupTable{nullptr};
    QTableWidget* m_uniqueTable{nullptr};
    QPushButton* m_resetBtn{nullptr};
    QTimer* m_rebuildTimer{nullptr};
    bool m_rebuilding{false};
    int m_lastDupCount{-1};
};
