#include <QtTest/QtTest>
#include <QListWidget>
#include <QLabel>
#include <QTextEdit>
#include "../src/ui/PreviewPane.h"
#include "../src/ui/ResultsPane.h"

using namespace DocuSearch;

class tst_DuplicateSelectionClear : public QObject {
    Q_OBJECT
private slots:
    void extractedTextClearWithRetiredPageToolbar() {
        PreviewPane preview;
        // These public operations must be safe even before any file is
        // selected, and after normal selection and preview resets.
        for (int i=0; i<4; ++i) {
            preview.clear();
            preview.setFilePath(QStringLiteral("synthetic.pdf"));
            preview.setExtractedText(QStringLiteral("Test document %1").arg(i));
            preview.setPageInfo(2, 4);
            preview.setFilePath({});
            preview.clear();
            QCOMPARE(preview.findChild<QLabel*>("viewerTitle")->text(),
                     QStringLiteral("No file selected"));
            auto* content = preview.findChild<QTextEdit*>("extractedContent");
            QVERIFY(content);
            QVERIFY(content->toPlainText().isEmpty());
        }
    }
    void realResultsPaneEmptySelectionClearsPreview() {
        ResultsPane results;
        PreviewPane preview;
        int cleared = 0;
        // Exercise the same real ResultsPane empty selection signal
        // and PreviewPane::clear call used by MainWindow::onFileSelected(0).
        connect(&results, &ResultsPane::fileSelected, &preview,
                [&](qint64 id, const QString& path) {
            if (id == 0 || path.isEmpty()) {
                ++cleared;
                preview.clear();
            } else {
                preview.setFilePath(path);
                preview.setExtractedText(QStringLiteral("Old text"));
            }
        });
        SearchHit hit;
        hit.fileId = 42;
        hit.path = QStringLiteral("synthetic.pdf");
        hit.filename = QStringLiteral("synthetic.pdf");
        hit.extension = QStringLiteral("pdf");
        for (int i=0; i<5; ++i) {
            results.setResults({hit});
            auto* list = results.findChild<QListWidget*>("resultsList");
            QVERIFY(list);
            list->setCurrentRow(0);
            QCOMPARE(results.selectedFileId(),qint64(42));
            const int before = cleared;
            // Exact duplicate action's first result-pane operation.
            results.setResults({});
            QCOMPARE(cleared,before+1);
            QCOMPARE(results.selectedFileId(),qint64(0));
            QCOMPARE(list->count(),0);
            auto* text = preview.findChild<QTextEdit*>("extractedContent");
            QVERIFY(text);
            QVERIFY(text->toPlainText().isEmpty());
        }
    }
};
QTEST_MAIN(tst_DuplicateSelectionClear)
#include "tst_DuplicateSelectionClear.moc"
