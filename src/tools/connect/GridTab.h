#pragma once

#include <QHash>
#include <QPoint>
#include <QWidget>

class ConnectSessionController;
class GridCellWidget;
class QGridLayout;
class QHBoxLayout;
class QLabel;
class QPushButton;

/// Tab "Lưới máy": xem/sắp xếp các máy đã ghép đôi trong lưới 3x3 (kiểu Mouse without Borders) bằng
/// kéo-thả, đặt nhãn "master" (CHỈ hiển thị - xem GridCell::isMaster) rồi đẩy cách bố trí đó cho mọi máy
/// liên quan - xem ConnectSessionController::pushGridLayout(). Máy này (chính nó) luôn cố định ở ô giữa,
/// không kéo đi được.
class GridTab : public QWidget
{
    Q_OBJECT

public:
    explicit GridTab(ConnectSessionController* controller, QWidget* parent = nullptr);

    // ---- Gọi từ GridCellWidget (coi như một phần triển khai của tab này) ----
    void moveOccupantToCell(const QString& peerId, int row, int col);
    void moveOccupantToPool(const QString& peerId);
    void setMaster(const QString& peerId);
    QString masterPeerId() const { return m_masterPeerId; }
    QString selfId() const;

private slots:
    void reload();                 // nạp lại TOÀN BỘ từ ConnectSessionController::lastKnownGrid() (hoặc, nếu
                                    // chưa từng đẩy/nhận lưới nào, gợi ý từ hướng (side) đã xếp qua tab "Máy
                                    // đã ghép đôi") - dùng khi mở tab lần đầu hoặc khi gridLayoutChanged().
    void onPairedPeersChanged();   // chỉ GỌT bớt (máy bị quên/không còn hợp lệ) - KHÔNG xóa sạch lưới đang
                                    // chỉnh dở của người dùng như reload() làm.
    void onApplyClicked();

private:
    void buildUi();
    void rebuildWidgets();

    ConnectSessionController* m_controller;
    QLabel* m_hintLabel{nullptr};
    QGridLayout* m_grid{nullptr};
    QWidget* m_poolArea{nullptr};
    QHBoxLayout* m_poolLayout{nullptr};
    QPushButton* m_applyBtn{nullptr};
    QLabel* m_statusLabel{nullptr};

    GridCellWidget* m_cellWidgets[3][3]{}; // [row+1][col+1], row/col thật -1..1

    // Trạng thái đang CHỈNH cục bộ (chưa chắc đã đẩy đi) - peerId -> (row, col) trong -1..1. Không có nghĩa
    // là đang ở khu "chưa xếp". Không bao gồm máy này (luôn ở (0,0) cố định).
    QHash<QString, QPoint> m_assignment;
    QString m_masterPeerId; // rỗng = chưa chọn ai
};
