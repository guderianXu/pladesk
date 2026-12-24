#include "PlanuxFileDialogs.h"
#include "config/ApplicationIdentity.h"
#include "core/SessionController.h"
#include "platform/KeyboardCapture.h"
#include "platform/WindowPresentationPolicy.h"
#include "ui/ApplicationIcon.h"

#include <QCommandLineParser>
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <cstdlib>

int main(int argc, char **argv)
{
    PlanuxFileDialogs::configure();
    QGuiApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("PlaDesk"));
    app.setApplicationVersion(QStringLiteral(REMOTE_APP_VERSION));
    app.setApplicationDisplayName(QStringLiteral("PlaDesk"));
    app.setDesktopFileName(QStringLiteral("io.remote.rdp"));
    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("PlaDesk RDP client"));
    parser.addHelpOption();
    parser.addVersionOption();
    parser.process(app);
    remote::config::setApplicationIdentity();
    app.setWindowIcon(remote::ui::applicationIcon());
    remote::platform::prepareWindowPresentation();
    QQuickStyle::setStyle(QStringLiteral("Basic"));

    remote::SessionController session;
    remote::KeyboardCapture keyboard;
    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("sessionController"), &session);
    engine.rootContext()->setContextProperty(QStringLiteral("keyboardCapture"), &keyboard);
    engine.load(QUrl(QStringLiteral("qrc:/PlaDesk/qml/Main.qml")));
    if (engine.rootObjects().isEmpty())
        return EXIT_FAILURE;
    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst());
    if (!window)
        return EXIT_FAILURE;

    QObject::connect(&keyboard, &remote::KeyboardCapture::keyEvent, window,
                     [&](int key, bool pressed, bool repeat, const QString &text) {
        if (session.active())
            session.sendKey(key, pressed, repeat, text);
    });
    QObject::connect(&keyboard, &remote::KeyboardCapture::releaseShortcutTriggered, window, [&] {
        session.setKeyboardCaptured(false);
        keyboard.release();
    });
    const auto syncCapture = [&session, &keyboard, window] {
        if (session.active() && session.keyboardCaptured() && window->isVisible()
            && window->visibility() != QWindow::Minimized && QGuiApplication::focusWindow() == window)
            keyboard.capture(window);
        else
            keyboard.release();
    };
    QObject::connect(&session, &remote::SessionController::stateChanged, window, syncCapture);
    QObject::connect(&session, &remote::SessionController::keyboardCapturedChanged, window, syncCapture);
    QObject::connect(window, &QWindow::visibilityChanged, window, syncCapture);
    QObject::connect(&app, &QGuiApplication::focusWindowChanged, window,
                     [&session, window, syncCapture](QWindow *focused) {
        if (focused == window && session.active())
            session.restoreInputFocus();
        syncCapture();
    });
    syncCapture();
    return app.exec();
}
