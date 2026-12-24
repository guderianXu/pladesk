#pragma once

#include <QAbstractListModel>
#include <QByteArray>
#include <QDateTime>
#include <QList>
#include <QString>

#include <optional>

class QSettings;

namespace remote {

struct ConnectionProfile {
    QString id;
    QString host;
    int port = 3389;
    QString username;
    QString domain;
    bool hasStoredPassword = false;
    QDateTime lastUsed;

    [[nodiscard]] QString displayName() const;
    [[nodiscard]] QByteArray credentialBinding() const;
    [[nodiscard]] bool matches(const QString &candidateHost,
                               int candidatePort,
                               const QString &candidateUsername,
                               const QString &candidateDomain) const;
};

class ConnectionProfileModel final : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(int count READ count NOTIFY countChanged)

public:
    enum Role {
        ProfileIdRole = Qt::UserRole + 1,
        DisplayNameRole,
        HostRole,
        PortRole,
        UsernameRole,
        DomainRole,
        HasStoredPasswordRole,
        LastUsedRole,
    };
    Q_ENUM(Role)

    explicit ConnectionProfileModel(QSettings *settings, QObject *parent = nullptr);

    [[nodiscard]] int rowCount(const QModelIndex &parent = {}) const override;
    [[nodiscard]] QVariant data(const QModelIndex &index, int role) const override;
    [[nodiscard]] QHash<int, QByteArray> roleNames() const override;

    [[nodiscard]] int count() const;
    [[nodiscard]] std::optional<ConnectionProfile> profile(const QString &id) const;

    QString upsert(ConnectionProfile profile);
    bool removeProfile(const QString &id);
    bool setHasStoredPassword(const QString &id, bool hasStoredPassword);
    bool touch(const QString &id);

signals:
    void countChanged();

private:
    [[nodiscard]] int indexOfId(const QString &id) const;
    [[nodiscard]] int indexOfIdentity(const ConnectionProfile &profile) const;
    void load();
    void sortProfiles();
    void persist();

    QSettings *m_settings = nullptr;
    QList<ConnectionProfile> m_profiles;
};

} // namespace remote
