#include "core/ConnectionProfileModel.h"

#include <QSettings>
#include <QSet>
#include <QTemporaryDir>
#include <QTest>
#include <QUuid>

using remote::ConnectionProfile;
using remote::ConnectionProfileModel;

class ConnectionProfileModelTest final : public QObject {
    Q_OBJECT

private slots:
    void roundTripsUnicodeIpv6AndNonDefaultPort()
    {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString path = directory.filePath(QStringLiteral("profiles.ini"));

        QString id;
        const QDateTime lastUsed(QDate(2026, 8, 13), QTime(8, 30), Qt::UTC);
        {
            QSettings settings(path, QSettings::IniFormat);
            ConnectionProfileModel model(&settings);

            ConnectionProfile profile;
            profile.host = QStringLiteral("2001:db8::42");
            profile.port = 3391;
            profile.username = QStringLiteral("用户🙂");
            profile.domain = QStringLiteral("研发部");
            profile.lastUsed = lastUsed;
            id = model.upsert(profile);

            QCOMPARE(model.count(), 1);
            QCOMPARE(model.data(model.index(0), ConnectionProfileModel::DisplayNameRole).toString(),
                     QStringLiteral("研发部\\用户🙂 @ [2001:db8::42]:3391"));
        }

        QSettings settings(path, QSettings::IniFormat);
        ConnectionProfileModel reloaded(&settings);
        const auto profile = reloaded.profile(id);
        QVERIFY(profile.has_value());
        QCOMPARE(profile->host, QStringLiteral("2001:db8::42"));
        QCOMPARE(profile->port, 3391);
        QCOMPARE(profile->username, QStringLiteral("用户🙂"));
        QCOMPARE(profile->domain, QStringLiteral("研发部"));
        QCOMPARE(profile->lastUsed, lastUsed);
    }

    void keepsSameHostProfilesForDifferentUsers()
    {
        QTemporaryDir directory;
        QSettings settings(directory.filePath(QStringLiteral("profiles.ini")),
                           QSettings::IniFormat);
        ConnectionProfileModel model(&settings);

        ConnectionProfile alice;
        alice.host = QStringLiteral("rdp.example.test");
        alice.username = QStringLiteral("alice");
        const QString aliceId = model.upsert(alice);

        ConnectionProfile bob = alice;
        bob.username = QStringLiteral("bob");
        bob.id.clear();
        const QString bobId = model.upsert(bob);

        QCOMPARE(model.count(), 2);
        QVERIFY(aliceId != bobId);
        QVERIFY(model.profile(aliceId).has_value());
        QVERIFY(model.profile(bobId).has_value());
    }

    void persistsOnlyExplicitNonSecretFields()
    {
        QTemporaryDir directory;
        const QString path = directory.filePath(QStringLiteral("profiles.ini"));
        QSettings settings(path, QSettings::IniFormat);
        ConnectionProfileModel model(&settings);

        ConnectionProfile profile;
        const QString sentinel = QStringLiteral("DO_NOT_PERSIST_PASSWORD_SENTINEL");
        profile.id = sentinel;
        profile.host = QStringLiteral("10.20.30.40");
        profile.username = QStringLiteral("operator");
        model.upsert(profile);
        settings.sync();

        const QSet<QString> allowedLeaves = {
            QStringLiteral("size"),
            QStringLiteral("id"),
            QStringLiteral("host"),
            QStringLiteral("port"),
            QStringLiteral("username"),
            QStringLiteral("domain"),
            QStringLiteral("hasStoredPassword"),
            QStringLiteral("lastUsed"),
        };
        for (const QString &key : settings.allKeys()) {
            const QString leaf = key.section(QLatin1Char('/'), -1);
            QVERIFY2(leaf.compare(QStringLiteral("password"), Qt::CaseInsensitive) != 0,
                     qPrintable(key));
            QVERIFY2(leaf.compare(QStringLiteral("secret"), Qt::CaseInsensitive) != 0,
                     qPrintable(key));
            QVERIFY2(allowedLeaves.contains(leaf), qPrintable(key));
            QVERIFY(!settings.value(key).toString().contains(sentinel));
        }
    }

