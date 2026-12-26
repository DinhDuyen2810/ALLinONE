#include "ThirdPartyVpnTab.h"

#include "RouteConflictsPanel.h"
#include "VpnUiStyle.h"
#include "core/AppPaths.h"
#include "direct/CredentialStore.h"
#include "direct/DirectVpnSession.h"
#include "direct/WintunAdapter.h"
#include "engine/DirectProfileStore.h"
#include "engine/ThirdPartyVpnScanner.h"
#include "engine/VpnRouteConflicts.h"

#include <QCheckBox>
#include <QColor>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFile>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSaveFile>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QVBoxLayout>

#include <utility>

namespace
{
// Chỉ nhớ TÊN ĐĂNG NHẬP theo máy chủ cho tiện (không phải bí mật) - mật khẩu không bao giờ được lưu.
const QString kUsersFile = QStringLiteral("vpn_direct_users.json");

QString rememberedUser(const QString& server)
{
    QFile f(AppPaths::profileFile(kUsersFile));
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return QJsonDocument::fromJson(f.readAll()).object().value(server).toString();
}

void rememberUser(const QString& server, const QString& user)
{
    QJsonObject o;
    QFile in(AppPaths::profileFile(kUsersFile));
    if (in.open(QIODevice::ReadOnly))
        o = QJsonDocument::fromJson(in.readAll()).object();
    in.close();
    o.insert(server, user);
    QSaveFile out(AppPaths::profileFile(kUsersFile));
    if (out.open(QIODevice::WriteOnly))
    {
        out.write(QJsonDocument(o).toJson());
        out.commit();
    }
}

/// "ab12cd..." -> "AB:12:CD:..." (dễ đối chiếu với vân tay quản trị viên cung cấp).
QString prettyFingerprint(const QString& hex)
{
    QString out;
    for (int i = 0; i + 1 < hex.size(); i += 2)
    {
        if (!out.isEmpty())
            out += ':';
        out += hex.mid(i, 2).toUpper();
    }
    return out;
}
} // namespace

ThirdPartyVpnTab::ThirdPartyVpnTab(QWidget* parent)
    : QWidget(parent)
{
    buildUi();
    reload();
}

ThirdPartyVpnTab::~ThirdPartyVpnTab()
{
    shutdownDirect(5000);
}

void ThirdPartyVpnTab::setRouteModel(RouteConflictModel* model)
{
    if (m_routeModel == model)
        return;
    m_routeModel = model;
    if (!m_routeModel)
        return;
    if (!m_routePanel)
    {
        // Cửa sổ phụ "Route trùng" (không chặn, tái dùng): mở bằng nút ở hàng nút; nút đổi màu + có số khi có route trùng.
        m_routeDialog = new QDialog(this);
        m_routeDialog->setObjectName("routeDialog");
        m_routeDialog->setWindowTitle(QStringLiteral("Route trùng giữa các VPN"));
        auto* dlgLayout = new QVBoxLayout(m_routeDialog);
        dlgLayout->setContentsMargins(14, 12, 14, 14);
        m_routePanel = new RouteConflictsPanel(m_routeModel, m_routeDialog);
        dlgLayout->addWidget(m_routePanel, 1);
        m_routeDialog->resize(860, 580);
        m_routeBtn->setVisible(true);
        connect(m_routePanel, &RouteConflictsPanel::duplicateCountChanged, this, [this](int count) {
            m_routeBtn->setText(count > 0 ? QStringLiteral("⚠ Route trùng (%1)").arg(count) : QStringLiteral("🔀 Route trùng"));
            m_routeBtn->setStyleSheet(count > 0 ? VpnUi::warnButtonStyle() : VpnUi::buttonStyle());
            emit duplicateRouteCountChanged(count);
        });
    }
    // Mô hình đổi ưu tiên route trùng -> chuyển metric mới xuống ĐÚNG phiên (tiến trình phụ của VPN đó đổi metric tuyến).
    connect(m_routeModel, &RouteConflictModel::metricsChanged, this, [this](const QString& id, const QList<RouteMetric>& items) {
        Active* a = m_active.value(id);
        if (a && a->session)
            a->session->setRouteMetrics(items);
    });
}

void ThirdPartyVpnTab::hideSubWindows()
{
    if (m_routeDialog)
        m_routeDialog->hide();
}

bool ThirdPartyVpnTab::isDirectActive() const
{
    return !m_active.isEmpty();
}

