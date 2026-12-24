#include "PasswordManager.h"

#include <qt6keychain/keychain.h>
#include <utility>

namespace remote::passwords {
namespace {
Status status(QKeychain::Error error)
{
    switch (error) {
    case QKeychain::NoError: return Status::Ok;
    case QKeychain::EntryNotFound: return Status::NotFound;
    case QKeychain::AccessDeniedByUser:
    case QKeychain::AccessDenied: return Status::AccessDenied;
    case QKeychain::NoBackendAvailable:
    case QKeychain::NotImplemented: return Status::Unavailable;
    default: return Status::BackendError;
    }
}
} // namespace

bool isAvailable() { return QKeychain::isAvailable(); }

void submit(QObject *context, Operation operation, const char *service, const QString &id,
            QByteArray data, std::function<void(Result)> completion)
{
    const auto name = QString::fromLatin1(service);
    auto start = [&](auto *job) {
        job->setKey(id);
        job->setInsecureFallback(false);
        QObject::connect(job, &QKeychain::Job::finished, context,
                         [job, done = std::move(completion)](QKeychain::Job *) {
                             Result result{status(job->error()), {}};
                             if constexpr (requires { job->binaryData(); }) {
                                 if (result.status == Status::Ok)
                                     result.data = job->binaryData();
                             }
                             done(std::move(result));
                         });
        job->start();
    };
    switch (operation) {
    case Operation::Read: start(new QKeychain::ReadPasswordJob(name, context)); break;
    case Operation::Write: {
        auto *job = new QKeychain::WritePasswordJob(name, context);
        job->setBinaryData(data);
        data.fill('\0');
        start(job);
        break;
    }
    case Operation::Remove: start(new QKeychain::DeletePasswordJob(name, context)); break;
    }
}

} // namespace remote::passwords
