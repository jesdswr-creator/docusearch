// ============================================================
// tst_ExtractorFuzz.cpp - Fuzz the document extractors
// ============================================================
//
// Generates random / malformed files and verifies that the
// extractors DON'T CRASH. With the SEH translator installed
// (see src/core/SehTranslator.h), even access violations inside
// PDFium / zlib / minizip should be caught and reported as
// extraction failures rather than aborting the test process.
//
// This test is the regression guard for the "extract text crashes
// the app" bug — if PDFium ever regresses on a malformed PDF,
// this test will catch it.
// ============================================================

#include <QtTest/QtTest>
#include <QTemporaryFile>
#include <QTemporaryDir>
#include <QFile>
#include <fpdfview.h>
#include "../src/pdf/PdfiumDocument.h"
#include "../src/ocr/OcrWorkerPool.h"
#include "../src/core/BackgroundWorkload.h"
#include <QRandomGenerator>
#include <QByteArray>
#include <cstring>

#include "../src/core/SehTranslator.h"
#include "../src/documents/DocumentExtractorRegistry.h"

using namespace DocuSearch;

class TestExtractorFuzz : public QObject {
    Q_OBJECT

private:
    // Write random bytes to a temp file with the given extension.
    QString writeRandomFile(const QString& ext, int sizeBytes) {
        QTemporaryFile tmp(QString("docusearch_fuzz_XXXXXXX.%1").arg(ext));
        tmp.setAutoRemove(false);
        if (!tmp.open()) return {};
        QByteArray data(sizeBytes, 0);
        for (int i = 0; i < sizeBytes; ++i) {
            data[i] = static_cast<char>(QRandomGenerator::global()->bounded(256));
        }
        tmp.write(data);
        tmp.close();
        return tmp.fileName();
    }

    // Write specific byte patterns.
    QString writePatternFile(const QString& ext, char pattern, int sizeBytes) {
        QTemporaryFile tmp(QString("docusearch_fuzz_XXXXXXX.%1").arg(ext));
        tmp.setAutoRemove(false);
        if (!tmp.open()) return {};
        QByteArray data(sizeBytes, pattern);
        tmp.write(data);
        tmp.close();
        return tmp.fileName();
    }

private slots:
    void initTestCase() {
        // Install SEH translator so Poppler access violations are
        // caught as C++ exceptions instead of crashing the test.
        DocuSearch::installSehTranslator();
    }

    void testOcrWorkerGovernorPauseResetResume() {
        auto& governor = BackgroundWorkload::instance();
        struct Restore { ~Restore() {
            BackgroundWorkload::instance().withdraw(WorkLane::Ocr);
            BackgroundWorkload::instance().update(4096,0,0,false,30,80,true);
        }} restore;
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QImage blank(320,240,QImage::Format_ARGB32);
        blank.fill(Qt::white);
        const auto path = dir.filePath("blank.png");
        QVERIFY(blank.save(path));
        governor.update(4096,0,95,true,30,80,true);
        OcrWorkerPool pool(1);
        QSignalSpy completed(&pool, &OcrWorkerPool::taskCompleted);
        pool.enqueue({1,path,"png",{}});
        QTest::qWait(400);
        QCOMPARE(completed.size(),0);
        QCOMPARE(pool.queueSize(),1);
        pool.clearQueue();
        QCOMPARE(pool.queueSize(),0);
        governor.update(4096,0,0,false,30,80,true);
        pool.enqueue({2,path,"png",{}});
        QTRY_COMPARE_WITH_TIMEOUT(completed.size(),1,30000);
        QCOMPARE(completed.at(0).at(0).toLongLong(),qint64(2));
        const auto result=completed.at(0).at(1).value<OcrResult>();
        QVERIFY2(result.outcome==OcrOutcome::NoText,qPrintable(result.diagnostic));
        pool.shutdown();
    }

