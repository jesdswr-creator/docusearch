#include <QtTest/QtTest>
#include <QTemporaryDir>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSignalSpy>
#include "../src/monitoring/FileWatcher.h"
#include "../src/core/FileUtils.h"
using namespace DocuSearch;

class tst_FileWatcher : public QObject {
    Q_OBJECT
private slots:
    void recursivePairedMoveAndStop() {
#ifdef Q_OS_WIN
        QTemporaryDir dir;QVERIFY(dir.isValid());
        const QString oldPath=dir.filePath("old.pdf"),newPath=dir.filePath("nested/new.pdf");
        QFile f(oldPath);QVERIFY(f.open(QIODevice::WriteOnly));QVERIFY(f.write("body")==4);f.close();
        FileWatcher watcher;
        QSignalSpy renamed(&watcher,&FileWatcher::fileRenamed);
        QSignalSpy added(&watcher,&FileWatcher::fileAdded);
        QSignalSpy rescan(&watcher,&FileWatcher::rescanRequested);
        QVERIFY(watcher.addWatch(dir.path()));
        QVERIFY(watcher.isWatched(dir.path()));
        QTest::qWait(300); // allow the initial kernel request to be armed
        QVERIFY(QDir().mkpath(dir.filePath("nested")));
        QTest::qWait(100);
        QVERIFY(QFile::rename(oldPath,newPath));
        QTRY_VERIFY_WITH_TIMEOUT(renamed.count()>0 || rescan.count()>0 || added.count()>0,5000);
        // Ordinary same-root moves must yield the exact pair, or an
        // explicit safe reconciliation signal if Windows splits records.
        QTRY_VERIFY_WITH_TIMEOUT(renamed.count()>0 || rescan.count()>0,5000);
        if(!renamed.isEmpty()) {
            QCOMPARE(QDir::cleanPath(QDir::fromNativeSeparators(renamed[0][0].toString())),QDir::cleanPath(oldPath));
            QCOMPARE(QDir::cleanPath(QDir::fromNativeSeparators(renamed[0][1].toString())),QDir::cleanPath(newPath));
        } else { QVERIFY(!rescan.isEmpty()); qInfo("Kernel notification split; explicit safe refresh fallback used"); }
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
