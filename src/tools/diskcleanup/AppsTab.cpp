#include "AppsTab.h"

#include "DiskCleanupWindow.h"
#include "DiskUiStyle.h"
#include "engine/AppScanner.h"
#include "engine/FsSafety.h"
#include "engine/RecycleBinOps.h"

#include <QCheckBox>
#include <QClipboard>
#include <QColor>
#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProcess>
#include <QProgressBar>
#include <QPushButton>
#include <QSet>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QVBoxLayout>

#include <algorithm>

using AppInventory::InstalledApp;
using AppInventory::LeftoverApp;
using AppInventory::Status;

namespace
{
constexpr int kRoleKind = Qt::UserRole;      // RowRef::Kind
constexpr int kRoleIndex = Qt::UserRole + 1; // chỉ số trong danh sách
constexpr int kRoleSort = Qt::UserRole + 2;  // khóa sắp xếp (qlonglong hoặc QString)

/// Ô có khóa sắp xếp riêng (dung lượng/ngày/xếp hạng trạng thái) thay vì so chuỗi hiển thị.
class SortItem : public QTableWidgetItem
{
public:
    using QTableWidgetItem::QTableWidgetItem;
    bool operator<(const QTableWidgetItem& other) const override
    {
        const QVariant a = data(kRoleSort), b = other.data(kRoleSort);
        if (a.typeId() == QMetaType::LongLong && b.typeId() == QMetaType::LongLong)
            return a.toLongLong() < b.toLongLong();
        return a.toString().compare(b.toString(), Qt::CaseInsensitive) < 0;
    }
};

enum Col
{
    ColName,
    ColStatus,
    ColPublisher,
    ColVersion,
    ColSize,
    ColDate,
    ColLocation,
    ColCount
};

QString fileTimeDate(qint64 ft)
{
    if (ft <= 0)
        return {};
    return QDateTime::fromMSecsSinceEpoch(ft / 10000 - 11644473600000LL).toString(QStringLiteral("yyyy-MM-dd"));
}

SortItem* makeItem(const QString& text, const QVariant& sortKey, Qt::Alignment align = Qt::AlignLeft | Qt::AlignVCenter)
{
    auto* it = new SortItem(text);
    it->setData(kRoleSort, sortKey);
    it->setTextAlignment(align);
    it->setFlags(it->flags() & ~Qt::ItemIsEditable);
    return it;
}

int statusRank(const InstalledApp& a)
{
    switch (a.status)
    {
    case Status::BrokenEntry: return 1;
    case Status::Unregistered: return 2;
    case Status::Installed: return 3;
    }
    return 3;
}
} // namespace

AppsTab::AppsTab(QWidget* parent)
    : QWidget(parent)
{
    buildUi();
    m_scanner = new AppScanner(this);
    connect(m_scanner, &AppScanner::progressText, this, [this](QString t) {
        const QString elided = m_statusLabel->fontMetrics().elidedText(t, Qt::ElideMiddle, std::max(300, m_statusLabel->width() - 20));
        m_statusLabel->setText("⏳ " + elided);
    });
    connect(m_scanner, &AppScanner::installedReady, this, &AppsTab::onInstalledReady);
    connect(m_scanner, &AppScanner::foldersReady, this, &AppsTab::onFoldersReady);
    connect(m_scanner, &AppScanner::sizeMeasured, this, &AppsTab::onSizeMeasured);
    connect(m_scanner, &AppScanner::scanFinished, this, &AppsTab::onScanFinished);
}

AppsTab::~AppsTab()
{
    if (m_scanner)
    {
        m_scanner->requestStop();
        m_scanner->wait();
    }
}