void ThirdPartyVpnTab::shutdownDirect(int waitMs)
{
    // Báo CẢ HAI/NHIỀU tiến trình phụ thoát trước rồi mới chờ từng cái: chúng gỡ tuyến + xóa adapter SONG SONG.
    for (Active* a : std::as_const(m_active))
        if (a->session)
            a->session->requestQuit();
    for (Active* a : std::as_const(m_active))
        if (a->session)
            a->session->shutdown(waitMs);
    const QStringList keys = m_active.keys();
    for (const QString& k : keys)
        finishActive(k);
}

void ThirdPartyVpnTab::clearPending(Active* a)
{
    if (!a)
        return;
    a->pendingSave = false;
    a->pendingUser.clear();
    a->pendingPass.fill(QChar(0));
    a->pendingPass.clear();
    a->pendingPsk.fill(QChar(0));
    a->pendingPsk.clear();
}

void ThirdPartyVpnTab::finishActive(const QString& key)
{
    Active* a = m_active.take(key);
    if (!a)
        return;
    clearPending(a);
    if (m_routeModel)
        m_routeModel->removeSession(key); // các route của VPN này biến mất; VPN còn lại được trả metric ưu tiên nếu hết trùng
    if (a->session)
        a->session->deleteLater();
    delete a;
}

QString ThirdPartyVpnTab::uniqueAdapterName(const QString& profileName) const
{
    const QString base = DirectVpn::adapterNameForProfile(profileName);
    QString candidate = base;
    for (int n = 2; n < 100; ++n)
    {
        bool taken = false;
        for (const Active* a : m_active)
            taken = taken || a->adapterName.compare(candidate, Qt::CaseInsensitive) == 0;
        if (!taken)
            break;
        candidate = DirectVpn::sanitizeAdapterName(base.left(54) + QStringLiteral(" (%1)").arg(n));
    }
    return candidate;
}

QString ThirdPartyVpnTab::stateText(const QString& key) const
{
    const Active* a = m_active.value(key);
    if (!a)
        return {};
    return a->connected ? QStringLiteral("● Đã kết nối") : QStringLiteral("⏳ Đang nối...");
}

