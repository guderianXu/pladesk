#include "core/ConnectionProfileModel.h"

#include <QSettings>
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QUuid>

#include <algorithm>

namespace remote {
namespace {

constexpr auto kProfilesArray = "connectionProfiles";

QString canonicalUuid(const QString &value)
{
    const QUuid uuid(value);
    if (uuid.isNull())
        return {};
    return uuid.toString(QUuid::WithoutBraces).toLower();
}

QString newProfileId()
{
    return QUuid::createUuid().toString(QUuid::WithoutBraces).toLower();
}

QDateTime normalizedLastUsed(const QDateTime &value)
{
    return value.isValid() ? value.toUTC() : QDateTime::currentDateTimeUtc();
}

} // namespace

QString ConnectionProfile::displayName() const
{
    QString endpoint = host;
    if (port != 3389) {
        if (endpoint.contains(QLatin1Char(':')) && !endpoint.startsWith(QLatin1Char('[')))
            endpoint = QStringLiteral("[%1]").arg(endpoint);
        endpoint += QStringLiteral(":%1").arg(port);
    }

    QString account = username;
    if (!domain.isEmpty() && !username.isEmpty())
        account = QStringLiteral("%1\\%2").arg(domain, username);

    if (account.isEmpty())
        return endpoint;
    if (endpoint.isEmpty())
        return account;
    return QStringLiteral("%1 @ %2").arg(account, endpoint);
}

QByteArray ConnectionProfile::credentialBinding() const
{
    const QJsonArray identity = {host, port, username, domain};
    return QCryptographicHash::hash(QJsonDocument(identity).toJson(QJsonDocument::Compact),
                                    QCryptographicHash::Sha256);
}

bool ConnectionProfile::matches(const QString &candidateHost,
                                int candidatePort,
                                const QString &candidateUsername,
                                const QString &candidateDomain) const
{
    return host == candidateHost && port == candidatePort && username == candidateUsername
        && domain == candidateDomain;
}

ConnectionProfileModel::ConnectionProfileModel(QSettings *settings, QObject *parent)
    : QAbstractListModel(parent)
    , m_settings(settings != nullptr ? settings : new QSettings(this))
{
    load();
}

int ConnectionProfileModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : m_profiles.size();
}

QVariant ConnectionProfileModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_profiles.size())
        return {};

    const auto &profile = m_profiles.at(index.row());
    switch (role) {
    case ProfileIdRole:
        return profile.id;
    case DisplayNameRole:
        return profile.displayName();
    case HostRole:
        return profile.host;
    case PortRole:
        return profile.port;
    case UsernameRole:
        return profile.username;
    case DomainRole:
        return profile.domain;
    case HasStoredPasswordRole:
        return profile.hasStoredPassword;
    case LastUsedRole:
        return profile.lastUsed;
    default:
        return {};
    }
}

QHash<int, QByteArray> ConnectionProfileModel::roleNames() const
{
    return {
        {ProfileIdRole, "profileId"},
        {DisplayNameRole, "displayName"},
        {HostRole, "host"},
        {PortRole, "port"},
        {UsernameRole, "username"},
        {DomainRole, "domain"},
        {HasStoredPasswordRole, "hasStoredPassword"},
        {LastUsedRole, "lastUsed"},
    };
}

int ConnectionProfileModel::count() const
{
    return m_profiles.size();
}

std::optional<ConnectionProfile> ConnectionProfileModel::profile(const QString &id) const
{
    const int index = indexOfId(id);
    if (index < 0)
        return std::nullopt;
    return m_profiles.at(index);
}

QString ConnectionProfileModel::upsert(ConnectionProfile candidate)
{
    const QString requestedId = canonicalUuid(candidate.id);
    int targetIndex = indexOfId(requestedId);

    if (targetIndex >= 0) {
        const auto &requestedProfile = m_profiles.at(targetIndex);
        if (!requestedProfile.matches(candidate.host,
                                      candidate.port,
                                      candidate.username,
                                      candidate.domain)) {
            targetIndex = -1;
        }
    }

    if (targetIndex < 0)
        targetIndex = indexOfIdentity(candidate);

    const int oldCount = m_profiles.size();
    beginResetModel();

    if (targetIndex >= 0) {
        const QString stableId = m_profiles.at(targetIndex).id;
        const bool passwordFlag = m_profiles.at(targetIndex).hasStoredPassword;
        candidate.id = stableId;
        candidate.hasStoredPassword = passwordFlag;
        candidate.lastUsed = normalizedLastUsed(candidate.lastUsed);
        m_profiles[targetIndex] = candidate;
    } else {
        candidate.id = newProfileId();
        // A new identity cannot use a credential stored under another profile ID.
        candidate.hasStoredPassword = false;
        candidate.lastUsed = normalizedLastUsed(candidate.lastUsed);
        m_profiles.append(candidate);
    }

    sortProfiles();
    endResetModel();
    persist();

    if (m_profiles.size() != oldCount)
        emit countChanged();
    return candidate.id;
}

