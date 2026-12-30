#include "GridTab.h"

#include "ConnectUiStyle.h"
#include "engine/ConnectSessionController.h"
#include "model/GridLayout.h"

#include <QApplication>
#include <QContextMenuEvent>
#include <QDrag>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QPushButton>
#include <QVBoxLayout>

namespace
{
const char kPeerMimeType[] = "application/x-o4all-peer";
}

/// Một ô trong lưới 3x3 (row/col thật -1..1, cố định) HOẶC một "khối" trong khu "chưa xếp" (isPoolChip=true,
/// không có vị trí cố định - chỉ mang theo peerId). Hiển thị tên máy (rỗng = ô lưới trống), kéo-thả để đổi
/// chỗ, chuột phải để đặt/bỏ nhãn "master" + đưa về "chưa xếp".
class GridCellWidget : public QFrame
{
public:
    GridCellWidget(GridTab* owner, int row, int col, bool isPoolChip, QWidget* parent)
        : QFrame(parent), m_owner(owner), m_row(row), m_col(col), m_isPoolChip(isPoolChip)
    {
        setAcceptDrops(true);
        if (isPoolChip)
            setFixedSize(108, 40);
        else
            setFixedSize(108, 72);
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(6, 4, 6, 4);
        m_label = new QLabel(this);
        m_label->setAlignment(Qt::AlignCenter);
        m_label->setWordWrap(true);
        layout->addWidget(m_label);
        applyStyle();
    }

    void setOccupant(const QString& peerId, const QString& name, bool isSelf, bool isMaster)
    {
        m_peerId = peerId;
        m_isSelf = isSelf;
        m_isMaster = isMaster;
        if (peerId.isEmpty())
            m_label->setText(m_isPoolChip ? QString() : "+");
        else
            m_label->setText((isMaster ? QString("👑 ") : QString()) + name + (isSelf ? "\n(máy này)" : QString()));
        applyStyle();
    }

    QString peerId() const { return m_peerId; }

protected:
    void mousePressEvent(QMouseEvent* event) override
    {
        if (event->button() == Qt::LeftButton)
            m_dragStart = event->pos();
        QFrame::mousePressEvent(event);
    }

    void mouseMoveEvent(QMouseEvent* event) override
    {
        if (!(event->buttons() & Qt::LeftButton) || m_peerId.isEmpty() || m_isSelf)
        {
            QFrame::mouseMoveEvent(event);
            return;
        }
        if ((event->pos() - m_dragStart).manhattanLength() < QApplication::startDragDistance())
        {
            QFrame::mouseMoveEvent(event);
            return;
        }

        auto* drag = new QDrag(this);
        auto* mime = new QMimeData();
        mime->setData(kPeerMimeType, m_peerId.toUtf8());
        drag->setMimeData(mime);
        drag->setPixmap(grab());
        drag->exec(Qt::MoveAction);
    }

    void dragEnterEvent(QDragEnterEvent* event) override
    {
        if (event->mimeData()->hasFormat(kPeerMimeType) && !m_isSelf)
            event->acceptProposedAction();
    }

    void dropEvent(QDropEvent* event) override
    {
        if (!event->mimeData()->hasFormat(kPeerMimeType) || m_isSelf)
            return;
        const QString droppedId = QString::fromUtf8(event->mimeData()->data(kPeerMimeType));
        if (droppedId.isEmpty() || droppedId == m_owner->selfId())
            return;
        if (m_isPoolChip)
            m_owner->moveOccupantToPool(droppedId);
        else
            m_owner->moveOccupantToCell(droppedId, m_row, m_col);
        event->acceptProposedAction();
    }

