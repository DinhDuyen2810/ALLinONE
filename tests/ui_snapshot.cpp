// KIỂM TRA TAY giao diện: dựng từng cửa sổ công cụ trên nền "offscreen" (KHÔNG hiện lên màn hình), duyệt mọi
// tab và chụp ảnh PNG ở cỡ mặc định và cỡ hẹp - để rà bố cục (chữ bị cắt, nút tràn hàng...) bằng mắt.
// Dữ liệu người dùng: thư mục TẠM (TestDataDir); có chép danh sách máy chủ VPN Gate đã tích lũy (nếu có) để
// bảng có dữ liệu thật. cmake --build build --target ui_snapshot && build\ui_snapshot.exe <thư mục ảnh>

#include "OffscreenPlatform.h"
#include "TestDataDir.h"

#include "core/AppPaths.h"
#include "ui/AppTheme.h"
#include "tools/android/AndroidControlWindow.h"
#include "tools/connect/ConnectWindow.h"
#include "tools/diskcleanup/AppsTab.h"
#include "tools/diskcleanup/CleanupTab.h"
#include "tools/diskcleanup/DiskCleanupWindow.h"
#include "tools/diskcleanup/PartitionRunWindow.h"
#include "tools/downloader/DownloaderWindow.h"
#include "tools/qr/QRWindow.h"
#include "tools/security/SecurityGatewayWindow.h"
#include "tools/vpn/AddVpnProfileDialog.h"
#include "tools/vpn/VpnControlWindow.h"
#include "tools/vpn/VpnGateTab.h"
#include "tools/vpn/ThirdPartyVpnTab.h"
#include "tools/vpn/engine/VpnRouteConflicts.h"
#include "tools/vpn/engine/VpnRouteScanner.h"
#include "tools/wifi/WifiWindow.h"

#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFont>
#include <QPushButton>
#include <QStyle>
#include <QTabWidget>
#include <QTimer>

#include <cstdio>
#include <functional>

