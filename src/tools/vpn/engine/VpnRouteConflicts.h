#pragma once

#include "../direct/DirectVpnTypes.h"

#include <QHash>
#include <QList>
#include <QMap>
#include <QObject>
#include <QString>
#include <QStringList>

/**
 * @brief Mô hình "route trùng" khi NHIỀU VPN trực tiếp cùng kết nối (v1.35.0).
 *
 * Mỗi phiên VPN báo danh sách tuyến nó đặt lên adapter của mình. Hai VPN khai CÙNG một mạng đích (vd cả hai cùng có
 * 172.16.6.0/24) thì Windows chỉ dùng một: ai thắng phụ thuộc metric. Mô hình này:
 *  - tìm các route trùng (cùng mạng/độ dài tiền tố) và route không trùng (kèm ghi chú chồng lấn: route dài hơn thắng);
 *  - giữ "VPN ưu tiên" cho từng route trùng: mặc định là VPN nối TRƯỚC (không làm gián đoạn lưu lượng đang chạy), người dùng
 *    chọn VPN khác thì lưu lại (theo mã phiên) để lần sau nối lại vẫn đúng ý;
 *  - suy ra metric mong muốn cho từng tuyến (ưu tiên = kActiveMetric, bị hạ = kDemotedMetric - vẫn còn đó để TỰ thay thế khi
 *    VPN ưu tiên ngắt) và phát metricsChanged() CHỈ với phần chênh so với lần đã gửi - nơi nhận (tab) chuyển xuống tiến
 *    trình phụ của từng phiên.
 * Không đụng tới hệ thống: lớp thuần Qt Core, test được.
 */
namespace VpnRoutes
{
constexpr quint32 kActiveMetric = 0;    ///< tuyến được chọn (cộng metric 1 của adapter = 1)
constexpr quint32 kDemotedMetric = 500; ///< tuyến bị hạ ưu tiên - vẫn nằm trong bảng định tuyến

/// Mạng `outer` chứa trọn mạng `inner` (kể cả bằng nhau).
bool covers(const IpRoute& outer, const IpRoute& inner);

struct Conflict
{
    IpRoute net;
    QStringList sessionIds; ///< các phiên cùng khai route này, theo thứ tự kết nối
    QString preferredId;    ///< phiên đang được chọn
    bool userChosen{false}; ///< người dùng đã chọn (không phải mặc định "nối trước")
};

struct SingleRoute
{
    IpRoute net;
    QString sessionId;
    QString note; ///< ghi chú: toàn phần / chồng lấn với route của VPN khác
};
} // namespace VpnRoutes

class RouteConflictModel : public QObject
{
    Q_OBJECT

public:
    struct Session
    {
        QString id;
        QString name;
        QList<IpRoute> routes;
        int order{0};
        bool reported{false}; ///< đã báo danh sách tuyến (VPN đã lên)
    };

    explicit RouteConflictModel(QObject* parent = nullptr);

    /// Tệp lưu lựa chọn ưu tiên (JSON). Đọc ngay; mỗi lần người dùng chọn/đặt lại thì ghi. Rỗng = không lưu.
    void setStoreFile(const QString& path);

    /// Phiên mới (đang nối, chưa có tuyến). Gọi lại với cùng mã = cập nhật tên.
    void addSession(const QString& id, const QString& name);
    /// Phiên báo danh sách tuyến đã cài (tạo phiên nếu chưa có). Tuyến mới cài luôn có metric kActiveMetric.
    void setRoutes(const QString& id, const QList<IpRoute>& routes);
    void removeSession(const QString& id);

    QList<Session> sessions() const { return m_sessions; }
    QString sessionName(const QString& id) const;

    QList<VpnRoutes::Conflict> conflicts() const;
    QList<VpnRoutes::SingleRoute> uniques() const;
    /// Số route trùng có phiên `id` tham gia.
    int conflictCountFor(const QString& id) const;

    QString preferredFor(const IpRoute& net) const;
    /// Chọn phiên ưu tiên cho một route trùng. false nếu phiên không mang route đó. Lưu lựa chọn.
    bool setPreferred(const IpRoute& net, const QString& sessionId);
    /// Xóa mọi lựa chọn đã lưu -> về mặc định "VPN nối trước".
    void resetPreferences();
    int savedPreferenceCount() const { return static_cast<int>(m_prefs.size()); }

    /// Metric mong muốn của MỌI tuyến của phiên (đã tính theo ưu tiên hiện tại).
    QList<RouteMetric> desiredMetrics(const QString& sessionId) const;

signals:
    void changed();
    /// Chỉ các tuyến có metric KHÁC lần đã gửi trước đó - nơi nhận chuyển xuống tiến trình phụ của phiên.
    void metricsChanged(QString sessionId, QList<RouteMetric> items);

private:
    int indexOf(const QString& id) const;
    void recompute();
    void savePrefs() const;
    QStringList carriers(const IpRoute& net) const;

    QList<Session> m_sessions;
    QMap<QString, QString> m_prefs;                    ///< "10.0.0.0/8" -> mã phiên được chọn
    QHash<QString, QHash<QString, quint32>> m_applied; ///< mã phiên -> "mạng/tiền tố" -> metric đã gửi
    QString m_storeFile;
    int m_nextOrder{0};
};