void AppsTab::buildUi()
{
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(10, 10, 10, 10);
    root->setSpacing(8);

    auto* top = new QHBoxLayout();
    m_filterCombo = new QComboBox(this);
    m_filterCombo->setObjectName("appsFilterCombo");
    m_filterCombo->setStyleSheet(DiskUi::inputStyle());
    m_filterCombo->addItems({"Tất cả", "Đang cài", "Chạy thẳng (không đăng ký)", "Đã xóa - còn sót tệp", "Mục gỡ cài đặt hỏng", "Đang chạy"});
    connect(m_filterCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) { rebuildTable(); });
    top->addWidget(m_filterCombo);

    m_searchEdit = new QLineEdit(this);
    m_searchEdit->setObjectName("appsSearchEdit");
    m_searchEdit->setStyleSheet(DiskUi::inputStyle());
    m_searchEdit->setPlaceholderText("Tìm theo tên, nhà phát hành, đường dẫn...");
    m_searchEdit->setClearButtonEnabled(true);
    connect(m_searchEdit, &QLineEdit::textChanged, this, [this](const QString&) { rebuildTable(); });
    top->addWidget(m_searchEdit, 1);

    m_systemCheck = new QCheckBox("Cả thành phần hệ thống/bản cập nhật", this);
    m_systemCheck->setObjectName("appsSystemCheck");
    m_systemCheck->setCursor(Qt::PointingHandCursor);
    connect(m_systemCheck, &QCheckBox::toggled, this, [this](bool) { rebuildTable(); });
    top->addWidget(m_systemCheck);

    m_scanBtn = new QPushButton("🔄 Quét", this);
    m_scanBtn->setObjectName("appsScanButton");
    m_scanBtn->setStyleSheet(DiskUi::primaryButtonStyle());
    m_scanBtn->setCursor(Qt::PointingHandCursor);
    connect(m_scanBtn, &QPushButton::clicked, this, &AppsTab::onScanClicked);
    top->addWidget(m_scanBtn);
    m_stopBtn = new QPushButton("Dừng", this);
    m_stopBtn->setObjectName("appsStopButton");
    m_stopBtn->setStyleSheet(DiskUi::buttonStyle());
    m_stopBtn->setCursor(Qt::PointingHandCursor);
    m_stopBtn->setVisible(false);
    connect(m_stopBtn, &QPushButton::clicked, this, &AppsTab::onStopClicked);
    top->addWidget(m_stopBtn);
    root->addLayout(top);

    m_summaryLabel = new QLabel("Bấm \"Quét\" để liệt kê ứng dụng (cả ứng dụng đã xóa còn sót tệp).", this);
    m_summaryLabel->setObjectName("appsSummaryLabel");
    m_summaryLabel->setStyleSheet("color: #1f2328; font-size: 12px; font-weight: 600;");
    root->addWidget(m_summaryLabel);

    m_table = new QTableWidget(0, ColCount, this);
    m_table->setObjectName("appsTable");
    m_table->setHorizontalHeaderLabels({"Ứng dụng", "Trạng thái", "Nhà phát hành", "Phiên bản", "Dung lượng", "Ngày cài / sửa cuối", "Vị trí"});
    auto* header = m_table->horizontalHeader();
    header->setSectionResizeMode(ColName, QHeaderView::Interactive);
    header->resizeSection(ColName, 250);
    header->setSectionResizeMode(ColStatus, QHeaderView::Interactive);
    header->resizeSection(ColStatus, 150);
    header->setSectionResizeMode(ColPublisher, QHeaderView::Interactive);
    header->resizeSection(ColPublisher, 150);
    header->setSectionResizeMode(ColVersion, QHeaderView::Interactive);
    header->resizeSection(ColVersion, 90);
    header->setSectionResizeMode(ColSize, QHeaderView::Interactive);
    header->resizeSection(ColSize, 90);
    header->setSectionResizeMode(ColDate, QHeaderView::Interactive);
    header->resizeSection(ColDate, 140);
    header->setSectionResizeMode(ColLocation, QHeaderView::Stretch);
    header->setSectionsClickable(true);
    header->setSortIndicatorShown(true);
    header->setSortIndicator(m_sortColumn, m_sortOrder);
    connect(header, &QHeaderView::sectionClicked, this, &AppsTab::onHeaderClicked);
    m_table->verticalHeader()->setVisible(false);
    m_table->verticalHeader()->setDefaultSectionSize(30);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setShowGrid(false);
    m_table->setWordWrap(false);
    m_table->setTextElideMode(Qt::ElideMiddle);
    m_table->setStyleSheet(DiskUi::tableStyle());
    connect(m_table, &QTableWidget::itemSelectionChanged, this, &AppsTab::onSelectionChanged);
    root->addWidget(m_table, 1);

    m_detail = new QPlainTextEdit(this);
    m_detail->setObjectName("appsDetail");
    m_detail->setReadOnly(true);
    m_detail->setMaximumHeight(170);
    m_detail->setPlaceholderText("Chọn một ứng dụng để xem chi tiết: vị trí các tệp, ứng dụng nào, từ đâu ra.");
    m_detail->setStyleSheet("QPlainTextEdit { background-color: #ffffff; color: #1f2328; border: 1px solid #d0d7de; border-radius: 8px; padding: 6px; font-size: 12px; }");
    root->addWidget(m_detail);

    m_progress = new QProgressBar(this);
    m_progress->setRange(0, 0);
    m_progress->setTextVisible(false);
    m_progress->setFixedHeight(5);
    m_progress->setVisible(false);
    m_progress->setStyleSheet(DiskUi::thinBarStyle());
    root->addWidget(m_progress);

    auto* bottom = new QHBoxLayout();
    m_statusLabel = new QLabel(this);
    m_statusLabel->setObjectName("appsStatusLabel");
    m_statusLabel->setStyleSheet("color: #57606a; font-size: 12px;");
    bottom->addWidget(m_statusLabel, 1);
    m_openBtn = new QPushButton("📂 Mở thư mục", this);
    m_openBtn->setObjectName("appsOpenFolderButton");
    m_openBtn->setStyleSheet(DiskUi::buttonStyle());
    m_openBtn->setCursor(Qt::PointingHandCursor);
    m_openBtn->setEnabled(false);
    connect(m_openBtn, &QPushButton::clicked, this, &AppsTab::onOpenFolderClicked);
    bottom->addWidget(m_openBtn);
    m_copyBtn = new QPushButton("📋 Chép đường dẫn", this);
    m_copyBtn->setObjectName("appsCopyPathButton");
    m_copyBtn->setStyleSheet(DiskUi::buttonStyle());
    m_copyBtn->setCursor(Qt::PointingHandCursor);
    m_copyBtn->setEnabled(false);
    connect(m_copyBtn, &QPushButton::clicked, this, &AppsTab::onCopyPathClicked);
    bottom->addWidget(m_copyBtn);
    m_deleteBtn = new QPushButton("🗑 Xóa phần sót vào Thùng rác", this);
    m_deleteBtn->setObjectName("appsDeleteButton");
    m_deleteBtn->setStyleSheet(DiskUi::dangerButtonStyle());
    m_deleteBtn->setCursor(Qt::PointingHandCursor);
    m_deleteBtn->setEnabled(false);
    connect(m_deleteBtn, &QPushButton::clicked, this, &AppsTab::onDeleteLeftoverClicked);
    bottom->addWidget(m_deleteBtn);
    root->addLayout(bottom);
}

