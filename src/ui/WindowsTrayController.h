#pragma once

#include <QObject>
#include <QString>

class QAction;
class QMenu;
class QSystemTrayIcon;
class QWindow;

namespace remote::update {
class UpdateController;
}

namespace remote::ui {

class WindowsTrayController final : public QObject {
    Q_OBJECT

  public:
    WindowsTrayController(QWindow *window, update::UpdateController *updater,
                          QObject *parent = nullptr);
    ~WindowsTrayController() override;
    void setReceiverReady(bool ready);

  protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

  private:
    void showWindow();
    void refreshUpdateState();

    QWindow *m_window = nullptr;
    update::UpdateController *m_updater = nullptr;
    QSystemTrayIcon *m_tray = nullptr;
    QMenu *m_menu = nullptr;
    QAction *m_receiverStatus = nullptr;
    QAction *m_updateAction = nullptr;
    bool m_quitting = false;
    bool m_hideNoticeShown = false;
    QString m_notifiedVersion;
};

} // namespace remote::ui
