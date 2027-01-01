#include <QtTest/QtTest>
#include <QTemporaryDir>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSignalSpy>
#include "../src/monitoring/FileWatcher.h"
#include "../src/core/FileUtils.h"
#ifdef Q_OS_WIN
#include <windows.h>
#endif
using namespace DocuSearch;

class tst_FileWatcher : public QObject {
    Q_OBJECT
private slots:
    void recursivePairedMoveAndStop() {
#ifdef Q_OS_WIN
        QTemporaryDir dir;QVERIFY(dir.isValid());
        const QString oldPath=dir.filePath("old.pdf"),midPath=dir.filePath("renamed.pdf"),newPath=dir.filePath("nested/new.pdf");
        QFile f(oldPath);QVERIFY(f.open(QIODevice::WriteOnly));QVERIFY(f.write("body")==4);f.close();
        QVERIFY(QDir().mkpath(dir.filePath("nested")));
        FileWatcher watcher;
        QSignalSpy renamed(&watcher,&FileWatcher::fileRenamed), added(&watcher,&FileWatcher::fileAdded),
            removed(&watcher,&FileWatcher::fileDeleted),rescan(&watcher,&FileWatcher::rescanRequested);
        QVERIFY(watcher.addWatch(dir.path()));QVERIFY(watcher.isWatched(dir.path()));QTest::qWait(500);
        const auto native=[](const QString& p){return QDir::toNativeSeparators(p).toStdWString();};
        const auto clean=[](const QString& p){return QDir::cleanPath(QDir::fromNativeSeparators(p));};
        const auto hasPair=[&](const QString& a,const QString& b){for(const auto& r:renamed)if(clean(r[0].toString())==clean(a)&&clean(r[1].toString())==clean(b))return true;return false;};
        const auto hasPath=[&](const QSignalSpy& spy,const QString& p){for(const auto& r:spy)if(clean(r[0].toString())==clean(p))return true;return false;};
        QVERIFY(MoveFileExW(native(oldPath).c_str(),native(midPath).c_str(),0));
        QTRY_VERIFY_WITH_TIMEOUT(hasPair(oldPath,midPath)||!rescan.isEmpty()||(hasPath(removed,oldPath)&&hasPath(added,midPath)),5000);
        qInfo()<<"same-directory notifications: paired"<<renamed.count()<<"added"<<added.count()<<"removed"<<removed.count()<<"rescan"<<rescan.count();
        QVERIFY(QFileInfo::exists(midPath));QVERIFY(!QFileInfo::exists(oldPath));
        renamed.clear();added.clear();removed.clear();rescan.clear();
        QVERIFY(MoveFileExW(native(midPath).c_str(),native(newPath).c_str(),0));
        QTRY_VERIFY_WITH_TIMEOUT(hasPair(midPath,newPath)||!rescan.isEmpty()||(hasPath(removed,midPath)&&hasPath(added,newPath)),5000);
        qInfo()<<"cross-directory notifications: paired"<<renamed.count()<<"added"<<added.count()<<"removed"<<removed.count()<<"rescan"<<rescan.count();
        QVERIFY(QFileInfo::exists(newPath));QVERIFY(!QFileInfo::exists(midPath));
        QVERIFY(watcher.removeWatch(dir.path()));QVERIFY(!watcher.isWatched(dir.path()));
        QVERIFY(watcher.addWatch(dir.path()));watcher.stop();QVERIFY(!watcher.isWatched(dir.path()));
        QVERIFY(QFileInfo::exists(newPath));QVERIFY(!QFileInfo::exists(oldPath));
#else
        QSKIP("Windows kernel watcher integration test");
#endif
    }
};
QTEST_GUILESS_MAIN(tst_FileWatcher)
#include "tst_FileWatcher.moc"
