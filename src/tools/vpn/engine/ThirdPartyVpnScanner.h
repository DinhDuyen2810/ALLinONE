#pragma once

#include <QByteArray>
#include <QList>
#include <QPair>
#include <QString>
#include <QStringList>

#include "../model/ThirdPartyVpnProfile.h"

/// Phát hiện các hồ sơ VPN đã cấu hình sẵn bởi phần mềm VPN bên thứ ba trên máy (FortiClient,
/// GlobalProtect, OpenVPN GUI, Cisco Secure Client/AnyConnect, V2-VPN-Client của V2Secure) và cho phép MỞ
/// chính phần mềm đó để kết nối. CHỈ ĐỌC thông tin không bí mật (tên + địa chỉ máy chủ, hoặc chỉ TÊN hồ sơ
/// với V2-VPN-Client - xem scanV2Vpn trong .cpp) từ registry/tệp cấu hình của chính phần mềm đó - KHÔNG đụng
/// tới mật khẩu/khóa đã lưu, KHÔNG đọc hay giải mã định dạng hồ sơ riêng của phần mềm đó. Đánh dấu hồ sơ nào
/// ứng dụng tự kết nối trực tiếp được (ThirdPartyVpnProfile::direct - việc kết nối nằm ở direct/, không ở
/// đây). Xem model/ThirdPartyVpnProfile.h.
///
/// V2-VPN-Client (hồ sơ `.v2vpn`) dùng giao thức/định dạng riêng của V2Secure (WireGuard + bước xác thực
/// MFA/OTP ở client) - ứng dụng KHÔNG tự kết nối hồ sơ này (direct = None), chỉ tìm chương trình + hồ sơ rồi
/// MỞ chương trình thật, giống OpenVPN/Cisco. Hồ sơ `.conf` WireGuard chuẩn mà V2Secure cấp (không có OTP)
/// đã dùng được qua tab "WireGuard" có sẵn (WireGuardController::importTunnel) - không cần quét riêng.
namespace ThirdPartyVpnScanner
{
/// Quét toàn bộ (registry + thư mục cấu hình) - trả về mọi hồ sơ tìm được (có thể rỗng nếu máy không cài
/// phần mềm VPN bên thứ ba nào). Chỉ đọc, an toàn, không cần quyền Administrator cho phần lớn vị trí.
QList<ThirdPartyVpnProfile> scan();

/// Mở phần mềm client tương ứng để người dùng kết nối (ShellExecute - cùng cơ chế mở ứng dụng của Windows).
/// Trả về false + *error nếu không tìm thấy/không mở được chương trình.
bool launch(const ThirdPartyVpnProfile& profile, QString* error = nullptr);

// ---- Lõi THUẦN (không registry/tệp/tiến trình) - tách để kiểm thử bằng dữ liệu mẫu ----
namespace internal
{
/// Tách "host:port" (hoặc chỉ "host") của FortiClient thành chuỗi hiển thị gọn; trả nguyên trạng nếu không
/// phân tích được. (Chỉ chuẩn hóa hiển thị - không dùng để kết nối.)
QString normalizeServer(const QString& raw);

/// Đọc dòng `remote <host> <port>` ĐẦU TIÊN trong nội dung tệp .ovpn -> "host:port" (rỗng nếu không có).
QString parseOvpnRemote(const QByteArray& ovpn);

/// Phân tích tệp hồ sơ XML của Cisco (AnyConnect/Secure Client) -> danh sách (HostName, HostAddress) trong
/// <ServerList><HostEntry>. Thuần XML (QXmlStreamReader).
QList<QPair<QString, QString>> parseCiscoProfileXml(const QByteArray& xml);

/// Đường dẫn ĐẦU TIÊN tồn tại trong danh sách ứng viên (rỗng nếu không cái nào tồn tại).
QString firstExistingPath(const QStringList& candidates);

/// true nếu tên tệp .exe khớp chương trình V2-VPN-Client (so khớp LỎNG: bỏ dấu "-"/"_"/khoảng trắng rồi so
/// không phân biệt hoa thường - "V2-VPN-Client.exe", "v2vpn_client.exe", "V2 VPN Client.exe" đều khớp).
bool looksLikeV2VpnClientExe(const QString& fileName);

/// Tên hiển thị từ tên tệp hồ sơ ".v2vpn" (đã bỏ đuôi): bỏ tiền tố "v2vpn-"/"v2vpn_" (quy ước đặt tên khi
/// V2Secure xuất hồ sơ) nếu có, giữ nguyên phần còn lại - "v2vpn-PC_V2SOC_DNDuyen" -> "PC_V2SOC_DNDuyen".
QString v2vpnProfileDisplayName(const QString& baseName);
} // namespace internal
} // namespace ThirdPartyVpnScanner
