#pragma once

#include "DirectVpnTypes.h"
#include "FortinetProtocol.h"
#include "GlobalProtectProtocol.h"
#include "GpEsp.h"
#include "IkeSession.h"
#include "PppSession.h"
#include "SplitDns.h"

#include <QElapsedTimer>
#include <QMap>
#include <QNetworkCookie>
#include <QNetworkReply>
#include <QObject>
#include <QPointer>

#include <atomic>
#include <functional>
#include <memory>
#include <thread>

class QNetworkAccessManager;
class QTcpSocket;
class QTimer;
class WintunAdapter;
class NetConfigurator;

/// Bộ máy MỘT phiên VPN kết nối trực tiếp (FortiGate SSL-VPN / GlobalProtect): đăng nhập HTTPS -> lấy cấu
/// hình -> mở đường hầm TLS -> nối với adapter wintun + đặt IP/tuyến/DNS -> chuyển gói hai chiều -> khi ngắt
/// thì gỡ tuyến, xóa adapter, đăng xuất. Chạy trong tiến trình phụ NÂNG QUYỀN (VpnHelperMain) vì tạo adapter
/// và đổi bảng định tuyến cần quyền Administrator.
///
/// Chứng chỉ máy chủ: tin theo kho chứng chỉ Windows; nếu không tin được (FortiGate hay dùng chứng chỉ mặc
/// định tự ký) thì CHỈ chấp nhận khi vân tay SHA-256 trùng vân tay người dùng đã xác nhận (Job::pins) -
/// ngược lại phát certificateUntrusted() và dừng, để giao diện hỏi người dùng (giống FortiClient).
class TunnelEngine : public QObject
{
    Q_OBJECT

public:
    struct Job
    {
        DirectProtocol protocol{DirectProtocol::None};
        QString server;              ///< host[:port] lấy từ hồ sơ FortiClient/GlobalProtect
        QString username;
        QString password;
        QString realm;               ///< realm FortiGate (thường rỗng)
        QString psk;                 ///< khóa chia sẻ trước (chỉ FortiGate IPsec/IKEv1)
        QString adapterName;         ///< tên adapter ảo; RỖNG = "OneForAll VPN". Nối nhiều VPN cùng lúc: mỗi hồ sơ một tên riêng (DirectVpn::adapterNameForProfile)
        QMap<QString, QString> pins; ///< "host:port" -> SHA-256 (hex thường) của chứng chỉ người dùng đã chấp nhận
        bool plainForTest{false};    ///< CHỈ test: HTTP/TCP trần thay TLS (máy chủ giả trên 127.0.0.1)
        bool noAdapterForTest{false};///< CHỈ test: không tạo adapter/không đổi tuyến - gói đi qua tín hiệu test
        bool noEspForTest{false};    ///< CHỈ test: bỏ qua kênh ESP (kiểm luồng SSL cũ dù config có ESP)
    };

    explicit TunnelEngine(QObject* parent = nullptr);
    ~TunnelEngine() override;

    void start(const Job& job);
    /// Trả lời otpRequired(). code rỗng với FortiToken push = chờ xác nhận trên điện thoại.
    void provideOtp(const QString& code);
    /// Ngắt (an toàn gọi nhiều lần) - finished() phát khi đã gỡ xong.
    void stop(const QString& reason);
    /// Đổi metric (ưu tiên) các tuyến của VPN này - khi nhiều VPN cùng khai một mạng đích. Chỉ khi đã lên (Up) và có adapter thật.
    void setRouteMetrics(const QList<RouteMetric>& items);
    bool isRunning() const { return m_phase != Phase::Idle && m_phase != Phase::Done; }
    bool isUp() const { return m_phase == Phase::Up; }

    /// CHỈ test (noAdapterForTest): giả lập máy gửi một gói IP vào adapter.
    void injectFromAdapterForTest(const QByteArray& ip);

signals:
    void status(QString text);
    void otpRequired(QString prompt, bool pushAvailable);
    void certificateUntrusted(QString hostPort, QString sha256, QString subject, QString issuer);
    /// Phát NGAY TRƯỚC connected(): các tuyến VPN này đặt lên adapter (xem NetConfigurator::plannedRoutes) - để ứng dụng phát hiện route trùng giữa các VPN.
    void routesReady(QList<IpRoute> routes);
    void connected(QString summary);
    void finished(bool wasConnected, QString message);
    void logMessage(QString text);
    /// CHỈ test (noAdapterForTest): gói từ đường hầm lẽ ra được đưa vào adapter.
    void packetToAdapterForTest(QByteArray ip);

private:
    enum class Phase { Idle, Auth, Config, Tunnel, Up, Stopping, Done };
    enum class OtpContext { None, Fortinet, GpPortal, GpGateway };

    struct HttpResult
    {
        int status{0};
        QByteArray body;
        QList<QNetworkCookie> cookies;
        QNetworkReply::NetworkError error{QNetworkReply::NoError};
        QString errorString;
        bool untrustedCert{false};
    };
    using HttpCallback = std::function<void(const HttpResult&)>;
    void http(const QByteArray& method, const QString& hostPort, const QString& pathAndQuery, const QByteArray& body,
              const QByteArray& userAgent, const QByteArray& cookieHeader, HttpCallback cb);
    bool handleHttpFailure(const HttpResult& r, const QString& what);

    // Fortinet
    void fortiLogin();
    void onFortiLogin(const HttpResult& r);
    void fortiConfig();