namespace
{
void settle(int ms)
{
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}

QString slug(QString s)
{
    s = s.trimmed();
    QString out;
    for (const QChar c : s)
        out += (c.isLetterOrNumber() && c.unicode() < 128) ? c.toLower() : QChar('_');
    while (out.contains("__"))
        out.replace("__", "_");
    return out.left(40);
}

void snap(QWidget* w, const QString& tool, const QString& dir)
{
    w->setAttribute(Qt::WA_DontShowOnScreen, true); // không bao giờ hiện lên màn hình (kể cả ở nền Windows thật)
    w->show();
    settle(1500);
    // UI_SNAPSHOT_CLEANUP_SCAN=1: bấm "Quét" ở tab Dọn dẹp theo hạng mục (CHỈ ĐỌC - liệt kê + tính kích thước, không
    // xóa gì) rồi chờ quét xong để ảnh có cây hạng mục thật của máy này.
    if (tool == QLatin1String("diskcleanup") && !qEnvironmentVariableIsEmpty("UI_SNAPSHOT_CLEANUP_SCAN"))
    {
        if (auto* cleanup = w->findChild<CleanupTab*>())
        {
            QPushButton* scan = nullptr;
            for (QPushButton* b : cleanup->findChildren<QPushButton*>())
                if (b->text().contains(QStringLiteral("Quét")))
                    scan = b;
            if (scan)
            {
                scan->click();
                for (int i = 0; i < 600 && cleanup->isBusy(); ++i)
                    settle(100);
                std::printf("CleanupTab: quet xong (%s)\n", cleanup->isBusy() ? "CHUA XONG - het gio" : "ok");
            }
        }
    }
    // UI_SNAPSHOT_APPS_SCAN=1: bấm "Quét" ở tab Ứng dụng (CHỈ ĐỌC: registry + duyệt AppData/Program Files) rồi chờ xong.
    if (tool == QLatin1String("diskcleanup") && !qEnvironmentVariableIsEmpty("UI_SNAPSHOT_APPS_SCAN"))
    {
        if (auto* apps = w->findChild<AppsTab*>())
        {
            if (auto* scan = apps->findChild<QPushButton*>("appsScanButton"))
            {
                scan->click();
                for (int i = 0; i < 3000 && apps->isScanningNow(); ++i)
                    settle(100);
                std::printf("AppsTab: quet xong (%s), %d dong\n", apps->isScanningNow() ? "CHUA XONG - het gio" : "ok", apps->visibleRowCount());
            }
        }
    }
    // UI_SNAPSHOT_VPN_ROUTES=1: nạp dữ liệu MẪU vào tab "VPN đã cài sẵn" + "Route trùng" (3 phiên GIẢ: không nối VPN thật, không tạo adapter).
    if (tool == QLatin1String("vpn") && !qEnvironmentVariableIsEmpty("UI_SNAPSHOT_VPN_ROUTES"))
    {
        auto* third = w->findChild<ThirdPartyVpnTab*>();
        auto* model = w->findChild<RouteConflictModel*>();
        if (third && model)
        {
            auto R = [](const char* t) {
                IpRoute r;
                DirectVpn::parseRoute(QString::fromLatin1(t), &r);
                return r;
            };
            third->addFakeSessionForTest("FortiClient|VPN_LAO", "VPN_LAO", true);
            third->addFakeSessionForTest("FortiClient|V2VPN", "V2VPN", true);
            third->addFakeSessionForTest("GlobalProtect|CMAP_PA", "CMAP_PA", true);
            model->setRoutes("FortiClient|VPN_LAO", {R("172.16.6.0/24"), R("172.16.7.0/24"), R("10.1.0.0/16"), R("192.168.100.0/24")});
            model->setRoutes("FortiClient|V2VPN", {R("172.16.6.0/24"), R("172.16.7.0/24"), R("172.16.0.0/16"), R("10.20.0.0/16")});
            model->setRoutes("GlobalProtect|CMAP_PA", {R("172.16.6.0/24"), R("10.1.0.0/16"), R("10.10.10.53/32")});
            model->setPreferred(R("172.16.7.0/24"), "FortiClient|V2VPN");
            settle(300);
            std::printf("VPN: nap du lieu mau route trung (3 phien gia)\n");
            // Cửa sổ phụ "Route trùng" (mở bằng nút của tab) - chụp riêng; không hiện lên màn hình
            if (QDialog* dlg = third->routeDialog())
            {
                dlg->setAttribute(Qt::WA_DontShowOnScreen, true);
                dlg->show();
                settle(400);
                const QString file = QString("%1/vpn_route_dialog.png").arg(dir);
                dlg->grab().save(file);
                std::printf("%s  (cua so phu Route trung)\n", qPrintable(file));
                dlg->hide();
            }
        }
    }
    // UI_SNAPSHOT_VPN_CONNECTIVITY=1: chụp cửa sổ phụ "Kiểm tra kết nối" (mở bằng nút của tab "Đổi IP theo quốc gia") với địa chỉ MẪU - KHÔNG chạy phép thử mạng.
    if (tool == QLatin1String("vpn") && !qEnvironmentVariableIsEmpty("UI_SNAPSHOT_VPN_CONNECTIVITY"))
    {
        if (auto* gate = w->findChild<VpnGateTab*>())
        {
            gate->connectivityDialog()->setAttribute(Qt::WA_DontShowOnScreen, true);
            gate->showConnectivityCheck(QStringLiteral("203.0.113.9"), 443);
            settle(400);
            const QString file = QString("%1/vpn_connectivity_dialog.png").arg(dir);
            gate->connectivityDialog()->grab().save(file);
            std::printf("%s  (cua so phu Kiem tra ket noi)\n", qPrintable(file));
            gate->connectivityDialog()->hide();
        }
    }
    const QSize def = w->size();
    QList<QSize> sizes{def, QSize(820, 640)};
    auto* tabs = w->findChild<QTabWidget*>();
    const int count = tabs ? tabs->count() : 1;
    for (int t = 0; t < count; ++t)
    {
        if (tabs)
            tabs->setCurrentIndex(t);
        const QString tabName = tabs ? slug(tabs->tabText(t)) : QStringLiteral("main");
        for (const QSize& s : sizes)
        {
            w->resize(s);
            settle(400);
            const QString file = QString("%1/%2_%3_%4x%5.png").arg(dir, tool).arg(t).arg(s.width()).arg(s.height());
            w->grab().save(file);
            std::printf("%s  (%s)\n", qPrintable(file), qPrintable(tabName));
        }
        w->resize(def);
    }
    w->hide();
}
} // namespace