    void keepsStableIdsAndPasswordFlagsForExactIdentity()
    {
        QTemporaryDir directory;
        QSettings settings(directory.filePath(QStringLiteral("profiles.ini")),
                           QSettings::IniFormat);
        ConnectionProfileModel model(&settings);

        ConnectionProfile profile;
        profile.host = QStringLiteral("server.local");
        profile.port = 3389;
        profile.username = QStringLiteral("alice");
        profile.domain = QStringLiteral("ACME");
        const QString firstId = model.upsert(profile);
        QVERIFY(!firstId.contains(QLatin1Char('{')));
        QCOMPARE(firstId, firstId.toLower());
        QVERIFY(!QUuid(firstId).isNull());
        QVERIFY(model.setHasStoredPassword(firstId, true));

        profile.id.clear();
        profile.lastUsed = QDateTime::currentDateTimeUtc();
        const QString exactMatchId = model.upsert(profile);
        QCOMPARE(exactMatchId, firstId);
        QCOMPARE(model.count(), 1);
        QVERIFY(model.profile(firstId)->hasStoredPassword);

        profile.id = QStringLiteral("{%1}").arg(firstId.toUpper());
        const QString requestedId = model.upsert(profile);
        QCOMPARE(requestedId, firstId);
        QVERIFY(model.profile(firstId)->hasStoredPassword);
    }

    void identityMutationGetsNewIdAndCannotInheritCredentialFlag()
    {
        QTemporaryDir directory;
        QSettings settings(directory.filePath(QStringLiteral("profiles.ini")),
                           QSettings::IniFormat);
        ConnectionProfileModel model(&settings);

        ConnectionProfile profile;
        profile.host = QStringLiteral("shared-host.local");
        profile.username = QStringLiteral("alice");
        const QString oldId = model.upsert(profile);
        QVERIFY(model.setHasStoredPassword(oldId, true));

        ConnectionProfile changed = *model.profile(oldId);
        changed.username = QStringLiteral("bob");
        const QString newId = model.upsert(changed);

        QVERIFY(newId != oldId);
        QCOMPARE(model.count(), 2);
        QVERIFY(model.profile(oldId)->hasStoredPassword);
        QVERIFY(!model.profile(newId)->hasStoredPassword);
        QVERIFY(model.profile(oldId)->credentialBinding()
                != model.profile(newId)->credentialBinding());
    }

    void removesTouchesAndPersistsPasswordFlag()
    {
        QTemporaryDir directory;
        const QString path = directory.filePath(QStringLiteral("profiles.ini"));
        QString retainedId;
        {
            QSettings settings(path, QSettings::IniFormat);
            ConnectionProfileModel model(&settings);

            ConnectionProfile older;
            older.host = QStringLiteral("older.local");
            older.username = QStringLiteral("alice");
            older.lastUsed = QDateTime(QDate(2020, 1, 1), QTime(0, 0), Qt::UTC);
            const QString removedId = model.upsert(older);

            ConnectionProfile retained;
            retained.host = QStringLiteral("retained.local");
            retained.username = QStringLiteral("bob");
            retained.lastUsed = QDateTime(QDate(2021, 1, 1), QTime(0, 0), Qt::UTC);
            retainedId = model.upsert(retained);

            QVERIFY(model.setHasStoredPassword(retainedId, true));
            QVERIFY(model.touch(removedId));
            QCOMPARE(model.data(model.index(0), ConnectionProfileModel::ProfileIdRole).toString(),
                     removedId);

            const int persistedCount =
                settings.beginReadArray(QStringLiteral("connectionProfiles"));
            QCOMPARE(persistedCount, 2);
            settings.setArrayIndex(0);
            QCOMPARE(settings.value(QStringLiteral("id")).toString(), removedId);
            settings.endArray();

            QVERIFY(model.removeProfile(removedId));
            QVERIFY(!model.removeProfile(removedId));
            QCOMPARE(model.count(), 1);
        }

        QSettings settings(path, QSettings::IniFormat);
        ConnectionProfileModel reloaded(&settings);
        QCOMPARE(reloaded.count(), 1);
        const auto retained = reloaded.profile(retainedId);
        QVERIFY(retained.has_value());
        QVERIFY(retained->hasStoredPassword);
    }
};

QTEST_MAIN(ConnectionProfileModelTest)
#include "tst_connectionprofilemodel.moc"