bool AppsTab::isScanningNow() const
{
    return m_scanner && m_scanner->isRunning();
}

void AppsTab::stopScanIfRunning()
{
    if (m_scanner && m_scanner->isRunning())
        m_scanner->requestStop();
}

int AppsTab::visibleRowCount() const
{
    return m_table->rowCount();
}

void AppsTab::setDataForTest(const QList<InstalledApp>& installed, const QList<LeftoverApp>& leftovers)
{
    m_installed = installed;
    m_leftovers = leftovers;
    m_scanned = true;
    rebuildTable();
}

void AppsTab::onScanClicked()
{
    if (auto* win = qobject_cast<DiskCleanupWindow*>(window()))
        if (win->isAnyOtherTabBusy(this))
        {
            QMessageBox::warning(this, "Đang có thao tác khác",
                                 "Một tab khác trong Disk Cleanup đang quét/dọn dẹp/đổi kích thước phân vùng - hãy đợi xong để tránh xung đột trên cùng ổ đĩa, "
                                 "rồi thử lại.");
            return;
        }
    if (m_scanner->isRunning() && !m_scanner->wait(3000))
    {
        m_statusLabel->setText("⚠ Lượt quét trước chưa kết thúc - thử lại sau giây lát.");
        return;
    }
    m_installed.clear();
    m_leftovers.clear();
    m_scanned = false;
    rebuildTable();
    m_scanBtn->setVisible(false);
    m_stopBtn->setVisible(true);
    m_progress->setVisible(true);
    m_statusLabel->setText("⏳ Đang quét...");
    m_summaryLabel->setText("Đang quét...");
    m_scanner->startScan(QThread::LowPriority); // CPU/I-O nặng: nhường giao diện
}

void AppsTab::onStopClicked()
{
    m_scanner->requestStop();
    m_statusLabel->setText("Đang dừng...");
}

void AppsTab::onInstalledReady(QList<AppInventory::InstalledApp> apps)
{
    m_installed = apps;
    m_scanned = true;
    rebuildTable(); // hiện ngay danh sách đăng ký; phần còn lại bổ sung ở giai đoạn sau
}

