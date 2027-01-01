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
    void restoreIntoOpenWalWithExternalReader() {
        QTemporaryDir dir; QVERIFY(dir.isValid());
        const QString sourceDir=dir.filePath("src"), liveDir=dir.filePath("live");
        QVERIFY(QDir().mkpath(sourceDir)); QVERIFY(QDir().mkpath(liveDir));
        const QString src=QDir(sourceDir).filePath("docusearch.db");
        const QString dst=QDir(liveDir).filePath("docusearch.db");
        sqlite3 *s=nullptr,*live=nullptr,*reader=nullptr;
        QCOMPARE(sqlite3_open(src.toUtf8().constData(),&s),SQLITE_OK);
        QCOMPARE(sqlite3_exec(s,"CREATE TABLE Fixture(v INTEGER); INSERT INTO Fixture VALUES(42);",nullptr,nullptr,nullptr),SQLITE_OK);
        BackupManager manager;
        const QString archive=manager.backup(src,dir.filePath("archive")); QVERIFY(!archive.isEmpty());
        sqlite3_close(s);
        QCOMPARE(sqlite3_open(dst.toUtf8().constData(),&live),SQLITE_OK);
        QCOMPARE(sqlite3_exec(live,"PRAGMA journal_mode=WAL; CREATE TABLE Fixture(v INTEGER); INSERT INTO Fixture VALUES(17);",nullptr,nullptr,nullptr),SQLITE_OK);
        QCOMPARE(sqlite3_open(dst.toUtf8().constData(),&reader),SQLITE_OK);
        QCOMPARE(sqlite3_exec(reader,"BEGIN",nullptr,nullptr,nullptr),SQLITE_OK);
        const auto v=[](sqlite3* db){
            sqlite3_stmt* stmt=nullptr; int value=-1;
            if(sqlite3_prepare_v2(db,"SELECT v FROM Fixture",-1,&stmt,nullptr)==SQLITE_OK && sqlite3_step(stmt)==SQLITE_ROW)
                value=sqlite3_column_int(stmt,0);
            sqlite3_finalize(stmt);return value;
        };
        QCOMPARE(v(reader),17);
        QString error;
        QVERIFY2(manager.restore(archive,dst,&error),qPrintable(error));
        QCOMPARE(v(live),42); QCOMPARE(v(reader),17);
        QCOMPARE(sqlite3_exec(reader,"COMMIT",nullptr,nullptr,nullptr),SQLITE_OK);
        QCOMPARE(v(reader),42);
        // Rejected staging validation must not change the index.
        QVERIFY(!manager.restore(archive,dst,&error,[](const QString&,QString* e){*e="fixture incompatible";return false;}));
        QCOMPARE(v(live),42);
        sqlite3_close(reader);sqlite3_close(live);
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
