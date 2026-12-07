// Công cụ kiểm tra TAY, CHỈ ĐỌC: quét bảng định tuyến THẬT của máy này bằng đúng VpnRouteScanner (route trùng xét cả VPN của phần mềm
// khác, v1.37.0) rồi in:
//   1. mọi card đang bật kèm kết luận "VPN hay không" (để thấy card VPN bị bỏ sót / card thường bị nhận nhầm);
//   2. các VPN ngoài được nhận ra + tuyến + metric tổng sau khi lọc nhiễu;
//   3. các route TRÙNG giữa chúng (dựng bằng đúng RouteConflictModel).
// Không đổi gì trên máy (không thêm/xóa tuyến, không đổi metric, không bật/tắt card) - an toàn khi chạy trên máy có VPN thật đang nối.
// Dùng: vpn_route_scan_real_check [--all-routes]   (--all-routes: in cả hàng bảng định tuyến của card VPN trước khi lọc nhiễu)
// Chạy lại khi sửa VpnRouteScanner::vpnKind/isNoiseRoute hoặc người dùng báo "VPN X không hiện ở Route trùng / card thường bị tính là VPN".
#include "tools/vpn/engine/VpnRouteConflicts.h"
#include "tools/vpn/engine/VpnRouteScanner.h"

#include <QCoreApplication>
#include <QString>

#include <cstdio>

namespace
{
void out(const QString& s)
{
    std::fputs(s.toUtf8().constData(), stdout);
    std::fputs("\n", stdout);
}
} // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    const bool allRoutes = app.arguments().contains(QStringLiteral("--all-routes"));

    QList<VpnRouteScan::AdapterInfo> adapters;
    QList<VpnRouteScan::RouteRow> rows;
    QString err;
    if (!VpnRouteScan::readSystem(&adapters, &rows, &err))
    {
        out(QStringLiteral("LOI doc he thong: ") + err);
        return 1;
    }

    out(QStringLiteral("=== Card dang bat (%1 card, %2 hang bang dinh tuyen IPv4) ===").arg(adapters.size()).arg(rows.size()));
    for (const auto& a : adapters)
    {
        if (!a.up)
            continue;
        const QString kind = VpnRouteScan::vpnKind(a.name, a.description, a.ifType);
        const QString verdict = VpnRouteScan::isOwnAdapter(a.name) ? QStringLiteral("CUA UNG DUNG (bo qua)")
                                : kind.isEmpty()                    ? QStringLiteral("khong phai VPN")
                                                                    : QStringLiteral("VPN: ") + kind;
        out(QStringLiteral("  [%1] ifType=%2 metricCard=%3  \"%4\"  (%5)").arg(verdict).arg(a.ifType).arg(a.interfaceMetric).arg(a.name, a.description));
        if (allRoutes && !kind.isEmpty())
        {
            const auto kept = VpnRouteScan::declaredRoutes(a, rows);
            for (const auto& r : rows)
                if (r.luid == a.luid)
                {
                    bool isKept = false;
                    for (const auto& k : kept)
                        isKept = isKept || (k.net == r.net && k.metric == r.metric);
                    out(QStringLiteral("        hang: %1 metricTuyen=%2%3")
                            .arg(DirectVpn::routeToString(r.net))
                            .arg(r.metric)
                            .arg(isKept ? QString() : QStringLiteral("  (nhieu - bi loc)")));
                }
        }
    }

    const QList<VpnRoutes::ExternalVpn> ext = VpnRouteScan::build(adapters, rows);
    out(QStringLiteral("\n=== VPN cua phan mem khac duoc nhan ra: %1 ===").arg(ext.size()));
    for (const auto& e : ext)
    {
        out(QStringLiteral("  %1  (id %2) - %3 tuyen").arg(e.name, e.id).arg(e.routes.size()));
        for (const IpRoute& r : e.routes)
            out(QStringLiteral("        %1  metric tong=%2").arg(DirectVpn::routeToString(r)).arg(e.costs.value(DirectVpn::routeToString(r))));
    }

    RouteConflictModel model;
    model.setExternalVpns(ext);
    const auto conflicts = model.conflicts();
    out(QStringLiteral("\n=== Route TRUNG giua cac VPN do: %1 ===").arg(conflicts.size()));
    for (const auto& c : conflicts)
    {
        QStringList names, leaders;
        for (const QString& id : c.sessionIds)
            names << QStringLiteral("%1 (metric %2)").arg(model.sessionName(id)).arg(c.cost.value(id));
        for (const QString& id : c.leaders)
            leaders << model.sessionName(id);
        out(QStringLiteral("  %1: %2 -> Windows dung: %3").arg(DirectVpn::routeToString(c.net), names.join(QStringLiteral("  vs  ")), leaders.join(QStringLiteral(" / "))));
    }
    out(QStringLiteral("\n(Chi doc - khong thay doi gi tren may.)"));
    return 0;
}
