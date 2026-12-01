#pragma once

#include <QHash>
#include <QList>
#include <QPair>
#include <QSet>
#include <QString>
#include <QStringList>
#include <atomic>
#include <functional>

/**
 * @brief Danh sách ỨNG DỤNG trên máy (v1.34.0) - kiểu "Programs and Features" của Control Panel / "Ứng dụng đã cài đặt" của Settings, CỘNG THÊM:
 *  - ứng dụng chạy thẳng không đăng ký gỡ cài đặt (thư mục trong Program Files / Local\Programs có tệp chạy mà không khớp mục nào);
 *  - ứng dụng ĐÃ XÓA nhưng còn sót tệp/thư mục (AppData Local/Roaming/LocalLow, ProgramData, Program Files): mỗi mục sót được GÁN cho một ứng dụng
 *    kèm BẰNG CHỨNG "từ đâu ra" (ProductName/CompanyName ghi trong tệp chạy còn sót, MuiCache của Windows, lối tắt Start Menu trỏ vào, khóa registry
 *    cùng tên, bộ gỡ cài đặt unins000.exe còn lại, mục gỡ cài đặt hỏng...);
 *  - mục gỡ cài đặt HỎNG (còn trong danh sách gỡ cài đặt nhưng thư mục cài/tệp gỡ đã mất).
 * Mọi thao tác ở đây CHỈ ĐỌC. Việc xóa (nếu có) do giao diện làm, qua Thùng rác.
 */
namespace AppInventory
{
enum class Source
{
    MachineRegistry,   // HKLM\...\Uninstall (64-bit)
    MachineRegistry32, // HKLM\...\WOW6432Node\...\Uninstall
    UserRegistry,      // HKCU\...\Uninstall
    Store,             // ứng dụng Microsoft Store (gói MSIX/Appx)
    Unregistered,      // thư mục có tệp chạy nhưng không có mục gỡ cài đặt (cài thủ công/portable)
};

enum class Status
{
    Installed,    // có mục gỡ cài đặt và thư mục còn
    BrokenEntry,  // còn mục gỡ cài đặt nhưng thư mục cài/tệp gỡ đã mất (xóa thủ công)
    Unregistered, // không có mục gỡ cài đặt
};

struct InstalledApp
{
    QString id;               // khóa duy nhất (khóa registry / "store:..." / "path:...")
    QString name;
    QString publisher;
    QString version;
    QString installDate;      // yyyy-MM-dd (rỗng nếu không biết)
    QString installLocation;  // thư mục cài, dấu '/' (rỗng nếu không biết)
    QString exePath;          // tệp chạy chính theo DisplayIcon (nếu có)
    QString uninstallString;
    QString registryKey;      // đường dẫn khóa registry đầy đủ (để người dùng tự kiểm)
    Source source{Source::MachineRegistry};
    Status status{Status::Installed};
    qint64 sizeBytes{0};      // 0 = chưa biết
    bool sizeMeasured{false}; // true: đã đo thật bằng cách duyệt thư mục cài; false: theo EstimatedSize của registry (hoặc chưa biết)
    bool systemComponent{false};
    bool isUpdate{false};
    QString note;             // giải thích thêm (vd vì sao mục gỡ cài đặt bị coi là hỏng)
    // --- Kiểm chéo bằng bằng chứng độc lập (verifyInstalled) ---
    bool running{false};          // có tiến trình đang chạy từ thư mục cài / tệp chạy của ứng dụng
    QStringList runningImages;    // "Viber.exe (PID 25052)" (tối đa vài mục)
    bool uninstallerMissing{false}; // ứng dụng CÒN nhưng bộ gỡ cài đặt đã mất: nút "Gỡ cài đặt" của Windows sẽ lỗi
    bool msiConfirmed{false};     // Windows Installer xác nhận sản phẩm (mã GUID) đang được cài
    QStringList evidence;         // bằng chứng ứng dụng CÒN trên máy (đang chạy, lối tắt, tự khởi động, MSI...)
    QStringList related;          // mục gỡ cài đặt KHÁC của cùng ứng dụng (cùng tên + nhà phát hành) - tránh nhầm là hai ứng dụng
};

/// Một tiến trình đang chạy (đường dẫn tệp chạy, dấu '/').
struct RunningImage
{
    quint32 pid{0};
    QString path;
};

/// Thư mục còn sót của một ứng dụng đã xóa.
struct LeftoverFolder
{
    QString path;             // dấu '/'
    QString where;            // nhãn nơi nằm: "AppData\\Local", "ProgramData", "Program Files"...
    qint64 sizeBytes{0};
    int fileCount{0};
    qint64 newestWriteTime{0}; // FILETIME
    int exeCount{0};
};

/// Một ứng dụng ĐÃ XÓA còn sót tệp, kèm bằng chứng nhận diện.
struct LeftoverApp
{
    QString name;
    QString publisher;
    QString version;
    QString identifiedBy;     // cách nhận diện, vd "tệp chạy bên trong ghi ProductName"
    int confidence{0};        // 0 thấp (chỉ dựa tên thư mục), 1 vừa, 2 cao (nhiều bằng chứng độc lập)
    QList<LeftoverFolder> folders;
    QStringList evidence;     // từng dòng bằng chứng, đọc được
    QStringList registryKeys; // khóa registry cùng tên còn lại
    QStringList shortcuts;    // lối tắt Start Menu trỏ vào thư mục sót
    QString uninstaller;      // bộ gỡ cài đặt còn lại (nếu có)

