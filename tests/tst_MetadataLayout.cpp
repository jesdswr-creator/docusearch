#include <QtTest>
#include <QApplication>
#include <QDir>
#include <QDateTime>
#include <QFile>
#include <QLabel>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QScrollBar>
#include <QTextDocument>
#include <QTextEdit>
#include <QTextCursor>
#include <QVBoxLayout>
#include "../src/ui/MetadataPane.h"
#include "../src/ui/TagsNotesPane.h"
using namespace DocuSearch;
class MetadataLayoutTest : public QObject {
    Q_OBJECT
private slots:
    void initTestCase();
    void widths_data();
    void widths();
};
void MetadataLayoutTest::initTestCase() {
    QFile file(QStringLiteral(DOCUSEARCH_METADATA_QSS));
    QVERIFY(file.open(QIODevice::ReadOnly | QIODevice::Text));
    QString sheet = QString::fromUtf8(file.readAll());
    // Production geometry and padding rules; tokens are colors only.
    sheet.replace(QRegularExpression("@[A-Za-z0-9_]+@"), "#344054");
    qApp->setStyleSheet(sheet);
}
void MetadataLayoutTest::widths_data() {
    QTest::addColumn<int>("railWidth");
    for (int width : {240, 300, 380, 500})
        QTest::newRow(qPrintable(QString::number(width))) << width;
}
void MetadataLayoutTest::widths() {
    QFETCH(int, railWidth);
    QWidget rail;
    auto* layout = new QVBoxLayout(&rail);
    layout->setContentsMargins(0, 0, 0, 0);
    auto* metadata = new MetadataPane(&rail);
    auto* tags = new TagsNotesPane(&rail);
    metadata->setFixedHeight(330);
    tags->setFixedHeight(280);
    layout->addWidget(metadata);
    layout->addWidget(tags);
    rail.resize(railWidth, 616);
    rail.show();
    QTest::qWait(30);
    FileRecord r;
    r.id = 1;
    r.filename = QString(150, QLatin1Char('M')) + ".pdf";
    r.path = "D:/VeryLongFolder/" + QString(120, QLatin1Char('W')) + "/" + r.filename;
    r.extension = "pdf";
    r.hash = QString(64, QLatin1Char('A'));
    r.size = 9000;
    r.createdDate=QDateTime::fromString("2026-12-01T10:20:00",Qt::ISODate);
    r.modifiedDate=QDateTime::fromString("2026-12-05T15:40:00",Qt::ISODate);
    r.indexingStatus="content_done";r.ocrStatus="not_needed";
    metadata->setRecord(r);
    tags->setFileId(1);
    const QString longTag(180, QLatin1Char('T'));
    const QStringList tagNames = { "official", "examination", "railway", "archive",
                                   "station-development", "reference", "work", longTag, "final" };
    tags->setTags(tagNames);
    tags->setNote("Notes stay reachable alongside wrapped tags.");
    QTest::qWait(40);
    auto* ms = metadata->findChild<QScrollArea*>("metadataScroll");
    auto* ts = tags->findChild<QScrollArea*>("tagsNotesScroll");
    QVERIFY(ms && ts);
    const auto values = metadata->findChildren<QTextEdit*>("metaValue");
    QCOMPARE(values.size(), 9);
    QTextEdit* path = nullptr;
    QTextEdit* hash = nullptr;
    const QMap<QString,QString> expected={
        {"File Name",r.filename},{"Path",r.path},{"Type","PDF Document"},{"Size","8.8 KB"},
        {"Created",r.createdDate.toString("dd MMM yyyy hh:mm AP")},
        {"Modified",r.modifiedDate.toString("dd MMM yyyy hh:mm AP")},
        {"Hash",r.hash},{"Index","Text"},{"Format","Text + Image"}};
    QMap<QString,QString> actual;
    for (auto* value : values) {
        auto* row=value->parentWidget();
        QCOMPARE(row->objectName(),QStringLiteral("metadataSection"));
        auto* label=row->findChild<QLabel*>("metaLabel",Qt::FindDirectChildrenOnly);
        auto* icon=row->findChild<QLabel*>("metaIconLabel",Qt::FindDirectChildrenOnly);
        QVERIFY(label&&icon);
        QVERIFY(icon->geometry().right()<label->geometry().left());
        QVERIFY(label->geometry().right()<value->geometry().left());
        QVERIFY(qAbs(label->geometry().top()-value->geometry().top())<=3);
        actual.insert(label->text(),value->toPlainText());
        if (value->toPlainText() == r.path) path = value;
        if (value->toPlainText() == r.hash) hash = value;
        QVERIFY(value->width() >= 100);
        QCOMPARE(value->horizontalScrollBar()->maximum(), 0);
        QVERIFY2(value->document()->size().height() <= value->viewport()->height() + 3,
                 qPrintable(QString("Wrapped value cut vertically: %1 doc %2 viewport %3")
                            .arg(value->toPlainText().left(20))
                            .arg(value->document()->size().height()).arg(value->viewport()->height())));
        QVERIFY(value->mapTo(ms->widget(), QPoint(value->width(), 0)).x() <= ms->widget()->width() + 1);
    }
    QCOMPARE(actual,expected);
    r.ocrStatus="no_text";metadata->setRecord(r);
    bool foundNoText=false;
    for(auto* value:values) if(value->toPlainText()=="OCR: no text") {foundNoText=true;QVERIFY(value->toolTip().contains("Filename search"));}
    QVERIFY(foundNoText);r.ocrStatus="not_needed";metadata->setRecord(r);QTest::qWait(20);

    QVERIFY(path && hash);
    r.size=64ll*1024*1024+1;
    metadata->setRecord(r);
    auto* caption=hash->parentWidget()->findChild<QLabel*>("metaLabel",Qt::FindDirectChildrenOnly);
    QCOMPARE(caption->text(),QStringLiteral("Hash prefix"));
    QVERIFY(caption->toolTip().contains("first 64 MiB"));
    QCOMPARE(hash->toPlainText(),r.hash);
    r.size=9000; metadata->setRecord(r);
    QTest::qWait(40);
    const auto shotDir=qEnvironmentVariable("DOCUSEARCH_METADATA_SCREENSHOT_DIR");
    if(!shotDir.isEmpty()) {
        QVERIFY(QDir().mkpath(shotDir));
        QVERIFY(rail.grab().save(QDir(shotDir).filePath(QString("metadata-inline-%1-long.png").arg(railWidth))));
    }
    path->selectAll();
    QCOMPARE(path->textCursor().selectedText(), r.path);
    QCOMPARE(hash->toPlainText(), r.hash);
    path->moveCursor(QTextCursor::Start);
    ms->ensureWidgetVisible(values.back(), 0, 0);
    QTest::qWait(10);
    QVERIFY(ms->verticalScrollBar()->value() > 0);
    QCOMPARE(ms->horizontalScrollBar()->maximum(), 0);
    const int longRange = ms->verticalScrollBar()->maximum();
    auto* container = tags->findChild<QWidget*>("tagPillContainer");
    QVERIFY(container);
    const auto pills = container->findChildren<QPushButton*>();
    QCOMPARE(pills.size(), tagNames.size());
    bool fullLongTag = false;
    for (auto* pill : pills) {
        QVERIFY(pill->geometry().right() < container->width());
        QVERIFY(pill->geometry().bottom() < container->height());
        if (pill->text() == longTag) {
            fullLongTag = true;
            QVERIFY(pill->toolTip().contains(longTag));
        }
        for (auto* other : pills)
            if (other != pill) QVERIFY(!pill->geometry().intersects(other->geometry()));
    }
    QVERIFY(fullLongTag);
    auto* addTag = tags->findChild<QPushButton*>("addTagBtn");
    auto* notes = tags->findChild<QTextEdit*>("notesContent");
    auto* modified = tags->findChild<QLabel*>("notesModified");
    QVERIFY(addTag && notes && modified);
    ts->ensureWidgetVisible(modified, 0, 0);
    QTest::qWait(10);
    QVERIFY(ts->verticalScrollBar()->value() > 0);
    QCOMPARE(ts->horizontalScrollBar()->maximum(), 0);
    r.filename = "short.pdf";
    r.path = "D:/short.pdf";
    r.hash.clear();
    metadata->setRecord(r);
    QTest::qWait(40);
    QVERIFY(ms->verticalScrollBar()->maximum() < longRange);
    QCOMPARE(path->toPlainText(), r.path);
}
QTEST_MAIN(MetadataLayoutTest)
#include "tst_MetadataLayout.moc"
