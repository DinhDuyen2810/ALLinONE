#pragma once

#include "AppInventory.h"

#include <QList>
#include <QString>
#include <QThread>
#include <atomic>

/**
 * @brief Quét danh sách ứng dụng trên một luồng riêng (v1.34.0), theo 3 giai đoạn để giao diện hiện kết quả sớm:
 *  1. installedReady: ứng dụng theo registry + Store (vài giây);
 *  2. foldersReady: ứng dụng chạy thẳng + ứng dụng đã xóa còn sót tệp (duyệt AppData/ProgramData/Program Files - chục giây);
 *  3. sizeMeasured: dung lượng THẬT từng ứng dụng (duyệt thư mục cài - lâu nhất, cập nhật dần).
 * CHỈ ĐỌC. Dừng được bất cứ lúc nào (requestStop).
 */
class AppScanner : public QThread
{
    Q_OBJECT

public:
    explicit AppScanner(QObject* parent = nullptr);
    ~AppScanner() override;

    /// Quét sót nhỏ hơn ngưỡng này thì bỏ (mặc định 0 = liệt kê hết; giao diện xếp lớn nhất trước).
    void setMinLeftoverBytes(qint64 bytes) { m_minLeftoverBytes = bytes; }
    /// LUÔN dùng hàm này thay cho start() (đặt lại cờ dừng trước khi luồng chạy - xem CleanupScanner::startScan).
    void startScan(QThread::Priority priority = QThread::LowPriority);
    void requestStop();

signals:
    void progressText(QString text);
    void installedReady(QList<AppInventory::InstalledApp> apps);
    void foldersReady(QList<AppInventory::InstalledApp> unregistered, QList<AppInventory::LeftoverApp> leftovers);
    void sizeMeasured(QString id, qint64 bytes);
    void scanFinished(bool stopped);

protected:
    void run() override;

private:
    std::atomic_bool m_stopRequested{false};
    qint64 m_minLeftoverBytes{0};
};
