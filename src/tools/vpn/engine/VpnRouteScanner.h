#pragma once

#include "VpnRouteConflicts.h"

#include <QList>
#include <QString>

#include <functional>

/**
 * @brief Quét bảng định tuyến IPv4 THẬT của Windows để tìm route của MỌI VPN khác trên máy (v1.37.0).
 *
 * Cửa sổ "Route trùng" trước đây chỉ biết route của các VPN trực tiếp do chính ứng dụng nối (danh sách tuyến dự kiến mà tiến trình
 * phụ báo về). Máy thật thường chạy thêm VPN của phần mềm khác - FortiClient, WireGuard, OpenVPN, Cisco AnyConnect, GlobalProtect,
 * VPN dựng sẵn của Windows (PPP/IKEv2/SSTP/L2TP)... - và route trùng xảy ra chính giữa các VPN đó. Bộ quét này đọc
 * GetAdaptersAddresses + GetIpForwardTable2 (CHỈ ĐỌC, không cần Admin), nhận ra card nào là VPN, bỏ card do ứng dụng tạo (đã có
 * route chính xác từ phiên của nó) và route "nhiễu" (multicast, broadcast, loopback, link-local, địa chỉ chính card), rồi trả mỗi
 * VPN thành một VpnRoutes::ExternalVpn kèm metric tổng thật (metric tuyến + metric card) của từng tuyến.
 *
 * Việc nhận diện card là heuristic theo kiểu card + tên/mô tả (vpnKind) - card của VPN lạ không nằm trong danh sách và có kiểu
 * Ethernet thường sẽ KHÔNG được nhận ra; card VPN có tên chứa "vpn" thì được. Phần thuần (vpnKind/build) tách riêng để test.
 */
namespace VpnRouteScan
{
struct AdapterInfo
{
    quint64 luid{0};
    QString name;        ///< FriendlyName: "Ethernet 3", "wg0", tên kết nối VPN của Windows...
    QString description; ///< "Fortinet SSL VPN Virtual Ethernet Adapter", "WAN Miniport (SSTP)"...
    quint32 ifType{0};   ///< IANA ifType: 23 = PPP, 131 = đường hầm, 6 = Ethernet...
    bool up{false};
    quint32 interfaceMetric{0};
    QList<quint32> localHosts; ///< địa chỉ IPv4 của card + địa chỉ quảng bá mạng con: route /32 tới chúng là của chính card, không phải VPN khai
};

struct RouteRow
{
    quint64 luid{0};
    IpRoute net;
    quint32 metric{0}; ///< metric của riêng tuyến (chưa cộng metric card)
};

/// Loại VPN của một card ("FortiClient", "WireGuard", "VPN Windows"...); RỖNG = không phải VPN (kể cả PPPoE, Teredo, 6to4, ISATAP).
QString vpnKind(const QString& name, const QString& description, quint32 ifType);

/// Card do chính ứng dụng tạo ("OneForAll VPN", "OneForAll - <hồ sơ>") - route của chúng đã được phiên VPN trực tiếp báo chính xác.
bool isOwnAdapter(const QString& name);

/// Route không phải do VPN khai: multicast 224/4, broadcast, loopback 127/8, link-local 169.254/16, /32 của chính card.
bool isNoiseRoute(const IpRoute& net, const QList<quint32>& localHosts);

/// Các hàng của bảng định tuyến thuộc card `adapter` mà VPN THỰC SỰ khai: bỏ route nhiễu (isNoiseRoute) và các /32 trùng địa chỉ quảng bá của
/// một route khác cùng card (Windows tự thêm cho mọi mạng con on-link).
QList<RouteRow> declaredRoutes(const AdapterInfo& adapter, const QList<RouteRow>& rows);

/// Phần thuần: từ danh sách card + hàng bảng định tuyến dựng danh sách VPN ngoài (đã sắp theo tên). Bỏ card đang tắt, card không phải VPN,
/// card của ứng dụng và card không còn route nào sau khi lọc nhiễu.
QList<VpnRoutes::ExternalVpn> build(const QList<AdapterInfo>& adapters, const QList<RouteRow>& rows);

/// Đọc THẬT card + bảng định tuyến IPv4 của máy này (chỉ đọc, chưa lọc gì). false + *error nếu Windows báo lỗi.
bool readSystem(QList<AdapterInfo>* adapters, QList<RouteRow>* rows, QString* error = nullptr);

/// Quét THẬT máy này (chỉ đọc) = readSystem + build. Lỗi đọc thì trả danh sách rỗng và điền *error.
QList<VpnRoutes::ExternalVpn> scanSystem(QString* error = nullptr);

/// Cái mà giao diện gọi: scanSystem() thật, hoặc hàm giả nếu test đã đặt (test không được phụ thuộc VPN đang chạy trên máy kiểm).
QList<VpnRoutes::ExternalVpn> scan(QString* error = nullptr);
using Provider = std::function<QList<VpnRoutes::ExternalVpn>()>;
void setProviderForTest(Provider provider);
} // namespace VpnRouteScan