void ThirdPartyVpnTab::wireSession(Active* a)
{
    DirectVpnSession* s = a->session;
    const QString key = a->key;
    connect(s, &DirectVpnSession::statusChanged, this, [this, key](const QString& text) {
        if (const Active* act = m_active.value(key))
            m_directLabel->setText(QStringLiteral("⏳ %1: %2").arg(act->name, text));
    });
    connect(s, &DirectVpnSession::otpRequested, this, [this, key](const QString& prompt, bool push) {
        const Active* act = m_active.value(key);
        if (!act)
            return;
        bool ok = false;
        QString text = prompt.isEmpty() ? QStringLiteral("Nhập mã xác thực 2 lớp (OTP):") : prompt;
        if (push)
            text += QStringLiteral("\n\n(Để TRỐNG rồi bấm OK để nhận thông báo đẩy FortiToken trên điện thoại.)");
        const QString code = QInputDialog::getText(this, QStringLiteral("Mã xác thực (OTP) - %1").arg(act->name), text, QLineEdit::Normal, QString(), &ok);
        Active* now = m_active.value(key); // hộp thoại chạy vòng sự kiện riêng: phiên có thể đã kết thúc trong lúc chờ
        if (!now || !now->session)
            return;
        if (!ok)
        {
            now->session->disconnectVpn();
            return;
        }
        now->session->sendOtp(code.trimmed());
    });
    connect(s, &DirectVpnSession::certificateUntrusted, this,
            [this, key](const QString& hostPort, const QString& sha256, const QString& subject, const QString& issuer) {
                const auto ans = QMessageBox::warning(
                    this, QStringLiteral("Chứng chỉ máy chủ chưa được tin cậy"),
                    QStringLiteral("Windows không xác thực được chứng chỉ của máy chủ VPN %1 (thường gặp khi FortiGate dùng "
                                   "chứng chỉ mặc định tự ký - FortiClient cũng hỏi đúng câu này).\n\n"
                                   "Chủ thể: %2\nCấp bởi: %3\n\nVân tay SHA-256:\n%4\n\n"
                                   "Chỉ tin cậy nếu vân tay này KHỚP với vân tay bộ phận IT của bạn cung cấp (hoặc với "
                                   "vân tay FortiClient từng hiện). Tin cậy chứng chỉ này và tiếp tục kết nối?")
                        .arg(hostPort, subject, issuer, prettyFingerprint(sha256)),
                    QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
                Active* now = m_active.value(key);
                if (!now || !now->session)
                    return;
                if (ans == QMessageBox::Yes)
                    now->session->trustAndRetry(hostPort, sha256);
                else
                    now->session->disconnectVpn();
            });
    connect(s, &DirectVpnSession::routesReported, this, [this, key](const QList<IpRoute>& routes) {
        if (m_routeModel && m_active.contains(key))
            m_routeModel->setRoutes(key, routes);
    });
    connect(s, &DirectVpnSession::connected, this, [this, key](const QString& summary) {
        Active* act = m_active.value(key);
        if (!act)
            return;
        act->connected = true;
        QString saved;
        if (act->pendingSave)
        {
            // Chỉ lưu SAU khi đăng nhập thành công - không bao giờ lưu một mật khẩu sai.
            QString err;
            bool ok = CredentialStore::save(act->server, act->pendingUser, act->pendingPass, &err);
            if (ok && act->ipsec && !act->pendingPsk.isEmpty())
                ok = CredentialStore::save(act->server + QStringLiteral("|psk"), QStringLiteral("psk"), act->pendingPsk, &err);
            saved = ok ? QStringLiteral(" · đã lưu tài khoản (lần sau chỉ cần bấm Kết nối)") : QStringLiteral(" · ⚠ ") + err;
        }
        clearPending(act);
        QString dup;
        if (m_routeModel)
        {
            const int n = m_routeModel->conflictCountFor(key);
            if (n > 0)
                dup = QStringLiteral(" · ⚠ %1 route trùng với VPN khác - bấm nút \"Route trùng\" để chọn VPN ưu tiên (mặc định: VPN lên trước)").arg(n);
        }
        m_directLabel->setText(QStringLiteral("✓ Đã kết nối trực tiếp \"%1\" - %2%3%4").arg(act->name, summary, saved, dup));
        reload();
    });
    connect(s, &DirectVpnSession::ended, this, [this, key](bool wasConnected, const QString& message) {
        Active* act = m_active.value(key);
        if (!act)
            return;
        const QString name = act->name;
        QString extra;
        // Tài khoản đã lưu bị máy chủ từ chối (đổi mật khẩu, khóa tài khoản...) -> xóa để lần sau hỏi lại.
        const bool badCredentials = message.contains(QStringLiteral("Sai tên đăng nhập")) ||
                                    message.contains(QStringLiteral("bị từ chối")) ||
                                    message.contains(QStringLiteral("không có quyền"));
        if (!wasConnected && act->usingSaved && badCredentials)
        {
            CredentialStore::remove(act->server);
            extra = QStringLiteral(" Đã xóa tài khoản đã lưu - lần sau sẽ hỏi lại.");
        }
        m_directLabel->setText(wasConnected ? QStringLiteral("Đã ngắt kết nối \"%1\". %2").arg(name, message)
                                            : QStringLiteral("⚠ Không kết nối được \"%1\": %2%3").arg(name, message, extra));
        finishActive(key);
        reload();
    });
}

void ThirdPartyVpnTab::addFakeSessionForTest(const QString& profileKey, const QString& displayName, bool connected)
{
    if (m_active.contains(profileKey))
        return;
    auto* a = new Active;
    a->key = profileKey;
    a->name = displayName;
    a->connected = connected;
    a->fake = true;
    a->adapterName = uniqueAdapterName(displayName);
    m_active.insert(profileKey, a);
    if (m_routeModel)
        m_routeModel->addSession(profileKey, displayName);
    reload();
}

void ThirdPartyVpnTab::removeFakeSessionForTest(const QString& profileKey)
{
    finishActive(profileKey);
    reload();
}

void ThirdPartyVpnTab::buildUi()
{
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(10, 10, 10, 10);
    root->setSpacing(10);

    auto* hint = new QLabel(
        "Các kết nối VPN đã cấu hình sẵn trên máy (FortiClient, GlobalProtect, OpenVPN, Cisco, V2-VPN-Client) và các hồ sơ bạn TỰ THÊM ở tab "
        "\"VPN hệ thống\" (nút \"Thêm hồ sơ\" → GlobalProtect/FortiClient). Hồ sơ FortiClient SSL-VPN/IPsec và GlobalProtect KẾT NỐI "
        "TRỰC TIẾP được ngay tại đây bằng tài khoản cơ quan (có thể lưu tài khoản - mã hóa bởi Windows; cần bấm Yes ở hộp thoại "
        "Administrator). NỐI NHIỀU VPN CÙNG LÚC: chọn từng hồ sơ rồi bấm Kết nối (mỗi VPN một adapter riêng); hai VPN khai trùng mạng "
        "đích (kể cả VPN của phần mềm khác trên máy) thì chọn VPN ưu tiên ở nút \"Route trùng\". Hồ sơ khác: bấm \"Mở phần mềm\". Ứng dụng không đọc mật khẩu đã "
        "lưu của các phần mềm đó.",
        this);
    hint->setWordWrap(true);
    hint->setStyleSheet(VpnUi::bannerStyle("info"));
    root->addWidget(hint);

    auto* topRow = new QHBoxLayout();
    m_refreshBtn = new QPushButton("🔄 Quét lại", this);
    m_refreshBtn->setStyleSheet(VpnUi::buttonStyle());
    m_refreshBtn->setCursor(Qt::PointingHandCursor);
    connect(m_refreshBtn, &QPushButton::clicked, this, &ThirdPartyVpnTab::onRefreshClicked);
    topRow->addWidget(m_refreshBtn);

    // "Route trùng" (gộp từ tab cũ): cửa sổ phụ chọn VPN ưu tiên khi hai VPN khai cùng mạng đích. Ẩn tới khi có mô hình (setRouteModel).
    m_routeBtn = new QPushButton("🔀 Route trùng", this);
    m_routeBtn->setObjectName("routeButton");
    m_routeBtn->setStyleSheet(VpnUi::buttonStyle());
    m_routeBtn->setCursor(Qt::PointingHandCursor);
    m_routeBtn->setToolTip("Xem các route trùng giữa MỌI VPN đang chạy trên máy (do One for ALL nối lẫn của phần mềm khác như FortiClient, WireGuard, VPN của Windows) "
                           "và chọn VPN máy ưu tiên dùng cho từng route.");
    m_routeBtn->setVisible(false);
    connect(m_routeBtn, &QPushButton::clicked, this, [this]() {
        if (!m_routeDialog)
            return;
        m_routeDialog->show();
        m_routeDialog->raise();
        m_routeDialog->activateWindow();
    });
    topRow->addWidget(m_routeBtn);
    topRow->addStretch();

    m_directBtn = new QPushButton("🔌 Kết nối trực tiếp", this);
    m_directBtn->setStyleSheet(VpnUi::primaryButtonStyle());
    m_directBtn->setCursor(Qt::PointingHandCursor);
    m_directBtn->setToolTip("Nối VPN của hồ sơ đang chọn. Các VPN khác đang nối vẫn giữ nguyên - nối được nhiều VPN cùng lúc.");
    connect(m_directBtn, &QPushButton::clicked, this, &ThirdPartyVpnTab::onDirectConnectClicked);
    topRow->addWidget(m_directBtn);

    m_directStopBtn = new QPushButton("⛔ Ngắt VPN này", this);
    m_directStopBtn->setStyleSheet(VpnUi::dangerButtonStyle());
    m_directStopBtn->setCursor(Qt::PointingHandCursor);
    m_directStopBtn->setVisible(false);
    connect(m_directStopBtn, &QPushButton::clicked, this, &ThirdPartyVpnTab::onDirectDisconnectClicked);
    topRow->addWidget(m_directStopBtn);

    m_stopAllBtn = new QPushButton("⛔ Ngắt tất cả", this);
    m_stopAllBtn->setStyleSheet(VpnUi::dangerButtonStyle());
    m_stopAllBtn->setCursor(Qt::PointingHandCursor);
    m_stopAllBtn->setToolTip("Ngắt mọi VPN trực tiếp đang nối.");
    m_stopAllBtn->setVisible(false);
    connect(m_stopAllBtn, &QPushButton::clicked, this, &ThirdPartyVpnTab::onDisconnectAllClicked);
    topRow->addWidget(m_stopAllBtn);

    m_forgetBtn = new QPushButton("🔑 Quên mật khẩu đã lưu", this);
    m_forgetBtn->setStyleSheet(VpnUi::buttonStyle());
    m_forgetBtn->setCursor(Qt::PointingHandCursor);
    m_forgetBtn->setToolTip("Xóa tên đăng nhập + mật khẩu đã lưu (Windows Credential Manager) của hồ sơ đang chọn.");
    connect(m_forgetBtn, &QPushButton::clicked, this, &ThirdPartyVpnTab::onForgetCredentialsClicked);
    topRow->addWidget(m_forgetBtn);

    m_removeCustomBtn = new QPushButton("🗑 Xóa hồ sơ tự thêm", this);
    m_removeCustomBtn->setStyleSheet(VpnUi::dangerButtonStyle());
    m_removeCustomBtn->setCursor(Qt::PointingHandCursor);
    m_removeCustomBtn->setToolTip("Xóa hồ sơ do bạn tự thêm trong ứng dụng (không ảnh hưởng FortiClient/GlobalProtect trên máy).");
    m_removeCustomBtn->setVisible(false);
    connect(m_removeCustomBtn, &QPushButton::clicked, this, &ThirdPartyVpnTab::onRemoveCustomClicked);
    topRow->addWidget(m_removeCustomBtn);

    m_openBtn = new QPushButton("▶ Mở phần mềm", this);
    m_openBtn->setStyleSheet(VpnUi::buttonStyle());
    m_openBtn->setCursor(Qt::PointingHandCursor);
    m_openBtn->setEnabled(false);
    connect(m_openBtn, &QPushButton::clicked, this, &ThirdPartyVpnTab::onOpenClicked);
    topRow->addWidget(m_openBtn);
    root->addLayout(topRow);

    m_table = new QTableWidget(0, 5, this);
    m_table->setObjectName("thirdPartyTable");
    m_table->setHorizontalHeaderLabels({"Phần mềm", "Tên hồ sơ", "Máy chủ / Portal", "Kết nối trực tiếp", "Trạng thái"});
    m_table->setStyleSheet(VpnUi::tableStyle());
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->verticalHeader()->setVisible(false);
    m_table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_table->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    m_table->horizontalHeader()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
    m_table->horizontalHeader()->setSectionResizeMode(4, QHeaderView::ResizeToContents);
    connect(m_table, &QTableWidget::itemSelectionChanged, this, &ThirdPartyVpnTab::onRowSelectionChanged);
    root->addWidget(m_table, 1);

    m_directLabel = new QLabel("", this);
    m_directLabel->setWordWrap(true);
    m_directLabel->setStyleSheet("color: #1f2328; font-size: 12px; font-weight: bold;");
    root->addWidget(m_directLabel);

    m_statusLabel = new QLabel("", this);
    m_statusLabel->setWordWrap(true);
    m_statusLabel->setStyleSheet("color: #57606a; font-size: 12px;");
    root->addWidget(m_statusLabel);
}

void ThirdPartyVpnTab::reload()
{
    // Giữ dòng đang chọn qua lần quét lại (vd sau khi kết nối/ngắt để cập nhật cột "đã lưu TK" và "Trạng thái").
    const ThirdPartyVpnProfile* before = selected();
    const QString keepKey = before ? keyOf(*before) : QString();
    m_profiles = ThirdPartyVpnScanner::scan();
    // Hồ sơ người dùng tự thêm (chế độ GlobalProtect/FortiClient của hộp thoại "Thêm hồ sơ VPN") nằm cuối danh sách.
    for (const DirectVpnProfile& custom : DirectProfileStore::load())
        m_profiles.append(DirectProfileStore::toThirdParty(custom));
    m_table->setRowCount(m_profiles.size());
    for (int i = 0; i < m_profiles.size(); ++i)
    {
        const ThirdPartyVpnProfile& p = m_profiles[i];
        auto set = [&](int col, const QString& text, const QString& tip = QString()) {
            auto* item = new QTableWidgetItem(text);
            if (!tip.isEmpty())
                item->setToolTip(tip);
            m_table->setItem(i, col, item);
        };
        set(0, p.custom ? p.clientName + QStringLiteral(" · tự thêm") : p.clientName,
            p.custom ? QStringLiteral("Hồ sơ do bạn tự thêm trong ứng dụng (xóa được bằng nút \"Xóa hồ sơ tự thêm\").")
                     : (p.canLaunch() ? p.exePath : QStringLiteral("Không tìm thấy chương trình để mở")));
        set(1, p.name);
        set(2, p.server.isEmpty() ? "(không rõ)" : p.server, p.source);
        set(3, p.canConnectDirectly() ? "✓ " + DirectVpn::protocolName(p.direct) +
                                            (CredentialStore::has(p.server) ? QStringLiteral(" · đã lưu TK") : QString())
                                      : QStringLiteral("— chỉ mở phần mềm"),
            p.canConnectDirectly() ? QString()
                                   : QStringLiteral("Loại kết nối này (vd FortiClient IPsec, OpenVPN, Cisco, V2-VPN-Client) chưa hỗ trợ "
                                                    "kết nối trực tiếp - dùng \"Mở phần mềm\"."));
        const QString key = keyOf(p);
        const Active* act = m_active.value(key);
        set(4, stateText(key), act ? QStringLiteral("Adapter ảo: %1").arg(act->adapterName) : QString());
        if (act)
            m_table->item(i, 4)->setForeground(QColor(act->connected ? "#1a7f37" : "#9a6700"));
    }
    if (m_profiles.isEmpty())
        m_statusLabel->setText("Không tìm thấy hồ sơ VPN nào từ FortiClient/GlobalProtect/OpenVPN/Cisco/V2-VPN-Client trên máy này. "
                               "Nếu bạn đã cài một trong số đó và đã cấu hình kết nối, hãy bấm \"Quét lại\". Hoặc tự thêm hồ sơ "
                               "GlobalProtect/FortiClient ở tab \"VPN hệ thống\" (nút \"Thêm hồ sơ\").");
    else
        m_statusLabel->setText(QString("Tìm thấy %1 hồ sơ. Chọn một dòng rồi bấm \"Kết nối trực tiếp\" (nếu hỗ trợ) hoặc "
                                       "\"Mở phần mềm\". Nối được nhiều VPN cùng lúc.")
                                   .arg(m_profiles.size()));
    if (!WintunAdapter::isAvailable())
        m_statusLabel->setText(m_statusLabel->text() +
                               QStringLiteral(" ⚠ Thiếu wintun\\wintun.dll trong thư mục cài đặt - chưa kết nối trực tiếp được."));
    for (int i = 0; i < m_profiles.size() && !keepKey.isEmpty(); ++i)
        if (keyOf(m_profiles[i]) == keepKey)
        {
            m_table->selectRow(i);
            break;
        }
    updateButtons();
}

const ThirdPartyVpnProfile* ThirdPartyVpnTab::selected() const
{
    const auto rows = m_table->selectionModel() ? m_table->selectionModel()->selectedRows() : QModelIndexList();
    if (rows.size() != 1)
        return nullptr;
    const int row = rows.first().row();
    if (row < 0 || row >= m_profiles.size())
        return nullptr;
    return &m_profiles[row];
}

void ThirdPartyVpnTab::updateButtons()
{
    const ThirdPartyVpnProfile* p = selected();
    const bool profileActive = p != nullptr && isProfileActive(*p);
    const int activeCount = static_cast<int>(m_active.size());
    m_openBtn->setEnabled(p != nullptr && p->canLaunch());
    m_directBtn->setVisible(!profileActive);
    m_directBtn->setEnabled(!profileActive && p != nullptr && p->canConnectDirectly() && WintunAdapter::isAvailable());
    m_directStopBtn->setVisible(profileActive);
    m_stopAllBtn->setVisible(activeCount >= 2 || (activeCount == 1 && !profileActive));
    m_refreshBtn->setEnabled(true);
    m_forgetBtn->setVisible(p != nullptr && p->canConnectDirectly() && CredentialStore::has(p->server));
    m_forgetBtn->setEnabled(!profileActive);
    m_removeCustomBtn->setVisible(p != nullptr && p->custom);
    m_removeCustomBtn->setEnabled(!profileActive);
}

void ThirdPartyVpnTab::reloadAndSelect(const QString& name, int protocol)
{
    reload();
    for (int i = 0; i < m_profiles.size(); ++i)
        if (m_profiles[i].custom && m_profiles[i].name == name && static_cast<int>(m_profiles[i].direct) == protocol)
        {
            m_table->selectRow(i);
            m_directLabel->setText(QStringLiteral("Đã thêm hồ sơ \"%1\". Chọn dòng này rồi bấm \"Kết nối trực tiếp\".").arg(name));
            break;
        }
}

void ThirdPartyVpnTab::onRemoveCustomClicked()
{
    const ThirdPartyVpnProfile* p = selected();
    if (!p || !p->custom || isProfileActive(*p))
        return;
    const ThirdPartyVpnProfile profile = *p; // bản sao: danh sách sẽ được nạp lại
    if (QMessageBox::question(this, QStringLiteral("Xóa hồ sơ"),
                              QStringLiteral("Xóa hồ sơ \"%1\" (%2)?\n\nChỉ xóa hồ sơ bạn tự thêm trong ứng dụng; FortiClient/"
                                             "GlobalProtect cài trên máy không bị ảnh hưởng.")
                                  .arg(profile.name, profile.clientName),
                              QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
        return;
    if (!DirectProfileStore::remove(profile.direct, profile.name))
    {
        QMessageBox::warning(this, QStringLiteral("Không xóa được"), QStringLiteral("Không tìm thấy hồ sơ để xóa (có thể đã bị xóa)."));
        reload();
        return;
    }
    // Tài khoản đã lưu theo máy chủ chỉ xóa khi KHÔNG còn hồ sơ nào khác (quét được hay tự thêm) dùng cùng máy chủ.
    bool shared = false;
    for (const ThirdPartyVpnProfile& other : m_profiles)
        if (!(other.custom && other.direct == profile.direct && other.name == profile.name) && other.server == profile.server)
            shared = true;
    if (!shared)
    {
        CredentialStore::remove(profile.server);
        CredentialStore::remove(profile.server + QStringLiteral("|psk"));
    }
    m_directLabel->setText(QStringLiteral("Đã xóa hồ sơ \"%1\".").arg(profile.name));
    reload();
}

void ThirdPartyVpnTab::onRowSelectionChanged()
{
    updateButtons();
}

void ThirdPartyVpnTab::onRefreshClicked()
{
    reload();
}

void ThirdPartyVpnTab::onOpenClicked()
{
    const ThirdPartyVpnProfile* p = selected();
    if (!p)
        return;
    QString error;
    if (ThirdPartyVpnScanner::launch(*p, &error))
        m_statusLabel->setText("✓ Đã mở " + p->clientName + ". Hãy đăng nhập/kết nối trong cửa sổ của phần mềm đó.");
    else
        QMessageBox::warning(this, "Không mở được", error);
}

bool ThirdPartyVpnTab::askCredentials(const ThirdPartyVpnProfile& p, QString* user, QString* pass, QString* psk, bool* save)
{
    const bool ipsec = (p.direct == DirectProtocol::FortinetIpsec);
    QDialog dlg(this);
    dlg.setWindowTitle(QStringLiteral("Đăng nhập VPN - %1").arg(p.name));
    auto* lay = new QVBoxLayout(&dlg);
    auto* info = new QLabel(QStringLiteral("Kết nối trực tiếp tới %1 (%2).\nNhập tài khoản VPN do cơ quan cấp%3.")
                                .arg(p.server, DirectVpn::protocolName(p.direct),
                                     ipsec ? QStringLiteral(" và khóa chia sẻ trước (PSK)") : QString()),
                            &dlg);
    info->setWordWrap(true);
    info->setMinimumWidth(392); // ép bề rộng để nhãn tự xuống dòng ĐÚNG -> sizeHint tính đủ chiều cao (trước đây dòng đầu bị cắt)
    lay->addWidget(info);
    auto* form = new QFormLayout();
    auto* userEdit = new QLineEdit(rememberedUser(p.server), &dlg);
    auto* passEdit = new QLineEdit(&dlg);
    passEdit->setEchoMode(QLineEdit::Password);
    auto* pskEdit = new QLineEdit(psk ? *psk : QString(), &dlg); // có thể đã nạp sẵn PSK đã lưu
    pskEdit->setEchoMode(QLineEdit::Password);
    form->addRow(QStringLiteral("Tên đăng nhập:"), userEdit);
    form->addRow(QStringLiteral("Mật khẩu:"), passEdit);
    if (ipsec)
    {
        form->addRow(QStringLiteral("PSK (khóa chia sẻ trước):"), pskEdit);
        pskEdit->setToolTip(QStringLiteral("Khóa chia sẻ trước của tunnel IPsec, do quản trị mạng cấp (FortiGate: Pre-shared Key)."));
    }
    lay->addLayout(form);
    auto* saveCheck = new QCheckBox(QStringLiteral("Lưu tên đăng nhập và mật khẩu - lần sau chỉ cần bấm Kết nối"), &dlg);
    saveCheck->setChecked(true);
    saveCheck->setToolTip(QStringLiteral("Lưu trong Windows Credential Manager (mã hóa theo tài khoản Windows của bạn), CHỈ "
                                         "sau khi đăng nhập thành công. Xóa bằng nút \"Quên mật khẩu đã lưu\"."));
    lay->addWidget(saveCheck);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    buttons->button(QDialogButtonBox::Ok)->setText(QStringLiteral("Kết nối"));
    buttons->button(QDialogButtonBox::Cancel)->setText(QStringLiteral("Hủy"));
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    lay->addWidget(buttons);
    (userEdit->text().isEmpty() ? userEdit : passEdit)->setFocus();
    dlg.setMinimumWidth(420);
    dlg.adjustSize(); // để layout tự tính chiều cao đủ cho nhãn đã xuống dòng
    if (dlg.exec() != QDialog::Accepted || userEdit->text().trimmed().isEmpty() ||
        (ipsec && pskEdit->text().isEmpty()))
    {
        passEdit->clear();
        pskEdit->clear();
        return false;
    }
    *user = userEdit->text().trimmed();
    *pass = passEdit->text();
    if (psk)
        *psk = ipsec ? pskEdit->text() : QString();
    *save = saveCheck->isChecked();
    passEdit->clear();
    pskEdit->clear();
    return true;
}

void ThirdPartyVpnTab::onForgetCredentialsClicked()
{
    const ThirdPartyVpnProfile* p = selected();
    if (!p || isProfileActive(*p))
        return;
    CredentialStore::remove(p->server);
    if (p->direct == DirectProtocol::FortinetIpsec)
        CredentialStore::remove(p->server + QStringLiteral("|psk"));
    m_directLabel->setText(QStringLiteral("Đã xóa tài khoản đã lưu của \"%1\" - lần sau sẽ hỏi lại.").arg(p->name));
    reload();
}

void ThirdPartyVpnTab::onDirectConnectClicked()
{
    const ThirdPartyVpnProfile* p = selected();
    if (!p || !p->canConnectDirectly() || isProfileActive(*p))
        return;
    const ThirdPartyVpnProfile profile = *p; // bản sao: danh sách có thể được quét lại
    const QString key = keyOf(profile);
    const bool ipsec = (profile.direct == DirectProtocol::FortinetIpsec);
    const QString pskKey = profile.server + QStringLiteral("|psk");
    QString user, pass, psk;
    // Đã lưu tài khoản (Windows Credential Manager) -> nối luôn, không hỏi - theo yêu cầu người dùng.
    // Với IPsec còn cần PSK đã lưu; thiếu PSK thì vẫn phải hỏi.
    bool usingSaved = CredentialStore::load(profile.server, &user, &pass);
    QString pskUser;
    const bool pskSaved = ipsec && CredentialStore::load(pskKey, &pskUser, &psk);
    const bool canSkipPrompt = usingSaved && (!ipsec || pskSaved);
    bool pendingSave = false;
    if (!canSkipPrompt)
    {
        bool save = false;
        if (!askCredentials(profile, &user, &pass, &psk, &save))
            return;
        usingSaved = false;
        pendingSave = save;
    }
    rememberUser(profile.server, user);

    auto* a = new Active;
    a->key = key;
    a->name = profile.name;
    a->server = profile.server;
    a->protocol = profile.direct;
    a->ipsec = ipsec;
    a->usingSaved = usingSaved;
    a->adapterName = uniqueAdapterName(profile.name);
    a->session = new DirectVpnSession(this);
    if (pendingSave)
    {
        a->pendingSave = true;
        a->pendingUser = user;
        a->pendingPass = pass;
        a->pendingPsk = psk;
    }
    m_active.insert(key, a);
    wireSession(a);
    if (m_routeModel)
        m_routeModel->addSession(key, profile.name);

    DirectVpnSession::Request req;
    req.protocol = profile.direct;
    req.server = profile.server;
    req.username = user;
    req.password = pass;
    req.psk = psk;
    req.adapterName = a->adapterName;
    pass.fill(QChar(0));
    psk.fill(QChar(0));
    m_directLabel->setText(QStringLiteral("⏳ Đang chuẩn bị kết nối \"%1\"%2...")
                               .arg(profile.name, usingSaved ? QStringLiteral(" bằng tài khoản đã lưu") : QString()));
    reload(); // hiện "Đang nối..." ở cột Trạng thái (connectTo có thể kết thúc ngay nếu bạn từ chối UAC - khi đó phiên đã bị gỡ)
    if (DirectVpnSession* s = m_active.contains(key) ? m_active.value(key)->session : nullptr)
        s->connectTo(req);
    req.password.fill(QChar(0));
    req.psk.fill(QChar(0));
    updateButtons();
}

void ThirdPartyVpnTab::onDirectDisconnectClicked()
{
    const ThirdPartyVpnProfile* p = selected();
    if (!p)
        return;
    const QString key = keyOf(*p);
    Active* a = m_active.value(key);
    if (!a)
        return;
    m_directLabel->setText(QStringLiteral("⏳ Đang ngắt kết nối \"%1\"...").arg(a->name));
    if (a->session)
        a->session->disconnectVpn();
    else
    {
        finishActive(key); // phiên giả của test
        reload();
    }
}

void ThirdPartyVpnTab::onDisconnectAllClicked()
{
    m_directLabel->setText(QStringLiteral("⏳ Đang ngắt tất cả VPN..."));
    const QStringList keys = m_active.keys();
    for (const QString& k : keys)
    {
        Active* a = m_active.value(k);
        if (!a)
            continue;
        if (a->session)
            a->session->disconnectVpn();
        else
            finishActive(k);
    }
    reload();
}
