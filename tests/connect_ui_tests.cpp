// Kiểm thử "khói" cho giao diện Connect Together: dựng cửa sổ, không crash, đóng rồi mở lại vẫn chạy.
// KHÔNG kiểm thử chia sẻ chuột/bàn phím thật hay ghép đôi qua 2 máy thật - những phần đó cần tự kiểm tra
// tay. Cửa sổ thật có cài hook toàn cục nhưng luôn ở trạng thái trong suốt (không active) trong test này.
// Build: cmake --build build --target connect_ui_tests && build\connect_ui_tests.exe
#include <QApplication>
#include <QTabWidget>
#include <QTemporaryDir>
#include "TestDataDir.h"
#include <QThread>
#include <cstdio>

#include "core/AppPaths.h"
#include "tools/connect/ConnectWindow.h"
#include "tools/connect/GridTab.h"
#include <QCheckBox>
#include <QPushButton>
#include "tools/connect/engine/ConnectSessionController.h"

static int g_fail = 0, g_pass = 0;
#define CHECK(cond)                                                            \
    do {                                                                       \
        if (cond) { ++g_pass; }                                                \
        else { ++g_fail; std::printf("FAIL line %d: %s\n", __LINE__, #cond); } \
    } while (0)

int main(int argc, char** argv)
{
    QApplication app(argc, argv);

    // TRƯỚC KHI dựng cửa sổ (nó khởi tạo LocalIdentityStore/PeerStore/Logger): ép dữ liệu vào thư mục tạm -
    // test không được đọc/ghi danh tính + khóa ghép đôi thật của người dùng, cũng không tự kết nối tới các
    // máy họ đã ghép đôi.
    TestDataDir dataDir;
    CHECK(dataDir.isValid());
    AppPaths::setDataDirOverride(dataDir.path());

    ConnectWindow win;
    win.setAttribute(Qt::WA_DontShowOnScreen, true);
    win.show();
    app.processEvents();
    CHECK(true); // tới được đây tức là không crash

    auto* tabs = win.findChild<QTabWidget*>();
    CHECK(tabs != nullptr && tabs->count() == 3);
    if (tabs)
    {
        for (int i = 1; i < tabs->count(); ++i)
        {
            tabs->setCurrentIndex(i);
            app.processEvents();
        }
        tabs->setCurrentIndex(0);
        app.processEvents();
    }

    // Tab "Lưới máy" (v1.38.0): không có máy nào ghép đôi trong môi trường kiểm thử này, nên chỉ kiểm
    // không crash + đẩy lưới chỉ-có-chính-mình (luôn hợp lệ, không cần phiên tới ai) qua đúng nút bấm thật.
    auto* gridTab = win.findChild<GridTab*>();
    CHECK(gridTab != nullptr);
    if (gridTab)
    {
        auto* applyBtn = gridTab->findChild<QPushButton*>();
        CHECK(applyBtn != nullptr);
        if (applyBtn)
        {
            applyBtn->click();
            app.processEvents();
        }
    }

    // Đóng cửa sổ dừng controller; MỞ LẠI phải chạy lại (cửa sổ được ConnectTool tái dùng, không tạo mới -
    // trước đây mở lại thì cửa sổ hiện ra bình thường nhưng controller đã chết cho tới khi khởi động lại
    // cả ứng dụng).
    auto* controller = win.findChild<ConnectSessionController*>();
    CHECK(controller != nullptr);
    if (controller)
    {
        CHECK(controller->isRunning());
        CHECK(controller->listenPort() != 0);
        CHECK(!controller->isHookActive());
        CHECK(controller->pairedPeers().isEmpty()); // đang dùng thư mục dữ liệu tạm, không phải dữ liệu thật

        win.close();
        app.processEvents();
        CHECK(!controller->isRunning());
        CHECK(controller->listenPort() == 0);

        win.show();
        app.processEvents();
        CHECK(controller->isRunning());
        CHECK(controller->listenPort() != 0);
        CHECK(!controller->isHookActive());
    }

    if (qEnvironmentVariableIsSet("CONNECT_UI_SHOTS"))
    {
        const QString dir = qEnvironmentVariable("CONNECT_UI_SHOTS");
        const char* names[] = {"pairing", "peers", "grid"};
        for (int i = 0; i < 3 && tabs; ++i)
        {
            tabs->setCurrentIndex(i);
            for (int k = 0; k < 10; ++k)
            {
                app.processEvents();
                QThread::msleep(20);
            }
            win.grab().save(dir + "/" + names[i] + ".png");
        }
    }

    win.close();
    app.processEvents();

    // v1.19.23: công tắc đồng bộ clipboard điều khiển đúng controller của cửa sổ.
    {
        auto* clipCheck = win.findChild<QCheckBox*>("clipboardSharingCheck");
        auto* ctl = win.findChild<ConnectSessionController*>();
        CHECK(clipCheck && ctl);
        if (clipCheck && ctl)
        {
            CHECK(clipCheck->isChecked() && ctl->isClipboardSharingEnabled());
            clipCheck->setChecked(false);
            CHECK(!ctl->isClipboardSharingEnabled());
            clipCheck->setChecked(true);
            CHECK(ctl->isClipboardSharingEnabled());
        }
    }

    std::printf("passed=%d failed=%d\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