    qint64 sizeBytes() const;
    int fileCount() const;
    qint64 newestWriteTime() const;
    int exeCount() const; // còn tệp chạy: có thể là ứng dụng chạy thẳng (không cài) chứ chưa chắc đã xóa
};

/// Thông tin phiên bản (VERSIONINFO) của một tệp chạy.
struct ExeIdentity
{
    QString productName;
    QString companyName;
    QString fileDescription;
    QString version;
    bool valid() const { return !productName.isEmpty() || !fileDescription.isEmpty(); }
};

/// Một thư mục gốc để tìm ứng dụng/thư mục sót.
struct Root
{
    QString path;
    QString label;            // hiển thị: "AppData\\Local"...
    bool programFiles{false}; // true: thư mục con có tệp chạy = ứng dụng cài thủ công (không phải "sót"); false: AppData/ProgramData
};

/// Dấu vết hệ thống dùng để nhận diện (đọc một lần).
struct Traces
{
    QHash<QString, QString> muiName;                 // đường dẫn tệp chạy (chữ thường, '/') -> tên ứng dụng (MuiCache FriendlyAppName)
    QHash<QString, QString> muiCompany;              // ... -> nhà phát hành (MuiCache ApplicationCompany)
    QList<QPair<QString, QString>> shortcuts;        // (đường dẫn .lnk, đích) của Start Menu
    QHash<QString, QStringList> registryChildren;    // "HKCU\\Software" -> tên khóa con (chữ thường) ...
    QList<QPair<QString, QString>> runEntries;       // (tên giá trị, đường dẫn tệp chạy) của khóa Run - ứng dụng tự khởi động cùng Windows
    QHash<QString, QString> appPaths;                // "viber.exe" (chữ thường) -> đường dẫn đầy đủ (khóa App Paths)
    QList<RunningImage> running;                     // tiến trình đang chạy (ngoài thư mục Windows)
};

// ---------- Hàm thuần (test được) ----------
/// "20240115" -> "2024-01-15"; dạng khác -> rỗng.
QString parseInstallDate(const QString& raw);
/// Đường dẫn tệp chạy trong một dòng lệnh/DisplayIcon: `"C:\a b\x.exe" /s`, `C:\x.exe,0`, `C:\Program Files\x\x.exe /s`. Dấu '/'. Rỗng nếu không thấy ".exe".
QString exePathFromCommand(const QString& command);
/// Bản cập nhật Windows/hotfix (Programs and Features ẩn các mục này).
bool isUpdateEntry(const QString& name, const QString& keyName, const QString& parentKey);
/// Tên hiển thị của gói Store: DisplayName hợp lệ, nếu không thì "Hãng.TênGói" từ tên gói.
QString storeDisplayName(const QString& displayNameValue, const QString& packageFullName);
/// Gói Store là thành phần hệ thống/khung chạy (Framework, VCLibs, .NET Native, Windows.*...).
bool isStoreSystemPackage(const QString& packageFullName, const QString& rootFolder);
/// Tệp bộ gỡ cài đặt (unins000.exe, uninstall.exe, uninst.exe...).
bool isUninstallerName(const QString& fileName);
/// Chọn nhận diện tốt nhất từ danh sách VERSIONINFO của các tệp chạy trong một thư mục (ProductName xuất hiện nhiều nhất).
ExeIdentity pickIdentity(const QList<ExeIdentity>& identities);
/// Mô tả nhiều dòng để hiện ở khung chi tiết.
QString describe(const InstalledApp& app);
QString describe(const LeftoverApp& app);
QString sourceLabel(Source s);
QString statusLabel(Status s);
/// Nhãn đầy đủ của một ứng dụng: "Đang cài · đang chạy", "Đang cài · mất bộ gỡ", "Mục gỡ hỏng - ứng dụng đã mất"...
QString statusLabel(const InstalledApp& app);

// ---------- Đọc máy thật (chỉ đọc) ----------
/// Đọc VERSIONINFO của một tệp chạy (rỗng nếu không có).
ExeIdentity readExeIdentity(const QString& path);

/// Ứng dụng đang cài theo registry (HKLM 64/32-bit + HKCU) + Microsoft Store. Có DisplayName mới tính (giống Control Panel). Chưa đo dung lượng thật.
QList<InstalledApp> listInstalled(const QString& localAppData);
/// Đo dung lượng THẬT bằng cách duyệt thư mục cài của từng ứng dụng (bỏ qua thư mục quá rộng/được bảo vệ). onMeasured(chỉ số, byte) gọi sau mỗi ứng dụng.
void measureSizes(QList<InstalledApp>& apps, const std::atomic_bool& stopFlag, const QStringList& protectedDirs,
                  const std::function<void(int, qint64)>& onMeasured = {});

/// Tập khóa so khớp tên thư mục với ứng dụng đã đăng ký (tên hiển thị, nhà phát hành, tên khóa, tên thư mục cài, tên tệp chạy).
/// `running`: nếu có, thêm khóa của các tiến trình ĐANG CHẠY (ProductName, tên tệp chạy, tên thư mục chứa) - dữ liệu của ứng dụng đang chạy
/// không bao giờ là "phần sót" dù ứng dụng không đăng ký gỡ cài đặt.
QSet<QString> registeredKeys(const QList<InstalledApp>& apps, const QList<RunningImage>& running = {});

/// Các tiến trình đang chạy (ngoài thư mục Windows), đường dẫn dấu '/'. Chỉ đọc; tiến trình không mở được (được bảo vệ/quyền cao hơn) bị bỏ qua.
QList<RunningImage> listRunningImages();
/// Đối chiếu từng mục gỡ cài đặt với bằng chứng ĐỘC LẬP (tiến trình đang chạy, lối tắt Start Menu, khóa Run/App Paths, MuiCache, thư mục cùng tên,
/// Windows Installer, mục cùng ứng dụng) để KHÔNG gắn nhãn "hỏng/đã xóa" cho ứng dụng thực ra còn đó (vd Viber có 2 mục gỡ cài đặt, một mục mất bộ gỡ).
/// Cập nhật status/installLocation/running/uninstallerMissing/evidence/related/note. Chỉ đọc.
void verifyInstalled(QList<InstalledApp>& apps, const Traces& traces, const QList<Root>& roots, const std::atomic_bool& stopFlag);
/// Lý do KHÔNG được xóa phần sót này (rỗng = được): đang có tiến trình chạy từ thư mục đó, hoặc tên khớp ứng dụng đã cài/đang chạy ở thời điểm HIỆN TẠI
/// (quét có thể đã cũ). Gọi lại với dữ liệu MỚI ngay trước khi xóa.
QString deleteBlockReason(const LeftoverApp& app, const QList<InstalledApp>& currentApps, const QList<RunningImage>& currentRunning);

/// Gốc mặc định trên máy thật: AppData Local/Roaming/LocalLow, ProgramData, Program Files (x86), Local\Programs.
QList<Root> defaultRoots();
/// Đọc dấu vết thật: MuiCache, lối tắt Start Menu, khóa registry con của Software.
Traces collectTraces();

struct FolderScan
{
    QList<InstalledApp> unregistered; // ứng dụng cài thủ công (thư mục có tệp chạy, không khớp mục nào) - chỉ ở gốc programFiles
    QList<LeftoverApp> leftovers;     // ứng dụng đã xóa còn sót
};
/// Duyệt thư mục cấp 1 của từng gốc, tìm ứng dụng không đăng ký + phần sót của ứng dụng đã xóa. minSizeBytes: bỏ thư mục sót nhỏ hơn.
FolderScan scanFolders(const QList<Root>& roots, const QSet<QString>& registeredKeys, const Traces& traces, const std::atomic_bool& stopFlag,
                       const QStringList& protectedDirs, qint64 minSizeBytes = 0, const std::function<void(const QString&)>& progress = {});

/// Thư mục tên đã biết của Windows/driver/công cụ - không bao giờ coi là ứng dụng sót (chung cho mọi gốc).
bool isNeverFolder(const QString& folderName, bool programFilesRoot);
} // namespace AppInventory