    // GlobalProtect
    void gpPortalPrelogin();
    void gpPortalConfig(const QString& otpCode);
    void gpGatewayLogin(const QString& otpCode);
    void gpGetConfig();
    /// Kiểm tra + (nếu cần) nộp báo cáo HIP; done() được gọi khi xong (thành công hoặc bỏ qua) để đi tiếp.
    void gpHipCheck(std::function<void()> done);

    // Đường hầm
    void resolveAndOpenTunnel();
    void openTunnel(quint32 serverIp);
    // FortiGate IPsec (IKEv1): thương lượng trên UDP 500/4500 (NAT-T) rồi bơm ESP trên cùng socket.
    void startIke();                               ///< phân giải tên + mở UDP + chạy IkeSession
    void beginIke(quint32 gatewayIp);
    void sendIkeDatagram(const QByteArray& isakmp, bool natT);
    void onIkeDatagrams();                         ///< đọc UDP: phân biệt IKE (dấu 4 byte 0) với ESP
    void onIkeEstablished(const IkeSession::Result& r); ///< tạo adapter + nạp khóa ESP + chuyển Up
    void startGpEsp();          ///< GlobalProtect dùng ESP: mở adapter + kênh ESP (không mở đường hầm SSL)
    void onGpEspEstablished();  ///< ESP đã lên -> cấu hình adapter + chuyển sang trạng thái Up
    void onTunnelConnected();
    void onTunnelReadyRead();
    void onTunnelUp();
    void onAdapterPacket(const QByteArray& ip);
    void deliverToAdapter(const QByteArray& ip);
    void writeTunnel(const QByteArray& data);
    void onTick();

    /// DNS tách miền (xem SplitDns.h): sau khi đường hầm lên, dò DNS đầu tiên mà gateway cấp ở LUỒNG PHỤ (gói DNS đi qua adapter nên
    /// luồng bộ máy phải rảnh để chuyển gói), rồi nếu nó không phân giải được tên miền công cộng thì đổi sang NRPT.
    void startSplitDnsCheck();
    void stopSplitDnsCheck();
    void onSplitDnsProbed(const SplitDns::ProbeResult& r);

    QString adapterName() const;
    void fail(const QString& message);
    void teardown(const QString& message);
    void finishNow(const QString& message);
    void log(const QString& text);
    qint64 now() const { return m_clock.elapsed(); }

    Job m_job;
    QString m_host;      ///< host đang làm việc (portal/gateway/FortiGate)
    int m_port{443};
    Phase m_phase{Phase::Idle};
    bool m_wasUp{false};
    QString m_endMessage;

    QNetworkAccessManager* m_nam{nullptr};
    QList<QPointer<QNetworkReply>> m_replies;
    QPointer<QTcpSocket> m_tunnel;
    QTimer* m_tick{nullptr};
    QElapsedTimer m_clock;
    qint64 m_lastRx{0};
    qint64 m_lastKeepalive{0};

    // Fortinet
    QByteArray m_svpnCookie;
    FortinetProtocol::LoginOutcome m_fortiPending;
    std::unique_ptr<PppSession> m_ppp;
    FortinetFraming::Deframer m_fortiDeframer;

    // GlobalProtect
    GlobalProtectProtocol::PortalConfig m_portal;
    GlobalProtectProtocol::GatewayAuth m_gpAuth;
    QString m_gpInputStr;
    QString m_gpTunnelPath;
    QByteArray m_gpHandshake; ///< gom 12 byte "START_TUNNEL" đầu tiên
    bool m_gpStarted{false};
    GpFraming::Deframer m_gpDeframer;
    QString m_gpHipMd5;         ///< định danh HIP của phiên (ổn định)
    qint64 m_gpLastHipMs{0};    ///< mốc nộp/kiểm HIP gần nhất
    qint64 m_gpHipIntervalMs{3600000}; ///< chu kỳ kiểm lại HIP (mặc định 1 giờ, như client chính thức)
    // Chẩn đoán (ghi vào nhật ký lúc mất kết nối) - để biết vì sao gateway im lặng.
    qint64 m_rxBytes{0};
    int m_rxPackets{0};
    int m_keepalivesSent{0};
    int m_hipStatus{-1};       ///< HTTP status của hipreportcheck (-1 = chưa chạy)
    bool m_hipNeeded{false};

    OtpContext m_otp{OtpContext::None};
    TunnelConfig m_cfg;
    quint32 m_serverIp{0};

    GlobalProtectProtocol::EspConfig m_espCfg;
    GpEspChannel* m_esp{nullptr};
    qint64 m_espStartMs{0};
    qint64 m_lastProbeMs{0};
    bool m_netApplied{false};

    // FortiGate IPsec (IKEv1 + ESP trên UDP, cùng socket cho NAT-T)
    IkeSession* m_ike{nullptr};
    QUdpSocket* m_ikeSock{nullptr};
    std::unique_ptr<GpEspCrypto> m_ikeEsp;   ///< mã hóa ESP sau khi Quick Mode xong
    quint32 m_ikeGateway{0};
    bool m_ikeNatT{false};                   ///< đã chuyển sang cổng 4500 (có dấu non-ESP)
    qint64 m_ikeLastRetrans{0};
    qint64 m_ikeStartMs{0};
    qint64 m_natKeepaliveMs{0};

    std::unique_ptr<WintunAdapter> m_adapter;
    std::unique_ptr<NetConfigurator> m_net;
    std::thread m_dnsThread;
    std::atomic_bool m_dnsCancel{false};
};
