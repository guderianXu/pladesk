#include "security/CertificateTrustStore.h"

#include <QCryptographicHash>
#include <QSettings>

namespace remote {
namespace {

constexpr auto trustGroup = "trustedCertificates/v1";

} // namespace

CertificateTrustStore::CertificateTrustStore(QSettings *settings)
    : m_settings(settings)
{
}

CertificateTrustStore::Match CertificateTrustStore::match(
    const QString &host, const quint16 port, const QString &fingerprint) const
{
    const QString pinned = trustedFingerprint(host, port);
    if (pinned.isEmpty())
        return Match::Unknown;
    return pinned == canonicalFingerprint(fingerprint) ? Match::Trusted : Match::Changed;
}

QString CertificateTrustStore::trustedFingerprint(const QString &host,
                                                   const quint16 port) const
{
    if (!m_settings)
        return {};
    const QString key = settingsKey(host, port);
    if (key.isEmpty())
        return {};
    return canonicalFingerprint(
        m_settings->value(QStringLiteral("%1/%2/fingerprint")
                              .arg(QString::fromLatin1(trustGroup), key)).toString());
}

bool CertificateTrustStore::trust(const QString &host, const quint16 port,
                                  const QString &fingerprint)
{
    if (!m_settings)
        return false;
    const QString endpoint = canonicalEndpoint(host, port);
    const QString canonical = canonicalFingerprint(fingerprint);
    const QString key = settingsKey(host, port);
    if (endpoint.isEmpty() || canonical.isEmpty() || key.isEmpty())
        return false;

    const QString prefix = QStringLiteral("%1/%2/")
        .arg(QString::fromLatin1(trustGroup), key);
    m_settings->setValue(prefix + QStringLiteral("endpoint"), endpoint);
    m_settings->setValue(prefix + QStringLiteral("fingerprint"), canonical);
    m_settings->sync();
    return m_settings->status() == QSettings::NoError;
}

bool CertificateTrustStore::forget(const QString &host, const quint16 port)
{
    if (!m_settings)
        return false;
    const QString key = settingsKey(host, port);
    if (key.isEmpty())
        return false;
    m_settings->remove(QStringLiteral("%1/%2")
                           .arg(QString::fromLatin1(trustGroup), key));
    m_settings->sync();
    return m_settings->status() == QSettings::NoError;
}

QString CertificateTrustStore::canonicalEndpoint(const QString &host, const quint16 port)
{
    QString normalizedHost = host.trimmed().toLower();
    if (normalizedHost.startsWith(QLatin1Char('['))
        && normalizedHost.endsWith(QLatin1Char(']'))) {
        normalizedHost = normalizedHost.sliced(1, normalizedHost.size() - 2);
    }
    if (normalizedHost.isEmpty() || port == 0)
        return {};
    if (normalizedHost.contains(QLatin1Char(':')))
        normalizedHost = QStringLiteral("[%1]").arg(normalizedHost);
    return QStringLiteral("%1:%2").arg(normalizedHost).arg(port);
}

QString CertificateTrustStore::canonicalFingerprint(const QString &fingerprint)
{
    QString hex;
    hex.reserve(64);
    for (const QChar character : fingerprint) {
        if (character.isSpace() || character == QLatin1Char(':')
            || character == QLatin1Char('-')) {
            continue;
        }
        const ushort value = character.unicode();
        const bool isHex = (value >= '0' && value <= '9')
            || (value >= 'a' && value <= 'f')
            || (value >= 'A' && value <= 'F');
        if (!isHex)
            return {};
        hex.append(character.toUpper());
    }
    if (hex.size() != 64)
        return {};

    QString formatted;
    formatted.reserve(95);
    for (qsizetype index = 0; index < hex.size(); index += 2) {
        if (!formatted.isEmpty())
            formatted.append(QLatin1Char(':'));
        formatted.append(hex.sliced(index, 2));
    }
    return formatted;
}

QString CertificateTrustStore::settingsKey(const QString &host, const quint16 port)
{
    const QString endpoint = canonicalEndpoint(host, port);
    if (endpoint.isEmpty())
        return {};
    return QString::fromLatin1(QCryptographicHash::hash(
        endpoint.toUtf8(), QCryptographicHash::Sha256).toHex());
}

} // namespace remote
