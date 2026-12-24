#include "config/ServerConfiguration.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QSslCertificate>
#include <QStandardPaths>

namespace remote::config {
namespace {

constexpr qint64 MaximumConfigurationBytes = 256 * 1024;
constexpr qint64 MaximumCertificateBytes = 192 * 1024;

bool isLoopbackHost(const QString &host) {
    if (host.compare(QStringLiteral("localhost"), Qt::CaseInsensitive) == 0)
        return true;
    QHostAddress address;
    return address.setAddress(host) && address.isLoopback();
}

bool validOrigin(const QUrl &origin) {
    const QString scheme = origin.scheme().toLower();
    const bool permittedScheme =
        scheme == QStringLiteral("https") ||
        (scheme == QStringLiteral("http") && isLoopbackHost(origin.host()));
    return origin.isValid() && !origin.host().isEmpty() && permittedScheme &&
           origin.userInfo().isEmpty() && !origin.hasQuery() && !origin.hasFragment() &&
           (origin.path().isEmpty() || origin.path() == QStringLiteral("/"));
}

bool validServerId(const QStringView id) {
    if (id.isEmpty())
        return true;
    if (id.size() != 64)
        return false;
    for (const QChar character : id) {
        if (!character.isDigit() &&
            (character.toLower() < QLatin1Char('a') || character.toLower() > QLatin1Char('f')))
            return false;
    }
    return true;
}

bool validHexKey(const QStringView value, const qsizetype bytes) {
    if (value.size() != bytes * 2)
        return false;
    for (const QChar character : value) {
        if (!character.isDigit() &&
            (character.toLower() < QLatin1Char('a') || character.toLower() > QLatin1Char('f')))
            return false;
    }
    return true;
}

bool readBoundedFile(const QString &path, const qint64 maximum, QByteArray *bytes,
                     QString *error) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error)
            *error = QStringLiteral("无法读取服务器配置文件：%1").arg(path);
        return false;
    }
    if (file.size() < 1 || file.size() > maximum) {
        if (error)
            *error = QStringLiteral("服务器配置文件大小无效：%1").arg(path);
        return false;
    }
    *bytes = file.read(maximum + 1);
    if (bytes->isEmpty() || bytes->size() > maximum) {
        if (error)
            *error = QStringLiteral("服务器配置文件内容无效：%1").arg(path);
        return false;
    }
    return true;
}

bool isSafeRelativeFile(const QString &path) {
    if (path.isEmpty() || QDir::isAbsolutePath(path))
        return false;
    const QString clean = QDir::cleanPath(path);
    return clean != QStringLiteral("..") && !clean.startsWith(QStringLiteral("../")) &&
           !clean.contains(QLatin1Char('/')) && !clean.contains(QLatin1Char('\\'));
}

QStringList defaultCandidates() {
    const QString applicationDirectory = QCoreApplication::applicationDirPath();
    QStringList candidates;
    candidates.append(ServerConfigurationLoader::userConfigurationPath());
#if defined(Q_OS_ANDROID)
    candidates.append(QStringLiteral("assets:/remote-server.json"));
#endif
    candidates.append(QDir(applicationDirectory).filePath(QStringLiteral("remote-server.json")));
#if defined(Q_OS_WIN)
    candidates.append(QDir(applicationDirectory).filePath(QStringLiteral("config/remote-server.json")));
#else
    candidates.append(QDir(applicationDirectory)
                          .filePath(QStringLiteral("../share/remote/remote-server.json")));
    for (const QString &dataRoot : QStandardPaths::standardLocations(
             QStandardPaths::GenericDataLocation)) {
        candidates.append(QDir(dataRoot).filePath(QStringLiteral("remote/remote-server.json")));
    }
#endif
    candidates.removeDuplicates();
    return candidates;
}

} // namespace

QString ServerConfigurationLoader::userConfigurationPath() {
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation))
        .filePath(QStringLiteral("server.json"));
}

