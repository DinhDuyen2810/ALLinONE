#include "SplitDns.h"

#include "core/PowerShellRunner.h"

#include <QElapsedTimer>
#include <QRandomGenerator>
#include <QRegularExpression>

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <cstring>

namespace SplitDns
{
namespace
{
quint16 rd16(const QByteArray& p, int off)
{
    return static_cast<quint16>((static_cast<quint8>(p[off]) << 8) | static_cast<quint8>(p[off + 1]));
}

void wr16(QByteArray& p, quint16 v)
{
    p.append(static_cast<char>(v >> 8));
    p.append(static_cast<char>(v & 0xFF));
}

/// Đọc một tên DNS tại `offset` (có xử lý con trỏ nén). *next = vị trí ngay sau tên TẠI CHỖ (không theo con trỏ).
bool readName(const QByteArray& p, int offset, int* next, QString* out)
{
    QStringList labels;
    int pos = offset;
    int end = -1;
    int jumps = 0;
    while (true)
    {
        if (pos < 0 || pos >= p.size())
            return false;
        const int len = static_cast<quint8>(p[pos]);
        if (len == 0)
        {
            if (end < 0)
                end = pos + 1;
            break;
        }
        if ((len & 0xC0) == 0xC0)
        {
            if (pos + 1 >= p.size())
                return false;
            if (end < 0)
                end = pos + 2;
            if (++jumps > 16)
                return false; // vòng con trỏ
            pos = ((len & 0x3F) << 8) | static_cast<quint8>(p[pos + 1]);
            continue;
        }
        if ((len & 0xC0) != 0 || pos + 1 + len > p.size() || labels.size() >= 127)
            return false;
        labels << QString::fromLatin1(p.constData() + pos + 1, len);
        pos += 1 + len;
    }
    if (next)
        *next = end;
    if (out)
        *out = labels.join(QLatin1Char('.'));
    return true;
}

/// Nhãn DNS hợp lệ để đưa vào luật NRPT: chữ/số/gạch ngang/gạch dưới, 1-63 ký tự.
bool validLabel(const QString& l)
{
    static const QRegularExpression re(QStringLiteral("^[a-z0-9_-]{1,63}$"));
    return re.match(l).hasMatch();
}

bool validDomain(const QString& d)
{
    if (d.isEmpty() || d.size() > 253)
        return false;
    for (const QString& l : d.split(QLatin1Char('.')))
        if (!validLabel(l))
            return false;
    return true;
}

QString normalizeDomain(QString s)
{
    s = s.trimmed().toLower();
    while (s.startsWith(QLatin1Char('.')))
        s.remove(0, 1);
    while (s.endsWith(QLatin1Char('.')))
        s.chop(1);
    return s;
}

QString psList(const QStringList& items)
{
    QStringList q;
    for (const QString& i : items)
        q << QStringLiteral("'") + PowerShellRunner::quoteLiteral(i) + QStringLiteral("'");
    return QStringLiteral("@(") + q.join(QLatin1Char(',')) + QStringLiteral(")");
}
} // namespace

QByteArray buildQuery(quint16 id, const QString& name, quint16 qtype)
{
    QByteArray q;
    wr16(q, id);
    wr16(q, 0x0100); // RD
    wr16(q, 1);      // QDCOUNT
    wr16(q, 0);
    wr16(q, 0);
    wr16(q, 0);
    for (const QString& label : name.split(QLatin1Char('.'), Qt::SkipEmptyParts))
    {
        const QByteArray l = label.toLatin1().left(63);
        q.append(static_cast<char>(l.size()));
        q.append(l);
    }
    q.append('\0');
    wr16(q, qtype);
    wr16(q, 1); // IN
    return q;
}

Reply parseReply(const QByteArray& packet, quint16 expectedId)
{
    Reply r;
    if (packet.size() < 12 || rd16(packet, 0) != expectedId)
        return r;
    const quint16 flags = rd16(packet, 2);
    if (!(flags & 0x8000))
        return r; // không phải phản hồi
    r.valid = true;
    r.rcode = flags & 0x000F;
    const int qd = rd16(packet, 4);
    const int an = rd16(packet, 6);
    int pos = 12;
    for (int i = 0; i < qd; ++i)
    {
        if (!readName(packet, pos, &pos, nullptr) || pos + 4 > packet.size())
            return r;
        pos += 4;
    }
    for (int i = 0; i < an && i < 64; ++i)
    {
        if (!readName(packet, pos, &pos, nullptr) || pos + 10 > packet.size())
            return r;
        const quint16 type = rd16(packet, pos);
        const int rdlen = rd16(packet, pos + 8);
        const int rdata = pos + 10;
        if (rdata + rdlen > packet.size())
            return r;
        ++r.answers;
        if (type == 12)
        {
            QString name;
            if (readName(packet, rdata, nullptr, &name))
                r.ptrNames << name;
        }
        pos = rdata + rdlen;
    }
    return r;
}

QString reverseName(quint32 ip)
{
    return QStringLiteral("%1.%2.%3.%4.in-addr.arpa")
        .arg(ip & 0xFF)
        .arg((ip >> 8) & 0xFF)
        .arg((ip >> 16) & 0xFF)
        .arg((ip >> 24) & 0xFF);
}

QString domainFromHostName(const QString& host)
{
    const QString h = normalizeDomain(host);
    if (!validDomain(h))
        return QString();
    QStringList labels = h.split(QLatin1Char('.'));
    if (labels.size() < 2)
        return QString();
    if (labels.size() == 2)
        return h; // "dxc.local": AD thường đăng ký PTR là chính tên miền
    labels.removeFirst();
    return labels.join(QLatin1Char('.'));
}

QStringList namespacesFor(const QStringList& suffixes, const QString& discoveredDomain)
{
    QStringList out;
    auto add = [&out](const QString& raw) {
        const QString s = normalizeDomain(raw);
        if (!validDomain(s))
            return;
        const QString dotted = QLatin1Char('.') + s;
        if (!out.contains(dotted))
            out << dotted; // mọi tên con: *.s
        if (!out.contains(s))
            out << s;      // chính tên miền (vd \\corp.local\SYSVOL)
    };
    static const QRegularExpression sep(QStringLiteral("[,;\\s]+"));
    for (const QString& s : suffixes)
        for (const QString& part : s.split(sep, Qt::SkipEmptyParts))
            add(part);
    add(discoveredDomain);
    return out;
}

ProbeResult probeServer(quint32 server, const std::atomic_bool* cancel, int timeoutMs, quint16 port)
{
    ProbeResult out;
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
        return out;
    struct WsaGuard
    {
        ~WsaGuard() { WSACleanup(); }
    } wsaGuard;

    SOCKET s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET)
        return out;
    sockaddr_in sa;
    std::memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons(port);
    sa.sin_addr.s_addr = htonl(server);
    if (::connect(s, reinterpret_cast<sockaddr*>(&sa), sizeof(sa)) != 0)
    {
        ::closesocket(s);
        return out;
    }

