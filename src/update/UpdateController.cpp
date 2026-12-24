#include "update/UpdateController.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSslConfiguration>
#include <QStandardPaths>

#ifdef Q_OS_WIN
#include <windows.h>
#include <shellapi.h>
#endif

namespace remote::update {

namespace {
constexpr qint64 MaximumManifestBytes = 64 * 1024;
const QString RuntimeAbi(QStringLiteral(REMOTE_WINDOWS_RUNTIME_ABI));
} // namespace

UpdateController::UpdateController(QObject *parent) : QObject(parent) {}

bool UpdateController::enabled() const noexcept {
#ifdef Q_OS_WIN
    return m_releaseSigningPublicKey.size() == 32;
#else
    return false;
#endif
}

bool UpdateController::setReleaseSigningPublicKey(const QByteArray &key, QString *error) {
    if (key.size() != 32) {
        if (error)
            *error = QStringLiteral("更新签名公钥无效，已停用自动更新。");
        return false;
    }
    m_releaseSigningPublicKey = key;
    return true;
}
QString UpdateController::currentVersion() const {
    return QStringLiteral(REMOTE_APP_VERSION);
}
QString UpdateController::availableVersion() const {
    return m_manifest.version;
}
QString UpdateController::releaseNotes() const {
    return m_manifest.notes;
}
QString UpdateController::statusText() const {
    return m_statusText;
}
QString UpdateController::errorMessage() const {
    return m_errorMessage;
}
qreal UpdateController::progress() const noexcept {
    return m_progress;
}
bool UpdateController::updateAvailable() const noexcept {
    return !m_dismissed &&
           (m_state == State::Available || m_state == State::Downloading ||
            m_state == State::Ready || m_state == State::Incompatible ||
            m_state == State::Failed) &&
           !m_manifest.version.isEmpty();
}
bool UpdateController::checking() const noexcept {
    return m_state == State::Checking;
}
bool UpdateController::downloading() const noexcept {
    return m_state == State::Downloading;
}
bool UpdateController::readyToInstall() const noexcept {
    return m_state == State::Ready;
}
bool UpdateController::canDownload() const noexcept {
    return m_manifest.artifactKind == UpdateManifest::ArtifactKind::Installer &&
           (m_state == State::Available || m_state == State::Failed);
}

bool UpdateController::setOrigin(const QUrl &origin, QString *error) {
    if (!origin.isValid() || origin.scheme().compare(QStringLiteral("https"),
                                                      Qt::CaseInsensitive) != 0 ||
        origin.host().isEmpty() || !origin.userInfo().isEmpty() || origin.hasQuery() ||
        origin.hasFragment() ||
        (!origin.path().isEmpty() && origin.path() != QStringLiteral("/"))) {
        if (error)
            *error = QStringLiteral("更新服务器必须是无路径的 HTTPS 地址。");
        return false;
    }
    m_origin = origin;
    m_origin.setPath({});
    m_origin.setQuery(QString{});
    m_origin.setFragment({});
    return true;
}

bool UpdateController::setTrustedCaCertificate(const QByteArray &pem, QString *error) {
    const auto certificates = QSslCertificate::fromData(pem, QSsl::Pem);
    if (certificates.isEmpty()) {
        if (error)
            *error = QStringLiteral("更新服务器的 CA 证书无效。");
        return false;
    }
    m_additionalCaCertificates = certificates;
    return true;
}

void UpdateController::showUiPreview() {
    m_manifest.version = QStringLiteral("0.2.1");
    m_manifest.notes = QStringLiteral("新增安全的 Windows 单文件更新，并保留失败回退。");
    m_manifest.runtimeAbi = RuntimeAbi;
    m_manifest.artifactKind = UpdateManifest::ArtifactKind::Installer;
    m_dismissed = false;
    setState(State::Available, QStringLiteral("发现新版本 0.2.1"));
}

QNetworkRequest UpdateController::requestFor(const QUrl &url) const {
    QNetworkRequest request(url);
    request.setRawHeader("Accept", "application/json, application/octet-stream");
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(20'000);
    if (!m_additionalCaCertificates.isEmpty()) {
        auto ssl = request.sslConfiguration();
        auto authorities = ssl.caCertificates();
        authorities.append(m_additionalCaCertificates);
        ssl.setCaCertificates(authorities);
        request.setSslConfiguration(ssl);
    }
    return request;
}

void UpdateController::checkForUpdates() {
    if (!enabled() || m_origin.isEmpty() || checking() || downloading())
        return;
    m_dismissed = false;
    m_manifest = {};
    setState(State::Checking, QStringLiteral("正在检查更新…"));
    QUrl url = m_origin;
    url.setPath(QStringLiteral("/updates/windows-x64/manifest.json"));
    QNetworkReply *reply = m_network.get(requestFor(url));
    reply->setReadBufferSize(MaximumManifestBytes + 1);
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        const QByteArray bytes = reply->readAll();
        QString error;
        UpdateManifest manifest;
        if (reply->error() != QNetworkReply::NoError) {
            setState(State::Failed, {}, QStringLiteral("检查更新失败：") + reply->errorString());
        } else if (bytes.size() > MaximumManifestBytes ||
                   !parseSignedUpdateManifest(bytes, m_releaseSigningPublicKey, &manifest,
                                              &error)) {
            setState(State::Failed, {}, QStringLiteral("更新信息无效：") + error);
        } else if (!isNewerVersion(manifest.version, currentVersion())) {
            setState(State::Idle, QStringLiteral("当前已是最新版本"));
        } else {
            m_manifest = std::move(manifest);
            if (m_manifest.artifactKind != UpdateManifest::ArtifactKind::Installer) {
                setState(State::Incompatible,
                         QStringLiteral("服务器仍在提供旧式更新，需要发布完整安装包"));
            } else {
                setState(State::Available, QStringLiteral("发现新版本 %1").arg(m_manifest.version));
            }
        }
        reply->deleteLater();
    });
}