    void contextMenuEvent(QContextMenuEvent* event) override
    {
        if (m_peerId.isEmpty())
            return;
        QMenu menu(this);
        QAction* masterAction = menu.addAction(m_isMaster ? "👑 Đang là master (bấm để bỏ)" : "👑 Đặt làm master");
        QAction* unassignAction = (!m_isPoolChip && !m_isSelf) ? menu.addAction("↩ Đưa về \"chưa xếp\"") : nullptr;
        QAction* chosen = menu.exec(event->globalPos());
        if (chosen == masterAction)
            m_owner->setMaster(m_isMaster ? QString() : m_peerId);
        else if (unassignAction && chosen == unassignAction)
            m_owner->moveOccupantToPool(m_peerId);
    }

private:
    void applyStyle()
    {
        QString bg = "#ffffff";
        QString border = "#d0d7de";
        QString style = (m_peerId.isEmpty() && !m_isPoolChip) ? "dashed" : "solid";
        if (m_isSelf) { bg = "#ddf4ff"; border = "#54aeff"; }
        else if (!m_peerId.isEmpty()) { bg = "#f6f8fa"; border = "#8c959f"; }
        if (m_isMaster)
            border = "#9a6700";
        setStyleSheet(QString("QFrame { background-color: %1; border: 1px %2 %3; border-radius: 10px; }")
                          .arg(bg, style, border));
        m_label->setStyleSheet("background: transparent; color: #1f2328; font-size: 11px; font-weight: 600; border: none;");
    }

    GridTab* m_owner;
    int m_row;
    int m_col;
    bool m_isPoolChip;
    QString m_peerId;
    bool m_isSelf{false};
    bool m_isMaster{false};
    QLabel* m_label{nullptr};
    QPoint m_dragStart;
};

/// Khu "chưa xếp": thả một máy đang ở trong lưới vào đây để gỡ nó ra khỏi lưới (không gỡ ghép đôi, chỉ
/// không nằm trong lần đẩy lưới kế tiếp).
class PoolAreaWidget : public QFrame
{
public:
    PoolAreaWidget(GridTab* owner, QWidget* parent) : QFrame(parent), m_owner(owner) { setAcceptDrops(true); }

protected:
    void dragEnterEvent(QDragEnterEvent* event) override
    {
        if (event->mimeData()->hasFormat(kPeerMimeType))
            event->acceptProposedAction();
    }

    void dropEvent(QDropEvent* event) override
    {
        const QString id = QString::fromUtf8(event->mimeData()->data(kPeerMimeType));
        if (id.isEmpty() || id == m_owner->selfId())
            return;
        m_owner->moveOccupantToPool(id);
        event->acceptProposedAction();
    }

private:
    GridTab* m_owner;
};

GridTab::GridTab(ConnectSessionController* controller, QWidget* parent)
    : QWidget(parent)
    , m_controller(controller)
{
    buildUi();
    connect(m_controller, &ConnectSessionController::pairedPeersChanged, this, &GridTab::onPairedPeersChanged);
    connect(m_controller, &ConnectSessionController::gridLayoutChanged, this, &GridTab::reload);
    reload();
}

QString GridTab::selfId() const
{
    return m_controller->localIdentity().id;
}

