// KIỂM TRA TAY - CHỈ ĐỌC: liệt kê ứng dụng trên máy THẬT bằng đúng AppInventory (registry + Microsoft Store + thư mục chạy thẳng +
// ứng dụng đã xóa còn sót tệp). KHÔNG xóa gì, không ghi gì.
//
//   app_inventory_real_check [--all] [--sizes] [--min-mb N] [--only <chuỗi>]
//     --all      in cả thành phần hệ thống/bản cập nhật
//     --only X   chỉ in CHI TIẾT đầy đủ (bằng chứng, tiến trình đang chạy, mục gỡ cài đặt trùng) của ứng dụng/phần sót có tên/đường dẫn chứa X
//                (vd --only viber: xem vì sao Viber có 2 mục và mục nào "đang chạy"/"mất bộ gỡ")
//     --sizes    đo dung lượng thật của từng ứng dụng đã đăng ký (lâu: duyệt mọi thư mục cài)
//     --min-mb N bỏ phần sót nhỏ hơn N MB (mặc định 0 = liệt kê hết)
//     --explain  với từng thư mục ở các gốc quét: in vì sao được/không được coi là "sót" (khớp ứng dụng nào đang cài, thư mục tên đã biết...)
// Chạy lại khi sửa AppInventory để xem kết quả thật (đặc biệt phần "ĐÃ XÓA - còn sót" và bằng chứng "từ đâu ra").
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>

#include <atomic>
#include <cstdio>

#include "tools/diskcleanup/engine/AppInventory.h"
#include "tools/diskcleanup/engine/FsSafety.h"
#include "tools/diskcleanup/engine/LeftoverFinder.h"
#include "tools/diskcleanup/engine/LeftoverFinder.h"

