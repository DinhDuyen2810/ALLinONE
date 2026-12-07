// KIỂM TRA TAY (KHÔNG phải bộ test tự động - CẦN QUYỀN ADMINISTRATOR, tạo HAI adapter mạng THẬT): xác nhận cơ chế cốt lõi của
// "nối nhiều VPN cùng lúc + route trùng" (v1.35.0) chạy đúng trên Windows thật, CHỈ dùng dải thử nghiệm RFC 2544 198.18.0.0/15 /
// 198.19.0.0/16 (không bao giờ được định tuyến ra Internet) - không đụng tuyến mặc định, không đổi DNS:
//   1. tạo HAI adapter wintun tên riêng ("OneForAll VPN Check A"/"B" -> GUID khác nhau) cùng tồn tại;
//   2. cả hai khai CÙNG một mạng đích 198.19.88.0/24 (route trùng) + mỗi bên một mạng riêng (198.19.90.0/24 của A, 198.19.91.0/24 của B);
//   3. đổi metric tuyến trùng của A lên 500 -> Windows (GetBestRoute2) phải chọn adapter B; đổi ngược lại -> chọn A;
//   4. tuyến bị hạ ưu tiên VẪN CÒN trong bảng định tuyến (metric 500) và tự thay thế khi adapter ưu tiên bị xóa (failover);
//   5. setRouteMetric từ chối tuyến không do chính nó thêm; gỡ hết -> không còn sót tuyến/adapter.
// Kết quả ghi ra tệp (tiến trình nâng quyền không có console để đọc). Chỉ chạy tay:
//   cmake --build build --target vpn_multi_route_real_check
//   (PowerShell) Start-Process build\vpn_multi_route_real_check.exe -ArgumentList '<tệp kết quả>' -Verb RunAs -Wait

#include "tools/vpn/direct/WintunAdapter.h"

#include <QCoreApplication>
#include <QFile>
#include <QThread>

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#include <netioapi.h>

