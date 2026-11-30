#include "AppInventory.h"

#include "FsSafety.h"
#include "LeftoverFinder.h"

#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSettings>

#include <algorithm>
#include <string>
#include <vector>

#include <windows.h>
#include <shlwapi.h>

namespace AppInventory
{
namespace
{
QString fmtBytes(qint64 bytes)
{
    constexpr double KB = 1024.0, MB = KB * 1024, GB = MB * 1024;
    const double b = static_cast<double>(bytes);
    if (b >= GB)
        return QString::number(b / GB, 'f', 2) + " GB";
    if (b >= MB)
        return QString::number(b / MB, 'f', 1) + " MB";
    if (b >= KB)
        return QString::number(b / KB, 'f', 0) + " KB";
    return QString::number(bytes) + " B";
}

QString fileTimeDate(qint64 ft)
{
    if (ft <= 0)
        return {};
    return QDateTime::fromMSecsSinceEpoch(ft / 10000 - 11644473600000LL).toString(QStringLiteral("yyyy-MM-dd"));
}

QString cleanDir(QString s)
{
    s = s.trimmed();
    if (s.size() >= 2 && s.startsWith(QLatin1Char('"')) && s.endsWith(QLatin1Char('"')))
        s = s.mid(1, s.size() - 2);
    s = QDir::fromNativeSeparators(s.trimmed());
    while (s.size() > 3 && s.endsWith(QLatin1Char('/')))
        s.chop(1);
    if (s.isEmpty())
        return {};
    return QDir::cleanPath(s);
}

bool isDriveRoot(const QString& p)
{
    return p.size() <= 3 && p.size() >= 2 && p.at(1) == QLatin1Char(':');
}

QString parentDir(const QString& filePath)
{
    const int i = filePath.lastIndexOf(QLatin1Char('/'));
    return i > 0 ? filePath.left(i) : QString();
}

bool startsWithDir(const QString& path, const QString& dir)
{
    if (dir.isEmpty())
        return false;
    return path.size() > dir.size() && path.startsWith(dir, Qt::CaseInsensitive) && path.at(dir.size()) == QLatin1Char('/');
}

// Thư mục cài của một mục registry: InstallLocation; nếu thiếu thì thư mục của DisplayIcon rồi của tệp gỡ cài đặt (bỏ MsiExec/thư mục chung).
QString resolveLocation(const QString& installLocation, const QString& exePath, const QString& uninstallString, const QString& windowsDir)
{
    QString loc = cleanDir(installLocation);
    // Một số ứng dụng khai InstallLocation là CHÍNH TỆP chạy (vd Google Drive): lấy thư mục chứa nó.
    if (!loc.isEmpty() && QFileInfo(loc).isFile())
        loc = parentDir(loc);
    if (!loc.isEmpty() && !isDriveRoot(loc))
        return loc;
    auto fromExe = [&](const QString& exe) -> QString {
        if (exe.isEmpty())
            return {};
        const QString dir = parentDir(exe);
        if (dir.isEmpty() || isDriveRoot(dir))
            return {};
        if (!windowsDir.isEmpty() && (dir.compare(windowsDir, Qt::CaseInsensitive) == 0 || startsWithDir(dir, windowsDir)))
            return {};
        if (dir.contains(QLatin1String("/Common Files"), Qt::CaseInsensitive) || dir.contains(QLatin1String("/Installer"), Qt::CaseInsensitive) ||
            dir.contains(QLatin1String("/Package Cache"), Qt::CaseInsensitive)) // bộ cài nhóm (bootstrapper) giữ bản gỡ ở đây, KHÔNG phải thư mục cài
            return {};
        return dir;
    };
    loc = fromExe(exePath);
    if (loc.isEmpty())
        loc = fromExe(exePathFromCommand(uninstallString));
    return loc;
}

struct RegHive
{
    const char* path;
    QSettings::Format format;
    Source source;
    const char* prefix; // hiển thị
};
} // namespace

// ============================== Hàm thuần ==============================

QString parseInstallDate(const QString& raw)
{
    const QString s = raw.trimmed();
    static const QRegularExpression re(QStringLiteral("^(\\d{4})(\\d{2})(\\d{2})$"));
    const auto m = re.match(s);
    if (!m.hasMatch())
        return {};
    const QDate d(m.captured(1).toInt(), m.captured(2).toInt(), m.captured(3).toInt());
    return d.isValid() ? d.toString(QStringLiteral("yyyy-MM-dd")) : QString();
}

QString exePathFromCommand(const QString& command)
{
    QString s = command.trimmed();
    if (s.isEmpty())
        return {};
    QString path;
    if (s.startsWith(QLatin1Char('"')))
    {
        const int end = s.indexOf(QLatin1Char('"'), 1);
        if (end < 0)
            return {};
        path = s.mid(1, end - 1);
    }
    else
    {
        const int i = s.indexOf(QLatin1String(".exe"), 0, Qt::CaseInsensitive);
        if (i < 0)
            return {};
        path = s.left(i + 4);
    }
    static const QRegularExpression iconIndex(QStringLiteral(",\\s*-?\\d+\\s*$"));
    path.remove(iconIndex); // "x.exe,0" (chỉ số biểu tượng) - cách ghi của DisplayIcon
    path = path.trimmed();
    if (!path.endsWith(QLatin1String(".exe"), Qt::CaseInsensitive))
        return {};
    return QDir::fromNativeSeparators(path);
}

bool isUpdateEntry(const QString& name, const QString& keyName, const QString& parentKey)
{
    if (!parentKey.trimmed().isEmpty())
        return true;
    static const QRegularExpression kb(QStringLiteral("^KB\\d{6,}$"), QRegularExpression::CaseInsensitiveOption);
    if (kb.match(keyName).hasMatch())
        return true;
    static const QRegularExpression upd(QStringLiteral("^(security update|update|hotfix|cumulative update|service pack)\\b.*\\bKB\\d{6,}"),
                                        QRegularExpression::CaseInsensitiveOption);
    return upd.match(name).hasMatch() || name.contains(QRegularExpression(QStringLiteral("\\(KB\\d{6,}\\)")));
}

QString storeDisplayName(const QString& displayNameValue, const QString& packageFullName)
{
    const QString dn = displayNameValue.trimmed();
    if (!dn.isEmpty() && !dn.startsWith(QLatin1Char('@')) && !dn.startsWith(QLatin1String("ms-resource"), Qt::CaseInsensitive) &&
        !dn.contains(QLatin1String("?ms-resource")))
        return dn;
    return packageFullName.section(QLatin1Char('_'), 0, 0);
}

bool isStoreSystemPackage(const QString& packageFullName, const QString& rootFolder)
{
    const QString name = packageFullName.section(QLatin1Char('_'), 0, 0);
    static const QRegularExpression guid(QStringLiteral("^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$"),
                                         QRegularExpression::CaseInsensitiveOption);
    if (guid.match(name).hasMatch())
        return true;
    const QString low = name.toLower();
    for (const char* prefix : {"microsoft.windows.", "windows.", "microsoftwindows.", "microsoft.aad.", "microsoft.accountscontrol", "microsoft.lockapp",
                               "microsoft.vclibs", "microsoft.net.", "microsoft.ui.xaml", "microsoft.windowsappruntime", "microsoft.directx",
                               "microsoft.services.store.engagement", "microsoft.xboxgamecallableui", "microsoft.bioenrollment", "microsoft.creddialoghost",
                               "microsoft.ecapp", "microsoft.asynctextservice", "microsoft.win32webviewhost", "microsoft.people", "microsoft.sechealthui",
                               "nvidiacorp."})
        if (low.startsWith(QLatin1String(prefix)))
            return true;
    const QString root = QDir::fromNativeSeparators(rootFolder);
    return root.contains(QLatin1String("/Windows/SystemApps"), Qt::CaseInsensitive) || root.contains(QLatin1String("/Windows/ImmersiveControlPanel"), Qt::CaseInsensitive);
}

bool isUninstallerName(const QString& fileName)
{
    static const QRegularExpression re(QStringLiteral("^(unins\\d*|uninstall.*|uninst|uninstaller.*|remove.*)\\.exe$"), QRegularExpression::CaseInsensitiveOption);
    return re.match(fileName).hasMatch();
}

ExeIdentity pickIdentity(const QList<ExeIdentity>& identities)
{
    QHash<QString, int> counts;
    QHash<QString, ExeIdentity> byKey;
    for (const ExeIdentity& id : identities)
    {
        if (!id.valid())
            continue;
        const QString display = !id.productName.isEmpty() ? id.productName : id.fileDescription;
        const QString key = LeftoverFinder::normalizeName(display);
        if (key.isEmpty())
            continue;
        ++counts[key];
        if (!byKey.contains(key) || (byKey[key].companyName.isEmpty() && !id.companyName.isEmpty()))
            byKey[key] = id;
    }
    QString best;
    int bestCount = 0;
    for (auto it = counts.constBegin(); it != counts.constEnd(); ++it)
    {
        // Ưu tiên nhận diện KHÔNG phải của Windows (một thư mục lẫn tệp "Microsoft Windows Operating System" thì lấy tên ứng dụng thật).
        const bool generic = byKey[it.key()].productName.contains(QLatin1String("Operating System"), Qt::CaseInsensitive);
        const int score = it.value() * 2 + (generic ? 0 : 1);
        if (score > bestCount)
        {
            bestCount = score;
            best = it.key();
        }
    }
    ExeIdentity out = best.isEmpty() ? ExeIdentity{} : byKey[best];
    if (out.productName.isEmpty())
        out.productName = out.fileDescription;
    return out;
}

QString sourceLabel(Source s)
{
    switch (s)
    {
    case Source::MachineRegistry: return QStringLiteral("Windows (toàn máy)");
    case Source::MachineRegistry32: return QStringLiteral("Windows (toàn máy, 32-bit)");
    case Source::UserRegistry: return QStringLiteral("Người dùng hiện tại");
    case Source::Store: return QStringLiteral("Microsoft Store");
    case Source::Unregistered: return QStringLiteral("Chạy thẳng (không đăng ký gỡ cài đặt)");
    }
    return {};
}

QString statusLabel(Status s)
{
    switch (s)
    {
    case Status::Installed: return QStringLiteral("Đang cài");
    case Status::BrokenEntry: return QStringLiteral("Mục gỡ cài đặt hỏng");
    case Status::Unregistered: return QStringLiteral("Chạy thẳng");
    }
    return {};
}

qint64 LeftoverApp::sizeBytes() const
{
    qint64 t = 0;
    for (const LeftoverFolder& f : folders)
        t += f.sizeBytes;
    return t;
}

int LeftoverApp::fileCount() const
{
    int t = 0;
    for (const LeftoverFolder& f : folders)
        t += f.fileCount;
    return t;
}

qint64 LeftoverApp::newestWriteTime() const
{
    qint64 t = 0;
    for (const LeftoverFolder& f : folders)
        t = std::max(t, f.newestWriteTime);
    return t;
}

int LeftoverApp::exeCount() const
{
    int t = 0;
    for (const LeftoverFolder& f : folders)
        t += f.exeCount;
    return t;
}

QString describe(const InstalledApp& a)
{
    QStringList l;
    l << QStringLiteral("%1  [%2]").arg(a.name, statusLabel(a.status));
    if (!a.publisher.isEmpty())
        l << QStringLiteral("Nhà phát hành: %1").arg(a.publisher);
    if (!a.version.isEmpty())
        l << QStringLiteral("Phiên bản: %1").arg(a.version);
    if (!a.installDate.isEmpty())
        l << QStringLiteral("Ngày %1: %2").arg(a.source == Source::Unregistered ? QStringLiteral("tạo thư mục") : QStringLiteral("cài"), a.installDate);
    if (a.sizeBytes > 0)
        l << QStringLiteral("Dung lượng: %1 (%2)").arg(fmtBytes(a.sizeBytes), a.sizeMeasured ? QStringLiteral("đo thật trên đĩa") : QStringLiteral("theo khai báo của ứng dụng"));
    if (!a.installLocation.isEmpty())
        l << QStringLiteral("Vị trí: %1").arg(QDir::toNativeSeparators(a.installLocation));
    if (!a.exePath.isEmpty())
        l << QStringLiteral("Tệp chạy: %1").arg(QDir::toNativeSeparators(a.exePath));
    l << QStringLiteral("Nguồn: %1").arg(sourceLabel(a.source));
    if (!a.registryKey.isEmpty())
        l << QStringLiteral("Khóa registry: %1").arg(a.registryKey);
    if (!a.uninstallString.isEmpty())
        l << QStringLiteral("Lệnh gỡ cài đặt: %1").arg(a.uninstallString);
    if (!a.note.isEmpty())
        l << QStringLiteral("⚠ %1").arg(a.note);
    return l.join(QLatin1Char('\n'));
}

QString describe(const LeftoverApp& a)
{
    static const char* conf[] = {"thấp - chỉ dựa tên thư mục", "vừa", "cao - nhiều bằng chứng độc lập"};
    QStringList l;
    l << QStringLiteral("%1  [ĐÃ XÓA - còn sót %2 / %3 tệp]").arg(a.name, fmtBytes(a.sizeBytes())).arg(a.fileCount());
    if (!a.publisher.isEmpty())
        l << QStringLiteral("Nhà phát hành: %1").arg(a.publisher);
    if (!a.version.isEmpty())
        l << QStringLiteral("Phiên bản (theo tệp còn lại): %1").arg(a.version);
    l << QStringLiteral("Nhận diện bằng: %1 (độ tin cậy: %2)").arg(a.identifiedBy, QString::fromUtf8(conf[std::clamp(a.confidence, 0, 2)]));
    l << QStringLiteral("Các nơi còn tệp của ứng dụng này:");
    for (const LeftoverFolder& f : a.folders)
        l << QStringLiteral("  • %1\n      %2 · %3 · %4 tệp%5 · sửa lần cuối %6")
                 .arg(QDir::toNativeSeparators(f.path), f.where, fmtBytes(f.sizeBytes))
                 .arg(f.fileCount)
                 .arg(f.exeCount > 0 ? QStringLiteral(" (%1 tệp chạy)").arg(f.exeCount) : QString(), fileTimeDate(f.newestWriteTime));
    if (!a.evidence.isEmpty())
    {
        l << QStringLiteral("Vì sao biết đây là của ứng dụng này / từ đâu ra:");
        for (const QString& e : a.evidence)
            l << QStringLiteral("  • %1").arg(e);
    }
    return l.join(QLatin1Char('\n'));
}

bool isNeverFolder(const QString& folderName, bool /*programFilesRoot*/)
{
    if (LeftoverFinder::isNeverCandidate(folderName))
        return true;
    static const QSet<QString> extra = [] {
        const QStringList names{
            "Common Files", "Windows NT", "Windows Defender", "Windows Defender Advanced Threat Protection", "WindowsApps", "ModifiableWindowsApps",
            "Internet Explorer", "Reference Assemblies", "MSBuild", "dotnet", "WindowsPowerShell", "PowerShell", "Windows Mail", "Windows Media Player",
            "Windows Photo Viewer", "Windows Portable Devices", "Windows Sidebar", "Windows Multimedia Platform", "Uninstall Information",
            "Microsoft Update Health Tools", "Microsoft.NET", "USOPrivate", "USOShared", "ssh", "regid.1991-06.com.microsoft", "Desktop", "Documents",
            "Start Menu", "Templates", "WindowsHolographicDevices", "Windows Kits", "WSL", "Edge", "EdgeWebView", "EdgeCore", "EdgeUpdate", "Microsoft Edge",
            "Microsoft OneDrive", "OneDrive", "Packages", "Programs", "Temp", "Low", "LocalLow", "Roaming", "Local", "Application Data", "IconCache",
            "CrashDumps", "D3DSCache", "PeerDistRepub", "Publishers", "Comms", "MicrosoftEdge", "Microsoft Help", "VirtualStore"};
        QSet<QString> s;
        for (const QString& n : names)
            s.insert(n.toLower());
        return s;
    }();
    return extra.contains(folderName.toLower());
}

// ============================== Đọc máy thật ==============================

ExeIdentity readExeIdentity(const QString& path)
{
    const std::wstring w = QDir::toNativeSeparators(path).toStdWString();
    DWORD handle = 0;
    const DWORD size = GetFileVersionInfoSizeW(w.c_str(), &handle);
    if (size == 0)
        return {};
    QByteArray buf(static_cast<int>(size), '\0');
    if (!GetFileVersionInfoW(w.c_str(), 0, size, buf.data()))
        return {};

    struct LangCp
    {
        WORD lang;
        WORD cp;
    };
    QList<QPair<WORD, WORD>> subs;
    LangCp* tr = nullptr;
    UINT len = 0;
    if (VerQueryValueW(buf.data(), L"\\VarFileInfo\\Translation", reinterpret_cast<LPVOID*>(&tr), &len) && tr && len >= sizeof(LangCp))
        subs.append({tr[0].lang, tr[0].cp});
    subs.append({0x0409, 0x04B0});
    subs.append({0x0409, 0x04E4});
    subs.append({0x0000, 0x04B0});

    auto query = [&](const wchar_t* name) -> QString {
        for (const auto& sc : subs)
        {
            wchar_t q[128];
            _snwprintf(q, 127, L"\\StringFileInfo\\%04x%04x\\%ls", static_cast<unsigned>(sc.first), static_cast<unsigned>(sc.second), name);
            q[127] = L'\0';
            wchar_t* val = nullptr;
            UINT vlen = 0;
            if (VerQueryValueW(buf.data(), q, reinterpret_cast<LPVOID*>(&val), &vlen) && val && vlen > 1)
            {
                const QString s = QString::fromWCharArray(val).trimmed();
                if (!s.isEmpty())
                    return s;
            }
        }
        return {};
    };
    ExeIdentity id;
    id.productName = query(L"ProductName");
    id.companyName = query(L"CompanyName");
    id.fileDescription = query(L"FileDescription");
    id.version = query(L"ProductVersion");
    if (id.version.isEmpty())
        id.version = query(L"FileVersion");
    return id;
}

QList<InstalledApp> listInstalled(const QString& localAppData)
{
    Q_UNUSED(localAppData);
    QList<InstalledApp> out;
    const QString windowsDir = FsSafety::windowsDirectory();
    const RegHive hives[] = {
        {"HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall", QSettings::Registry64Format, Source::MachineRegistry,
         "HKLM\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\"},
        {"HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall", QSettings::Registry32Format, Source::MachineRegistry32,
         "HKLM\\SOFTWARE\\WOW6432Node\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\"},
        {"HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall", QSettings::NativeFormat, Source::UserRegistry,
         "HKCU\\Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\"},
    };
    QSet<QString> seen; // cùng ứng dụng thường có ở cả 64-bit và 32-bit view
    for (const RegHive& hive : hives)
    {
        QSettings reg(QString::fromLatin1(hive.path), hive.format);
        for (const QString& key : reg.childGroups())
        {
            reg.beginGroup(key);
            InstalledApp a;
            a.name = reg.value("DisplayName").toString().trimmed();
            if (a.name.isEmpty())
            {
                reg.endGroup();
                continue; // Control Panel cũng ẩn mục không có tên hiển thị
            }
            a.publisher = reg.value("Publisher").toString().trimmed();
            a.version = reg.value("DisplayVersion").toString().trimmed();
            a.installDate = parseInstallDate(reg.value("InstallDate").toString());
            a.exePath = exePathFromCommand(reg.value("DisplayIcon").toString());
            a.uninstallString = reg.value("UninstallString").toString().trimmed();
            if (a.uninstallString.isEmpty())
                a.uninstallString = reg.value("QuietUninstallString").toString().trimmed();
            const qint64 kb = reg.value("EstimatedSize").toLongLong();
            a.sizeBytes = kb > 0 ? kb * 1024 : 0;
            a.systemComponent = reg.value("SystemComponent").toInt() == 1;
            a.isUpdate = isUpdateEntry(a.name, key, reg.value("ParentKeyName").toString());
            const QString rawLocation = reg.value("InstallLocation").toString();
            reg.endGroup();

            a.source = hive.source;
            a.registryKey = QString::fromLatin1(hive.prefix) + key;
            a.id = a.registryKey;
            a.installLocation = resolveLocation(rawLocation, a.exePath, a.uninstallString, windowsDir);

            // Mục "hỏng": thư mục cài / tệp gỡ cài đặt / tệp chạy khai báo mà không còn trên đĩa.
            const QString uninstExe = exePathFromCommand(a.uninstallString);
            const bool uninstIsMsi = a.uninstallString.contains(QLatin1String("msiexec"), Qt::CaseInsensitive);
            auto inWindows = [&](const QString& p) { return !windowsDir.isEmpty() && startsWithDir(p, windowsDir); };
            if (!a.installLocation.isEmpty() && !FsSafety::existsNoFollow(a.installLocation))
            {
                a.status = Status::BrokenEntry;
                a.note = QStringLiteral("Thư mục cài đặt %1 không còn - ứng dụng đã bị xóa thủ công, mục này chỉ là dấu vết còn trong danh sách gỡ cài đặt.")
                             .arg(QDir::toNativeSeparators(a.installLocation));
            }
            else if (!uninstIsMsi && !uninstExe.isEmpty() && !inWindows(uninstExe) && !FsSafety::existsNoFollow(uninstExe))
            {
                if (a.installLocation.isEmpty())
                {
                    // Không biết ứng dụng nằm đâu mà bộ gỡ cũng mất: chỉ còn dấu vết trong danh sách.
                    a.status = Status::BrokenEntry;
                    a.note = QStringLiteral("Tệp gỡ cài đặt %1 không còn - ứng dụng đã bị xóa thủ công (hoặc gỡ dở).").arg(QDir::toNativeSeparators(uninstExe));
                }
                else
                {
                    // Thư mục ứng dụng VẪN CÒN, chỉ mất bộ gỡ (vd bộ cài nhóm đã bị dọn khỏi Package Cache): ứng dụng chưa bị xóa, nhưng nút "Gỡ cài đặt" của
                    // Windows sẽ lỗi.
                    a.note = QStringLiteral("Tệp gỡ cài đặt %1 không còn nên nút \"Gỡ cài đặt\" của Windows sẽ báo lỗi (ứng dụng vẫn còn trên đĩa).")
                                 .arg(QDir::toNativeSeparators(uninstExe));
                }
            }
            else if (a.installLocation.isEmpty() && !a.exePath.isEmpty() && !inWindows(a.exePath) && !FsSafety::existsNoFollow(a.exePath))
            {
                a.status = Status::BrokenEntry;
                a.note = QStringLiteral("Tệp chạy %1 không còn - ứng dụng đã bị xóa thủ công.").arg(QDir::toNativeSeparators(a.exePath));
            }

            // 64-bit view và 32-bit view có thể cùng khai một ứng dụng: gộp theo tên + phiên bản + nhà phát hành.
            const QString dedupe = (a.name + QLatin1Char('|') + a.version + QLatin1Char('|') + a.publisher).toLower();
            if (hive.source != Source::UserRegistry && seen.contains(dedupe))
                continue;
            seen.insert(dedupe);
            out << a;
        }
    }

    // Ứng dụng Microsoft Store (gói của người dùng hiện tại).
    QSettings pk(QStringLiteral("HKEY_CURRENT_USER\\Software\\Classes\\Local Settings\\Software\\Microsoft\\Windows\\CurrentVersion\\AppModel\\Repository\\Packages"),
                 QSettings::NativeFormat);
    QSet<QString> seenPkg;
    for (const QString& full : pk.childGroups())
    {
        const QStringList parts = full.split(QLatin1Char('_'), Qt::KeepEmptyParts);
        if (parts.size() < 5 || !parts.at(3).isEmpty())
            continue; // gói tài nguyên (ngôn ngữ/tỉ lệ) - không phải ứng dụng riêng
        const QString dedupe = (parts.at(0) + QLatin1Char('|') + parts.at(1)).toLower();
        if (seenPkg.contains(dedupe))
            continue;
        seenPkg.insert(dedupe);
        pk.beginGroup(full);
        QString displayName = pk.value("DisplayName").toString();
        const QString root = QDir::fromNativeSeparators(pk.value("PackageRootFolder").toString());
        pk.endGroup();
        InstalledApp a;
        a.source = Source::Store;
        a.systemComponent = isStoreSystemPackage(full, root);
        // Tên hiển thị thường là tham chiếu tài nguyên "@{gói?ms-resource://...}" - nhờ Windows đổi ra tên thật (chỉ cho ứng dụng không phải thành phần hệ thống).
        if (!a.systemComponent && displayName.startsWith(QLatin1Char('@')))
        {
            const std::wstring w = displayName.toStdWString();
            wchar_t buf[512] = {};
            if (SUCCEEDED(SHLoadIndirectString(w.c_str(), buf, 512, nullptr)))
            {
                const QString resolved = QString::fromWCharArray(buf).trimmed();
                if (!resolved.isEmpty() && !resolved.startsWith(QLatin1Char('@')))
                    displayName = resolved;
            }
        }
        a.name = storeDisplayName(displayName, full);
        a.version = parts.at(1);
        a.publisher = parts.at(0).section(QLatin1Char('.'), 0, 0);
        a.installLocation = root;
        a.registryKey = QStringLiteral("HKCU\\Software\\Classes\\Local Settings\\Software\\Microsoft\\Windows\\CurrentVersion\\AppModel\\Repository\\Packages\\") + full;
        a.id = QStringLiteral("store:") + full;
        out << a;
    }
    return out;
}

void measureSizes(QList<InstalledApp>& apps, const std::atomic_bool& stopFlag, const QStringList& protectedDirs, const std::function<void(int, qint64)>& onMeasured)
{
    QHash<QString, qint64> cache; // nhiều mục cùng thư mục cài -> đo một lần
    for (int i = 0; i < apps.size(); ++i)
    {
        if (stopFlag.load())
            return;
        InstalledApp& a = apps[i];
        if (a.source == Source::Store || a.status == Status::BrokenEntry || a.installLocation.isEmpty() || a.sizeMeasured)
            continue;
        if (!FsSafety::unsafeCleanupRootReason(a.installLocation, protectedDirs).isEmpty())
            continue; // gốc ổ / thư mục hệ thống quá rộng: không thể quy cho một ứng dụng
        const QString key = a.installLocation.toLower();
        qint64 total = 0;
        if (cache.contains(key))
            total = cache.value(key);
        else
        {
            FsSafety::walkFiles(a.installLocation, stopFlag, [&](const FsSafety::WalkEntry& e) {
                if (!e.cloudOnly())
                    total += e.sizeBytes;
            });
            if (stopFlag.load())
                return;
            cache.insert(key, total);
        }
        if (total > 0)
        {
            a.sizeBytes = total;
            a.sizeMeasured = true;
            if (onMeasured)
                onMeasured(i, total);
        }
    }
}

QSet<QString> registeredKeys(const QList<InstalledApp>& apps)
{
    QStringList raw;
    for (const InstalledApp& a : apps)
    {
        raw << a.name << a.publisher;
        if (a.source == Source::Store)
            raw << a.name.section(QLatin1Char('.'), -1);
        else if (a.source != Source::Unregistered)
            raw << a.registryKey.section(QLatin1Char('\\'), -1);
        if (!a.installLocation.isEmpty())
            raw << a.installLocation.section(QLatin1Char('/'), -1);
        if (!a.exePath.isEmpty())
            raw << QFileInfo(a.exePath).completeBaseName();
    }
    return LeftoverFinder::nameKeys(raw);
}

QList<Root> defaultRoots()
{
    QList<Root> roots;
    auto add = [&](const QString& path, const QString& label, bool pf) {
        const QString p = cleanDir(path);
        if (p.isEmpty() || !QDir(p).exists())
            return;
        for (const Root& r : roots)
            if (r.path.compare(p, Qt::CaseInsensitive) == 0)
                return;
        roots.append({p, label, pf});
    };
    const QString local = qEnvironmentVariable("LOCALAPPDATA");
    add(qEnvironmentVariable("ProgramFiles"), QStringLiteral("Program Files"), true);
    add(qEnvironmentVariable("ProgramFiles(x86)"), QStringLiteral("Program Files (x86)"), true);
    if (!local.isEmpty())
        add(local + "/Programs", QStringLiteral("AppData\\Local\\Programs"), true);
    add(local, QStringLiteral("AppData\\Local"), false);
    add(qEnvironmentVariable("APPDATA"), QStringLiteral("AppData\\Roaming"), false);
    if (!local.isEmpty())
        add(QDir::fromNativeSeparators(local) + "/../LocalLow", QStringLiteral("AppData\\LocalLow"), false);
    add(qEnvironmentVariable("ProgramData"), QStringLiteral("ProgramData"), false);
    return roots;
}

Traces collectTraces()
{
    Traces t;
    // MuiCache: tên giá trị là "<đường dẫn tệp chạy>.FriendlyAppName" / ".ApplicationCompany" - tên chứa dấu '\' nên QSettings (coi '\' là dấu phân cấp)
    // không đọc được; dùng thẳng API registry.
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Classes\\Local Settings\\Software\\Microsoft\\Windows\\Shell\\MuiCache", 0, KEY_READ, &key) == ERROR_SUCCESS)
    {
        std::wstring name(32768, L'\0');
        std::vector<BYTE> data(8192);
        for (DWORD index = 0;; ++index)
        {
            DWORD nameLen = static_cast<DWORD>(name.size());
            DWORD dataLen = static_cast<DWORD>(data.size());
            DWORD type = 0;
            const LONG rc = RegEnumValueW(key, index, name.data(), &nameLen, nullptr, &type, data.data(), &dataLen);
            if (rc == ERROR_NO_MORE_ITEMS)
                break;
            if (rc == ERROR_MORE_DATA)
            {
                data.resize(dataLen + 2);
                --index; // thử lại đúng mục này với bộ đệm lớn hơn
                continue;
            }
            if (rc != ERROR_SUCCESS || type != REG_SZ)
                continue;
            const QString n = QString::fromWCharArray(name.c_str(), static_cast<int>(nameLen));
            const QString v = QString::fromWCharArray(reinterpret_cast<const wchar_t*>(data.data()), static_cast<int>(dataLen / 2)).trimmed();
            const QString value = v.section(QChar(0), 0, 0);
            if (value.isEmpty())
                continue;
            static const QString fn = QStringLiteral(".FriendlyAppName"), co = QStringLiteral(".ApplicationCompany");
            if (n.endsWith(fn, Qt::CaseInsensitive))
                t.muiName.insert(QDir::fromNativeSeparators(n.left(n.size() - fn.size())).toLower(), value);
            else if (n.endsWith(co, Qt::CaseInsensitive))
                t.muiCompany.insert(QDir::fromNativeSeparators(n.left(n.size() - co.size())).toLower(), value);
        }
        RegCloseKey(key);
    }

    // Lối tắt Start Menu (toàn máy + người dùng).
    for (const QString& base : {qEnvironmentVariable("ProgramData") + "/Microsoft/Windows/Start Menu/Programs",
                                qEnvironmentVariable("APPDATA") + "/Microsoft/Windows/Start Menu/Programs"})
    {
        if (base.startsWith('/') || !QDir(base).exists())
            continue;
        QDirIterator it(base, {QStringLiteral("*.lnk")}, QDir::Files, QDirIterator::Subdirectories);
        while (it.hasNext())
        {
            const QString lnk = it.next();
            const QString target = QDir::fromNativeSeparators(QFileInfo(lnk).symLinkTarget());
            if (!target.isEmpty())
                t.shortcuts.append({lnk, target});
        }
    }

    // Khóa registry con của Software: dấu vết cùng tên thư mục (ứng dụng gỡ dở thường để lại).
    auto children = [&](const QString& path, QSettings::Format fmt, const QString& label) {
        QSettings reg(path, fmt);
        QStringList names;
        for (const QString& g : reg.childGroups())
            names << g.toLower();
        t.registryChildren.insert(label, names);
    };
    children(QStringLiteral("HKEY_CURRENT_USER\\Software"), QSettings::NativeFormat, QStringLiteral("HKCU\\Software"));
    children(QStringLiteral("HKEY_LOCAL_MACHINE\\SOFTWARE"), QSettings::Registry64Format, QStringLiteral("HKLM\\SOFTWARE"));
    children(QStringLiteral("HKEY_LOCAL_MACHINE\\SOFTWARE\\WOW6432Node"), QSettings::Registry64Format, QStringLiteral("HKLM\\SOFTWARE\\WOW6432Node"));
    return t;
}

namespace
{
struct FolderStats
{
    qint64 size{0};
    int files{0};
    qint64 newest{0};
    int exeCount{0};
    QStringList exes; // vài tệp chạy (không phải bộ gỡ) để đọc VERSIONINFO
    QString uninstaller;
};

FolderStats statFolder(const QString& dir, qint64 dirWriteTime, const std::atomic_bool& stopFlag)
{
    FolderStats s;
    s.newest = dirWriteTime;
    QStringList allExes;
    FsSafety::walkFiles(dir, stopFlag, [&](const FsSafety::WalkEntry& e) {
        if (e.cloudOnly())
            return;
        s.size += e.sizeBytes;
        ++s.files;
        s.newest = std::max(s.newest, e.lastWriteTime);
        if (e.path.endsWith(QLatin1String(".exe"), Qt::CaseInsensitive))
        {
            ++s.exeCount;
            const QString file = e.path.section(QLatin1Char('/'), -1);
            if (isUninstallerName(file))
            {
                if (s.uninstaller.isEmpty())
                    s.uninstaller = e.path;
            }
            else if (allExes.size() < 64)
                allExes << e.path;
        }
    });
    // Ưu tiên tệp chạy nông nhất (tệp chính thường ở gốc thư mục cài).
    std::stable_sort(allExes.begin(), allExes.end(), [](const QString& a, const QString& b) { return a.count(QLatin1Char('/')) < b.count(QLatin1Char('/')); });
    s.exes = allExes.mid(0, 6);
    return s;
}

QString dirLower(const QString& p)
{
    return QDir::fromNativeSeparators(p).toLower();
}
} // namespace

FolderScan scanFolders(const QList<Root>& roots, const QSet<QString>& registeredKeysIn, const Traces& traces, const std::atomic_bool& stopFlag,
                       const QStringList& protectedDirs, qint64 minSizeBytes, const std::function<void(const QString&)>& progress)
{
    FolderScan result;
    QSet<QString> keys = registeredKeysIn;

    struct Group
    {
        LeftoverApp app;
        QList<ExeIdentity> identities;
        QString folderName;
        QStringList exeSamples;
    };
    QHash<QString, Group> groups; // theo tên thư mục đã chuẩn hóa
    QStringList groupOrder;

    // Gốc "Program Files"-like trước: thư mục có tệp chạy là ứng dụng cài thủ công và phải được tính là "đang có" trước khi xét AppData.
    QList<Root> ordered;
    for (const Root& r : roots)
        if (r.programFiles)
            ordered << r;
    for (const Root& r : roots)
        if (!r.programFiles)
            ordered << r;

    for (const Root& root : ordered)
    {
        if (root.path.isEmpty())
            continue;
        const QStringList names = QDir(root.path).entryList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden);
        for (const QString& name : names)
        {
            if (stopFlag.load())
                return result;
            if (name.startsWith(QLatin1Char('.')) || name.startsWith(QLatin1Char('{')) || isNeverFolder(name, root.programFiles))
                continue;
            const QString dir = QDir::cleanPath(root.path + QLatin1Char('/') + name);
            const FsSafety::RawInfo info = FsSafety::rawInfo(dir);
            if (!info.exists || !info.isDir || info.isLink || (info.attributes & 0x4u))
                continue;
            if (LeftoverFinder::belongsToInstalled(name, keys))
                continue;
            if (!FsSafety::unsafeCleanupRootReason(dir, protectedDirs).isEmpty())
                continue;
            if (progress)
                progress(dir);

            const FolderStats st = statFolder(dir, info.lastWriteTime, stopFlag);
            if (stopFlag.load())
                return result;

            QList<ExeIdentity> identities;
            for (const QString& exe : st.exes)
                identities << readExeIdentity(exe);

            if (root.programFiles && st.exeCount > 0)
            {
                // Ứng dụng chạy thẳng/cài thủ công: thư mục có tệp chạy nhưng không khớp mục gỡ cài đặt nào.
                const ExeIdentity id = pickIdentity(identities);
                InstalledApp a;
                a.id = QStringLiteral("path:") + dir;
                a.name = id.productName.isEmpty() ? name : id.productName;
                a.publisher = id.companyName;
                a.version = id.version;
                a.installLocation = dir;
                a.exePath = st.exes.isEmpty() ? QString() : st.exes.first();
                a.source = Source::Unregistered;
                a.status = Status::Unregistered;
                a.sizeBytes = st.size;
                a.sizeMeasured = true;
                a.installDate = fileTimeDate(info.creationTime);
                a.note = QStringLiteral("Không có mục gỡ cài đặt (cài thủ công / bản chạy thẳng). Thư mục: %1").arg(QDir::toNativeSeparators(dir));
                // Thành phần của chính Windows không đăng ký gỡ cài đặt (vd RUXIM của Windows Update): ẩn mặc định như thành phần hệ thống.
                if (id.productName.contains(QLatin1String("Operating System"), Qt::CaseInsensitive) && id.companyName.contains(QLatin1String("Microsoft"), Qt::CaseInsensitive))
                    a.systemComponent = true;
                result.unregistered << a;
                // Dữ liệu AppData cùng tên của nó là "đang dùng", không phải phần sót.
                for (const QString& k : LeftoverFinder::nameKeys({name, a.name, a.publisher}))
                    keys.insert(k);
                continue;
            }

            if (st.size < minSizeBytes)
                continue;

            LeftoverFolder lf;
            lf.path = dir;
            lf.where = root.label;
            lf.sizeBytes = st.size;
            lf.fileCount = st.files;
            lf.newestWriteTime = st.newest;
            lf.exeCount = st.exeCount;

            const QString gkey = LeftoverFinder::normalizeName(name);
            if (!groups.contains(gkey))
            {
                groupOrder << gkey;
                groups[gkey].folderName = name;
            }
            Group& g = groups[gkey];
            g.app.folders << lf;
            g.identities << identities;
            for (const QString& exe : st.exes)
                g.exeSamples << exe;
            if (g.app.uninstaller.isEmpty() && !st.uninstaller.isEmpty())
                g.app.uninstaller = st.uninstaller;

            const QString dl = dirLower(dir);
            // MuiCache: Windows từng ghi nhớ tệp chạy nằm trong thư mục này.
            for (auto it = traces.muiName.constBegin(); it != traces.muiName.constEnd(); ++it)
                if (startsWithDir(it.key(), dl))
                {
                    g.app.evidence << QStringLiteral("Windows từng chạy %1 (MuiCache): tên ứng dụng \"%2\"%3.")
                                          .arg(QDir::toNativeSeparators(it.key().section('/', -1)), it.value(),
                                               traces.muiCompany.contains(it.key()) ? QStringLiteral(", nhà phát hành \"%1\"").arg(traces.muiCompany.value(it.key()))
                                                                                    : QString());
                    if (g.app.identifiedBy.isEmpty())
                        g.app.name = it.value();
                    break;
                }
            // Lối tắt Start Menu còn trỏ vào đây.
            for (const auto& sc : traces.shortcuts)
                if (startsWithDir(sc.second.toLower(), dl) || sc.second.compare(dir, Qt::CaseInsensitive) == 0)
                {
                    if (!g.app.shortcuts.contains(sc.first))
                    {
                        g.app.shortcuts << sc.first;
                        g.app.evidence << QStringLiteral("Lối tắt Start Menu \"%1\" vẫn trỏ vào thư mục này.").arg(QDir::toNativeSeparators(sc.first.section('/', -1)));
                    }
                }
        }
    }

    // Hoàn thiện từng nhóm: nhận diện + khóa registry + độ tin cậy.
    for (const QString& gkey : groupOrder)
    {
        Group& g = groups[gkey];
        LeftoverApp& a = g.app;
        const ExeIdentity id = pickIdentity(g.identities);
        int score = 0;
        QString mui;
        for (const QString& e : a.evidence)
            if (e.startsWith(QStringLiteral("Windows từng chạy")))
                mui = e;
        const QString muiName = a.name; // đặt ở trên nếu có MuiCache
        QString idSource;
        if (id.valid())
        {
            a.name = id.productName;
            a.publisher = id.companyName;
            a.version = id.version;
            idSource = QStringLiteral("tệp chạy còn lại trong thư mục (ProductName/CompanyName ghi trong tệp)");
            ++score;
        }
        else if (!muiName.isEmpty())
        {
            idSource = QStringLiteral("MuiCache của Windows (tên ứng dụng đã ghi nhớ khi từng chạy)");
            ++score;
        }
        else
        {
            a.name = g.folderName;
            if (a.name.endsWith(QLatin1String(".exe"), Qt::CaseInsensitive))
                a.name.chop(4); // thư mục dữ liệu đặt theo tên tệp chạy (vd "ollama app.exe")
            idSource = QStringLiteral("tên thư mục (không còn tệp chạy nào để nhận diện chắc chắn)");
        }
        if (!mui.isEmpty())
            ++score;
        a.identifiedBy = idSource;
        if (a.name.isEmpty())
            a.name = g.folderName;

        QList<LeftoverFolder> sorted = a.folders;
        std::sort(sorted.begin(), sorted.end(), [](const LeftoverFolder& x, const LeftoverFolder& y) { return x.sizeBytes > y.sizeBytes; });
        a.folders = sorted;

        QStringList lines;
        for (const LeftoverFolder& f : a.folders)
            lines << QStringLiteral("Còn thư mục %1 (%2, %3 tệp, sửa lần cuối %4) - nằm trong %5.")
                         .arg(QDir::toNativeSeparators(f.path), fmtBytes(f.sizeBytes))
                         .arg(f.fileCount)
                         .arg(fileTimeDate(f.newestWriteTime), f.where);
        if (id.valid())
            lines << QStringLiteral("Tệp chạy còn lại ghi: sản phẩm \"%1\"%2%3 (ví dụ %4).")
                         .arg(id.productName,
                              id.companyName.isEmpty() ? QString() : QStringLiteral(", nhà phát hành \"%1\"").arg(id.companyName),
                              id.version.isEmpty() ? QString() : QStringLiteral(", phiên bản %1").arg(id.version),
                              QDir::toNativeSeparators(g.exeSamples.isEmpty() ? QString() : g.exeSamples.first().section('/', -1)));
        else if (g.exeSamples.isEmpty())
            lines << QStringLiteral("Không còn tệp chạy nào trong thư mục - chỉ còn dữ liệu (cấu hình/bộ nhớ đệm/nhật ký) của ứng dụng đã gỡ.");
        if (a.exeCount() > 0)
            lines << QStringLiteral("⚠ Còn %1 tệp chạy trong các thư mục này: có thể là ứng dụng chạy thẳng (không cần cài) chứ chưa chắc đã bị xóa - kiểm tra trước khi xóa.")
                         .arg(a.exeCount());
        if (!a.uninstaller.isEmpty())
        {
            lines << QStringLiteral("Còn bộ gỡ cài đặt %1 - ứng dụng bị xóa thủ công hoặc gỡ dở.").arg(QDir::toNativeSeparators(a.uninstaller));
            ++score;
        }

        // Khóa registry cùng tên (tên thư mục, hãng, sản phẩm).
        const QStringList nameCandidates{g.folderName.toLower(), a.publisher.toLower(), id.productName.toLower()};
        for (auto it = traces.registryChildren.constBegin(); it != traces.registryChildren.constEnd(); ++it)
            for (const QString& cand : nameCandidates)
                if (!cand.isEmpty() && it.value().contains(cand))
                {
                    const QString k = it.key() + QLatin1Char('\\') + (cand == g.folderName.toLower() ? g.folderName : cand);
                    if (!a.registryKeys.contains(k))
                        a.registryKeys << k;
                }
        for (const QString& k : a.registryKeys)
            lines << QStringLiteral("Còn khóa registry cùng tên: %1").arg(k);
        if (!a.registryKeys.isEmpty())
            ++score;
        if (!a.shortcuts.isEmpty())
            ++score;

        a.evidence = lines + a.evidence;
        a.confidence = score >= 2 ? 2 : (score == 1 ? 1 : 0);
        result.leftovers << a;
    }

    std::sort(result.leftovers.begin(), result.leftovers.end(), [](const LeftoverApp& x, const LeftoverApp& y) { return x.sizeBytes() > y.sizeBytes(); });
    std::sort(result.unregistered.begin(), result.unregistered.end(),
              [](const InstalledApp& x, const InstalledApp& y) { return x.name.compare(y.name, Qt::CaseInsensitive) < 0; });
    return result;
}
} // namespace AppInventory