    void testRasterMatchesSdkOwnedBuffer() {
        // Deterministic, odd-width PDF with a coloured rectangle and
        // white background, no printer or platform fonts required.
        const QByteArray stream("0.2 0.4 0.8 rg 13 17 47 29 re f\n");
        QList<QByteArray> objects{
            "<< /Type /Catalog /Pages 2 0 R >>",
            "<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
            "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 101 73] /Contents 4 0 R >>",
            "<< /Length " + QByteArray::number(stream.size()) + " >>\nstream\n" + stream + "endstream"
        };
        QByteArray bytes("%PDF-1.4\n");
        QList<qsizetype> offsets{0};
        for (int i=0; i<objects.size(); ++i) {
            offsets.append(bytes.size());
            bytes += QByteArray::number(i+1) + " 0 obj\n" + objects[i] + "\nendobj\n";
        }
        const auto xref = bytes.size();
        bytes += "xref\n0 " + QByteArray::number(offsets.size()) + "\n0000000000 65535 f \n";
        for (int i=1; i<offsets.size(); ++i)
            bytes += QByteArray::number(offsets[i]).rightJustified(10, '0') + " 00000 n \n";
        bytes += "trailer\n<< /Root 1 0 R /Size " + QByteArray::number(offsets.size()) +
                 " >>\nstartxref\n" + QByteArray::number(xref) + "\n%%EOF\n";
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath(QStringLiteral("render-equivalence.pdf"));
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        QCOMPARE(f.write(bytes), static_cast<qint64>(bytes.size()));
        f.close();

        QImage retained;
        {
            PdfiumDocument d;
            QVERIFY2(d.loadFromFile(path), qPrintable(d.lastError()));
            QCOMPARE(d.pageCount(), 1);
            auto raw = FPDF_LoadMemDocument(bytes.constData(), static_cast<int>(bytes.size()), nullptr);
            QVERIFY(raw);
            auto page = FPDF_LoadPage(raw, 0);
            QVERIFY(page);
            for (int rot=0; rot<4; ++rot) {
                for (double dpi : {72.0, 150.0}) {
                    const int w = static_cast<int>((rot%2 ? 73 : 101)*dpi/72.0+0.5);
                    const int h = static_cast<int>((rot%2 ? 101 : 73)*dpi/72.0+0.5);
                    auto bmp = FPDFBitmap_CreateEx(w,h,FPDFBitmap_BGRA,nullptr,0);
                    QVERIFY(bmp);
                    FPDFBitmap_FillRect(bmp,0,0,w,h,0xFFFFFFFF);
                    FPDF_RenderPageBitmap(bmp,page,0,0,w,h,rot,FPDF_ANNOT);
                    QImage reference(static_cast<const uchar*>(FPDFBitmap_GetBuffer(bmp)),
                                     w,h,FPDFBitmap_GetStride(bmp),QImage::Format_ARGB32);
                    const auto copied = reference.copy();
                    FPDFBitmap_Destroy(bmp);
                    const auto actual = d.renderPage(0,dpi,rot);
                    QVERIFY(!actual.isNull());
                    QVERIFY(actual == copied);
                    retained = actual;
                    QVERIFY(!d.renderPage(0,dpi,rot).isNull());
                    QVERIFY(retained == copied);
                }
            }
            FPDF_ClosePage(page);
            FPDF_CloseDocument(raw);
            QVERIFY(d.renderPage(0,100000.0).isNull());
            QVERIFY(d.renderPage(1,72.0).isNull());
        }
        // The returned QImage owns its bytes after the document closes.
        QVERIFY(!retained.isNull());
        QCOMPARE(retained.pixelColor(0,0), QColor(Qt::white));
    }

