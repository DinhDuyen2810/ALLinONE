#pragma once

#include "DirectVpnTypes.h"

#include <QByteArray>
#include <QList>
#include <QString>
#include <QStringList>

#include <atomic>

/// DNS tách miền ("split DNS") cho VPN chia tuyến.
///
/// VẤN ĐỀ (gặp THẬT với FortiGate của người dùng, v1.37.0): máy chủ VPN đẩy xuống DNS NỘI BỘ (vd AD 192.168.120.11) mà
/// KHÔNG phân giải được tên miền công cộng (forwarder hỏng/bị chặn: treo hoặc "server failure" sau ~11 giây). Adapter VPN
/// có metric 1 nên Windows hỏi DNS của nó TRƯỚC cho MỌI tên miền -> mỗi lần mở trang web phải chờ 5-12 giây, dù tuyến
/// mặc định vẫn đi Wi-Fi (ping 8.8.8.8 chỉ 32 ms). Đây KHÔNG phải lỗi định tuyến.
///
/// CÁCH SỬA: sau khi đường hầm lên, dò DNS đầu tiên (nếu là địa chỉ dải riêng). Nếu nó không trả lời tên miền công cộng
/// trong thời hạn thì (1) chỉ dùng nó cho miền nội bộ qua NRPT của Windows (luật "tên miền -> máy chủ DNS"), miền lấy từ
/// hậu tố gateway cấp hoặc suy ra từ bản ghi PTR của chính máy chủ DNS; (2) gỡ DNS khỏi adapter VPN để mọi tên miền
/// còn lại dùng DNS của mạng gốc (Wi-Fi). DNS hoạt động bình thường thì KHÔNG đổi gì.
namespace SplitDns
{
/// Thời hạn chờ máy chủ DNS VPN trả lời tên miền công cộng. DNS doanh nghiệp bình thường trả lời trong vài chục ms;
/// forwarder hỏng thì treo hàng chục giây - 2,5 giây tách bạch hai trường hợp.
constexpr int kProbeTimeoutMs = 2500;

// ---- Gói DNS (hàm thuần, kiểm thử được) ----

/// Gói truy vấn DNS qua UDP: cờ RD, một câu hỏi, lớp IN. `qtype`: 1 = A, 12 = PTR.
QByteArray buildQuery(quint16 id, const QString& name, quint16 qtype);

struct Reply
{
    bool valid{false};     ///< gói hợp lệ, là PHẢN HỒI, đúng id
    int rcode{-1};         ///< 0 = NOERROR, 2 = SERVFAIL, 3 = NXDOMAIN...
    int answers{0};        ///< số bản ghi trả lời
    QStringList ptrNames;  ///< tên trong các bản ghi PTR (đã giải nén con trỏ)
};
Reply parseReply(const QByteArray& packet, quint16 expectedId);

/// 192.168.120.11 -> "11.120.168.192.in-addr.arpa".
QString reverseName(quint32 ip);

/// Tên miền nội bộ suy ra từ tên máy chủ PTR: "dc1.corp.local" -> "corp.local"; "dxc.local" (2 nhãn: coi là chính miền) ->
/// "dxc.local"; một nhãn hoặc ký tự lạ -> "" (không suy ra được).
QString domainFromHostName(const QString& host);

/// Danh sách miền gửi cho luật NRPT: với mỗi hậu tố có cả ".x.y" (mọi tên con) và "x.y" (chính tên miền); bỏ trùng.
QStringList namespacesFor(const QStringList& suffixes, const QString& discoveredDomain);

// ---- Dò máy chủ DNS (CHẶN tối đa ~timeoutMs - chạy ở luồng phụ, KHÔNG ở luồng bộ máy) ----

struct ProbeResult
{
    bool answered{false};       ///< nhận được ít nhất một phản hồi hợp lệ
    bool respondsPublic{false}; ///< trả lời (NOERROR hoặc NXDOMAIN) cho tên miền công cộng đúng hạn
    QString domain;             ///< miền nội bộ suy ra từ PTR của chính máy chủ ("" nếu không có)
};
/// Gửi tới `server` (cổng `port`) hai truy vấn A tên công cộng + một PTR của chính nó, chờ tối đa `timeoutMs`. Gửi lại sau
/// 1 giây nếu chưa có trả lời (UDP có thể rơi gói lúc đường hầm vừa lên). `cancel` đặt true thì thoát sớm.
ProbeResult probeServer(quint32 server, const std::atomic_bool* cancel, int timeoutMs = kProbeTimeoutMs, quint16 port = 53);

// ---- Luật NRPT của Windows (cần Administrator - chỉ gọi trong tiến trình phụ nâng quyền) ----

/// Nhãn đặt vào Comment của luật để chỉ gỡ ĐÚNG luật của adapter này: "OneForAll VPN|<tên adapter>".
QString ruleTag(const QString& adapterName);
/// Script PowerShell: gỡ luật mồ côi (adapter không còn) + luật cũ cùng nhãn, thêm luật mới, xóa bộ nhớ đệm DNS.
QString addRuleScript(const QString& tag, const QStringList& namespaces, const QStringList& servers);
/// Script PowerShell: gỡ luật mang nhãn này, xóa bộ nhớ đệm DNS.
QString removeRuleScript(const QString& tag);
} // namespace SplitDns
