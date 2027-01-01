#include <QtTest>
#include <QTemporaryDir>
#include <QDir>
#include <QFileInfo>
#include <sqlite3.h>
#include "../src/backup/BackupManager.h"
#include "../src/core/Logger.h"
using DocuSearch::BackupManager;

class BackupManagerTest : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() { DocuSearch::Logger::instance().init(qEnvironmentVariable("DOCUSEARCH_BACKUP_TEST_LOG_DIR"),DocuSearch::LogLevel::Trace,true); }
    void cleanupTestCase() { DocuSearch::Logger::instance().shutdown(); }
    void snapshotsCommittedWalIntoReadableArchive() {
        QTemporaryDir home;
        QVERIFY(home.isValid());
        QString sourceDir=home.filePath("source");
        QString destination=home.filePath("backup [demo]'folder");
        QString restoredDir=home.filePath("restored");
        QVERIFY(QDir().mkpath(sourceDir)); QVERIFY(QDir().mkpath(restoredDir));
        const QString source=QDir(sourceDir).filePath("docusearch.db");
        const QString restored=QDir(restoredDir).filePath("docusearch.db");
        sqlite3* db=nullptr;
        QCOMPARE(sqlite3_open(source.toUtf8().constData(),&db),SQLITE_OK);
        QCOMPARE(sqlite3_exec(db,"PRAGMA journal_mode=WAL; PRAGMA wal_autocheckpoint=0;"
            "CREATE TABLE Notes(note TEXT); INSERT INTO Notes VALUES('committed WAL note');",
            nullptr,nullptr,nullptr),SQLITE_OK);
        QVERIFY(QFileInfo(source+"-wal").size()>0);
        BackupManager manager;
        const QString zip=manager.backup(source,destination);
        QVERIFY2(!zip.isEmpty(),"online backup failed");
        QVERIFY(QFileInfo(zip).size()>0);
        QCOMPARE(manager.listBackups(destination).size(),1);
        QVERIFY(!QFileInfo::exists(QDir(destination).filePath("manifest.json")));
        // Original connection stays open, with WAL contents left intact.
        QVERIFY(QFileInfo(source+"-wal").size()>0);
        QString err;
        QVERIFY2(manager.restore(zip,restored,&err),qPrintable(err));
        sqlite3* copy=nullptr;
        QCOMPARE(sqlite3_open_v2(restored.toUtf8().constData(),&copy,SQLITE_OPEN_READONLY,nullptr),SQLITE_OK);
        sqlite3_stmt* st=nullptr;
        QCOMPARE(sqlite3_prepare_v2(copy,"SELECT note FROM Notes;",-1,&st,nullptr),SQLITE_OK);
        QCOMPARE(sqlite3_step(st),SQLITE_ROW);
        QCOMPARE(QString::fromUtf8(reinterpret_cast<const char*>(sqlite3_column_text(st,0))),QStringLiteral("committed WAL note"));
        sqlite3_finalize(st);sqlite3_close(copy);
        const QString another=manager.backup(source,destination);
        QVERIFY(!another.isEmpty()); QVERIFY(another!=zip);
        QCOMPARE(manager.listBackups(destination).size(),2);
        sqlite3_close(db);
    }
    void missingSourceDoesNotCreateBackup() {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        BackupManager manager;
        QVERIFY(manager.backup(dir.filePath("nonexistent.db"),dir.path()).isEmpty());
        QVERIFY(manager.listBackups(dir.path()).isEmpty());
    }
};
QTEST_GUILESS_MAIN(BackupManagerTest)
#include "tst_BackupManager.moc"