void GridTab::buildUi()
{
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(10, 10, 10, 10);
    root->setSpacing(10);

    m_hintLabel = new QLabel(
        "Kéo-thả để xếp các máy đã ghép đôi vào lưới 3x3 xung quanh máy này (luôn ở giữa, không kéo đi được). "
        "Chuột phải vào một máy để đặt làm \"master\" (chỉ là nhãn hiển thị cho mọi người thấy ai đang chủ trì, "
        "KHÔNG tự cấp quyền điều khiển gì). Bấm \"Đồng bộ lưới\" để gửi cách bố trí này cho mọi máy liên quan - "
        "khi đó hai máy KỀ NHAU trong lưới nhưng chưa từng ghép đôi trực tiếp sẽ tự ghép đôi với nhau.",
        this);
    m_hintLabel->setWordWrap(true);
    m_hintLabel->setStyleSheet("color: #57606a; font-size: 11px;");
    root->addWidget(m_hintLabel);

    auto* gridRow = new QHBoxLayout();
    gridRow->addStretch();
    auto* gridContainer = new QWidget(this);
    m_grid = new QGridLayout(gridContainer);
    m_grid->setSpacing(6);
    for (int r = -1; r <= 1; ++r)
    {
        for (int c = -1; c <= 1; ++c)
        {
            auto* cell = new GridCellWidget(this, r, c, false, gridContainer);
            m_cellWidgets[r + 1][c + 1] = cell;
            m_grid->addWidget(cell, r + 1, c + 1);
        }
    }
    gridRow->addWidget(gridContainer);
    gridRow->addStretch();
    root->addLayout(gridRow);

    auto* poolLabel = new QLabel("CHƯA XẾP (kéo vào lưới ở trên, hoặc kéo một máy trong lưới xuống đây để gỡ ra)", this);
    poolLabel->setStyleSheet("color: #57606a; font-size: 10px; font-weight: bold; letter-spacing: 0.5px;");
    root->addWidget(poolLabel);

    m_poolArea = new PoolAreaWidget(this, this);
    m_poolArea->setMinimumHeight(56);
    m_poolArea->setStyleSheet("QFrame { background-color: #f6f8fa; border: 1px dashed #d0d7de; border-radius: 10px; }");
    m_poolLayout = new QHBoxLayout(m_poolArea);
    m_poolLayout->setContentsMargins(8, 6, 8, 6);
    m_poolLayout->setSpacing(6);
    m_poolLayout->addStretch();
    root->addWidget(m_poolArea);

    auto* btnRow = new QHBoxLayout();
    m_applyBtn = new QPushButton("🔄 Đồng bộ lưới", this);
    m_applyBtn->setStyleSheet(ConnectUi::primaryButtonStyle());
    m_applyBtn->setCursor(Qt::PointingHandCursor);
    connect(m_applyBtn, &QPushButton::clicked, this, &GridTab::onApplyClicked);
    btnRow->addWidget(m_applyBtn);
    m_statusLabel = new QLabel(this);
    m_statusLabel->setWordWrap(true);
    btnRow->addWidget(m_statusLabel, 1);
    root->addLayout(btnRow);

    root->addStretch();
}

void GridTab::reload()
{
    const QList<GridCell> grid = m_controller->lastKnownGrid();
    const QString self = selfId();
    m_assignment.clear();
    m_masterPeerId.clear();

    if (!grid.isEmpty())
    {
        for (const GridCell& c : grid)
        {
            if (c.id == self)
            {
                if (c.isMaster)
                    m_masterPeerId = self;
                continue;
            }
            if (c.id.isEmpty())
                continue;
            m_assignment.insert(c.id, QPoint(c.row, c.col));
            if (c.isMaster)
                m_masterPeerId = c.id;
        }
    }
    else
    {
        // Chưa từng đẩy/nhận lưới nào - gợi ý ban đầu từ hướng (side) đã xếp qua tab "Máy đã ghép đôi".
        for (const PairedPeer& p : m_controller->pairedPeers())
        {
            switch (p.side)
            {
                case ScreenSide::Left:   m_assignment.insert(p.id, QPoint(0, -1)); break;
                case ScreenSide::Right:  m_assignment.insert(p.id, QPoint(0, 1));  break;
                case ScreenSide::Top:    m_assignment.insert(p.id, QPoint(-1, 0)); break;
                case ScreenSide::Bottom: m_assignment.insert(p.id, QPoint(1, 0));  break;
                case ScreenSide::None:   break; // ở "chưa xếp"
            }
        }
    }
    rebuildWidgets();
}

void GridTab::onPairedPeersChanged()
{
    // Chỉ GỌT bớt máy không còn hợp lệ (bị quên) - KHÔNG xóa sạch lưới đang chỉnh dở như reload() làm, kẻo
    // mỗi lần người dùng đổi một công tắc bất kỳ ở tab khác (vd tự kết nối) lại làm mất hết việc đang kéo-thả.
    QSet<QString> validIds;
    for (const PairedPeer& p : m_controller->pairedPeers())
        validIds.insert(p.id);

    for (auto it = m_assignment.begin(); it != m_assignment.end();)
    {
        if (!validIds.contains(it.key()))
            it = m_assignment.erase(it);
        else
            ++it;
    }
    if (!m_masterPeerId.isEmpty() && m_masterPeerId != selfId() && !validIds.contains(m_masterPeerId))
        m_masterPeerId.clear();
    rebuildWidgets();
}