int main(int argc, char** argv)
{
    // UI_SNAPSHOT_NATIVE=1: dùng nền Windows THẬT (vẽ đúng ô tích/thanh trượt gốc như ứng dụng) nhưng cửa sổ có
    // WA_DontShowOnScreen - được dựng và vẽ mà KHÔNG hiện lên màn hình người dùng. Mặc định: offscreen.
    const bool native = !qEnvironmentVariableIsEmpty("UI_SNAPSHOT_NATIVE");
    if (!native && !TestPlatform::forceOffscreen(argv[0]))
        return 2;
    // Nền offscreen không tự nạp font hệ thống (chữ ra ô vuông) - chỉ cho nó thư mục font của Windows.
    if (!native && qEnvironmentVariableIsEmpty("QT_QPA_FONTDIR"))
        qputenv("QT_QPA_FONTDIR", (qEnvironmentVariable("WINDIR", "C:/Windows") + "/Fonts").toLocal8Bit());
    QApplication app(argc, argv);
    QApplication::setFont(QFont(QStringLiteral("Segoe UI"), 9));
    // Dùng ĐÚNG giao diện của ứng dụng thật: theme chung (Fusion + bảng màu sáng + stylesheet toàn ứng dụng).
    // UI_SNAPSHOT_OLD=1: chụp kiểu CŨ (kiểu gốc Windows, không theme) để so sánh trước/sau.
    if (qEnvironmentVariableIsEmpty("UI_SNAPSHOT_OLD"))
        AppTheme::apply(app);
    else if (argc > 3)
        QApplication::setStyle(QString::fromLocal8Bit(argv[3]));
    else if (!native)
        QApplication::setStyle(QStringLiteral("fusion")); // offscreen không vẽ được kiểu gốc Windows
    std::printf("style: %s\n", qPrintable(QApplication::style()->name()));
    const QString outDir = argc > 1 ? QString::fromLocal8Bit(argv[1]) : QDir::currentPath() + "/ui_snap";
    QDir().mkpath(outDir);

    const QString realCache = QDir::fromNativeSeparators(qEnvironmentVariable("LOCALAPPDATA")) + "/OneForAll/profiles/vpngate_servers.json";
    TestDataDir dataDir;
    AppPaths::setDataDirOverride(dataDir.path());
    // Cửa sổ VPN quét bảng định tuyến thật tìm VPN của phần mềm khác: ảnh chụp KHÔNG được lộ card VPN thật của máy này và phải lặp lại được
    // -> thay bằng danh sách MẪU (có khi UI_SNAPSHOT_VPN_ROUTES=1: một FortiClient + một WireGuard giả trùng route với 3 phiên giả).
    {
        const bool sample = !qEnvironmentVariableIsEmpty("UI_SNAPSHOT_VPN_ROUTES");
        VpnRouteScan::setProviderForTest([sample]() {
            QList<VpnRoutes::ExternalVpn> list;
            if (!sample)
                return list;
            auto make = [](const char* id, const char* name, quint32 cost, std::initializer_list<const char*> nets) {
                VpnRoutes::ExternalVpn e;
                e.id = QString::fromLatin1(id);
                e.name = QString::fromUtf8(name);
                for (const char* n : nets)
                {
                    IpRoute r;
                    DirectVpn::parseRoute(QString::fromLatin1(n), &r);
                    e.routes << r;
                    e.costs.insert(QString::fromLatin1(n), cost);
                }
                return e;
            };
            list << make("ext:ethernet 3", "FortiClient – Ethernet 3", 2, {"172.16.6.0/24", "192.168.8.0/24", "172.16.150.2/32"});
            list << make("ext:v2vpn0", "WireGuard – v2vpn0", 1, {"172.16.0.0/14", "172.16.6.0/24", "10.0.1.0/24"});
            return list;
        });
    }
    if (QFile::exists(realCache))
        QFile::copy(realCache, AppPaths::profileFile("vpngate_servers.json"));

    const QStringList only = argc > 2 ? QString::fromLocal8Bit(argv[2]).split(',') : QStringList();
    auto want = [&](const QString& n) { return only.isEmpty() || only.contains(n); };

    struct Item { QString name; std::function<QWidget*()> make; };
    const QList<Item> items{
        {"vpn", [] { return new VpnControlWindow(); }},
        {"wifi", [] { return new WifiWindow(); }},
        {"security", [] { return new SecurityGatewayWindow(); }},
        {"android", [] { return new AndroidControlWindow(); }},
        {"downloader", [] { return new DownloaderWindow(); }},
        {"diskcleanup", [] { return new DiskCleanupWindow(); }},
        {"qr", [] { return new QRWindow(); }},
        {"connect", [] { return new ConnectWindow(); }},
        // Cửa sổ dời phân vùng (bản sao tạm) với bảng "đang giữ ổ" dữ liệu MẪU - không quét/dừng gì thật.
        {"partitionrun", [] {
             PartitionRelocator::Plan plan;
             plan.disk = 0;
             plan.partition = 4;
             plan.letter = "D";
             plan.description = "Dời/đổi mép trái ổ D: (mẫu)";
             auto* w = new PartitionRunWindow(plan, 0, QString());
             w->setQuietForTest(true);
             VolumeHolders::Report r;
             r.elevated = true;
             VolumeHolders::Holder a;
             a.pid = 10760;
             a.name = "nextcloud.exe";
             a.openHandles = 6;
             a.samplePaths = {"D:\\V2NextCloud\\.sync_d218eee7e5a5.db"};
             VolumeHolders::Holder b;
             b.pid = 4120;
             b.name = "SearchIndexer.exe";
             b.serviceNames = {"WSearch"};
             b.serviceLabels = {"Windows Search (WSearch)"};
             b.openHandles = 3;
             b.samplePaths = {"D:\\System Volume Information\\IndexerVolumeGuid"};
             VolumeHolders::Holder c;
             c.pid = 6112;
             c.name = "Code.exe";
             c.openHandles = 2;
             c.samplePaths = {"D:\\ALLinONE"};
             VolumeHolders::Holder d;
             d.pid = 700;
             d.name = "csrss.exe";
             d.critical = true;
             d.openHandles = 1;
             d.samplePaths = {"D:\\"};
             VolumeHolders::Holder wsl;
             wsl.kind = VolumeHolders::HolderKind::Wsl;
             wsl.name = "WSL - máy ảo Linux (Ubuntu-Wazuh, Kali-Client)";
             wsl.openHandles = 2;
             wsl.samplePaths = {"D:\\wsl\\Ubuntu\\ext4.vhdx"};
             wsl.hint = "máy ảo WSL đang chạy giữ ext4.vhdx";
             VolumeHolders::Holder kern;
             kern.kind = VolumeHolders::HolderKind::System;
             kern.pid = 4;
             kern.name = "System (nhân Windows)";
             kern.critical = true;
             kern.openHandles = 2;
             kern.samplePaths = {"D:\\System Volume Information\\{3808876b-c176-4e48-b7ae-04046e6cc752}"};
             kern.hint = VolumeHolders::systemHoldHint(kern.samplePaths.first());
             r.holders = {wsl, a, b, c, kern, d};
             r.deepScanDone = true;
             r.entriesListed = 130704;
             r.filesChecked = 668;
             r.unreadable = {"MsMpEng.exe (PID 3000)"};
             w->setHoldersForTest(r);
             w->resize(820, 620);
             return static_cast<QWidget*>(w);
         }},
    };
    // Hộp thoại "Thêm hồ sơ VPN" ở cả 3 chế độ (Thường / GlobalProtect / FortiClient; FortiClient cả SSL-VPN lẫn IPsec).
    if (want("vpn_dialog"))
    {
        AddVpnProfileDialog dlg;
        dlg.setAttribute(Qt::WA_DontShowOnScreen, true);
        dlg.show();
        settle(300);
        auto* mode = dlg.findChild<QComboBox*>("modeCombo");
        auto* forti = dlg.findChild<QComboBox*>("fortiTypeCombo");
        for (int m = 0; mode && m < mode->count(); ++m)
        {
            mode->setCurrentIndex(m);
            settle(300);
            const QString file = QString("%1/vpn_dialog_mode%2.png").arg(outDir).arg(m);
            dlg.grab().save(file);
            std::printf("%s  (hop thoai che do %d)\n", qPrintable(file), m);
        }
        if (mode && forti)
        {
            mode->setCurrentIndex(2);
            forti->setCurrentIndex(1);
            settle(300);
            const QString file = QString("%1/vpn_dialog_mode2_ipsec.png").arg(outDir);
            dlg.grab().save(file);
            std::printf("%s  (hop thoai FortiClient IPsec)\n", qPrintable(file));
        }
        dlg.close();
    }
    for (const Item& it : items)
    {
        if (!want(it.name))
            continue;
        QWidget* w = it.make();
        snap(w, it.name, outDir);
        w->close();
        delete w;
        settle(200);
    }
    return 0;
}