void AppsTab::onFoldersReady(QList<AppInventory::InstalledApp> unregistered, QList<AppInventory::LeftoverApp> leftovers)
{
    m_installed.append(unregistered);
    m_leftovers = leftovers;
    rebuildTable();
}

void AppsTab::onSizeMeasured(QString id, qint64 bytes)
{
    for (InstalledApp& a : m_installed)
        if (a.id == id)
        {
            a.sizeBytes = bytes;
            a.sizeMeasured = true;
            break;
        }
    if (QTableWidgetItem* it = m_sizeItems.value(id, nullptr))
    {
        it->setText(DiskUi::formatBytes(bytes));
        it->setData(kRoleSort, QVariant::fromValue<qlonglong>(bytes));
    }
}

void AppsTab::onScanFinished(bool stopped)
{
    m_scanBtn->setVisible(true);
    m_stopBtn->setVisible(false);
    m_progress->setVisible(false);
    m_statusLabel->setText(stopped ? "Đã dừng quét (kết quả chưa đầy đủ)." : "✓ Quét xong.");
    updateSummary();
    // Sắp xếp lại một lần cho khớp dung lượng đo được (trong lúc đo bảng không tự nhảy dòng).
    m_table->sortItems(m_sortColumn, m_sortOrder);
}

void AppsTab::onHeaderClicked(int column)
{
    if (column == m_sortColumn)
        m_sortOrder = m_sortOrder == Qt::AscendingOrder ? Qt::DescendingOrder : Qt::AscendingOrder;
    else
    {
        m_sortColumn = column;
        m_sortOrder = (column == ColSize || column == ColDate) ? Qt::DescendingOrder : Qt::AscendingOrder; // dung lượng/ngày: lớn/mới nhất trước
    }
    m_table->horizontalHeader()->setSortIndicator(m_sortColumn, m_sortOrder);
    m_table->sortItems(m_sortColumn, m_sortOrder);
}

void AppsTab::updateSummary()
{
    int installed = 0, unreg = 0, broken = 0, running = 0;
    qint64 installedBytes = 0;
    QSet<QString> countedLocations;
    for (const InstalledApp& a : m_installed)
    {
        if (a.systemComponent || a.isUpdate)
            continue;
        if (a.status == Status::BrokenEntry)
            ++broken;
        else if (a.status == Status::Unregistered)
            ++unreg;
        else
            ++installed;
        if (a.running)
            ++running;
        const QString loc = a.installLocation.toLower();
        if (loc.isEmpty() || !countedLocations.contains(loc))
            installedBytes += a.sizeBytes;
        if (!loc.isEmpty())
            countedLocations.insert(loc);
    }
    qint64 leftoverBytes = 0;
    for (const LeftoverApp& l : m_leftovers)
        leftoverBytes += l.sizeBytes();
    if (!m_scanned)
        return;
    m_summaryLabel->setText(QString("%1 ứng dụng đang cài (%2, %3 đang chạy) · %4 chạy thẳng · %5 mục gỡ cài đặt hỏng · %6 ứng dụng đã xóa còn sót %7")
                                .arg(installed)
                                .arg(DiskUi::formatBytes(installedBytes))
                                .arg(running)
                                .arg(unreg)
                                .arg(broken)
                                .arg(m_leftovers.size())
                                .arg(DiskUi::formatBytes(leftoverBytes)));
}