void GridTab::rebuildWidgets()
{
    const QString self = selfId();
    QHash<QString, QString> names;
    names[self] = m_controller->localIdentity().machineName;
    for (const PairedPeer& p : m_controller->pairedPeers())
        names[p.id] = p.machineName;

    for (int r = -1; r <= 1; ++r)
    {
        for (int c = -1; c <= 1; ++c)
        {
            GridCellWidget* w = m_cellWidgets[r + 1][c + 1];
            if (r == 0 && c == 0)
            {
                w->setOccupant(self, names.value(self), true, m_masterPeerId == self);
                continue;
            }
            QString occupantId;
            for (auto it = m_assignment.constBegin(); it != m_assignment.constEnd(); ++it)
            {
                if (it.value() == QPoint(r, c))
                {
                    occupantId = it.key();
                    break;
                }
            }
            w->setOccupant(occupantId, names.value(occupantId), false, !occupantId.isEmpty() && m_masterPeerId == occupantId);
        }
    }

    QLayoutItem* item;
    while ((item = m_poolLayout->takeAt(0)) != nullptr)
    {
        if (QWidget* w = item->widget())
            w->deleteLater();
        delete item;
    }
    for (const PairedPeer& p : m_controller->pairedPeers())
    {
        if (m_assignment.contains(p.id))
            continue;
        auto* chip = new GridCellWidget(this, 0, 0, true, m_poolArea);
        chip->setOccupant(p.id, p.machineName, false, m_masterPeerId == p.id);
        m_poolLayout->addWidget(chip);
    }
    m_poolLayout->addStretch();
}

void GridTab::moveOccupantToCell(const QString& peerId, int row, int col)
{
    if (peerId.isEmpty() || peerId == selfId() || (row == 0 && col == 0))
        return;

    QString occupantAtTarget;
    for (auto it = m_assignment.constBegin(); it != m_assignment.constEnd(); ++it)
    {
        if (it.key() != peerId && it.value() == QPoint(row, col))
        {
            occupantAtTarget = it.key();
            break;
        }
    }

    const bool hadOldPos = m_assignment.contains(peerId);
    const QPoint oldPos = m_assignment.value(peerId);
    m_assignment[peerId] = QPoint(row, col);
    if (!occupantAtTarget.isEmpty())
    {
        if (hadOldPos)
            m_assignment[occupantAtTarget] = oldPos; // đổi chỗ cho nhau
        else
            m_assignment.remove(occupantAtTarget); // máy đến từ "chưa xếp" - đẩy máy ở ô đích về đó
    }
    rebuildWidgets();
}

void GridTab::moveOccupantToPool(const QString& peerId)
{
    if (peerId.isEmpty() || peerId == selfId())
        return;
    m_assignment.remove(peerId);
    rebuildWidgets();
}

void GridTab::setMaster(const QString& peerId)
{
    m_masterPeerId = peerId;
    rebuildWidgets();
}

void GridTab::onApplyClicked()
{
    const QString self = selfId();
    QHash<QString, QString> names;
    for (const PairedPeer& p : m_controller->pairedPeers())
        names[p.id] = p.machineName;

    QList<GridCell> cells;
    cells.append(GridCell{self, m_controller->localIdentity().machineName, 0, 0, m_masterPeerId == self});
    for (auto it = m_assignment.constBegin(); it != m_assignment.constEnd(); ++it)
        cells.append(GridCell{it.key(), names.value(it.key(), it.key()), it.value().x(), it.value().y(),
                              m_masterPeerId == it.key()});

    QString err;
    if (m_controller->pushGridLayout(cells, &err))
    {
        m_statusLabel->setText("✓ Đã đồng bộ lưới.");
        m_statusLabel->setStyleSheet("color: #1a7f37; font-size: 11px;");
    }
    else
    {
        m_statusLabel->setText("⚠ " + err);
        m_statusLabel->setStyleSheet("color: #cf222e; font-size: 11px;");
    }
}
