#pragma once

#include <QWidget>

class ConnectSessionController;
class GridTab;
class PairingTab;
class PeersTab;
class QLabel;
class QPlainTextEdit;
class QTabWidget;

/// Cửa sổ Connect Together: ghép đôi, quản lý máy, trạng thái chia sẻ điều khiển.
class ConnectWindow : public QWidget
{
    Q_OBJECT

public:
    explicit ConnectWindow(QWidget* parent = nullptr);
    ~ConnectWindow() override;

protected:
    void showEvent(QShowEvent* event) override;
    void closeEvent(QCloseEvent* event) override;

private:
    void buildUi();
    void startController(bool showErrorDialog);
    void appendLog(const QString& text);
    void updateRoleBanner();

    ConnectSessionController* m_controller{nullptr};

    QLabel* m_identityLabel{nullptr};
    class QCheckBox* m_clipboardCheck{nullptr};
    QLabel* m_roleBanner{nullptr};
    QTabWidget* m_tabs{nullptr};
    PairingTab* m_pairingTab{nullptr};
    PeersTab* m_peersTab{nullptr};
    GridTab* m_gridTab{nullptr};
    QPlainTextEdit* m_logView{nullptr};
};