bool ConnectionProfileModel::removeProfile(const QString &id)
{
    const int index = indexOfId(id);
    if (index < 0)
        return false;

    beginRemoveRows({}, index, index);
    m_profiles.removeAt(index);
    endRemoveRows();
    persist();
    emit countChanged();
    return true;
}

bool ConnectionProfileModel::setHasStoredPassword(const QString &id, bool hasStoredPassword)
{
    const int index = indexOfId(id);
    if (index < 0)
        return false;
    if (m_profiles.at(index).hasStoredPassword == hasStoredPassword)
        return true;

    m_profiles[index].hasStoredPassword = hasStoredPassword;
    const QModelIndex modelIndex = createIndex(index, 0);
    emit dataChanged(modelIndex, modelIndex, {HasStoredPasswordRole});
    persist();
    return true;
}

bool ConnectionProfileModel::touch(const QString &id)
{
    const int index = indexOfId(id);
    if (index < 0)
        return false;

    beginResetModel();
    m_profiles[index].lastUsed = QDateTime::currentDateTimeUtc();
    sortProfiles();
    endResetModel();
    persist();
    return true;
}

int ConnectionProfileModel::indexOfId(const QString &id) const
{
    const QString canonicalId = canonicalUuid(id);
    if (canonicalId.isEmpty())
        return -1;

    for (int index = 0; index < m_profiles.size(); ++index) {
        if (m_profiles.at(index).id == canonicalId)
            return index;
    }
    return -1;
}

int ConnectionProfileModel::indexOfIdentity(const ConnectionProfile &profile) const
{
    for (int index = 0; index < m_profiles.size(); ++index) {
        if (m_profiles.at(index).matches(profile.host,
                                        profile.port,
                                        profile.username,
                                        profile.domain)) {
            return index;
        }
    }
    return -1;
}

void ConnectionProfileModel::load()
{
    const int count = m_settings->beginReadArray(QLatin1String(kProfilesArray));
    m_profiles.reserve(count);

    for (int index = 0; index < count; ++index) {
        m_settings->setArrayIndex(index);

        ConnectionProfile profile;
        profile.id = canonicalUuid(m_settings->value(QStringLiteral("id")).toString());
        if (profile.id.isEmpty() || indexOfId(profile.id) >= 0)
            profile.id = newProfileId();

        profile.host = m_settings->value(QStringLiteral("host")).toString();
        profile.port = m_settings->value(QStringLiteral("port"), 3389).toInt();
        if (profile.port < 1 || profile.port > 65535)
            profile.port = 3389;
        profile.username = m_settings->value(QStringLiteral("username")).toString();
        profile.domain = m_settings->value(QStringLiteral("domain")).toString();
        profile.hasStoredPassword =
            m_settings->value(QStringLiteral("hasStoredPassword"), false).toBool();
        profile.lastUsed = m_settings->value(QStringLiteral("lastUsed")).toDateTime();

        m_profiles.append(profile);
    }
    m_settings->endArray();

    sortProfiles();
}

void ConnectionProfileModel::sortProfiles()
{
    std::stable_sort(m_profiles.begin(), m_profiles.end(), [](const auto &left, const auto &right) {
        if (left.lastUsed.isValid() != right.lastUsed.isValid())
            return left.lastUsed.isValid();
        if (left.lastUsed != right.lastUsed)
            return left.lastUsed > right.lastUsed;
        return left.id < right.id;
    });
}

void ConnectionProfileModel::persist()
{
    m_settings->remove(QLatin1String(kProfilesArray));
    m_settings->beginWriteArray(QLatin1String(kProfilesArray), m_profiles.size());
    for (int index = 0; index < m_profiles.size(); ++index) {
        m_settings->setArrayIndex(index);
        const auto &profile = m_profiles.at(index);
        m_settings->setValue(QStringLiteral("id"), profile.id);
        m_settings->setValue(QStringLiteral("host"), profile.host);
        m_settings->setValue(QStringLiteral("port"), profile.port);
        m_settings->setValue(QStringLiteral("username"), profile.username);
        m_settings->setValue(QStringLiteral("domain"), profile.domain);
        m_settings->setValue(QStringLiteral("hasStoredPassword"), profile.hasStoredPassword);
        m_settings->setValue(QStringLiteral("lastUsed"), profile.lastUsed);
    }
    m_settings->endArray();
    m_settings->sync();
}

} // namespace remote
