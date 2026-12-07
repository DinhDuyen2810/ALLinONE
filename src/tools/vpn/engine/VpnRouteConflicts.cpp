#include "VpnRouteConflicts.h"

#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>

#include <algorithm>

namespace VpnRoutes
{
bool covers(const IpRoute& outer, const IpRoute& inner)
{
    if (outer.prefix > inner.prefix)
        return false;
    const quint32 mask = outer.prefix == 0 ? 0u : (0xFFFFFFFFu << (32 - outer.prefix));
    return (inner.network & mask) == (outer.network & mask);
}
} // namespace VpnRoutes

namespace
{
QString keyOf(const IpRoute& r)
{
    return DirectVpn::routeToString(r);
}

bool routeLess(const IpRoute& a, const IpRoute& b)
{
    return a.network != b.network ? a.network < b.network : a.prefix < b.prefix;
}
} // namespace

RouteConflictModel::RouteConflictModel(QObject* parent)
    : QObject(parent)
{
}

void RouteConflictModel::setStoreFile(const QString& path)
{
    m_storeFile = path;
    m_prefs.clear();
    if (path.isEmpty())
        return;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return;
    const QJsonObject prefs = QJsonDocument::fromJson(f.readAll()).object().value("prefs").toObject();
    for (auto it = prefs.begin(); it != prefs.end(); ++it)
    {
        IpRoute r;
        if (DirectVpn::parseRoute(it.key(), &r) && !it.value().toString().isEmpty())
            m_prefs.insert(keyOf(r), it.value().toString());
    }
}

void RouteConflictModel::savePrefs() const
{
    if (m_storeFile.isEmpty())
        return;
    QJsonObject prefs;
    for (auto it = m_prefs.begin(); it != m_prefs.end(); ++it)
        prefs.insert(it.key(), it.value());
    QSaveFile out(m_storeFile);
    if (out.open(QIODevice::WriteOnly))
    {
        out.write(QJsonDocument(QJsonObject{{"prefs", prefs}}).toJson());
        out.commit();
    }
}

int RouteConflictModel::indexOf(const QString& id) const
{
    for (int i = 0; i < m_sessions.size(); ++i)
        if (m_sessions[i].id == id)
            return i;
    return -1;
}

void RouteConflictModel::addSession(const QString& id, const QString& name)
{
    const int i = indexOf(id);
    if (i >= 0)
    {
        m_sessions[i].name = name;
        emit changed();
        return;
    }
    Session s;
    s.id = id;
    s.name = name;
    s.order = m_nextOrder++;
    m_sessions.append(s);
    emit changed();
}

void RouteConflictModel::setRoutes(const QString& id, const QList<IpRoute>& routes)
{
    int i = indexOf(id);
    if (i < 0)
    {
        addSession(id, id);
        i = indexOf(id);
    }
    QList<IpRoute> unique;
    for (const IpRoute& r : routes)
        if (!unique.contains(r))
            unique.append(r);
    std::sort(unique.begin(), unique.end(), routeLess);
    m_sessions[i].routes = unique;
    m_sessions[i].reported = true;
    m_applied.remove(id); // tuyến mới cài: metric đang là kActiveMetric
    recompute();
}

void RouteConflictModel::removeSession(const QString& id)
{
    const int i = indexOf(id);
    if (i < 0)
        return;
    m_sessions.removeAt(i);
    m_applied.remove(id);
    recompute();
}

QString RouteConflictModel::sessionName(const QString& id) const
{
    const int i = indexOf(id);
    return i >= 0 ? m_sessions[i].name : QString();
}

QStringList RouteConflictModel::carriers(const IpRoute& net) const
{
    QStringList out;
    for (const Session& s : m_sessions)
        if (s.reported && s.routes.contains(net))
            out << s.id;
    return out;
}

QString RouteConflictModel::preferredFor(const IpRoute& net) const
{
    const QStringList c = carriers(net);
    if (c.isEmpty())
        return {};
    const QString saved = m_prefs.value(keyOf(net));
    if (!saved.isEmpty() && c.contains(saved))
        return saved;
    return c.first(); // mặc định: VPN nối trước (sessions đã theo thứ tự kết nối)
}

