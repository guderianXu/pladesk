#pragma once

#include <QString>

class QSettings;

namespace remote {

// Persists certificate pins separately from credentials. Host names, ports and
// public certificate fingerprints are not secrets, so QSettings is suitable;
// passwords remain exclusively in the operating-system credential store.
class CertificateTrustStore final {
public:
    enum class Match {
        Unknown,
        Trusted,
        Changed,
    };

    explicit CertificateTrustStore(QSettings *settings);

    [[nodiscard]] Match match(const QString &host, quint16 port,
                              const QString &fingerprint) const;
    [[nodiscard]] QString trustedFingerprint(const QString &host, quint16 port) const;
    [[nodiscard]] bool trust(const QString &host, quint16 port,
                             const QString &fingerprint);
    [[nodiscard]] bool forget(const QString &host, quint16 port);

private:
    [[nodiscard]] static QString canonicalEndpoint(const QString &host, quint16 port);
    [[nodiscard]] static QString canonicalFingerprint(const QString &fingerprint);
    [[nodiscard]] static QString settingsKey(const QString &host, quint16 port);

    QSettings *m_settings = nullptr;
};

} // namespace remote
