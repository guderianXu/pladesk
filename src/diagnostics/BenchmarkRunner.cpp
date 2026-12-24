#include "diagnostics/BenchmarkRunner.h"

#include "core/ConnectionProfileModel.h"
#include "core/SessionController.h"

#include <QElapsedTimer>
#include <QGuiApplication>
#include <QImage>
#include <QLoggingCategory>
#include <QSettings>
#include <QTimer>

#include <cstdlib>

namespace remote {

int listBenchmarkProfiles()
{
    QSettings settings;
    ConnectionProfileModel profiles(&settings);
    if (profiles.rowCount() == 0) {
        qInfo("No saved connection profiles");
        return EXIT_SUCCESS;
    }

    for (int row = 0; row < profiles.rowCount(); ++row) {
        const QModelIndex index = profiles.index(row, 0);
        qInfo().noquote().nospace()
            << profiles.data(index, ConnectionProfileModel::ProfileIdRole).toString()
            << "  "
            << profiles.data(index, ConnectionProfileModel::DisplayNameRole).toString();
    }
    return EXIT_SUCCESS;
}

int runBenchmark(QGuiApplication &app, const BenchmarkOptions &options)
{
    SessionController controller;
    QElapsedTimer elapsed;
    QTimer durationTimer;
    QTimer connectionTimer;
    QTimer shutdownTimer;
    quint64 deliveredFrames = 0;
    quint64 deliveredBytes = 0;
    bool profileResolved = false;
    bool connected = false;
    bool stopping = false;

    durationTimer.setSingleShot(true);
    connectionTimer.setSingleShot(true);
    shutdownTimer.setSingleShot(true);

    QObject::connect(&controller, &SessionController::profileSelected, &app,
                     [&](const QString &id, const QString &host, int port,
                         const QString &username, const QString &domain, bool) {
        profileResolved = true;
        controller.connectToHost(host, port, username, QString(), domain, false,
                                 id, options.width, options.height, 100);
    });
    QObject::connect(&controller, &SessionController::frameReady, &app,
                     [&](const QImage &frame) {
        if (frame.isNull())
            return;
        ++deliveredFrames;
        deliveredBytes += static_cast<quint64>(frame.sizeInBytes());
    });
    QObject::connect(&controller, &SessionController::certificateChallenge, &app,
                     [&](const QString &, int, const QString &, bool) {
        qCritical("Benchmark stopped: the server certificate requires interactive review");
        controller.respondToCertificate(false);
    });
    QObject::connect(&controller, &SessionController::stateChanged, &app, [&] {
        switch (controller.state()) {
        case SessionController::State::Connected:
            if (!connected) {
                connected = true;
                connectionTimer.stop();
                elapsed.start();
                durationTimer.start(options.durationSeconds * 1000);
                qInfo().nospace() << "Benchmark connected at "
                                  << options.width << 'x' << options.height
                                  << " for " << options.durationSeconds << " seconds";
            }
            break;
        case SessionController::State::Failed:
            qCritical().noquote() << "Benchmark connection failed:"
                                  << controller.errorMessage();
            QCoreApplication::exit(EXIT_FAILURE);
            break;
        case SessionController::State::Idle:
            if (stopping) {
                const double seconds = elapsed.isValid()
                    ? elapsed.elapsed() / 1000.0 : 0.0;
                const double fps = seconds > 0.0 ? deliveredFrames / seconds : 0.0;
                const double mibPerSecond = seconds > 0.0
                    ? deliveredBytes / seconds / (1024.0 * 1024.0) : 0.0;
                qInfo().nospace() << "Benchmark result frames=" << deliveredFrames
                                  << " fps=" << fps
                                  << " deliveredMiBPerSecond=" << mibPerSecond;
                QCoreApplication::exit(EXIT_SUCCESS);
            }
            break;
        default:
            break;
        }
    });

    QObject::connect(&durationTimer, &QTimer::timeout, &app, [&] {
        stopping = true;
        controller.disconnectFromHost();
        shutdownTimer.start(10000);
    });
    QObject::connect(&connectionTimer, &QTimer::timeout, &app, [&] {
        qCritical("Benchmark connection timed out");
        QCoreApplication::exit(EXIT_FAILURE);
    });
    QObject::connect(&shutdownTimer, &QTimer::timeout, &app, [&] {
        qCritical("Benchmark disconnect timed out");
        QCoreApplication::exit(EXIT_FAILURE);
    });

    controller.selectProfile(options.profileId);
    if (!profileResolved) {
        qCritical().noquote() << "Benchmark profile was not found:" << options.profileId;
        return EXIT_FAILURE;
    }
    connectionTimer.start(30000);
    return app.exec();
}

} // namespace remote
