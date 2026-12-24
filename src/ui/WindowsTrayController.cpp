#include "ui/WindowsTrayController.h"

#include "ui/ApplicationIcon.h"
#include "update/UpdateController.h"

#include <QAction>
#include <QCoreApplication>
#include <QEvent>
#include <QMenu>
#include <QSystemTrayIcon>
#include <QWindow>

namespace remote::ui {

WindowsTrayController::WindowsTrayController(QWindow *window, update::UpdateController *updater,
                                             QObject *parent)
    : QObject(parent), m_window(window), m_updater(updater) {
    if (!m_window || !QSystemTrayIcon::isSystemTrayAvailable())
        return;

    QCoreApplication::setQuitLockEnabled(false);
    m_window->installEventFilter(this);
    m_menu = new QMenu;
    QAction *open = m_menu->addAction(QStringLiteral("打开 PlaDesk"));
    m_menu->setDefaultAction(open);
    connect(open, &QAction::triggered, this, &WindowsTrayController::showWindow);

    m_receiverStatus = m_menu->addAction(QStringLiteral("无人值守接收：正在检测"));
    m_receiverStatus->setEnabled(false);
    m_menu->addSeparator();
    m_updateAction = m_menu->addAction(QStringLiteral("检查更新"));
    connect(m_updateAction, &QAction::triggered, m_updater, [this] {
        if (m_updater->readyToInstall())
            m_updater->installAndRestart();
        else if (m_updater->canDownload())
            m_updater->downloadUpdate();
        else
            m_updater->checkForUpdates();
    });
    m_menu->addSeparator();
    QAction *quit = m_menu->addAction(QStringLiteral("退出 PlaDesk 界面"));
    connect(quit, &QAction::triggered, this, [this] {
        m_quitting = true;
        if (m_tray)
            m_tray->hide();
        QCoreApplication::quit();
    });

    m_tray = new QSystemTrayIcon(applicationIcon(), this);
    m_tray->setToolTip(QStringLiteral("PlaDesk · 后台运行"));
    m_tray->setContextMenu(m_menu);
    connect(m_tray, &QSystemTrayIcon::activated, this,
            [this](QSystemTrayIcon::ActivationReason reason) {
                if (reason == QSystemTrayIcon::Trigger || reason == QSystemTrayIcon::DoubleClick)
                    showWindow();
            });
    if (m_updater)
        connect(m_updater, &update::UpdateController::changed, this,
                &WindowsTrayController::refreshUpdateState);
    refreshUpdateState();
    m_tray->show();
}

WindowsTrayController::~WindowsTrayController() {
    if (m_tray)
        m_tray->setContextMenu(nullptr);
    delete m_menu;
}

void WindowsTrayController::setReceiverReady(const bool ready) {
    if (!m_receiverStatus)
        return;
    m_receiverStatus->setText(ready ? QStringLiteral("无人值守接收：已就绪")
                                    : QStringLiteral("无人值守接收：界面正在接管"));
}

bool WindowsTrayController::eventFilter(QObject *watched, QEvent *event) {
    if (watched == m_window && event->type() == QEvent::Close && !m_quitting && m_tray) {
        m_window->hide();
        if (!m_hideNoticeShown) {
            m_tray->showMessage(QStringLiteral("PlaDesk 正在后台运行"),
                                QStringLiteral("无人值守服务不会停止；双击托盘图标可重新打开。"),
                                QSystemTrayIcon::Information, 4000);
            m_hideNoticeShown = true;
        }
        return true;
    }
    return QObject::eventFilter(watched, event);
}

void WindowsTrayController::showWindow() {
    if (!m_window)
        return;
    m_window->showNormal();
    m_window->raise();
    m_window->requestActivate();
}

void WindowsTrayController::refreshUpdateState() {
    if (!m_updateAction || !m_updater)
        return;
    if (m_updater->readyToInstall())
        m_updateAction->setText(QStringLiteral("安装已下载的更新"));
    else if (m_updater->downloading())
        m_updateAction->setText(QStringLiteral("正在下载更新…"));
    else if (m_updater->updateAvailable())
        m_updateAction->setText(QStringLiteral("有新版本 %1").arg(m_updater->availableVersion()));
    else
        m_updateAction->setText(QStringLiteral("检查更新"));
    m_updateAction->setEnabled(!m_updater->checking() && !m_updater->downloading());

    if (m_updater->updateAvailable() && !m_updater->availableVersion().isEmpty() &&
        m_notifiedVersion != m_updater->availableVersion() && m_tray) {
        m_notifiedVersion = m_updater->availableVersion();
        m_tray->showMessage(QStringLiteral("PlaDesk 可以更新"),
                            QStringLiteral("版本 %1 已可下载。").arg(m_updater->availableVersion()),
                            QSystemTrayIcon::Information, 5000);
    }
}

} // namespace remote::ui
