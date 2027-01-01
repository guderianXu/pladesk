#include "agent/AgentIdentityVault.h"
#include "security/CredentialStore.h"
#include "security/PasswordManager.h"
#include <QSignalSpy>
#include <QTest>

using namespace remote;

#ifdef REMOTE_TEST_MEMORY_STORE
namespace remote::passwords {
bool isAvailable() { return true; }
void submit(QObject *context, Operation op, const char *service, const QString &id,
            QByteArray data, std::function<void(Result)> done)
{
    const auto key = QByteArray(service) + ':' + id.toUtf8();
    QMetaObject::invokeMethod(context, [=] {
        static QHash<QByteArray, QByteArray> entries;
        if (op == Operation::Write)
            entries.insert(key, data);
        else if (!entries.contains(key))
            return done({Status::NotFound, {}});
        else if (op == Operation::Remove)
            entries.remove(key);
        done({Status::Ok, op == Operation::Read ? entries.value(key) : QByteArray{}});
    }, Qt::QueuedConnection);
}
} // namespace remote::passwords
#endif

class PasswordManagerTest : public QObject {
    Q_OBJECT
    const QString id = QStringLiteral("aab10000-0000-4000-8000-000000000001");
    const QByteArray binding = QByteArray(32, '\0');
private slots:
    void rejectInvalidInput()
    {
        SystemCredentialStore store;
        QSignalSpy writes(&store, &CredentialStore::writeFinished);
        store.write(id, binding, QString(2600, 'a'), 1);
        store.write(id, {}, QStringLiteral("example"), 2);
        QVERIFY(writes.isEmpty());
        QTRY_COMPARE(writes.size(), 2);
        for (const auto &args : writes)
            QCOMPARE(args[2].value<CredentialResult>().status, CredentialStatus::BackendError);
    }
#if defined(REMOTE_TEST_MEMORY_STORE) || defined(REMOTE_PLANUX_KEYCHAIN)
    void identityBindingAndRemoval()
    {
        SystemCredentialStore store;
        QSignalSpy writes(&store, &CredentialStore::writeFinished);
        QSignalSpy reads(&store, &CredentialStore::readFinished);
        QSignalSpy removes(&store, &CredentialStore::removeFinished);
        const QString secret = QStringLiteral("测试🔑");
        store.write(id, binding, secret, 1);
        QTRY_COMPARE(writes.size(), 1);
        QVERIFY(writes.first()[2].value<CredentialResult>().ok());
        store.read(id, binding, 2);
        store.read(id, QByteArray(32, 'x'), 3);
        QTRY_COMPARE(reads.size(), 2);
        QCOMPARE(reads[0][2].value<CredentialResult>().secret, secret);
        QCOMPARE(reads[1][1].toULongLong(), 3u);
        const auto mismatch = reads[1][2].value<CredentialResult>();
        QCOMPARE(mismatch.status, CredentialStatus::IdentityMismatch);
        QVERIFY(mismatch.secret.isEmpty());
        store.remove(id, 4);
        QTRY_COMPARE(removes.size(), 1);
        QVERIFY(removes.first()[2].value<CredentialResult>().ok());
        store.read(id, binding, 5);
        QTRY_COMPARE(reads.size(), 3);
        QCOMPARE(reads.last()[2].value<CredentialResult>().status, CredentialStatus::NotFound);
    }
#ifdef REMOTE_PLANUX_KEYCHAIN
    void persist()
    {
        SystemCredentialStore store;
        QSignalSpy writes(&store, &CredentialStore::writeFinished);
        store.write(id, binding, QStringLiteral("first-fixture"), 1);
        store.write(id, binding, QStringLiteral("updated-fixture"), 2);
        QTRY_COMPARE(writes.size(), 2);
        for (const auto &args : writes) QVERIFY(args[2].value<CredentialResult>().ok());
    }
    void restored()
    {
        SystemCredentialStore store;
        QSignalSpy reads(&store, &CredentialStore::readFinished);
        store.read(id, binding, 1);
        QTRY_COMPARE(reads.size(), 1);
        QVERIFY(reads.first()[2].value<CredentialResult>().secret == QStringLiteral("updated-fixture"));
    }
#endif
    void agentBinaryPayload()
    {
        agent::AgentIdentityVault vault;
        QSignalSpy reads(&vault, &agent::AgentIdentityVault::loadFinished);
        agent::AgentEnrollmentSecret entry{QString(64, 'a'), QString(32, 'b'),
                                           QByteArray(32, '\0'), QByteArray(32, 't')};
        vault.save(entry, 1);
        vault.load(entry.serverId, 2);
        QTRY_COMPARE(reads.size(), 1);
        const auto result = reads.first()[2].value<agent::AgentVaultResult>();
        QVERIFY(result.ok());
        QCOMPARE(result.enrollment.identityPrivateKey, entry.identityPrivateKey);
        QCOMPARE(result.enrollment.deviceToken, entry.deviceToken);
    }
#endif
#ifndef REMOTE_TEST_MEMORY_STORE
    void unavailableSession()
    {
        QVERIFY(!passwords::isAvailable());
        SystemCredentialStore store;
        QSignalSpy writes(&store, &CredentialStore::writeFinished);
        store.write(id, binding, QStringLiteral("example"), 1);
        QTRY_COMPARE(writes.size(), 1);
        QCOMPARE(writes.first()[2].value<CredentialResult>().status, CredentialStatus::Unavailable);
        bool finished = false;
        passwords::submit(this, passwords::Operation::Read, "io.remote.test", id, {},
                          [&](passwords::Result result) {
            finished = true;
            QVERIFY(result.status != passwords::Status::Ok);
            QVERIFY(result.data.isEmpty());
        });
        QTRY_VERIFY(finished);
    }
#endif
};

QTEST_GUILESS_MAIN(PasswordManagerTest)
#include "tst_passwordmanager.moc"
