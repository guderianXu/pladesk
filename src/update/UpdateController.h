#pragma once

#include "update/UpdateManifest.h"

#include <QCryptographicHash>
#include <QFile>
#include <QNetworkAccessManager>
#include <QObject>
#include <QSslCertificate>
#include <QUrl>

namespace remote::update {

class UpdateController final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool enabled READ enabled CONSTANT)
    Q_PROPERTY(QString currentVersion READ currentVersion CONSTANT)
    Q_PROPERTY(QString availableVersion READ availableVersion NOTIFY changed)
    Q_PROPERTY(QString releaseNotes READ releaseNotes NOTIFY changed)
    Q_PROPERTY(QString statusText READ statusText NOTIFY changed)
    Q_PROPERTY(QString errorMessage READ errorMessage NOTIFY changed)
    Q_PROPERTY(qreal progress READ progress NOTIFY changed)
    Q_PROPERTY(bool updateAvailable READ updateAvailable NOTIFY changed)
    Q_PROPERTY(bool checking READ checking NOTIFY changed)
    Q_PROPERTY(bool downloading READ downloading NOTIFY changed)
    Q_PROPERTY(bool readyToInstall READ readyToInstall NOTIFY changed)
    Q_PROPERTY(bool canDownload READ canDownload NOTIFY changed)

  public:
    explicit UpdateController(QObject *parent = nullptr);

    [[nodiscard]] bool enabled() const noexcept;
    [[nodiscard]] QString currentVersion() const;
    [[nodiscard]] QString availableVersion() const;
    [[nodiscard]] QString releaseNotes() const;
    [[nodiscard]] QString statusText() const;
    [[nodiscard]] QString errorMessage() const;
    [[nodiscard]] qreal progress() const noexcept;
    [[nodiscard]] bool updateAvailable() const noexcept;
    [[nodiscard]] bool checking() const noexcept;
    [[nodiscard]] bool downloading() const noexcept;
    [[nodiscard]] bool readyToInstall() const noexcept;
    [[nodiscard]] bool canDownload() const noexcept;

    bool setOrigin(const QUrl &origin, QString *error = nullptr);
    bool setTrustedCaCertificate(const QByteArray &pem, QString *error = nullptr);
    bool setReleaseSigningPublicKey(const QByteArray &key, QString *error = nullptr);
    void showUiPreview();
    Q_INVOKABLE void checkForUpdates();
    Q_INVOKABLE void downloadUpdate();
    Q_INVOKABLE void installAndRestart();
    Q_INVOKABLE void dismiss();

  signals:
    void changed();

  private:
    enum class State { Idle, Checking, Available, Downloading, Ready, Failed, Incompatible };
    void setState(State state, QString status = {}, QString error = {});
    [[nodiscard]] QNetworkRequest requestFor(const QUrl &url) const;
    [[nodiscard]] QUrl artifactUrl() const;
    void clearDownload();

    QNetworkAccessManager m_network;
    QUrl m_origin;
    QList<QSslCertificate> m_additionalCaCertificates;
    QByteArray m_releaseSigningPublicKey;
    UpdateManifest m_manifest;
    State m_state = State::Idle;
    QString m_statusText;
    QString m_errorMessage;
    QString m_stagedPath;
    QFile m_downloadFile;
    QCryptographicHash m_hash{QCryptographicHash::Sha256};
    qint64 m_received = 0;
    qreal m_progress = 0.0;
    bool m_dismissed = false;
};

} // namespace remote::update
