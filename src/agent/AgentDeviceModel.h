#pragma once

#include <QAbstractListModel>
#include <QDateTime>
#include <QJsonObject>
#include <QList>
#include <QString>

namespace remote::agent {

struct AgentDevice {
    QString id;
    QString displayName;
    QString platform;
    int protocolVersion = 0;
    bool online = false;
    bool busy = false;
    QDateTime lastSeenAt;
    bool screenCapture = false;
    bool nativeGamepad = false;
    QString publicKey;
};

class AgentDeviceModel final : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(int count READ count NOTIFY countChanged)
    Q_PROPERTY(int remoteCount READ remoteCount NOTIFY remoteCountChanged)
    Q_PROPERTY(bool loading READ loading NOTIFY loadingChanged)
    Q_PROPERTY(bool stale READ stale NOTIFY staleChanged)
    Q_PROPERTY(bool empty READ empty NOTIFY countChanged)

  public:
    enum Role {
        IdRole = Qt::UserRole + 1,
        DisplayNameRole,
        PlatformRole,
        OnlineRole,
        BusyRole,
        LocalDeviceRole,
        StatusRole,
        StatusLabelRole,
        LastSeenEpochRole,
        LastSeenLabelRole,
        ScreenCaptureRole,
        NativeGamepadRole,
        CanConnectRole,
        DiagnosticReasonRole,
    };
    Q_ENUM(Role)

    enum Status { Offline, Online, Busy, ThisDevice, Removed, Error };
    Q_ENUM(Status)

    explicit AgentDeviceModel(QObject *parent = nullptr);

    [[nodiscard]] int rowCount(const QModelIndex &parent = {}) const override;
    [[nodiscard]] QVariant data(const QModelIndex &index, int role) const override;
    [[nodiscard]] QHash<int, QByteArray> roleNames() const override;
    [[nodiscard]] int count() const noexcept;
    [[nodiscard]] int remoteCount() const noexcept;
    [[nodiscard]] bool loading() const noexcept;
    [[nodiscard]] bool stale() const noexcept;
    [[nodiscard]] bool empty() const noexcept;
    [[nodiscard]] QString localDeviceId() const;

    void setLocalDeviceId(QString id);
    void setLoading(bool loading);
    void setStale(bool stale);
    // Returns false and leaves the current model intact for malformed responses.
    bool replaceFromServerJson(const QJsonObject &body, QString *error = nullptr);
    void clear();

  signals:
    void countChanged();
    void remoteCountChanged();
    void loadingChanged();
    void staleChanged();

  private:
    [[nodiscard]] static bool parseDevices(const QJsonObject &body, QList<AgentDevice> *devices,
                                           QString *error);
    [[nodiscard]] static Status statusFor(const AgentDevice &device, bool local) noexcept;
    [[nodiscard]] static QString statusLabelFor(Status status);
    [[nodiscard]] static QString lastSeenLabelFor(const AgentDevice &device);
    [[nodiscard]] static QString diagnosticFor(const AgentDevice &device, bool local);

    QList<AgentDevice> m_devices;
    QString m_localDeviceId;
    bool m_loading = false;
    bool m_stale = false;
};

} // namespace remote::agent