void AppsTab::rebuildTable()
{
    const int filter = m_filterCombo->currentIndex(); // 0 tất cả, 1 đang cài, 2 chạy thẳng, 3 đã xóa, 4 hỏng
    const bool withSystem = m_systemCheck->isChecked();
    const QString needle = m_searchEdit->text().trimmed();
    auto matches = [&](const QStringList& fields) {
        if (needle.isEmpty())
            return true;
        for (const QString& f : fields)
            if (f.contains(needle, Qt::CaseInsensitive))
                return true;
        return false;
    };

    m_sizeItems.clear();
    m_table->setSortingEnabled(false);
    m_table->setRowCount(0);

    QList<int> appIdx;
    for (int i = 0; i < m_installed.size(); ++i)
    {
        const InstalledApp& a = m_installed[i];
        if ((a.systemComponent || a.isUpdate) && !withSystem)
            continue;
        if (filter == 1 && a.status != Status::Installed)
            continue;
        if (filter == 2 && a.status != Status::Unregistered)
            continue;
        if (filter == 3)
            continue;
        if (filter == 4 && a.status != Status::BrokenEntry)
            continue;
        if (filter == 5 && !a.running)
            continue;
        if (!matches({a.name, a.publisher, a.installLocation, a.version}))
            continue;
        appIdx << i;
    }
    std::stable_sort(appIdx.begin(), appIdx.end(), [&](int x, int y) { return m_installed[x].name.compare(m_installed[y].name, Qt::CaseInsensitive) < 0; });

    QList<int> leftIdx;
    if (filter == 0 || filter == 3)
        for (int i = 0; i < m_leftovers.size(); ++i)
        {
            const LeftoverApp& l = m_leftovers[i];
            QStringList fields{l.name, l.publisher};
            for (const auto& f : l.folders)
                fields << f.path;
            if (matches(fields))
                leftIdx << i;
        }

    m_table->setRowCount(leftIdx.size() + appIdx.size());
    int row = 0;
    auto place = [&](int col, QTableWidgetItem* it) { m_table->setItem(row, col, it); };

    for (int li : leftIdx)
    {
        const LeftoverApp& l = m_leftovers[li];
        auto* name = makeItem(l.name, l.name);
        name->setData(kRoleKind, RowRef::Leftover);
        name->setData(kRoleIndex, li);
        name->setForeground(QColor("#cf222e"));
        place(ColName, name);
        const QString st = l.exeCount() > 0 ? QStringLiteral("Đã xóa? (còn tệp chạy)") : QStringLiteral("Đã xóa - còn sót tệp");
        auto* status = makeItem(st, QVariant::fromValue<qlonglong>(0));
        status->setForeground(QColor("#cf222e"));
        status->setToolTip(QStringLiteral("Độ tin cậy nhận diện: %1").arg(l.confidence >= 2 ? "cao" : l.confidence == 1 ? "vừa" : "thấp"));
        place(ColStatus, status);
        place(ColPublisher, makeItem(l.publisher, l.publisher));
        place(ColVersion, makeItem(l.version, l.version));
        place(ColSize, makeItem(DiskUi::formatBytes(l.sizeBytes()), QVariant::fromValue<qlonglong>(l.sizeBytes()), Qt::AlignRight | Qt::AlignVCenter));
        const QString date = fileTimeDate(l.newestWriteTime());
        place(ColDate, makeItem(date, QVariant::fromValue<qlonglong>(l.newestWriteTime())));
        QString where = l.folders.isEmpty() ? QString() : QDir::toNativeSeparators(l.folders.first().path);
        if (l.folders.size() > 1)
            where += QStringLiteral("  (+%1 nơi khác)").arg(l.folders.size() - 1);
        auto* loc = makeItem(where, where);
        loc->setToolTip(where);
        place(ColLocation, loc);
        ++row;
    }

    for (int ai : appIdx)
    {
        const InstalledApp& a = m_installed[ai];
        auto* name = makeItem(a.name, a.name);
        name->setData(kRoleKind, RowRef::App);
        name->setData(kRoleIndex, ai);
        if (a.systemComponent || a.isUpdate)
            name->setForeground(QColor("#8c959f"));
        place(ColName, name);
        QString st = AppInventory::statusLabel(a);
        if (a.isUpdate)
            st = QStringLiteral("Bản cập nhật");
        else if (a.systemComponent)
            st = a.running ? QStringLiteral("Thành phần hệ thống · đang chạy") : QStringLiteral("Thành phần hệ thống");
        auto* status = makeItem(st, QVariant::fromValue<qlonglong>(statusRank(a)));
        if (a.status == Status::BrokenEntry || a.uninstallerMissing)
            status->setForeground(QColor("#9a6700"));
        else if (a.running)
            status->setForeground(QColor("#1a7f37"));
        else if (a.status == Status::Unregistered)
            status->setForeground(QColor("#0969da"));
        if (!a.evidence.isEmpty())
            status->setToolTip(QStringLiteral("Bằng chứng:\n• ") + a.evidence.join(QStringLiteral("\n• ")));
        else if (!a.note.isEmpty())
            status->setToolTip(a.note);
        if (!a.related.isEmpty())
            name->setToolTip(QStringLiteral("Ứng dụng này có %1 mục gỡ cài đặt khác cùng tên + nhà phát hành - xem khung chi tiết bên dưới để phân biệt.")
                                 .arg(a.related.size()));
        place(ColStatus, status);
        place(ColPublisher, makeItem(a.publisher, a.publisher));
        place(ColVersion, makeItem(a.version, a.version));
        auto* size = makeItem(a.sizeBytes > 0 ? ((a.sizeMeasured ? QString() : QStringLiteral("~")) + DiskUi::formatBytes(a.sizeBytes)) : QStringLiteral("—"),
                              QVariant::fromValue<qlonglong>(a.sizeBytes), Qt::AlignRight | Qt::AlignVCenter);
        if (!a.sizeMeasured && a.sizeBytes > 0)
            size->setToolTip(QStringLiteral("Theo khai báo của ứng dụng - đang/chưa đo thật trên đĩa."));
        place(ColSize, size);
        m_sizeItems.insert(a.id, size);
        place(ColDate, makeItem(a.installDate, a.installDate));
        const QString loc = QDir::toNativeSeparators(a.installLocation);
        auto* locItem = makeItem(loc, loc);
        locItem->setToolTip(loc);
        place(ColLocation, locItem);
        ++row;
    }

    m_table->sortItems(m_sortColumn, m_sortOrder);
    if (m_scanned)
        updateSummary();
    onSelectionChanged();
}

