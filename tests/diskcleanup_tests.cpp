// Kiểm thử lõi Disk Cleanup. KHÔNG đụng vào thư mục hệ thống thật (Temp/Windows/SoftwareDistribution)
// - CategoryRegistry/CleanupScanner được test bằng môi trường giả trỏ vào QTemporaryDir. Phần
// RecycleBinOps CÓ chạy thật nhưng chỉ trên các tệp do chính test tạo ra trong thư mục tạm của nó
// (an toàn, có thể khôi phục từ Thùng rác) - không bao giờ gọi RecycleBinOps::empty() (sẽ xóa vĩnh
// viễn TOÀN BỘ Thùng rác thật của người dùng, kể cả các mục không liên quan tới test).
#include <QCoreApplication>
#include <QDateTime>
#include <QElapsedTimer>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QMap>
#include <QSet>
#include <QTemporaryDir>
#include <QProcess>
#include <QThread>
#include <QTimer>
#include <atomic>
#include <cstdio>
#include <functional>
#include <limits>
#include <map>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include <windows.h>
#include <psapi.h>
#include <tlhelp32.h>

#include "core/AppPaths.h"

#include "tools/diskcleanup/engine/AppInventory.h"
#include "tools/diskcleanup/engine/CacheLocator.h"
#include "tools/diskcleanup/engine/CategoryRegistry.h"
#include "tools/diskcleanup/engine/CleanupSystem.h"
#include "tools/diskcleanup/engine/CleanupExecutor.h"
#include "tools/diskcleanup/engine/CleanupScanner.h"
#include "tools/diskcleanup/engine/DiskLayout.h"
#include "tools/diskcleanup/engine/DiskSpaceInfo.h"
#include "tools/diskcleanup/engine/DuplicateFinder.h"
#include "tools/diskcleanup/engine/FolderTreeEdit.h"
#include "tools/diskcleanup/engine/FolderTreeScanner.h"
#include "tools/diskcleanup/engine/FsSafety.h"
#include "tools/diskcleanup/engine/LargeFileScanner.h"
#include "tools/diskcleanup/engine/LeftoverFinder.h"
#include "tools/diskcleanup/engine/PartitionManager.h"
#include "tools/diskcleanup/engine/PartitionMover.h"
#include "tools/diskcleanup/engine/ProcessMonitor.h"
#include "tools/diskcleanup/engine/RecycleBinOps.h"
#include "tools/diskcleanup/engine/SafePurge.h"
#include "tools/diskcleanup/engine/TreeDeleteGuard.h"
#include "tools/diskcleanup/engine/VolumeHolders.h"