    // ── 1. Random garbage PDFs of various sizes ─────────────
    void testRandomPdfSizes_data() {
        QTest::addColumn<int>("sizeBytes");
        QTest::newRow("10B")     << 10;
        QTest::newRow("100B")    << 100;
        QTest::newRow("1KB")     << 1024;
        QTest::newRow("10KB")    << 10 * 1024;
        QTest::newRow("100KB")   << 100 * 1024;
    }

    void testRandomPdfSizes() {
        QFETCH(int, sizeBytes);

        const QString path = writeRandomFile("pdf", sizeBytes);
        QVERIFY(!path.isEmpty());

        try {
            // Should NOT crash — extractor should return an error result.
            auto result = DocumentExtractorRegistry::instance().extractByExtension(path, "pdf");
            QVERIFY(true);  // survived
        } catch (const std::exception& e) {
            // Acceptable — extraction threw a catchable C++ exception.
            QVERIFY(strlen(e.what()) > 0);
        } catch (...) {
            // Acceptable — any catchable exception is fine.
        }

        QFile::remove(path);
    }

    // ── 2. Random garbage DOCX / XLSX / PPTX ────────────────
    // These use zlib/minizip — corrupted ZIPs may cause SEH.
    void testRandomOfficeFormats() {
        const QStringList exts = {"docx", "xlsx", "pptx"};
        for (const QString& ext : exts) {
            for (int i = 0; i < 5; ++i) {
                const QString path = writeRandomFile(ext, 5000 + i * 1000);
                QVERIFY(!path.isEmpty());

                try {
                    auto result = DocumentExtractorRegistry::instance().extractByExtension(path, ext);
                    QVERIFY(true);
                } catch (...) {
                    // Acceptable.
                }

                QFile::remove(path);
            }
        }
    }

    // ── 3. Byte-pattern fuzzing (all zeros, all 0xFF, etc.) ─
    void testBytePatterns() {
        struct Pattern { const char* name; char byte; };
        const Pattern patterns[] = {
            {"all-zero", 0x00},
            {"all-FF",   static_cast<char>(0xFF)},
            {"all-AA",   static_cast<char>(0xAA)},
            {"all-55",   0x55},
        };

        for (const auto& p : patterns) {
            for (const QString& ext : {"pdf", "docx", "xlsx"}) {
                const QString path = writePatternFile(ext, p.byte, 10000);
                QVERIFY(!path.isEmpty());

                try {
                    auto result = DocumentExtractorRegistry::instance().extractByExtension(path, ext);
                    QVERIFY(true);
                } catch (...) {
                    // Acceptable.
                }

                QFile::remove(path);
            }
        }
    }

    // ── 4. Truncated files ──────────────────────────────────
    void testTruncatedFiles() {
        // A PDF that starts valid but is truncated mid-stream.
        const QByteArray validStart = "%PDF-1.4\n1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n";

        for (int truncLen = 5; truncLen < validStart.size(); truncLen += 20) {
            QTemporaryFile tmp("docusearch_fuzz_XXXXXXX.pdf");
            tmp.setAutoRemove(false);
            QVERIFY(tmp.open());
            tmp.write(validStart.left(truncLen));
            tmp.close();

            try {
                auto result = DocumentExtractorRegistry::instance().extractByExtension(tmp.fileName(), "pdf");
                QVERIFY(true);
            } catch (...) {
                // Acceptable.
            }

            QFile::remove(tmp.fileName());
        }
    }

    // ── 5. Repeated extraction (memory leak check) ──────────
    void testRepeatedExtraction() {
        const QString path = writeRandomFile("pdf", 5000);
        QVERIFY(!path.isEmpty());

        for (int i = 0; i < 20; ++i) {
            try {
                auto result = DocumentExtractorRegistry::instance().extractByExtension(path, "pdf");
            } catch (...) {
                // Continue — even if one fails.
            }
        }

        QFile::remove(path);
        QVERIFY(true);  // survived 20 iterations
    }
};

QTEST_GUILESS_MAIN(TestExtractorFuzz)
#include "tst_ExtractorFuzz.moc"
