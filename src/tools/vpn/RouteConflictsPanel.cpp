#include "RouteConflictsPanel.h"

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

RouteConflictsPanel::RouteConflictsPanel(RouteConflictModel* model, QWidget* parent)
    : QWidget(parent)
    , m_model(model)
{
    buildUi();
    m_rebuildTimer = new QTimer(this);
    m_rebuildTimer->setSingleShot(true);
    m_rebuildTimer->setInterval(0);
    connect(m_rebuildTimer, &QTimer::timeout, this, &RouteConflictsPanel::rebuild);
    if (m_model)
        connect(m_model, &RouteConflictModel::changed, this, &RouteConflictsPanel::scheduleRebuild);
    rebuild();
}

void RouteConflictsPanel::buildUi()
{
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(6);

    // Chữ xám gọn vài dòng.
    auto* hint = new QLabel(
        "Hai VPN cùng khai một mạng đích (route trùng) thì Windows chỉ dùng một. Gồm cả VPN do One for ALL nối lẫn VPN của phần mềm khác "
        "(FortiClient, WireGuard, OpenVPN, VPN của Windows...), đọc từ bảng định tuyến thật và tự cập nhật. Tích để ưu tiên một VPN (mặc định: "
        "VPN lên trước). One for ALL chỉ đổi được route của VPN do chính nó nối - VPN ngoài chỉ để xem; cột \"Đang dùng\" cho biết VPN nào "
        "Windows thật sự dùng (theo metric).",
        this);
    hint->setWordWrap(true);
    hint->setStyleSheet("color: #57606a; font-size: 12px;");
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
    // Nhiều VPN = nhiều cột: stylesheet chung của cửa sổ VPN ẩn thanh cuộn ngang (height: 0) - bảng này cần nó để kéo tới cột "Đang dùng".
    m_dupTable->setStyleSheet(VpnUi::tableStyle() +
                              QStringLiteral("QScrollBar:horizontal { height: 10px; background: #f0f2f5; margin: 0px; border-radius: 5px; }"
                                             "QScrollBar::handle:horizontal { background: #c0c6cc; min-width: 24px; border-radius: 5px; }"
                                             "QScrollBar::handle:horizontal:hover { background: #9aa0a6; }"
                                             "QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width: 0px; background: none; }"));
    m_dupTable->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_dupTable->setSelectionMode(QAbstractItemView::NoSelection);
    m_dupTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_dupTable->setFocusPolicy(Qt::NoFocus);
    m_dupTable->verticalHeader()->setVisible(false);
    // Cột "Đang dùng" có thể dài (tên VPN + metric + cảnh báo): cho xuống dòng thay vì bị cắt "...".
    m_dupTable->setWordWrap(true);
    m_dupTable->verticalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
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

int RouteConflictsPanel::duplicateRowCount() const
{
    return m_dupTable ? m_dupTable->rowCount() : 0;
}

int RouteConflictsPanel::uniqueRowCount() const
{
    return m_uniqueTable ? m_uniqueTable->rowCount() : 0;
}

void RouteConflictsPanel::scheduleRebuild()
{
    if (m_rebuildTimer && !m_rebuildTimer->isActive())
        m_rebuildTimer->start();
}

void RouteConflictsPanel::rebuild()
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
    {
        // Tên cột ngắt dòng ("FortiClient – Ethernet 3" -> hai dòng) + dòng "(ngoài app)" - tên dài một dòng làm bảng tràn ngang, cột "Đang dùng" bị đẩy ra ngoài.
        QString h = s.name;
        h.replace(QStringLiteral(" – "), QStringLiteral("\n"));
        headers << (s.external ? h + QStringLiteral("\n(ngoài app)") : h);
    }
    headers << "Đang dùng";
    m_dupTable->setColumnCount(headers.size());
    m_dupTable->setHorizontalHeaderLabels(headers);
    for (int c = 0; c < cols.size(); ++c)
        if (auto* h = m_dupTable->horizontalHeaderItem(c + 1))
            h->setToolTip(cols[c].name + (cols[c].external ? QStringLiteral("\nVPN của phần mềm khác - One for ALL chỉ đọc route của nó, không đổi được.")
                                                          : QStringLiteral("\nVPN do One for ALL nối.")));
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
            if (!k.hasApp)
            {
                // Mọi VPN tham gia route này đều do phần mềm khác quản lý: không có route nào One for ALL đổi được ưu tiên.
                cb->setEnabled(false);
                cb->setToolTip(QStringLiteral("Cả hai VPN đều do phần mềm khác quản lý - One for ALL không đổi được route của chúng."));
            }
            else
            {
                cb->setCursor(Qt::PointingHandCursor);
                cb->setToolTip(cols[c].external
                                   ? QStringLiteral("Tích để ưu tiên VPN \"%1\" cho %2: One for ALL hạ ưu tiên route của VPN do nó nối (route của VPN ngoài giữ nguyên).")
                                         .arg(cols[c].name, DirectVpn::routeToString(k.net))
                                   : QStringLiteral("Tích để máy dùng VPN \"%1\" cho %2").arg(cols[c].name, DirectVpn::routeToString(k.net)));
            }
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
        const QString chosen = k.userChosen ? QStringLiteral("  (bạn chọn)") : QStringLiteral("  (mặc định: nối trước)");
        QString usingText;
        QString usingColor = "#1a7f37";
        if (!k.hasExternal)
        {
            // Chỉ VPN do app nối: người thắng đúng bằng lựa chọn (metric 0 so với metric đã hạ).
            usingText = prefName + chosen;
        }
        else if (k.leaders.size() > 1)
        {
            QStringList names;
            for (const QString& id : k.leaders)
                names << m_model->sessionName(id);
            usingText = QStringLiteral("⚠ Ngang metric (%1): %2 - Windows chọn một trong số này")
                            .arg(k.cost.value(k.leaders.first()))
                            .arg(names.join(QStringLiteral(" / ")));
            usingColor = "#9a6700";
        }
        else
        {
            const QString winner = k.leaders.first();
            usingText = QStringLiteral("%1 (metric %2)").arg(m_model->sessionName(winner)).arg(k.cost.value(winner));
            if (winner != k.preferredId && k.hasApp)
            {
                usingText += QStringLiteral(" ⚠ %1 được ưu tiên nhưng metric cao hơn - không đổi được từ đây").arg(prefName);
                usingColor = "#9a6700";
            }
            else if (k.hasApp)
                usingText += chosen;
        }
        auto* using_ = new QTableWidgetItem(usingText);
        using_->setForeground(QColor(usingColor));
        using_->setToolTip(usingText);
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
        m_uniqueTable->setItem(row, 1, new QTableWidgetItem(m_model->sessionName(u.sessionId) +
                                                            (m_model->isExternal(u.sessionId) ? QStringLiteral(" (ngoài app)") : QString())));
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
    int appCount = 0;
    for (const auto& s : cols)
        if (!s.external)
            ++appCount;
    const int externalCount = static_cast<int>(cols.size()) - appCount;
    if (cols.isEmpty())
    {
        m_dupHint->setText("Chưa phát hiện VPN nào đang chạy (do One for ALL nối hoặc của phần mềm khác). Kết nối VPN - có thể nối nhiều VPN cùng lúc - các route sẽ hiện ở đây.");
        m_dupHint->setVisible(true);
        m_dupTable->setVisible(false);
    }
    else if (conflicts.isEmpty())
    {
        m_dupHint->setText(cols.size() < 2 ? "Mới có một VPN đang chạy - chưa có route nào để trùng. Nối thêm VPN thứ hai để so sánh."
                                           : "✓ Không có route trùng giữa các VPN đang chạy.");
        m_dupHint->setVisible(true);
        m_dupTable->setVisible(false);
    }
    else
    {
        m_dupHint->setVisible(false);
        m_dupTable->setVisible(true);
    }
    m_summary->setText(QStringLiteral("%1 VPN đang chạy (%2 do app nối, %3 của phần mềm khác) · %4 route trùng · %5 route không trùng")
                           .arg(cols.size())
                           .arg(appCount)
                           .arg(externalCount)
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
