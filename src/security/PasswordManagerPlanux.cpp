#include "PasswordManager.h"
#include <PlanuxKeychain.h>
#include <QFutureWatcher>
#include <QThreadPool>
#include <QtConcurrentRun>

namespace remote::passwords {
bool isAvailable()
{
    QByteArray empty;
    return PlanuxKeychain::exchange('P', {}, empty) == PlanuxKeychain::Status::Ok;
}

void submit(QObject *context, Operation operation, const char *service, const QString &id,
            QByteArray data, std::function<void(Result)> completion)
{
    static QThreadPool queue;
    queue.setMaxThreadCount(1);
    auto *watcher = new QFutureWatcher<Result>(context);
    QObject::connect(watcher, &QFutureWatcher<Result>::finished, context,
                     [watcher, done = std::move(completion)] {
                         watcher->deleteLater();
                         done(watcher->future().takeResult());
                     });
    const auto account = QByteArray(service) + '\0' + id.toUtf8();
    watcher->setFuture(QtConcurrent::run(&queue, [operation, account, data = std::move(data)]() mutable -> Result {
        const char op = operation == Operation::Read ? 'g' : operation == Operation::Write ? 's' : 'd';
        const auto status = PlanuxKeychain::exchange(op, account, data);
        if (status == PlanuxKeychain::Status::Ok && op == 'g' && data.size() <= 2560)
            return {Status::Ok, std::move(data)};
        data.fill('\0');
        if (status == PlanuxKeychain::Status::Ok && op != 'g') return {Status::Ok, {}};
        if (status == PlanuxKeychain::Status::NotFound) return {Status::NotFound, {}};
        if (status == PlanuxKeychain::Status::Unavailable) return {Status::Unavailable, {}};
        return {Status::BackendError, {}};
    }));
}
} // namespace remote::passwords
