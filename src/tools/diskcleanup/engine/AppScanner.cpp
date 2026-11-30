#include "AppScanner.h"

#include "FsSafety.h"

#include <QDir>

AppScanner::AppScanner(QObject* parent)
    : QThread(parent)
{
}

AppScanner::~AppScanner()
{
    requestStop();
    wait(); // cờ dừng được kiểm tra ở từng mục - luồng thoát nhanh
}

void AppScanner::requestStop()
{
    m_stopRequested = true;
}

void AppScanner::startScan(QThread::Priority priority)
{
    if (isRunning())
        return;
    m_stopRequested = false;
    start(priority);
}

void AppScanner::run()
{
    using namespace AppInventory;
    const QStringList protectedDirs = FsSafety::systemProtectedDirs();

    emit progressText(QStringLiteral("Đang đọc danh sách ứng dụng từ Windows..."));
    QList<InstalledApp> apps = listInstalled(qEnvironmentVariable("LOCALAPPDATA"));
    if (m_stopRequested.load())
    {
        emit scanFinished(true);
        return;
    }
    emit installedReady(apps);

    emit progressText(QStringLiteral("Đang tìm ứng dụng chạy thẳng và phần sót của ứng dụng đã xóa..."));
    const Traces traces = collectTraces();
    const FolderScan scan = scanFolders(defaultRoots(), registeredKeys(apps), traces, m_stopRequested, protectedDirs, m_minLeftoverBytes,
                                        [this](const QString& dir) { emit progressText(QStringLiteral("Đang xem ") + QDir::toNativeSeparators(dir)); });
    if (m_stopRequested.load())
    {
        emit scanFinished(true);
        return;
    }
    emit foldersReady(scan.unregistered, scan.leftovers);

    // Dung lượng thật của ứng dụng đã đăng ký (cả ứng dụng chạy thẳng đã đo sẵn ở bước trên).
    emit progressText(QStringLiteral("Đang đo dung lượng thật của từng ứng dụng..."));
    measureSizes(apps, m_stopRequested, protectedDirs, [this, &apps](int index, qint64 bytes) {
        emit sizeMeasured(apps.at(index).id, bytes);
    });
    emit scanFinished(m_stopRequested.load());
}
