#include "RouteConflictsTab.h"

#include "VpnUiStyle.h"
#include "engine/VpnRouteConflicts.h"

#include <QCheckBox>
#include <QColor>
#include <QFont>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSplitter>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QTimer>
#include <QVBoxLayout>

RouteConflictsTab::RouteConflictsTab(RouteConflictModel* model, QWidget* parent)
    : QWidget(parent)
    , m_model(model)
{
    buildUi();
    m_rebuildTimer = new QTimer(this);
    m_rebuildTimer->setSingleShot(true);
    m_rebuildTimer->setInterval(0);
    connect(m_rebuildTimer, &QTimer::timeout, this, &RouteConflictsTab::rebuild);
    if (m_model)
        connect(m_model, &RouteConflictModel::changed, this, &RouteConflictsTab::scheduleRebuild);
    rebuild();
}

void RouteConflictsTab::buildUi()
{
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(10, 10, 10, 10);
    root->setSpacing(10);

    auto* hint = new QLabel(
        "Khi nối NHIỀU VPN cùng lúc, nếu hai VPN cùng khai một mạng đích (route trùng) thì Windows chỉ dùng một. Mỗi route trùng "
        "có một hàng ô tích: VPN được tích là VPN máy đang dùng cho route đó - tích VPN khác để chuyển ngay (không cần nối lại). "
        "Mặc định ưu tiên VPN nối trước; lựa chọn của bạn được nhớ cho lần nối sau. Route không trùng nằm ở bảng dưới.",
        this);
    hint->setWordWrap(true);
    hint->setStyleSheet(VpnUi::bannerStyle("info"));
    root->addWidget(hint);

    auto* top = new QHBoxLayout();
    m_summary = new QLabel(this);
    m_summary->setObjectName("routeSummaryLabel");
    m_summary->setStyleSheet("color: #1f2328; font-size: 12px; font-weight: bold;");
    top->addWidget(m_summary, 1);
    m_resetBtn = new QPushButton("↺ Về mặc định (VPN nối trước)", this);
    m_resetBtn->setObjectName("routeResetButton");
    m_resetBtn->setStyleSheet(VpnUi::buttonStyle());
    m_resetBtn->setCursor(Qt::PointingHandCursor);
    m_resetBtn->setToolTip("Xóa mọi lựa chọn đã lưu: mọi route trùng quay về ưu tiên VPN nối trước.");
    connect(m_resetBtn, &QPushButton::clicked, this, [this]() {
        if (m_model)
            m_model->resetPreferences();
    });
    top->addWidget(m_resetBtn);
    root->addLayout(top);

    auto* split = new QSplitter(Qt::Vertical, this);
    split->setChildrenCollapsible(false);

    m_dupGroup = new QGroupBox(this);
    m_dupGroup->setStyleSheet(VpnUi::groupStyle());
    auto* dupLay = new QVBoxLayout(m_dupGroup);
    m_dupHint = new QLabel(m_dupGroup);
    m_dupHint->setObjectName("routeDupHint");
    m_dupHint->setWordWrap(true);
    m_dupHint->setStyleSheet("color: #57606a; font-size: 12px;");
    dupLay->addWidget(m_dupHint);
    m_dupTable = new QTableWidget(0, 0, m_dupGroup);
    m_dupTable->setObjectName("routeDupTable");
    m_dupTable->setStyleSheet(VpnUi::tableStyle());
    m_dupTable->setSelectionMode(QAbstractItemView::NoSelection);
    m_dupTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_dupTable->setFocusPolicy(Qt::NoFocus);
    m_dupTable->verticalHeader()->setVisible(false);
    dupLay->addWidget(m_dupTable, 1);
    split->addWidget(m_dupGroup);

    m_uniqueGroup = new QGroupBox(this);
    m_uniqueGroup->setStyleSheet(VpnUi::groupStyle());
    auto* uniLay = new QVBoxLayout(m_uniqueGroup);
    m_uniqueTable = new QTableWidget(0, 3, m_uniqueGroup);
    m_uniqueTable->setObjectName("routeUniqueTable");
    m_uniqueTable->setHorizontalHeaderLabels({"Mạng đích", "VPN", "Ghi chú"});
    m_uniqueTable->setStyleSheet(VpnUi::tableStyle());
    m_uniqueTable->setSelectionMode(QAbstractItemView::NoSelection);
    m_uniqueTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_uniqueTable->setFocusPolicy(Qt::NoFocus);
    m_uniqueTable->verticalHeader()->setVisible(false);
    m_uniqueTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_uniqueTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_uniqueTable->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    uniLay->addWidget(m_uniqueTable, 1);
    split->addWidget(m_uniqueGroup);
    split->setStretchFactor(0, 3);
    split->setStretchFactor(1, 2);
    root->addWidget(split, 1);
}

