#include "GridLayout.h"

#include <QDataStream>
#include <QIODevice>

QByteArray GridLayoutCodec::encodeCells(const QList<GridCell>& cells)
{
    QByteArray out;
    QDataStream s(&out, QIODevice::WriteOnly);
    s.setVersion(QDataStream::Qt_6_0);
    s << qint32(cells.size());
    for (const GridCell& c : cells)
        s << c.id << c.machineName << qint32(c.row) << qint32(c.col) << c.isMaster;
    return out;
}

QList<GridCell> GridLayoutCodec::decodeCells(const QByteArray& data, bool* ok)
{
    QList<GridCell> out;
    QDataStream s(data);
    s.setVersion(QDataStream::Qt_6_0);

    qint32 count = 0;
    s >> count;
    // Trần rộng rãi (lưới 3x3 tối đa 9 ô, nhưng không ép cứng kích thước lưới ở lớp mã hóa) - chặn bộ nhớ
    // khi dữ liệu đến từ mạng (dù đã xác thực, vẫn không tin tưởng mù quáng giá trị số).
    if (count < 0 || count > 256)
    {
        if (ok) *ok = false;
        return {};
    }
    for (qint32 i = 0; i < count && s.status() == QDataStream::Ok; ++i)
    {
        GridCell c;
        qint32 row = 0, col = 0;
        s >> c.id >> c.machineName >> row >> col >> c.isMaster;
        c.row = row;
        c.col = col;
        out << c;
    }
    const bool good = s.status() == QDataStream::Ok && s.atEnd() && out.size() == count;
    if (ok) *ok = good;
    return good ? out : QList<GridCell>{};
}

QByteArray GridLayoutCodec::encodeIntroduction(const GridIntroduction& intro)
{
    QByteArray out;
    QDataStream s(&out, QIODevice::WriteOnly);
    s.setVersion(QDataStream::Qt_6_0);
    s << intro.address << qint32(intro.port) << intro.key;
    return out;
}

GridIntroduction GridLayoutCodec::decodeIntroduction(const QByteArray& data, bool* ok)
{
    GridIntroduction intro;
    QDataStream s(data);
    s.setVersion(QDataStream::Qt_6_0);
    qint32 port = 0;
    s >> intro.address >> port >> intro.key;
    intro.port = static_cast<quint16>(qBound(0, port, 65535));
    const bool good = s.status() == QDataStream::Ok && s.atEnd() && (intro.key.isEmpty() || intro.key.size() == 32);
    if (ok) *ok = good;
    if (!good)
        return {};
    return intro;
}