    struct Query
    {
        quint16 id;
        QByteArray packet;
        bool isPublic;
        bool done{false};
    };
    const quint16 base = static_cast<quint16>(QRandomGenerator::global()->generate() & 0xFFFF);
    QList<Query> queries;
    queries.append({static_cast<quint16>(base + 1), buildQuery(base + 1, QStringLiteral("www.msftconnecttest.com"), 1), true});
    queries.append({static_cast<quint16>(base + 2), buildQuery(base + 2, QStringLiteral("www.cloudflare.com"), 1), true});
    queries.append({static_cast<quint16>(base + 3), buildQuery(base + 3, reverseName(server), 12), false});

    QElapsedTimer clock;
    clock.start();
    int sends = 0;
    char buf[2048];
    while (clock.elapsed() < timeoutMs && !(cancel && cancel->load()))
    {
        if (sends < 2 && clock.elapsed() >= sends * 1000)
        {
            for (const Query& q : queries)
                if (!q.done)
                    ::send(s, q.packet.constData(), q.packet.size(), 0);
            ++sends;
        }
        fd_set rf;
        FD_ZERO(&rf);
        FD_SET(s, &rf);
        timeval tv;
        tv.tv_sec = 0;
        tv.tv_usec = 50 * 1000;
        if (::select(0, &rf, nullptr, nullptr, &tv) > 0)
        {
            const int n = ::recv(s, buf, sizeof(buf), 0);
            if (n > 0)
            {
                const QByteArray pkt(buf, n);
                for (Query& q : queries)
                {
                    const Reply r = parseReply(pkt, q.id);
                    if (!r.valid || q.done)
                        continue;
                    q.done = true;
                    out.answered = true;
                    if (q.isPublic)
                    {
                        if (r.rcode == 0 || r.rcode == 3)
                            out.respondsPublic = true;
                    }
                    else if (r.rcode == 0 && !r.ptrNames.isEmpty())
                        out.domain = domainFromHostName(r.ptrNames.first());
                }
            }
        }
        if (out.respondsPublic)
            break; // máy chủ DNS ổn - không cần biết miền nội bộ
        bool all = true;
        for (const Query& q : queries)
            all = all && q.done;
        if (all)
            break; // trả lời hết nhưng không có tên công cộng nào thành công (vd SERVFAIL) - khỏi chờ hết hạn
    }
    ::closesocket(s);
    return out;
}

