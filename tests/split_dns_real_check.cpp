// Công cụ kiểm tra TAY của "DNS tách miền" (v1.37.1) - KHÔNG phải test tự động (quy tắc 5 của CLAUDE.md).
//
//   split_dns_real_check <ip-DNS> [--timeout <ms>]
//       CHỈ ĐỌC: dò máy chủ DNS THẬT bằng đúng SplitDns::probeServer (2 truy vấn A tên công cộng + 1 PTR của chính nó), in kết
//       quả + thời gian + miền nội bộ suy ra + danh sách miền sẽ gửi cho NRPT. Dùng khi người dùng báo "nối VPN xong Internet
//       chậm": chạy với DNS mà VPN đẩy xuống (vd 192.168.120.11) lúc VPN đang nối. Không đổi gì trên máy.
//
//   split_dns_real_check --print-scripts   (in script NRPT của ứng dụng - để kiểm cú pháp bằng parser PowerShell)
//
//   split_dns_real_check --nrpt        (CẦN Administrator)
//       Thử đúng script NRPT của ứng dụng trên miền GIẢ "oneforall-splitdns-test.invalid" -> 127.0.0.1: thêm luật, hỏi Windows
//       chính sách hiệu lực của một tên con, rồi gỡ và kiểm tra đã gỡ sạch. Chỉ đụng luật có nhãn riêng của công cụ này.
#include "core/PowerShellRunner.h"
#include "tools/vpn/direct/DirectVpnTypes.h"
#include "tools/vpn/direct/SplitDns.h"

#include <QCoreApplication>
#include <QElapsedTimer>

#include <atomic>
#include <cstdio>

static int g_fail = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (cond) { std::printf("  ok   : %s\n", #cond); }                       \
        else { ++g_fail; std::printf("  FAIL : %s (dong %d)\n", #cond, __LINE__); } \
    } while (0)

static QString psOut(const QString& script, bool* ok = nullptr)
{
    bool o = false;
    QString err;
    const QByteArray out = PowerShellRunner::run(script, &o, &err, 60000);
    if (ok)
        *ok = o;
    if (!o)
        std::printf("  (PowerShell loi: %s)\n", qPrintable(err.trimmed()));
    return QString::fromUtf8(out).trimmed();
}

static int nrptCheck()
{
    const QString tag = SplitDns::ruleTag(QStringLiteral("__split_dns_real_check__"));
    const QString ns = QStringLiteral("oneforall-splitdns-test.invalid");
    const QString child = QStringLiteral("host.") + ns;
    std::printf("== NRPT (can Administrator): luat '%s' cho %s -> 127.0.0.1 ==\n", qPrintable(tag), qPrintable(ns));

    bool ok = false;
    psOut(SplitDns::addRuleScript(tag, SplitDns::namespacesFor({ns}, QString()), {QStringLiteral("127.0.0.1")}), &ok);
    CHECK(ok);
    const QString found = psOut(QStringLiteral("(Get-DnsClientNrptRule | Where-Object { $_.Comment -eq '%1' } | Measure-Object).Count").arg(tag));
    std::printf("  so luat tim thay: %s\n", qPrintable(found));
    CHECK(found == "1");
    // Windows tự báo chính sách HIỆU LỰC của một tên con: phải ra máy chủ 127.0.0.1 của luật vừa đặt.
    const QString eff = psOut(QStringLiteral("(Get-DnsClientNrptPolicy -Effective -Namespace '%1' -ErrorAction SilentlyContinue | ForEach-Object { $_.NameServers }) -join ','").arg(child));
    std::printf("  may chu DNS hieu luc cua %s: %s\n", qPrintable(child), qPrintable(eff));
    CHECK(eff.contains("127.0.0.1"));
    // Chạy lại lần nữa phải idempotent (xóa luật cùng nhãn trước khi thêm) - không nhân đôi.
    psOut(SplitDns::addRuleScript(tag, SplitDns::namespacesFor({ns}, QString()), {QStringLiteral("127.0.0.1")}), &ok);
    CHECK(ok);
    CHECK(psOut(QStringLiteral("(Get-DnsClientNrptRule | Where-Object { $_.Comment -eq '%1' } | Measure-Object).Count").arg(tag)) == "1");

    psOut(SplitDns::removeRuleScript(tag), &ok);
    CHECK(ok);
    CHECK(psOut(QStringLiteral("(Get-DnsClientNrptRule | Where-Object { $_.Comment -eq '%1' } | Measure-Object).Count").arg(tag)) == "0");
    std::printf("\nKET QUA: %s\n", g_fail == 0 ? "PASS" : "FAIL");
    return g_fail == 0 ? 0 : 1;
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    const QStringList args = app.arguments().mid(1);
    if (args.contains(QStringLiteral("--nrpt")))
        return nrptCheck();
    if (args.contains(QStringLiteral("--print-scripts")))
    {
        // In đúng script PowerShell mà ứng dụng sẽ chạy (để kiểm cú pháp bằng parser của PowerShell, không cần Administrator).
        const QString tag = SplitDns::ruleTag(QStringLiteral("OneForAll - VPN_TEST"));
        std::printf("%s\n#=====\n%s\n", qPrintable(SplitDns::addRuleScript(tag, SplitDns::namespacesFor({}, QStringLiteral("dxc.local")), {QStringLiteral("192.168.120.11")})),
                    qPrintable(SplitDns::removeRuleScript(tag)));
        return 0;
    }

    int timeoutMs = SplitDns::kProbeTimeoutMs;
    quint32 server = 0;
    for (int i = 0; i < args.size(); ++i)
    {
        if (args[i] == QStringLiteral("--timeout") && i + 1 < args.size())
            timeoutMs = args[++i].toInt();
        else if (!DirectVpn::parseIpv4(args[i], &server))
        {
            std::printf("Dung: split_dns_real_check <ip-DNS> [--timeout <ms>] | --nrpt\n");
            return 2;
        }
    }
    if (server == 0)
    {
        std::printf("Dung: split_dns_real_check <ip-DNS> [--timeout <ms>] | --nrpt\n");
        return 2;
    }
    std::printf("Do DNS %s (timeout %d ms)...\n", qPrintable(DirectVpn::ipv4ToString(server)), timeoutMs);
    QElapsedTimer t;
    t.start();
    const SplitDns::ProbeResult r = SplitDns::probeServer(server, nullptr, timeoutMs);
    std::printf("  mat %lld ms\n", static_cast<long long>(t.elapsed()));
    std::printf("  co phan hoi hop le          : %s\n", r.answered ? "co" : "KHONG");
    std::printf("  tra loi ten mien cong cong  : %s\n", r.respondsPublic ? "CO (DNS khoe - ung dung giu nguyen)" : "KHONG (ung dung se chuyen sang DNS tach mien)");
    std::printf("  mien noi bo suy ra tu PTR   : %s\n", r.domain.isEmpty() ? "(khong suy ra duoc)" : qPrintable(r.domain));
    if (!r.respondsPublic)
        std::printf("  mien gui cho NRPT           : %s\n", qPrintable(SplitDns::namespacesFor({}, r.domain).join(", ")));
    return 0;
}