bool ServerConfigurationLoader::load(ServerConfiguration *configuration, QString *error,
                                     const QString &explicitPath) {
    if (!configuration) {
        if (error)
            *error = QStringLiteral("服务器配置输出参数为空。");
        return false;
    }
    if (!explicitPath.isEmpty())
        return loadFile(QFileInfo(explicitPath).absoluteFilePath(), configuration, error);

    const QStringList candidates = defaultCandidates();
    for (qsizetype candidateIndex = 0; candidateIndex < candidates.size(); ++candidateIndex) {
        const QString &candidate = candidates.at(candidateIndex);
        if (QFileInfo::exists(candidate) || candidate.startsWith(QStringLiteral("assets:/"))) {
            const QString path = candidate.startsWith(QStringLiteral("assets:/"))
                                     ? candidate
                                     : QFileInfo(candidate).absoluteFilePath();
            if (!loadFile(path, configuration, error))
                return false;

            // Existing installs can have a schema-1 user copy which predates signed
            // updates.  It must keep winning over packaged endpoint settings, but it
            // would otherwise shadow the package's release key forever.  Import only
            // the public update key, and only from a package configuration anchored to
            // exactly the same endpoint and CA certificate.  A package cannot silently
            // retarget an already enrolled user configuration.
            if (configuration->updateSigningPublicKey.isEmpty() &&
                path == QFileInfo(userConfigurationPath()).absoluteFilePath()) {
                const QByteArray configuredCaDigest =
                    QCryptographicHash::hash(configuration->caCertificatePem,
                                             QCryptographicHash::Sha256);
                for (qsizetype packageIndex = candidateIndex + 1;
                     packageIndex < candidates.size(); ++packageIndex) {
                    const QString &packageCandidate = candidates.at(packageIndex);
                    if (!QFileInfo::exists(packageCandidate) &&
                        !packageCandidate.startsWith(QStringLiteral("assets:/"))) {
                        continue;
                    }
                    const QString packagePath =
                        packageCandidate.startsWith(QStringLiteral("assets:/"))
                            ? packageCandidate
                            : QFileInfo(packageCandidate).absoluteFilePath();
                    ServerConfiguration packaged;
                    QString ignoredError;
                    if (!loadFile(packagePath, &packaged, &ignoredError))
                        continue;
                    const QByteArray packagedCaDigest =
                        QCryptographicHash::hash(packaged.caCertificatePem,
                                                 QCryptographicHash::Sha256);
                    const bool sameServerIdentity =
                        configuration->expectedServerId.isEmpty() ||
                        packaged.expectedServerId.isEmpty() ||
                        configuration->expectedServerId == packaged.expectedServerId;
                    if (packaged.updateSigningPublicKey.size() == 32 &&
                        packaged.origin == configuration->origin &&
                        packagedCaDigest == configuredCaDigest && sameServerIdentity) {
                        configuration->updateSigningPublicKey =
                            packaged.updateSigningPublicKey;
                        packaged.caCertificatePem.fill('\0');
                        break;
                    }
                    packaged.caCertificatePem.fill('\0');
                }
            }
            return true;
        }
    }
    if (error) {
        *error = QStringLiteral("未找到 remote-server.json。请重新安装 PlaDesk，或导入服务器配置。");
    }
    return false;
}