namespace
{
void say(const QString& s)
{
    std::printf("%s\n", s.toUtf8().constData());
    std::fflush(stdout);
}
} // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    bool all = false, sizes = false, explain = false;
    qint64 minMb = 0;
    QString only;
    for (int i = 1; i < argc; ++i)
    {
        const QString a = QString::fromLocal8Bit(argv[i]);
        if (a == "--all")
            all = true;
        else if (a == "--sizes")
            sizes = true;
        else if (a == "--explain")
            explain = true;
        else if (a == "--min-mb" && i + 1 < argc)
            minMb = QString::fromLocal8Bit(argv[++i]).toLongLong();
        else if (a == "--only" && i + 1 < argc)
            only = QString::fromLocal8Bit(argv[++i]);
    }
    using namespace AppInventory;
    std::atomic_bool stop{false};
    const QStringList protectedDirs = FsSafety::systemProtectedDirs();

    QElapsedTimer t;
    t.start();
    QList<InstalledApp> apps = listInstalled(qEnvironmentVariable("LOCALAPPDATA"));
    say(QString("[1] Ứng dụng theo registry + Store: %1 mục (%2 ms)").arg(apps.size()).arg(t.restart()));
    const Traces traces = collectTraces();
    const QList<Root> roots = defaultRoots();
    say(QString("    dấu vết: %1 tiến trình đang chạy (ngoài Windows), %2 mục Run, %3 App Paths, %4 lối tắt, %5 MuiCache (%6 ms)")
            .arg(traces.running.size())
            .arg(traces.runEntries.size())
            .arg(traces.appPaths.size())
            .arg(traces.shortcuts.size())
            .arg(traces.muiName.size())
            .arg(t.restart()));
    verifyInstalled(apps, traces, roots, stop);
    say(QString("    kiểm chéo bằng chứng độc lập xong (%1 ms)").arg(t.restart()));
    const QString needle = only.trimmed();
    auto matchesOnly = [&](const QStringList& fields) {
        for (const QString& f : fields)
            if (f.contains(needle, Qt::CaseInsensitive))
                return true;
        return false;
    };
    if (!needle.isEmpty())
    {
        say(QString("\n=== CHI TIẾT các mục khớp \"%1\" ===").arg(needle));
        for (const InstalledApp& a : apps)
            if (matchesOnly({a.name, a.publisher, a.installLocation, a.registryKey}))
            {
                say("");
                say(describe(a));
            }
        const FolderScan scanOnly = scanFolders(roots, registeredKeys(apps), traces, stop, protectedDirs, 0);
        for (const InstalledApp& a : scanOnly.unregistered)
            if (matchesOnly({a.name, a.publisher, a.installLocation}))
            {
                say("");
                say(describe(a));
            }
        for (const LeftoverApp& l : scanOnly.leftovers)
        {
            QStringList f{l.name, l.publisher};
            for (const auto& fo : l.folders)
                f << fo.path;
            if (matchesOnly(f))
            {
                say("");
                say(describe(l));
            }
        }
        return 0;
    }
    int shown = 0, hidden = 0, broken = 0, store = 0;
    for (const InstalledApp& a : apps)
    {
        if ((a.systemComponent || a.isUpdate) && !all)
        {
            ++hidden;
            continue;
        }
        if (a.status == Status::BrokenEntry)
            ++broken;
        if (a.source == Source::Store)
            ++store;
        ++shown;
    }
    say(QString("    hiện %1 (trong đó Store %2, mục gỡ cài đặt HỎNG %3), ẩn %4 thành phần hệ thống/bản cập nhật").arg(shown).arg(store).arg(broken).arg(hidden));
    int idx = 0;
    for (const InstalledApp& a : apps)
    {
        if ((a.systemComponent || a.isUpdate) && !all)
            continue;
        if (++idx > 400)
            break;
        say(QString("    %1 | %2 | %3 | %4 | %5 | %6")
                .arg(a.name, -40)
                .arg(a.version, -14)
                .arg(a.publisher.left(24), -24)
                .arg(statusLabel(a), -34)
                .arg(sourceLabel(a.source).left(14), -14)
                .arg(QDir::toNativeSeparators(a.installLocation)));
        if (a.status == Status::BrokenEntry || a.uninstallerMissing)
            say("        ⚠ " + a.note);
        if (!a.related.isEmpty())
            say(QString("        ⧉ cùng ứng dụng còn %1 mục gỡ cài đặt khác").arg(a.related.size()));
    }

    if (sizes)
    {
        say("\n[2] Đo dung lượng thật...");
        measureSizes(apps, stop, protectedDirs, nullptr);
        qint64 total = 0;
        int measured = 0;
        for (const InstalledApp& a : apps)
            if (a.sizeMeasured)
            {
                total += a.sizeBytes;
                ++measured;
            }
        say(QString("    đo được %1 ứng dụng, tổng %2 GB (%3 ms)").arg(measured).arg(total / 1073741824.0, 0, 'f', 2).arg(t.restart()));
    }

    say("\n[3] Dấu vết hệ thống (MuiCache, lối tắt Start Menu, khóa registry Software)...");
    say(QString("    MuiCache %1 tên, %2 hãng; lối tắt Start Menu %3; khóa registry con: HKCU %4 / HKLM %5 / WOW64 %6 (%7 ms)")
            .arg(traces.muiName.size())
            .arg(traces.muiCompany.size())
            .arg(traces.shortcuts.size())
            .arg(traces.registryChildren.value("HKCU\\Software").size())
            .arg(traces.registryChildren.value("HKLM\\SOFTWARE").size())
            .arg(traces.registryChildren.value("HKLM\\SOFTWARE\\WOW6432Node").size())
            .arg(t.restart()));

    if (explain)
    {
        say("\n[3b] Giải thích từng thư mục cấp 1 của các gốc quét");
        auto runningIn = [&](const QString& dir) -> QString {
            for (const RunningImage& ri : traces.running)
                if (ri.path.startsWith(dir + "/", Qt::CaseInsensitive))
                    return QDir::toNativeSeparators(ri.path.section('/', -1)) + " (PID " + QString::number(ri.pid) + ")";
            return {};
        };
        const QSet<QString> keysX = registeredKeys(apps);
        const QSet<QString> runKeysX = registeredKeys({}, traces.running);
        for (const Root& r : defaultRoots())
        {
            say(QString("  == %1").arg(QDir::toNativeSeparators(r.path)));
            for (const QString& name : QDir(r.path).entryList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden))
            {
                QString why;
                if (name.startsWith('.') || name.startsWith('{'))
                    why = "bỏ qua (tên đặc biệt)";
                else if (isNeverFolder(name, r.programFiles))
                    why = "thư mục tên đã biết của Windows/công cụ - không bao giờ xét";
                else if (!LeftoverFinder::belongsToInstalled(name, keysX) && !runningIn(r.path + "/" + name).isEmpty())
                    why = QString("đang có tiến trình chạy từ thư mục này (%1) -> ứng dụng chạy thẳng ĐANG DÙNG, không phải ứng dụng đã xóa").arg(runningIn(r.path + "/" + name));
                else if (!LeftoverFinder::belongsToInstalled(name, keysX) && LeftoverFinder::belongsToInstalled(name, runKeysX))
                    why = "tên trùng một tiến trình đang chạy -> dữ liệu của ứng dụng ĐANG DÙNG, không phải phần sót";
                else if (LeftoverFinder::belongsToInstalled(name, keysX))
                {
                    const QString n = LeftoverFinder::normalizeName(name);
                    QString hit;
                    for (const QString& k : keysX)
                        if ((k.size() >= 4 && n.contains(k)) || k.contains(n))
                        {
                            hit = k;
                            break;
                        }
                    why = n.size() < 4 ? QString("tên quá ngắn (<4) - không đủ cơ sở") : QString("khớp ứng dụng đã đăng ký qua khóa \"%1\"").arg(hit);
                }
                else
                    why = "KHÔNG khớp ứng dụng nào đã đăng ký -> xét là ứng dụng sót/chạy thẳng";
                say(QString("     %1 : %2").arg(name, -38).arg(why));
            }
        }
    }

    say("\n[4] Quét thư mục: ứng dụng chạy thẳng + ứng dụng ĐÃ XÓA còn sót tệp...");
    for (const Root& r : roots)
        say(QString("    gốc: %1 (%2)%3").arg(QDir::toNativeSeparators(r.path), r.label, r.programFiles ? " [chương trình]" : ""));
    const FolderScan scan = scanFolders(roots, registeredKeys(apps), traces, stop, protectedDirs, minMb * 1024 * 1024);
    say(QString("    xong %1 ms: %2 ứng dụng chạy thẳng, %3 ứng dụng đã xóa còn sót").arg(t.restart()).arg(scan.unregistered.size()).arg(scan.leftovers.size()));

    say("\n--- Ứng dụng chạy thẳng (không đăng ký gỡ cài đặt) ---");
    for (const InstalledApp& a : scan.unregistered)
        say(QString("    %1 | %2 | %3 | %4 MB | %5%6")
                .arg(a.name, -36)
                .arg(a.version, -12)
                .arg(a.publisher.left(24), -24)
                .arg(a.sizeBytes / 1048576.0, 0, 'f', 1)
                .arg(QDir::toNativeSeparators(a.installLocation))
                .arg(a.running ? QString("  [ĐANG CHẠY: %1]").arg(a.runningImages.join(", ")) : QString()));

    say("\n--- ỨNG DỤNG ĐÃ XÓA - còn sót tệp (lớn nhất trước) ---");
    int n = 0;
    for (const LeftoverApp& l : scan.leftovers)
    {
        if (++n > 60)
        {
            say(QString("    ... còn %1 mục nữa").arg(scan.leftovers.size() - 60));
            break;
        }
        say("");
        say(describe(l));
    }
    return 0;
}
