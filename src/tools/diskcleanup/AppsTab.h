#pragma once

#include <QHash>
#include <QList>
#include <QWidget>

#include "engine/AppInventory.h"

class AppScanner;
class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QProgressBar;
class QPushButton;
class QTableWidget;
class QTableWidgetItem;

/**
 * @brief Tab "Ứng dụng" (v1.34.0, thay tab "Tìm tệp lớn"): danh sách toàn bộ ứng dụng như "Programs and Features"/"Ứng dụng đã cài đặt" của
 * Windows + ứng dụng chạy thẳng + ỨNG DỤNG ĐÃ XÓA MÀ CÒN SÓT TỆP (mỗi mục sót ghi rõ của ứng dụng nào và bằng chứng "từ đâu ra").
 * Quét chỉ đọc; xóa phần sót luôn qua Thùng rác và có xác nhận.
 */
class AppsTab : public QWidget
{
    Q_OBJECT

public:
    explicit AppsTab(QWidget* parent = nullptr);
    ~AppsTab() override;

    bool isScanningNow() const;
    void stopScanIfRunning();

    /// Số dòng đang hiện trong bảng (sau lọc).
    int visibleRowCount() const;
    /// CHỈ cho test UI: nạp dữ liệu giả, không quét máy thật.
    void setDataForTest(const QList<AppInventory::InstalledApp>& installed, const QList<AppInventory::LeftoverApp>& leftovers);

private slots:
    void onScanClicked();
    void onStopClicked();
    void onInstalledReady(QList<AppInventory::InstalledApp> apps);
    void onFoldersReady(QList<AppInventory::InstalledApp> unregistered, QList<AppInventory::LeftoverApp> leftovers);
    void onSizeMeasured(QString id, qint64 bytes);
    void onScanFinished(bool stopped);
    void onSelectionChanged();
    void onHeaderClicked(int column);
    void onOpenFolderClicked();
    void onCopyPathClicked();
    void onDeleteLeftoverClicked();
    void rebuildTable();

private:
    struct RowRef
    {
        enum Kind
        {
            App,
            Leftover
        };
        Kind kind{App};
        int index{0};
    };

    void buildUi();
    void updateSummary();
    RowRef currentRow(bool* ok) const;
    QString primaryPath(const RowRef& r) const;

    AppScanner* m_scanner{nullptr};
    QComboBox* m_filterCombo{nullptr};
    QLineEdit* m_searchEdit{nullptr};
    QCheckBox* m_systemCheck{nullptr};
    QPushButton* m_scanBtn{nullptr};
    QPushButton* m_stopBtn{nullptr};
    QProgressBar* m_progress{nullptr};
    QLabel* m_statusLabel{nullptr};
    QLabel* m_summaryLabel{nullptr};
    QTableWidget* m_table{nullptr};
    QPlainTextEdit* m_detail{nullptr};
    QPushButton* m_openBtn{nullptr};
    QPushButton* m_copyBtn{nullptr};
    QPushButton* m_deleteBtn{nullptr};

    QList<AppInventory::InstalledApp> m_installed; // registry + Store (+ chạy thẳng nối thêm sau giai đoạn 2)
    QList<AppInventory::LeftoverApp> m_leftovers;
    QHash<QString, QTableWidgetItem*> m_sizeItems; // id -> ô dung lượng đang hiện (cập nhật dần khi đo)
    int m_sortColumn{1};
    Qt::SortOrder m_sortOrder{Qt::AscendingOrder};
    bool m_scanned{false};
};
