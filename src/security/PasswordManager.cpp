#include <libsecret/secret.h>

#include "PasswordManager.h"

#include <QDBusConnectionInterface>
#include <QFutureWatcher>
#include <QThreadPool>
#include <QtConcurrentRun>
#include <memory>
#include <utility>

namespace remote::passwords {
namespace {

constexpr SecretSchema schema = [] {
    SecretSchema s{};
    s.name = "io.remote.PlaDesk.Secret.v1";
    s.attributes[0] = {"service", SECRET_SCHEMA_ATTRIBUTE_STRING};
    s.attributes[1] = {"id", SECRET_SCHEMA_ATTRIBUTE_STRING};
    return s;
}();

Status failure(const GError *error)
{
    if (g_error_matches(error, SECRET_ERROR, SECRET_ERROR_IS_LOCKED)
        || g_error_matches(error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED)
        || g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_ACCESS_DENIED))
        return Status::AccessDenied;
    if (g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_SERVICE_UNKNOWN)
        || g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_NAME_HAS_NO_OWNER)
        || g_error_matches(error, G_IO_ERROR, G_IO_ERROR_NOT_CONNECTED))
        return Status::Unavailable;
    return Status::BackendError;
}

Result execute(Operation operation, const QByteArray &service, const QByteArray &id,
               QByteArray data, GCancellable *cancel)
{
    g_autoptr(GError) error = nullptr;
    if (operation == Operation::Write) {
        g_autoptr(SecretValue) value = secret_value_new(data.constData(), data.size(),
                                                       "application/octet-stream");
        data.fill('\0');
        const bool saved = secret_password_store_binary_sync(
            &schema, SECRET_COLLECTION_DEFAULT, "PlaDesk", value, cancel, &error,
            "service", service.constData(), "id", id.constData(), nullptr);
        return {saved ? Status::Ok : failure(error), {}};
    }
    if (operation == Operation::Remove) {
        const bool removed = secret_password_clear_sync(
            &schema, cancel, &error, "service", service.constData(), "id", id.constData(), nullptr);
        if (error)
            return {failure(error), {}};
        return {removed ? Status::Ok : Status::NotFound, {}};
    }
    g_autoptr(SecretValue) value = secret_password_lookup_binary_sync(
        &schema, cancel, &error, "service", service.constData(), "id", id.constData(), nullptr);
    if (!value)
        return {error ? failure(error) : Status::NotFound, {}};
    gsize size = 0;
    const char *bytes = secret_value_get(value, &size);
    if (size > 2560)
        return {Status::BackendError, {}};
    return {Status::Ok, QByteArray(bytes, static_cast<qsizetype>(size))};
}

} // namespace

bool isAvailable()
{
    auto *bus = QDBusConnection::sessionBus().interface();
    const auto name = QStringLiteral("org.freedesktop.secrets");
    return bus && (bus->isServiceRegistered(name).value()
                   || bus->activatableServiceNames().value().contains(name));
}

void submit(QObject *context, Operation operation, const char *service, const QString &id,
            QByteArray data, std::function<void(Result)> completion)
{
    // Serialize updates so a queued erase cannot be overtaken by an older write.
    static QThreadPool worker;
    worker.setMaxThreadCount(1);
    auto cancel = std::shared_ptr<GCancellable>(g_cancellable_new(), g_object_unref);
    auto *watcher = new QFutureWatcher<Result>(context);
    QObject::connect(watcher, &QObject::destroyed, [cancel] { g_cancellable_cancel(cancel.get()); });
    QObject::connect(watcher, &QFutureWatcher<Result>::finished, context,
                     [watcher, done = std::move(completion)] {
                         watcher->deleteLater();
                         done(watcher->future().takeResult());
                     });
    watcher->setFuture(QtConcurrent::run(&worker, [operation, service = QByteArray(service),
                                                  key = id.toUtf8(), data = std::move(data),
                                                  cancel]() mutable {
        return execute(operation, service, key, std::move(data), cancel.get());
    }));
}

} // namespace remote::passwords