namespace
{
QFile* g_out = nullptr;
int g_fail = 0, g_pass = 0;
void line(const QString& s)
{
    if (g_out)
    {
        g_out->write((s + "\n").toUtf8());
        g_out->flush();
    }
}
#define CHECK(cond)                                                                            \
    do {                                                                                       \
        if (cond) { ++g_pass; line(QStringLiteral("OK   ") + #cond); }                         \
        else { ++g_fail; line(QStringLiteral("FAIL line %1: %2").arg(__LINE__).arg(#cond)); } \
    } while (0)

quint64 bestRouteLuid(quint32 hostOrderIp)
{
    SOCKADDR_INET dest{};
    dest.Ipv4.sin_family = AF_INET;
    dest.Ipv4.sin_addr.s_addr = htonl(hostOrderIp);
    MIB_IPFORWARD_ROW2 row;
    SOCKADDR_INET src;
    if (GetBestRoute2(nullptr, 0, nullptr, &dest, 0, &row, &src) != NO_ERROR)
        return 0;
    return row.InterfaceLuid.Value;
}

/// Metric của tuyến mạng/tiền tố trên adapter (on-link); -1 nếu tuyến không tồn tại.
long long routeMetricOn(quint64 luid, quint32 network, int prefix)
{
    MIB_IPFORWARD_ROW2 row;
    InitializeIpForwardEntry(&row);
    row.InterfaceLuid.Value = luid;
    row.DestinationPrefix.Prefix.Ipv4.sin_family = AF_INET;
    row.DestinationPrefix.Prefix.Ipv4.sin_addr.s_addr = htonl(network);
    row.DestinationPrefix.PrefixLength = static_cast<UINT8>(prefix);
    row.NextHop.Ipv4.sin_family = AF_INET;
    if (GetIpForwardEntry2(&row) != NO_ERROR)
        return -1;
    return static_cast<long long>(row.Metric);
}
} // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    QFile out(argc > 1 ? QString::fromLocal8Bit(argv[1]) : QStringLiteral("vpn_multi_route_real_check.txt"));
    out.open(QIODevice::WriteOnly | QIODevice::Truncate);
    g_out = &out;

    const quint32 server = 0xC6126363;  // 198.18.99.99 ("máy chủ VPN" giả)
    const quint32 dupNet = 0xC6135800;  // 198.19.88.0/24 - route TRÙNG của cả hai
    const quint32 aOnly = 0xC6135A00;   // 198.19.90.0/24
    const quint32 bOnly = 0xC6135B00;   // 198.19.91.0/24
    const IpRoute dup{dupNet, 24};
    line(QStringLiteral("wintun.dll: %1 (co: %2)").arg(WintunAdapter::dllPath()).arg(WintunAdapter::isAvailable()));

    const QString nameA = DirectVpn::adapterNameForProfile(QStringLiteral("Check A"));
    const QString nameB = DirectVpn::adapterNameForProfile(QStringLiteral("Check B"));
    line(QStringLiteral("adapter A = \"%1\" (%2), adapter B = \"%3\" (%4)")
             .arg(nameA, DirectVpn::adapterGuidForName(nameA).toString(), nameB, DirectVpn::adapterGuidForName(nameB).toString()));
    CHECK(DirectVpn::adapterGuidForName(nameA) != DirectVpn::adapterGuidForName(nameB));

    WintunAdapter adA, adB;
    QString err;
    const bool openedA = adA.open(nameA, &err);
    CHECK(openedA);
    if (!openedA)
    {
        line(QStringLiteral("Loi mo adapter A: %1").arg(err));
        line(QStringLiteral("passed=%1 failed=%2").arg(g_pass).arg(g_fail));
        return 1;
    }
    const bool openedB = adB.open(nameB, &err);
    CHECK(openedB); // hai adapter CÙNG TỒN TẠI (trước đây tên + GUID cố định nên chỉ một)
    if (!openedB)
    {
        line(QStringLiteral("Loi mo adapter B: %1").arg(err));
        adA.close();
        line(QStringLiteral("passed=%1 failed=%2").arg(g_pass).arg(g_fail));
        return 1;
    }
    CHECK(adA.luid() != adB.luid());
    line(QStringLiteral("LUID A = %1, LUID B = %2").arg(adA.luid()).arg(adB.luid()));

    NetConfigurator netA, netB;
    CHECK(netA.captureUnderlay(server, &err));
    CHECK(netB.captureUnderlay(server, &err));
    TunnelConfig cfgA, cfgB;
    cfgA.ipv4 = QStringLiteral("198.18.88.1");
    cfgA.includeRoutes << dup << IpRoute{aOnly, 24};
    cfgB.ipv4 = QStringLiteral("198.18.89.1");
    cfgB.includeRoutes << dup << IpRoute{bOnly, 24};
    CHECK(netA.apply(adA.luid(), cfgA, server, 1400, &err));
    CHECK(netB.apply(adB.luid(), cfgB, server, 1400, &err));
    QThread::msleep(1500);

    // Route không trùng đi đúng adapter của nó
    CHECK(bestRouteLuid(aOnly + 5) == adA.luid());
    CHECK(bestRouteLuid(bOnly + 5) == adB.luid());
    // Route trùng: cả hai đều có tuyến, metric ban đầu như nhau (0) -> một trong hai thắng
    CHECK(routeMetricOn(adA.luid(), dupNet, 24) == 0 && routeMetricOn(adB.luid(), dupNet, 24) == 0);
    const quint64 initial = bestRouteLuid(dupNet + 5);
    CHECK(initial == adA.luid() || initial == adB.luid());
    line(QStringLiteral("route trung 198.19.88.5: thang ban dau = %1").arg(initial == adA.luid() ? "A" : (initial == adB.luid() ? "B" : "khac")));

    // Hạ metric tuyến trùng của A -> Windows phải chọn B
    CHECK(netA.setRouteMetric(adA.luid(), dup, 500, &err));
    QThread::msleep(300);
    CHECK(routeMetricOn(adA.luid(), dupNet, 24) == 500);
    CHECK(bestRouteLuid(dupNet + 5) == adB.luid());
    CHECK(bestRouteLuid(aOnly + 5) == adA.luid() && bestRouteLuid(bOnly + 5) == adB.luid()); // route riêng không bị ảnh hưởng

    // Đảo lại: hạ B, trả A
    CHECK(netA.setRouteMetric(adA.luid(), dup, 0, &err));
    CHECK(netB.setRouteMetric(adB.luid(), dup, 500, &err));
    QThread::msleep(300);
    CHECK(routeMetricOn(adA.luid(), dupNet, 24) == 0 && routeMetricOn(adB.luid(), dupNet, 24) == 500);
    CHECK(bestRouteLuid(dupNet + 5) == adA.luid());
    CHECK(routeMetricOn(adB.luid(), dupNet, 24) >= 0); // tuyến bị hạ VẪN CÒN trong bảng

    // Đổi cùng giá trị: không lỗi; tuyến không do cấu hình này thêm: bị từ chối
    CHECK(netB.setRouteMetric(adB.luid(), dup, 500, &err));
    CHECK(!netA.setRouteMetric(adA.luid(), IpRoute{bOnly, 24}, 7, &err) && !err.isEmpty());
    line(QStringLiteral("loi mong doi khi doi tuyen khong phai cua minh: %1").arg(err));
    CHECK(!netA.setRouteMetric(adB.luid(), dup, 7, &err)); // sai adapter

    // Failover: B (đang ưu tiên sau khi đảo ngược dưới đây) bị xóa -> tuyến bị hạ của A thay thế ngay
    CHECK(netA.setRouteMetric(adA.luid(), dup, 500, &err));
    CHECK(netB.setRouteMetric(adB.luid(), dup, 0, &err));
    QThread::msleep(300);
    CHECK(bestRouteLuid(dupNet + 5) == adB.luid());
    const quint64 luidB = adB.luid();
    netB.revert();
    adB.close();
    QThread::msleep(800);
    CHECK(bestRouteLuid(dupNet + 5) == adA.luid()); // tuyến metric 500 của A là tuyến duy nhất còn lại -> vẫn dùng được
    CHECK(routeMetricOn(luidB, dupNet, 24) == -1);

    // Dọn dẹp
    const quint64 luidA = adA.luid();
    netA.revert();
    adA.close();
    QThread::msleep(500);
    CHECK(bestRouteLuid(dupNet + 5) != luidA && bestRouteLuid(aOnly + 5) != luidA);
    CHECK(routeMetricOn(luidA, dupNet, 24) == -1);

    line(QStringLiteral("passed=%1 failed=%2").arg(g_pass).arg(g_fail));
    return g_fail == 0 ? 0 : 1;
}