QString ruleTag(const QString& adapterName)
{
    return QStringLiteral("OneForAll VPN|") + adapterName;
}

QString addRuleScript(const QString& tag, const QStringList& namespaces, const QStringList& servers)
{
    const QString t = QStringLiteral("'") + PowerShellRunner::quoteLiteral(tag) + QStringLiteral("'");
    return QStringLiteral(
               "$ErrorActionPreference = 'Stop'\n"
               "$tag = %1\n"
               "$prefix = 'OneForAll VPN|'\n"
               "try {\n"
               "  # Gỡ luật cũ cùng nhãn + luật MỒ CÔI (adapter đã mất do tiến trình phụ bị giết giữa chừng).\n"
               "  Get-DnsClientNrptRule | Where-Object { $_.Comment -like ($prefix + '*') } | ForEach-Object {\n"
               "    $an = $_.Comment.Substring($prefix.Length)\n"
               "    if ($_.Comment -eq $tag -or -not (Get-NetAdapter -Name $an -ErrorAction SilentlyContinue)) {\n"
               "      Remove-DnsClientNrptRule -Name $_.Name -Force\n"
               "    }\n"
               "  }\n"
               "  Add-DnsClientNrptRule -Namespace %2 -NameServers %3 -Comment $tag -DisplayName $tag | Out-Null\n"
               "  Clear-DnsClientCache\n"
               "} catch { [Console]::Error.WriteLine($_.Exception.Message); exit 1 }\n")
        .arg(t, psList(namespaces), psList(servers));
}

QString removeRuleScript(const QString& tag)
{
    const QString t = QStringLiteral("'") + PowerShellRunner::quoteLiteral(tag) + QStringLiteral("'");
    return QStringLiteral(
               "$ErrorActionPreference = 'Stop'\n"
               "$tag = %1\n"
               "try {\n"
               "  Get-DnsClientNrptRule | Where-Object { $_.Comment -eq $tag } | ForEach-Object { Remove-DnsClientNrptRule -Name $_.Name -Force }\n"
               "  Clear-DnsClientCache\n"
               "} catch { [Console]::Error.WriteLine($_.Exception.Message); exit 1 }\n")
        .arg(t);
}
} // namespace SplitDns