static int g_fail = 0, g_pass = 0;
#define CHECK(cond)                                                            \
    do {                                                                       \
        if (cond) { ++g_pass; }                                                \
        else { ++g_fail; std::printf("FAIL line %d: %s\n", __LINE__, #cond); } \
    } while (0)

template <typename Func>
static bool waitUntil(Func predicate, int timeoutMs = 5000)
{
    if (predicate())
        return true;
    QEventLoop loop;
    QTimer giveUp;
    giveUp.setSingleShot(true);
    QObject::connect(&giveUp, &QTimer::timeout, &loop, &QEventLoop::quit);
    QTimer poll;
    QObject::connect(&poll, &QTimer::timeout, [&]() { if (predicate()) loop.quit(); });
    poll.start(10);
    giveUp.start(timeoutMs);
    loop.exec();
    return predicate();
}

static void writeFile(const QString& path, qint64 sizeBytes)
{
    QFile f(path);
    f.open(QIODevice::WriteOnly);
    if (sizeBytes > 0)
        f.write(QByteArray(static_cast<int>(sizeBytes), 'x'));
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);

    // ---- CategoryRegistry: môi trường giả, không đụng hệ thống thật ----
    {
        QTemporaryDir tmp;
        CHECK(tmp.isValid());

        QDir(tmp.path()).mkpath("Temp");
        QDir(tmp.path()).mkpath("Windows/Temp");
        QDir(tmp.path()).mkpath("Windows/SoftwareDistribution/Download");
        QDir(tmp.path()).mkpath("Local/Microsoft/Windows/Explorer");
        QDir(tmp.path()).mkpath("Roaming/Mozilla/Firefox/Profiles/abc123.default-release/cache2");
        QDir(tmp.path()).mkpath("Roaming/Mozilla/Firefox/Profiles/xyz789.default/cache2");
        writeFile(tmp.path() + "/Local/Microsoft/Windows/Explorer/thumbcache_256.db", 100);

        CleanupEnvironment env;
        env.tempDir = tmp.path() + "/Temp";
        env.windowsDir = tmp.path() + "/Windows";
        env.localAppData = tmp.path() + "/Local";
        env.roamingAppData = tmp.path() + "/Roaming";

        const QList<CleanupCategory> cats = CategoryRegistry::buildCategories(env);
        CHECK(!cats.isEmpty());

        auto find = [&](CleanupCategoryId id) -> const CleanupCategory* {
            for (const auto& c : cats)
                if (c.id == id)
                    return &c;
            return nullptr;
        };

        const CleanupCategory* userTemp = find(CleanupCategoryId::UserTemp);
        CHECK(userTemp && userTemp->rootPaths.size() == 1);
        CHECK(userTemp && userTemp->rootPaths.first() == env.tempDir);

        const CleanupCategory* winUpdate = find(CleanupCategoryId::WindowsUpdateCache);
        CHECK(winUpdate && winUpdate->rootPaths.size() == 1);

        // Hạng mục không tồn tại trên "máy giả" này (vd: WER, Prefetch chưa tạo thư mục) -> rootPaths rỗng
        const CleanupCategory* wer = find(CleanupCategoryId::WindowsErrorReports);
        CHECK(wer && wer->rootPaths.isEmpty());

        // Firefox: phải liệt kê ĐÚNG 2 profile giả đã tạo
        const CleanupCategory* ff = find(CleanupCategoryId::BrowserCacheFirefox);
        CHECK(ff && ff->rootPaths.size() == 2);
        if (ff)
        {
            CHECK(ff->rootPaths.contains(tmp.path() + "/Roaming/Mozilla/Firefox/Profiles/abc123.default-release/cache2"));
            CHECK(ff->rootPaths.contains(tmp.path() + "/Roaming/Mozilla/Firefox/Profiles/xyz789.default/cache2"));
        }

        // Windows.old: rootPaths rỗng vì thư mục giả không tồn tại
        const CleanupCategory* wo = find(CleanupCategoryId::WindowsOld);
        CHECK(wo && wo->rootPaths.isEmpty());
        CHECK(wo && wo->risk == CleanupRisk::High && !wo->keepRootFolder);

        CHECK(CategoryRegistry::riskName(CleanupRisk::Safe) == "An toàn");
        CHECK(CategoryRegistry::riskName(CleanupRisk::High) == "Rủi ro cao");
        CHECK(CategoryRegistry::categoryIdKey(CleanupCategoryId::UserTemp) == "UserTemp");
        CHECK(CategoryRegistry::categoryIdKey(CleanupCategoryId::WindowsOld) == "WindowsOld");

        // CleanupEnvironment::current() đọc biến môi trường THẬT - chỉ kiểm tra không crash và có giá trị
        const CleanupEnvironment real = CleanupEnvironment::current();
        CHECK(!real.tempDir.isEmpty());
        CHECK(!real.windowsDir.isEmpty());
    }

    // ---- CleanupScanner: quét thư mục giả với tệp kích thước đã biết ----
    {
        QTemporaryDir tmp;
        CHECK(tmp.isValid());
        QDir root(tmp.path());
        root.mkpath("CatA");
        root.mkpath("CatB/subdir");
        root.mkpath("WholeFolder/nested");

        writeFile(tmp.path() + "/CatA/a1.tmp", 1000);
        writeFile(tmp.path() + "/CatA/a2.tmp", 2000);
        writeFile(tmp.path() + "/CatB/b1.log", 500);
        writeFile(tmp.path() + "/CatB/subdir/b2.log", 1500); // nằm trong thư mục con của CatB -> CatB/subdir được tính là 1 mục (thư mục)
        writeFile(tmp.path() + "/WholeFolder/nested/w1.dat", 3000);
        writeFile(tmp.path() + "/WholeFolder/nested/w2.dat", 4000);

        CleanupCategory catA;
        catA.id = CleanupCategoryId::UserTemp;
        catA.name = "CatA test";
        catA.risk = CleanupRisk::Safe;
        catA.rootPaths = {tmp.path() + "/CatA"};
        catA.keepRootFolder = true;

        CleanupCategory catB;
        catB.id = CleanupCategoryId::SystemLogs;
        catB.name = "CatB test";
        catB.risk = CleanupRisk::Caution;
        catB.rootPaths = {tmp.path() + "/CatB"};
        catB.keepRootFolder = true;

        CleanupCategory catWhole;
        catWhole.id = CleanupCategoryId::WindowsOld;
        catWhole.name = "WholeFolder test";
        catWhole.risk = CleanupRisk::High;
        catWhole.rootPaths = {tmp.path() + "/WholeFolder"};
        catWhole.keepRootFolder = false; // toàn bộ thư mục là 1 mục duy nhất

        CleanupCategory catMissing;
        catMissing.id = CleanupCategoryId::Prefetch;
        catMissing.name = "Missing test";
        catMissing.rootPaths = {tmp.path() + "/KhongTonTai"};
        catMissing.keepRootFolder = true;

        CleanupScanner scanner;
        scanner.setCategories({catA, catB, catWhole, catMissing});

        QList<CleanupItem> items;
        QObject::connect(&scanner, &CleanupScanner::itemFound, [&](CleanupItem i) { items.push_back(i); });
        bool finished = false;
        qint64 finalBytes = 0;
        int finalCount = 0;
        QObject::connect(&scanner, &CleanupScanner::scanFinished, [&](qint64 bytes, int count) {
            finished = true;
            finalBytes = bytes;
            finalCount = count;
        });

        scanner.start();
        CHECK(waitUntil([&] { return finished; }));
        scanner.wait();

        // CatA: 2 tệp riêng lẻ (1000 + 2000 = 3000 byte)
        // CatB: 1 tệp (b1.log, 500) + 1 thư mục con (subdir, chứa b2.log 1500) = 2 mục, 2000 byte
        // WholeFolder: 1 mục duy nhất (thư mục), 3000+4000 = 7000 byte
        // Missing: 0 mục
        CHECK(items.size() == 5); // 2 (CatA) + 2 (CatB) + 1 (WholeFolder)
        CHECK(finalCount == 5);
        CHECK(finalBytes == 3000 + 2000 + 7000);

        qint64 catASum = 0, catBSum = 0, wholeSum = 0;
        for (const auto& it : items)
        {
            if (it.categoryId == CleanupCategoryId::UserTemp) catASum += it.sizeBytes;
            else if (it.categoryId == CleanupCategoryId::SystemLogs) catBSum += it.sizeBytes;
            else if (it.categoryId == CleanupCategoryId::WindowsOld) wholeSum += it.sizeBytes;
        }
        CHECK(catASum == 3000);
        CHECK(catBSum == 2000);
        CHECK(wholeSum == 7000);

        // Mặc định chọn sẵn: Safe=true, Caution/High=false
        for (const auto& it : items)
        {
            if (it.categoryId == CleanupCategoryId::UserTemp) CHECK(it.selected == true);
            if (it.categoryId == CleanupCategoryId::SystemLogs) CHECK(it.selected == false);
            if (it.categoryId == CleanupCategoryId::WindowsOld) CHECK(it.selected == false);
        }

        // Dừng giữa chừng không crash, phát scanStopped thay vì scanFinished
        CleanupScanner scanner2;
        CleanupCategory bigCat = catWhole;
        scanner2.setCategories({bigCat, catA, catB});
        bool stopped = false;
        QObject::connect(&scanner2, &CleanupScanner::scanStopped, [&] { stopped = true; });
        // startScan() đặt lại cờ dừng TRƯỚC khi luồng chạy - requestStop() gọi ngay sau đó KHÔNG được mất
        // (trước đây run() tự xóa cờ ở dòng đầu, lượt quét có thể chạy tới hết dù đã yêu cầu dừng).
        scanner2.startScan();
        scanner2.requestStop();
        CHECK(waitUntil([&] { return stopped || !scanner2.isRunning(); }));
        scanner2.wait();
        CHECK(stopped);
    }

    // ---- CleanupScanner: lối tắt (.lnk) KHÔNG được tính theo kích thước thư mục đích ----
    // Hồi quy cho lỗi thật phát hiện khi quét tay trên máy thật: Qt coi .lnk như symlink và TỰ ĐỘNG
    // đi theo nó (isDir()/entryList() phản ánh thư mục ĐÍCH) - hạng mục "Recent Items" toàn lối tắt,
    // nên một lối tắt trỏ tới thư mục Tải xuống/cả ổ đĩa từng bị cộng nhầm hàng chục GB vào kích thước.
    {
        QTemporaryDir tmp;
        CHECK(tmp.isValid());
        QDir root(tmp.path());
        root.mkpath("target");
        // "Thư mục đích" của lối tắt cố tình để LỚN HƠN NHIỀU chính tệp .lnk, để lỗi (nếu tái xuất hiện)
        // chắc chắn làm lệch tổng kích thước một cách rõ ràng, không thể nhầm lẫn với sai số nhỏ.
        writeFile(tmp.path() + "/target/big.bin", 50000);
        writeFile(tmp.path() + "/plain.tmp", 777); // tệp thường, không phải lối tắt, để đối chứng

        const QString linkPath = tmp.path() + "/shortcut.lnk";
        const bool linked = QFile::link(tmp.path() + "/target", linkPath);
        CHECK(linked);

        if (linked)
        {
            CleanupCategory catLink;
            catLink.id = CleanupCategoryId::RecentItems;
            catLink.name = "Link test";
            catLink.risk = CleanupRisk::Caution;
            catLink.rootPaths = {tmp.path()};
            catLink.keepRootFolder = true;

            CleanupScanner scanner;
            scanner.setCategories({catLink});

            QList<CleanupItem> items;
            QObject::connect(&scanner, &CleanupScanner::itemFound, [&](CleanupItem i) { items.push_back(i); });
            bool finished = false;
            qint64 finalBytes = 0;
            QObject::connect(&scanner, &CleanupScanner::scanFinished, [&](qint64 bytes, int) {
                finished = true;
                finalBytes = bytes;
            });
            scanner.start();
            CHECK(waitUntil([&] { return finished; }));
            scanner.wait();

            // 3 mục ở cấp gốc: shortcut.lnk, plain.tmp, target/ (thư mục thật) - KHÔNG được cộng dồn
            // kích thước của target/ hai lần (một lần qua chính nó, một lần qua lối tắt trỏ tới nó -
            // lỗi gốc từng khiến finalBytes xấp xỉ 50000+777+50000, gần gấp đôi giá trị đúng bên dưới).
            // Chính tệp .lnk chỉ nặng vài trăm-vài nghìn byte nên tổng đúng xấp xỉ, không chính xác
            // tuyệt đối, 50000 (target) + 777 (plain.tmp).
            CHECK(items.size() == 3);
            CHECK(finalBytes >= 50000 + 777);
            CHECK(finalBytes < 50000 + 777 + 10000); // không bị cộng nhầm thêm ~50000 của lối tắt

            bool foundLink = false;
            for (const auto& it : items)
            {
                if (it.path == QDir(linkPath).absolutePath() || QFileInfo(it.path).fileName() == "shortcut.lnk")
                {
                    foundLink = true;
                    // Lỗi gốc: sizeBytes từng = 50000 (kích thước target/) thay vì kích thước thật của .lnk
                    CHECK(it.sizeBytes < 10000); // lối tắt Windows chỉ vài trăm-vài nghìn byte, không bao giờ tới 50000
                    CHECK(it.isDirectory == false); // chính .lnk luôn là một TỆP, không phải thư mục
                }
            }
            CHECK(foundLink);
        }
    }

    // ---- RecycleBinOps: chuyển tệp THẬT (do test tự tạo) vào Thùng rác - an toàn, có thể khôi phục ----
    {
        QTemporaryDir tmp;
        CHECK(tmp.isValid());
        const QString f1 = tmp.path() + "/delete_me_1.tmp";
        const QString f2 = tmp.path() + "/delete_me_2.tmp";
        writeFile(f1, 10);
        writeFile(f2, 20);
        CHECK(QFile::exists(f1) && QFile::exists(f2));

        QString err;
        CHECK(RecycleBinOps::moveToRecycleBin({f1, f2}, &err));
        CHECK(err.isEmpty());
        CHECK(!QFile::exists(f1));
        CHECK(!QFile::exists(f2));

        // Đường dẫn không tồn tại: không được crash (SHFileOperationW có thể báo lỗi hoặc bỏ qua tùy hệ thống)
        QString err2;
        RecycleBinOps::moveToRecycleBin({tmp.path() + "/khong_ton_tai.tmp"}, &err2);
        CHECK(true); // tới được đây tức là không crash

        // queryStatus() chỉ đọc, không sửa gì - phải chạy được không crash
        const RecycleBinOps::Status status = RecycleBinOps::queryStatus();
        CHECK(status.itemCount >= 0 && status.totalBytes >= 0);

        // Danh sách rỗng -> coi như thành công, không gọi Shell API
        QString err3;
        CHECK(RecycleBinOps::moveToRecycleBin({}, &err3));

        // CHỦ Ý KHÔNG gọi RecycleBinOps::empty() ở đây - sẽ xóa vĩnh viễn toàn bộ Thùng rác thật.
    }

    // ---- CleanupExecutor: xóa thật (qua Thùng rác) trên QThread riêng ----
    {
        QTemporaryDir tmp;
        CHECK(tmp.isValid());
        const QString f1 = tmp.path() + "/exec_test_1.tmp";
        const QString f2 = tmp.path() + "/exec_test_2.tmp";
        writeFile(f1, 123);
        writeFile(f2, 456);

        CleanupExecutor executor;
        executor.setItems({f1, f2}, {123, 456});

        bool done = false;
        bool success = false;
        qint64 freed = 0;
        int count = 0;
        QObject::connect(&executor, &CleanupExecutor::executionFinished,
                         [&](bool ok, QString, qint64 bytes, int cnt) {
                             done = true;
                             success = ok;
                             freed = bytes;
                             count = cnt;
                         });
        executor.start();
        CHECK(waitUntil([&] { return done; }));
        executor.wait();

        CHECK(success);
        CHECK(freed == 123 + 456);
        CHECK(count == 2);
        CHECK(!QFile::exists(f1) && !QFile::exists(f2));
    }

    // ---- CleanupExecutor: hồi quy lỗi THẬT (mã 0x2) - tệp tự biến mất giữa lúc quét và lúc xóa ----
    // Đây CHÍNH LÀ tình huống người dùng gặp: "Tệp tạm" đổi liên tục, một tệp đã bị Windows/ứng dụng
    // khác xóa trước khi bấm "Dọn dẹp" - trước đây SHFileOperationW báo lỗi ERROR_FILE_NOT_FOUND cho
    // CẢ LÔ, khiến toàn bộ thao tác (kể cả các tệp khác vẫn xóa được) bị báo là THẤT BẠI với mã lỗi hex
    // khó hiểu. Giờ phải lọc trước + kiểm tra lại sau, báo cáo số liệu THẬT, vẫn coi là thành công.
    {
        QTemporaryDir tmp;
        CHECK(tmp.isValid());
        const QString real1 = tmp.path() + "/race_real_1.tmp";
        const QString real2 = tmp.path() + "/race_real_2.tmp";
        const QString vanished = tmp.path() + "/race_vanished.tmp"; // KHÔNG tạo tệp này - mô phỏng đã tự mất
        writeFile(real1, 100);
        writeFile(real2, 200);
        CHECK(QFile::exists(real1) && QFile::exists(real2));
        CHECK(!QFile::exists(vanished));

        CleanupExecutor executor;
        // 'vanished' nằm giữa danh sách, kích thước 999 - trước đây sẽ khiến executor báo freed=0 dù
        // real1/real2 hoàn toàn xóa được.
        executor.setItems({real1, vanished, real2}, {100, 999, 200});

        bool done = false;
        bool success = false;
        QString note;
        qint64 freed = -1;
        int count = -1;
        QObject::connect(&executor, &CleanupExecutor::executionFinished,
                         [&](bool ok, QString n, qint64 bytes, int cnt) {
                             done = true;
                             success = ok;
                             note = n;
                             freed = bytes;
                             count = cnt;
                         });
        executor.start();
        CHECK(waitUntil([&] { return done; }));
        executor.wait();

        CHECK(success); // KHÔNG được coi là thất bại chỉ vì 1 mục đã tự mất từ trước
        CHECK(freed == 100 + 999 + 200); // tính cả phần "đã tự mất" (999) vào tổng giải phóng - mục tiêu đã đạt
        CHECK(count == 3); // cả 3 mục đều coi là đã xử lý xong (2 xóa thật + 1 đã tự mất từ trước)
        CHECK(!QFile::exists(real1) && !QFile::exists(real2)); // vẫn xóa thật 2 tệp còn lại, không bị bỏ qua
        CHECK(note.isEmpty()); // tệp tự mất từ trước không cần ghi chú gì - coi là bình thường, không phải lỗi
    }

    // ---- DiskSpaceInfo: đọc thông tin ổ đĩa THẬT (chỉ đọc, an toàn) ----
    {
        const QList<DriveSpaceInfo> drives = DiskSpaceInfo::listDrives();
        CHECK(!drives.isEmpty()); // máy Windows nào cũng có ít nhất 1 ổ
        for (const auto& d : drives)
        {
            CHECK(!d.rootPath.isEmpty());
            CHECK(d.totalBytes > 0);
            CHECK(d.freeBytes >= 0);
            CHECK(d.freeBytes <= d.totalBytes);
            CHECK(d.usedBytes() == d.totalBytes - d.freeBytes);
            CHECK(d.usedRatio() >= 0.0 && d.usedRatio() <= 1.0);
        }
    }

    // ---- LargeFileScanner: tìm tệp lớn trong thư mục giả ----
    {
        QTemporaryDir tmp;
        CHECK(tmp.isValid());
        QDir(tmp.path()).mkpath("sub/deep");
        writeFile(tmp.path() + "/small.bin", 100);
        writeFile(tmp.path() + "/big1.bin", 5000);
        writeFile(tmp.path() + "/sub/big2.bin", 8000);
        writeFile(tmp.path() + "/sub/deep/big3.bin", 6000);
        writeFile(tmp.path() + "/sub/deep/biggest.bin", 9000);

        LargeFileScanner scanner;
        scanner.setRootPath(tmp.path());
        scanner.setMinSizeBytes(4000); // loại small.bin (100 byte)
        scanner.setMaxResults(200);

        QList<LargeFileEntry> results;
        bool finished = false;
        QObject::connect(&scanner, &LargeFileScanner::scanFinished, [&](QList<LargeFileEntry> r) {
            results = r;
            finished = true;
        });
        scanner.start();
        CHECK(waitUntil([&] { return finished; }));
        scanner.wait();

        CHECK(results.size() == 4); // big1, big2, big3, biggest (không có small)
        // Phải sắp xếp giảm dần theo kích thước
        for (int i = 1; i < results.size(); ++i)
            CHECK(results[i - 1].sizeBytes >= results[i].sizeBytes);
        CHECK(results.first().sizeBytes == 9000); // biggest.bin đứng đầu
        CHECK(results.first().path.endsWith("biggest.bin"));
        for (const auto& r : results)
            CHECK(r.lastModified.isValid());

        // Giới hạn kết quả (maxResults) hoạt động đúng
        LargeFileScanner scanner2;
        scanner2.setRootPath(tmp.path());
        scanner2.setMinSizeBytes(4000);
        scanner2.setMaxResults(2);
        QList<LargeFileEntry> results2;
        bool finished2 = false;
        QObject::connect(&scanner2, &LargeFileScanner::scanFinished, [&](QList<LargeFileEntry> r) {
            results2 = r;
            finished2 = true;
        });
        scanner2.start();
        CHECK(waitUntil([&] { return finished2; }));
        scanner2.wait();
        CHECK(results2.size() == 2);
        CHECK(results2[0].sizeBytes == 9000 && results2[1].sizeBytes == 8000); // 2 tệp lớn nhất

        // Thư mục không tồn tại -> không crash, trả về rỗng
        LargeFileScanner scanner3;
        scanner3.setRootPath(tmp.path() + "/khong_ton_tai");
        scanner3.setMinSizeBytes(1);
        QList<LargeFileEntry> results3;
        bool finished3 = false;
        QObject::connect(&scanner3, &LargeFileScanner::scanFinished, [&](QList<LargeFileEntry> r) {
            results3 = r;
            finished3 = true;
        });
        scanner3.start();
        CHECK(waitUntil([&] { return finished3; }));
        scanner3.wait();
        CHECK(results3.isEmpty());
    }

    // ---- DuplicateFinder: tìm tệp trùng lặp nội dung trong thư mục giả ----
    {
        QTemporaryDir tmp;
        CHECK(tmp.isValid());
        QDir(tmp.path()).mkpath("sub");

        // Nhóm trùng lặp THẬT: 3 tệp cùng nội dung (writeFile() ghi toàn ký tự 'x') ở thư mục khác nhau
        writeFile(tmp.path() + "/dup_a.bin", 5000);
        writeFile(tmp.path() + "/dup_b.bin", 5000);
        writeFile(tmp.path() + "/sub/dup_c.bin", 5000);

        // Cùng KÍCH THƯỚC (5000) nhưng nội dung khác - phải KHÔNG bị coi là trùng lặp (xác nhận
        // bước 2 hash nội dung hoạt động, không chỉ dựa vào bước 1 nhóm theo kích thước)
        {
            QFile f(tmp.path() + "/sub/different.bin");
            f.open(QIODevice::WriteOnly);
            f.write(QByteArray(5000, 'y'));
        }

        writeFile(tmp.path() + "/alone.bin", 7000); // không trùng ai

        // Nhỏ hơn ngưỡng tối thiểu - trùng nội dung với nhau nhưng vẫn phải bị loại
        writeFile(tmp.path() + "/tiny_a.bin", 10);
        writeFile(tmp.path() + "/tiny_b.bin", 10);

        DuplicateFinder finder;
        finder.setRootPath(tmp.path());
        finder.setMinSizeBytes(100);

        // scanFinished giờ chỉ phát MỘT LẦN DUY NHẤT với cả danh sách (không còn groupFound từng
        // nhóm một) - xem lý do trong DuplicateFinder.h: tránh làm luồng giao diện phải dựng hàng
        // nghìn mục cây liên tiếp theo từng tín hiệu riêng lẻ (nguy cơ Windows báo "Không phản hồi"
        // với thư mục kiểu cache trình duyệt có nhiều tệp trùng kích thước khối cố định).
        QList<DuplicateGroup> groups;
        bool finished = false;
        qint64 finalWasted = -1;
        int finalTotalGroups = -1;
        QObject::connect(&finder, &DuplicateFinder::scanFinished, [&](QList<DuplicateGroup> g, qint64 wasted, int total) {
            groups = g;
            finished = true;
            finalWasted = wasted;
            finalTotalGroups = total;
        });
        finder.start();
        CHECK(waitUntil([&] { return finished; }, 15000));
        finder.wait();

        CHECK(groups.size() == 1); // đúng 1 nhóm trùng lặp thật
        CHECK(finalTotalGroups == 1);
        if (groups.size() == 1)
        {
            CHECK(groups[0].paths.size() == 3);
            CHECK(groups[0].sizeEachBytes == 5000);
            CHECK(groups[0].wastedBytes() == 5000 * 2); // giữ 1 bản, 2 bản còn lại là lãng phí
            CHECK(!groups[0].hashHex.isEmpty());
            int matchCount = 0;
            for (const auto& p : groups[0].paths)
                if (p.endsWith("dup_a.bin") || p.endsWith("dup_b.bin") || p.endsWith("dup_c.bin"))
                    ++matchCount;
            CHECK(matchCount == 3); // không lẫn different.bin/alone.bin
        }
        CHECK(finalWasted == 5000 * 2);

        // Lối tắt (.lnk) KHÔNG được đi theo (QDir::NoSymLinks) - nếu không sẽ có nguy cơ hash nhầm
        // một tệp đích hoàn toàn khác với đường dẫn gốc đang quét (giống lỗi đã sửa ở CleanupScanner).
        const bool linked = QFile::link(tmp.path() + "/dup_a.bin", tmp.path() + "/shortcut_to_dup.lnk");
        if (linked)
        {
            DuplicateFinder finder2;
            finder2.setRootPath(tmp.path());
            finder2.setMinSizeBytes(100);
            QList<DuplicateGroup> groups2;
            bool finished2 = false;
            QObject::connect(&finder2, &DuplicateFinder::scanFinished, [&](QList<DuplicateGroup> g, qint64, int) {
                groups2 = g;
                finished2 = true;
            });
            finder2.start();
            CHECK(waitUntil([&] { return finished2; }, 15000));
            finder2.wait();
            for (const auto& g : groups2)
                for (const auto& p : g.paths)
                    CHECK(!p.endsWith(".lnk")); // lối tắt không bao giờ là ứng viên trùng lặp
        }

        // Dừng giữa chừng không crash
        DuplicateFinder finder3;
        finder3.setRootPath(tmp.path());
        finder3.setMinSizeBytes(1);
        bool stopped = false;
        QObject::connect(&finder3, &DuplicateFinder::scanStopped, [&] { stopped = true; });
        finder3.startScan();
        finder3.requestStop();
        CHECK(waitUntil([&] { return stopped || !finder3.isRunning(); }));
        finder3.wait();
        CHECK(stopped); // yêu cầu dừng ngay sau startScan() không được mất

        // Thư mục không tồn tại -> không crash, 0 nhóm
        DuplicateFinder finder4;
        finder4.setRootPath(tmp.path() + "/khong_ton_tai");
        finder4.setMinSizeBytes(1);
        bool finished4 = false;
        int count4 = -1;
        QObject::connect(&finder4, &DuplicateFinder::scanFinished, [&](QList<DuplicateGroup>, qint64, int total) {
            finished4 = true;
            count4 = total;
        });
        finder4.start();
        CHECK(waitUntil([&] { return finished4; }));
        finder4.wait();
        CHECK(count4 == 0);
    }

    // ---- DuplicateFinder: nhiều nhóm (giống thư mục cache trình duyệt) - giới hạn + sắp xếp đúng ----
    // Hồi quy cho lỗi thật phát hiện khi dùng tay: quét một thư mục kiểu cache trình duyệt thật (hàng
    // nghìn tệp trùng kích thước khối cố định) từng khiến cửa sổ bị Windows báo "Không phản hồi" vì
    // luồng giao diện phải dựng cây giao diện cho TỪNG nhóm một theo từng tín hiệu riêng lẻ, không
    // giới hạn. Mô phỏng bằng 20 nhóm trùng lặp kích thước khác nhau, xác nhận setMaxGroups() cắt
    // đúng số lượng VÀ giữ lại đúng các nhóm lãng phí nhiều nhất (sắp xếp giảm dần).
    {
        QTemporaryDir tmp;
        CHECK(tmp.isValid());

        // Tạo 20 nhóm, mỗi nhóm 2 tệp cùng nội dung nhưng kích thước khác nhau (1000, 2000, ..., 20000
        // byte) - nhóm có kích thước CÀNG LỚN thì wastedBytes() càng lớn (vì chỉ 2 bản/nhóm, lãng phí
        // = sizeEachBytes * 1).
        for (int i = 1; i <= 20; ++i)
        {
            const qint64 size = i * 1000;
            writeFile(tmp.path() + QString("/g%1_a.bin").arg(i), size);
            writeFile(tmp.path() + QString("/g%1_b.bin").arg(i), size);
        }

        DuplicateFinder finder;
        finder.setRootPath(tmp.path());
        finder.setMinSizeBytes(1);
        finder.setMaxGroups(5); // chỉ giữ 5 nhóm lãng phí nhiều nhất trong số 20 nhóm tìm được

        QList<DuplicateGroup> groups;
        bool finished = false;
        qint64 finalWasted = -1;
        int finalTotalGroups = -1;
        QObject::connect(&finder, &DuplicateFinder::scanFinished, [&](QList<DuplicateGroup> g, qint64 wasted, int total) {
            groups = g;
            finished = true;
            finalWasted = wasted;
            finalTotalGroups = total;
        });
        finder.start();
        CHECK(waitUntil([&] { return finished; }, 15000));
        finder.wait();

        CHECK(finalTotalGroups == 20); // tổng số nhóm THẬT tìm được, không bị giới hạn bởi setMaxGroups
        CHECK(groups.size() == 5);     // nhưng danh sách trả về chỉ có 5 (đúng setMaxGroups)
        // finalWasted là tổng lãng phí của TẤT CẢ 20 nhóm (1000+2000+...+20000 = 210000), không chỉ 5
        // nhóm hiển thị - để người dùng biết tổng tiềm năng, dù danh sách bị cắt bớt.
        CHECK(finalWasted == 210000);

        // 5 nhóm trả về phải là 5 nhóm LỚN NHẤT (20000,19000,18000,17000,16000 byte mỗi tệp) và phải
        // được sắp xếp giảm dần theo wastedBytes().
        CHECK(groups.size() == 5 && groups[0].sizeEachBytes == 20000);
        for (int i = 1; i < groups.size(); ++i)
            CHECK(groups[i - 1].wastedBytes() >= groups[i].wastedBytes());
        if (groups.size() == 5)
            CHECK(groups[4].sizeEachBytes == 16000); // nhóm nhỏ nhất trong 5 nhóm được giữ
    }

    // ---- PartitionManager: parse JSON thuần bằng dữ liệu mẫu (không gọi PowerShell/đổi gì thật) ----
    {
        using namespace PartitionManager;

        // Mảng JSON bình thường (>= 2 phân vùng)
        const QByteArray arrayJson = R"([
            {"DiskNumber":0,"PartitionNumber":2,"DriveLetter":"C","Type":"Basic","Size":500105753600,
             "IsBoot":true,"IsSystem":false,"IsActive":true,"FileSystem":"NTFS","Label":"Windows","SizeRemaining":123456789},
            {"DiskNumber":0,"PartitionNumber":1,"DriveLetter":"","Type":"System","Size":104857600,
             "IsBoot":false,"IsSystem":true,"IsActive":false,"FileSystem":"FAT32","Label":"","SizeRemaining":50000000}
        ])";
        QString err;
        const auto list = internal::parsePartitionsJson(arrayJson, &err);
        CHECK(err.isEmpty());
        CHECK(list.size() == 2);
        if (list.size() == 2)
        {
            CHECK(list[0].diskNumber == 0 && list[0].partitionNumber == 2);
            CHECK(list[0].driveLetter == "C");
            CHECK(list[0].sizeBytes == 500105753600LL);
            CHECK(list[0].isBoot == true);
            CHECK(list[0].fileSystem == "NTFS");
            CHECK(list[1].driveLetter.isEmpty()); // phân vùng EFI/System không có ổ đĩa logic
            CHECK(list[1].isSystem == true);
        }

        // PowerShell 5.1: CHỈ 1 phân vùng -> ConvertTo-Json trả về 1 OBJECT đơn, KHÔNG bọc mảng -
        // đây chính là lỗi thật dễ gặp nếu chỉ giả định luôn luôn là mảng.
        const QByteArray singleObjectJson = R"({"DiskNumber":1,"PartitionNumber":1,"DriveLetter":"D","Type":"Basic",
            "Size":1000000000000,"IsBoot":false,"IsSystem":false,"IsActive":false,"FileSystem":"NTFS","Label":"Data","SizeRemaining":999999999})";
        QString err2;
        const auto list2 = internal::parsePartitionsJson(singleObjectJson, &err2);
        CHECK(err2.isEmpty());
        CHECK(list2.size() == 1);
        if (list2.size() == 1)
            CHECK(list2[0].driveLetter == "D");

        // Rỗng -> không có phân vùng nào, không phải lỗi
        QString err3;
        CHECK(internal::parsePartitionsJson("", &err3).isEmpty());
        CHECK(err3.isEmpty());

        // JSON hỏng -> báo lỗi rõ ràng, không crash, trả về danh sách rỗng
        QString err4;
        CHECK(internal::parsePartitionsJson("{khong phai json hop le", &err4).isEmpty());
        CHECK(!err4.isEmpty());

        // SupportedSizeRange
        QString err5;
        const auto range = internal::parseSupportedSizeJson(R"({"SizeMin":100000000,"SizeMax":500000000000})", &err5);
        CHECK(err5.isEmpty());
        CHECK(range.ok);
        CHECK(range.minBytes == 100000000LL);
        CHECK(range.maxBytes == 500000000000LL);

        QString err6;
        const auto badRange = internal::parseSupportedSizeJson("khong phai json", &err6);
        CHECK(!badRange.ok);
        CHECK(!err6.isEmpty());

        // Dựng script PowerShell: chỉ kiểm tra NỘI DUNG CHUỖI (thuần, không gọi powershell.exe, không
        // đổi gì thật trên máy) - xác nhận đúng cmdlet + đúng tham số được truyền vào.
        CHECK(internal::buildListPartitionsScript().contains("Get-Partition"));
        CHECK(internal::buildListPartitionsScript().contains("Get-Volume"));

        const QString sizeScript = internal::buildSupportedSizeScript(2, 3);
        CHECK(sizeScript.contains("Get-PartitionSupportedSize"));
        CHECK(sizeScript.contains("-DiskNumber 2"));
        CHECK(sizeScript.contains("-PartitionNumber 3"));

        const QString resizeScript = internal::buildResizeScript(2, 3, 123456789LL);
        CHECK(resizeScript.contains("Resize-Partition"));
        CHECK(resizeScript.contains("-DiskNumber 2"));
        CHECK(resizeScript.contains("-PartitionNumber 3"));
        CHECK(resizeScript.contains("-Size 123456789"));
    }

    // ---- PartitionManager: truy vấn THẬT nhưng CHỈ ĐỌC (liệt kê phân vùng, kiểm tra quyền) ----
    // CHỦ Ý KHÔNG gọi resizePartition() ở đây dưới bất kỳ hình thức nào - đó là thao tác đĩa thật,
    // không có "hoàn tác" an toàn, không phù hợp để chạy trong bộ test tự động.
    {
        const bool elevated = PartitionManager::isElevated();
        std::printf("PartitionManager: tien trinh hien tai %s quyen Administrator\n", elevated ? "CO" : "KHONG CO");
        CHECK(true); // tới được đây tức là isElevated() không crash

        QString error;
        const auto partitions = PartitionManager::listPartitions(&error);
        std::printf("PartitionManager: tim thay %lld phan vung%s%s\n", static_cast<long long>(partitions.size()),
                   error.isEmpty() ? "" : " (loi: ", error.isEmpty() ? "" : qPrintable(error + ")"));
        CHECK(!partitions.isEmpty()); // máy Windows nào cũng có ít nhất phân vùng chứa Windows
        for (const auto& p : partitions)
        {
            CHECK(p.diskNumber >= 0);
            CHECK(p.partitionNumber >= 0);
            CHECK(p.sizeBytes > 0);
        }
    }

    // =====================================================================================
    // Hồi quy cho đợt rà soát "chống xóa nhầm": mọi thứ dưới đây chỉ đụng tới QTemporaryDir.
    // =====================================================================================

    // Tạo junction bằng mklink /J (không cần quyền Administrator). Đích LUÔN nằm trong thư mục tạm của test.
    auto makeJunction = [](const QString& link, const QString& target) -> bool {
        QProcess proc;
        proc.start(AppPaths::systemExecutable("cmd.exe"),
                   {"/c", "mklink", "/J", QDir::toNativeSeparators(link), QDir::toNativeSeparators(target)});
        return proc.waitForFinished(10000) && proc.exitCode() == 0 && FsSafety::rawInfo(link).isLink;
    };

    // ---- FsSafety::unsafeCleanupRootReason: thư mục gốc dọn dẹp phải hợp lý ----
    {
        const QStringList prot = {"C:/Users/Ai Do", "C:/Program Files", "C:/Windows"};
        CHECK(!FsSafety::unsafeCleanupRootReason("", prot).isEmpty());                 // rỗng
        CHECK(!FsSafety::unsafeCleanupRootReason("   ", prot).isEmpty());
        CHECK(!FsSafety::unsafeCleanupRootReason("/Temp", prot).isEmpty());            // sinh ra khi biến môi trường rỗng
        CHECK(!FsSafety::unsafeCleanupRootReason("Windows.old", prot).isEmpty());      // tương đối
        CHECK(!FsSafety::unsafeCleanupRootReason("C:Temp", prot).isEmpty());           // tương đối theo ổ
        CHECK(!FsSafety::unsafeCleanupRootReason("C:/", prot).isEmpty());              // gốc ổ đĩa
        CHECK(!FsSafety::unsafeCleanupRootReason("D:\\", prot).isEmpty());
        CHECK(!FsSafety::unsafeCleanupRootReason("d:", prot).isEmpty());
        CHECK(!FsSafety::unsafeCleanupRootReason("C:/Users/Ai Do", prot).isEmpty());   // trùng thư mục được bảo vệ
        CHECK(!FsSafety::unsafeCleanupRootReason("c:\\users\\ai do\\", prot).isEmpty()); // không phân biệt hoa thường/dấu gạch
        CHECK(!FsSafety::unsafeCleanupRootReason("C:/Users", prot).isEmpty());         // CHỨA thư mục được bảo vệ
        CHECK(!FsSafety::unsafeCleanupRootReason("C:/Windows", prot).isEmpty());
        CHECK(!FsSafety::unsafeCleanupRootReason("C:/Program Files/../Windows", prot).isEmpty()); // có ".." vẫn nhận ra
        CHECK(FsSafety::unsafeCleanupRootReason("C:/Windows/Temp", prot).isEmpty());   // thư mục CON thì hợp lệ
        CHECK(FsSafety::unsafeCleanupRootReason("C:/Users/Ai Do/AppData/Local/Temp", prot).isEmpty());
        CHECK(FsSafety::unsafeCleanupRootReason("C:/UsersBackup", prot).isEmpty());    // chỉ giống tiền tố, không phải cha
        CHECK(!FsSafety::unsafeCleanupRootReason("//may/chiase", prot).isEmpty());     // gốc thư mục chia sẻ mạng
        CHECK(FsSafety::unsafeCleanupRootReason("//may/chiase/Temp", prot).isEmpty());

        // Máy thật: các thư mục được bảo vệ đọc được và chính chúng bị từ chối
        const QStringList real = FsSafety::systemProtectedDirs();
        CHECK(!real.isEmpty());
        for (const QString& dir : real)
            CHECK(!FsSafety::unsafeCleanupRootReason(dir, real).isEmpty());
        CHECK(!FsSafety::windowsDirectory().isEmpty());
        // %TEMP% thật của máy build phải vẫn được chấp nhận (không chặn nhầm trường hợp bình thường)
        const CleanupEnvironment realEnv = CleanupEnvironment::current();
        CHECK(FsSafety::unsafeCleanupRootReason(realEnv.tempDir, realEnv.protectedDirs + QStringList{realEnv.windowsDir}).isEmpty());
    }

    // ---- CategoryRegistry: biến môi trường rỗng/trỏ sai KHÔNG được sinh ra hạng mục nào ----
    {
        // Mọi biến đều rỗng -> không hạng mục nào có thư mục gốc (trước đây sinh "/Temp", "/Logs",
        // "/Microsoft/..." - bị Windows hiểu theo gốc ổ đĩa hiện hành - và "Windows.old" tương đối).
        const QList<CleanupCategory> none = CategoryRegistry::buildCategories(CleanupEnvironment{});
        CHECK(!none.isEmpty());
        for (const auto& c : none)
            CHECK(c.rootPaths.isEmpty());

        QTemporaryDir tmp;
        CHECK(tmp.isValid());
        QDir(tmp.path()).mkpath("Temp");
        QDir(tmp.path()).mkpath("Roaming/Microsoft/Windows/Recent");

        auto find = [](const QList<CleanupCategory>& cats, CleanupCategoryId id) -> const CleanupCategory* {
            for (const auto& c : cats)
                if (c.id == id)
                    return &c;
            return nullptr;
        };

        // TEMP trỏ vào gốc ổ đĩa -> hạng mục "Tệp tạm" không khả dụng (không phải "cả ổ C: là rác")
        CleanupEnvironment rootEnv;
        rootEnv.tempDir = QDir(tmp.path()).rootPath(); // "C:/"
        const auto rootCats = CategoryRegistry::buildCategories(rootEnv);
        const CleanupCategory* rootTemp = find(rootCats, CleanupCategoryId::UserTemp);
        CHECK(rootTemp && rootTemp->rootPaths.isEmpty());

        // TEMP trỏ đúng vào một thư mục được bảo vệ (vd hồ sơ người dùng) -> cũng không khả dụng
        CleanupEnvironment protEnv;
        protEnv.tempDir = tmp.path() + "/Temp";
        protEnv.roamingAppData = tmp.path() + "/Roaming";
        protEnv.protectedDirs = {tmp.path() + "/Temp"};
        const auto protCats = CategoryRegistry::buildCategories(protEnv);
        const CleanupCategory* protTemp = find(protCats, CleanupCategoryId::UserTemp);
        CHECK(protTemp && protTemp->rootPaths.isEmpty());

        // Bình thường: khả dụng, có lọc "mới sửa gần đây"; Recent loại trừ 2 thư mục chứa mục ghim
        protEnv.protectedDirs.clear();
        const auto okCats = CategoryRegistry::buildCategories(protEnv);
        const CleanupCategory* okTemp = find(okCats, CleanupCategoryId::UserTemp);
        CHECK(okTemp && okTemp->rootPaths.size() == 1);
        CHECK(okTemp && okTemp->minAgeSeconds > 0);
        const CleanupCategory* recent = find(okCats, CleanupCategoryId::RecentItems);
        CHECK(recent && recent->rootPaths.size() == 1);
        CHECK(recent && recent->excludeNames.contains("AutomaticDestinations"));
        CHECK(recent && recent->excludeNames.contains("CustomDestinations"));
    }

    // ---- CleanupScanner: excludeNames + minAgeSeconds + gốc không hợp lệ ----
    {
        QTemporaryDir tmp;
        CHECK(tmp.isValid());
        QDir root(tmp.path());
        root.mkpath("Recent/AutomaticDestinations");
        root.mkpath("Recent/CustomDestinations");
        root.mkpath("Recent/OtherDir");
        writeFile(tmp.path() + "/Recent/AutomaticDestinations/pinned.automaticDestinations-ms", 4000);
        writeFile(tmp.path() + "/Recent/CustomDestinations/pinned.customDestinations-ms", 4000);
        writeFile(tmp.path() + "/Recent/OtherDir/x.bin", 300);
        writeFile(tmp.path() + "/Recent/doc.txt", 100);

        auto scan = [&](const CleanupCategory& cat) {
            QList<CleanupItem> items;
            CleanupScanner scanner;
            scanner.setCategories({cat});
            QObject::connect(&scanner, &CleanupScanner::itemFound, [&](CleanupItem i) { items.push_back(i); });
            scanner.startScan();
            scanner.wait();
            return items;
        };

        CleanupCategory cat;
        cat.id = CleanupCategoryId::RecentItems;
        cat.name = "Exclude test";
        cat.rootPaths = {tmp.path() + "/Recent"};
        cat.excludeNames = {"automaticdestinations", "CustomDestinations"}; // không phân biệt hoa thường
        const auto items = scan(cat);
        CHECK(items.size() == 2); // OtherDir + doc.txt
        for (const auto& it : items)
        {
            CHECK(!it.path.contains("AutomaticDestinations"));
            CHECK(!it.path.contains("CustomDestinations"));
        }

        // Mục vừa tạo (mới sửa trong 1 giờ qua) bị bỏ qua khi hạng mục yêu cầu "đủ cũ"
        cat.excludeNames.clear();
        cat.minAgeSeconds = 3600;
        CHECK(scan(cat).isEmpty());
        cat.minAgeSeconds = 0;
        CHECK(scan(cat).size() == 4);

        // Thư mục gốc rỗng/tương đối/gốc ổ đĩa: máy quét tự bỏ qua, không liệt kê gì
        CleanupCategory bad;
        bad.id = CleanupCategoryId::UserTemp;
        bad.name = "Bad root";
        bad.rootPaths = {QString(), "/Temp", "Windows.old", QDir(tmp.path()).rootPath()};
        CHECK(scan(bad).isEmpty());
        bad.keepRootFolder = false;
        CHECK(scan(bad).isEmpty());
    }

    // ---- Junction/symlink thư mục + hardlink: không đi xuyên, không coi là bản trùng, không xóa ----
    {
        QTemporaryDir tmp;
        CHECK(tmp.isValid());
        QDir root(tmp.path());
        root.mkpath("scan/real");
        root.mkpath("outside");
        writeFile(tmp.path() + "/scan/real/big.bin", 50000);
        writeFile(tmp.path() + "/outside/precious.bin", 70000); // dữ liệu NGOÀI thư mục quét

        const QString junction = tmp.path() + "/scan/jlink";
        const bool haveJunction = makeJunction(junction, tmp.path() + "/outside");
        if (!haveJunction)
            std::printf("LUU Y: khong tao duoc junction (mklink /J) - bo qua cac kiem tra junction\n");
        else
        {
            const FsSafety::RawInfo info = FsSafety::rawInfo(junction);
            CHECK(info.exists && info.isDir && info.isLink);
            CHECK(!FsSafety::rawInfo(tmp.path() + "/scan/real").isLink);

            // walkFiles KHÔNG đi vào junction: chỉ thấy big.bin, không thấy precious.bin
            std::atomic_bool stop{false};
            QStringList seen;
            qint64 total = 0;
            CHECK(FsSafety::walkFiles(tmp.path() + "/scan", stop, [&](const FsSafety::WalkEntry& e) {
                seen << e.path;
                total += e.sizeBytes;
            }));
            CHECK(seen.size() == 1);
            CHECK(total == 50000);

            // CleanupScanner: junction không được liệt kê (không tính kích thước đích, không đưa vào danh sách xóa)
            CleanupCategory cat;
            cat.id = CleanupCategoryId::UserTemp;
            cat.name = "Junction test";
            cat.rootPaths = {tmp.path() + "/scan"};
            QList<CleanupItem> items;
            qint64 finalBytes = -1;
            CleanupScanner scanner;
            scanner.setCategories({cat});
            QObject::connect(&scanner, &CleanupScanner::itemFound, [&](CleanupItem i) { items.push_back(i); });
            QObject::connect(&scanner, &CleanupScanner::scanFinished, [&](qint64 bytes, int) { finalBytes = bytes; });
            scanner.startScan();
            scanner.wait();
            CHECK(items.size() == 1); // chỉ "real"
            CHECK(finalBytes == 50000);
            for (const auto& it : items)
                CHECK(!it.path.endsWith("jlink"));

            // CleanupExecutor: dù bị yêu cầu, junction KHÔNG bị xóa và dữ liệu đích còn nguyên
            CleanupExecutor executor;
            executor.setItems({junction}, {70000});
            bool success = true;
            int count = -1;
            QString note;
            QObject::connect(&executor, &CleanupExecutor::executionFinished, [&](bool ok, QString n, qint64, int cnt) {
                success = ok;
                count = cnt;
                note = n;
            });
            executor.start();
            executor.wait();
            CHECK(!success);
            CHECK(count == 0);
            CHECK(!note.isEmpty());
            CHECK(FsSafety::existsNoFollow(junction));
            CHECK(QFile::exists(tmp.path() + "/outside/precious.bin"));

            // LargeFileScanner: tệp sau junction không được đưa vào danh sách
            LargeFileScanner large;
            large.setRootPath(tmp.path() + "/scan");
            large.setMinSizeBytes(1000);
            QList<LargeFileEntry> largeResults;
            QObject::connect(&large, &LargeFileScanner::scanFinished, [&](QList<LargeFileEntry> r) { largeResults = r; });
            large.startScan();
            large.wait();
            CHECK(largeResults.size() == 1);
            CHECK(largeResults.size() == 1 && largeResults[0].path.endsWith("big.bin"));
            CHECK(largeResults.size() == 1 && largeResults[0].lastModified.isValid());
        }

        // DuplicateFinder: cùng MỘT tệp thấy qua junction hoặc hardlink không phải là "bản trùng"
        QTemporaryDir dupTmp;
        CHECK(dupTmp.isValid());
        QDir(dupTmp.path()).mkpath("a");
        writeFile(dupTmp.path() + "/a/only.bin", 9000);
        const bool hardLinked = CreateHardLinkW(reinterpret_cast<const wchar_t*>(QDir::toNativeSeparators(dupTmp.path() + "/a/hard.bin").utf16()),
                                                reinterpret_cast<const wchar_t*>(QDir::toNativeSeparators(dupTmp.path() + "/a/only.bin").utf16()),
                                                nullptr) != 0;
        CHECK(hardLinked);
        const bool dupJunction = makeJunction(dupTmp.path() + "/b", dupTmp.path() + "/a");

        FsSafety::FileIdentity id1, id2;
        CHECK(FsSafety::fileIdentity(dupTmp.path() + "/a/only.bin", &id1));
        if (hardLinked)
        {
            CHECK(FsSafety::fileIdentity(dupTmp.path() + "/a/hard.bin", &id2));
            CHECK(id1 == id2);
        }

        auto findDuplicates = [&]() {
            QList<DuplicateGroup> groups;
            DuplicateFinder finder;
            finder.setRootPath(dupTmp.path());
            finder.setMinSizeBytes(100);
            QObject::connect(&finder, &DuplicateFinder::scanFinished, [&](QList<DuplicateGroup> g, qint64, int) { groups = g; });
            finder.startScan();
            finder.wait();
            return groups;
        };
        // only.bin, hard.bin (hardlink) và b/only.bin, b/hard.bin (qua junction) đều là MỘT tệp -> 0 nhóm
        CHECK(findDuplicates().isEmpty());

        // Thêm một bản sao THẬT -> đúng 1 nhóm, 2 thành viên là 2 tệp vật lý khác nhau
        writeFile(dupTmp.path() + "/a/copy.bin", 9000);
        const auto groups = findDuplicates();
        CHECK(groups.size() == 1);
        if (groups.size() == 1)
        {
            const DuplicateGroup& g = groups[0];
            CHECK(g.paths.size() == 2);
            CHECK(g.lastWriteTimes.size() == g.paths.size());
            CHECK(g.wastedBytes() == 9000);
            int copies = 0;
            for (const QString& path : g.paths)
            {
                if (path.endsWith("copy.bin")) ++copies;
                if (dupJunction)
                    CHECK(!path.contains("/b/")); // không có đường dẫn nào đi qua junction
            }
            CHECK(copies == 1);

            // fileUnchanged: đúng lúc vừa quét; sai sau khi tệp bị sửa hoặc bị xóa
            for (int i = 0; i < g.paths.size(); ++i)
                CHECK(DuplicateFinder::fileUnchanged(g.paths[i], g.sizeEachBytes, g.lastWriteTimes[i]));
            CHECK(!DuplicateFinder::fileUnchanged(g.paths[0], g.sizeEachBytes + 1, g.lastWriteTimes[0]));
            CHECK(!DuplicateFinder::fileUnchanged(g.paths[0], g.sizeEachBytes, g.lastWriteTimes[0] + 10000000));
            {
                QFile f(dupTmp.path() + "/a/copy.bin");
                CHECK(f.open(QIODevice::Append));
                f.write("thay doi");
            }
            for (int i = 0; i < g.paths.size(); ++i)
                if (g.paths[i].endsWith("copy.bin"))
                    CHECK(!DuplicateFinder::fileUnchanged(g.paths[i], g.sizeEachBytes, g.lastWriteTimes[i]));
            CHECK(!DuplicateFinder::fileUnchanged(dupTmp.path() + "/a/khong_ton_tai.bin", 9000, 0));
        }
    }

    // ---- CleanupExecutor: lối tắt hỏng phải được XÓA THẬT, đường dẫn lặp chỉ tính một lần ----
    {
        QTemporaryDir tmp;
        CHECK(tmp.isValid());
        const QString target = tmp.path() + "/target.txt";
        const QString link = tmp.path() + "/broken.lnk";
        writeFile(target, 50);
        const bool linked = QFile::link(target, link);
        CHECK(linked);
        CHECK(QFile::remove(target)); // lối tắt giờ trỏ tới một tệp không còn tồn tại
        if (linked)
        {
            CHECK(FsSafety::existsNoFollow(link)); // chính tệp .lnk vẫn còn đó
            const qint64 linkSize = FsSafety::rawInfo(link).sizeBytes;

            const QString dup = tmp.path() + "/dup_listed.tmp";
            writeFile(dup, 400);

            CleanupExecutor executor;
            // 'dup' xuất hiện 3 lần (2 hạng mục cùng quét một thư mục, khác hoa thường/dấu gạch)
            executor.setItems({link, dup, QString(dup).toUpper(), dup + "/."}, {linkSize, 400, 400, 400});
            bool success = false;
            qint64 freed = -1;
            int count = -1;
            QObject::connect(&executor, &CleanupExecutor::executionFinished, [&](bool ok, QString, qint64 bytes, int cnt) {
                success = ok;
                freed = bytes;
                count = cnt;
            });
            executor.start();
            executor.wait();
            CHECK(success);
            CHECK(count == 2);              // lối tắt + dup (một lần)
            CHECK(freed == linkSize + 400); // không cộng 400 ba lần
            CHECK(!FsSafety::existsNoFollow(link)); // trước đây: báo "đã giải phóng" nhưng tệp .lnk vẫn còn
            CHECK(!FsSafety::existsNoFollow(dup));
        }

        // Đường dẫn rỗng/tương đối/gốc ổ đĩa không bao giờ được chuyển cho Shell để xóa
        CleanupExecutor refuser;
        refuser.setItems({QString(), "Windows.old", QDir(tmp.path()).rootPath()}, {1, 1, 1});
        bool success = true;
        int count = -1;
        QObject::connect(&refuser, &CleanupExecutor::executionFinished, [&](bool ok, QString, qint64, int cnt) {
            success = ok;
            count = cnt;
        });
        refuser.start();
        refuser.wait();
        CHECK(!success);
        CHECK(count == 0);
        CHECK(QDir(QDir(tmp.path()).rootPath()).exists());
    }

    // ---- RecycleBinOps: mục không vào Thùng rác được phải bị nhận ra TRƯỚC khi đưa cho Shell ----
    {
        using namespace RecycleBinOps::internal;
        const qint64 mb = 1024 * 1024;
        CHECK(recycleVerdict(DriveKind::Fixed, false, 8225, 100 * mb).isEmpty());
        CHECK(recycleVerdict(DriveKind::Fixed, false, 8225, 8225 * mb).isEmpty());     // vừa khít vẫn vào được
        CHECK(!recycleVerdict(DriveKind::Fixed, false, 8225, 8225 * mb + 1).isEmpty()); // lớn hơn -> Shell sẽ hủy hẳn
        CHECK(!recycleVerdict(DriveKind::Fixed, true, 8225, 10).isEmpty());             // Thùng rác bị tắt cho ổ này
        CHECK(recycleVerdict(DriveKind::Fixed, false, -1, 500000 * mb).isEmpty());      // không đọc được cấu hình -> không kết luận
        CHECK(!recycleVerdict(DriveKind::Network, false, 8225, 10).isEmpty());
        CHECK(!recycleVerdict(DriveKind::Removable, false, 8225, 10).isEmpty());
        CHECK(!recycleVerdict(DriveKind::Other, false, 8225, 10).isEmpty());

        // Máy thật (chỉ đọc registry + loại ổ): một tệp tạm nhỏ trên ổ cố định phải vào Thùng rác được,
        // còn một "tệp" 100.000 TB chắc chắn lớn hơn mọi Thùng rác nếu đọc được cấu hình.
        QTemporaryDir tmp;
        CHECK(tmp.isValid());
        const QString small = tmp.path() + "/small.tmp";
        writeFile(small, 10);
        const QString smallReason = RecycleBinOps::notRecyclableReason(small, 10);
        const QString hugeReason = RecycleBinOps::notRecyclableReason(small, 100000LL * 1024 * 1024 * mb);
        std::printf("RecycleBinOps: tep nho -> '%s'; tep khong lo -> '%s'\n", qPrintable(smallReason), qPrintable(hugeReason));
        CHECK(smallReason.isEmpty());
    }

    // ---- PartitionManager: kẹp kích thước + lớp kiểm tra cuối trước khi resize (THUẦN, không chạy gì) ----
    {
        using namespace PartitionManager;
        const double gb = 1024.0 * 1024.0 * 1024.0;

        SupportedSizeRange range;
        range.ok = true;
        range.minBytes = 40000000000LL;
        range.maxBytes = 99999999488LL;
        // Ô nhập làm tròn 2 chữ số GB: giá trị tối đa hiển thị (93.13) đổi ra byte VƯỢT maxBytes thật
        const double spinMax = 93.14; // làm tròn lên của 99999999488 / GB = 93.1322...
        CHECK(static_cast<qint64>(spinMax * gb) > range.maxBytes);
        CHECK(internal::clampResizeBytes(spinMax, range) == range.maxBytes);
        CHECK(internal::clampResizeBytes(1.0, range) == range.minBytes);
        CHECK(internal::clampResizeBytes(50.0, range) == static_cast<qint64>(50.0 * gb));

        PartitionInfo c;
        c.diskNumber = 0;
        c.partitionNumber = 2;
        c.driveLetter = "C";
        c.sizeBytes = 90000000000LL;
        PartitionInfo d;
        d.diskNumber = 1;
        d.partitionNumber = 1;
        d.driveLetter = "D";
        d.sizeBytes = 500000000000LL;
        const QList<PartitionInfo> list = {c, d};

        // Hợp lệ: đúng phân vùng, đúng kích thước lúc tra, kích thước mới trong khoảng
        CHECK(internal::resizeBlockReason(0, 2, 90000000000LL, list, range, 60000000000LL).isEmpty());
        // Phân vùng không còn (rút ổ/đổi số) -> từ chối
        CHECK(!internal::resizeBlockReason(3, 1, 90000000000LL, list, range, 60000000000LL).isEmpty());
        CHECK(!internal::resizeBlockReason(0, 2, 90000000000LL, {}, range, 60000000000LL).isEmpty());
        CHECK(!internal::resizeBlockReason(-1, -1, 90000000000LL, list, range, 60000000000LL).isEmpty());
        // Số đĩa/phân vùng vẫn có nhưng giờ là phân vùng KHÁC (kích thước khác lúc tra) -> từ chối
        CHECK(!internal::resizeBlockReason(1, 1, 90000000000LL, list, range, 60000000000LL).isEmpty());
        // Kích thước mới ngoài khoảng (theo byte) -> từ chối
        CHECK(!internal::resizeBlockReason(0, 2, 90000000000LL, list, range, range.minBytes - 1).isEmpty());
        CHECK(!internal::resizeBlockReason(0, 2, 90000000000LL, list, range, range.maxBytes + 1).isEmpty());
        CHECK(!internal::resizeBlockReason(0, 2, 90000000000LL, list, range, 0).isEmpty());
        CHECK(internal::resizeBlockReason(0, 2, 90000000000LL, list, range, range.minBytes).isEmpty());
        CHECK(internal::resizeBlockReason(0, 2, 90000000000LL, list, range, range.maxBytes).isEmpty());
        // Không đổi gì -> từ chối
        CHECK(!internal::resizeBlockReason(0, 2, 90000000000LL, list, range, 90000000000LL).isEmpty());
        // Không xác nhận lại được khoảng cho phép -> từ chối
        CHECK(!internal::resizeBlockReason(0, 2, 90000000000LL, list, SupportedSizeRange{}, 60000000000LL).isEmpty());
    }

    // =====================================================================================
    // Hồi quy cho đợt stress test (tests/disk_vpn_stress_tests.cpp): mỗi khối dưới đây là một lỗi THẬT đã
    // tái hiện được bằng chạy thử. Vẫn chỉ đụng tới QTemporaryDir.
    // =====================================================================================
    // Thao tác tệp THÔ qua "\\?\..." - cách duy nhất tạo/kiểm được tên có dấu chấm/khoảng trắng ở cuối.
    auto rawPath = [](const QString& path) { return (QStringLiteral("\\\\?\\") + QDir::toNativeSeparators(path)).toStdWString(); };
    auto rawCreate = [&](const QString& path, const QByteArray& content) {
        const HANDLE h = CreateFileW(rawPath(path).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE)
            return false;
        DWORD written = 0;
        WriteFile(h, content.constData(), static_cast<DWORD>(content.size()), &written, nullptr);
        CloseHandle(h);
        return written == static_cast<DWORD>(content.size());
    };
    auto rawExists = [&](const QString& path) { return GetFileAttributesW(rawPath(path).c_str()) != INVALID_FILE_ATTRIBUTES; };

    // ---- Tên có dấu chấm/khoảng trắng cuối: yêu cầu xóa "report." từng làm Shell xóa "report" (tệp KHÁC) ----
    {
        QTemporaryDir tmp;
        CHECK(tmp.isValid());
        const QString dir = tmp.path();
        CHECK(rawCreate(dir + "/report", QByteArray(6000, 'A')));
        CHECK(rawCreate(dir + "/report.", QByteArray(6000, 'B')));
        CHECK(rawCreate(dir + "/copy", QByteArray(6000, 'B'))); // trùng NỘI DUNG với "report."
        CHECK(rawCreate(dir + "/notes", QByteArray("that")));
        CHECK(rawCreate(dir + "/notes ", QByteArray("khoang trang cuoi")));

        // FsSafety nhìn đúng CHÍNH tệp có dấu chấm cuối, và biết nó không an toàn để giao cho Shell
        CHECK(FsSafety::rawInfo(dir + "/report.").exists);
        CHECK(!FsSafety::unsafeShellPathReason(dir + "/report.").isEmpty());
        CHECK(!FsSafety::unsafeShellPathReason(dir + "/notes ").isEmpty());
        CHECK(FsSafety::unsafeShellPathReason(dir + "/report").isEmpty());

        for (bool permanent : {false, true})
        {
            QString err;
            const QStringList request = {dir + "/report.", dir + "/notes "};
            CHECK(!(permanent ? RecycleBinOps::permanentlyDelete(request, &err) : RecycleBinOps::moveToRecycleBin(request, &err)));
            CHECK(!err.isEmpty());
            CHECK(rawExists(dir + "/report")); // tệp "hàng xóm" KHÔNG bị xóa thay
            CHECK(rawExists(dir + "/notes"));
            CHECK(rawExists(dir + "/report."));
            CHECK(rawExists(dir + "/notes "));
        }

        // CleanupExecutor: bị từ chối, báo là mục bị bỏ qua vì lý do an toàn, không tính là đã giải phóng
        CleanupExecutor executor;
        executor.setItems({dir + "/report.", dir + "/notes "}, {6000, 17});
        executor.setPermanentDelete(true);
        bool success = true;
        int count = -1;
        QString note;
        QObject::connect(&executor, &CleanupExecutor::executionFinished, [&](bool ok, QString n, qint64, int c) {
            success = ok;
            note = n;
            count = c;
        });
        executor.start();
        executor.wait();
        CHECK(!success && count == 0);
        CHECK(note.contains(QString::fromUtf8("lý do an toàn")));
        CHECK(rawExists(dir + "/report") && rawExists(dir + "/notes"));

        // DuplicateFinder: "report." không thể được băm đúng tệp qua Win32 (QFile mở nhầm sang "report") nên
        // bị loại - nhóm duy nhất hợp lệ không tồn tại ở đây ("report" khác nội dung với "copy").
        DuplicateFinder finder;
        QList<DuplicateGroup> groups;
        bool finished = false;
        QObject::connect(&finder, &DuplicateFinder::scanFinished, [&](QList<DuplicateGroup> g, qint64, int) {
            groups = g;
            finished = true;
        });
        finder.setRootPath(dir);
        finder.setMinSizeBytes(1);
        finder.startScan();
        finder.wait();
        CHECK(finished);
        CHECK(groups.isEmpty());

        // QTemporaryDir không tự xóa được 2 tên này
        DeleteFileW(rawPath(dir + "/report.").c_str());
        DeleteFileW(rawPath(dir + "/notes ").c_str());
    }

    // ---- Một tệp đang bị khóa/một mục đã mất/một mục lặp không còn chặn các tệp đứng SAU nó ----
    {
        QTemporaryDir tmp;
        CHECK(tmp.isValid());
        QStringList files;
        for (int i = 0; i < 6; ++i)
        {
            files << tmp.path() + QString("/f%1.tmp").arg(i);
            writeFile(files.last(), 10);
        }
        const HANDLE lock = CreateFileW(rawPath(files[1]).c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        CHECK(lock != INVALID_HANDLE_VALUE);
        CHECK(FsSafety::lockedAgainstDelete(files[1]));
        CHECK(!FsSafety::lockedAgainstDelete(files[2]));

        QString err;
        const QStringList request = {files[0], files[1], tmp.path() + "/da_mat.tmp", files[2], files[2].toUpper(),
                                     QDir::toNativeSeparators(files[3]), files[4], files[5]};
        CHECK(!RecycleBinOps::moveToRecycleBin(request, &err)); // có mục không xóa được -> false + lý do
        CHECK(!err.isEmpty());
        CHECK(QFile::exists(files[1]));
        for (int i : {0, 2, 3, 4, 5})
            CHECK(!QFile::exists(files[i]));
        CloseHandle(lock);
        CHECK(!FsSafety::lockedAgainstDelete(files[1]));
        CHECK(RecycleBinOps::moveToRecycleBin(request, &err)); // hết khóa: xóa nốt, mục đã mất được bỏ qua
        CHECK(!QFile::exists(files[1]));
    }

    // ---- Ký tự đại diện: Shell sẽ xóa MỌI tệp khớp mẫu; FindFirstFile trả về một tệp KHÁC khớp mẫu ----
    {
        QTemporaryDir tmp;
        CHECK(tmp.isValid());
        writeFile(tmp.path() + "/a1.tmp", 5);
        writeFile(tmp.path() + "/a2.tmp", 5);
        CHECK(!FsSafety::existsNoFollow(tmp.path() + "/a*.tmp"));
        CHECK(!FsSafety::rawInfo(tmp.path() + "/a?.tmp").exists);
        CHECK(!FsSafety::existsNoFollow(tmp.path() + "/*"));
        QString err;
        CHECK(!RecycleBinOps::permanentlyDelete({tmp.path() + "/a*.tmp", tmp.path() + "/a?.tmp", tmp.path() + "/*"}, &err));
        CHECK(!err.isEmpty());
        CHECK(QFile::exists(tmp.path() + "/a1.tmp") && QFile::exists(tmp.path() + "/a2.tmp"));
    }

    // ---- unsafeCleanupRootReason: các cách viết KHÁC của cùng một thư mục được bảo vệ ----
    {
        const QStringList prot = {"C:/Users/Ai Do", "C:/Program Files", "C:/Windows"};
        // QDir::cleanPath để sót "//" sau khi bỏ "." ("C://.//Windows" -> "C://Windows") - từng lọt qua phép so
        CHECK(!FsSafety::unsafeCleanupRootReason("C://.//Windows", prot).isEmpty());
        CHECK(!FsSafety::unsafeCleanupRootReason("c:\\\\.\\\\Program Files", prot).isEmpty());
        CHECK(!FsSafety::unsafeCleanupRootReason("C:///.///", prot).isEmpty()); // gốc ổ đĩa
        CHECK(!FsSafety::unsafeCleanupRootReason("\\\\?\\C:\\Windows", prot).isEmpty());
        CHECK(!FsSafety::unsafeCleanupRootReason("//?/C:/Users/Ai Do", prot).isEmpty());
        CHECK(!FsSafety::unsafeCleanupRootReason("\\\\.\\C:\\Windows\\Temp", prot).isEmpty()); // tiền tố thiết bị
        CHECK(!FsSafety::unsafeCleanupRootReason("C:/Windows.", prot).isEmpty());             // Win32 bỏ dấu chấm cuối
        CHECK(!FsSafety::unsafeCleanupRootReason("C:/Users./Ai Do", prot).isEmpty());
        CHECK(!FsSafety::unsafeCleanupRootReason("\\\\localhost\\C$\\Windows", prot).isEmpty()); // chia sẻ quản trị
        CHECK(!FsSafety::unsafeCleanupRootReason("\\\\127.0.0.1\\c$", prot).isEmpty());
        CHECK(!FsSafety::unsafeCleanupRootReason("\\\\may\\ADMIN$\\Temp", prot).isEmpty());
        CHECK(!FsSafety::unsafeCleanupRootReason("C:/Temp/*", prot).isEmpty());                // ký tự đại diện
        CHECK(!FsSafety::unsafeCleanupRootReason("C:/Windows::$DATA", prot).isEmpty());        // luồng dữ liệu phụ
        CHECK(!FsSafety::unsafeCleanupRootReason(QString("C:/Temp") + QChar(0) + "x", prot).isEmpty());
        // ...mà không chặn nhầm thư mục con hợp lệ viết theo cùng các kiểu đó
        CHECK(FsSafety::unsafeCleanupRootReason("C://.//Windows//Temp", prot).isEmpty());
        CHECK(FsSafety::unsafeCleanupRootReason("\\\\?\\C:\\Windows\\Temp", prot).isEmpty());
        CHECK(FsSafety::unsafeCleanupRootReason("\\\\localhost\\C$\\Windows\\Temp", prot).isEmpty());
        CHECK(FsSafety::unsafeCleanupRootReason("C:/Windows.old", prot).isEmpty());

        // Tên ngắn 8.3 của một thư mục được bảo vệ THẬT (TEMP của Windows rất hay ở dạng tên ngắn)
        const QString programFiles = QDir::fromNativeSeparators(qEnvironmentVariable("ProgramFiles"));
        wchar_t shortBuffer[MAX_PATH] = {};
        const DWORD shortLen = GetShortPathNameW(QDir::toNativeSeparators(programFiles).toStdWString().c_str(), shortBuffer, MAX_PATH);
        const QString shortName = QDir::fromNativeSeparators(QString::fromWCharArray(shortBuffer, static_cast<int>(shortLen < MAX_PATH ? shortLen : 0)));
        if (!shortName.isEmpty() && shortName.compare(programFiles, Qt::CaseInsensitive) != 0)
        {
            CHECK(!FsSafety::unsafeCleanupRootReason(shortName, {programFiles}).isEmpty());
            CHECK(!FsSafety::unsafeCleanupRootReason(programFiles, {shortName}).isEmpty());
        }
        else
        {
            std::printf("LUU Y: o dia khong co ten ngan 8.3 cho Program Files - bo qua kiem tra ten ngan\n");
        }
    }

    // ---- CategoryRegistry: thư mục gốc để ghép là GỐC Ổ ĐĨA -> không sinh "C:/Temp", "C:/Logs"... ----
    {
        QTemporaryDir tmp;
        CHECK(tmp.isValid());
        CleanupEnvironment env;
        env.windowsDir = QDir(tmp.path()).rootPath(); // "C:/"
        env.localAppData = QDir(tmp.path()).rootPath();
        env.roamingAppData = QDir(tmp.path()).rootPath();
        for (const CleanupCategory& c : CategoryRegistry::buildCategories(env))
            CHECK(c.rootPaths.isEmpty());
        // Môi trường thật: thư mục Windows lấy từ API của Windows, không phụ thuộc biến môi trường WINDIR
        CHECK(CleanupEnvironment::current().windowsDir.compare(FsSafety::windowsDirectory(), Qt::CaseInsensitive) == 0);
    }

    // ---- PartitionManager: giá trị không phải số/tràn số/kích thước không đọc được ----
    {
        using namespace PartitionManager;
        SupportedSizeRange range;
        range.ok = true;
        range.minBytes = 40000000000LL;
        range.maxBytes = 99999999488LL;
        const double nan = std::numeric_limits<double>::quiet_NaN();
        const double inf = std::numeric_limits<double>::infinity();
        // Ép double -> qint64 ngoài khoảng là hành vi không xác định (thực tế ra INT64_MIN -> bị kẹp về MIN:
        // "vô cực GB" từng thành lệnh THU NHỎ tối đa)
        CHECK(internal::clampResizeBytes(inf, range) == range.maxBytes);
        CHECK(internal::clampResizeBytes(1e300, range) == range.maxBytes);
        CHECK(internal::clampResizeBytes(-inf, range) == range.minBytes);
        CHECK(internal::clampResizeBytes(nan, range) == 0);
        CHECK(internal::clampResizeBytes(50.0, SupportedSizeRange{}) == 0); // khoảng chưa tra -> 0, luôn bị từ chối

        QString err;
        const auto huge = internal::parsePartitionsJson(R"({"DiskNumber":0,"PartitionNumber":1,"Size":1e300})", &err);
        CHECK(huge.size() == 1 && huge[0].sizeBytes == std::numeric_limits<qint64>::max());
        CHECK(!internal::parseSupportedSizeJson(R"({"SizeMin":1e300,"SizeMax":1000})", &err).ok);
        CHECK(!internal::parseSupportedSizeJson(R"({"SizeMin":-5,"SizeMax":1000})", &err).ok);

        // JSON thiếu trường Size -> kích thước 0; "0 lúc tra == 0 hiện tại" KHÔNG phải là đã đối chiếu
        const auto noSize = internal::parsePartitionsJson(R"({"DiskNumber":2,"PartitionNumber":1})", &err);
        CHECK(noSize.size() == 1 && noSize[0].sizeBytes == 0);
        CHECK(!internal::resizeBlockReason(2, 1, 0, noSize, range, range.minBytes).isEmpty());
        SupportedSizeRange negativeMin = range;
        negativeMin.minBytes = -1;
        PartitionInfo p;
        p.diskNumber = 0;
        p.partitionNumber = 2;
        p.sizeBytes = 90000000000LL;
        CHECK(!internal::resizeBlockReason(0, 2, 90000000000LL, {p}, negativeMin, 60000000000LL).isEmpty());

        // Ô nhập 2 chữ số thập phân CHƯA được sửa: 500.107.862.016 byte hiện là 465,76 GB; đổi ngược ra byte
        // lệch ~1,7 MB - từng thành một lệnh Resize-Partition thật dù người dùng không nhập gì.
        const double gb = 1024.0 * 1024.0 * 1024.0;
        CHECK(static_cast<qint64>(465.76 * gb) != 500107862016LL);
        CHECK(internal::isSameSizeAtInputPrecision(465.76, 500107862016LL));
        CHECK(!internal::isSameSizeAtInputPrecision(465.77, 500107862016LL));
        CHECK(!internal::isSameSizeAtInputPrecision(465.75, 500107862016LL));
        CHECK(!internal::isSameSizeAtInputPrecision(nan, 500107862016LL));
    }

    // ---- Sơ đồ đĩa kiểu Disk Management (DiskLayout + đọc Offset/Get-Disk): THUẦN, không chạy PowerShell/không đụng đĩa ----
    {
        using namespace PartitionManager;
        constexpr qint64 MiB = 1024LL * 1024, GiB = 1024 * MiB;
        auto part = [](int num, const char* type, qint64 offsetMiB, qint64 sizeMiB, const char* letter = "", const char* fs = "NTFS") {
            PartitionInfo p;
            p.diskNumber = 0;
            p.partitionNumber = num;
            p.type = type;
            p.driveLetter = letter;
            p.fileSystem = fs;
            p.offsetBytes = offsetMiB * MiB;
            p.sizeBytes = sizeMiB * MiB;
            return p;
        };
        DiskInfo disk0;
        disk0.number = 0;
        disk0.sizeBytes = 256060514304LL;
        disk0.partitionStyle = "GPT";
        // Bố cục THẬT của máy dựng ra ảnh Disk Management: EFI, MSR, C:, D:, ~67 GB chưa phân bổ, Recovery.
        const QList<PartitionInfo> parts = {part(1, "System", 1, 100, "", "FAT32"), part(2, "Reserved", 101, 16, "", ""),
                                            part(3, "Basic", 117, 123557, "C"), part(4, "Basic", 123675, 51394, "D"),
                                            part(5, "Recovery", 243675, 522)};
        const auto rows = DiskLayout::build({disk0}, parts);
        CHECK(rows.size() == 1 && !rows[0].approximate);
        const auto& segs = rows[0].segments;
        CHECK(segs.size() == 6); // khe 1 MiB giữa C: và D: và 1 MiB cuối đĩa nhỏ hơn kMinGapBytes nên KHÔNG thành vùng chưa phân bổ
        CHECK(segs.size() == 6 && segs[4].kind == DiskLayout::SegmentKind::Unallocated);
        CHECK(segs.size() == 6 && segs[4].offsetBytes == (123675 + 51394) * MiB && segs[4].sizeBytes == (243675 - 123675 - 51394) * MiB);
        CHECK(segs.size() == 6 && segs[3].kind == DiskLayout::SegmentKind::Partition && segs[3].partitionIndex == 3); // D: = phần tử số 3 của danh sách
        CHECK(DiskLayout::freeBytesAfter(segs, 3) == (243675 - 123675 - 51394) * MiB); // D: có vùng trống liền kề BÊN PHẢI
        CHECK(DiskLayout::freeBytesAfter(segs, 2) == 0);                                // C: sát D: -> không mở rộng được
        CHECK(DiskLayout::freeBytesBefore(segs, 4) == DiskLayout::freeBytesAfter(segs, 3)); // Recovery: vùng trống nằm bên TRÁI nó
        CHECK(DiskLayout::freeBytesBefore(segs, 3) == 0 && DiskLayout::freeBytesAfter(segs, 99) == 0);

        qint64 total = 0;
        for (const auto& s : segs) total += s.sizeBytes;

        // Thu nhỏ D: 20 GiB -> phần giải phóng NỐI VÀO vùng chưa phân bổ ngay sau (mép phải dịch sang trái, mép trái giữ nguyên)
        {
            const auto after = DiskLayout::projectResize(segs, 3, segs[3].sizeBytes - 20 * GiB);
            CHECK(after.size() == 6);
            CHECK(after[3].offsetBytes == segs[3].offsetBytes); // mép TRÁI đứng yên
            CHECK(after[3].sizeBytes == segs[3].sizeBytes - 20 * GiB);
            CHECK(after[4].kind == DiskLayout::SegmentKind::Unallocated && after[4].sizeBytes == segs[4].sizeBytes + 20 * GiB);
            CHECK(after[4].offsetBytes == segs[4].offsetBytes - 20 * GiB); // vùng trống mở rộng NGƯỢC về phía trái, vẫn liền kề D:
            qint64 t2 = 0;
            for (const auto& s : after) t2 += s.sizeBytes;
            CHECK(t2 == total); // tổng dung lượng bảo toàn
        }
        // Mở rộng D: 30 GiB (< vùng trống) -> lấy từ vùng chưa phân bổ liền kề bên phải
        {
            const auto after = DiskLayout::projectResize(segs, 3, segs[3].sizeBytes + 30 * GiB);
            CHECK(after.size() == 6 && after[3].sizeBytes == segs[3].sizeBytes + 30 * GiB);
            CHECK(after[4].sizeBytes == segs[4].sizeBytes - 30 * GiB && after[4].offsetBytes == segs[4].offsetBytes + 30 * GiB);
        }
        // Mở rộng quá vùng trống -> KẸP bằng đúng vùng trống, vùng đó biến mất, KHÔNG nuốt Recovery
        {
            const auto after = DiskLayout::projectResize(segs, 3, segs[3].sizeBytes + 500 * GiB);
            CHECK(after.size() == 5 && after[3].sizeBytes == segs[3].sizeBytes + segs[4].sizeBytes);
            CHECK(after[4].kind == DiskLayout::SegmentKind::Partition && after[4].sizeBytes == 522 * MiB);
        }
        // C: không có vùng trống liền kề -> mở rộng không đổi được gì; kích thước bằng nhau -> không đổi
        CHECK(DiskLayout::projectResize(segs, 2, segs[2].sizeBytes + GiB)[2].sizeBytes == segs[2].sizeBytes);
        CHECK(DiskLayout::projectResize(segs, 3, segs[3].sizeBytes).size() == segs.size());
        CHECK(DiskLayout::projectResize(segs, 99, GiB).size() == segs.size()); // chỉ số lạ -> nguyên trạng
        // Thu nhỏ phân vùng KHÔNG có vùng trống sau nó (Recovery, cuối đĩa) -> tạo mới một vùng chưa phân bổ phía sau
        {
            const auto after = DiskLayout::projectResize(segs, 4, 400 * MiB);
            CHECK(after.size() == 7 && after[5].sizeBytes == 400 * MiB && after[6].kind == DiskLayout::SegmentKind::Unallocated);
            CHECK(after.size() == 7 && after[6].sizeBytes == 122 * MiB && after[6].offsetBytes == 243675 * MiB + 400 * MiB);
        }

        // Thiếu Offset -> xếp tuần tự theo số phân vùng, báo gần đúng, KHÔNG bịa vùng chưa phân bổ
        {
            QList<PartitionInfo> noOffset = {part(2, "Basic", 0, 500, "D"), part(1, "Basic", 0, 300, "C")};
            for (auto& p : noOffset) p.offsetBytes = -1;
            const auto r = DiskLayout::build({}, noOffset); // cũng không có thông tin đĩa (Get-Disk lỗi)
            CHECK(r.size() == 1 && r[0].approximate && r[0].segments.size() == 2);
            CHECK(r.size() == 1 && r[0].segments.size() == 2 && r[0].segments[0].partitionIndex == 1 && r[0].segments[1].offsetBytes == 300 * MiB);
            CHECK(r.size() == 1 && r[0].disk.sizeBytes == 800 * MiB); // dung lượng đĩa suy từ phân vùng
        }
        // Đĩa trống/chưa khởi tạo -> một vùng chưa phân bổ duy nhất; phân vùng chồng lấn không tạo khoảng âm
        {
            DiskInfo blank;
            blank.number = 3;
            blank.sizeBytes = 1000 * GiB;
            blank.partitionStyle = "RAW";
            const auto r = DiskLayout::build({blank}, {});
            CHECK(r.size() == 1 && r[0].segments.size() == 1 && r[0].segments[0].kind == DiskLayout::SegmentKind::Unallocated);
            CHECK(r.size() == 1 && r[0].segments.size() == 1 && r[0].segments[0].sizeBytes == 1000 * GiB);

            const auto overlap = DiskLayout::build({}, {part(1, "Basic", 1, 100, "C"), part(2, "Basic", 50, 100, "D")});
            CHECK(overlap.size() == 1 && overlap[0].segments.size() == 2 && overlap[0].segments[1].offsetBytes == 101 * MiB);
        }
        // Hai đĩa -> hai hàng theo thứ tự số đĩa
        {
            DiskInfo d1; d1.number = 1; d1.sizeBytes = 100 * GiB;
            PartitionInfo usb = part(1, "Basic", 1, 1000, "E");
            usb.diskNumber = 1;
            const auto r = DiskLayout::build({d1, disk0}, parts + QList<PartitionInfo>{usb});
            CHECK(r.size() == 2 && r[0].disk.number == 0 && r[1].disk.number == 1);
            CHECK(r.size() == 2 && r[1].segments.size() == 2 && r[1].segments[1].kind == DiskLayout::SegmentKind::Unallocated);
        }

        // Độ rộng khối: tổng chính xác, khối nhỏ (EFI 100 MB) vẫn thấy được, tỉ lệ đúng với khối lớn
        {
            QList<qint64> sizes;
            for (const auto& s : segs) sizes << s.sizeBytes;
            for (const int totalPx : {420, 700, 900, 1500})
            {
                const auto w = DiskLayout::computeBlockWidths(sizes, totalPx, 36);
                int sum = 0;
                bool allMin = true;
                for (const int v : w) { sum += v; allMin = allMin && v >= 36; }
                CHECK(sum == totalPx && w.size() == sizes.size() && allMin);
            }
            const auto w = DiskLayout::computeBlockWidths(sizes, 900, 36);
            CHECK(w[0] == 36 && w[1] == 36 && w[5] == 36);          // EFI, MSR, Recovery được nâng lên tối thiểu
            CHECK(w[2] > w[4] && w[4] > w[3]);                       // C: (120 GB) > vùng chưa phân bổ (67 GB) > D: (50 GB)
            const double bpp = DiskLayout::bytesPerPixel(sizes, w, 36);
            CHECK(bpp > 0.0 && std::abs(bpp * w[3] - double(sizes[3])) < double(sizes[3]) * 0.02); // đổi pixel -> byte ở khối lớn sai < 2%
            CHECK(DiskLayout::computeBlockWidths({}, 900, 36).isEmpty());
            CHECK(DiskLayout::computeBlockWidths({5 * GiB}, 300, 36) == QList<int>{300});
            const auto tooNarrow = DiskLayout::computeBlockWidths({GiB, GiB, GiB}, 60, 36); // không đủ chỗ cho 3 khối tối thiểu
            CHECK(tooNarrow.size() == 3 && tooNarrow[0] + tooNarrow[1] + tooNarrow[2] == 60);
            const auto zeroSizes = DiskLayout::computeBlockWidths({0, 0}, 100, 36);
            CHECK(zeroSizes.size() == 2 && zeroSizes[0] + zeroSizes[1] == 100);
        }

        // Hướng thay đổi: khoảng kéo được = giao của khoảng Windows cho phép và hướng đã khóa
        {
            SupportedSizeRange range;
            range.ok = true;
            range.minBytes = qint64(45.29 * GiB);
            range.maxBytes = qint64(117.19 * GiB);
            const qint64 cur = qint64(50.19 * GiB);
            using DiskLayout::ResizeDirection;
            auto both = DiskLayout::boundsForDirection(cur, range, ResizeDirection::Free);
            auto shrink = DiskLayout::boundsForDirection(cur, range, ResizeDirection::ShrinkOnly);
            auto grow = DiskLayout::boundsForDirection(cur, range, ResizeDirection::GrowOnly);
            CHECK(both.minBytes == range.minBytes && both.maxBytes == range.maxBytes);
            CHECK(shrink.minBytes == range.minBytes && shrink.maxBytes == cur); // kéo TRÁI: không vượt quá hiện tại
            CHECK(grow.minBytes == cur && grow.maxBytes == range.maxBytes);     // kéo PHẢI: không nhỏ hơn hiện tại
            CHECK(DiskLayout::boundsForDirection(cur, SupportedSizeRange{}, ResizeDirection::Free).maxBytes == 0);
            CHECK(DiskLayout::boundsForDirection(10 * GiB, range, ResizeDirection::GrowOnly).minBytes == range.minBytes); // hiện tại ngoài khoảng -> kẹp
            CHECK(DiskLayout::boundsForDirection(999 * GiB, range, ResizeDirection::ShrinkOnly).maxBytes == range.maxBytes);

            const double nan = std::numeric_limits<double>::quiet_NaN();
            CHECK(DiskLayout::directionBlockReason(80.0, cur, ResizeDirection::Free).isEmpty());
            CHECK(!DiskLayout::directionBlockReason(80.0, cur, ResizeDirection::ShrinkOnly).isEmpty()); // lớn hơn mà chỉ cho thu nhỏ
            CHECK(DiskLayout::directionBlockReason(46.0, cur, ResizeDirection::ShrinkOnly).isEmpty());
            CHECK(!DiskLayout::directionBlockReason(46.0, cur, ResizeDirection::GrowOnly).isEmpty());   // nhỏ hơn mà chỉ cho mở rộng
            CHECK(DiskLayout::directionBlockReason(80.0, cur, ResizeDirection::GrowOnly).isEmpty());
            CHECK(DiskLayout::directionBlockReason(50.19, cur, ResizeDirection::ShrinkOnly).isEmpty()); // chưa đổi (đúng độ chính xác ô nhập)
            CHECK(DiskLayout::directionBlockReason(50.19, cur, ResizeDirection::GrowOnly).isEmpty());
            CHECK(!DiskLayout::directionBlockReason(nan, cur, ResizeDirection::ShrinkOnly).isEmpty());
            CHECK(!DiskLayout::directionBlockReason(std::numeric_limits<double>::infinity(), cur, ResizeDirection::GrowOnly).isEmpty());
            CHECK(DiskLayout::directionName(ResizeDirection::ShrinkOnly).contains("trái"));
            CHECK(DiskLayout::directionName(ResizeDirection::GrowOnly).contains("phải"));
        }

        // Mô tả thay đổi: nói rõ thu nhỏ/mở rộng, phía giải phóng/lấy thêm, và cảnh báo khi không có vùng trống bên phải
        {
            const qint64 cur = 50 * GiB;
            const QString shrinkText = DiskLayout::describeResize("D:", cur, 30 * GiB, 67 * GiB, 0);
            CHECK(shrinkText.contains("THU NHỎ") && shrinkText.contains("BÊN PHẢI") && shrinkText.contains("TRÁI giữ nguyên"));
            CHECK(shrinkText.contains("20.00 GB"));
            const QString growText = DiskLayout::describeResize("D:", cur, 70 * GiB, 67 * GiB, 0);
            CHECK(growText.contains("MỞ RỘNG") && growText.contains("LIỀN KỀ BÊN PHẢI") && !growText.contains("⚠"));
            const QString noFree = DiskLayout::describeResize("C:", cur, 60 * GiB, 0, 10 * GiB);
            CHECK(noFree.contains("⚠") && noFree.contains("KHÔNG có vùng chưa phân bổ liền kề bên phải") && noFree.contains("BÊN TRÁI"));
            const QString tooMuch = DiskLayout::describeResize("D:", cur, 150 * GiB, 20 * GiB, 0);
            CHECK(tooMuch.contains("Vượt quá"));
            CHECK(DiskLayout::describeResize("D:", cur, cur + 1000, 5 * GiB, 0).contains("Chưa thay đổi")); // < 1 MiB = coi như chưa đổi
            CHECK(DiskLayout::formatSize(100 * MiB) == "100.0 MB" && DiskLayout::formatSize(3 * GiB / 2) == "1.50 GB");
        }

        // Đọc JSON: Offset (thiếu -> -1) và Get-Disk (mảng / object đơn / rỗng / hỏng)
        {
            QString err;
            const auto withOffset = internal::parsePartitionsJson(R"([{"DiskNumber":0,"PartitionNumber":1,"Size":104857600,"Offset":1048576},{"DiskNumber":0,"PartitionNumber":2,"Size":5}])", &err);
            CHECK(withOffset.size() == 2 && withOffset[0].offsetBytes == 1048576 && withOffset[1].offsetBytes == -1);
            const auto disks = internal::parseDisksJson(R"([{"Number":0,"FriendlyName":"SAMSUNG","Size":256060514304,"PartitionStyle":"GPT","IsOffline":false,"IsReadOnly":false},{"Number":1,"FriendlyName":"USB","Size":8000000000,"PartitionStyle":"RAW","IsOffline":true,"IsReadOnly":true}])", &err);
            CHECK(disks.size() == 2 && disks[0].number == 0 && disks[0].sizeBytes == 256060514304LL && disks[0].partitionStyle == "GPT");
            CHECK(disks.size() == 2 && disks[1].isOffline && disks[1].isReadOnly && disks[1].partitionStyle == "RAW");
            const auto single = internal::parseDisksJson(R"({"Number":4,"FriendlyName":"X","Size":10,"PartitionStyle":"MBR"})", &err);
            CHECK(single.size() == 1 && single[0].number == 4 && single[0].partitionStyle == "MBR");
            QString emptyErr, badErr;
            CHECK(internal::parseDisksJson("", &emptyErr).isEmpty() && emptyErr.isEmpty());
            CHECK(internal::parseDisksJson("{khong phai json", &badErr).isEmpty() && !badErr.isEmpty());
            CHECK(internal::parseDisksJson(R"({"Number":0,"Size":1e300})", &err)[0].sizeBytes == std::numeric_limits<qint64>::max()); // tràn số bị bão hòa
            // Kịch bản đọc đĩa chỉ ĐỌC: không có lệnh nào đổi đĩa
            const QString diskScript = internal::buildListDisksScript();
            CHECK(diskScript.contains("Get-Disk") && !diskScript.contains("Resize-Partition") && !diskScript.contains("Set-") &&
                  !diskScript.contains("Remove-") && !diskScript.contains("Clear-") && !diskScript.contains("New-Partition"));
            CHECK(internal::buildListPartitionsScript().contains("Offset"));
        }
    }

    // ---- Hồi quy: junction trỏ vào thư mục ĐƯỢC BẢO VỆ phải bị nhận ra theo danh tính vật lý ----
    // Trước đây unsafeCleanupRootReason chỉ so CHUỖI: "…/rac/toi-baove" trông chẳng liên quan gì tới thư mục
    // được bảo vệ nên được nhận làm thư mục rác. "Thư mục được bảo vệ" ở đây là GIẢ LẬP, nằm trong thư mục tạm.
    {
        QTemporaryDir tmp;
        CHECK(tmp.isValid());
        QDir root(tmp.path());
        root.mkpath("baove/trong/chau");
        root.mkpath("khac");
        root.mkpath("rac");
        writeFile(tmp.path() + "/baove/trong/quy.bin", 1234);
        const QString prot = tmp.path() + "/baove/trong";
        const QString jProt = tmp.path() + "/rac/toi-baove";  // -> chính thư mục được bảo vệ
        const QString jParent = tmp.path() + "/rac/toi-cha";  // -> thư mục CHA của nó (chứa thư mục được bảo vệ)
        const QString jChild = tmp.path() + "/rac/toi-chau";  // -> thư mục CON của nó (hợp lệ, như C:/Windows/Temp)
        const QString jOther = tmp.path() + "/rac/toi-khac";  // -> thư mục không liên quan
        const bool made = makeJunction(jProt, prot) && makeJunction(jParent, tmp.path() + "/baove") &&
                          makeJunction(jChild, prot + "/chau") && makeJunction(jOther, tmp.path() + "/khac");
        if (!made)
            std::printf("LUU Y: khong tao duoc junction (mklink /J) - bo qua kiem tra junction toi thu muc duoc bao ve\n");
        else
        {
            CHECK(!FsSafety::unsafeCleanupRootReason(jProt, {prot}).isEmpty());
            CHECK(!FsSafety::unsafeCleanupRootReason(jParent, {prot}).isEmpty());
            CHECK(FsSafety::unsafeCleanupRootReason(jChild, {prot}).isEmpty());
            CHECK(FsSafety::unsafeCleanupRootReason(jOther, {prot}).isEmpty());
            CHECK(FsSafety::unsafeCleanupRootReason(tmp.path() + "/rac", {prot}).isEmpty()); // thư mục thường
            CHECK(FsSafety::unsafeCleanupRootReason(jProt, {}).isEmpty()); // không có gì được bảo vệ để trùng
            // Đường dẫn đi XUYÊN qua một liên kết: "<junction tới cha>/trong" chính là thư mục được bảo vệ
            // (không đặt tên thư mục là "con": đó là tên thiết bị dành riêng của Windows, không tạo được)
            CHECK(!FsSafety::unsafeCleanupRootReason(jParent + "/trong", {prot}).isEmpty());
            CHECK(FsSafety::unsafeCleanupRootReason(jParent + "/trong/chau", {prot}).isEmpty());
            std::printf("junction -> thu muc duoc bao ve: %s\n", qPrintable(FsSafety::unsafeCleanupRootReason(jProt, {prot})));

            // CategoryRegistry: TEMP là junction tới thư mục được bảo vệ -> hạng mục "Tệp tạm" không khả dụng
            auto userTempRoots = [](const CleanupEnvironment& env) {
                for (const CleanupCategory& c : CategoryRegistry::buildCategories(env))
                    if (c.id == CleanupCategoryId::UserTemp)
                        return c.rootPaths;
                return QStringList{"<khong co hang muc>"};
            };
            CleanupEnvironment env;
            env.protectedDirs = {prot};
            env.tempDir = jProt;
            CHECK(userTempRoots(env).isEmpty());
            env.tempDir = jOther;
            CHECK(userTempRoots(env).size() == 1);
        }
        // Gỡ CHÍNH các junction (rmdir chỉ gỡ liên kết, không đi vào đích) trước khi thư mục tạm bị dọn.
        for (const QString& j : {jProt, jParent, jChild, jOther})
            if (FsSafety::existsNoFollow(j))
                CHECK(QDir().rmdir(j) && !FsSafety::existsNoFollow(j));
        CHECK(QFile::exists(tmp.path() + "/baove/trong/quy.bin")); // đích còn nguyên
        CHECK(QDir(prot + "/chau").exists());

        // Phép nhận "đích là GỐC Ổ ĐĨA" (dùng cho junction/điểm gắn trỏ vào gốc ổ) - kiểm trên đường dẫn thật,
        // KHÔNG tạo junction nào trỏ ra ngoài thư mục tạm.
        CHECK(FsSafety::resolvesToVolumeRoot(QDir(tmp.path()).rootPath()));
        CHECK(!FsSafety::resolvesToVolumeRoot(tmp.path()));
        CHECK(!FsSafety::resolvesToVolumeRoot(tmp.path() + "/baove/trong/quy.bin"));
        CHECK(!FsSafety::resolvesToVolumeRoot(tmp.path() + "/khong-ton-tai"));
    }

    // ---- Hồi quy: tuổi tệp tạm được kiểm LẠI ngay trước khi xóa, không chỉ lúc quét ----
    {
        QTemporaryDir tmp;
        CHECK(tmp.isValid());
        const QString fresh = tmp.path() + "/vua-sua.tmp";       // được ghi SAU lúc quét (thời điểm sửa = bây giờ)
        const QString old = tmp.path() + "/cu.tmp";              // sửa lần cuối 1 giờ trước
        const QString freshDir = tmp.path() + "/thu-muc-dang-dung";
        const QString noLimit = tmp.path() + "/khong-gioi-han.log"; // hạng mục không đặt tuổi tối thiểu
        writeFile(fresh, 10);
        writeFile(old, 20);
        QDir(tmp.path()).mkpath("thu-muc-dang-dung");
        writeFile(freshDir + "/dang-ghi.dat", 30);
        writeFile(noLimit, 40);
        {
            QFile f(old);
            CHECK(f.open(QIODevice::ReadWrite));
            CHECK(f.setFileTime(QDateTime::currentDateTime().addSecs(-3600), QFileDevice::FileModificationTime));
        }

        CleanupExecutor executor;
        executor.setItems({fresh, old, freshDir, noLimit}, {10, 20, 30, 40}, {300, 300, 300, 0});
        executor.setPermanentDelete(true); // tệp của chính test trong thư mục tạm - không đưa rác vào Thùng rác
        bool success = false;
        qint64 freed = -1;
        int count = -1;
        QString note;
        QObject::connect(&executor, &CleanupExecutor::executionFinished, [&](bool ok, QString n, qint64 bytes, int cnt) {
            success = ok;
            note = n;
            freed = bytes;
            count = cnt;
        });
        executor.start();
        executor.wait();
        CHECK(success);
        CHECK(count == 2);
        CHECK(freed == 60);
        CHECK(note.contains(QString::fromUtf8("2 mục được GIỮ LẠI")));
        CHECK(FsSafety::existsNoFollow(fresh));
        CHECK(FsSafety::existsNoFollow(freshDir + "/dang-ghi.dat"));
        CHECK(!FsSafety::existsNoFollow(old));
        CHECK(!FsSafety::existsNoFollow(noLimit));

        // Không truyền tuổi tối thiểu (mọi nơi gọi cũ): hành vi như trước - xóa cả mục vừa sửa.
        CleanupExecutor plain;
        plain.setItems({fresh}, {10});
        plain.setPermanentDelete(true);
        plain.start();
        plain.wait();
        CHECK(!FsSafety::existsNoFollow(fresh));
    }

    // =====================================================================================
    // FolderTreeScanner: cây thư mục + dung lượng từng nhánh (tab "Cây thư mục"). Mọi thứ chỉ đụng tới QTemporaryDir.
    // =====================================================================================

    // ---- FolderTreeInternal::allocatedBytes / needsExactSize (thuần) ----
    {
        using namespace FolderTreeInternal;
        const qint64 cl = 4096;
        CHECK(allocatedBytes(FILE_ATTRIBUTE_ARCHIVE, 0, cl, -1, 600) == 0);               // tệp rỗng
        CHECK(allocatedBytes(FILE_ATTRIBUTE_ARCHIVE, 1, cl, -1, 600) == 8);               // nằm gọn trong MFT: làm tròn lên 8 byte
        CHECK(allocatedBytes(FILE_ATTRIBUTE_ARCHIVE, 100, cl, -1, 600) == 104);
        CHECK(allocatedBytes(FILE_ATTRIBUTE_ARCHIVE, 600, cl, -1, 600) == 600);           // đúng ngưỡng
        CHECK(allocatedBytes(FILE_ATTRIBUTE_ARCHIVE, 601, cl, -1, 600) == 4096);          // vượt ngưỡng -> 1 cụm
        CHECK(allocatedBytes(FILE_ATTRIBUTE_ARCHIVE, 4096, cl, -1, 600) == 4096);
        CHECK(allocatedBytes(FILE_ATTRIBUTE_ARCHIVE, 4097, cl, -1, 600) == 8192);
        // Giới hạn "resident" theo độ dài tên: tên dài hơn -> ngưỡng thấp hơn (mỗi ký tự lấy 2 byte của bản ghi MFT).
        CHECK(residentLimitFor(0) == kResidentBaseBytes && residentLimitFor(10) == kResidentBaseBytes - 20);
        CHECK(residentLimitFor(1000) == 0 && residentLimitFor(341) == 1 && residentLimitFor(342) == 0); // không bao giờ âm
        CHECK(allocatedBytes(FILE_ATTRIBUTE_ARCHIVE, 100, cl, -1, 0) == 4096);            // FAT/exFAT: không có tệp "resident"
        CHECK(allocatedBytes(FILE_ATTRIBUTE_ARCHIVE, 100, 0, -1, 0) == 100);              // không biết cụm -> kích thước thật
        CHECK(allocatedBytes(FILE_ATTRIBUTE_ARCHIVE, 5000000, 65536, -1, 0) == 5046272);  // cụm lớn (exFAT 64 KiB)
        // Tệp chỉ có trên đám mây (OneDrive "Files On-Demand"): không chiếm chỗ trên đĩa dù kích thước thật rất lớn.
        CHECK(allocatedBytes(FILE_ATTRIBUTE_OFFLINE, 9000000, cl, -1, 600) == 0);
        CHECK(allocatedBytes(0x00400000 /*RECALL_ON_DATA_ACCESS*/, 9000000, cl, -1, 600) == 0);
        CHECK(allocatedBytes(0x00040000 /*RECALL_ON_OPEN*/, 9000000, cl, -1, 600) == 0);
        // Tệp nén/thưa: dùng kích thước thật từ GetCompressedFileSizeW khi có.
        CHECK(allocatedBytes(FILE_ATTRIBUTE_SPARSE_FILE, 50000000, cl, 8192, 600) == 8192);
        CHECK(allocatedBytes(FILE_ATTRIBUTE_COMPRESSED, 1000000, cl, 400000, 600) == 400000);
        CHECK(allocatedBytes(FILE_ATTRIBUTE_SPARSE_FILE, 50000000, cl, -1, 600) == 50003968); // không hỏi được -> làm tròn
        CHECK(needsExactSize(FILE_ATTRIBUTE_SPARSE_FILE, 0));
        CHECK(needsExactSize(FILE_ATTRIBUTE_COMPRESSED, 0));
        CHECK(needsExactSize(FILE_ATTRIBUTE_REPARSE_POINT, 0x80000017)); // WOF (CompactOS)
        CHECK(!needsExactSize(FILE_ATTRIBUTE_REPARSE_POINT, 0x8000001B)); // APPEXECLINK: tệp 0 byte
        CHECK(!needsExactSize(FILE_ATTRIBUTE_ARCHIVE, 0x80000017));       // không phải reparse point thì bỏ qua tag
    }

    // ---- Đối chiếu xấp xỉ với dung lượng cấp phát THẬT của NTFS (FileStandardInfo.AllocationSize) ----
    {
        QTemporaryDir tmp;
        CHECK(tmp.isValid());
        const QString native = QDir::toNativeSeparators(tmp.path());
        wchar_t volume[MAX_PATH + 1] = {};
        wchar_t fsName[MAX_PATH + 1] = {};
        DWORD spc = 0, bps = 0;
        const bool haveVolume = GetVolumePathNameW(reinterpret_cast<LPCWSTR>(native.utf16()), volume, MAX_PATH) &&
                                GetDiskFreeSpaceW(volume, &spc, &bps, nullptr, nullptr) &&
                                GetVolumeInformationW(volume, nullptr, 0, nullptr, nullptr, nullptr, fsName, MAX_PATH);
        if (haveVolume && std::wstring(fsName) == L"NTFS")
        {
            const qint64 cluster = static_cast<qint64>(spc) * bps;
            int mismatches = 0;
            // 601..900 là vùng mờ (tùy độ dài tên/ACL tệp có còn nằm trong MFT không) - không đòi chính xác ở đó.
            for (qint64 size : {0LL, 1LL, 100LL, 400LL, 1500LL, 4096LL, 4097LL, 70000LL, 1000000LL})
            {
                const QString p = tmp.path() + "/cal_" + QString::number(size) + ".bin";
                writeFile(p, size);
                const HANDLE h = CreateFileW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(p).utf16()), FILE_READ_ATTRIBUTES,
                                             FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
                FILE_STANDARD_INFO info{};
                const bool got = h != INVALID_HANDLE_VALUE && GetFileInformationByHandleEx(h, FileStandardInfo, &info, sizeof(info));
                if (h != INVALID_HANDLE_VALUE)
                    CloseHandle(h);
                CHECK(got);
                if (!got)
                    continue;
                // Đúng như bộ quét: giới hạn "resident" tính theo độ dài TÊN tệp.
                const qint64 estimate = FolderTreeInternal::allocatedBytes(
                    FILE_ATTRIBUTE_ARCHIVE, size, cluster, -1, FolderTreeInternal::residentLimitFor(static_cast<int>(QFileInfo(p).fileName().size())));
                if (estimate != info.AllocationSize.QuadPart)
                {
                    ++mismatches;
                    std::printf("  lech: tep %lld byte -> uoc tinh %lld, NTFS cap phat %lld (cum %lld)\n", size, estimate,
                                static_cast<long long>(info.AllocationSize.QuadPart), cluster);
                }
            }
            CHECK(mismatches == 0);
        }
        else
            std::printf("LUU Y: thu muc tam khong nam tren NTFS - bo qua doi chieu AllocationSize\n");
    }

    {
        QTemporaryDir tmp;
        CHECK(tmp.isValid());
        const QString r = tmp.path();
        const QString scanRoot = r + "/scan";

        // Kích thước cụm của ổ chứa thư mục tạm.
        qint64 cluster = 4096;
        bool isNtfs = false;
        {
            const QString native = QDir::toNativeSeparators(r);
            wchar_t volume[MAX_PATH + 1] = {};
            wchar_t fsName[MAX_PATH + 1] = {};
            DWORD spc = 0, bps = 0;
            if (GetVolumePathNameW(reinterpret_cast<LPCWSTR>(native.utf16()), volume, MAX_PATH) &&
                GetDiskFreeSpaceW(volume, &spc, &bps, nullptr, nullptr))
                cluster = static_cast<qint64>(spc) * bps;
            isNtfs = GetVolumeInformationW(volume, nullptr, 0, nullptr, nullptr, nullptr, fsName, MAX_PATH) && std::wstring(fsName) == L"NTFS";
        }
        // Dung lượng chiếm trên đĩa THẬT của từng tệp thử, đọc ĐỘC LẬP bằng FileStandardInfo.AllocationSize (nguồn sự thật);
        // kích thước các tệp thử đều khác nhau nên tra theo kích thước. Bộ quét phải ra ĐÚNG những con số này.
        std::map<qint64, qint64> realAlloc;
        const auto recordTruth = [&](const QString& path, qint64 size) {
            const HANDLE h = CreateFileW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(path).utf16()), FILE_READ_ATTRIBUTES,
                                         FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
            FILE_STANDARD_INFO info{};
            if (h != INVALID_HANDLE_VALUE && GetFileInformationByHandleEx(h, FileStandardInfo, &info, sizeof(info)))
                realAlloc[size] = info.AllocationSize.QuadPart;
            if (h != INVALID_HANDLE_VALUE)
                CloseHandle(h);
        };
        const auto od = [&](qint64 logical) { return realAlloc.count(logical) ? realAlloc.at(logical) : qint64(-1); };

        QDir().mkpath(scanRoot + "/a/deep");
        QDir().mkpath(scanRoot + "/b");
        QDir().mkpath(scanRoot + "/empty");
        QDir().mkpath(scanRoot + "/tiny");
        QDir().mkpath(scanRoot + "/c/d/e/f");
        QDir().mkpath(r + "/outside");
        writeFile(scanRoot + "/a/a1.bin", 3000000);
        writeFile(scanRoot + "/a/a2.bin", 1500000);
        writeFile(scanRoot + "/a/deep/x.bin", 2000000);
        writeFile(scanRoot + "/a/deep/y.bin", 100);
        writeFile(scanRoot + "/b/b1.bin", 500000);
        writeFile(scanRoot + "/tiny/t.bin", 10);
        writeFile(scanRoot + "/c/d/e/f/g.bin", 7000000);
        writeFile(scanRoot + "/root1.bin", 1000);
        writeFile(r + "/outside/precious.bin", 9000000);
        recordTruth(scanRoot + "/a/a1.bin", 3000000);
        recordTruth(scanRoot + "/a/a2.bin", 1500000);
        recordTruth(scanRoot + "/a/deep/x.bin", 2000000);
        recordTruth(scanRoot + "/a/deep/y.bin", 100);
        recordTruth(scanRoot + "/b/b1.bin", 500000);
        recordTruth(scanRoot + "/tiny/t.bin", 10);
        recordTruth(scanRoot + "/c/d/e/f/g.bin", 7000000);
        recordTruth(scanRoot + "/root1.bin", 1000);
        CHECK(realAlloc.size() == 8);
        // Đã xác nhận bằng chạy thật: tệp lớn được cấp phát đúng bội số của cụm (không cấp dư), tệp rất nhỏ nằm trong MFT.
        CHECK(od(3000000) >= 3000000 && od(3000000) < 3000000 + cluster && od(3000000) % cluster == 0);
        CHECK(od(100) < cluster && od(10) < cluster);
        const bool haveJunction = makeJunction(scanRoot + "/jlink", r + "/outside");
        if (!haveJunction)
            std::printf("LUU Y: khong tao duoc junction (mklink /J) - bo qua kiem tra junction cua FolderTreeScanner\n");

        const qint64 logicalTotal = 3000000 + 1500000 + 2000000 + 100 + 500000 + 10 + 7000000 + 1000;
        const qint64 onDiskTotal = od(3000000) + od(1500000) + od(2000000) + od(100) + od(500000) + od(10) + od(7000000) + od(1000);

        bool forceEstimate = false; // true: ép dùng đường ước tính dự phòng (xem FolderTreeScanner::setForceEstimateForTest)
        const auto scan = [&](const QString& root, qint64 big, qint64 keep, int maxBig) {
            FolderTreeScanner s;
            s.setForceEstimateForTest(forceEstimate);
            std::shared_ptr<FolderTree> result;
            bool stopped = false;
            int finished = 0;
            QObject::connect(&s, &FolderTreeScanner::scanFinished, [&](std::shared_ptr<FolderTree> t) { result = t; ++finished; });
            QObject::connect(&s, &FolderTreeScanner::scanStopped, [&]() { stopped = true; });
            s.setRootPath(root);
            s.setBigFileBytes(big);
            s.setKeepFolderBytes(keep);
            s.setMaxBigFilesPerFolder(maxBig);
            s.startScan();
            waitUntil([&]() { return result || stopped; }, 30000);
            s.wait();
            CHECK(!stopped && finished == 1);
            return result;
        };

        // Mặc định (ngưỡng gộp 128 KiB, tệp lớn >= 1 MiB).
        const auto tree = scan(scanRoot, 1024 * 1024, 128 * 1024, 25);
        CHECK(tree && tree->root);
        if (tree && tree->root)
        {
            const FolderNode* root = tree->root.get();
            CHECK(tree->rootPath == QDir::cleanPath(scanRoot));
            CHECK(root->name == tree->rootPath && root->parent == nullptr);
            CHECK(root->fileCount == 8 && tree->stats.files == 8);
            CHECK(root->folderCount == 9 && tree->stats.folders == 9);
            CHECK(root->logicalBytes == logicalTotal && tree->stats.logicalBytes == logicalTotal);
            CHECK(root->bytes == onDiskTotal && tree->stats.bytes == onDiskTotal);
            CHECK(root->ownFileCount == 1 && root->ownBytes == od(1000));
            CHECK(tree->stats.clusterBytes == cluster);
            CHECK(tree->stats.unreadableFolders == 0);
            // Trên NTFS mọi số "chiếm trên đĩa" là số THẬT lấy từ lần liệt kê thư mục - không tệp nào phải ước tính.
            if (isNtfs)
                CHECK(tree->stats.estimatedFiles == 0);
            if (haveJunction)
                CHECK(tree->stats.skippedLinks == 1); // junction KHÔNG được đi vào: precious.bin không bị cộng
            // Thư mục con giữ lại: a (~6,5 MB), c (7 MB), b (~0,5 MB >= 128 KiB); "empty" và "tiny" (0 byte) bị gộp.
            CHECK(root->children.size() == 3);
            if (root->children.size() == 3)
            {
                CHECK(root->children[0]->name == "c" && root->children[1]->name == "a" && root->children[2]->name == "b"); // giảm dần
                CHECK(root->children[0]->bytes == od(7000000));
                CHECK(root->children[1]->bytes == od(3000000) + od(1500000) + od(2000000) + od(100));
                CHECK(root->children[2]->parent == root);
                CHECK(root->children[2]->path() == QDir::cleanPath(scanRoot) + "/b");
            }
            CHECK(root->prunedFolderCount == 2 && root->prunedBytes == od(10)); // "empty" (0) + "tiny" (tệp 10 byte)
            CHECK(root->bytes == root->ownBytes + root->children[0]->bytes + root->children[1]->bytes + root->children[2]->bytes + root->prunedBytes);

            // Tệp lớn (>= 1 MiB) được giữ riêng, giảm dần; phần còn lại gộp trong own*.
            const FolderNode* a = root->children.size() > 1 ? root->children[1].get() : nullptr;
            CHECK(a && a->bigFiles.size() == 2 && a->bigFiles[0].name == "a1.bin" && a->bigFiles[1].name == "a2.bin");
            if (a && a->bigFiles.size() == 2)
                CHECK(a->bigFiles[0].bytes == od(3000000) && a->bigFiles[0].logicalBytes == 3000000);
            const FolderNode* deep = a && !a->children.empty() ? a->children[0].get() : nullptr;
            CHECK(deep && deep->name == "deep" && deep->bigFiles.size() == 1 && deep->bigFiles[0].name == "x.bin");
            CHECK(deep && deep->ownFileCount == 2 && deep->ownBytes == od(2000000) + od(100));
            // Chuỗi thư mục lồng sâu c/d/e/f: tệp g.bin lớn nằm ở đáy, đường dẫn dựng ngược đúng.
            const FolderNode* f = root->children.size() > 0 ? root->children[0].get() : nullptr;
            for (const char* step : {"d", "e", "f"})
            {
                CHECK(f && !f->children.empty() && f->children[0]->name == step);
                f = (f && !f->children.empty()) ? f->children[0].get() : nullptr;
            }
            CHECK(f && f->bigFiles.size() == 1 && f->bigFiles[0].name == "g.bin");
            CHECK(f && f->path() == QDir::cleanPath(scanRoot) + "/c/d/e/f");
        }

        // Đường ƯỚC TÍNH dự phòng (ổ không hỗ trợ FileIdBothDirectoryInfo): cây thử có kích thước dễ đoán nên ra đúng số thật.
        {
            forceEstimate = true;
            const auto est = scan(scanRoot, 1024 * 1024, 128 * 1024, 25);
            forceEstimate = false;
            CHECK(est && est->root);
            if (est && est->root)
            {
                CHECK(est->stats.estimatedFiles == 8 && est->stats.files == 8 && est->stats.folders == 9);
                CHECK(est->stats.logicalBytes == logicalTotal);
                if (isNtfs)
                    CHECK(est->stats.bytes == onDiskTotal); // ước tính cụm + "nằm trong MFT" trùng số thật với các tệp này
                CHECK(est->root->children.size() == 3 && est->root->children[0]->name == "c");
            }
        }

        // Không gộp gì (keep = 0): mọi bất biến cộng dồn phải khớp tuyệt đối ở MỌI nút.
        const auto full = scan(scanRoot, 1, 0, 25);
        CHECK(full && full->root);
        if (full && full->root)
        {
            CHECK(full->root->children.size() == 5); // a, b, c, empty, tiny - junction KHÔNG phải thư mục con
            bool ok = true;
            int nodes = 0;
            std::vector<const FolderNode*> pending{full->root.get()};
            while (!pending.empty())
            {
                const FolderNode* n = pending.back();
                pending.pop_back();
                ++nodes;
                qint64 kidBytes = 0, kidLogical = 0, kidFiles = 0, kidFolders = 0;
                for (size_t i = 0; i < n->children.size(); ++i)
                {
                    const FolderNode* c = n->children[i].get();
                    ok = ok && c->parent == n;
                    ok = ok && (i == 0 || n->children[i - 1]->bytes >= c->bytes); // giảm dần
                    kidBytes += c->bytes;
                    kidLogical += c->logicalBytes;
                    kidFiles += c->fileCount;
                    kidFolders += 1 + c->folderCount;
                    pending.push_back(c);
                }
                ok = ok && n->prunedFolderCount == 0 && n->prunedBytes == 0;
                ok = ok && n->bytes == n->ownBytes + kidBytes;
                ok = ok && n->logicalBytes == n->ownLogicalBytes + kidLogical;
                ok = ok && n->fileCount == n->ownFileCount + kidFiles;
                ok = ok && n->folderCount == kidFolders;
                qint64 big = 0;
                for (const FolderFile& bf : n->bigFiles)
                    big += bf.bytes;
                ok = ok && big <= n->ownBytes;
            }
            CHECK(ok);
            CHECK(nodes == 10); // gốc + 9 thư mục
            CHECK(full->root->bytes == onDiskTotal);
        }

        // Giới hạn số tệp lớn giữ lại mỗi thư mục: chỉ giữ các tệp LỚN NHẤT.
        QDir().mkpath(r + "/many");
        for (int i = 1; i <= 8; ++i)
            writeFile(r + "/many/f" + QString::number(i) + ".bin", i * 100000);
        const auto many = scan(r + "/many", 1, 0, 3);
        CHECK(many && many->root && many->root->bigFiles.size() == 3);
        if (many && many->root && many->root->bigFiles.size() == 3)
        {
            CHECK(many->root->bigFiles[0].name == "f8.bin" && many->root->bigFiles[1].name == "f7.bin" && many->root->bigFiles[2].name == "f6.bin");
            CHECK(many->root->fileCount == 8 && many->root->ownBytes >= 3600000); // vẫn tính ĐỦ 8 tệp trong tổng
        }

        // Gốc không tồn tại / rỗng -> báo "không đọc được", không crash, vẫn kết thúc đúng một lần.
        const auto missing = scan(r + "/khong_ton_tai", 1, 0, 25);
        CHECK(missing && missing->root && missing->root->unreadable && missing->stats.unreadableFolders == 1 && missing->stats.files == 0);
        const auto blank = scan("", 1, 0, 25);
        CHECK(blank && blank->root && blank->root->unreadable);

        // Tệp THƯA (sparse) 50 MB không có dữ liệu: kích thước thật 50 MB nhưng gần như không chiếm chỗ trên đĩa.
        QDir().mkpath(r + "/sparse");
        {
            const HANDLE h = CreateFileW(reinterpret_cast<LPCWSTR>(QDir::toNativeSeparators(r + "/sparse/s.bin").utf16()),
                                         GENERIC_READ | GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            bool madeSparse = false;
            if (h != INVALID_HANDLE_VALUE)
            {
                DWORD ret = 0;
                LARGE_INTEGER size;
                size.QuadPart = 50LL * 1024 * 1024;
                madeSparse = DeviceIoControl(h, FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &ret, nullptr) &&
                             SetFilePointerEx(h, size, nullptr, FILE_BEGIN) && SetEndOfFile(h);
                CloseHandle(h);
            }
            if (madeSparse)
            {
                const auto sp = scan(r + "/sparse", 1, 0, 25);
                CHECK(sp && sp->root && sp->root->logicalBytes == 50LL * 1024 * 1024);
                CHECK(sp && sp->root && sp->root->bytes < 1024 * 1024); // đọc kích thước THẬT qua GetCompressedFileSizeW
            }
            else
                std::printf("LUU Y: khong tao duoc tep thua (sparse) - bo qua kiem tra tep thua\n");
        }

        // Đường dẫn DÀI hơn 260 ký tự (rất hay gặp trong node_modules/cache): vẫn đếm đủ tệp ở đáy.
        {
            QString deepDir = r + "/long";
            for (int i = 0; i < 100; ++i)
                deepDir += "/dddddddd"; // 100 x 9 = 900 ký tự
            if (QDir().mkpath(deepDir) && QFileInfo(deepDir).isDir())
            {
                writeFile(deepDir + "/bottom.bin", 5000);
                const auto lt = scan(r + "/long", 1, 0, 25);
                CHECK(lt && lt->root && lt->root->fileCount == 1 && lt->root->folderCount == 100);
                const FolderNode* n = lt && lt->root ? lt->root.get() : nullptr;
                while (n && !n->children.empty())
                    n = n->children[0].get();
                CHECK(n && n->path() == QDir::cleanPath(deepDir)); // path() dựng ngược đúng ở độ sâu 100
            }
            else
                std::printf("LUU Y: khong tao duoc duong dan dai - bo qua kiem tra duong dan dai\n");
        }

        // Thư mục KHÔNG đọc được (từ chối truy cập): được đánh dấu và đếm, các nhánh khác vẫn quét bình thường.
        {
            QDir().mkpath(r + "/denied/locked");
            writeFile(r + "/denied/locked/secret.bin", 4000);
            writeFile(r + "/denied/open.bin", 2000);
            const QString user = qEnvironmentVariable("USERNAME");
            QProcess icacls;
            icacls.start(AppPaths::systemExecutable("icacls.exe"),
                         {QDir::toNativeSeparators(r + "/denied/locked"), "/deny", user + ":(OI)(CI)(RX)"});
            const bool denied = !user.isEmpty() && icacls.waitForFinished(10000) && icacls.exitCode() == 0;
            if (denied)
            {
                const auto dt = scan(r + "/denied", 1, 0, 25);
                CHECK(dt && dt->root && dt->stats.unreadableFolders == 1 && dt->root->fileCount == 1);
                bool flagged = false;
                if (dt && dt->root)
                    for (const auto& c : dt->root->children)
                        if (c->name == "locked" && c->unreadable)
                            flagged = true;
                CHECK(flagged);
                // Khôi phục quyền để QTemporaryDir dọn được.
                QProcess undo;
                undo.start(AppPaths::systemExecutable("icacls.exe"),
                           {QDir::toNativeSeparators(r + "/denied/locked"), "/remove:d", user});
                undo.waitForFinished(10000);
            }
            else
                std::printf("LUU Y: khong chan duoc quyen doc bang icacls - bo qua kiem tra thu muc khong doc duoc\n");
        }

        // Dừng giữa chừng / chạy lại liên tục: mỗi lượt kết thúc ĐÚNG MỘT lần (xong HOẶC dừng) và lượt sau vẫn đầy đủ.
        {
            for (int d = 0; d < 40; ++d)
            {
                QDir().mkpath(r + "/wide/d" + QString::number(d));
                for (int f = 0; f < 25; ++f)
                    writeFile(r + "/wide/d" + QString::number(d) + "/f" + QString::number(f) + ".bin", 10);
            }
            FolderTreeScanner s;
            int finished = 0, stopped = 0;
            std::shared_ptr<FolderTree> last;
            QObject::connect(&s, &FolderTreeScanner::scanFinished, [&](std::shared_ptr<FolderTree> t) { ++finished; last = t; });
            QObject::connect(&s, &FolderTreeScanner::scanStopped, [&]() { ++stopped; });
            s.setRootPath(r + "/wide");
            for (int round = 0; round < 30; ++round)
            {
                s.startScan();
                if (round % 3 != 0)
                    s.requestStop();
                s.wait();
                QCoreApplication::processEvents();
                CHECK(finished + stopped == round + 1);
            }
            CHECK(finished >= 10 && stopped + finished == 30);
            CHECK(last && last->root && last->root->fileCount == 1000 && last->root->folderCount == 40);
        }
    }

    // =====================================================================================
    // Dời phân vùng / đổi mép TRÁI: kế hoạch + bố cục xem trước (DiskLayout::planChange/projectGeometry/snapMoveStart). THUẦN.
    // =====================================================================================
    {
        using namespace PartitionManager;
        using DiskLayout::Segment;
        using DiskLayout::SegmentKind;
        using DiskLayout::StepKind;
        constexpr qint64 MiB = 1024LL * 1024, GiB = 1024 * MiB;
        auto part = [](int num, const char* type, qint64 offsetMiB, qint64 sizeMiB, const char* letter = "") {
            PartitionInfo p;
            p.diskNumber = 0;
            p.partitionNumber = num;
            p.type = type;
            p.driveLetter = letter;
            p.fileSystem = "NTFS";
            p.offsetBytes = offsetMiB * MiB;
            p.sizeBytes = sizeMiB * MiB;
            return p;
        };
        DiskInfo disk0;
        disk0.number = 0;
        disk0.sizeBytes = 256060514304LL;
        disk0.partitionStyle = "GPT";
        const qint64 diskSize = disk0.sizeBytes;

        // Bố cục máy dựng ra ảnh Disk Management: EFI, MSR, C:, D:, ~67 GB chưa phân bổ, Recovery.
        const QList<PartitionInfo> parts = {part(1, "System", 1, 100), part(2, "Reserved", 101, 16), part(3, "Basic", 117, 123557, "C"),
                                            part(4, "Basic", 123675, 51394, "D"), part(5, "Recovery", 243675, 522)};
        const auto segs = DiskLayout::build({disk0}, parts)[0].segments;
        CHECK(segs.size() == 6);
        const qint64 dStart = 123675 * MiB, dSize = 51394 * MiB, freeStart = dStart + dSize, recStart = 243675 * MiB;
        const int D = 3; // chỉ số trong danh sách phân vùng

        // ---- Chỉ đổi mép phải (như trước v1.25): không có bước chép ----
        {
            auto p = DiskLayout::planChange(segs, D, dStart, dSize - 10 * GiB, 0, diskSize);
            CHECK(p.blockReason.isEmpty() && p.steps.size() == 1 && p.steps[0].kind == StepKind::ShrinkRight && !p.needsMove() && p.copyBytes() == 0);
            p = DiskLayout::planChange(segs, D, dStart, dSize + 20 * GiB, 0, diskSize);
            CHECK(p.blockReason.isEmpty() && p.steps.size() == 1 && p.steps[0].kind == StepKind::GrowRight && !p.needsMove());
            p = DiskLayout::planChange(segs, D, dStart, dSize + 80 * GiB, 0, diskSize); // quá vùng trống
            CHECK(!p.blockReason.isEmpty() && p.steps.isEmpty());
            p = DiskLayout::planChange(segs, D, dStart, dSize, 0, diskSize); // không đổi gì
            CHECK(!p.blockReason.isEmpty());
            // Nhỏ hơn mức Windows cho phép khi thu nhỏ.
            p = DiskLayout::planChange(segs, D, dStart, dSize - 40 * GiB, dSize - 20 * GiB, diskSize);
            CHECK(!p.blockReason.isEmpty() && p.blockReason.contains("Windows"));
            p = DiskLayout::planChange(segs, D, dStart, dSize - 10 * GiB, dSize - 20 * GiB, diskSize);
            CHECK(p.blockReason.isEmpty());
        }

        // ---- Dời giữ kích thước ----
        {
            auto p = DiskLayout::planChange(segs, D, dStart + 10 * GiB, dSize, 0, diskSize); // sang PHẢI 10 GiB (vùng trống bên phải)
            CHECK(p.blockReason.isEmpty() && p.steps.size() == 1 && p.steps[0].kind == StepKind::MoveData && p.needsMove() && p.copyBytes() == dSize);
            CHECK(p.steps[0].after.start == dStart + 10 * GiB && p.steps[0].after.size == dSize);
            // Sát tận Recovery (còn đúng vừa) được; lấn thêm 1 MiB thì chồng Recovery -> chặn.
            p = DiskLayout::planChange(segs, D, recStart - dSize, dSize, 0, diskSize);
            CHECK(p.blockReason.isEmpty() && p.needsMove());
            p = DiskLayout::planChange(segs, D, recStart - dSize + MiB, dSize, 0, diskSize);
            CHECK(!p.blockReason.isEmpty() && p.blockReason.contains("chồng"));
            // Sang TRÁI: C: nằm sát nên chồng lên C: -> chặn.
            p = DiskLayout::planChange(segs, D, dStart - 10 * GiB, dSize, 0, diskSize);
            CHECK(!p.blockReason.isEmpty());
            // Lệch căn lề 1 MiB -> chặn; sát đầu đĩa -> chặn.
            p = DiskLayout::planChange(segs, D, dStart + 10 * GiB + 4096, dSize, 0, diskSize);
            CHECK(!p.blockReason.isEmpty() && p.blockReason.contains("căn"));
            p = DiskLayout::planChange(segs, D, 0, dSize, 0, diskSize);
            CHECK(!p.blockReason.isEmpty());
            // Phân vùng không tồn tại.
            p = DiskLayout::planChange(segs, 99, dStart, dSize, 0, diskSize);
            CHECK(!p.blockReason.isEmpty() && p.steps.isEmpty());
            p = DiskLayout::planChange(segs, D, -5, dSize, 0, diskSize);
            CHECK(!p.blockReason.isEmpty());
            p = DiskLayout::planChange(segs, D, dStart, 0, 0, diskSize);
            CHECK(!p.blockReason.isEmpty());
        }

        // ---- Mép TRÁI: bố cục có vùng trống bên TRÁI của D: ----
        // EFI, C:, [20 GiB trống], D:, [30 GiB trống], E:
        const QList<PartitionInfo> parts2 = {part(1, "System", 1, 100), part(2, "Basic", 101, 100 * 1024, "C"),
                                             part(3, "Basic", 101 + 100 * 1024 + 20 * 1024, 40 * 1024, "D"),
                                             part(4, "Basic", 101 + 100 * 1024 + 20 * 1024 + 40 * 1024 + 30 * 1024, 10 * 1024, "E")};
        DiskInfo disk2 = disk0;
        disk2.sizeBytes = (101 + 100 * 1024 + 20 * 1024 + 40 * 1024 + 30 * 1024 + 10 * 1024 + 2) * MiB; // đuôi 2 MiB < khe tối thiểu: không thành vùng trống
        const auto segs2 = DiskLayout::build({disk2}, parts2)[0].segments;
        CHECK(segs2.size() == 6 && segs2[2].kind == SegmentKind::Unallocated && segs2[4].kind == SegmentKind::Unallocated);
        const qint64 cEnd = (101 + 100 * 1024) * MiB;
        const qint64 d2Start = cEnd + 20 * GiB, d2Size = 40 * GiB, d2End = d2Start + d2Size;
        const int D2 = 2;
        {
            // Kéo mép trái sang TRÁI hết vùng trống: dời trái rồi mở rộng mép phải về chỗ cũ.
            auto p = DiskLayout::planChange(segs2, D2, cEnd, d2End - cEnd, 0, disk2.sizeBytes);
            CHECK(p.blockReason.isEmpty() && p.steps.size() == 2 && p.steps[0].kind == StepKind::MoveData && p.steps[1].kind == StepKind::GrowRight);
            CHECK(p.steps[0].after.start == cEnd && p.steps[0].after.size == d2Size); // chép nguyên kích thước CŨ
            CHECK(p.steps[1].after.start == cEnd && p.steps[1].after.size == d2End - cEnd);
            CHECK(p.copyBytes() == d2Size && p.needsMove());
            CHECK(DiskLayout::describePlan("D:", p).contains("MỞ RỘNG") && DiskLayout::describePlan("D:", p).contains("CHÉP"));
            // Lấn quá C: -> chặn.
            p = DiskLayout::planChange(segs2, D2, cEnd - MiB, d2End - cEnd + MiB, 0, disk2.sizeBytes);
            CHECK(!p.blockReason.isEmpty());
            // Kéo mép trái sang PHẢI 10 GiB: thu nhỏ mép phải rồi dời phải.
            p = DiskLayout::planChange(segs2, D2, d2Start + 10 * GiB, d2Size - 10 * GiB, 0, disk2.sizeBytes);
            CHECK(p.blockReason.isEmpty() && p.steps.size() == 2 && p.steps[0].kind == StepKind::ShrinkRight && p.steps[1].kind == StepKind::MoveData);
            CHECK(p.steps[0].after.start == d2Start && p.steps[0].after.size == d2Size - 10 * GiB);
            CHECK(p.steps[1].after.start == d2Start + 10 * GiB && p.steps[1].after.size == d2Size - 10 * GiB && p.copyBytes() == d2Size - 10 * GiB);
            CHECK(DiskLayout::describePlan("D:", p).contains("THU NHỎ") && DiskLayout::describePlan("D:", p).contains("từ bên trái"));
            // Dời cả khối sang trái (giữ kích thước) - dùng hết 20 GiB trống bên trái.
            p = DiskLayout::planChange(segs2, D2, cEnd, d2Size, 0, disk2.sizeBytes);
            CHECK(p.blockReason.isEmpty() && p.steps.size() == 1 && p.steps[0].kind == StepKind::MoveData);
            CHECK(DiskLayout::describePlan("D:", p).contains("DỜI") && DiskLayout::describePlan("D:", p).contains("TRÁI"));
            // Vừa dời trái vừa thu nhỏ mép phải (ns < s, NS < S): thu nhỏ trước, chép sau.
            p = DiskLayout::planChange(segs2, D2, cEnd + 5 * GiB, d2Size - 5 * GiB, 0, disk2.sizeBytes);
            CHECK(p.blockReason.isEmpty() && p.steps.size() == 2 && p.steps[0].kind == StepKind::ShrinkRight && p.steps[1].kind == StepKind::MoveData);
            // Phân vùng sát vùng trống 30 GiB bên phải: dời phải tối đa 30 GiB.
            p = DiskLayout::planChange(segs2, D2, d2Start + 30 * GiB, d2Size, 0, disk2.sizeBytes);
            CHECK(p.blockReason.isEmpty());
            p = DiskLayout::planChange(segs2, D2, d2Start + 31 * GiB, d2Size, 0, disk2.sizeBytes);
            CHECK(!p.blockReason.isEmpty());
            // Cuối đĩa: phải chừa 1 MiB.
            const qint64 lastEnd = disk2.sizeBytes;
            auto q = DiskLayout::planChange(segs2, 3, (101 + 100 * 1024 + 20 * 1024 + 40 * 1024 + 30 * 1024) * MiB, lastEnd - (101 + 100 * 1024 + 20 * 1024 + 40 * 1024 + 30 * 1024) * MiB, 0, disk2.sizeBytes);
            CHECK(!q.blockReason.isEmpty()); // kéo dài tới tận cuối đĩa -> không chừa chỗ bảng GPT phụ
        }

        // ---- projectGeometry ----
        {
            auto sorted = [](const QList<Segment>& s) {
                qint64 cursor = -1;
                for (const auto& x : s)
                {
                    if (x.offsetBytes < cursor || x.sizeBytes <= 0)
                        return false;
                    cursor = x.offsetBytes + x.sizeBytes;
                }
                return true;
            };
            // Dời D: sang phải 10 GiB: chỗ cũ thành vùng trống bên TRÁI D: (gộp với trống phải còn lại).
            auto after = DiskLayout::projectGeometry(segs, D, dStart + 10 * GiB, dSize);
            CHECK(after.size() == 7 && sorted(after));
            CHECK(after.size() == 7 && after[3].kind == SegmentKind::Unallocated && after[3].offsetBytes == dStart && after[3].sizeBytes == 10 * GiB);
            CHECK(after.size() == 7 && after[4].kind == SegmentKind::Partition && after[4].partitionIndex == D && after[4].offsetBytes == dStart + 10 * GiB && after[4].sizeBytes == dSize);
            CHECK(after.size() == 7 && after[5].kind == SegmentKind::Unallocated && after[5].offsetBytes == dStart + 10 * GiB + dSize);
            // Vị trí/kích thước y hệt hiện tại -> bố cục giống hệt.
            const auto same = DiskLayout::projectGeometry(segs, D, dStart, dSize);
            CHECK(same.size() == segs.size() && sorted(same));
            for (int i = 0; i < same.size() && i < segs.size(); ++i)
                CHECK(same[i].kind == segs[i].kind && same[i].offsetBytes == segs[i].offsetBytes && same[i].sizeBytes == segs[i].sizeBytes);
            // Không nằm gọn trong vùng trống -> trả về nguyên bố cục cũ.
            const auto bad = DiskLayout::projectGeometry(segs, D, dStart - GiB, dSize);
            CHECK(bad.size() == segs.size());
            // Mở rộng sang TRÁI: vùng trống bên trái biến mất (D: lấp đầy).
            const auto grown = DiskLayout::projectGeometry(segs2, D2, cEnd, d2End - cEnd);
            CHECK(grown.size() == 5 && sorted(grown) && grown[2].kind == SegmentKind::Partition && grown[2].offsetBytes == cEnd && grown[2].sizeBytes == d2End - cEnd);
            // Tổng dung lượng bảo toàn (không có khe nhỏ bị bỏ).
            qint64 total1 = 0, total2 = 0;
            for (const auto& s : segs2) total1 += s.sizeBytes;
            for (const auto& s : grown) total2 += s.sizeBytes;
            CHECK(total1 == total2);
        }

        // ---- snapMoveStart ----
        {
            // Gần chỗ cũ = không đổi (kể cả chưa căn lề).
            CHECK(DiskLayout::snapMoveStart(segs, D, dStart + 100 * 1024, diskSize) == dStart);
            // Kéo sang phải 10 GiB + lẻ: làm tròn tới bội số 1 MiB gần nhất.
            const qint64 desired = dStart + 10 * GiB + 300 * 1024;
            CHECK(DiskLayout::snapMoveStart(segs, D, desired, diskSize) == dStart + 10 * GiB);
            CHECK(DiskLayout::snapMoveStart(segs, D, dStart + 10 * GiB + 700 * 1024, diskSize) == dStart + 10 * GiB + MiB);
            // Kéo quá xa bên phải: kẹp ở Recovery. Kéo quá bên trái: kẹp ở mép phải của C: (khe của chính nó bắt đầu từ D:, vì C: sát).
            CHECK(DiskLayout::snapMoveStart(segs, D, recStart + 5 * GiB, diskSize) == recStart - dSize);
            CHECK(DiskLayout::snapMoveStart(segs, D, 0, diskSize) == dStart);
            CHECK(DiskLayout::snapMoveStart(segs, 99, 0, diskSize) == -1);
            // Có khe riêng KHÁC đủ lớn: nhảy sang đó (đổi thứ tự). Bố cục: A(10G) [5G trống] B(20G) [30G trống]
            const QList<PartitionInfo> p3 = {part(1, "Basic", 1, 10 * 1024, "A"), part(2, "Basic", 1 + 10 * 1024 + 5 * 1024, 20 * 1024, "B")};
            DiskInfo d3 = disk0;
            d3.sizeBytes = (1 + 10 * 1024 + 5 * 1024 + 20 * 1024 + 30 * 1024 + 2) * MiB;
            const auto segs3 = DiskLayout::build({d3}, p3)[0].segments;
            CHECK(segs3.size() == 4);
            const qint64 aSize = 10 * GiB, free2Start = (1 + 10 * 1024 + 5 * 1024 + 20 * 1024) * MiB;
            // A muốn tới giữa vùng trống thứ 2 (30G): chọn đúng vị trí đó.
            CHECK(DiskLayout::snapMoveStart(segs3, 0, free2Start + 8 * GiB, d3.sizeBytes) == free2Start + 8 * GiB);
            // B (20G) KHÔNG vừa vùng trống 5G: dù kéo tới đó vẫn ở trong khe của chính nó/khe đủ lớn.
            const qint64 b = DiskLayout::snapMoveStart(segs3, 1, 1 * GiB, d3.sizeBytes);
            CHECK(b >= 0 && b >= 10 * GiB + MiB && b + 20 * GiB <= d3.sizeBytes);
            // Lập kế hoạch nhảy A sang vùng trống 2: chỉ có bước chép; bố cục xem trước hợp lệ.
            const auto plan = DiskLayout::planChange(segs3, 0, free2Start + 8 * GiB, aSize, 0, d3.sizeBytes);
            CHECK(plan.blockReason.isEmpty() && plan.steps.size() == 1 && plan.steps[0].kind == StepKind::MoveData);
            const auto proj = DiskLayout::projectGeometry(segs3, 0, free2Start + 8 * GiB, aSize);
            CHECK(proj.size() == 5 && proj[0].kind == SegmentKind::Unallocated && proj[0].offsetBytes == MiB); // chỗ cũ của A + trống 5G gộp
            CHECK(proj.size() == 5 && proj[0].sizeBytes == 15 * GiB && proj[1].kind == SegmentKind::Partition && proj[1].partitionIndex == 1);
            // Đĩa quá nhỏ cho phân vùng: không có khe -> -1 (ngoại trừ chính chỗ cũ).
            DiskInfo tiny = d3;
            tiny.sizeBytes = (1 + 10 * 1024 + 5 * 1024 + 20 * 1024 + 2) * MiB; // hết vùng trống 30G
            const auto segs4 = DiskLayout::build({tiny}, p3)[0].segments;
            CHECK(DiskLayout::snapMoveStart(segs4, 1, 50 * GiB, tiny.sizeBytes) >= 0); // vẫn có khe của chính B (có 5G trống bên trái)
        }

        // ---- Thuộc tính: với bố cục/đích NGẪU NHIÊN, kế hoạch OK <=> hình học mới hợp lệ theo đáp án độc lập; bố cục xem trước luôn hợp lệ ----
        {
            std::mt19937_64 rng(20261109);
            long long trials = 0, accepted = 0, rejected = 0, bad = 0;
            for (int t = 0; t < 4000; ++t)
            {
                // Dựng bố cục: n phân vùng, khe giữa chúng 0 hoặc >= 8 MiB (tránh khe nhỏ vô hình), kích thước bội 1 MiB.
                const int n = 1 + static_cast<int>(rng() % 5);
                QList<PartitionInfo> ps;
                qint64 cursorMiB = 1; // như đĩa thật: phân vùng đầu ở 1 MiB (khe nhỏ < 4 MiB trước nó không hiện ra nên không thử ở đây)
                for (int i = 0; i < n; ++i)
                {
                    const qint64 gap = (rng() % 3 == 0) ? 8 + static_cast<qint64>(rng() % 200) : 0;
                    const qint64 size = 20 + static_cast<qint64>(rng() % 300);
                    ps << part(i + 1, "Basic", cursorMiB + gap, size, "X");
                    cursorMiB += gap + size;
                }
                const qint64 tail = (rng() % 2) ? 0 : 8 + static_cast<qint64>(rng() % 300);
                DiskInfo d;
                d.number = 0;
                d.sizeBytes = (cursorMiB + tail + 1) * MiB;
                d.partitionStyle = "GPT";
                const auto s = DiskLayout::build({d}, ps)[0].segments;
                const int target = static_cast<int>(rng() % n);
                qint64 curStart = 0, curSize = 0;
                for (const auto& x : s)
                    if (x.kind == SegmentKind::Partition && x.partitionIndex == target)
                    {
                        curStart = x.offsetBytes;
                        curSize = x.sizeBytes;
                    }
                // Đích ngẫu nhiên quanh/trong đĩa, căn 1 MiB (đôi khi lệch hoặc âm để thử chặn).
                qint64 ns = curStart + (static_cast<qint64>(rng() % 801) - 400) * MiB;
                qint64 nsz = curSize + (static_cast<qint64>(rng() % 401) - 200) * MiB;
                if (rng() % 10 == 0)
                    ns += 4096; // lệch căn lề
                if (rng() % 15 == 0)
                    nsz = 0;
                const auto plan = DiskLayout::planChange(s, target, ns, nsz, 0, d.sizeBytes);
                ++trials;

                // Đáp án độc lập.
                bool expectOk = nsz > 0 && ns >= 0 && !(ns == curStart && nsz == curSize);
                if (expectOk && ns + nsz > d.sizeBytes - MiB)
                    expectOk = false;
                if (expectOk && ns != curStart && (ns < MiB || ns % MiB != 0 || (nsz != curSize && (ns + nsz) % MiB != 0)))
                    expectOk = false;
                if (expectOk)
                    for (const auto& x : s)
                        if (x.kind == SegmentKind::Partition && x.partitionIndex != target && ns < x.offsetBytes + x.sizeBytes && ns + nsz > x.offsetBytes)
                            expectOk = false;
                const bool gotOk = plan.blockReason.isEmpty();
                if (gotOk != expectOk)
                {
                    ++bad;
                    if (bad <= 5)
                        std::printf("  LECH ke hoach: target=%d cur=[%lld,+%lld] new=[%lld,+%lld] mong doi %d nhan %d (%s)\n", target,
                                    static_cast<long long>(curStart / MiB), static_cast<long long>(curSize / MiB), static_cast<long long>(ns / MiB),
                                    static_cast<long long>(nsz / MiB), expectOk, gotOk, qPrintable(plan.blockReason));
                    continue;
                }
                if (!gotOk)
                {
                    ++rejected;
                    CHECK(plan.steps.isEmpty());
                    continue;
                }
                ++accepted;
                // Bố cục xem trước: có đúng phân vùng ở đúng chỗ, đã sắp, không chồng, các phân vùng khác KHÔNG đổi.
                const auto proj = DiskLayout::projectGeometry(s, target, ns, nsz);
                bool ok = true;
                qint64 cursor = -1;
                int found = 0;
                for (const auto& x : proj)
                {
                    ok = ok && x.sizeBytes > 0 && x.offsetBytes >= cursor;
                    cursor = x.offsetBytes + x.sizeBytes;
                    if (x.kind == SegmentKind::Partition && x.partitionIndex == target)
                    {
                        ++found;
                        ok = ok && x.offsetBytes == ns && x.sizeBytes == nsz;
                    }
                }
                ok = ok && found == 1;
                for (const auto& x : s)
                {
                    if (x.kind != SegmentKind::Partition || x.partitionIndex == target)
                        continue;
                    bool same = false;
                    for (const auto& y : proj)
                        same = same || (y.kind == SegmentKind::Partition && y.partitionIndex == x.partitionIndex && y.offsetBytes == x.offsetBytes && y.sizeBytes == x.sizeBytes);
                    ok = ok && same;
                }
                // Các bước: kết thúc đúng hình học đích; chép có độ dài = kích thước tại thời điểm chép.
                const auto& last = plan.steps.last();
                ok = ok && last.after.start == ns && last.after.size == nsz;
                bad += ok ? 0 : 1;
            }
            std::printf("Ke hoach doi phan vung ngau nhien: %lld lan thu, %lld chap nhan, %lld tu choi, %lld sai\n", trials, accepted, rejected, bad);
            CHECK(bad == 0 && accepted > 300 && rejected > 300);
        }
    }

    // =====================================================================================
    // Tab "Cây thư mục": xem/xóa từng mục nhỏ - FolderTreeScanner::listFolderLive, FolderTreeEdit, TreeDeleteGuard.
    // Chỉ đụng tới QTemporaryDir; việc xóa thật dùng RecycleBinOps::permanentlyDelete trên tệp do chính test tạo.
    // =====================================================================================
    {
        const auto scanTree = [](const QString& root) {
            FolderTreeScanner s;
            std::shared_ptr<FolderTree> result;
            QObject::connect(&s, &FolderTreeScanner::scanFinished, [&](std::shared_ptr<FolderTree> t) { result = t; });
            s.setRootPath(root);
            s.startScan();
            waitUntil([&]() { return static_cast<bool>(result); }, 30000);
            s.wait();
            return result;
        };
        const auto buildTree = [](const QString& r) {
            QDir().mkpath(r + "/sub1");
            QDir().mkpath(r + "/sub2");
            QDir().mkpath(r + "/smallA");
            QDir().mkpath(r + "/smallB/inner");
            QDir().mkpath(r + "/emptyDir");
            writeFile(r + "/big1.bin", 3000000);
            writeFile(r + "/s1.txt", 10);
            writeFile(r + "/s2.txt", 2000);
            writeFile(r + "/zero.txt", 0);
            writeFile(r + "/sub1/keep.bin", 2000000);
            writeFile(r + "/sub1/medium.bin", 1500000);
            writeFile(r + "/sub1/note.txt", 300);
            writeFile(r + "/sub2/huge.bin", 5000000);
            writeFile(r + "/smallA/a.txt", 100);
            writeFile(r + "/smallA/b.txt", 3000);
            writeFile(r + "/smallB/inner/c.txt", 500);
            writeFile(r + "/smallB/d.txt", 7000);
        };

        // ---- listFolderLive: nội dung thật + khớp với bộ quét ----
        {
            QTemporaryDir tmp;
            CHECK(tmp.isValid());
            const QString r = tmp.path() + "/lv";
            buildTree(r);
            std::atomic_bool noStop{false};
            const auto live = FolderTreeScanner::listFolderLive(r, noStop);
            CHECK(!live.stopped && !live.unreadable);
            CHECK(live.totalFiles == 4 && live.files.size() == 4);
            CHECK(live.totalFolders == 5 && live.folders.size() == 5);
            if (live.files.size() == 4)
            {
                CHECK(live.files[0].name == "big1.bin" && live.files[0].logicalBytes == 3000000); // giảm dần theo dung lượng
                for (size_t i = 1; i < live.files.size(); ++i)
                    CHECK(live.files[i - 1].bytes >= live.files[i].bytes);
            }
            QMap<QString, FolderLiveFolder> byName;
            for (const auto& d : live.folders)
                byName[d.name] = d;
            CHECK(byName.contains("sub1") && byName["sub1"].fileCount == 3 && byName["sub1"].folderCount == 0);
            CHECK(byName.contains("smallB") && byName["smallB"].fileCount == 2 && byName["smallB"].folderCount == 1); // cả cây con
            CHECK(byName.contains("emptyDir") && byName["emptyDir"].fileCount == 0 && byName["emptyDir"].bytes == 0);
            for (size_t i = 1; i < live.folders.size(); ++i)
                CHECK(live.folders[i - 1].bytes >= live.folders[i].bytes);

            // Cộng lại phải đúng bằng số liệu của lượt quét (cùng quy tắc tính).
            const auto tree = scanTree(r);
            CHECK(tree && tree->root);
            if (tree && tree->root)
            {
                qint64 fb = 0, fl = 0, db = 0, dl = 0, dfiles = 0, dfolders = 0;
                for (const auto& f : live.files) { fb += f.bytes; fl += f.logicalBytes; }
                for (const auto& d : live.folders) { db += d.bytes; dl += d.logicalBytes; dfiles += d.fileCount; dfolders += 1 + d.folderCount; }
                const FolderNode* root = tree->root.get();
                CHECK(fb == root->ownBytes && fl == root->ownLogicalBytes);
                CHECK(fb + db == root->bytes && fl + dl == root->logicalBytes);
                CHECK(static_cast<qint64>(live.files.size()) + dfiles == root->fileCount);
                CHECK(dfolders == root->folderCount);
            }

            // Giới hạn số mục: giữ các mục LỚN NHẤT, total vẫn là số thật.
            const auto capped = FolderTreeScanner::listFolderLive(r, noStop, 2);
            CHECK(capped.files.size() == 2 && capped.totalFiles == 4 && capped.folders.size() == 2 && capped.totalFolders == 5);
            if (capped.files.size() == 2)
                CHECK(capped.files[0].name == "big1.bin");
            if (capped.folders.size() == 2)
                CHECK(capped.folders[0].bytes >= capped.folders[1].bytes);

            // Thư mục không tồn tại / đã dừng.
            const auto missing = FolderTreeScanner::listFolderLive(r + "/khong_co", noStop);
            CHECK(missing.unreadable && missing.files.empty() && missing.folders.empty());
            std::atomic_bool stopNow{true};
            CHECK(FolderTreeScanner::listFolderLive(r, stopNow).stopped);

            // Junction KHÔNG được đi vào (cùng quy tắc với bộ quét): thư mục đích không hiện và không cộng dung lượng.
            QDir().mkpath(tmp.path() + "/outside");
            writeFile(tmp.path() + "/outside/precious.bin", 9000000);
            if (makeJunction(r + "/jlink", tmp.path() + "/outside"))
            {
                const auto withLink = FolderTreeScanner::listFolderLive(r, noStop);
                bool seen = false;
                for (const auto& d : withLink.folders)
                    seen = seen || d.name == "jlink";
                CHECK(!seen && withLink.totalFolders == 5);
            }
            else
                std::printf("LUU Y: khong tao duoc junction - bo qua kiem tra junction cua listFolderLive\n");
        }

        // ---- FolderTreeEdit: sửa cây sau khi xóa THẬT phải cho đúng số liệu của một lượt quét lại ----
        {
            using Removal = FolderTreeEdit::Removal;
            using Target = FolderTreeEdit::Target;
            std::atomic_bool noStop{false};

            // So sánh hai cây theo tên (tổng + phần gộp + tệp lớn). Trả về số điểm khác nhau.
            std::function<int(const FolderNode&, const FolderNode&, const QString&)> diff = [&](const FolderNode& a, const FolderNode& b, const QString& at) {
                int d = 0;
                auto cmp = [&](const char* what, qint64 x, qint64 y) {
                    if (x != y)
                    {
                        ++d;
                        std::printf("  khac o %s: %s sua=%lld quet-lai=%lld\n", qPrintable(at), what, static_cast<long long>(x), static_cast<long long>(y));
                    }
                };
                cmp("bytes", a.bytes, b.bytes);
                cmp("logicalBytes", a.logicalBytes, b.logicalBytes);
                cmp("fileCount", a.fileCount, b.fileCount);
                cmp("folderCount", a.folderCount, b.folderCount);
                cmp("ownBytes", a.ownBytes, b.ownBytes);
                cmp("ownLogicalBytes", a.ownLogicalBytes, b.ownLogicalBytes);
                cmp("ownFileCount", a.ownFileCount, b.ownFileCount);
                cmp("prunedFolderCount", a.prunedFolderCount, b.prunedFolderCount);
                cmp("prunedBytes", a.prunedBytes, b.prunedBytes);
                cmp("bigFiles", static_cast<qint64>(a.bigFiles.size()), static_cast<qint64>(b.bigFiles.size()));
                cmp("children", static_cast<qint64>(a.children.size()), static_cast<qint64>(b.children.size()));
                if (a.children.size() == b.children.size())
                    for (size_t i = 0; i < a.children.size(); ++i)
                    {
                        if (a.children[i]->name != b.children[i]->name)
                        {
                            ++d;
                            std::printf("  khac thu tu/ten con o %s: %s vs %s\n", qPrintable(at), qPrintable(a.children[i]->name), qPrintable(b.children[i]->name));
                            continue;
                        }
                        d += diff(*a.children[i], *b.children[i], at + "/" + a.children[i]->name);
                    }
                return d;
            };
            const auto findChild = [](FolderNode* n, const QString& name) -> FolderNode* {
                for (const auto& c : n->children)
                    if (c->name == name)
                        return c.get();
                return nullptr;
            };

            struct Scenario
            {
                const char* label;
                std::function<std::vector<Removal>(FolderTree&, const QString&)> plan; // dựng Removal từ cây + đường dẫn gốc
                std::function<QStringList(const QString&)> paths;                      // đường dẫn sẽ xóa thật
            };
            const auto liveOf = [&](const QString& dir, const QString& name) {
                const auto l = FolderTreeScanner::listFolderLive(dir, noStop);
                for (const auto& d : l.folders)
                    if (d.name == name)
                        return d;
                return FolderLiveFolder{};
            };
            const auto liveFile = [&](const QString& dir, const QString& name) {
                const auto l = FolderTreeScanner::listFolderLive(dir, noStop);
                for (const auto& f : l.files)
                    if (f.name == name)
                        return f;
                return FolderLiveFile{};
            };
            const auto folderRemoval = [&](Target t, FolderNode* node, const QString& dir, const QString& name) {
                const FolderLiveFolder d = liveOf(dir, name);
                Removal rem;
                rem.target = t;
                rem.node = node;
                rem.bytes = d.bytes;
                rem.logicalBytes = d.logicalBytes;
                rem.files = d.fileCount;
                rem.folders = 1 + d.folderCount;
                return rem;
            };
            const auto fileRemoval = [&](Target t, FolderNode* node, const QString& dir, const QString& name) {
                const FolderLiveFile f = liveFile(dir, name);
                Removal rem;
                rem.target = t;
                rem.node = node;
                rem.bytes = f.bytes;
                rem.logicalBytes = f.logicalBytes;
                rem.files = 1;
                rem.folders = 0;
                return rem;
            };

            std::vector<Scenario> scenarios;
            scenarios.push_back({"thu muc duoc giu (sub2)",
                                 [&](FolderTree& t, const QString&) {
                                     Removal rem;
                                     rem.target = Target::KeptFolder;
                                     rem.node = findChild(t.root.get(), "sub2");
                                     return std::vector<Removal>{rem};
                                 },
                                 [](const QString& r) { return QStringList{r + "/sub2"}; }});
            scenarios.push_back({"tep lon trong thu muc duoc giu (sub1/medium.bin)",
                                 [&](FolderTree& t, const QString&) {
                                     Removal rem;
                                     rem.target = Target::BigFile;
                                     rem.node = findChild(t.root.get(), "sub1");
                                     rem.fileName = "medium.bin";
                                     return std::vector<Removal>{rem};
                                 },
                                 [](const QString& r) { return QStringList{r + "/sub1/medium.bin"}; }});
            scenarios.push_back({"tep lon o goc (big1.bin)",
                                 [&](FolderTree& t, const QString&) {
                                     Removal rem;
                                     rem.target = Target::BigFile;
                                     rem.node = t.root.get();
                                     rem.fileName = "big1.bin";
                                     return std::vector<Removal>{rem};
                                 },
                                 [](const QString& r) { return QStringList{r + "/big1.bin"}; }});
            scenarios.push_back({"tep nho (s2.txt)",
                                 [&](FolderTree& t, const QString& r) { return std::vector<Removal>{fileRemoval(Target::SmallFile, t.root.get(), r, "s2.txt")}; },
                                 [](const QString& r) { return QStringList{r + "/s2.txt"}; }});
            scenarios.push_back({"tep rong (zero.txt)",
                                 [&](FolderTree& t, const QString& r) { return std::vector<Removal>{fileRemoval(Target::SmallFile, t.root.get(), r, "zero.txt")}; },
                                 [](const QString& r) { return QStringList{r + "/zero.txt"}; }});
            scenarios.push_back({"thu muc nho da gop (smallA)",
                                 [&](FolderTree& t, const QString& r) { return std::vector<Removal>{folderRemoval(Target::PrunedFolder, t.root.get(), r, "smallA")}; },
                                 [](const QString& r) { return QStringList{r + "/smallA"}; }});
            scenarios.push_back({"thu muc rong da gop (emptyDir)",
                                 [&](FolderTree& t, const QString& r) { return std::vector<Removal>{folderRemoval(Target::PrunedFolder, t.root.get(), r, "emptyDir")}; },
                                 [](const QString& r) { return QStringList{r + "/emptyDir"}; }});
            scenarios.push_back({"tep ben trong thu muc nho (smallB/inner/c.txt)",
                                 [&](FolderTree& t, const QString& r) {
                                     return std::vector<Removal>{fileRemoval(Target::InsidePruned, t.root.get(), r + "/smallB/inner", "c.txt")};
                                 },
                                 [](const QString& r) { return QStringList{r + "/smallB/inner/c.txt"}; }});
            scenarios.push_back({"thu muc ben trong thu muc nho (smallB/inner)",
                                 [&](FolderTree& t, const QString& r) {
                                     return std::vector<Removal>{folderRemoval(Target::InsidePruned, t.root.get(), r + "/smallB", "inner")};
                                 },
                                 [](const QString& r) { return QStringList{r + "/smallB/inner"}; }});
            scenarios.push_back({"nhieu muc cung luc",
                                 [&](FolderTree& t, const QString& r) {
                                     Removal k;
                                     k.target = Target::KeptFolder;
                                     k.node = findChild(t.root.get(), "sub2");
                                     Removal b;
                                     b.target = Target::BigFile;
                                     b.node = findChild(t.root.get(), "sub1");
                                     b.fileName = "medium.bin";
                                     return std::vector<Removal>{k, b, fileRemoval(Target::SmallFile, t.root.get(), r, "s1.txt"),
                                                                 folderRemoval(Target::PrunedFolder, t.root.get(), r, "smallA"),
                                                                 fileRemoval(Target::InsidePruned, t.root.get(), r + "/smallB", "d.txt")};
                                 },
                                 [](const QString& r) {
                                     return QStringList{r + "/sub2", r + "/sub1/medium.bin", r + "/s1.txt", r + "/smallA", r + "/smallB/d.txt"};
                                 }});

            for (const Scenario& sc : scenarios)
            {
                QTemporaryDir tmp;
                CHECK(tmp.isValid());
                const QString r = tmp.path() + "/ed";
                buildTree(r);
                auto tree = scanTree(r);
                CHECK(tree && tree->root);
                if (!tree || !tree->root)
                    continue;
                const auto removals = sc.plan(*tree, r); // đọc số liệu TRƯỚC khi xóa
                const qint64 filesBefore = tree->stats.files, bytesBefore = tree->stats.bytes, foldersBefore = tree->stats.folders;

                QString err;
                CHECK(RecycleBinOps::permanentlyDelete(sc.paths(r), &err));
                int applied = 0;
                for (const Removal& rem : removals)
                    applied += FolderTreeEdit::apply(*tree, rem) ? 1 : 0;
                CHECK(applied == static_cast<int>(removals.size()));
                CHECK(tree->stats.files < filesBefore || tree->stats.bytes < bytesBefore || tree->stats.folders < foldersBefore);

                const auto fresh = scanTree(r);
                CHECK(fresh && fresh->root);
                if (!fresh || !fresh->root)
                    continue;
                const int d = diff(*tree->root, *fresh->root, "(goc)");
                if (d != 0)
                    std::printf("  kich ban \"%s\": %d diem khac\n", sc.label, d);
                CHECK(d == 0);
                CHECK(tree->stats.files == fresh->stats.files && tree->stats.folders == fresh->stats.folders);
                CHECK(tree->stats.bytes == fresh->stats.bytes && tree->stats.logicalBytes == fresh->stats.logicalBytes);
            }

            // Dữ liệu không khớp -> false và KHÔNG sửa gì: tệp lớn không có, gốc không bị gỡ, nút lạ, dòng gộp rỗng.
            {
                QTemporaryDir tmp;
                const QString r = tmp.path() + "/bad";
                buildTree(r);
                auto tree = scanTree(r);
                CHECK(tree && tree->root);
                if (tree && tree->root)
                {
                    const qint64 bytes0 = tree->root->bytes;
                    Removal noFile;
                    noFile.target = Target::BigFile;
                    noFile.node = tree->root.get();
                    noFile.fileName = "khong_co.bin";
                    CHECK(!FolderTreeEdit::apply(*tree, noFile));
                    Removal rootRemoval;
                    rootRemoval.target = Target::KeptFolder;
                    rootRemoval.node = tree->root.get();
                    CHECK(!FolderTreeEdit::apply(*tree, rootRemoval));
                    Removal foreign;
                    FolderNode stranger;
                    foreign.target = Target::KeptFolder;
                    foreign.node = &stranger;
                    CHECK(!FolderTreeEdit::apply(*tree, foreign));
                    Removal nullNode;
                    CHECK(!FolderTreeEdit::apply(*tree, nullNode));
                    FolderNode* sub2 = findChild(tree->root.get(), "sub2");
                    Removal smallInBig;
                    smallInBig.target = Target::SmallFile; // sub2 không có tệp "nhỏ" nào
                    smallInBig.node = sub2;
                    smallInBig.bytes = 4096;
                    smallInBig.logicalBytes = 10;
                    CHECK(sub2 && !FolderTreeEdit::apply(*tree, smallInBig));
                    Removal noPruned;
                    noPruned.target = Target::PrunedFolder;
                    noPruned.node = sub2;
                    CHECK(sub2 && !FolderTreeEdit::apply(*tree, noPruned));
                    CHECK(tree->root->bytes == bytes0); // không có gì bị sửa
                }
            }
        }

        // ---- TreeDeleteGuard ----
        {
            QTemporaryDir tmp;
            CHECK(tmp.isValid());
            const QString root = tmp.path() + "/scan";
            QDir().mkpath(root + "/x");
            const auto blocked = [&](const QString& p, bool dir = true) { return !TreeDeleteGuard::check(p, root, dir).blockReason.isEmpty(); };
            // Cho phép: mục bình thường trong thư mục tạm.
            CHECK(!blocked(root + "/x"));
            CHECK(!blocked(root + "/x/file.bin", false));
            CHECK(TreeDeleteGuard::check(root + "/x", root, true).warning.isEmpty());
            // Không cho: chính gốc đang xem, cha của gốc, rỗng, tương đối, dấu chấm cuối (Shell hiểu thành mục khác).
            CHECK(blocked(root) && blocked(tmp.path()) && blocked(QString()) && blocked("relative/path"));
            CHECK(blocked(root + "/x.") && blocked(root + "/x/*"));
            // Gốc ổ đĩa + thư mục Windows và mọi thứ trong đó + các mục đặc biệt ở gốc ổ.
            const QString winDir = FsSafety::windowsDirectory();
            const QString drive = winDir.left(3); // "C:/"
            CHECK(!winDir.isEmpty() && blocked(drive) && blocked(winDir) && blocked(winDir + "/Temp") && blocked(winDir + "/System32/drivers/etc/hosts", false));
            CHECK(blocked(drive + "System Volume Information") && blocked(drive + "$Recycle.Bin/S-1-5-21") && blocked(drive + "pagefile.sys", false) &&
                  blocked(drive + "hiberfil.sys", false) && blocked(drive + "Recovery") && blocked(drive + "EFI"));
            // Hồ sơ người dùng/Program Files: chính chúng bị chặn, nội dung bên trong thì được (Program Files kèm cảnh báo).
            const QString profile = QDir::fromNativeSeparators(qEnvironmentVariable("USERPROFILE"));
            if (!profile.isEmpty())
            {
                CHECK(blocked(profile));
                CHECK(!blocked(profile + "/Downloads/khong_co_thu_muc_nay_12345"));
            }
            const QString pf = QDir::fromNativeSeparators(qEnvironmentVariable("ProgramFiles"));
            if (!pf.isEmpty())
            {
                CHECK(blocked(pf));
                const auto v = TreeDeleteGuard::check(pf + "/UngDungGia", root, true);
                CHECK(v.blockReason.isEmpty() && !v.warning.isEmpty());
            }
            // Thư mục chứa chính ứng dụng và cha của nó.
            const QString appDir = QDir::fromNativeSeparators(QCoreApplication::applicationDirPath());
            CHECK(blocked(appDir) && blocked(appDir + "/OneForAll.exe", false) && blocked(QFileInfo(appDir).absolutePath()));
        }
    }

    // =====================================================================================
    // ProcessMonitor: danh sách tiến trình + RAM/CPU (tab "Tiến trình & RAM"). CHỈ ĐỌC; tiến trình phụ duy nhất là
    // ping.exe do chính test khởi chạy rồi tự kết thúc.
    // =====================================================================================
    {
        // ---- Thanh RAM: JSON + tên loại ----
        CHECK(ProcessMonitor::memoryTypeName(26) == "DDR4" && ProcessMonitor::memoryTypeName(34) == "DDR5");
        CHECK(ProcessMonitor::memoryTypeName(0).isEmpty() && ProcessMonitor::memoryTypeName(999).isEmpty());
        {
            QString err;
            const auto two = ProcessMonitor::internal::parseMemoryModulesJson(
                R"([{"Slot":"DIMM A","Capacity":8589934592,"Speed":3200,"Configured":2933,"Type":26,"Manufacturer":"Samsung ","Part":"M471A1K43"},)"
                R"({"Slot":"DIMM B","Capacity":8589934592,"Speed":3200,"Configured":0,"Type":26,"Manufacturer":"","Part":""}])", &err);
            CHECK(err.isEmpty() && two.size() == 2);
            if (two.size() == 2)
            {
                CHECK(two[0].slot == "DIMM A" && two[0].capacityBytes == 8589934592LL && two[0].speedMHz == 2933); // ưu tiên tốc độ đang chạy
                CHECK(two[0].type == "DDR4" && two[0].manufacturer == "Samsung" && two[0].partNumber == "M471A1K43");
                CHECK(two[1].speedMHz == 3200); // Configured = 0 -> rơi về Speed
            }
            // Một thanh RAM: ConvertTo-Json trả đối tượng đơn, không bọc mảng.
            const auto one = ProcessMonitor::internal::parseMemoryModulesJson(
                R"({"Slot":"ChannelA","Capacity":17179869184,"Speed":4800,"Configured":4800,"Type":34,"Manufacturer":"X","Part":"Y"})", &err);
            CHECK(one.size() == 1 && one[0].type == "DDR5" && one[0].capacityBytes == 17179869184LL);
            CHECK(ProcessMonitor::internal::parseMemoryModulesJson("[]", &err).isEmpty() && err.isEmpty());
            CHECK(ProcessMonitor::internal::parseMemoryModulesJson("", &err).isEmpty() && err.isEmpty());
            QString bad;
            CHECK(ProcessMonitor::internal::parseMemoryModulesJson("{khong phai json", &bad).isEmpty() && !bad.isEmpty());
            // Mục dung lượng 0 / không phải đối tượng bị bỏ qua.
            CHECK(ProcessMonitor::internal::parseMemoryModulesJson(R"([{"Slot":"A","Capacity":0},5,"x"])", &err).isEmpty());
        }
        // ---- describeMemoryModules: một dòng tóm tắt ----
        {
            const auto mod = [](qint64 gib, int mhz, const QString& type, const QString& maker) {
                MemoryModule m;
                m.slot = "S";
                m.capacityBytes = gib * 1024 * 1024 * 1024;
                m.speedMHz = mhz;
                m.type = type;
                m.manufacturer = maker;
                return m;
            };
            CHECK(ProcessMonitor::describeMemoryModules({}).isEmpty());
            CHECK(ProcessMonitor::describeMemoryModules({mod(8, 2933, "DDR4", "Samsung"), mod(8, 2933, "DDR4", "samsung")}) ==
                  QString::fromUtf8("2 thanh RAM: 8 GB + 8 GB · DDR4 2933 MHz · Samsung (tổng 16 GB)"));
            CHECK(ProcessMonitor::describeMemoryModules({mod(16, 4800, "DDR5", "")}) == QString::fromUtf8("1 thanh RAM: 16 GB · DDR5 4800 MHz"));
            // Khác dung lượng/tốc độ/loại: liệt kê giảm dần, tốc độ/loại cách nhau bằng "/".
            CHECK(ProcessMonitor::describeMemoryModules({mod(4, 2133, "DDR4", ""), mod(8, 2400, "DDR4", "")}) ==
                  QString::fromUtf8("2 thanh RAM: 8 GB + 4 GB · DDR4 · 2400/2133 MHz (tổng 12 GB)") ||
                  ProcessMonitor::describeMemoryModules({mod(4, 2133, "DDR4", ""), mod(8, 2400, "DDR4", "")}) ==
                  QString::fromUtf8("2 thanh RAM: 8 GB + 4 GB · DDR4 · 2133/2400 MHz (tổng 12 GB)"));
            // Không rõ loại/tốc độ: chỉ dung lượng.
            CHECK(ProcessMonitor::describeMemoryModules({mod(8, 0, "", "")}) == QString::fromUtf8("1 thanh RAM: 8 GB"));
        }
        {
            QString err;
            const auto real = ProcessMonitor::memoryModules(&err); // đọc THẬT (chỉ đọc); máy ảo có thể rỗng
            std::printf("Win32_PhysicalMemory that: %d thanh RAM%s%s\n", static_cast<int>(real.size()), err.isEmpty() ? "" : " (loi: ", err.isEmpty() ? "" : qPrintable(err + ")"));
            for (const auto& m : real)
                std::printf("  - %s %lld MB %s %d MHz\n", qPrintable(m.slot), m.capacityBytes / (1024 * 1024), qPrintable(m.type), m.speedMHz);
            for (const auto& m : real)
                CHECK(m.capacityBytes > 0);
        }

        // ---- ProcessSampler: đối chiếu với API gốc của Windows trên CHÍNH tiến trình này ----
        const quint32 selfPid = GetCurrentProcessId();
        const auto findPid = [](const SystemSnapshot& s, quint32 pid) -> const ProcessInfo* {
            for (const ProcessInfo& p : s.processes)
                if (p.pid == pid)
                    return &p;
            return nullptr;
        };

        // Đốt CPU một luồng + ghi 30 MB ra đĩa trong khoảng giữa hai mẫu để thấy % CPU và tốc độ I/O của chính mình.
        QTemporaryDir ioTmp;
        ProcessSampler sampler;
        SystemSnapshot s1 = sampler.sample();
        std::atomic_bool spin{true};
        std::thread burner([&]() {
            volatile quint64 x = 0;
            while (spin.load())
                x = x + 1;
        });
        writeFile(ioTmp.path() + "/io.bin", 30 * 1024 * 1024);
        QThread::msleep(700);
        const SystemSnapshot s2 = sampler.sample();
        spin = false;
        burner.join();

        CHECK(s1.nativeApi && s2.nativeApi);
        CHECK(s1.processes.size() > 20 && s2.processes.size() > 20);
        CHECK(s2.logicalProcessors >= 1);
        const ProcessInfo* me = findPid(s2, selfPid);
        CHECK(me != nullptr);
        if (me)
        {
            const QString exeName = QFileInfo(QCoreApplication::applicationFilePath()).fileName();
            CHECK(me->name.compare(exeName, Qt::CaseInsensitive) == 0);
            CHECK(QDir::fromNativeSeparators(me->path).compare(QDir::fromNativeSeparators(QCoreApplication::applicationFilePath()), Qt::CaseInsensitive) == 0);
            const QString userName = qEnvironmentVariable("USERNAME");
            CHECK(!me->user.isEmpty() && me->user.contains(userName, Qt::CaseInsensitive));
            CHECK(me->startTime.isValid() && me->startTime <= QDateTime::currentDateTime() && me->startTime > QDateTime::currentDateTime().addDays(-30));

            PROCESS_MEMORY_COUNTERS_EX pmc;
            pmc.cb = sizeof(pmc);
            CHECK(GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc)));
            // ("near" là macro rỗng của windows.h nên không dùng làm tên.)
            const auto closeTo = [](qint64 a, qint64 b, double rel, qint64 slack) { return qAbs(a - b) <= qMax<qint64>(slack, static_cast<qint64>(rel * static_cast<double>(qMax(a, b)))); };
            CHECK(closeTo(me->workingSetBytes, static_cast<qint64>(pmc.WorkingSetSize), 0.25, 8 * 1024 * 1024));
            CHECK(closeTo(me->privateBytes, static_cast<qint64>(pmc.PrivateUsage), 0.25, 8 * 1024 * 1024));
            CHECK(me->privateWorkingSetBytes > 0 && me->privateWorkingSetBytes <= me->workingSetBytes + 4 * 1024 * 1024);
            CHECK(me->peakWorkingSetBytes >= me->workingSetBytes / 2);
            DWORD handles = 0;
            CHECK(GetProcessHandleCount(GetCurrentProcess(), &handles));
            CHECK(qAbs(static_cast<qint64>(me->handles) - static_cast<qint64>(handles)) <= 100);

            // Số luồng + PID cha so với Toolhelp (nguồn độc lập).
            quint32 toolhelpThreads = 0, toolhelpParent = 0;
            const HANDLE ts = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD | TH32CS_SNAPPROCESS, 0);
            if (ts != INVALID_HANDLE_VALUE)
            {
                THREADENTRY32 te;
                te.dwSize = sizeof(te);
                if (Thread32First(ts, &te))
                    do { if (te.th32OwnerProcessID == selfPid) ++toolhelpThreads; } while (Thread32Next(ts, &te));
                PROCESSENTRY32W pe;
                pe.dwSize = sizeof(pe);
                if (Process32FirstW(ts, &pe))
                    do { if (pe.th32ProcessID == selfPid) toolhelpParent = pe.th32ParentProcessID; } while (Process32NextW(ts, &pe));
                CloseHandle(ts);
            }
            CHECK(toolhelpThreads > 0 && qAbs(static_cast<int>(me->threads) - static_cast<int>(toolhelpThreads)) <= 8);
            CHECK(toolhelpParent != 0 && me->parentPid == toolhelpParent);

            // CPU: một luồng đốt liên tục ~0,7 giây => ít nhất ~40% của (100 / số lõi) % tổng CPU.
            const double oneCore = 100.0 / s2.logicalProcessors;
            CHECK(me->cpuPercent >= 0.4 * oneCore && me->cpuPercent <= 100.0);
            CHECK(s2.cpuPercent >= 0.4 * oneCore && s2.cpuPercent <= 100.0);
            // I/O: ghi 30 MB trong ~0,7 giây => tốc độ phải thấy rõ (đặt ngưỡng thấp: 5 MB/s).
            CHECK(me->ioBytesPerSec > 5 * 1024 * 1024);
            CHECK(me->ioWriteBytes >= 30LL * 1024 * 1024);
            // Mẫu ĐẦU TIÊN chưa có mốc so sánh -> % CPU và I/O bằng 0.
            const ProcessInfo* me1 = findPid(s1, selfPid);
            CHECK(me1 && me1->cpuPercent == 0.0 && me1->ioBytesPerSec == 0 && s1.cpuPercent == 0.0);
        }

        // RAM toàn máy so với GlobalMemoryStatusEx / GetPerformanceInfo.
        MEMORYSTATUSEX ms;
        ms.dwLength = sizeof(ms);
        CHECK(GlobalMemoryStatusEx(&ms));
        CHECK(s2.memory.totalPhysical == static_cast<qint64>(ms.ullTotalPhys));
        CHECK(s2.memory.availablePhysical > 0 && s2.memory.availablePhysical < s2.memory.totalPhysical);
        CHECK(qAbs(s2.memory.availablePhysical - static_cast<qint64>(ms.ullAvailPhys)) < s2.memory.totalPhysical / 5);
        CHECK(s2.memory.usedPercent() > 0.0 && s2.memory.usedPercent() < 100.0);
        CHECK(s2.memory.commitUsed > 0 && s2.memory.commitLimit >= s2.memory.commitUsed && s2.memory.commitPeak >= s2.memory.commitUsed);
        CHECK(s2.memory.kernelNonpaged > 0 && s2.memory.kernelPaged > 0);
        CHECK(s2.uptimeMs > 0 && s2.threadCount > s2.processCount && s2.handleCount > 1000);
        CHECK(qAbs(static_cast<int>(s2.processCount) - static_cast<int>(s2.processes.size())) <= 15);
        // Tiến trình nhân luôn có: System Idle Process (PID 0) và System (PID 4).
        const ProcessInfo* idle = findPid(s2, 0);
        const ProcessInfo* sys = findPid(s2, 4);
        CHECK(idle && idle->name == "System Idle Process" && sys && sys->name == "System");
        CHECK(sys && sys->workingSetBytes > 0 && sys->threads > 10); // dữ liệu cả tiến trình được bảo vệ (không cần OpenProcess)
        CHECK(idle && idle->cpuPercent > 1.0); // CPU rảnh hiện ở "tiến trình" Idle, như Task Manager
        // Mọi PID duy nhất, tên không rỗng.
        {
            QSet<quint32> seen;
            bool unique = true, named = true;
            for (const ProcessInfo& p : s2.processes)
            {
                unique = unique && !seen.contains(p.pid);
                seen.insert(p.pid);
                named = named && !p.name.isEmpty();
            }
            CHECK(unique && named);
        }

        // Tiến trình CON do test khởi chạy: phải xuất hiện với PID cha = PID của test; kill xong thì biến mất.
        {
            QProcess child;
            child.start(AppPaths::systemExecutable("ping.exe"), {"-n", "30", "127.0.0.1"});
            CHECK(child.waitForStarted(5000));
            const quint32 childPid = static_cast<quint32>(child.processId());
            const SystemSnapshot s3 = sampler.sample();
            const ProcessInfo* c = findPid(s3, childPid);
            CHECK(c != nullptr);
            if (c)
            {
                CHECK(c->parentPid == selfPid && c->name.compare("ping.exe", Qt::CaseInsensitive) == 0);
                CHECK(c->path.endsWith("ping.exe", Qt::CaseInsensitive));
                CHECK(me && c->sessionId == me->sessionId);
                CHECK(c->workingSetBytes > 0 && c->threads >= 1);
            }
            child.kill();
            child.waitForFinished(5000);
            QThread::msleep(100);
            CHECK(findPid(sampler.sample(), childPid) == nullptr);
        }

        // Phương án dự phòng (Toolhelp + OpenProcess): cùng tập tiến trình, cùng số liệu của chính mình.
        {
            ProcessSampler fallback;
            fallback.setForceFallbackForTest(true);
            const SystemSnapshot f = fallback.sample();
            CHECK(!f.nativeApi && f.processes.size() > 20);
            const ProcessInfo* fme = findPid(f, selfPid);
            CHECK(fme != nullptr);
            if (fme && me)
            {
                CHECK(fme->name.compare(me->name, Qt::CaseInsensitive) == 0 && fme->parentPid == me->parentPid);
                CHECK(qAbs(fme->workingSetBytes - me->workingSetBytes) < 50LL * 1024 * 1024);
                CHECK(qAbs(static_cast<int>(fme->threads) - static_cast<int>(me->threads)) <= 8);
            }
            QSet<quint32> nativePids, fallbackPids;
            for (const ProcessInfo& p : s2.processes)
                nativePids.insert(p.pid);
            for (const ProcessInfo& p : f.processes)
                fallbackPids.insert(p.pid);
            CHECK(nativePids.subtract(fallbackPids).size() <= 15 && fallbackPids.size() > 20);
        }

        // reset(): quên mẫu trước.
        sampler.reset();
        const SystemSnapshot afterReset = sampler.sample();
        CHECK(afterReset.cpuPercent == 0.0);
        {
            bool allZero = true;
            for (const ProcessInfo& p : afterReset.processes)
                allZero = allZero && p.cpuPercent == 0.0 && p.ioBytesPerSec == 0;
            CHECK(allZero);
        }
    }

    // ---- ProcessSamplerThread: chỉ lấy mẫu khi được bật, ngủ khi tắt ----
    {
        ProcessSamplerThread worker;
        int received = 0;
        bool sane = true;
        QObject::connect(&worker, &ProcessSamplerThread::sampled, [&](std::shared_ptr<SystemSnapshot> s) {
            ++received;
            sane = sane && s && s->processes.size() > 20 && s->memory.totalPhysical > 0;
        });
        worker.setIntervalMs(250);
        worker.start(); // chưa bật -> không lấy mẫu
        QThread::msleep(600);
        QCoreApplication::processEvents();
        CHECK(received == 0 && worker.sampleCount() == 0 && !worker.isActive());
        worker.setActive(true);
        CHECK(waitUntil([&]() { return received >= 3; }, 8000));
        CHECK(worker.isActive() && sane);
        worker.setActive(false);
        QThread::msleep(400); // chờ mẫu đang dở (nếu có) xong
        QCoreApplication::processEvents();
        const int frozen = worker.sampleCount();
        QThread::msleep(900);
        QCoreApplication::processEvents();
        CHECK(worker.sampleCount() == frozen); // tắt rồi thì không lấy thêm
        // Bật lại: tiếp tục (mẫu đầu tiên sau khi bật lại đã có % CPU nhờ mẫu "khởi động").
        worker.setActive(true);
        CHECK(waitUntil([&]() { return worker.sampleCount() > frozen; }, 8000));
        worker.requestStop();
        CHECK(worker.wait(5000));
        CHECK(!worker.isRunning());
    }

    // =====================================================================================
    // v1.32.0 - nâng cấp dọn dẹp theo hạng mục (tham khảo roomy). Mọi thứ chỉ đụng QTemporaryDir
    // của test - KHÔNG làm trống Thùng rác thật, KHÔNG tắt ngủ đông thật (quy tắc 5).
    // =====================================================================================
    auto setTimesDaysAgo = [](const QString& path, int days) -> bool {
        const HANDLE h = CreateFileW(reinterpret_cast<const wchar_t*>(QDir::toNativeSeparators(path).utf16()),
                                     FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                     OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        if (h == INVALID_HANDLE_VALUE)
            return false;
        const qint64 t = FsSafety::nowFileTime() - static_cast<qint64>(days) * 24LL * 3600LL * 10000000LL;
        FILETIME ft;
        ft.dwLowDateTime = static_cast<DWORD>(t & 0xFFFFFFFF);
        ft.dwHighDateTime = static_cast<DWORD>(t >> 32);
        const BOOL ok = SetFileTime(h, &ft, &ft, &ft);
        CloseHandle(h);
        return ok != 0;
    };

    // ---- CategoryRegistry v1.32.0: mọi hồ sơ Chromium, đường dẫn mới, ứng dụng, shader, lập trình ----
    {
        QTemporaryDir tmp;
        CHECK(tmp.isValid());
        const QString t = tmp.path();
        auto mk = [&](const QString& rel) { QDir(t).mkpath(rel); };
        auto touch = [&](const QString& rel) { writeFile(t + "/" + rel, 10); };

        // Chrome: hồ sơ "Profile 2" + "Default" + thư mục có Preferences ("Custom") + thư mục KHÔNG phải hồ sơ.
        const QString ud = "Local/Google/Chrome/User Data";
        mk(ud + "/Profile 2/Cache/Cache_Data");
        mk(ud + "/Profile 2/Code Cache/js");
        mk(ud + "/Default/GPUCache");
        mk(ud + "/GrShaderCache");
        mk(ud + "/Custom/Cache");
        touch(ud + "/Custom/Preferences");
        mk(ud + "/Some Other/Cache"); // không có Preferences, không đúng tên hồ sơ -> KHÔNG lấy
        mk(ud + "/Profile 2/IndexedDB"); // dữ liệu trang web - KHÔNG phải cache
        // Firefox: cache đĩa ở LOCAL (bản cũ chỉ tìm ở Roaming - bỏ sót)
        mk("Local/Mozilla/Firefox/Profiles/p1.default-release/cache2/entries");
        // Delivery Optimization ở hồ sơ dịch vụ NetworkService (đường dẫn thật trên Windows 10/11)
        mk("Windows/ServiceProfiles/NetworkService/AppData/Local/Microsoft/Windows/DeliveryOptimization/Cache");
        // MEMORY.DMP là một TỆP
        mk("Windows");
        writeFile(t + "/Windows/MEMORY.DMP", 1234);
        // VS Code
        mk("Roaming/Code/CachedData/abc");
        mk("Roaming/Code/CachedExtensionVSIXs");
        mk("Roaming/Code/User"); // cài đặt người dùng - KHÔNG lấy
        // Ứng dụng Electron khác (Notion) + thư mục có tên Cache nhưng không phải Chromium
        mk("Roaming/Notion/Cache/Cache_Data");
        mk("Roaming/Notion/Code Cache");
        mk("Roaming/Notion/IndexedDB");
        touch("Roaming/Notion/Local State");
        mk("Roaming/RandomApp/Cache");
        mk("Roaming/discord/Cache/Cache_Data");
        touch("Roaming/discord/Local State");
        // Ứng dụng WebView2: "<Ứng dụng>/EBWebView" có Local State + hồ sơ Default/Cache
        mk("Local/SomeTool/EBWebView/Default/Cache/Cache_Data");
        mk("Local/SomeTool/EBWebView/GrShaderCache");
        touch("Local/SomeTool/EBWebView/Local State");
        // WER toàn máy (ProgramData) tách hạng mục riêng cần quyền Quản trị
        mk("ProgramData/Microsoft/Windows/WER/ReportArchive");
        mk("Local/Microsoft/Windows/WER/ReportQueue");
        // Trình khởi chạy game nhúng Chromium
        mk("Local/Battle.net/BrowserCaches/abc/Cache/Cache_Data");
        mk("Local/Battle.net/BrowserCaches/abc/GPUCache");
        mk("Local/Battle.net/Logs/Cache"); // không có bố cục Chromium -> KHÔNG lấy
        // Spotify: Data (cache nghe trực tuyến) có, Storage (nhạc tải về) KHÔNG
        mk("Local/Spotify/Data");
        mk("Local/Spotify/Storage");
        // Shader + Steam (2 thư viện)
        mk("Local/D3DSCache");
        mk("Local/NVIDIA/DXCache");
        mk("Steam/steamapps/shadercache/123");
        mk("Lib2/steamapps/shadercache/456");
        {
            QFile vdf(t + "/Steam/steamapps/libraryfolders.vdf");
            CHECK(vdf.open(QIODevice::WriteOnly));
            vdf.write(QString("\"libraryfolders\"\n{\n\t\"0\"\n\t{\n\t\t\"path\"\t\t\"%1\"\n\t}\n\t\"1\"\n\t{\n\t\t\"path\"\t\t\"%2\"\n\t}\n}\n")
                          .arg(QDir::toNativeSeparators(t + "/Steam").replace("\\", "\\\\"),
                               QDir::toNativeSeparators(t + "/Lib2").replace("\\", "\\\\"))
                          .toUtf8());
        }
        // Lập trình
        mk("Local/npm-cache/_cacache");
        mk("Local/pip/Cache");
        mk("Home/.gradle/caches");
        mk("Downloads");

        CleanupEnvironment env;
        env.tempDir = t + "/Temp";
        env.windowsDir = t + "/Windows";
        env.localAppData = t + "/Local";
        env.roamingAppData = t + "/Roaming";
        env.userProfile = t + "/Home";
        env.programData = t + "/ProgramData";
        env.steamDir = t + "/Steam";
        env.downloadsDir = t + "/Downloads";
        const QList<CleanupCategory> cats = CategoryRegistry::buildCategories(env);
        auto find = [&](CleanupCategoryId id) -> const CleanupCategory* {
            for (const auto& c : cats)
                if (c.id == id)
                    return &c;
            return nullptr;
        };
        auto has = [](const CleanupCategory* c, const QString& path) {
            return c && c->rootPaths.contains(path, Qt::CaseInsensitive);
        };

        const CleanupCategory* chrome = find(CleanupCategoryId::BrowserCacheChrome);
        CHECK(has(chrome, t + "/" + ud + "/Profile 2/Cache"));
        CHECK(has(chrome, t + "/" + ud + "/Profile 2/Code Cache"));
        CHECK(has(chrome, t + "/" + ud + "/Default/GPUCache"));
        CHECK(has(chrome, t + "/" + ud + "/GrShaderCache"));
        CHECK(has(chrome, t + "/" + ud + "/Custom/Cache"));
        CHECK(!has(chrome, t + "/" + ud + "/Some Other/Cache"));
        CHECK(!has(chrome, t + "/" + ud + "/Profile 2/IndexedDB"));
        CHECK(chrome && chrome->rootPaths.size() == 5);
        CHECK(chrome && chrome->regenerable && chrome->processNames.contains("chrome.exe"));
        CHECK(chrome && chrome->group == "Trình duyệt");

        const CleanupCategory* ff = find(CleanupCategoryId::BrowserCacheFirefox);
        CHECK(has(ff, t + "/Local/Mozilla/Firefox/Profiles/p1.default-release/cache2"));

        const CleanupCategory* dopt = find(CleanupCategoryId::DeliveryOptimization);
        CHECK(dopt && dopt->rootPaths.size() == 1 && dopt->needsAdmin && dopt->minAgeSeconds >= 3600);

        const CleanupCategory* dumps = find(CleanupCategoryId::MemoryDumps);
        CHECK(has(dumps, t + "/Windows/MEMORY.DMP"));

        const CleanupCategory* code = find(CleanupCategoryId::AppCacheVsCode);
        CHECK(has(code, t + "/Roaming/Code/CachedData"));
        CHECK(has(code, t + "/Roaming/Code/CachedExtensionVSIXs"));
        CHECK(!has(code, t + "/Roaming/Code/User"));

        const CleanupCategory* other = find(CleanupCategoryId::AppCacheOtherChromium);
        CHECK(has(other, t + "/Roaming/Notion/Cache"));
        CHECK(has(other, t + "/Roaming/Notion/Code Cache"));
        CHECK(!has(other, t + "/Roaming/Notion/IndexedDB"));
        CHECK(!has(other, t + "/Roaming/RandomApp/Cache")); // không có Local State/Preferences
        CHECK(!has(other, t + "/Roaming/discord/Cache"));   // Discord có hạng mục riêng
        CHECK(other && other->note.contains("Notion"));
        CHECK(has(other, t + "/Local/SomeTool/EBWebView/Default/Cache"));
        CHECK(has(other, t + "/Local/SomeTool/EBWebView/GrShaderCache"));
        CHECK(other && other->note.contains("SomeTool") && !other->note.contains("EBWebView"));
        const CleanupCategory* werUser = find(CleanupCategoryId::WindowsErrorReports);
        const CleanupCategory* werSys = find(CleanupCategoryId::SystemErrorReports);
        CHECK(werUser && werUser->rootPaths == QStringList{t + "/Local/Microsoft/Windows/WER/ReportQueue"} && !werUser->needsAdmin);
        CHECK(werSys && werSys->rootPaths == QStringList{t + "/ProgramData/Microsoft/Windows/WER/ReportArchive"} &&
              werSys->needsAdmin);
        const CleanupCategory* discord = find(CleanupCategoryId::AppCacheDiscord);
        CHECK(has(discord, t + "/Roaming/discord/Cache"));

        const CleanupCategory* launchers = find(CleanupCategoryId::AppCacheGameLaunchers);
        CHECK(has(launchers, t + "/Local/Battle.net/BrowserCaches/abc/Cache"));
        CHECK(has(launchers, t + "/Local/Battle.net/BrowserCaches/abc/GPUCache"));
        CHECK(!has(launchers, t + "/Local/Battle.net/Logs/Cache"));

        const CleanupCategory* spotify = find(CleanupCategoryId::AppCacheSpotify);
        CHECK(has(spotify, t + "/Local/Spotify/Data"));
        CHECK(!has(spotify, t + "/Local/Spotify/Storage"));

        const CleanupCategory* dx = find(CleanupCategoryId::ShaderCacheDirectX);
        CHECK(dx && dx->rootPaths.size() == 1 && dx->risk == CleanupRisk::Caution); // không tick sẵn
        const CleanupCategory* gpu = find(CleanupCategoryId::ShaderCacheGpuVendor);
        CHECK(has(gpu, t + "/Local/NVIDIA/DXCache"));
        const CleanupCategory* steamShader = find(CleanupCategoryId::ShaderCacheSteamGames);
        CHECK(has(steamShader, t + "/Steam/steamapps/shadercache"));
        CHECK(has(steamShader, t + "/Lib2/steamapps/shadercache"));

        CHECK(has(find(CleanupCategoryId::DevCacheNode), t + "/Local/npm-cache/_cacache"));
        CHECK(has(find(CleanupCategoryId::DevCachePython), t + "/Local/pip/Cache"));
        const CleanupCategory* gradle = find(CleanupCategoryId::DevCacheGradle);
        CHECK(has(gradle, t + "/Home/.gradle/caches") && gradle->risk == CleanupRisk::Caution);

        // Hạng mục "xem kỹ": dữ liệu của người dùng - không tự tạo lại, hiện từng mục, mặc định Thùng rác.
        const CleanupCategory* inst = find(CleanupCategoryId::OldInstallers);
        CHECK(inst && inst->kind == CleanupKind::OldInstallers && inst->showItems && !inst->regenerable);
        CHECK(inst && inst->searchRoots == QStringList{t + "/Downloads"} && inst->rootPaths.isEmpty());
        CHECK(inst && CategoryRegistry::isAvailable(*inst));
        // Môi trường giả: KHÔNG truy vấn Thùng rác/registry/ngủ đông thật
        const CleanupCategory* bin = find(CleanupCategoryId::RecycleBin);
        CHECK(bin && !CategoryRegistry::isAvailable(*bin));
        const CleanupCategory* left = find(CleanupCategoryId::AppDataLeftovers);
        CHECK(left && !CategoryRegistry::isAvailable(*left) && left->risk == CleanupRisk::High);
        const CleanupCategory* hib = find(CleanupCategoryId::Hibernation);
        CHECK(hib && !CategoryRegistry::isAvailable(*hib) && hib->risk == CleanupRisk::High && !hib->needsAdmin);
        const CleanupCategory* wo = find(CleanupCategoryId::WindowsOld);
        CHECK(wo && !wo->regenerable);

        // Mọi hạng mục có nhóm hợp lệ + khóa định danh riêng, không trùng.
        QSet<QString> keys;
        for (const CleanupCategory& c : cats)
        {
            CHECK(CategoryRegistry::groupOrder().contains(c.group));
            const QString key = CategoryRegistry::categoryIdKey(c.id);
            CHECK(key != "Unknown" && !keys.contains(key));
            keys.insert(key);
        }
        CHECK(keys.size() == cats.size());

        // CleanupScanner trên các hạng mục thật vừa dựng: mục ghi đúng thư mục gốc (giới hạn tin cậy khi xóa);
        // tệp gốc (MEMORY.DMP) là chính một mục.
        writeFile(t + "/" + ud + "/Profile 2/Cache/Cache_Data/data_1", 5000);
        QList<CleanupCategory> toScan;
        for (const CleanupCategory& c : cats)
            if (c.id == CleanupCategoryId::BrowserCacheChrome || c.id == CleanupCategoryId::MemoryDumps)
                toScan << c;
        CleanupScanner scanner;
        scanner.setCategories(toScan);
        QList<CleanupItem> items;
        bool done = false;
        QObject::connect(&scanner, &CleanupScanner::itemFound, [&](CleanupItem i) { items.push_back(i); });
        QObject::connect(&scanner, &CleanupScanner::scanFinished, [&](qint64, int) { done = true; });
        scanner.startScan();
        CHECK(waitUntil([&] { return done; }, 15000));
        scanner.wait();
        bool sawCacheData = false, sawDump = false;
        for (const CleanupItem& it : items)
        {
            CHECK(!it.root.isEmpty() && (it.path == it.root || it.path.startsWith(it.root + "/")));
            if (it.path.endsWith("/Profile 2/Cache/Cache_Data"))
            {
                sawCacheData = true;
                CHECK(it.sizeBytes == 5000 && it.fileCount == 1 && it.isDirectory);
                CHECK(it.root == t + "/" + ud + "/Profile 2/Cache");
            }
            if (it.path.endsWith("/MEMORY.DMP"))
            {
                sawDump = true;
                CHECK(it.root == it.path && it.sizeBytes == 1234);
            }
        }
        CHECK(sawCacheData && sawDump);
    }

    // ---- CleanupTask::forItem: mục đã quét -> cách xóa ----
    {
        CleanupCategory cache;
        cache.kind = CleanupKind::FolderContents;
        cache.regenerable = true;
        cache.minAgeSeconds = 300;
        CleanupItem it;
        it.path = "C:/X/Cache/a";
        it.root = "C:/X/Cache";
        it.sizeBytes = 42;
        CleanupTask t = CleanupTask::forItem(cache, it);
        CHECK(t.mode == CleanupTask::Mode::Purge && t.trustedRoot == "C:/X/Cache" && t.minAgeSeconds == 300 && t.sizeBytes == 42);
        CleanupItem noRoot = it;
        noRoot.root.clear();
        CHECK(CleanupTask::forItem(cache, noRoot).mode == CleanupTask::Mode::Shell); // không có gốc tin cậy -> không xóa hẳn
        CleanupCategory user = cache;
        user.regenerable = false; // Windows.old, Downloads, thư mục mồ côi
        CHECK(CleanupTask::forItem(user, it).mode == CleanupTask::Mode::Shell);
        CleanupCategory bin;
        bin.kind = CleanupKind::RecycleBin;
        CHECK(CleanupTask::forItem(bin, it).mode == CleanupTask::Mode::EmptyRecycleBin);
        CleanupCategory hib;
        hib.kind = CleanupKind::Hibernation;
        CHECK(CleanupTask::forItem(hib, it).mode == CleanupTask::Mode::TurnOffHibernation);
    }

    // ---- VolumeHolders (v1.33.0): ai đang GIỮ một ổ + dừng. Chỉ dừng tiến trình CON do chính test tạo (quy tắc 5) ----
    {
        CHECK(VolumeHolders::isCriticalProcessName("csrss.exe") && VolumeHolders::isCriticalProcessName("LSASS.EXE"));
        CHECK(VolumeHolders::isCriticalProcessName("System") && VolumeHolders::isCriticalProcessName("winlogon.exe"));
        CHECK(!VolumeHolders::isCriticalProcessName("nextcloud.exe") && !VolumeHolders::isCriticalProcessName("explorer.exe"));
        CHECK(!VolumeHolders::scan("").error.isEmpty());
        CHECK(!VolumeHolders::scan("#").error.isEmpty());
        CHECK(!VolumeHolders::scan("DX").error.isEmpty());

        VolumeHolders::Holder sys;
        sys.pid = 4;
        sys.name = "System";
        sys.critical = true;
        QString err;
        CHECK(!sys.stoppable() && !VolumeHolders::stop(sys, &err) && err.contains("hệ thống"));
        VolumeHolders::Holder me;
        me.pid = GetCurrentProcessId();
        me.name = "diskcleanup_tests.exe";
        me.self = true;
        CHECK(!me.stoppable() && !VolumeHolders::stop(me, &err));
        // Các loại "đang giữ" khác + gợi ý cho thứ nhân Windows giữ.
        VolumeHolders::Holder kern;
        kern.kind = VolumeHolders::HolderKind::System;
        kern.pid = 4;
        kern.name = "System (nhân Windows)";
        kern.critical = true;
        CHECK(!kern.stoppable() && kern.stopLabel() == "Windows" && !VolumeHolders::stop(kern, &err));
        VolumeHolders::Holder wsl;
        wsl.kind = VolumeHolders::HolderKind::Wsl;
        CHECK(wsl.stoppable() && wsl.stopLabel().contains("WSL"));
        VolumeHolders::Holder vd;
        vd.kind = VolumeHolders::HolderKind::VirtualDisk;
        vd.pid = 4;
        CHECK(vd.stoppable() && vd.stopLabel().contains("Tháo"));
        CHECK(!VolumeHolders::stop(vd, &err)); // không có đường dẫn ổ ảo -> từ chối, không gọi gì
        CHECK(VolumeHolders::isDiskImagePath("D:\\VMs\\a.VHDX") && VolumeHolders::isDiskImagePath("D:\\b.iso"));
        CHECK(!VolumeHolders::isDiskImagePath("D:\\b.txt"));
        CHECK(VolumeHolders::systemHoldHint("D:\\wsl\\Ubuntu\\ext4.vhdx").contains("WSL"));
        CHECK(VolumeHolders::systemHoldHint("D:\\VMs\\x.vhdx").contains("ổ đĩa ảo"));
        CHECK(VolumeHolders::systemHoldHint("D:\\System Volume Information\\{3808876b-c176-4e48-b7ae-04046e6cc752}").contains("bản sao bóng"));
        CHECK(VolumeHolders::systemHoldHint("D:\\pagefile.sys").contains("hoán trang"));
        CHECK(VolumeHolders::systemHoldHint("D:\\Users\\a\\NTUSER.DAT").contains("registry"));
        CHECK(VolumeHolders::systemHoldHint("D:\\docs\\a.txt").isEmpty());
        CHECK(VolumeHolders::systemHoldHint("D:\\Tools\\drv\\filter.sys").contains("trình điều khiển"));

        // v1.33.3: driver lọc gắn vào ổ - phân tích đúng đầu ra thật của "fltmc instances -v D:" (máy người dùng, 25/11/2026).
        const QString fltmcOut = QStringLiteral(
            "Instances for D: volume:\r\n\r\n"
            "Filter                  Altitude        Instance Name       Frame   SprtFtrs  VlStatus\r\n"
            "--------------------  ------------  ----------------------  -----   --------  --------\r\n"
            "FsDepends                407000     FsDepends                 0     00000007  \r\n"
            "UCPD                     385250.5   UCPD - Top Instance       0     0000000f  \r\n"
            "WdFilter                 328010     WdFilter Instance         0     00000007  \r\n"
            "CldFlt                   180451     CldFlt                    0     00000007  \r\n"
            "Wof                       40700     Wof Instance              0     00000007  \r\n"
            "FileInfo                  40500     FileInfo                  0     00000007\r\n");
        const QStringList filters = VolumeHolders::parseFltmcInstances(fltmcOut);
        CHECK(filters == QStringList({"FsDepends", "UCPD", "WdFilter", "CldFlt", "Wof", "FileInfo"}));
        CHECK(VolumeHolders::parseFltmcInstances(QString()).isEmpty());
        CHECK(VolumeHolders::parseFltmcInstances("Access is denied.\r\n").isEmpty()); // không có quyền -> không có bảng
        CHECK(VolumeHolders::filterHint("FsDepends").contains("đĩa ảo"));
        CHECK(VolumeHolders::filterHint("WdFilter").contains("Defender"));
        CHECK(VolumeHolders::filterHint("CldFlt").contains("đồng bộ"));
        CHECK(VolumeHolders::filterHint("FileInfo").isEmpty() && VolumeHolders::filterHint("Wof").isEmpty() &&
              VolumeHolders::filterHint("UCPD").isEmpty());
        CHECK(VolumeHolders::filterHint("SentinelMonitor").startsWith("SentinelMonitor:")); // driver lạ -> cảnh báo
        // Cờ "buộc tháo ổ" (chkdsk /x) của bộ dời: mặc định TẮT, bật/tắt được (đặt lại tắt sau khi kiểm).
        CHECK(!PartitionMover::forceDismountAllowed());
        PartitionMover::setForceDismountAllowed(true);
        CHECK(PartitionMover::forceDismountAllowed());
        PartitionMover::setForceDismountAllowed(false);
        CHECK(!PartitionMover::forceDismountAllowed());
        CHECK(VolumeHolders::isCriticalProcessName("vmmemWSL") && VolumeHolders::isCriticalProcessName("vmwp.exe"));
        VolumeHolders::Holder sum;
        sum.openHandles = 2;
        sum.samplePaths = {"C:\\A\\b.db"};
        sum.moduleOnDrive = true;
        CHECK(sum.holdingSummary() == "nạp DLL từ ổ · 2 tệp/thư mục đang mở: C:\\A\\b.db");

        // Tiến trình con đứng (thư mục làm việc) trong thư mục tạm của test -> giữ ổ đó qua handle thư mục.
        QTemporaryDir tmp;
        CHECK(tmp.isValid());
        QDir(tmp.path()).mkpath("giu_o");
        const QString holdDir = tmp.path() + "/giu_o";
        writeFile(holdDir + "/dang_mo.txt", 10);
        writeFile(holdDir + "/thu_hai.bin", 10);
        // Liệt kê qua handle "sao lưu" (đường dự phòng cho System Volume Information) cho kết quả như liệt kê thường.
        const QStringList byHandle = VolumeHolders::directoryEntriesByHandle(holdDir);
        CHECK(byHandle.size() == 2 && byHandle.contains("dang_mo.txt") && byHandle.contains("thu_hai.bin"));
        CHECK(VolumeHolders::directoryEntriesByHandle(holdDir + "/khong_co").isEmpty());
        QProcess child;
        child.setWorkingDirectory(holdDir);
        child.start(AppPaths::systemExecutable("cmd.exe"), {"/k"}); // chờ đọc stdin (ống dẫn) mãi - vừa giữ ổ vừa thử truy vấn "ống dẫn treo"
        CHECK(child.waitForStarted(10000));
        const quint32 childPid = static_cast<quint32>(child.processId());
        QThread::msleep(500);
        const QString letter = QDir::toNativeSeparators(holdDir).left(1);
        QElapsedTimer t;
        t.start();
        // deep=false: kiểm kỹ cả ổ C: mất cả phút (600.000 mục) - phần "hỏi ai đang mở" được kiểm riêng bằng processesUsingPath bên dưới.
        const VolumeHolders::Report r = VolumeHolders::scan(letter, nullptr, false);
        std::printf("VolumeHolders::scan(%s): %d chuong trinh giu o, %d khong doc duoc, %lld ms, day du=%d\n", qPrintable(letter),
                    static_cast<int>(r.holders.size()), static_cast<int>(r.unreadable.size()), static_cast<long long>(t.elapsed()),
                    r.handleScanComplete ? 1 : 0);
        CHECK(r.error.isEmpty());
        const VolumeHolders::Holder* found = nullptr;
        for (const VolumeHolders::Holder& h : r.holders)
            if (h.pid == childPid)
                found = &h;
        CHECK(found != nullptr);
        if (found)
        {
            CHECK(found->name.compare("cmd.exe", Qt::CaseInsensitive) == 0);
            CHECK(found->kind == VolumeHolders::HolderKind::Process && found->stopLabel() == "⛔ Dừng");
            // Bước KIỂM KỸ: hỏi Windows "PID nào đang mở thư mục này" - thấy tiến trình con (đứng trong thư mục), không tính chính mình.
            const QList<quint32> users = VolumeHolders::processesUsingPath(holdDir);
            CHECK(users.contains(childPid));
            CHECK(!users.contains(static_cast<quint32>(GetCurrentProcessId())));
            CHECK(!VolumeHolders::processesUsingPath(holdDir + "/dang_mo.txt").contains(childPid)); // tệp không mở -> không có
            CHECK(found->openHandles >= 1 && found->stoppable() && !found->critical && !found->self);
            bool sawDir = false;
            for (const QString& p : found->samplePaths)
                if (p.compare(QDir::toNativeSeparators(holdDir), Qt::CaseInsensitive) == 0)
                    sawDir = true;
            CHECK(sawDir);
            CHECK(found->serviceNames.isEmpty());
            CHECK(!found->imagePath.isEmpty());
            // Dừng đúng tiến trình con (kiểm lại đường dẫn exe để tránh PID bị tái dùng).
            QString stopErr;
            CHECK(VolumeHolders::stop(*found, &stopErr));
            CHECK(child.waitForFinished(5000));
            // PID đã thoát -> dừng lần nữa không lỗi (coi như đã xong) hoặc báo PID không còn là chương trình đó.
            VolumeHolders::Holder gone = *found;
            QString goneErr;
            const bool goneOk = VolumeHolders::stop(gone, &goneErr);
            CHECK(goneOk || !goneErr.isEmpty());
        }
        if (child.state() != QProcess::NotRunning)
        {
            child.kill();
            child.waitForFinished(3000);
        }
        // v1.33.2: hai cách giữ ổ mà bản trước KHÔNG thấy - (1) handle mở THẲNG cả ổ ("\\.\X:", đọc thô: GetVolumeInformationByHandleW và
        // GetFinalPathNameByHandleW đều thất bại, chỉ tên đối tượng nhân cho biết), (2) tệp ÁNH XẠ vào bộ nhớ sau khi đã đóng mọi handle tệp.
        // Dựng cả hai NGAY trong tiến trình test (an toàn, tự dọn) rồi quét nhanh ổ chứa thư mục tạm.
        {
            const QString raw = QStringLiteral("\\\\.\\") + letter + QLatin1Char(':');
            const HANDLE vol = CreateFileW(reinterpret_cast<const wchar_t*>(raw.utf16()), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                           nullptr, OPEN_EXISTING, 0, nullptr);
            CHECK(vol != INVALID_HANDLE_VALUE);
            const QString mappedPath = holdDir + "/anh_xa.bin";
            writeFile(mappedPath, 8192);
            const HANDLE mf = CreateFileW(reinterpret_cast<const wchar_t*>(QDir::toNativeSeparators(mappedPath).utf16()), GENERIC_READ,
                                          FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
            const HANDLE section = mf != INVALID_HANDLE_VALUE ? CreateFileMappingW(mf, nullptr, PAGE_READONLY, 0, 0, nullptr) : nullptr;
            void* view = section ? MapViewOfFile(section, FILE_MAP_READ, 0, 0, 0) : nullptr;
            CHECK(view != nullptr);
            if (section)
                CloseHandle(section);
            if (mf != INVALID_HANDLE_VALUE)
                CloseHandle(mf); // chỉ còn view - không còn handle tệp nào
            const VolumeHolders::Report r2 = VolumeHolders::scan(letter, nullptr, false);
            const VolumeHolders::Holder* me = nullptr;
            for (const VolumeHolders::Holder& h : r2.holders)
                if (h.self)
                    me = &h;
            CHECK(me != nullptr);
            if (me)
            {
                CHECK(!me->stoppable());
                CHECK(me->mappedOnDrive);
                CHECK(me->holdingSummary().contains("ánh xạ tệp vào bộ nhớ"));
                CHECK(me->hint.contains("mở THẲNG cả ổ")); // nhận ra handle đọc thô qua tên đối tượng
                // Đường dẫn tệp ánh xạ có trong danh sách (tối đa 5 mẫu - có thể bị đẩy ra bởi tệp khác của test; kiểm số lượng >= 2)
                CHECK(me->openHandles >= 2);
            }
            if (view)
                UnmapViewOfFile(view);
            if (vol != INVALID_HANDLE_VALUE)
                CloseHandle(vol);
        }
        // PID bị tái dùng: đường dẫn exe khác -> từ chối, không diệt nhầm.
        VolumeHolders::Holder wrong;
        wrong.pid = GetCurrentProcessId();
        wrong.name = "khac.exe";
        wrong.imagePath = "C:\\khong\\phai\\toi.exe";
        QString wrongErr;
        CHECK(!VolumeHolders::stop(wrong, &wrongErr) && wrongErr.contains("không còn là"));
    }

    // ---- CacheLocator: libraryfolders.vdf của Steam + nhận diện hồ sơ Chromium ----
    {
        const QString vdf = "\"libraryfolders\"\n{\n \"0\"\n {\n  \"path\"  \"C:\\\\Program Files (x86)\\\\Steam\"\n  \"label\" \"\"\n }\n"
                            " \"1\"\n {\n  \"path\"  \"D:\\\\SteamLibrary\"\n }\n \"2\" { \"PATH\" \"D:\\\\SteamLibrary\" }\n}\n";
        const QStringList libs = CacheLocator::parseSteamLibraryFolders(vdf);
        CHECK(libs.size() == 2);
        CHECK(libs.value(0) == "C:/Program Files (x86)/Steam");
        CHECK(libs.value(1) == "D:/SteamLibrary");
        CHECK(CacheLocator::parseSteamLibraryFolders("").isEmpty());
        CHECK(CacheLocator::steamLibraries("").isEmpty());
        CHECK(CacheLocator::chromiumBrowserCaches("").isEmpty());
        // Thư mục rỗng KHÔNG được hiểu thành thư mục làm việc hiện hành
        CHECK(CacheLocator::otherChromiumApps({"", ""}, {}).isEmpty());
        CHECK(CacheLocator::chromiumCachesUnder("").isEmpty());
    }

    // ---- WalkEntry: tệp chỉ có trên mây (OneDrive) ----
    {
        CHECK(FsSafety::WalkEntry::isCloudOnlyAttributes(0x400000));  // RECALL_ON_DATA_ACCESS
        CHECK(FsSafety::WalkEntry::isCloudOnlyAttributes(0x40000));   // RECALL_ON_OPEN
        CHECK(FsSafety::WalkEntry::isCloudOnlyAttributes(0x1000));    // OFFLINE
        CHECK(!FsSafety::WalkEntry::isCloudOnlyAttributes(0x20));     // ARCHIVE
        CHECK(!FsSafety::WalkEntry::isCloudOnlyAttributes(0x80000));  // PINNED (đã tải về, luôn giữ)
    }

    // ---- SafePurge: xóa hẳn từng tệp, bỏ qua tệp đang mở, không đi qua junction, không gỡ thư mục gốc ----
    {
        QTemporaryDir tmp;
        CHECK(tmp.isValid());
        const QString root = tmp.path() + "/cache";
        QDir(tmp.path()).mkpath("cache/a/b");
        QDir(tmp.path()).mkpath("cache/sub");
        QDir(tmp.path()).mkpath("outside");
        writeFile(root + "/a/b/c.txt", 300);
        writeFile(root + "/x.bin", 200);
        SetFileAttributesW(reinterpret_cast<const wchar_t*>(QDir::toNativeSeparators(root + "/x.bin").utf16()),
                           FILE_ATTRIBUTE_READONLY);
        writeFile(root + "/shortcut.lnk", 50); // tệp .lnk thường trong cache: là dữ liệu, xóa được
        writeFile(root + "/sub/locked.txt", 100);
        writeFile(tmp.path() + "/outside/keep.txt", 70);
        const bool haveJunction = makeJunction(root + "/junc", tmp.path() + "/outside");
        if (!haveJunction)
            std::printf("LUU Y: khong tao duoc junction - bo qua kiem tra junction cua SafePurge\n");

        // Khóa thật: mở KHÔNG chia sẻ quyền xóa (như một ứng dụng đang ghi tệp cache).
        const HANDLE lockH = CreateFileW(reinterpret_cast<const wchar_t*>(QDir::toNativeSeparators(root + "/sub/locked.txt").utf16()),
                                         GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        CHECK(lockH != INVALID_HANDLE_VALUE);

        std::atomic_bool stop{false};
        qint64 progressBytes = 0;
        const SafePurge::Result r = SafePurge::purge(root, root, stop, [&](qint64 b) { progressBytes += b; });
        CHECK(!r.rootRefused && !r.stopped);
        CHECK(r.deletedFiles == 3);
        CHECK(r.freedBytes == 300 + 200 + 50);
        CHECK(progressBytes == r.freedBytes);
        CHECK(r.inUseFiles == 1);
        CHECK(!QFileInfo::exists(root + "/a/b/c.txt"));
        CHECK(!QFileInfo::exists(root + "/a")); // thư mục con rỗng được gỡ
        CHECK(!QFileInfo::exists(root + "/x.bin")); // tệp chỉ đọc vẫn xóa được
        CHECK(!QFileInfo::exists(root + "/shortcut.lnk"));
        CHECK(QFileInfo::exists(root + "/sub/locked.txt")); // đang mở -> giữ lại, không ép
        CHECK(QFileInfo::exists(root)); // thư mục gốc KHÔNG BAO GIỜ bị gỡ
        CHECK(QFileInfo::exists(tmp.path() + "/outside/keep.txt")); // đích của junction còn nguyên
        if (haveJunction)
        {
            CHECK(FsSafety::rawInfo(root + "/junc").isLink); // junction không bị gỡ, không bị đi vào
            CHECK(r.refusedFiles >= 1);
        }
        CloseHandle(lockH);

        // Đã đóng tệp: lượt sau xóa nốt, gỡ "sub"; gốc vẫn còn.
        const SafePurge::Result r2 = SafePurge::purge(root, root, stop);
        CHECK(r2.deletedFiles == 1 && r2.inUseFiles == 0);
        CHECK(!QFileInfo::exists(root + "/sub"));
        CHECK(QFileInfo::exists(root));
        CHECK(QFileInfo::exists(tmp.path() + "/outside/keep.txt"));

        // Mục nằm NGOÀI thư mục gốc tin cậy -> từ chối, không xóa.
        writeFile(tmp.path() + "/outside/other.txt", 10);
        const SafePurge::Result r3 = SafePurge::purge(tmp.path() + "/outside/other.txt", root, stop);
        CHECK(r3.deletedFiles == 0 && r3.refusedFiles == 1);
        CHECK(QFileInfo::exists(tmp.path() + "/outside/other.txt"));

        // Đi XUYÊN junction ở thành phần giữa: đường dẫn thật nằm ngoài gốc -> từ chối.
        if (haveJunction)
        {
            const SafePurge::Result r4 = SafePurge::purge(root + "/junc/keep.txt", root, stop);
            CHECK(r4.deletedFiles == 0 && r4.refusedFiles == 1);
            CHECK(QFileInfo::exists(tmp.path() + "/outside/keep.txt"));
        }

        // Gốc là MỘT TỆP (vd MEMORY.DMP): xóa chính tệp đó.
        writeFile(tmp.path() + "/MEMORY.DMP", 99);
        const SafePurge::Result r5 = SafePurge::purge(tmp.path() + "/MEMORY.DMP", tmp.path() + "/MEMORY.DMP", stop);
        CHECK(r5.deletedFiles == 1 && r5.freedBytes == 99 && r5.removedItself);

        // Gốc rỗng / gốc ổ đĩa -> không làm gì.
        CHECK(SafePurge::purge(root, "", stop).rootRefused);
        CHECK(SafePurge::purge(root, QDir(tmp.path()).rootPath(), stop).rootRefused);

        // Mục đã tự biến mất: không lỗi.
        const SafePurge::Result r6 = SafePurge::purge(root + "/khong-co", root, stop);
        CHECK(r6.removedItself && r6.deletedFiles == 0 && r6.failedFiles == 0);

        CHECK(SafePurge::isInside("C:/A/B", "C:/A"));
        CHECK(SafePurge::isInside("c:/a", "C:/A"));
        CHECK(!SafePurge::isInside("C:/AB", "C:/A"));
        CHECK(!SafePurge::isInside("", "C:/A"));
    }

    // ---- CleanupExecutor: việc Purge giải phóng thật (không vào Thùng rác), gốc sai -> từ chối ----
    {
        QTemporaryDir tmp;
        CHECK(tmp.isValid());
        const QString root = tmp.path() + "/Cache";
        QDir(tmp.path()).mkpath("Cache/item1/deep");
        writeFile(root + "/item1/deep/f1", 1000);
        writeFile(root + "/item1/f2", 500);
        writeFile(root + "/item2.bin", 700);
        writeFile(tmp.path() + "/notmine.bin", 33);

        QList<CleanupTask> tasks;
        CleanupTask t1;
        t1.path = root + "/item1";
        t1.sizeBytes = 1500;
        t1.mode = CleanupTask::Mode::Purge;
        t1.trustedRoot = root;
        CleanupTask t2 = t1;
        t2.path = root + "/item2.bin";
        t2.sizeBytes = 700;
        CleanupTask bad = t1; // mục không nằm trong gốc tin cậy
        bad.path = tmp.path() + "/notmine.bin";
        bad.sizeBytes = 33;
        tasks << t1 << t2 << bad;

        CleanupExecutor executor;
        executor.setTasks(tasks);
        bool done = false, success = false;
        qint64 freed = -1, recycled = -1, lastProgress = -1;
        int count = -1;
        QString notes;
        QObject::connect(&executor, &CleanupExecutor::progress, [&](qint64 d, qint64) { lastProgress = d; });
        QObject::connect(&executor, &CleanupExecutor::executionFinished,
                         [&](bool ok, QString n, qint64 bytes, int cnt, qint64 rec) {
                             success = ok;
                             notes = n;
                             freed = bytes;
                             count = cnt;
                             recycled = rec;
                             done = true;
                         });
        executor.start();
        CHECK(waitUntil([&] { return done; }, 15000));
        executor.wait();
        CHECK(success);
        CHECK(freed == 2200);
        CHECK(recycled == 0); // xóa hẳn - KHÔNG vào Thùng rác
        CHECK(count == 3);    // 3 tệp
        CHECK(!QFileInfo::exists(root + "/item1"));
        CHECK(!QFileInfo::exists(root + "/item2.bin"));
        CHECK(QFileInfo::exists(root)); // gốc còn
        CHECK(QFileInfo::exists(tmp.path() + "/notmine.bin"));
        CHECK(notes.contains("lý do an toàn"));
        CHECK(lastProgress == 2233);

        // Tuổi tối thiểu vẫn được kiểm lại trước khi xóa hẳn.
        QDir(tmp.path()).mkpath("Cache/fresh");
        writeFile(root + "/fresh/new.tmp", 10);
        CleanupTask fresh;
        fresh.path = root + "/fresh";
        fresh.sizeBytes = 10;
        fresh.minAgeSeconds = 3600;
        fresh.mode = CleanupTask::Mode::Purge;
        fresh.trustedRoot = root;
        CleanupExecutor ex2;
        ex2.setTasks({fresh});
        bool done2 = false;
        QString notes2;
        QObject::connect(&ex2, &CleanupExecutor::executionFinished, [&](bool, QString n, qint64, int, qint64) {
            notes2 = n;
            done2 = true;
        });
        ex2.start();
        CHECK(waitUntil([&] { return done2; }, 15000));
        ex2.wait();
        CHECK(QFileInfo::exists(root + "/fresh/new.tmp"));
        CHECK(notes2.contains("GIỮ LẠI"));
    }

    // ---- CleanupScanner: bộ cài cũ + tệp tải về lớn lâu không dùng trong Downloads ----
    {
        QTemporaryDir tmp;
        CHECK(tmp.isValid());
        const QString dl = tmp.path() + "/Downloads";
        QDir(tmp.path()).mkpath("Downloads/sub");
        writeFile(dl + "/old-setup.exe", 4000);
        writeFile(dl + "/new-setup.msi", 3000);
        writeFile(dl + "/sub/portable.exe", 2000);
        writeFile(dl + "/notes.txt", 100);
        CHECK(setTimesDaysAgo(dl + "/old-setup.exe", 10));
        CHECK(setTimesDaysAgo(dl + "/sub/portable.exe", 10));
        CHECK(setTimesDaysAgo(dl + "/notes.txt", 100));
        // Tệp lớn: đặt kích thước 251 MB (NTFS cấp phát nhanh, không phải ghi từng byte) rồi đặt mốc 40 ngày trước.
        {
            QFile big(dl + "/sub/movie.mkv");
            CHECK(big.open(QIODevice::WriteOnly) && big.resize(251LL * 1024 * 1024));
            big.close();
            QFile big2(dl + "/recent.zip");
            CHECK(big2.open(QIODevice::WriteOnly) && big2.resize(251LL * 1024 * 1024));
        }
        CHECK(setTimesDaysAgo(dl + "/sub/movie.mkv", 40));

        CleanupEnvironment env;
        env.downloadsDir = dl;
        QList<CleanupCategory> toScan;
        for (const CleanupCategory& c : CategoryRegistry::buildCategories(env))
            if (c.kind == CleanupKind::OldInstallers || c.kind == CleanupKind::BigOldDownloads)
                toScan << c;
        CHECK(toScan.size() == 2);
        CleanupScanner scanner;
        scanner.setCategories(toScan);
        QList<CleanupItem> items;
        bool done = false;
        QObject::connect(&scanner, &CleanupScanner::itemFound, [&](CleanupItem i) { items.push_back(i); });
        QObject::connect(&scanner, &CleanupScanner::scanFinished, [&](qint64, int) { done = true; });
        scanner.startScan();
        CHECK(waitUntil([&] { return done; }, 30000));
        scanner.wait();
        QStringList installers, bigs;
        for (const CleanupItem& it : items)
        {
            CHECK(!it.selected); // dữ liệu người dùng: không bao giờ tick sẵn
            CHECK(!it.detail.isEmpty());
            if (it.categoryId == CleanupCategoryId::OldInstallers)
                installers << QFileInfo(it.path).fileName();
            else if (it.categoryId == CleanupCategoryId::BigOldDownloads)
                bigs << QFileInfo(it.path).fileName();
        }
        CHECK(installers == QStringList{"old-setup.exe"}); // không lấy bộ cài mới, không lấy .exe trong thư mục con
        CHECK(bigs == QStringList{"movie.mkv"});            // không lấy tệp lớn vừa tạo
        QFile::remove(dl + "/sub/movie.mkv");
        QFile::remove(dl + "/recent.zip");
    }

    // ---- LeftoverFinder: suy đoán thư mục mồ côi THẬN TRỌNG ----
    {
        CHECK(LeftoverFinder::normalizeName("Google Chrome 2.0") == "googlechrome20");
        const QSet<QString> keys = LeftoverFinder::nameKeys({"Visual Studio Code", "JetBrains s.r.o.", "7-Zip", ""});
        CHECK(keys.contains("visualstudiocode") && keys.contains("visual") && keys.contains("studio"));
        CHECK(keys.contains("code") && keys.contains("jetbrains") && keys.contains("7zip"));
        CHECK(LeftoverFinder::belongsToInstalled("Code", keys));
        CHECK(LeftoverFinder::belongsToInstalled("JetBrains", keys));
        CHECK(LeftoverFinder::belongsToInstalled("abc", keys));   // quá ngắn để kết luận -> coi là đang cài
        CHECK(!LeftoverFinder::belongsToInstalled("OldGameXyz", keys));
        CHECK(LeftoverFinder::isNeverCandidate("Microsoft") && LeftoverFinder::isNeverCandidate("microsoft"));
        CHECK(LeftoverFinder::isNeverCandidate("OneForAll"));
        CHECK(!LeftoverFinder::isNeverCandidate("OldGameXyz"));

        QTemporaryDir tmp;
        CHECK(tmp.isValid());
        const QString r = tmp.path() + "/AppData";
        for (const char* d : {"OldGameXyz", "FreshToolQq", "Microsoft", "VisualStudioCodeData", "TinyAppWw", "ProtectedOld"})
            QDir(r).mkpath(d);
        writeFile(r + "/OldGameXyz/save.dat", 5000);
        writeFile(r + "/FreshToolQq/cfg.dat", 5000);
        writeFile(r + "/Microsoft/x.dat", 5000);
        writeFile(r + "/VisualStudioCodeData/x.dat", 5000);
        writeFile(r + "/TinyAppWw/x.dat", 10);
        writeFile(r + "/ProtectedOld/x.dat", 5000);
        for (const char* f : {"OldGameXyz/save.dat", "OldGameXyz", "Microsoft/x.dat", "Microsoft", "VisualStudioCodeData/x.dat",
                              "VisualStudioCodeData", "TinyAppWw/x.dat", "TinyAppWw", "ProtectedOld/x.dat", "ProtectedOld"})
            CHECK(setTimesDaysAgo(r + "/" + f, 200));
        std::atomic_bool stop{false};
        const QList<LeftoverFinder::Leftover> found =
            LeftoverFinder::find({r, ""}, keys, FsSafety::nowFileTime(), stop, {r + "/ProtectedOld"}, 1000, 90);
        CHECK(found.size() == 1);
        if (found.size() == 1)
        {
            CHECK(found[0].path == r + "/OldGameXyz");
            CHECK(found[0].sizeBytes == 5000 && found[0].fileCount == 1);
        }
    }

    // ---- AppInventory (v1.34.0): danh sách ứng dụng + ứng dụng ĐÃ XÓA còn sót tệp. Chỉ ĐỌC; tệp chỉ tạo trong thư mục tạm của test ----
    {
        using namespace AppInventory;
        // Hàm thuần
        CHECK(parseInstallDate("20240115") == "2024-01-15" && parseInstallDate(" 20261007 ") == "2026-10-07");
        CHECK(parseInstallDate("").isEmpty() && parseInstallDate("2024/01/15").isEmpty() && parseInstallDate("20241345").isEmpty());
        CHECK(exePathFromCommand("\"C:\\Program Files\\X Y\\x.exe\" /S") == "C:/Program Files/X Y/x.exe");
        CHECK(exePathFromCommand("C:\\Foo\\bar.exe,0") == "C:/Foo/bar.exe" && exePathFromCommand("\"C:\\Foo\\bar.exe\",-3") == "C:/Foo/bar.exe");
        CHECK(exePathFromCommand("C:\\Program Files\\Foo Bar\\unins000.exe /uninstall") == "C:/Program Files/Foo Bar/unins000.exe");
        CHECK(exePathFromCommand("MsiExec.exe /X{0F1A}") == "MsiExec.exe");
        CHECK(exePathFromCommand("C:\\a\\b.ico").isEmpty() && exePathFromCommand("").isEmpty() && exePathFromCommand("\"C:\\a\\b.exe").isEmpty());
        CHECK(isUpdateEntry("Update for Windows (KB5001234)", "KB5001234", "") && isUpdateEntry("Foo patch", "x", "Foo") && isUpdateEntry("Hotfix", "KB1234567", ""));
        CHECK(!isUpdateEntry("Git", "Git_is1", "") && !isUpdateEntry("Visual C++ Redistributable", "{GUID}", ""));
        CHECK(storeDisplayName("Movies & TV", "Microsoft.ZuneVideo_10.0_x64__8wekyb3d8bbwe") == "Movies & TV");
        CHECK(storeDisplayName("@{Microsoft.ZuneVideo_10.0?ms-resource://X/Y}", "Microsoft.ZuneVideo_10.0_x64__8wekyb3d8bbwe") == "Microsoft.ZuneVideo");
        CHECK(storeDisplayName("", "Foo.Bar_1.0_x64__abc") == "Foo.Bar");
        CHECK(isStoreSystemPackage("Microsoft.VCLibs.140.00_14.0_x64__8wekyb3d8bbwe", "C:/Program Files/WindowsApps/x"));
        CHECK(isStoreSystemPackage("c5e2524a-ea46-4f67-841f-6a9465d9d515_10.0_neutral_neutral_cw5n1h2txyewy", ""));
        CHECK(isStoreSystemPackage("Foo.App_1.0_x64__abc", "C:/Windows/SystemApps/Foo.App_abc"));
        CHECK(!isStoreSystemPackage("CanonicalGroupLimited.Ubuntu22.04LTS_2204_x64__79rhkp1fndgsc", "C:/Program Files/WindowsApps/x"));
        CHECK(isUninstallerName("unins000.exe") && isUninstallerName("Uninstall.exe") && isUninstallerName("uninst.exe") && isUninstallerName("UNINSTALL-Foo.exe"));
        CHECK(!isUninstallerName("setup.exe") && !isUninstallerName("foo.exe") && !isUninstallerName("unins000.dll"));
        {
            ExeIdentity a{"Foo Studio", "Foo Inc", "Foo main", "1.2"}, b{"Foo Studio", "Foo Inc", "Foo helper", "1.2"};
            ExeIdentity c{"Microsoft® Windows® Operating System", "Microsoft Corporation", "x", "10.0"}, none;
            const ExeIdentity picked = pickIdentity({c, a, none, b});
            CHECK(picked.productName == "Foo Studio" && picked.companyName == "Foo Inc" && picked.version == "1.2");
            CHECK(!pickIdentity({none}).valid() && pickIdentity({}).productName.isEmpty());
            CHECK(pickIdentity({ExeIdentity{"", "Bar Ltd", "Bar Tool", "9"}}).productName == "Bar Tool"); // không có ProductName: dùng mô tả tệp
        }
        // VERSIONINFO thật của một tệp Windows
        const ExeIdentity notepadId = readExeIdentity(FsSafety::windowsDirectory() + "/System32/notepad.exe");
        CHECK(notepadId.valid() && notepadId.companyName.contains("Microsoft") && !notepadId.version.isEmpty());
        CHECK(!readExeIdentity(FsSafety::windowsDirectory() + "/System32/drivers/etc/hosts").valid()); // không phải tệp có VERSIONINFO
        CHECK(!readExeIdentity("Z:/khong/ton/tai.exe").valid());

        // registeredKeys + describe
        {
            InstalledApp a;
            a.name = "Foo Studio Pro";
            a.publisher = "Foo Software Ltd";
            a.registryKey = "HKLM\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\FooStudio_is1";
            a.installLocation = "C:/Program Files/FooStudioDir";
            a.exePath = "C:/Program Files/FooStudioDir/foomain.exe";
            const QSet<QString> k = registeredKeys({a});
            CHECK(k.contains("foostudiopro") && k.contains("foostudiois1") && k.contains("foostudiodir") && k.contains("foomain") && k.contains("software"));
            a.status = Status::BrokenEntry;
            a.note = "thư mục không còn";
            a.sizeBytes = 5 * 1024 * 1024;
            a.sizeMeasured = true;
            const QString d = describe(a);
            CHECK(d.contains("Foo Studio Pro") && d.contains("Mục gỡ cài đặt hỏng") && d.contains("5.0 MB") && d.contains("đo thật") && d.contains("thư mục không còn"));
        }

        // ---- Quét thư mục trên cây tạm: ứng dụng sót, ứng dụng chạy thẳng, gộp nhiều nơi, bằng chứng ----
        QTemporaryDir tmp;
        CHECK(tmp.isValid());
        const QString base = tmp.path();
        const QString local = base + "/Local", roaming = base + "/Roaming", pf = base + "/ProgramFiles";
        for (const QString& d : {local + "/RemovedStudio", roaming + "/RemovedStudio", local + "/InstalledToolQq", local + "/Microsoft", local + "/OnlyData",
                                 local + "/TinyOne", pf + "/PortableThing", pf + "/EmptyRemnant", pf + "/Windows Defender", roaming + "/WithExe"})
            QDir().mkpath(d);
        writeFile(local + "/RemovedStudio/cache.bin", 3000);
        writeFile(roaming + "/RemovedStudio/config.json", 1000);
        // Tệp chạy thật (chép notepad.exe) để có VERSIONINFO + một bộ gỡ cài đặt còn lại
        const QString notepadSrc = FsSafety::windowsDirectory() + "/System32/notepad.exe";
        CHECK(QFile::copy(notepadSrc, local + "/RemovedStudio/studio.exe"));
        writeFile(local + "/RemovedStudio/unins000.exe", 100);
        writeFile(local + "/InstalledToolQq/data.bin", 500);
        writeFile(local + "/Microsoft/x.bin", 500);
        writeFile(local + "/OnlyData/settings.ini", 2000);
        writeFile(local + "/TinyOne/a.bin", 10);
        CHECK(QFile::copy(notepadSrc, pf + "/PortableThing/portable.exe"));
        writeFile(pf + "/PortableThing/readme.txt", 50);
        writeFile(pf + "/EmptyRemnant/log.txt", 4000);
        writeFile(pf + "/Windows Defender/x.dll", 100);
        CHECK(QFile::copy(notepadSrc, roaming + "/WithExe/tool.exe"));

        Traces tr;
        tr.muiName.insert((local + "/RemovedStudio/studio.exe").toLower(), "Removed Studio 2019");
        tr.muiCompany.insert((local + "/RemovedStudio/studio.exe").toLower(), "Studio Corp");
        tr.shortcuts.append({"C:/Users/x/Start Menu/Removed Studio.lnk", local + "/RemovedStudio/studio.exe"});
        tr.registryChildren.insert("HKCU\\Software", {"removedstudio", "unrelated"});
        const QSet<QString> keys = LeftoverFinder::nameKeys({"Installed Tool Qq"});
        std::atomic_bool stop{false};
        const QList<Root> roots{{pf, "Program Files", true}, {local, "AppData\\Local", false}, {roaming, "AppData\\Roaming", false}};
        QStringList progressSeen;
        const FolderScan scan = scanFolders(roots, keys, tr, stop, {}, 0, [&](const QString& d) { progressSeen << d; });
        CHECK(!progressSeen.isEmpty());

        // Ứng dụng chạy thẳng: thư mục có tệp chạy trong gốc "Program Files", không khớp mục nào
        CHECK(scan.unregistered.size() == 1);
        if (scan.unregistered.size() == 1)
        {
            const InstalledApp& u = scan.unregistered.first();
            CHECK(u.status == Status::Unregistered && u.source == Source::Unregistered && u.installLocation == pf + "/PortableThing");
            CHECK(u.sizeMeasured && u.sizeBytes > 50 && u.name == notepadId.productName && u.publisher == notepadId.companyName);
            CHECK(u.id == "path:" + pf + "/PortableThing" && !u.installDate.isEmpty());
        }

        // Ứng dụng đã xóa: RemovedStudio (2 nơi gộp 1) + OnlyData + TinyOne + EmptyRemnant (Program Files không có tệp chạy) + WithExe
        QHash<QString, LeftoverApp> byFolder;
        for (const LeftoverApp& l : scan.leftovers)
            for (const LeftoverFolder& f : l.folders)
                byFolder.insert(f.path, l);
        CHECK(!byFolder.contains(local + "/InstalledToolQq"));   // khớp ứng dụng đang cài
        CHECK(!byFolder.contains(local + "/Microsoft"));         // thư mục của Windows
        CHECK(!byFolder.contains(pf + "/Windows Defender"));     // thành phần Windows trong Program Files
        CHECK(!byFolder.contains(pf + "/PortableThing"));        // là ứng dụng chạy thẳng, không phải phần sót
        CHECK(byFolder.contains(local + "/OnlyData") && byFolder.contains(local + "/TinyOne") && byFolder.contains(pf + "/EmptyRemnant"));
        CHECK(scan.leftovers.size() == 5);
        // Sắp xếp lớn nhất trước
        for (int i = 1; i < scan.leftovers.size(); ++i)
            CHECK(scan.leftovers[i - 1].sizeBytes() >= scan.leftovers[i].sizeBytes());

        const LeftoverApp rs = byFolder.value(local + "/RemovedStudio");
        CHECK(rs.folders.size() == 2 && byFolder.contains(roaming + "/RemovedStudio") && byFolder.value(roaming + "/RemovedStudio").name == rs.name);
        CHECK(rs.name == notepadId.productName && rs.publisher == notepadId.companyName && rs.identifiedBy.contains("tệp chạy"));
        CHECK(rs.uninstaller == local + "/RemovedStudio/unins000.exe");
        CHECK(rs.shortcuts.size() == 1 && rs.registryKeys == QStringList({"HKCU\\Software\\RemovedStudio"}));
        CHECK(rs.confidence == 2 && rs.exeCount() == 2 && rs.fileCount() == 4);
        CHECK(rs.sizeBytes() >= 4000);
        const QString ev = rs.evidence.join("\n");
        CHECK(ev.contains("Windows từng chạy studio.exe (MuiCache)") && ev.contains("Removed Studio 2019") && ev.contains("Studio Corp"));
        CHECK(ev.contains("Lối tắt Start Menu") && ev.contains("khóa registry") && ev.contains("bộ gỡ cài đặt") && ev.contains("Còn thư mục"));
        CHECK(ev.contains("⚠ Còn") && ev.contains("tệp chạy"));
        const QString desc = describe(rs);
        CHECK(desc.contains("ĐÃ XÓA") && desc.contains("Các nơi còn tệp") && desc.contains("Vì sao biết") && desc.contains("độ tin cậy: cao"));

        const LeftoverApp od = byFolder.value(local + "/OnlyData");
        CHECK(od.name == "OnlyData" && od.confidence == 0 && od.identifiedBy.contains("tên thư mục") && od.exeCount() == 0);
        CHECK(od.evidence.join("\n").contains("chỉ còn dữ liệu") && od.registryKeys.isEmpty() && od.shortcuts.isEmpty());
        CHECK(byFolder.value(pf + "/EmptyRemnant").folders.first().where == "Program Files");
        const LeftoverApp we = byFolder.value(roaming + "/WithExe");
        CHECK(we.exeCount() == 1 && we.evidence.join("\n").contains("chạy thẳng"));

        // Ngưỡng dung lượng tối thiểu: bỏ phần sót nhỏ (TinyOne 10 byte)
        const FolderScan big = scanFolders(roots, keys, tr, stop, {}, 1000);
        QSet<QString> bigPaths;
        for (const LeftoverApp& l : big.leftovers)
            for (const LeftoverFolder& f : l.folders)
                bigPaths.insert(f.path);
        CHECK(!bigPaths.contains(local + "/TinyOne") && bigPaths.contains(local + "/OnlyData"));
        // Dừng giữa chừng: không trả kết quả nào sau khi cờ dừng bật
        std::atomic_bool stopped{true};
        const FolderScan none = scanFolders(roots, keys, tr, stopped, {}, 0);
        CHECK(none.leftovers.isEmpty() && none.unregistered.isEmpty());
        // Thư mục dữ liệu của ứng dụng chạy thẳng KHÔNG bị coi là "sót": đặt một thư mục AppData cùng tên PortableThing
        QDir().mkpath(local + "/PortableThing");
        writeFile(local + "/PortableThing/state.db", 800);
        const FolderScan withData = scanFolders(roots, keys, tr, stop, {}, 0);
        bool dataListed = false;
        for (const LeftoverApp& l : withData.leftovers)
            for (const LeftoverFolder& f : l.folders)
                dataListed = dataListed || f.path == local + "/PortableThing";
        CHECK(!dataListed);

        // ---- measureSizes: đo thật + bỏ qua mục hỏng/Store/thư mục bị bảo vệ ----
        QDir().mkpath(base + "/AppA/sub");
        writeFile(base + "/AppA/a.bin", 1000);
        writeFile(base + "/AppA/sub/b.bin", 2000);
        InstalledApp ok, brokenApp, store, sharedA, outside;
        ok.id = "ok";
        ok.installLocation = base + "/AppA";
        ok.sizeBytes = 123; // khai báo của registry - sẽ bị thay bằng số đo thật
        sharedA = ok;
        sharedA.id = "shared";
        brokenApp = ok;
        brokenApp.id = "broken";
        brokenApp.status = Status::BrokenEntry;
        store = ok;
        store.id = "store";
        store.source = Source::Store;
        outside.id = "protected";
        QDir().mkpath(base + "/ProtectedElsewhere");
        writeFile(base + "/ProtectedElsewhere/p.bin", 700);
        outside.installLocation = base + "/ProtectedElsewhere";
        QList<InstalledApp> list{ok, brokenApp, store, sharedA, outside};
        QMap<int, qint64> measured;
        measureSizes(list, stop, {base + "/ProtectedElsewhere"}, [&](int i, qint64 b) { measured.insert(i, b); });
        CHECK(list[0].sizeMeasured && list[0].sizeBytes == 3000 && list[3].sizeBytes == 3000 && measured.size() == 2);
        CHECK(!list[1].sizeMeasured && list[1].sizeBytes == 123 && !list[2].sizeMeasured && list[2].sizeBytes == 123);
        CHECK(!list[4].sizeMeasured); // thư mục bị bảo vệ: không quy cho ứng dụng nào
        // mô tả ứng dụng cài thủ công
        CHECK(describe(scan.unregistered.first()).contains("Chạy thẳng") && describe(scan.unregistered.first()).contains("tạo thư mục"));

        // ---- verifyInstalled (v1.34.1): KHÔNG gắn nhãn "hỏng/đã xóa" cho ứng dụng thực ra còn - bài học Viber: 2 mục gỡ cài đặt (MSI toàn máy + bộ cài người dùng
        //      mất bộ gỡ trong Package Cache) cho MỘT ứng dụng đang chạy ----
        {
            const QString vroot = base + "/Verify";
            const QString viberDir = vroot + "/Local/Viber";
            QDir().mkpath(viberDir);
            QDir().mkpath(vroot + "/Programs/Suite");
            QDir().mkpath(vroot + "/Local/MovedApp");
            CHECK(QFile::copy(notepadSrc, viberDir + "/Viber.exe"));
            CHECK(QFile::copy(notepadSrc, vroot + "/Programs/Suite/SuiteMain.exe"));
            CHECK(QFile::copy(notepadSrc, vroot + "/Local/MovedApp/MovedApp.exe"));
            writeFile(viberDir + "/data.bin", 500);
            const QList<Root> vroots{{vroot + "/Programs", "Program Files", true}, {vroot + "/Local", "AppData\\Local", false}};

            auto entry = [&](const QString& name, const QString& version, Source src, const QString& key) {
                InstalledApp a;
                a.name = name;
                a.version = version;
                a.publisher = "Test Media";
                a.source = src;
                a.registryKey = key;
                a.id = key;
                return a;
            };
            // Viber: bản MSI toàn máy (không biết vị trí) + bản bootstrapper người dùng (bộ gỡ đã mất khỏi Package Cache) -> cùng một ứng dụng đang chạy
            InstalledApp msi = entry("Viber", "27.2.0.0", Source::MachineRegistry, "HKLM\\...\\Uninstall\\{11111111-2222-3333-4444-555555555555}");
            msi.uninstallString = "MsiExec.exe /X{11111111-2222-3333-4444-555555555555}";
            msi.systemComponent = true; // Control Panel ẩn mục này - vẫn phải kiểm chéo
            InstalledApp bundle = entry("Viber", "29.7.0.0", Source::UserRegistry, "HKCU\\...\\Uninstall\\{35D83D3A-5917-4B2E-B7FE-C0DF9C94CAEE}");
            bundle.exePath = vroot + "/PackageCache/ViberSetup.exe";
            bundle.uninstallString = "\"" + vroot + "/PackageCache/ViberSetup.exe\" /uninstall";
            bundle.status = Status::BrokenEntry; // đúng như listInstalled gán: vị trí không rõ + bộ gỡ mất
            bundle.note = "Tệp gỡ cài đặt ... không còn - ứng dụng đã bị xóa thủ công (hoặc gỡ dở).";
            // Mục THỰC SỰ đã xóa: thư mục khai báo không còn, không dấu vết nào khác
            InstalledApp gone = entry("GoneApp", "1.0", Source::MachineRegistry, "HKLM\\...\\Uninstall\\GoneApp");
            gone.installLocation = vroot + "/Programs/GoneApp";
            gone.status = Status::BrokenEntry;
            gone.note = "Thư mục cài đặt không còn.";
            // Bộ gỡ mất + không vị trí + KHÔNG có bằng chứng nào -> vẫn là mục hỏng
            InstalledApp nothing = entry("Nothing Special Tool", "2.0", Source::UserRegistry, "HKCU\\...\\Uninstall\\NothingSpecial");
            nothing.uninstallString = "\"" + vroot + "/PackageCache/nothing-setup.exe\" /uninstall";
            nothing.status = Status::BrokenEntry;
            // Thư mục khai báo đã mất NHƯNG ứng dụng cùng tên đang chạy ở chỗ khác (đã di chuyển/cập nhật): vẫn "hỏng" nhưng ghi rõ
            InstalledApp moved = entry("MovedApp", "3.0", Source::UserRegistry, "HKCU\\...\\Uninstall\\MovedApp");
            moved.installLocation = vroot + "/Old/MovedApp";
            moved.status = Status::BrokenEntry;
            moved.note = "Thư mục cài đặt không còn.";
            // Bộ cài nhóm (bundle) mất tệp gỡ + còn các thành phần MSI cùng tên
            InstalledApp pyBundle = entry("Pyx 3.11.0 (64-bit)", "3.11", Source::UserRegistry, "HKCU\\...\\Uninstall\\{7f8381ad-2e42-4432-8de5-c7beebe1009f}");
            pyBundle.uninstallString = "\"" + vroot + "/PackageCache/pyx.exe\" /uninstall";
            pyBundle.status = Status::BrokenEntry;
            InstalledApp pyCore = entry("Pyx 3.11.0 Core Interpreter (64-bit)", "3.11", Source::MachineRegistry, "HKLM\\...\\Uninstall\\{AAAAAAAA-0000-0000-0000-000000000001}");
            pyCore.installLocation = vroot + "/Programs/Suite"; // thư mục có thật
            // Ba mục dùng chung một thư mục cài (kiểu Microsoft Office): tiến trình của một mục KHÔNG làm cả ba "đang chạy"
            InstalledApp suiteMain = entry("Suite", "1", Source::MachineRegistry, "HKLM\\...\\Uninstall\\Suite");
            suiteMain.installLocation = vroot + "/Programs/Suite";
            InstalledApp suiteProof = entry("Suite Proofing Tools", "1", Source::MachineRegistry, "HKLM\\...\\Uninstall\\SuiteProof");
            suiteProof.installLocation = vroot + "/Programs/Suite";
            InstalledApp suiteMui = entry("Suite Language Pack", "1", Source::MachineRegistry, "HKLM\\...\\Uninstall\\SuiteMui");
            suiteMui.installLocation = vroot + "/Programs/Suite";
            suiteMui.publisher = "Other Publisher"; // khác nhà phát hành: không bị coi là mục trùng của "Suite"

            QList<InstalledApp> apps{msi, bundle, gone, nothing, moved, pyBundle, pyCore, suiteMain, suiteProof, suiteMui};
            Traces vtr;
            vtr.running.append({1234, viberDir + "/Viber.exe"});
            vtr.running.append({1235, viberDir + "/Viber.exe"});
            vtr.running.append({2222, vroot + "/Local/MovedApp/MovedApp.exe"});
            vtr.running.append({3333, vroot + "/Programs/Suite/SuiteMain.exe"});
            vtr.shortcuts.append({"C:/Users/x/Start Menu/Programs/Viber/Viber.lnk", viberDir + "/Viber.exe"});
            vtr.runEntries.append({"Viber", viberDir + "/Viber.exe"});
            verifyInstalled(apps, vtr, vroots, stop);
            const InstalledApp &vMsi = apps[0], &vBundle = apps[1], &vGone = apps[2], &vNothing = apps[3], &vMoved = apps[4], &vPy = apps[5];
            const InstalledApp &vSuite = apps[7], &vProof = apps[8], &vMui = apps[9];

            // Viber: cả hai mục là ứng dụng CÒN và đang chạy, cùng một thư mục thật
            CHECK(vMsi.status == Status::Installed && vBundle.status == Status::Installed);
            CHECK(vMsi.installLocation == viberDir && vBundle.installLocation == viberDir);
            CHECK(vMsi.running && vBundle.running && vBundle.runningImages.join(" ").contains("Viber.exe (PID 1234)"));
            CHECK(!vMsi.uninstallerMissing && vBundle.uninstallerMissing);
            CHECK(statusLabel(vMsi) == "Đang cài · đang chạy" && statusLabel(vBundle) == "Đang cài · đang chạy · mất bộ gỡ");
            CHECK(vBundle.note.contains("VẪN CÒN") && vBundle.note.contains("Gỡ cài đặt"));
            const QString vEv = vBundle.evidence.join("\n");
            CHECK(vEv.contains("Đang chạy:") && vEv.contains("Lối tắt Start Menu") && vEv.contains("khóa Run") && vEv.contains("Thư mục"));
            CHECK(vMsi.related.size() == 1 && vBundle.related.size() == 1 && vMsi.related.first().contains("29.7.0.0") && vBundle.related.first().contains("27.2.0.0"));
            CHECK(describe(vBundle).contains("Cùng ứng dụng này còn có mục gỡ cài đặt khác") && describe(vBundle).contains("Bằng chứng ứng dụng CÒN"));
            // Mục thật sự đã xóa vẫn bị đánh dấu hỏng, không "đang chạy"
            CHECK(vGone.status == Status::BrokenEntry && !vGone.running && vGone.evidence.isEmpty() && statusLabel(vGone) == "Mục gỡ cài đặt hỏng");
            CHECK(vNothing.status == Status::BrokenEntry && vNothing.installLocation.isEmpty() && !vNothing.running && vNothing.related.isEmpty());
            // Đã di chuyển: vẫn hỏng nhưng ghi rõ ứng dụng cùng tên còn ở chỗ khác
            CHECK(vMoved.status == Status::BrokenEntry && vMoved.note.contains("VẪN CÒN") && vMoved.installLocation == vroot + "/Old/MovedApp" && !vMoved.running);
            CHECK(!vMoved.evidence.isEmpty());
            // Bộ cài nhóm mất tệp gỡ nhưng còn thành phần: là ứng dụng còn, chỉ mất bộ gỡ
            CHECK(vPy.status == Status::Installed && vPy.uninstallerMissing && vPy.evidence.join("\n").contains("thành phần"));
            // Thư mục dùng chung: chỉ mục khớp tên tiến trình mới "đang chạy"
            CHECK(vSuite.running && !vProof.running && !vMui.running);
            CHECK(vSuite.related.isEmpty() && vProof.related.isEmpty() && vMui.related.isEmpty()); // khác tên/nhà phát hành -> không phải mục trùng
            // Windows Installer: mã GUID không tồn tại -> không xác nhận
            CHECK(!vMsi.msiConfirmed);
            // Không có bằng chứng giả khi cờ dừng bật: danh sách giữ nguyên
            {
                QList<InstalledApp> again{bundle};
                std::atomic_bool stopNow{true};
                verifyInstalled(again, vtr, vroots, stopNow);
                CHECK(again.first().status == Status::BrokenEntry);
            }

            // ---- scanFolders: thư mục có tiến trình ĐANG CHẠY không bao giờ là "ứng dụng đã xóa" ----
            const QString g = vroot + "/G";
            for (const QString& d : {g + "/Local/RunningApp", g + "/Roaming/Claudish", g + "/Roaming/DeadApp", g + "/Programs"})
                QDir().mkpath(d);
            CHECK(QFile::copy(notepadSrc, g + "/Local/RunningApp/RunningApp.exe"));
            writeFile(g + "/Roaming/Claudish/settings.json", 400);
            writeFile(g + "/Roaming/DeadApp/settings.json", 400);
            const QList<Root> groots{{g + "/Programs", "Program Files", true}, {g + "/Local", "AppData\\Local", false}, {g + "/Roaming", "AppData\\Roaming", false}};
            Traces gtr;
            gtr.running.append({4444, g + "/Local/RunningApp/RunningApp.exe"});
            gtr.running.append({5555, g + "/Elsewhere/app-1/claudish.exe"}); // ngoài các gốc quét: chỉ khóa tiến trình che được dữ liệu Roaming
            const QSet<QString> gRunKeys = registeredKeys({}, gtr.running);
            CHECK(gRunKeys.contains("claudish") && gRunKeys.contains("runningapp"));
            const FolderScan gs = scanFolders(groots, registeredKeys({}), gtr, stop, {}, 0); // khóa tiến trình do scanFolders tự lấy từ traces.running
            QSet<QString> gLeft;
            for (const LeftoverApp& l : gs.leftovers)
                for (const LeftoverFolder& f : l.folders)
                    gLeft.insert(f.path);
            CHECK(!gLeft.contains(g + "/Roaming/Claudish") && !gLeft.contains(g + "/Local/RunningApp"));
            CHECK(gLeft.contains(g + "/Roaming/DeadApp")); // đối chứng: không chạy -> vẫn là phần sót
            bool foundRunning = false;
            for (const InstalledApp& u : gs.unregistered)
                if (u.installLocation == g + "/Local/RunningApp")
                {
                    foundRunning = u.running && u.status == Status::Unregistered && u.runningImages.join(" ").contains("PID 4444") && u.note.contains("KHÔNG xóa") &&
                                   statusLabel(u) == "Chạy thẳng · đang chạy";
                }
            CHECK(foundRunning);
            // Đối chứng: không có tiến trình nào đang chạy -> cả hai thư mục đều là phần sót
            const Traces gtrNone{};
            const FolderScan gs2 = scanFolders(groots, registeredKeys({}), gtrNone, stop, {}, 0);
            QSet<QString> gLeft2;
            for (const LeftoverApp& l : gs2.leftovers)
                for (const LeftoverFolder& f : l.folders)
                    gLeft2.insert(f.path);
            CHECK(gLeft2.contains(g + "/Local/RunningApp") && gLeft2.contains(g + "/Roaming/Claudish")); // chỉ nhờ tiến trình đang chạy mà hai thư mục này được giữ lại

            // ---- deleteBlockReason: kiểm lại ngay trước khi xóa ----
            LeftoverApp lo;
            lo.name = "DeadApp";
            LeftoverFolder lf;
            lf.path = g + "/Roaming/DeadApp";
            lo.folders << lf;
            CHECK(deleteBlockReason(lo, {}, {}).isEmpty());
            const QString blockRun = deleteBlockReason(lo, {}, {{777, g + "/Roaming/DeadApp/sub/dead.exe"}});
            CHECK(blockRun.contains("Đang có tiến trình") && blockRun.contains("dead.exe") && blockRun.contains("PID 777"));
            InstalledApp nowInstalled;
            nowInstalled.name = "DeadApp Pro";
            const QString blockApp = deleteBlockReason(lo, {nowInstalled}, {});
            CHECK(blockApp.contains("khớp tên") && blockApp.contains("quét lại"));
            // Có tiến trình cùng tên (ProductName/tên tệp) ở nơi khác cũng chặn xóa
            CHECK(!deleteBlockReason(lo, {}, {{778, g + "/Elsewhere/deadapp.exe"}}).isEmpty());
        }

        // ---- Đọc thật (CHỈ ĐỌC): tiến trình đang chạy + dấu vết + kiểm chéo ----
        {
            const QList<RunningImage> runNow = listRunningImages();
            const QString self = QDir::fromNativeSeparators(QCoreApplication::applicationFilePath());
            bool hasSelf = false, allAbs = true, noWindows = true;
            const QString winDir = FsSafety::windowsDirectory();
            for (const RunningImage& r : runNow)
            {
                hasSelf = hasSelf || r.path.compare(self, Qt::CaseInsensitive) == 0;
                allAbs = allAbs && r.path.size() > 3 && (r.path.at(1) == ':' || r.path.startsWith("//")) && !r.path.contains('\\') && r.pid != 0;
                noWindows = noWindows && !r.path.startsWith(winDir + "/", Qt::CaseInsensitive);
            }
            CHECK(!runNow.isEmpty() && hasSelf && allAbs && noWindows);
            // Khóa của chính tiến trình test có trong tập khóa
            const QSet<QString> selfKeys = registeredKeys({}, runNow);
            CHECK(selfKeys.contains(LeftoverFinder::normalizeName(QFileInfo(self).completeBaseName())));

            const Traces realTr = collectTraces();
            CHECK(!realTr.running.isEmpty());
            bool appPathsOk = true;
            for (auto it = realTr.appPaths.constBegin(); it != realTr.appPaths.constEnd(); ++it)
                appPathsOk = appPathsOk && it.key() == it.key().toLower() && !it.value().isEmpty();
            CHECK(appPathsOk);

            QList<InstalledApp> realApps = listInstalled(qEnvironmentVariable("LOCALAPPDATA"));
            const QList<InstalledApp> before = realApps;
            verifyInstalled(realApps, realTr, defaultRoots(), stop);
            CHECK(realApps.size() == before.size());
            bool invariants = true;
            for (int i = 0; i < realApps.size(); ++i)
            {
                const InstalledApp& a = realApps[i];
                invariants = invariants && a.id == before[i].id && a.name == before[i].name;                              // không thêm/bớt/đổi mục
                invariants = invariants && (!a.running || (a.status != Status::BrokenEntry && !a.runningImages.isEmpty())); // hỏng thì không "đang chạy"
                invariants = invariants && (!a.uninstallerMissing || a.status == Status::Installed);
                invariants = invariants && (a.status != Status::BrokenEntry || before[i].status == Status::BrokenEntry);   // không tự tạo thêm mục hỏng
            }
            CHECK(invariants);
            std::printf("AppInventory that: %lld tien trinh dang chay, %lld muc Run, %lld App Paths\n", static_cast<long long>(runNow.size()),
                        static_cast<long long>(realTr.runEntries.size()), static_cast<long long>(realTr.appPaths.size()));
        }

        // ---- Đọc thật (CHỈ ĐỌC): registry + Store ----
        const QList<InstalledApp> real = listInstalled(qEnvironmentVariable("LOCALAPPDATA"));
        bool allNamed = true, allIds = true;
        QSet<QString> ids;
        for (const InstalledApp& a : real)
        {
            allNamed = allNamed && !a.name.isEmpty();
            allIds = allIds && !a.id.isEmpty() && !ids.contains(a.id);
            ids.insert(a.id);
        }
        CHECK(!real.isEmpty() && allNamed && allIds);
        const QList<Root> realRoots = defaultRoots();
        CHECK(!realRoots.isEmpty() && realRoots.first().programFiles);
        std::printf("AppInventory that: %lld ung dung dang ky, %lld goc quet\n", static_cast<long long>(real.size()), static_cast<long long>(realRoots.size()));
    }

    // ---- DuplicateFinder: băm nhanh đầu+cuối loại tệp cùng cỡ khác nội dung mà không đọc hết ----
    {
        QTemporaryDir tmp;
        CHECK(tmp.isValid());
        const int size = 300 * 1024;
        QByteArray base(size, 'a');
        for (int i = 0; i < size; ++i)
            base[i] = static_cast<char>((i * 31) & 0xFF);
        QByteArray middleDiff = base;
        middleDiff[size / 2] = static_cast<char>(middleDiff[size / 2] ^ 0x55); // khác ở GIỮA: băm nhanh trùng, băm đủ khác
        QByteArray headDiff = base;
        headDiff[10] = static_cast<char>(headDiff[10] ^ 0x55);
        auto put = [&](const QString& name, const QByteArray& data) {
            QFile f(tmp.path() + "/" + name);
            CHECK(f.open(QIODevice::WriteOnly) && f.write(data) == data.size());
        };
        put("a.bin", base);
        put("b.bin", base);
        put("mid.bin", middleDiff);
        put("head.bin", headDiff);
        DuplicateFinder finder;
        finder.setRootPath(tmp.path());
        finder.setMinSizeBytes(1000);
        QList<DuplicateGroup> groups;
        bool finished = false;
        QObject::connect(&finder, &DuplicateFinder::scanFinished, [&](QList<DuplicateGroup> g, qint64, int) {
            groups = g;
            finished = true;
        });
        finder.startScan();
        CHECK(waitUntil([&] { return finished; }, 15000));
        finder.wait();
        CHECK(groups.size() == 1);
        if (groups.size() == 1)
        {
            CHECK(groups[0].paths.size() == 2);
            for (const QString& p : groups[0].paths)
                CHECK(p.endsWith("/a.bin") || p.endsWith("/b.bin"));
        }
    }

    // ---- CleanupSystem: chỉ ĐỌC (danh sách tiến trình, kích thước hiberfil.sys) ----
    {
        const QSet<QString> running = CleanupSystem::runningExeNamesLower();
        CHECK(running.contains("diskcleanup_tests.exe"));
        CHECK(CleanupSystem::hibernationFilePath("C:/") == "C:/hiberfil.sys");
        CHECK(CleanupSystem::hibernationFilePath("C:\\") == "C:/hiberfil.sys");
        CHECK(CleanupSystem::hibernationFilePath("").isEmpty());
        CHECK(CleanupSystem::hibernationFileSize("") == 0);
        const qint64 hiber = CleanupSystem::hibernationFileSize(QDir::rootPath());
        CHECK(hiber >= 0);
        std::printf("hiberfil.sys tren o he thong: %lld byte (chi doc)\n", static_cast<long long>(hiber));
        // Môi trường thật: hạng mục mới khả dụng theo máy (chỉ in, không xóa gì)
        int available = 0;
        for (const CleanupCategory& c : CategoryRegistry::buildCategories(CleanupEnvironment::current()))
            if (CategoryRegistry::isAvailable(c))
                ++available;
        std::printf("Hang muc kha dung tren may that: %d\n", available);
        CHECK(available > 0);
    }

    std::printf("passed=%d failed=%d\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
