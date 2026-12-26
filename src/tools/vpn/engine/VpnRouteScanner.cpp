#include "VpnRouteScanner.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#include <netioapi.h>

#include <QSet>

#include <algorithm>
#include <vector>

namespace VpnRouteScan
{
namespace
{
constexpr quint32 kIfTypePpp = 23;
constexpr quint32 kIfTypeTunnel = 131;
constexpr quint64 kCostCap = 1000000;

Provider g_provider;

QString displayName(const QString& kind, const QString& name)
{
    if (name.contains(kind, Qt::CaseInsensitive))
        return name;
    return QStringLiteral("%1 – %2").arg(kind, name);
}
} // namespace

QString vpnKind(const QString& name, const QString& description, quint32 ifType)
{
    const QString text = (name + QLatin1Char('|') + description).toLower();
    auto has = [&text](const char* s) { return text.contains(QLatin1String(s)); };

    // Card kiểu PPP/đường hầm nhưng KHÔNG phải VPN: PPPoE là đường ra Internet của nhà mạng, Teredo/6to4/ISATAP/IP-HTTPS là chuyển tiếp IPv6.
    if (has("pppoe") || has("teredo") || has("6to4") || has("isatap") || has("ip-https") || has("loopback"))
        return {};

    // Phần mềm VPN nhận ra qua tên/mô tả card (FortiClient/Cisco/TAP... thường khai card kiểu Ethernet nên không dựa vào ifType được).
    // V2-VPN-Client (V2Secure) đặt tên card "v2vpn0" nhưng mô tả driver vẫn là "WireGuard Tunnel" (dùng chung wintun) - phải khớp
    // "v2vpn" TRƯỚC "wireguard" ở dưới, không thì bị gọi chung chung thành "WireGuard".
    if (has("v2vpn"))
        return QStringLiteral("V2Secure VPN");
    if (has("wireguard") || has("nordlynx"))
        return QStringLiteral("WireGuard");
    if (has("fortinet") || has("forticlient"))
        return QStringLiteral("FortiClient");
    if (has("anyconnect"))
        return QStringLiteral("Cisco AnyConnect");
    if (has("pangp") || has("globalprotect") || has("palo alto"))
        return QStringLiteral("GlobalProtect");
    if (has("openvpn") || has("tap-windows") || has("ovpn"))
        return QStringLiteral("OpenVPN");
    if (has("juniper") || has("pulse secure") || has("junos"))
        return QStringLiteral("Pulse/Juniper");
    if (has("sonicwall") || has("netextender"))
        return QStringLiteral("SonicWall");
    if (has("check point") || has("checkpoint"))
        return QStringLiteral("Check Point");
    if (has("tailscale"))
        return QStringLiteral("Tailscale");
    if (has("zerotier"))
        return QStringLiteral("ZeroTier");
    if (has("softether"))
        return QStringLiteral("SoftEther");
    if (has("wintun"))
        return QStringLiteral("VPN (Wintun)");

    // VPN dựng sẵn của Windows (IKEv2/SSTP/L2TP/PPTP) hiện là card PPP mang tên kết nối do người dùng đặt.
    if (ifType == kIfTypePpp)
        return QStringLiteral("VPN Windows");
    if (ifType == kIfTypeTunnel)
        return QStringLiteral("VPN (đường hầm)");
    if (has("vpn"))
        return QStringLiteral("VPN");
    return {};
}

bool isOwnAdapter(const QString& name)
{
    return name.startsWith(QLatin1String("OneForAll"), Qt::CaseInsensitive);
}

bool isNoiseRoute(const IpRoute& net, const QList<quint32>& localHosts)
{
    if (net.prefix >= 4 && (net.network & 0xF0000000u) == 0xE0000000u)
        return true; // 224.0.0.0/4 multicast
    if (net.prefix == 32 && net.network == 0xFFFFFFFFu)
        return true; // broadcast giới hạn
    if (net.prefix >= 8 && (net.network >> 24) == 127)
        return true; // loopback
    if (net.prefix >= 16 && (net.network & 0xFFFF0000u) == 0xA9FE0000u)
        return true; // link-local 169.254/16 (APIPA - card nào chưa có DHCP cũng có)
    if (net.prefix == 32 && localHosts.contains(net.network))
        return true; // địa chỉ của chính card / địa chỉ quảng bá mạng con
    return false;
}

QList<RouteRow> declaredRoutes(const AdapterInfo& adapter, const QList<RouteRow>& rows)
{
    QList<RouteRow> mine;
    QSet<quint32> broadcasts;
    for (const RouteRow& r : rows)
    {
        if (r.luid != adapter.luid || isNoiseRoute(r.net, adapter.localHosts))
            continue;
        mine << r;
        if (r.net.prefix <= 31)
        {
            // Windows tự thêm một route /32 tới địa chỉ quảng bá (host toàn 1) của MỖI mạng con on-link - kể cả /31; WireGuard có
            // hàng chục mạng AllowedIPs nên thấy hàng chục dòng "x.x.x.255/32" metric 256: không phải route do VPN khai.
            const quint32 hostBits = r.net.prefix == 0 ? 0xFFFFFFFFu : ~(0xFFFFFFFFu << (32 - r.net.prefix));
            broadcasts.insert(r.net.network | hostBits);
        }
    }
    QList<RouteRow> out;
    for (const RouteRow& r : mine)
        if (!(r.net.prefix == 32 && broadcasts.contains(r.net.network)))
            out << r;
    return out;
}

QList<VpnRoutes::ExternalVpn> build(const QList<AdapterInfo>& adapters, const QList<RouteRow>& rows)
{
    QList<VpnRoutes::ExternalVpn> out;
    for (const AdapterInfo& a : adapters)
    {
        if (!a.up || isOwnAdapter(a.name))
            continue;
        const QString kind = vpnKind(a.name, a.description, a.ifType);
        if (kind.isEmpty())
            continue;
        VpnRoutes::ExternalVpn e;
        e.id = QStringLiteral("ext:") + a.name.toLower();
        e.name = displayName(kind, a.name);
        for (const RouteRow& r : declaredRoutes(a, rows))
        {
            const quint32 cost = static_cast<quint32>(std::min<quint64>(static_cast<quint64>(r.metric) + a.interfaceMetric, kCostCap));
            const QString key = DirectVpn::routeToString(r.net);
            if (!e.costs.contains(key))
                e.routes << r.net;
            // Cùng một mạng có thể có nhiều hàng (khác next-hop): Windows dùng hàng rẻ nhất.
            if (!e.costs.contains(key) || cost < e.costs.value(key))
                e.costs.insert(key, cost);
        }
        if (!e.routes.isEmpty())
            out << e;
    }
    std::sort(out.begin(), out.end(), [](const VpnRoutes::ExternalVpn& a, const VpnRoutes::ExternalVpn& b) {
        return a.name.compare(b.name, Qt::CaseInsensitive) < 0;
    });
    return out;
}

bool readSystem(QList<AdapterInfo>* adapters, QList<RouteRow>* rows, QString* error)
{
    // ---- Card ----
    ULONG size = 32 * 1024;
    std::vector<unsigned char> buffer;
    ULONG r = ERROR_BUFFER_OVERFLOW;
    for (int attempt = 0; attempt < 4 && r == ERROR_BUFFER_OVERFLOW; ++attempt)
    {
        buffer.resize(size);
        r = GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER, nullptr,
                                 reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data()), &size);
    }
    if (r == ERROR_NO_DATA)
        return true; // máy không có card IPv4 nào
    if (r != NO_ERROR)
    {
        if (error)
            *error = QStringLiteral("Không đọc được danh sách card mạng (mã %1)").arg(r);
        return false;
    }
    for (auto* a = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data()); a; a = a->Next)
    {
        AdapterInfo info;
        info.luid = a->Luid.Value;
        info.name = QString::fromWCharArray(a->FriendlyName ? a->FriendlyName : L"");
        info.description = QString::fromWCharArray(a->Description ? a->Description : L"");
        info.ifType = a->IfType;
        info.up = a->OperStatus == IfOperStatusUp;
        info.interfaceMetric = a->Ipv4Metric;
        for (auto* u = a->FirstUnicastAddress; u; u = u->Next)
        {
            if (!u->Address.lpSockaddr || u->Address.lpSockaddr->sa_family != AF_INET)
                continue;
            const quint32 addr = ntohl(reinterpret_cast<sockaddr_in*>(u->Address.lpSockaddr)->sin_addr.s_addr);
            info.localHosts << addr;
            const int prefix = u->OnLinkPrefixLength;
            if (prefix > 0 && prefix < 32)
                info.localHosts << (addr | ~(0xFFFFFFFFu << (32 - prefix)));
        }
        adapters->append(info);
    }

    // ---- Bảng định tuyến ----
    PMIB_IPFORWARD_TABLE2 table = nullptr;
    const DWORD rr = GetIpForwardTable2(AF_INET, &table);
    if (rr != NO_ERROR || !table)
    {
        if (error)
            *error = QStringLiteral("Không đọc được bảng định tuyến IPv4 (mã %1)").arg(rr);
        return false;
    }
    rows->reserve(static_cast<qsizetype>(table->NumEntries));
    for (ULONG i = 0; i < table->NumEntries; ++i)
    {
        const MIB_IPFORWARD_ROW2& row = table->Table[i];
        if (row.DestinationPrefix.Prefix.si_family != AF_INET)
            continue;
        RouteRow rw;
        rw.luid = row.InterfaceLuid.Value;
        rw.net.network = ntohl(row.DestinationPrefix.Prefix.Ipv4.sin_addr.s_addr);
        rw.net.prefix = row.DestinationPrefix.PrefixLength;
        rw.metric = row.Metric;
        rows->append(rw);
    }
    FreeMibTable(table);
    return true;
}

QList<VpnRoutes::ExternalVpn> scanSystem(QString* error)
{
    QList<AdapterInfo> adapters;
    QList<RouteRow> rows;
    if (!readSystem(&adapters, &rows, error))
        return {};
    return build(adapters, rows);
}

QList<VpnRoutes::ExternalVpn> scan(QString* error)
{
    if (g_provider)
        return g_provider();
    return scanSystem(error);
}

void setProviderForTest(Provider provider)
{
    g_provider = std::move(provider);
}
} // namespace VpnRouteScan
