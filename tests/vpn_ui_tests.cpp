// Kiểm thử "khói" cho giao diện VPN & Location: dựng cửa sổ, không crash, widget chính tồn tại. CÓ gọi
// VpnController::listConnections() THẬT (chỉ đọc, an toàn - giống DiskSpaceInfo::listDrives()/
// PartitionManager::listPartitions()/AdbController::listDevices()) để xác nhận plumbing PowerShell
// (Get-VpnConnection) hoạt động được trên máy build; không có VPN nào đã khai báo thì danh sách rỗng
// vẫn là kết quả HỢP LỆ, không phải lỗi. KHÔNG BAO GIỜ tự động thêm/xóa/kết nối VPN thật trong test -
// đó là thao tác cần tài khoản VPN thật và cần người dùng tự kiểm tra tay.
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QElapsedTimer>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QTabWidget>
#include <QTableWidget>
#include <QTemporaryDir>
#include "TestDataDir.h"
#include <cstdio>

#include "core/AppPaths.h"

#include "tools/vpn/AddVpnProfileDialog.h"
#include "tools/vpn/ConnectivityPanel.h"
#include "tools/vpn/RouteConflictsPanel.h"
#include "tools/vpn/ThirdPartyVpnTab.h"
#include "tools/vpn/VpnControlWindow.h"
#include "tools/vpn/VpnGateTab.h"
#include "tools/vpn/VpnTab.h"
#include "tools/vpn/engine/DirectProfileStore.h"
#include "tools/vpn/engine/VpnController.h"
#include "tools/vpn/engine/VpnRouteConflicts.h"
#include "tools/vpn/engine/VpnRouteScanner.h"

#include <QTimer>