int RouteConflictsTab::duplicateRowCount() const
{
    return m_dupTable ? m_dupTable->rowCount() : 0;
}

int RouteConflictsTab::uniqueRowCount() const
{
    return m_uniqueTable ? m_uniqueTable->rowCount() : 0;
}

void RouteConflictsTab::scheduleRebuild()
{
    if (m_rebuildTimer && !m_rebuildTimer->isActive())
        m_rebuildTimer->start();
}

void RouteConflictsTab::rebuild()
{
    if (!m_model)
        return;
    m_rebuilding = true;
    QList<RouteConflictModel::Session> cols;
    for (const auto& s : m_model->sessions())
        if (s.reported)
            cols << s;
    const auto conflicts = m_model->conflicts();
    const auto uniques = m_model->uniques();

    // ----- Bảng route trùng: [Mạng đích] [mỗi VPN một cột ô tích] [Đang dùng] -----
    m_dupTable->setUpdatesEnabled(false);
    m_dupTable->clear();
    m_dupTable->setRowCount(0);
    QStringList headers{"Mạng đích"};
    for (const auto& s : cols)
        headers << s.name;
    headers << "Đang dùng";
    m_dupTable->setColumnCount(headers.size());
    m_dupTable->setHorizontalHeaderLabels(headers);
    m_dupTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    for (int c = 1; c <= cols.size(); ++c)
        m_dupTable->horizontalHeader()->setSectionResizeMode(c, QHeaderView::ResizeToContents);
    m_dupTable->horizontalHeader()->setSectionResizeMode(headers.size() - 1, QHeaderView::Stretch);
    m_dupTable->setRowCount(conflicts.size());
    for (int row = 0; row < conflicts.size(); ++row)
    {
        const VpnRoutes::Conflict& k = conflicts[row];
        auto* net = new QTableWidgetItem(DirectVpn::routeToString(k.net));
        net->setFont([&]() {
            QFont f = net->font();
            f.setBold(true);
            return f;
        }());
        m_dupTable->setItem(row, 0, net);
        for (int c = 0; c < cols.size(); ++c)
        {
            const QString sid = cols[c].id;
            if (!k.sessionIds.contains(sid))
            {
                auto* none = new QTableWidgetItem(QStringLiteral("—"));
                none->setTextAlignment(Qt::AlignCenter);
                none->setForeground(QColor("#8c959f"));
                none->setToolTip(QStringLiteral("%1 không khai route này.").arg(cols[c].name));
                m_dupTable->setItem(row, c + 1, none);
                continue;
            }
            auto* holder = new QWidget(m_dupTable);
            holder->setObjectName("routeCheckHolder");
            holder->setStyleSheet("#routeCheckHolder { background: transparent; }"); // không để nền ô tích lệch màu với hàng bảng
            auto* lay = new QHBoxLayout(holder);
            lay->setContentsMargins(0, 0, 0, 0);
            lay->setAlignment(Qt::AlignCenter);
            auto* cb = new QCheckBox(holder);
            cb->setObjectName("routeCheck");
            cb->setChecked(sid == k.preferredId);
            cb->setCursor(Qt::PointingHandCursor);
            cb->setToolTip(QStringLiteral("Tích để máy dùng VPN \"%1\" cho %2").arg(cols[c].name, DirectVpn::routeToString(k.net)));
            lay->addWidget(cb);
            m_dupTable->setCellWidget(row, c + 1, holder);
            const IpRoute net_ = k.net;
            connect(cb, &QCheckBox::toggled, this, [this, cb, net_, sid](bool on) {
                if (m_rebuilding || !m_model)
                    return;
                if (on)
                    m_model->setPreferred(net_, sid); // phát changed() -> dựng lại bảng, bỏ tích các VPN còn lại
                else
                {
                    // Luôn phải có đúng MỘT VPN được chọn cho mỗi route trùng: bỏ tích VPN đang chọn thì tích lại.
                    QSignalBlocker block(cb);
                    cb->setChecked(true);
                }
            });
        }
        const QString prefName = m_model->sessionName(k.preferredId);
        auto* using_ = new QTableWidgetItem(prefName + (k.userChosen ? QStringLiteral("  (bạn chọn)") : QStringLiteral("  (mặc định: nối trước)")));
        using_->setForeground(QColor("#1a7f37"));
        m_dupTable->setItem(row, headers.size() - 1, using_);
    }
    m_dupTable->setUpdatesEnabled(true);

    // ----- Bảng route không trùng -----
    m_uniqueTable->setUpdatesEnabled(false);
    m_uniqueTable->setRowCount(uniques.size());
    for (int row = 0; row < uniques.size(); ++row)
    {
        const VpnRoutes::SingleRoute& u = uniques[row];
        m_uniqueTable->setItem(row, 0, new QTableWidgetItem(DirectVpn::routeToString(u.net)));
        m_uniqueTable->setItem(row, 1, new QTableWidgetItem(m_model->sessionName(u.sessionId)));
        auto* note = new QTableWidgetItem(u.note);
        note->setToolTip(u.note);
        if (!u.note.isEmpty() && u.note.contains(QStringLiteral("chồng lấn")))
            note->setForeground(QColor("#9a6700"));
        m_uniqueTable->setItem(row, 2, note);
    }
    m_uniqueTable->setUpdatesEnabled(true);

    // ----- Tiêu đề, gợi ý, tóm tắt -----
    m_dupGroup->setTitle(QStringLiteral("🔀 Route trùng (%1)").arg(conflicts.size()));
    m_uniqueGroup->setTitle(QStringLiteral("📋 Route không trùng (%1)").arg(uniques.size()));
    if (cols.isEmpty())
    {
        m_dupHint->setText("Chưa có VPN trực tiếp nào đang kết nối. Kết nối ở tab \"VPN đã cài sẵn\" (có thể nối nhiều VPN cùng lúc) - các route sẽ hiện ở đây.");
        m_dupHint->setVisible(true);
        m_dupTable->setVisible(false);
    }
    else if (conflicts.isEmpty())
    {
        m_dupHint->setText(cols.size() < 2 ? "Mới có một VPN đang kết nối - chưa có route nào để trùng. Nối thêm VPN thứ hai để so sánh."
                                           : "✓ Không có route trùng giữa các VPN đang kết nối.");
        m_dupHint->setVisible(true);
        m_dupTable->setVisible(false);
    }
    else
    {
        m_dupHint->setVisible(false);
        m_dupTable->setVisible(true);
    }
    m_summary->setText(QStringLiteral("%1 VPN đang kết nối · %2 route trùng · %3 route không trùng")
                           .arg(cols.size())
                           .arg(conflicts.size())
                           .arg(uniques.size()));
    m_resetBtn->setEnabled(m_model->savedPreferenceCount() > 0);
    m_rebuilding = false;
    if (m_lastDupCount != conflicts.size())
    {
        m_lastDupCount = static_cast<int>(conflicts.size());
        emit duplicateCountChanged(m_lastDupCount);
    }
}
