#include <QtTest/QtTest>
#include <QSignalSpy>
#include <QPushButton>
#include "../src/ui/DuplicateProgressDialog.h"

using namespace DocuSearch;

class tst_DuplicateProgressDialog : public QObject {
    Q_OBJECT
private slots:
    void modalProgressDoesNotDeliverWorkerCompletionReentrantly() {
        QWidget parent;
        DuplicateProgressDialog dlg(&parent,0);
        dlg.show();
        bool completed = false;
        QTimer::singleShot(0,&dlg,[&]{
            completed = true;
            dlg.finish();
        });
        dlg.updateCounts(1,2);
        // A modal QProgressDialog::setValue could deliver the queued
        // completion here. An ordinary QProgressBar must not.
        QVERIFY(!completed);
        QTRY_VERIFY(completed);
        QVERIFY(!dlg.isVisible());
        dlg.updateCounts(2,2); // harmless late poll
        QVERIFY(!dlg.isVisible());
    }
    void delayedShowCancellationAndFinish() {
        QWidget parent;
        DuplicateProgressDialog instant(&parent,20);
        QSignalSpy cancelled(&instant,&QDialog::rejected);
        instant.finish(); // complete before the delayed-show timer
        QTest::qWait(40);
        QVERIFY(!instant.isVisible());
        QCOMPARE(cancelled.size(),0);
        DuplicateProgressDialog normal(&parent,0);
        QSignalSpy cancel2(&normal,&QDialog::rejected);
        QTRY_VERIFY(normal.isVisible());
        auto* box=normal.findChild<QDialogButtonBox*>();
        QVERIFY(box);
        QTest::mouseClick(box->button(QDialogButtonBox::Cancel),Qt::LeftButton);
        QCOMPARE(cancel2.size(),1);
        QVERIFY(!normal.isVisible());
        normal.reject();
        normal.finish();
        QCOMPARE(cancel2.size(),1);
    }
};
QTEST_MAIN(tst_DuplicateProgressDialog)
#include "tst_DuplicateProgressDialog.moc"
