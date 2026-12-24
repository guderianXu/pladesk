#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>
#include <functional>

namespace remote::passwords {

enum class Operation { Read, Write, Remove };
enum class Status { Ok, NotFound, AccessDenied, Unavailable, BackendError };
struct Result {
    Status status;
    QByteArray data;
};

bool isAvailable();
// Only opaque IDs, never passwords, may be used as lookup attributes.
// Completion runs on the context thread and is dropped if context is destroyed.
void submit(QObject *context, Operation operation, const char *service, const QString &id,
            QByteArray data, std::function<void(Result)> completion);

} // namespace remote::passwords
