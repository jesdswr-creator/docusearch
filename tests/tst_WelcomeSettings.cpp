#include "../src/core/WelcomeSettings.h"
#include <QtTest/QtTest>
#include <QTemporaryDir>
#include <QSettings>

class TestWelcomeSettings : public QObject {
    Q_OBJECT
private slots:
    void freshProfileOnlyOnce() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("fresh.ini");
        {
            QSettings s(path, QSettings::IniFormat);
            QVERIFY(DocuSearch::prepareWelcomeForProfile(s, false));
            QVERIFY(DocuSearch::markWelcomeHandled(s));
        }
        {
            QSettings restart(path, QSettings::IniFormat);
            // Restart/version upgrade or reset removing the DB: no prompt.
            QVERIFY(!DocuSearch::prepareWelcomeForProfile(restart, true));
            QVERIFY(!DocuSearch::prepareWelcomeForProfile(restart, false));
            QVERIFY(restart.value("welcomeDone").toBool());
        }
    }
    void legacyIndexWithoutSettings() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("legacy-db.ini");
        {
            QSettings s(path, QSettings::IniFormat);
            QVERIFY(!DocuSearch::prepareWelcomeForProfile(s, true));
            QVERIFY(s.value("welcomeDone").toBool());
        }
        QSettings restart(path, QSettings::IniFormat);
        QVERIFY(!DocuSearch::prepareWelcomeForProfile(restart, false));
    }
    void legacySettingsWithoutIndex() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("legacy-settings.ini");
        {
            QSettings s(path, QSettings::IniFormat);
            s.setValue("geometry", QByteArray("fixture"));
            s.setValue("welcomeDone", false);
            s.sync();
            QVERIFY(!DocuSearch::prepareWelcomeForProfile(s, false));
            QCOMPARE(s.value("geometry").toByteArray(), QByteArray("fixture"));
            QVERIFY(s.value("welcomeDone").toBool());
        }
        QSettings restart(path, QSettings::IniFormat);
        QVERIFY(!DocuSearch::prepareWelcomeForProfile(restart, false));
    }
};
QTEST_GUILESS_MAIN(TestWelcomeSettings)
#include "tst_WelcomeSettings.moc"