AppsTab::RowRef AppsTab::currentRow(bool* ok) const
{
    RowRef r;
    const auto rows = m_table->selectionModel() ? m_table->selectionModel()->selectedRows() : QModelIndexList();
    if (rows.isEmpty() || !m_table->item(rows.first().row(), ColName))
    {
        if (ok)
            *ok = false;
        return r;
    }
    const QTableWidgetItem* it = m_table->item(rows.first().row(), ColName);
    r.kind = static_cast<RowRef::Kind>(it->data(kRoleKind).toInt());
    r.index = it->data(kRoleIndex).toInt();
    if (ok)
        *ok = true;
    return r;
}

QString AppsTab::primaryPath(const RowRef& r) const
{
    if (r.kind == RowRef::Leftover)
        return r.index < m_leftovers.size() && !m_leftovers[r.index].folders.isEmpty() ? m_leftovers[r.index].folders.first().path : QString();
    if (r.index >= m_installed.size())
        return {};
    const InstalledApp& a = m_installed[r.index];
    if (!a.installLocation.isEmpty())
        return a.installLocation;
    return a.exePath.isEmpty() ? QString() : a.exePath.left(a.exePath.lastIndexOf('/'));
}

void AppsTab::onSelectionChanged()
{
    bool ok = false;
    const RowRef r = currentRow(&ok);
    if (!ok || (r.kind == RowRef::Leftover ? r.index >= m_leftovers.size() : r.index >= m_installed.size()))
    {
        m_detail->clear();
        m_openBtn->setEnabled(false);
        m_copyBtn->setEnabled(false);
        m_deleteBtn->setEnabled(false);
        return;
    }
    m_detail->setPlainText(r.kind == RowRef::Leftover ? AppInventory::describe(m_leftovers[r.index]) : AppInventory::describe(m_installed[r.index]));
    const QString path = primaryPath(r);
    m_openBtn->setEnabled(!path.isEmpty() && FsSafety::existsNoFollow(path));
    m_copyBtn->setEnabled(!path.isEmpty());
    m_deleteBtn->setEnabled(r.kind == RowRef::Leftover && !m_leftovers[r.index].folders.isEmpty() && !isScanningNow());
}

void AppsTab::onOpenFolderClicked()
{
    bool ok = false;
    const RowRef r = currentRow(&ok);
    if (!ok)
        return;
    const QString path = primaryPath(r);
    const QString winDir = FsSafety::windowsDirectory();
    if (path.isEmpty() || winDir.isEmpty())
        return;
    // Đường dẫn tuyệt đối tới explorer.exe - không để Windows tự tìm theo thư mục làm việc/PATH.
    QProcess::startDetached(QDir::toNativeSeparators(winDir + "/explorer.exe"), {QDir::toNativeSeparators(path)});
}

void AppsTab::onCopyPathClicked()
{
    bool ok = false;
    const RowRef r = currentRow(&ok);
    if (!ok)
        return;
    const QString path = primaryPath(r);
    if (!path.isEmpty())
        QGuiApplication::clipboard()->setText(QDir::toNativeSeparators(path));
}