QUrl UpdateController::artifactUrl() const {
    QUrl url = m_origin;
    url.setPath(m_manifest.artifactPath);
    return url;
}

void UpdateController::downloadUpdate() {
    if (m_state != State::Available ||
        m_manifest.artifactKind != UpdateManifest::ArtifactKind::Installer)
        return;
    clearDownload();
    const QString stagingDirectory =
        QDir(QStandardPaths::writableLocation(QStandardPaths::TempLocation))
            .filePath(QStringLiteral("PlaDesk/updates"));
    if (!QDir().mkpath(stagingDirectory)) {
        setState(State::Failed, {}, QStringLiteral("无法创建安全的更新暂存目录。"));
        return;
    }
    m_stagedPath =
        QDir(stagingDirectory)
            .filePath(QStringLiteral("PlaDesk-Setup-%1.exe").arg(m_manifest.version));
    m_downloadFile.setFileName(m_stagedPath);
    if (!m_downloadFile.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        setState(State::Failed, {}, QStringLiteral("无法在程序目录暂存更新，请检查写入权限。"));
        return;
    }
    m_hash.reset();
    m_received = 0;
    m_progress = 0.0;
    setState(State::Downloading, QStringLiteral("正在下载更新…"));
    QNetworkReply *reply = m_network.get(requestFor(artifactUrl()));
    reply->setReadBufferSize(256 * 1024);
    const auto consume = [this, reply] {
        const QByteArray bytes = reply->readAll();
        if (bytes.isEmpty())
            return;
        m_received += bytes.size();
        if (m_received > m_manifest.size || m_downloadFile.write(bytes) != bytes.size()) {
            reply->abort();
            return;
        }
        m_hash.addData(bytes);
        m_progress = qBound(0.0, qreal(m_received) / qreal(m_manifest.size), 1.0);
        emit changed();
    };
    connect(reply, &QIODevice::readyRead, this, consume);
    connect(reply, &QNetworkReply::finished, this, [this, reply, consume] {
        consume();
        m_downloadFile.flush();
        m_downloadFile.close();
        const bool valid = reply->error() == QNetworkReply::NoError &&
                           m_received == m_manifest.size &&
                           m_hash.result().toHex() == m_manifest.sha256;
        if (!valid) {
            QFile::remove(m_stagedPath);
            setState(State::Failed, {},
                     reply->error() == QNetworkReply::NoError
                         ? QStringLiteral("更新文件校验失败，已丢弃下载内容。")
                         : QStringLiteral("下载更新失败：") + reply->errorString());
        } else {
            m_progress = 1.0;
            setState(State::Ready, QStringLiteral("安装包已下载并通过校验"));
        }
        reply->deleteLater();
    });
}

void UpdateController::installAndRestart() {
#ifdef Q_OS_WIN
    if (m_state != State::Ready || m_stagedPath.isEmpty())
        return;
    const QString executable = QCoreApplication::applicationFilePath();
    const QFileInfo executableInfo(executable);
    const QString staged = QFileInfo(m_stagedPath).absoluteFilePath();
    const QString expectedName = QStringLiteral("PlaDesk-Setup-%1.exe").arg(m_manifest.version);
    if (executableInfo.fileName().compare(QStringLiteral("pladesk.exe"), Qt::CaseInsensitive) != 0 ||
        m_manifest.artifactKind != UpdateManifest::ArtifactKind::Installer ||
        QFileInfo(staged).fileName() != expectedName || !QFileInfo::exists(staged) ||
        m_manifest.sha256.size() != 64) {
        setState(State::Failed, {}, QStringLiteral("更新暂存文件或安装目标无效，已取消安装。"));
        return;
    }
    SHELLEXECUTEINFOW launch{};
    launch.cbSize = sizeof(launch);
    launch.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
    launch.hwnd = nullptr;
    launch.lpVerb = L"open";
    const std::wstring installerNative = QDir::toNativeSeparators(staged).toStdWString();
    const std::wstring parametersNative = L"/S";
    const std::wstring workingDirectoryNative =
        QDir::toNativeSeparators(QFileInfo(staged).absolutePath()).toStdWString();
    launch.lpFile = installerNative.c_str();
    launch.lpParameters = parametersNative.c_str();
    launch.lpDirectory = workingDirectoryNative.c_str();
    launch.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&launch)) {
        setState(State::Failed, {},
                 GetLastError() == ERROR_CANCELLED
                     ? QStringLiteral("已取消启动安装包。")
                     : QStringLiteral("无法启动已校验的更新安装包。"));
        return;
    }
    if (launch.hProcess)
        CloseHandle(launch.hProcess);
    setState(State::Idle, QStringLiteral("正在启动安装包；授权后将替换旧版并重新打开 PlaDesk…"));
    QCoreApplication::quit();
#endif
}

void UpdateController::dismiss() {
    m_dismissed = true;
    emit changed();
}

void UpdateController::setState(State state, QString status, QString error) {
    m_state = state;
    m_statusText = std::move(status);
    m_errorMessage = std::move(error);
    emit changed();
}

void UpdateController::clearDownload() {
    if (m_downloadFile.isOpen())
        m_downloadFile.close();
    if (!m_stagedPath.isEmpty())
        QFile::remove(m_stagedPath);
    m_received = 0;
    m_progress = 0.0;
}

} // namespace remote::update