QList<VpnRoutes::Conflict> RouteConflictModel::conflicts() const
{
    QList<IpRoute> all;
    for (const Session& s : m_sessions)
        if (s.reported)
            for (const IpRoute& r : s.routes)
                if (!all.contains(r))
                    all.append(r);
    std::sort(all.begin(), all.end(), routeLess);
    QList<VpnRoutes::Conflict> out;
    for (const IpRoute& r : all)
    {
        const QStringList c = carriers(r);
        if (c.size() < 2)
            continue;
        VpnRoutes::Conflict k;
        k.net = r;
        k.sessionIds = c;
        k.preferredId = preferredFor(r);
        const QString saved = m_prefs.value(keyOf(r));
        k.userChosen = !saved.isEmpty() && c.contains(saved);
        out.append(k);
    }
    return out;
}

QList<VpnRoutes::SingleRoute> RouteConflictModel::uniques() const
{
    QList<VpnRoutes::SingleRoute> out;
    for (const Session& s : m_sessions)
    {
        if (!s.reported)
            continue;
        for (const IpRoute& r : s.routes)
        {
            if (carriers(r).size() != 1)
                continue;
            VpnRoutes::SingleRoute u;
            u.net = r;
            u.sessionId = s.id;
            QStringList notes;
            if (r.prefix == 1 && (r.network == 0x00000000u || r.network == 0x80000000u))
                notes << QStringLiteral("một nửa đường hầm toàn phần (mọi lưu lượng)");
            for (const Session& o : m_sessions)
            {
                if (o.id == s.id || !o.reported)
                    continue;
                for (const IpRoute& r2 : o.routes)
                {
                    if (r2 == r)
                        continue;
                    if (VpnRoutes::covers(r2, r))
                        notes << QStringLiteral("nằm trong %1 của %2").arg(keyOf(r2), o.name);
                    else if (VpnRoutes::covers(r, r2))
                        notes << QStringLiteral("%1 của %2 dài hơn - nó thắng ở phần chồng lấn").arg(keyOf(r2), o.name);
                }
            }
            if (notes.size() > 3)
            {
                const int more = static_cast<int>(notes.size()) - 3;
                notes = notes.mid(0, 3);
                notes << QStringLiteral("... và %1 chồng lấn khác").arg(more);
            }
            u.note = notes.join(QStringLiteral("; "));
            out.append(u);
        }
    }
    return out;
}

int RouteConflictModel::conflictCountFor(const QString& id) const
{
    int n = 0;
    for (const VpnRoutes::Conflict& c : conflicts())
        if (c.sessionIds.contains(id))
            ++n;
    return n;
}

bool RouteConflictModel::setPreferred(const IpRoute& net, const QString& sessionId)
{
    if (!carriers(net).contains(sessionId) || carriers(net).size() < 2)
        return false;
    m_prefs.insert(keyOf(net), sessionId);
    savePrefs();
    recompute();
    return true;
}

void RouteConflictModel::resetPreferences()
{
    m_prefs.clear();
    savePrefs();
    recompute();
}

QList<RouteMetric> RouteConflictModel::desiredMetrics(const QString& sessionId) const
{
    QList<RouteMetric> out;
    const int i = indexOf(sessionId);
    if (i < 0 || !m_sessions[i].reported)
        return out;
    for (const IpRoute& r : m_sessions[i].routes)
    {
        const bool dup = carriers(r).size() >= 2;
        const bool demoted = dup && preferredFor(r) != sessionId;
        out.append(RouteMetric{r, demoted ? VpnRoutes::kDemotedMetric : VpnRoutes::kActiveMetric});
    }
    return out;
}

void RouteConflictModel::recompute()
{
    for (const Session& s : m_sessions)
    {
        if (!s.reported)
            continue;
        QHash<QString, quint32>& applied = m_applied[s.id];
        QList<RouteMetric> changes;
        for (const RouteMetric& m : desiredMetrics(s.id))
        {
            const quint32 before = applied.value(keyOf(m.net), VpnRoutes::kActiveMetric);
            if (before != m.metric)
                changes.append(m);
            applied.insert(keyOf(m.net), m.metric);
        }
        if (!changes.isEmpty())
            emit metricsChanged(s.id, changes);
    }
    emit changed();
}