bool ServerConfigurationLoader::loadFile(const QString &path,
                                         ServerConfiguration *configuration, QString *error) {
    QByteArray bytes;
    if (!readBoundedFile(path, MaximumConfigurationBytes, &bytes, error))
        return false;

    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(bytes, &parseError);
    bytes.fill('\0');
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        if (error)
            *error = QStringLiteral("服务器配置不是有效的 JSON 对象。");
        return false;
    }
    const QJsonObject object = document.object();
    const int schemaVersion = object.value(QStringLiteral("schemaVersion")).toInt(-1);
    if (schemaVersion != 1 && schemaVersion != 2) {
        if (error)
            *error = QStringLiteral("不支持此服务器配置版本。");
        return false;
    }

    QUrl origin(object.value(QStringLiteral("origin")).toString().trimmed());
    if (!validOrigin(origin)) {
        if (error)
            *error = QStringLiteral("服务器地址必须是没有账户、路径或查询参数的 HTTPS 地址。");
        return false;
    }
    origin.setPath({});
    origin.setQuery(QString{});
    origin.setFragment({});

    const QString caFile = object.value(QStringLiteral("caFile")).toString();
    if (!isSafeRelativeFile(caFile)) {
        if (error)
            *error = QStringLiteral("caFile 必须是与配置文件同目录的普通文件名。");
        return false;
    }
    QByteArray certificatePem;
    const QString certificatePath = path.startsWith(QStringLiteral("assets:/"))
                                        ? QStringLiteral("assets:/") + caFile
                                        : QDir(QFileInfo(path).absolutePath()).filePath(caFile);
    if (!readBoundedFile(certificatePath, MaximumCertificateBytes, &certificatePem, error))
        return false;
    if (QSslCertificate::fromData(certificatePem, QSsl::Pem).isEmpty()) {
        certificatePem.fill('\0');
        if (error)
            *error = QStringLiteral("服务器 CA 证书无效。");
        return false;
    }

    QString serverId = object.value(QStringLiteral("serverId")).toString().trimmed().toLower();
    if (!validServerId(serverId)) {
        certificatePem.fill('\0');
        if (error)
            *error = QStringLiteral("服务器身份必须是 64 位十六进制值。");
        return false;
    }

    QByteArray updateSigningPublicKey;
    if (schemaVersion == 2) {
        const QString encodedKey =
            object.value(QStringLiteral("updateSigningPublicKey")).toString().trimmed().toLower();
        if (!validHexKey(encodedKey, 32)) {
            certificatePem.fill('\0');
            if (error)
                *error = QStringLiteral("更新签名公钥必须是 64 位十六进制 Ed25519 公钥。");
            return false;
        }
        updateSigningPublicKey = QByteArray::fromHex(encodedKey.toLatin1());
    }

    *configuration = {std::move(origin), std::move(certificatePem), std::move(serverId),
                      std::move(updateSigningPublicKey), path};
    return true;
}

bool ServerConfigurationLoader::installUserConfiguration(const QString &sourcePath,
                                                         QString *installedPath, QString *error) {
    ServerConfiguration configuration;
    if (!loadFile(QFileInfo(sourcePath).absoluteFilePath(), &configuration, error))
        return false;

    const QString targetPath = userConfigurationPath();
    const QString directory = QFileInfo(targetPath).absolutePath();
    if (!QDir().mkpath(directory)) {
        configuration.caCertificatePem.fill('\0');
        if (error)
            *error = QStringLiteral("无法创建服务器配置目录。");
        return false;
    }

    const QByteArray digest =
        QCryptographicHash::hash(configuration.caCertificatePem, QCryptographicHash::Sha256)
            .toHex();
    const QString caName = QStringLiteral("account-server-ca-%1.pem")
                               .arg(QString::fromLatin1(digest.left(16)));
    const QString caPath = QDir(directory).filePath(caName);
    QSaveFile caOutput(caPath);
    if (!caOutput.open(QIODevice::WriteOnly) ||
        caOutput.write(configuration.caCertificatePem) != configuration.caCertificatePem.size() ||
        !caOutput.commit()) {
        configuration.caCertificatePem.fill('\0');
        if (error)
            *error = QStringLiteral("无法安全保存服务器 CA 证书。");
        return false;
    }
    configuration.caCertificatePem.fill('\0');

    const int schemaVersion = configuration.updateSigningPublicKey.size() == 32 ? 2 : 1;
    QJsonObject object{{QStringLiteral("schemaVersion"), schemaVersion},
                       {QStringLiteral("origin"), configuration.origin.toString()},
                       {QStringLiteral("caFile"), caName}};
    if (!configuration.expectedServerId.isEmpty())
        object.insert(QStringLiteral("serverId"), configuration.expectedServerId);
    if (schemaVersion == 2) {
        object.insert(QStringLiteral("updateSigningPublicKey"),
                      QString::fromLatin1(configuration.updateSigningPublicKey.toHex()));
    }
    const QByteArray normalized = QJsonDocument(object).toJson(QJsonDocument::Indented);
    QSaveFile output(targetPath);
    if (!output.open(QIODevice::WriteOnly) || output.write(normalized) != normalized.size() ||
        !output.commit()) {
        if (error)
            *error = QStringLiteral("无法安全保存服务器配置。");
        return false;
    }
    QFile::setPermissions(targetPath, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    QFile::setPermissions(caPath, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    if (installedPath)
        *installedPath = targetPath;
    return true;
}

} // namespace remote::config