void AppsTab::onDeleteLeftoverClicked()
{
    bool ok = false;
    const RowRef r = currentRow(&ok);
    if (!ok || r.kind != RowRef::Leftover || r.index >= m_leftovers.size() || isScanningNow())
        return;
    if (auto* win = qobject_cast<DiskCleanupWindow*>(window()))
        if (win->isAnyOtherTabBusy(this))
        {
            QMessageBox::warning(this, "Đang có thao tác khác",
                                 "Một tab khác trong Disk Cleanup đang quét/dọn dẹp/đổi kích thước phân vùng - hãy đợi xong rồi thử lại.");
            return;
        }
    const LeftoverApp app = m_leftovers[r.index];
    {
        // Kết quả quét có thể đã cũ (ứng dụng vừa được mở/cài sau lượt quét): đọc lại tiến trình đang chạy + danh sách ứng dụng ngay bây giờ.
        QList<InstalledApp> current = AppInventory::listInstalled(qEnvironmentVariable("LOCALAPPDATA"));
        for (const InstalledApp& a : m_installed)
            if (a.source == AppInventory::Source::Unregistered)
                current << a;
        const QString block = AppInventory::deleteBlockReason(app, current, AppInventory::listRunningImages());
        if (!block.isEmpty())
        {
            m_statusLabel->setText("⛔ Không xóa: " + block);
            QMessageBox::warning(this, "Không xóa - có thể là ứng dụng đang dùng", block);
            return;
        }
    }
    const QStringList protectedDirs = FsSafety::systemProtectedDirs();
    QStringList paths, skipped;
    qint64 total = 0;
    for (const auto& f : app.folders)
    {
        const QString why = !FsSafety::unsafeCleanupRootReason(f.path, protectedDirs).isEmpty()
                                ? FsSafety::unsafeCleanupRootReason(f.path, protectedDirs)
                                : FsSafety::unsafeShellPathReason(f.path);
        const QString recycle = why.isEmpty() ? RecycleBinOps::notRecyclableReason(f.path, f.sizeBytes) : why;
        if (!recycle.isEmpty())
        {
            skipped << QDir::toNativeSeparators(f.path) + "\n      (" + recycle + ")";
            continue;
        }
        paths << f.path;
        total += f.sizeBytes;
    }
    if (!skipped.isEmpty())
        QMessageBox::warning(this, "Không thể đưa vào Thùng rác",
                             QString("%1 thư mục KHÔNG thể đưa vào Thùng rác (khôi phục được) nên được GIỮ NGUYÊN:\n\n  • %2")
                                 .arg(skipped.size())
                                 .arg(skipped.join("\n  • ")));
    if (paths.isEmpty())
        return;

    QStringList nativePaths;
    for (const QString& p : paths)
        nativePaths << QDir::toNativeSeparators(p);
    QString text = QString("Chuyển %1 thư mục còn sót của \"%2\" (%3) vào Thùng rác?\n\n  • %4\n\nĐây chỉ là dữ liệu còn lại (cấu hình, bộ nhớ đệm, nhật ký) của ứng dụng "
                           "đã xóa; vẫn khôi phục được từ Thùng rác.")
                       .arg(paths.size())
                       .arg(app.name, DiskUi::formatBytes(total))
                       .arg(nativePaths.join("\n  • "));
    if (app.exeCount() > 0)
        text += "\n\n⚠ Còn tệp chạy trong các thư mục này - nếu đây là ứng dụng chạy thẳng đang dùng, bạn sẽ mất nó. Chỉ xóa khi chắc chắn đã gỡ.";
    if (QMessageBox::question(this, "Xóa phần sót", text, QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
        return;

    QString error;
    const bool moved = RecycleBinOps::moveToRecycleBin(paths, &error);
    int gone = 0;
    for (const QString& p : paths)
        if (!FsSafety::existsNoFollow(p))
            ++gone;
    if (gone == paths.size())
    {
        m_leftovers.removeAt(r.index);
        rebuildTable();
        m_statusLabel->setText(QString("✓ Đã chuyển %1 thư mục vào Thùng rác.").arg(gone));
        return;
    }
    m_statusLabel->setText(QString("⚠ Chỉ chuyển được %1/%2 thư mục vào Thùng rác.").arg(gone).arg(paths.size()));
    if (!moved)
        QMessageBox::critical(this, "Lỗi", QString("Chỉ chuyển được %1/%2 thư mục vào Thùng rác.\n%3").arg(gone).arg(paths.size()).arg(error));
}
