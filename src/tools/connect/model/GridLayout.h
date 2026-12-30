#pragma once

#include <QByteArray>
#include <QList>
#include <QString>

/// Một máy trong lưới bố trí 3x3 chia sẻ giữa các máy đã ghép đôi (chỉ để HIỂN THỊ giống nhau trên mọi máy -
/// không tự nó cấp quyền điều khiển gì: việc đó vẫn do PairedPeer::side CỤC BỘ của từng máy quyết định,
/// xem GridNeighbor + ConnectSessionController::pushGridLayout).
struct GridCell
{
    QString id;
    QString machineName;
    int row{0}; // -1..1 (lưới 3x3, (0,0) = giữa)
    int col{0};
    bool isMaster{false}; // nhãn hiển thị "máy chủ" - KHÔNG ảnh hưởng ai điều khiển được ai
};

/// Thông tin cần để máy B tự nối/ghép đôi với một láng giềng MỚI mà máy chủ (master) vừa giới thiệu.
struct GridIntroduction
{
    QString address; // rỗng nếu 'key' rỗng (xem dưới)
    quint16 port{0};
    // Rỗng = người nhận PHẢI đã ghép đôi trực tiếp với láng giềng này từ trước (láng giềng là chính máy đã
    // gửi lời giới thiệu, hoặc máy chủ biết chắc cả hai đã từng ghép đôi) - chỉ cần xếp lại hướng (side).
    // Khác rỗng (32 byte) = khóa dài hạn MỚI, máy chủ sinh ngẫu nhiên, gửi CÙNG một khóa cho cả hai đầu qua
    // kênh đã mã hóa riêng với từng máy - hai máy chưa từng ghép đôi trực tiếp giờ tin nhau được.
    QByteArray key;
};

namespace GridLayoutCodec
{
/// Mã hóa/giải mã danh sách ô lưới - dùng cho ProtocolMessage::blob của MessageType::GridLayoutPush.
QByteArray encodeCells(const QList<GridCell>& cells);
QList<GridCell> decodeCells(const QByteArray& data, bool* ok = nullptr);

/// Mã hóa/giải mã MỘT lời giới thiệu láng giềng - dùng cho ProtocolMessage::blob của
/// MessageType::GridNeighborIntroduce.
QByteArray encodeIntroduction(const GridIntroduction& intro);
GridIntroduction decodeIntroduction(const QByteArray& data, bool* ok = nullptr);
}