static int g_fail = 0, g_pass = 0;
/// "VPN của phần mềm khác" mà bộ quét giả trả về - test KHÔNG được phụ thuộc VPN thật đang chạy trên máy kiểm (FortiClient, WireGuard...).
static QList<VpnRoutes::ExternalVpn> g_fakeExternal;
#define CHECK(cond)                                                            \
    do {                                                                       \
        if (cond) { ++g_pass; }                                                \
        else { ++g_fail; std::printf("FAIL line %d: %s\n", __LINE__, #cond); } \
    } while (0)

int main(int argc, char** argv)
{
    QApplication app(argc, argv);

    // Log + vpn_profiles.json ghi vào thư mục tạm - KHÔNG đụng dữ liệu thật của người dùng.
    TestDataDir dataDir;
    AppPaths::setDataDirOverride(dataDir.path());
    VpnRouteScan::setProviderForTest([]() { return g_fakeExternal; });

    VpnControlWindow win;
    win.setAttribute(Qt::WA_DontShowOnScreen, true);
    win.show();
    app.processEvents();
    CHECK(true); // tới được đây tức là dựng cửa sổ không crash

    auto* vpnTab = win.findChild<VpnTab*>();
    CHECK(vpnTab != nullptr);
    if (vpnTab)
    {
        auto* table = vpnTab->findChild<QTableWidget*>();
        CHECK(table != nullptr && table->columnCount() == 4);

        // Danh sách hồ sơ nay được đọc trên luồng NỀN (Get-VpnConnection không còn làm đứng giao diện lúc
        // mở cửa sổ) - bảng bị khóa trong lúc chờ và phải được mở lại khi xong.
        QElapsedTimer loadTimer;
        loadTimer.start();
        while (table && !table->isEnabled() && loadTimer.elapsed() < 60000)
            app.processEvents(QEventLoop::AllEvents, 50);
        CHECK(table != nullptr && table->isEnabled());

        const auto buttons = vpnTab->findChildren<QPushButton*>();
        CHECK(buttons.size() >= 5); // Làm mới x2, Thêm, Xóa, Kết nối (ít nhất)

        const auto labels = vpnTab->findChildren<QLabel*>();
        CHECK(labels.size() >= 2); // vị trí IP + thành phố/quốc gia

        // Chặn rò rỉ IPv6: ô tích có sẵn và BẬT mặc định; dòng "IPv6" của khung vị trí tự kiểm tra (dịch vụ chỉ có IPv6)
        auto* guard = vpnTab->findChild<QCheckBox*>();
        CHECK(guard != nullptr && guard->isChecked() && guard->text().contains("IPv6"));
        QLabel* ipv6Line = nullptr;
        QElapsedTimer v6Timer;
        v6Timer.start();
        while (v6Timer.elapsed() < 30000)
        {
            for (QLabel* l : vpnTab->findChildren<QLabel*>())
                if (l->text().startsWith("IPv6") && !l->text().contains(QString::fromUtf8("đang kiểm tra")))
                    ipv6Line = l;
            if (ipv6Line)
                break;
            app.processEvents(QEventLoop::AllEvents, 50);
        }
        CHECK(ipv6Line != nullptr); // kết quả thật đã về (có hoặc không có IPv6 đều hợp lệ)
        if (ipv6Line)
            std::printf("Dong IPv6 tab VPN he thong: %s\n", ipv6Line->text().toLocal8Bit().constData());
    }

    // ---- v1.36.0: cửa sổ VPN gọn còn 4 tab (trước 6): "Kiểm tra kết nối" và "Route trùng" đã gộp vào tab chủ của chúng ----
    {
        auto* tabsAll = win.findChild<QTabWidget*>();
        CHECK(tabsAll != nullptr && tabsAll->count() == 4);
        QStringList titles;
        for (int i = 0; tabsAll && i < tabsAll->count(); ++i)
            titles << tabsAll->tabText(i);
        CHECK(titles.size() == 4 && titles[0].contains("Đổi IP theo quốc gia") && titles[1].contains("VPN hệ thống") && titles[2].contains("WireGuard") &&
              titles[3].contains("VPN đã cài sẵn"));
        for (const QString& t : titles)
            CHECK(!t.contains("Kiểm tra kết nối") && !t.contains("Route trùng")); // không còn tab riêng cho hai mục này
        // Hai mục gộp thuộc tab chủ (cửa sổ phụ của tab, KHÔNG phải tab): ConnectivityPanel của tab "Đổi IP", RouteConflictsPanel của tab "VPN đã cài sẵn"
        auto* gateTab = win.findChild<VpnGateTab*>();
        auto* thirdTab = win.findChild<ThirdPartyVpnTab*>();
        CHECK(gateTab && thirdTab && gateTab->findChild<ConnectivityPanel*>() != nullptr && thirdTab->routePanel() != nullptr);
        CHECK(tabsAll && gateTab && thirdTab && tabsAll->indexOf(gateTab->findChild<ConnectivityPanel*>()) == -1 &&
              tabsAll->indexOf(thirdTab->routePanel()) == -1);
    }

    // ---- Tab "Đổi IP theo quốc gia" (VPN Gate): ô Chặn rò rỉ IPv6 bật sẵn, chưa chặn gì khi chưa kết nối ----
    {
        auto* gate = win.findChild<VpnGateTab*>();
        CHECK(gate != nullptr);
        if (gate)
        {
            // "Kiểm tra kết nối" (gộp từ tab cũ): cửa sổ phụ mở bằng nút "Kiểm tra kết nối" của tab; ẩn mặc định; mở + điền sẵn địa chỉ.
            QDialog* connDlg = gate->connectivityDialog();
            auto* connPanel = gate->findChild<ConnectivityPanel*>();
            CHECK(connDlg != nullptr && connPanel != nullptr && !connDlg->isVisible() && connPanel->parentWidget() == connDlg && connDlg->parent() == gate);
            QPushButton* checkBtn = nullptr;
            for (QPushButton* b : gate->findChildren<QPushButton*>())
                if (b->text().contains("Kiểm tra kết nối") && b->parentWidget() == gate)
                    checkBtn = b;
            CHECK(checkBtn != nullptr && checkBtn->isEnabled()); // luôn bấm được, kể cả chưa chọn dòng máy chủ nào (để nhập địa chỉ bất kỳ)
            if (connDlg && connPanel && checkBtn)
            {
                connDlg->setAttribute(Qt::WA_DontShowOnScreen, true); // test: không hiện cửa sổ phụ lên màn hình người dùng
                auto* hostEdit = connPanel->findChild<QLineEdit*>();
                auto* portSpin = connPanel->findChild<QSpinBox*>();
                CHECK(hostEdit && portSpin && hostEdit->text().isEmpty() && portSpin->value() == 443);
                checkBtn->click(); // chưa chọn dòng: chỉ mở cửa sổ, ô địa chỉ giữ nguyên (trống)
                app.processEvents();
                CHECK(connDlg->isVisible() && hostEdit->text().isEmpty() && portSpin->value() == 443);
                connDlg->hide();
                gate->showConnectivityCheck("203.0.113.9", 8443); // đường của dòng máy chủ đang chọn: điền sẵn IP + cổng
                app.processEvents();
                CHECK(connDlg->isVisible() && hostEdit->text() == "203.0.113.9" && portSpin->value() == 8443);
                // Đóng cửa sổ chính phải ẩn cả cửa sổ phụ (cửa sổ phụ độc lập - không tự ẩn theo cửa sổ cha)
                gate->hideSubWindows();
                app.processEvents();
                CHECK(!connDlg->isVisible());
            }

            auto* guard = gate->findChild<QCheckBox*>();
            CHECK(guard != nullptr && guard->isChecked() && guard->text().contains("IPv6"));
            CHECK(guard != nullptr && guard->isEnabled()); // chưa nối VPN -> đổi được
            CHECK(!gate->isBusy());
            bool guardTextEmpty = true; // chưa bấm Kết nối thì chưa có trạng thái chặn nào
            for (QLabel* l : gate->findChildren<QLabel*>())
                if (l->text().contains(QString::fromUtf8("🛡")) || l->text().contains(QString::fromUtf8("KHÔNG chặn")))
                    guardTextEmpty = false;
            CHECK(guardTextEmpty);
        }
    }

    // ---- Hộp thoại "Thêm hồ sơ VPN" có 3 chế độ: Thường / GlobalProtect / FortiClient ----
    {
        AddVpnProfileDialog dlg;
        dlg.setAttribute(Qt::WA_DontShowOnScreen, true);
        dlg.show();
        app.processEvents();
        auto* modeCombo = dlg.findChild<QComboBox*>("modeCombo");
        auto* nameEdit = dlg.findChild<QLineEdit*>("nameEdit");
        auto* gpPortal = dlg.findChild<QLineEdit*>("gpPortalEdit");
        auto* fortiType = dlg.findChild<QComboBox*>("fortiTypeCombo");
        auto* fortiServer = dlg.findChild<QLineEdit*>("fortiServerEdit");
        auto* l2tpPsk = dlg.findChild<QLineEdit*>("l2tpPskEdit");
        auto* errorLabel = dlg.findChild<QLabel*>("errorLabel");
        CHECK(modeCombo && nameEdit && gpPortal && fortiType && fortiServer && l2tpPsk && errorLabel);
        if (modeCombo && nameEdit && gpPortal && fortiType && fortiServer && l2tpPsk && errorLabel)
        {
            CHECK(modeCombo->count() == 3); // đúng 3 chế độ
            CHECK(modeCombo->itemText(1) == "GlobalProtect" && modeCombo->itemText(2) == "FortiClient");
            // Mặc định: Thường - chỉ hiện ô của VPN Windows.
            CHECK(dlg.mode() == AddVpnProfileDialog::Mode::Normal);
            CHECK(l2tpPsk->isVisible() && !gpPortal->isVisible() && !fortiServer->isVisible() && !fortiType->isVisible());
            // Thường: để trống thì KHÔNG đóng được, báo lỗi ngay trong hộp thoại.
            dlg.accept();
            CHECK(dlg.result() != QDialog::Accepted && errorLabel->isVisible());

            // GlobalProtect: chỉ hiện ô portal.
            modeCombo->setCurrentIndex(1);
            app.processEvents();
            CHECK(dlg.mode() == AddVpnProfileDialog::Mode::GlobalProtect);
            CHECK(gpPortal->isVisible() && !l2tpPsk->isVisible() && !fortiServer->isVisible() && !fortiType->isVisible());
            CHECK(!errorLabel->isVisible()); // đổi chế độ xóa lỗi cũ
            nameEdit->setText("  Cong ty GP ");
            gpPortal->setText("  https://VPN.Congty.vn/global-protect ");
            const DirectVpnProfile gp = dlg.directProfile();
            CHECK(gp.protocol == DirectProtocol::GlobalProtect && gp.name == "Cong ty GP");
            CHECK(DirectProfileStore::normalizeServer(gp.server) == "vpn.congty.vn");
            // Sai địa chỉ -> không đóng.
            gpPortal->setText("vpn cong ty");
            dlg.accept();
            CHECK(dlg.result() != QDialog::Accepted && errorLabel->isVisible());
            gpPortal->setText("vpn.congty.vn");
            dlg.accept();
            CHECK(dlg.result() == QDialog::Accepted);
        }

        // FortiClient: SSL-VPN (mặc định) và IPsec.
        AddVpnProfileDialog dlg2;
        dlg2.setAttribute(Qt::WA_DontShowOnScreen, true);
        dlg2.show();
        app.processEvents();
        auto* mode2 = dlg2.findChild<QComboBox*>("modeCombo");
        auto* name2 = dlg2.findChild<QLineEdit*>("nameEdit");
        auto* type2 = dlg2.findChild<QComboBox*>("fortiTypeCombo");
        auto* server2 = dlg2.findChild<QLineEdit*>("fortiServerEdit");
        auto* gp2 = dlg2.findChild<QLineEdit*>("gpPortalEdit");
        CHECK(mode2 && name2 && type2 && server2 && gp2);
        if (mode2 && name2 && type2 && server2 && gp2)
        {
            mode2->setCurrentIndex(2);
            app.processEvents();
            CHECK(dlg2.mode() == AddVpnProfileDialog::Mode::Forticlient);
            CHECK(server2->isVisible() && type2->isVisible() && !gp2->isVisible());
            name2->setText("VPN_CVTLT");
            server2->setText("vpn.congty.vn:10443");
            CHECK(dlg2.directProfile().protocol == DirectProtocol::FortinetSsl);
            CHECK(server2->placeholderText().contains("10443")); // gợi ý cổng cho SSL-VPN
            type2->setCurrentIndex(1);
            app.processEvents();
            CHECK(dlg2.directProfile().protocol == DirectProtocol::FortinetIpsec);
            CHECK(!server2->placeholderText().contains("10443")); // IPsec: không có cổng
            // IPsec không nhận cổng -> không đóng; bỏ cổng thì đóng được.
            dlg2.accept();
            CHECK(dlg2.result() != QDialog::Accepted);
            server2->setText("119.17.206.59");
            dlg2.accept();
            CHECK(dlg2.result() == QDialog::Accepted);
        }
    }

    // ---- Hồ sơ tự thêm hiện ở tab "VPN đã cài sẵn"; thêm ở tab "VPN hệ thống" thì cửa sổ chuyển tab + chọn hồ sơ ----
    {
        QString addErr;
        CHECK(DirectProfileStore::add({"Test GP tu them", "gp.test.example", DirectProtocol::GlobalProtect}, &addErr));
        VpnControlWindow win2;
        win2.setAttribute(Qt::WA_DontShowOnScreen, true);
        win2.show();
        app.processEvents();
        auto* tabs = win2.findChild<QTabWidget*>();
        auto* third = win2.findChild<ThirdPartyVpnTab*>();
        auto* vpnTab2 = win2.findChild<VpnTab*>();
        CHECK(tabs && third && vpnTab2);
        if (tabs && third && vpnTab2)
        {
            auto* table = third->findChild<QTableWidget*>("thirdPartyTable");
            CHECK(table != nullptr);
            int row = -1;
            for (int r = 0; table && r < table->rowCount(); ++r)
                if (table->item(r, 1) && table->item(r, 1)->text() == "Test GP tu them")
                    row = r;
            CHECK(row >= 0);
            if (table && row >= 0)
            {
                CHECK(table->item(row, 0)->text().contains("tự thêm") && table->item(row, 0)->text().contains("GlobalProtect"));
                CHECK(table->item(row, 2)->text() == "gp.test.example");
            }
            // Tín hiệu từ tab "VPN hệ thống" -> chuyển sang tab "VPN đã cài sẵn" và chọn đúng hồ sơ; nút xóa hiện ra.
            tabs->setCurrentWidget(vpnTab2);
            emit vpnTab2->directProfileAdded("Test GP tu them", static_cast<int>(DirectProtocol::GlobalProtect));
            app.processEvents();
            CHECK(tabs->currentWidget() == third);
            CHECK(table && table->currentRow() == row && row >= 0);
            QPushButton* removeBtn = nullptr;
            for (QPushButton* b : third->findChildren<QPushButton*>())
                if (b->text().contains("Xóa hồ sơ tự thêm"))
                    removeBtn = b;
            CHECK(removeBtn != nullptr && removeBtn->isVisible());
            // Chọn một dòng KHÔNG phải tự thêm (nếu máy có hồ sơ quét được) thì nút xóa ẩn.
            for (int r = 0; table && removeBtn && r < table->rowCount(); ++r)
                if (table->item(r, 0) && !table->item(r, 0)->text().contains("tự thêm"))
                {
                    table->selectRow(r);
                    app.processEvents();
                    CHECK(!removeBtn->isVisible());
                    break;
                }
        }
        CHECK(DirectProfileStore::remove(DirectProtocol::GlobalProtect, "Test GP tu them"));
    }

    // ---- v1.35.0: NỐI NHIỀU VPN CÙNG LÚC + tab "Route trùng" (phiên giả - KHÔNG nối VPN thật, không tạo adapter, không UAC) ----
    {
        QString addErr;
        CHECK(DirectProfileStore::add({"Test Multi A", "multi-a.test.example", DirectProtocol::GlobalProtect}, &addErr));
        CHECK(DirectProfileStore::add({"Test Multi B", "multi-b.test.example", DirectProtocol::FortinetSsl}, &addErr));
        VpnControlWindow win3;
        win3.setAttribute(Qt::WA_DontShowOnScreen, true);
        win3.show();
        app.processEvents();
        auto* tabs3 = win3.findChild<QTabWidget*>();
        auto* third = win3.findChild<ThirdPartyVpnTab*>();
        auto* routeTab = third ? third->routePanel() : nullptr;
        auto* model = win3.findChild<RouteConflictModel*>();
        CHECK(tabs3 && third && routeTab && model);
        if (tabs3 && third && routeTab && model)
        {
            // "Route trùng" là nút của tab "VPN đã cài sẵn" + cửa sổ phụ (không còn tab riêng): cửa sổ ẩn mặc định; cảnh báo hiện trên nút + tiêu đề tab chủ
            const int routeIdx = tabs3->indexOf(third);
            CHECK(tabs3->count() == 4 && routeIdx >= 0 && tabs3->tabText(routeIdx).contains("VPN đã cài sẵn") && !tabs3->tabText(routeIdx).startsWith("⚠"));
            QDialog* routeDlg = third->routeDialog();
            QPushButton* routeBtn = third->findChild<QPushButton*>("routeButton");
            CHECK(routeDlg != nullptr && routeBtn != nullptr && routeTab->parentWidget() == routeDlg && routeDlg->parent() == third);
            CHECK(routeBtn && !routeBtn->isHidden() && routeBtn->isEnabled() && routeBtn->text().contains("Route trùng") && !routeBtn->text().startsWith("⚠"));
            CHECK(routeDlg && !routeDlg->isVisible());
            if (routeDlg)
                routeDlg->setAttribute(Qt::WA_DontShowOnScreen, true); // test: không hiện cửa sổ phụ lên màn hình người dùng
            auto* dupTable = routeTab->findChild<QTableWidget*>("routeDupTable");
            auto* uniTable = routeTab->findChild<QTableWidget*>("routeUniqueTable");
            auto* summary = routeTab->findChild<QLabel*>("routeSummaryLabel");
            auto* hint = routeTab->findChild<QLabel*>("routeDupHint");
            auto* resetBtn = routeTab->findChild<QPushButton*>("routeResetButton");
            CHECK(dupTable && uniTable && summary && hint && resetBtn);
            if (dupTable && uniTable && summary && hint && resetBtn)
            {
                // Chưa có VPN nào: báo rõ, không có hàng nào
                CHECK(routeTab->duplicateRowCount() == 0 && routeTab->uniqueRowCount() == 0 && !hint->isHidden() && hint->text().contains("Chưa phát hiện VPN") &&
                      summary->text().contains("0 VPN đang chạy") && !resetBtn->isEnabled());

                const auto tpA = DirectProfileStore::toThirdParty(DirectVpnProfile{"Test Multi A", "multi-a.test.example", DirectProtocol::GlobalProtect});
                const auto tpB = DirectProfileStore::toThirdParty(DirectVpnProfile{"Test Multi B", "multi-b.test.example", DirectProtocol::FortinetSsl});
                const QString keyA = tpA.clientName + "|" + tpA.name, keyB = tpB.clientName + "|" + tpB.name;
                auto* table = third->findChild<QTableWidget*>("thirdPartyTable");
                CHECK(table != nullptr && table->columnCount() == 5 && table->horizontalHeaderItem(4)->text() == "Trạng thái");
                auto rowOf = [&](const QString& name) {
                    for (int r = 0; table && r < table->rowCount(); ++r)
                        if (table->item(r, 1) && table->item(r, 1)->text() == name)
                            return r;
                    return -1;
                };
                auto buttonByText = [&](const QString& part) -> QPushButton* {
                    for (QPushButton* b : third->findChildren<QPushButton*>())
                        if (b->text().contains(part))
                            return b;
                    return nullptr;
                };
                CHECK(rowOf("Test Multi A") >= 0 && rowOf("Test Multi B") >= 0);
                CHECK(table && table->item(rowOf("Test Multi A"), 4)->text().isEmpty()); // chưa nối: cột trạng thái trống

                // Hai phiên cùng lúc: A đã nối, B đang nối
                third->addFakeSessionForTest(keyA, "Test Multi A", true);
                third->addFakeSessionForTest(keyB, "Test Multi B", false);
                app.processEvents();
                CHECK(third->activeSessionCount() == 2 && third->isDirectActive());
                const int rA = rowOf("Test Multi A"), rB = rowOf("Test Multi B");
                CHECK(table && table->item(rA, 4)->text() == "● Đã kết nối" && table->item(rB, 4)->text() == "⏳ Đang nối...");
                CHECK(table && table->item(rA, 4)->toolTip().contains("OneForAll - Test Multi A")); // mỗi VPN một adapter RIÊNG, tên theo hồ sơ
                third->addFakeSessionForTest(keyA, "Test Multi A", true); // cùng hồ sơ nối lần hai: bị bỏ qua
                CHECK(third->activeSessionCount() == 2);
                // Nút theo từng dòng: chọn dòng đã nối -> "Ngắt VPN này" + "Ngắt tất cả"; chọn dòng chưa nối -> "Kết nối trực tiếp"
                table->selectRow(rA);
                app.processEvents();
                QPushButton* stopOne = buttonByText("Ngắt VPN này");
                QPushButton* stopAll = buttonByText("Ngắt tất cả");
                QPushButton* connectBtn = buttonByText("Kết nối trực tiếp");
                CHECK(stopOne && stopAll && connectBtn && !stopOne->isHidden() && !stopAll->isHidden() && connectBtn->isHidden());
                CHECK(!buttonByText("Quét lại")->isHidden() && buttonByText("Quét lại")->isEnabled()); // quét lại được cả khi đang nối

                // Tuyến của hai VPN: một route trùng + hai route không trùng (kèm chồng lấn)
                auto R = [](const char* s2) {
                    IpRoute r;
                    DirectVpn::parseRoute(QString::fromLatin1(s2), &r);
                    return r;
                };
                model->setRoutes(keyA, {R("10.0.0.0/8"), R("172.16.6.0/24")});
                model->setRoutes(keyB, {R("172.16.6.0/24"), R("192.168.60.0/24"), R("10.5.0.0/16")});
                app.processEvents(); // bảng dựng lại ở vòng sự kiện kế tiếp
                CHECK(routeTab->duplicateRowCount() == 1 && routeTab->uniqueRowCount() == 3 && hint->isHidden());
                CHECK(tabs3->tabText(routeIdx).contains("1 route trùng") && tabs3->tabText(routeIdx).startsWith("⚠") && tabs3->tabText(routeIdx).contains("VPN đã cài sẵn"));
                // Có route trùng: nút "Route trùng" đổi sang cảnh báo có số (cửa sổ phụ KHÔNG tự bật lên - không làm phiền người dùng), bấm nút mới mở
                CHECK(routeBtn->text().startsWith("⚠") && routeBtn->text().contains("(1)") && routeDlg && !routeDlg->isVisible());
                routeBtn->click();
                app.processEvents();
                CHECK(routeDlg->isVisible() && routeTab->isVisible());
                CHECK(summary->text().contains("2 VPN đang chạy (2 do app nối, 0 của phần mềm khác)") && summary->text().contains("1 route trùng") &&
                      summary->text().contains("3 route không trùng"));
                CHECK(dupTable->columnCount() == 4 && dupTable->horizontalHeaderItem(0)->text() == "Mạng đích" &&
                      dupTable->horizontalHeaderItem(1)->text() == "Test Multi A" && dupTable->horizontalHeaderItem(2)->text() == "Test Multi B" &&
                      dupTable->horizontalHeaderItem(3)->text() == "Đang dùng");
                CHECK(dupTable->item(0, 0)->text() == "172.16.6.0/24");
                auto checkAt = [&](int row, int col) -> QCheckBox* {
                    QWidget* w = dupTable->cellWidget(row, col);
                    return w ? w->findChild<QCheckBox*>("routeCheck") : nullptr;
                };
                QCheckBox* cbA = checkAt(0, 1);
                QCheckBox* cbB = checkAt(0, 2);
                CHECK(cbA && cbB && cbA->isChecked() && !cbB->isChecked());                  // mặc định: VPN nối trước (A)
                CHECK(dupTable->item(0, 3)->text().contains("Test Multi A") && dupTable->item(0, 3)->text().contains("mặc định"));
                // Bảng dưới: route không trùng, theo thứ tự nối; ghi chú chồng lấn (route dài hơn thắng)
                CHECK(uniTable->item(0, 0)->text() == "10.0.0.0/8" && uniTable->item(0, 1)->text() == "Test Multi A");
                CHECK(uniTable->item(0, 2)->text().contains("10.5.0.0/16 của Test Multi B") && uniTable->item(0, 2)->text().contains("dài hơn"));
                bool noteIn = false;
                for (int r = 0; r < uniTable->rowCount(); ++r)
                    if (uniTable->item(r, 0)->text() == "10.5.0.0/16")
                        noteIn = uniTable->item(r, 2)->text().contains("nằm trong 10.0.0.0/8 của Test Multi A");
                CHECK(noteIn);

                // Tích VPN B: B được chọn, A bỏ tích (ô tích hoạt động như nút radio)
                if (cbA && cbB)
                {
                    cbB->setChecked(true);
                    app.processEvents();
                    cbA = checkAt(0, 1);
                    cbB = checkAt(0, 2);
                    CHECK(model->preferredFor(R("172.16.6.0/24")) == keyB && cbB->isChecked() && !cbA->isChecked());
                    CHECK(dupTable->item(0, 3)->text().contains("Test Multi B") && dupTable->item(0, 3)->text().contains("bạn chọn") && resetBtn->isEnabled());
                    // Bỏ tích VPN đang chọn: không cho (luôn phải có đúng một VPN được chọn cho mỗi route trùng)
                    cbB->setChecked(false);
                    app.processEvents();
                    cbB = checkAt(0, 2);
                    CHECK(cbB->isChecked() && model->preferredFor(R("172.16.6.0/24")) == keyB);
                    // Về mặc định
                    resetBtn->click();
                    app.processEvents();
                    cbA = checkAt(0, 1);
                    cbB = checkAt(0, 2);
                    CHECK(cbA->isChecked() && !cbB->isChecked() && !resetBtn->isEnabled() && model->preferredFor(R("172.16.6.0/24")) == keyA);
                }
                // Hai VPN không còn trùng sau khi ngắt A: bảng trống, gợi ý đổi, tiêu đề tab hết cảnh báo
                third->removeFakeSessionForTest(keyA);
                app.processEvents();
                CHECK(third->activeSessionCount() == 1 && routeTab->duplicateRowCount() == 0 && !hint->isHidden() && hint->text().contains("Mới có một VPN"));
                CHECK(!tabs3->tabText(routeIdx).startsWith("⚠") && !tabs3->tabText(routeIdx).contains("route trùng") && routeTab->uniqueRowCount() == 3);
                CHECK(routeBtn->text().startsWith("🔀") && !routeBtn->text().contains("(")); // hết trùng: nút hết cảnh báo
                // Đóng cửa sổ chính phải ẩn cả cửa sổ phụ Route trùng (cửa sổ phụ độc lập - không tự ẩn theo cửa sổ cha)
                third->hideSubWindows();
                app.processEvents();
                CHECK(!routeDlg->isVisible());
                // Ngắt tất cả (phiên giả bị gỡ ngay)
                third->addFakeSessionForTest(keyA, "Test Multi A", true);
                app.processEvents();
                table->selectRow(rowOf("Test Multi A"));
                app.processEvents();
                QPushButton* stopAll2 = buttonByText("Ngắt tất cả");
                CHECK(stopAll2 && !stopAll2->isHidden());
                if (stopAll2)
                    stopAll2->click();
                app.processEvents();
                CHECK(third->activeSessionCount() == 0 && !third->isDirectActive() && routeTab->uniqueRowCount() == 0 && !hint->isHidden() &&
                      hint->text().contains("Chưa phát hiện VPN"));
                CHECK(table->item(rowOf("Test Multi A"), 4)->text().isEmpty());
            }
        }
        CHECK(DirectProfileStore::remove(DirectProtocol::GlobalProtect, "Test Multi A"));
        CHECK(DirectProfileStore::remove(DirectProtocol::FortinetSsl, "Test Multi B"));
    }

    // ---- v1.37.0: route trùng xét CẢ VPN của phần mềm khác (bộ quét bảng định tuyến được thay bằng hàm giả - không đọc VPN thật của máy) ----
    {
        QString addErr;
        CHECK(DirectProfileStore::add({"Test Ext A", "ext-a.test.example", DirectProtocol::GlobalProtect}, &addErr));
        g_fakeExternal.clear();
        VpnControlWindow win4;
        win4.setAttribute(Qt::WA_DontShowOnScreen, true);
        win4.show();
        app.processEvents();
        auto* tabs4 = win4.findChild<QTabWidget*>();
        auto* third = win4.findChild<ThirdPartyVpnTab*>();
        auto* panel = third ? third->routePanel() : nullptr;
        auto* model = win4.findChild<RouteConflictModel*>();
        CHECK(tabs4 && third && panel && model);
        if (tabs4 && third && panel && model)
        {
            QDialog* dlg = third->routeDialog();
            if (dlg)
                dlg->setAttribute(Qt::WA_DontShowOnScreen, true);
            QPushButton* routeBtn = third->findChild<QPushButton*>("routeButton");
            auto* dupTable = panel->findChild<QTableWidget*>("routeDupTable");
            auto* uniTable = panel->findChild<QTableWidget*>("routeUniqueTable");
            auto* summary = panel->findChild<QLabel*>("routeSummaryLabel");
            CHECK(routeBtn && dupTable && uniTable && summary);
            const int tabIdx = tabs4->indexOf(third);
            auto R = [](const char* s2) {
                IpRoute r;
                DirectVpn::parseRoute(QString::fromLatin1(s2), &r);
                return r;
            };
            auto ext = [&](const char* id, const char* name, quint32 cost, std::initializer_list<const char*> nets) {
                VpnRoutes::ExternalVpn e;
                e.id = id;
                e.name = QString::fromUtf8(name);
                for (const char* n : nets)
                {
                    e.routes << R(n);
                    e.costs.insert(QString::fromLatin1(n), cost);
                }
                return e;
            };
            auto checkAt = [&](int row, int col) -> QCheckBox* {
                QWidget* w = dupTable->cellWidget(row, col);
                return w ? w->findChild<QCheckBox*>("routeCheck") : nullptr;
            };

            // Bộ quét chạy định kỳ (4 giây) CHỈ khi cửa sổ hiện: hiện thì chạy, ẩn thì dừng
            QTimer* scanTimer = nullptr;
            for (QTimer* t : win4.findChildren<QTimer*>(QString(), Qt::FindDirectChildrenOnly))
                if (t->interval() == 4000)
                    scanTimer = t;
            CHECK(scanTimer != nullptr && scanTimer->isActive());
            win4.hide();
            CHECK(scanTimer && !scanTimer->isActive());
            win4.show();
            app.processEvents();
            CHECK(scanTimer && scanTimer->isActive());

            CHECK(model->externalCount() == 0 && panel->duplicateRowCount() == 0);

            // 1) Hai VPN của phần mềm khác khai trùng nhau (không có VPN do app nối): vẫn báo trùng, nhưng không có gì để đổi -> ô tích bị khóa
            g_fakeExternal = {ext("ext:forti", "FortiClient – Ethernet 3", 2, {"172.16.0.0/16", "192.168.8.0/24"}),
                              ext("ext:wg", "WireGuard – wg0", 25, {"172.16.0.0/16", "10.200.0.0/16"})};
            win4.refreshExternalRoutes();
            app.processEvents();
            CHECK(model->externalCount() == 2 && model->isExternal("ext:forti"));
            CHECK(panel->duplicateRowCount() == 1 && panel->uniqueRowCount() == 2); // 192.168.8.0/24 + 10.200.0.0/16
            CHECK(tabs4->tabText(tabIdx).startsWith("⚠") && tabs4->tabText(tabIdx).contains("1 route trùng"));
            CHECK(routeBtn->text().startsWith("⚠") && routeBtn->text().contains("(1)"));
            CHECK(summary->text().contains("2 VPN đang chạy (0 do app nối, 2 của phần mềm khác)") && summary->text().contains("1 route trùng"));
            CHECK(dupTable->columnCount() == 4 && dupTable->horizontalHeaderItem(1)->text().contains("(ngoài app)") &&
                  dupTable->horizontalHeaderItem(2)->text().contains("(ngoài app)"));
            CHECK(dupTable->item(0, 0)->text() == "172.16.0.0/16");
            QCheckBox* cbF = checkAt(0, 1);
            QCheckBox* cbW = checkAt(0, 2);
            CHECK(cbF && cbW && !cbF->isEnabled() && !cbW->isEnabled()); // cả hai đều của phần mềm khác: One for ALL không đổi được
            CHECK(dupTable->item(0, 3)->text().contains("FortiClient") && dupTable->item(0, 3)->text().contains("metric 2")); // người thắng THẬT theo metric
            // Route không trùng của VPN ngoài cũng hiện ở bảng dưới, kèm "(ngoài app)"
            bool uniqueExt = false;
            for (int r = 0; r < uniTable->rowCount(); ++r)
                if (uniTable->item(r, 0)->text() == "10.200.0.0/16")
                    uniqueExt = uniTable->item(r, 1)->text().contains("WireGuard") && uniTable->item(r, 1)->text().contains("(ngoài app)");
            CHECK(uniqueExt);

            // 2) Thêm VPN do app nối khai cùng route: có cột thứ ba, ô tích của nó bật được. Mặc định ưu tiên VPN lên TRƯỚC (FortiClient)
            //    nên route của VPN do app nối bị hạ metric ngay
            const auto tpA = DirectProfileStore::toThirdParty(DirectVpnProfile{"Test Ext A", "ext-a.test.example", DirectProtocol::GlobalProtect});
            const QString keyA = tpA.clientName + "|" + tpA.name;
            third->addFakeSessionForTest(keyA, "Test Ext A", true);
            model->setRoutes(keyA, {R("172.16.0.0/16")});
            app.processEvents();
            CHECK(dupTable->columnCount() == 5 && dupTable->horizontalHeaderItem(3)->text() == "Test Ext A");
            CHECK(summary->text().contains("3 VPN đang chạy (1 do app nối, 2 của phần mềm khác)"));
            QCheckBox* cbApp = checkAt(0, 3);
            CHECK(cbApp && cbApp->isEnabled() && checkAt(0, 1)->isEnabled() && !cbApp->isChecked() && checkAt(0, 1)->isChecked());
            CHECK(model->desiredMetrics(keyA).size() == 1 && model->desiredMetrics(keyA)[0].metric == VpnRoutes::kDemotedMetric);
            // Tích VPN do app nối: nó thắng (metric tổng 1 so với 2 của FortiClient) và route của nó được trả metric ưu tiên
            cbApp->setChecked(true);
            app.processEvents();
            CHECK(model->preferredFor(R("172.16.0.0/16")) == keyA && model->desiredMetrics(keyA)[0].metric == VpnRoutes::kActiveMetric);
            CHECK(dupTable->item(0, 4)->text().contains("Test Ext A") && dupTable->item(0, 4)->text().contains("bạn chọn"));
            // 3) VPN ngoài có metric thật THẤP hơn (0): chọn VPN của app cũng không thắng được - giao diện phải nói thẳng, không nói dối
            g_fakeExternal[0] = ext("ext:forti", "FortiClient – Ethernet 3", 0, {"172.16.0.0/16", "192.168.8.0/24"});
            win4.refreshExternalRoutes();
            app.processEvents();
            const QString line = dupTable->item(0, 4)->text();
            CHECK(line.contains("FortiClient") && line.contains("metric 0") && line.contains("Test Ext A") && line.contains("không đổi được từ đây"));
            // 4) VPN ngoài ngắt (biến khỏi bảng định tuyến): chỉ còn hai VPN ngoài+app không trùng; lần quét kế tiếp cập nhật cả cảnh báo
            g_fakeExternal.clear();
            win4.refreshExternalRoutes();
            app.processEvents();
            CHECK(model->externalCount() == 0 && panel->duplicateRowCount() == 0 && !tabs4->tabText(tabIdx).startsWith("⚠") && routeBtn->text().startsWith("🔀"));
            CHECK(summary->text().contains("1 VPN đang chạy (1 do app nối, 0 của phần mềm khác)"));
            // Quét lại cùng kết quả: mô hình KHÔNG phát changed() nên bảng không bị dựng lại (không làm mất ô tích đang bấm)
            int changedCount = 0;
            QObject::connect(model, &RouteConflictModel::changed, [&]() { ++changedCount; });
            win4.refreshExternalRoutes();
            win4.refreshExternalRoutes();
            app.processEvents();
            CHECK(model->externalCount() == 0 && changedCount == 0);
            third->removeFakeSessionForTest(keyA);
            app.processEvents();
        }
        CHECK(DirectProfileStore::remove(DirectProtocol::GlobalProtect, "Test Ext A"));
    }

    // Chỉ đọc, an toàn - liệt kê kết nối VPN Windows THẬT trên máy build (có thể rỗng nếu chưa khai
    // báo VPN nào, đó vẫn là kết quả hợp lệ).
    QString error;
    const auto connections = VpnController::listConnections(&error);
    std::printf("Get-VpnConnection that: tim thay %d ket noi%s%s\n", static_cast<int>(connections.size()),
               error.isEmpty() ? "" : " (loi: ", error.isEmpty() ? "" : qPrintable(error + ")"));
    for (const auto& c : connections)
        std::printf("  - %s [%s] %s\n", qPrintable(c.name), qPrintable(c.connectionStatus), qPrintable(c.tunnelType));
    CHECK(true); // tới được đây tức là gọi PowerShell thật không crash

    std::printf("passed=%d failed=%d\n", g_pass, g_fail);
    std::printf("\nLUU Y: them/xoa/ket noi/ngat ket noi VPN that can tai khoan VPN that va phai tu kiem\n");
    std::printf("tra tay - khong phu hop de chay trong test tu dong.\n");
    return g_fail == 0 ? 0 : 1;
}
