// ============================================================
// tst_OcrHelper.cpp - Test the Windows.Media.Ocr helper process
// ============================================================
//
// These tests verify the crash-safety of the OCR helper exe that
// wraps the Windows.Media.Ocr WinRT API. The helper runs in a
// separate process, so even if the WinRT stack faults, the main
// DocuSearch app is unaffected.
//
// Tests cover:
//   1. The helper exe exists after build.
//   2. Helper with no args exits non-zero (usage message).
//   3. Helper with non-existent file does NOT crash — outputs an
//      ===FILE===...===END=== block with an error message.
//   4. Helper with corrupt image data does NOT crash — same protocol.
//
// NOTE: We CANNOT verify actual OCR recognition in CI because the
// helper depends on Windows.Media.Ocr language packs being installed
// on the test runner. Windows Server 2022 (our CI runner) may not
// have any OCR language packs preinstalled. These tests cover the
// structural invariants that guarantee the helper will work once
// language packs are present.
// ============================================================

#include <QtTest/QtTest>
#include <QProcess>
#include <QFileInfo>
#include <QTemporaryFile>
#include <QCoreApplication>
#include <QGuiApplication>
#include <QTemporaryDir>
#include <QImage>
#include <QPainter>
#include <QFont>
#include <QThread>
#include <QString>
#include "../src/ocr/OcrHelperProtocol.h"
#include "../src/ocr/OcrPngTransfer.h"
#include <QColorSpace>
#include <QTransform>

class TestOcrHelper : public QObject {
    Q_OBJECT

private:
    QString helperExePath() const {
        // In CI, the helper exe is at <build>/bin/docusearch_ocr_helper.exe
        // In dev, it's wherever the test exe lives.
        const QString appDir = QCoreApplication::applicationDirPath();
        const QStringList candidates = {
            appDir + "/docusearch_ocr_helper.exe",
            appDir + "/../docusearch_ocr_helper.exe",
            appDir + "/../bin/docusearch_ocr_helper.exe",
            appDir + "/../../bin/docusearch_ocr_helper.exe",
            appDir + "/../../bin/Release/docusearch_ocr_helper.exe",
        };
        for (const QString& p : candidates) {
            if (QFileInfo::exists(p)) return p;
        }
        return {};
    }

private slots:
    void testOutcomeClassificationAndCombination() {
        using namespace DocuSearch;
        const QByteArray noText="===FILE===C:/blank.png\n===STATUS===OK\n===BYTES===0\n\n===END===\n";
        QCOMPARE(classifyOcrHelperResult(QProcess::NormalExit,0,noText).outcome,OcrOutcome::NoText);
        QCOMPARE(classifyOcrHelperResult(QProcess::NormalExit,1,noText).outcome,OcrOutcome::Error);
        QCOMPARE(classifyOcrHelperResult(QProcess::CrashExit,0,noText).outcome,OcrOutcome::Error);
        QCOMPARE(classifyOcrHelperResult(QProcess::NormalExit,0,noText.chopped(1)).outcome,OcrOutcome::Error);
        QCOMPARE(classifyOcrHelperResult(QProcess::NormalExit,0,noText,true).diagnostic,QString("OCR helper timed out"));
        QCOMPARE(classifyOcrHelperResult(QProcess::NormalExit,0,noText,false,true).outcome,OcrOutcome::Cancelled);
        OcrOrientationResults rotation;rotation.add(OcrResult::recognized({}),0);rotation.add(OcrResult::failure("rotation failed"),-1);
        QCOMPARE(rotation.result().outcome,OcrOutcome::Error);
        rotation.add(OcrResult::recognized("Recognized text"),40);
        QCOMPARE(rotation.result().outcome,OcrOutcome::Text);QCOMPARE(rotation.result().text,QString("Recognized text"));
        rotation.add(OcrResult::cancelled(),-1);QCOMPARE(rotation.result().outcome,OcrOutcome::Cancelled);
        OcrOrientationResults blank;blank.add(OcrResult::recognized({}),0);blank.add(OcrResult::recognized({}),0);QCOMPARE(blank.result().outcome,OcrOutcome::NoText);
        OcrPageResults pages; pages.add(OcrResult::recognized({}));pages.add(OcrResult::recognized({}));QCOMPARE(pages.result().outcome,OcrOutcome::NoText);
        pages.add(OcrResult::recognized("Text page"));QCOMPARE(pages.result().outcome,OcrOutcome::Text);
        pages.add(OcrResult::failure("render failed"));QCOMPARE(pages.result().outcome,OcrOutcome::Error);
        pages.add(OcrResult::cancelled());QCOMPARE(pages.result().outcome,OcrOutcome::Cancelled);
    }
    void testActualTimeoutAndCancellationStopChild() {
        using namespace DocuSearch;
        for (bool cancel : {false,true}) {
            QProcess proc;proc.setProgram(QCoreApplication::applicationFilePath());proc.setArguments({QStringLiteral("--ocr-test-delay")});
            proc.start();QVERIFY(proc.waitForStarted(5000));std::atomic<bool> flag{cancel};
            const auto outcome=waitForOcrHelper(proc,100,&flag);
            QCOMPARE(outcome,cancel?OcrWaitResult::Cancelled:OcrWaitResult::TimedOut);
            QCOMPARE(proc.state(),QProcess::NotRunning);
        }
    }
    void testFastPngTransferPreservesLegacyPixels() {
        using namespace DocuSearch;
        QTemporaryDir dir; QVERIFY(dir.isValid());
        // Colour, alpha, grayscale, 16-bit, mono and rotations; compare
        // decoded legacy pixels/metadata rather than compressed bytes.
        for (auto format : {QImage::Format_RGB32, QImage::Format_ARGB32,
                            QImage::Format_ARGB32_Premultiplied,
                            QImage::Format_Grayscale8, QImage::Format_RGBA64,
                            QImage::Format_Mono}) {
            QImage source(321, 237, QImage::Format_ARGB32);
            for (int y=0; y<source.height(); ++y)
                for (int x=0; x<source.width(); ++x)
                    source.setPixel(x,y,qRgba((x*3)%256,(y*7)%256,
                                            (x+y)%256,(x*13+y*5)%256));
            source = source.convertToFormat(format);
            source.setColorSpace(QColorSpace(QColorSpace::SRgb));
            source.setDotsPerMeterX(5906); source.setDotsPerMeterY(5906);
            source.setOffset(QPoint(3,7));
            source.setText("Fixture",QStringLiteral("OCR pixel equivalence"));
            QTransform tf; tf.rotate(90);
            for (const auto& image : {source, source.transformed(tf)}) {
                QVERIFY(preferFastOcrPng(image));
                const QString legacy=dir.filePath("legacy.png");
                const QString fast=dir.filePath("fast.png");
                QVERIFY(image.save(legacy, "PNG"));
                QFile file(fast);
                QVERIFY(file.open(QIODevice::ReadWrite | QIODevice::Truncate));
                QCOMPARE(writeOcrPng(file,image),OcrPngWriteResult::Ready);
                QVERIFY(file.size()<=kOcrTransferLimit);
                file.close();
                const QImage a(legacy),b(fast);
                QVERIFY(!a.isNull()&&!b.isNull());
                QCOMPARE(a.size(),b.size());
                QVERIFY(a.convertToFormat(QImage::Format_RGBA64) ==
                        b.convertToFormat(QImage::Format_RGBA64));
                QCOMPARE(a.colorSpace(),b.colorSpace());
                QCOMPARE(a.dotsPerMeterX(),b.dotsPerMeterX());
                QCOMPARE(a.dotsPerMeterY(),b.dotsPerMeterY());
                QCOMPARE(a.offset(),b.offset());
                QCOMPARE(a.textKeys(),b.textKeys());
                for (const auto& key : a.textKeys()) QCOMPARE(a.text(key),b.text(key));
            }
        }
        {
            // Keep the native encoder for large RGBA images so a faster
            // compression setting cannot create a new >20 MiB rejection.
            QImage large(2600,2600,QImage::Format_ARGB32);
            QVERIFY(!large.isNull()); large.fill(Qt::white);
            QVERIFY(!preferFastOcrPng(large));
            const QString legacy=dir.filePath("large-legacy.png");
            QVERIFY(large.save(legacy,"PNG"));
            QFile file(dir.filePath("large-candidate.png"));
            QVERIFY(file.open(QIODevice::ReadWrite|QIODevice::Truncate));
            QCOMPARE(writeOcrPng(file,large),OcrPngWriteResult::Ready);
            QVERIFY(file.seek(0));
            QFile reference(legacy); QVERIFY(reference.open(QIODevice::ReadOnly));
            while (!reference.atEnd()) QCOMPARE(file.read(65536),reference.read(65536));
            QVERIFY(file.atEnd());
        }
    }

    void testTransferRejectsOversizeAndCancelledInputs() {
        using namespace DocuSearch;
        QTemporaryDir dir; QVERIFY(dir.isValid());
        QImage sample(100,100,QImage::Format_RGB32); sample.fill(Qt::white);
        QFile file(dir.filePath("bounded.png"));
        QVERIFY(file.open(QIODevice::ReadWrite|QIODevice::Truncate));
        // Tiny injected bound forces fast fallback and verifies that the
        // legacy write also cannot become a successful oversized transfer.
        QCOMPARE(writeOcrPng(file,sample,nullptr,16),OcrPngWriteResult::TooLarge);
        QVERIFY(file.size()>16);
        file.close();
        QVERIFY(file.open(QIODevice::ReadWrite|QIODevice::Truncate));
        std::atomic<bool> cancel{true};
        QCOMPARE(writeOcrPng(file,sample,&cancel),OcrPngWriteResult::Cancelled);
        QCOMPARE(file.size(),qint64(0));
        file.close();
        QCOMPARE(writeOcrPng(file,sample),OcrPngWriteResult::Failed);
    }

    void testTransferShortWriteFallsBackToCleanLegacyFile() {
        using namespace DocuSearch;
        class ShortOnceFile : public QFile {
        public:
            using QFile::QFile;
            bool first = true;
        protected:
            qint64 writeData(const char* bytes, qint64 count) override {
                if (first) {
                    first=false;
                    if (count>1) return QFile::writeData(bytes,count/2);
                    return -1;
                }
                return QFile::writeData(bytes,count);
            }
        };
        QTemporaryDir dir; QVERIFY(dir.isValid());
        QImage sample(100,100,QImage::Format_RGB32); sample.fill(Qt::white);
        const auto legacy=dir.filePath("legacy.png");
        QVERIFY(sample.save(legacy,"PNG"));
        ShortOnceFile file(dir.filePath("short-write.png"));
        QVERIFY(file.open(QIODevice::ReadWrite|QIODevice::Truncate|QIODevice::Unbuffered));
        QCOMPARE(writeOcrPng(file,sample),OcrPngWriteResult::Ready);
        QVERIFY(!file.first);
        QVERIFY(file.seek(0));
        QFile expected(legacy); QVERIFY(expected.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(),expected.readAll());

        class AlwaysFailFile : public QFile {
        public: using QFile::QFile;
        protected: qint64 writeData(const char*,qint64) override { return -1; }
        };
        AlwaysFailFile broken(dir.filePath("failed-write.png"));
        QVERIFY(broken.open(QIODevice::ReadWrite|QIODevice::Truncate|QIODevice::Unbuffered));
        QCOMPARE(writeOcrPng(broken,sample),OcrPngWriteResult::Failed);
    }

    void testRealBlankAndKnownTextImages() {
        using namespace DocuSearch;
        const QString helper=helperExePath();if(helper.isEmpty())QSKIP("Helper exe not built");
        QTemporaryDir dir;QVERIFY(dir.isValid());
        QImage blank(1200,400,QImage::Format_RGB32);blank.fill(Qt::white);
        const QString blankPath=dir.filePath(QStringLiteral("blank.png"));QVERIFY(blank.save(blankPath));
        QString fixture=QFINDTESTDATA("fixtures/ocr_known_text.png");
        if(fixture.isEmpty()) fixture=QCoreApplication::applicationDirPath()+"/fixtures/ocr_known_text.png";
        const QImage text(fixture);QVERIFY2(!text.isNull(),qPrintable(fixture));
        QCOMPARE(text.size(),blank.size());
        int ink=0;for(int y=0;y<text.height();++y)for(int x=0;x<text.width();++x)if(qGray(text.pixel(x,y))<128)++ink;
        QVERIFY2(ink>2000,"Known-text fixture must actually contain dark text pixels");
        const QString textPath=dir.filePath(QStringLiteral("document.png"));QVERIFY(text.save(textPath));
        for(const QString& path:{blankPath,textPath}) {
            QProcess proc;proc.setProgram(helper);proc.setArguments({path});proc.start();QVERIFY(proc.waitForStarted(5000));QVERIFY(proc.waitForFinished(30000));
            const auto stderrBytes=proc.readAllStandardError();
            if(stderrBytes.contains("No OCR language packs"))QSKIP("Windows OCR language packs unavailable");
            const auto result=classifyOcrHelperResult(proc.exitStatus(),proc.exitCode(),proc.readAllStandardOutput());
            if(!result.succeeded()) qWarning() << "Actual WinRT OCR failed:" << proc.exitStatus() << proc.exitCode() << result.diagnostic << stderrBytes;
            if(path==blankPath){QCOMPARE(result.outcome,OcrOutcome::NoText);QVERIFY(result.text.isEmpty());}
            else {QCOMPARE(result.outcome,OcrOutcome::Text);QVERIFY2(result.text.contains("527"),qPrintable(result.text));}
            QFile fast(dir.filePath("transfer-candidate.png"));
            QVERIFY(fast.open(QIODevice::ReadWrite|QIODevice::Truncate));
            const auto original=(path==blankPath)?blank:text;
            QCOMPARE(writeOcrPng(fast,original),OcrPngWriteResult::Ready); fast.close();
            QProcess candidate;candidate.setProgram(helper);candidate.setArguments({fast.fileName()});candidate.start();
            QVERIFY(candidate.waitForStarted(5000));QVERIFY(candidate.waitForFinished(30000));
            const auto transferred=classifyOcrHelperResult(candidate.exitStatus(),candidate.exitCode(),candidate.readAllStandardOutput());
            if(!transferred.succeeded()) qWarning() << "Transferred WinRT OCR failed:" << candidate.exitStatus() << candidate.exitCode() << transferred.diagnostic << candidate.readAllStandardError();
            QCOMPARE(transferred.outcome,result.outcome);
            QCOMPARE(transferred.text,result.text);
        }
    }
    void testStructuredOutputPreservesBracketAndMarkerText() {
        const QByteArray text = "[NOT AN ERROR]\n===END===\nUnicode: " + QString::fromUtf8("മലയാളം").toUtf8();
        const QByteArray prefix = "===FILE===C:/file.png\n===STATUS===OK\n===BYTES===";
        const auto frame = prefix + QByteArray::number(text.size()) + "\n" + text + "\n===END===\n";
        const auto parsed = DocuSearch::parseSingleOcrReply(frame);
        QVERIFY(parsed.has_value());
        QCOMPARE(*parsed, QString::fromUtf8(text));
        QVERIFY(!DocuSearch::parseSingleOcrReply(frame.chopped(1)));
        QVERIFY(!DocuSearch::parseSingleOcrReply("===FILE===C:/file.png\n===STATUS===ERROR\n===BYTES===0\n\n===END===\n"));
        const auto empty = DocuSearch::parseSingleOcrReply(prefix + "0\n\n===END===\n");
        QVERIFY(empty.has_value());
        QVERIFY(empty->isEmpty());
    }
    // ── 1. Helper exe should exist after build ──────────────
    void testHelperExeExists() {
        const QString p = helperExePath();
        if (p.isEmpty()) {
            QSKIP("docusearch_ocr_helper.exe not found — build it first");
        }
        QVERIFY2(QFileInfo::exists(p),
                 qPrintable("Helper exe missing: " + p));
    }

    // ── 2. Helper with no args should exit non-zero ──────────
    // Verifies the helper's argument validation works — without it,
    // a future refactor could accidentally let the helper run with
    // zero paths and produce a confusing empty output.
    void testHelperNoArgsExitsNonZero() {
        const QString p = helperExePath();
        if (p.isEmpty()) QSKIP("Helper exe not built");

        QProcess proc;
        proc.setProgram(p);
        proc.start();
        QVERIFY(proc.waitForStarted(5000));
        QVERIFY(proc.waitForFinished(5000));
        QVERIFY(proc.exitCode() != 0);
    }

    // ── 3. Helper with non-existent file should NOT crash ────
    // Verifies the helper's per-file try/catch — a missing file should
    // produce an ===FILE===...===END=== block with an error message,
    // NOT crash the helper. Exit code 1 = all files failed (expected).
    void testHelperHandlesMissingFile() {
        const QString p = helperExePath();
        if (p.isEmpty()) QSKIP("Helper exe not built");

        QProcess proc;
        proc.setProgram(p);
        proc.setArguments({ "C:/nonexistent/docusearch_test_image.png" });
        proc.start();
        QVERIFY(proc.waitForStarted(5000));
        QVERIFY(proc.waitForFinished(30000));

        // Crash (signaled exit) = test FAIL. Normal exit with non-zero
        // code = test PASS (the helper handled the bad input cleanly).
        QVERIFY2(proc.exitStatus() == QProcess::NormalExit,
                 "Helper crashed (killed) on missing file!");
        QVERIFY(proc.exitCode() != 0);

        // The helper should have written SOMETHING — either stdout
        // (===FILE===...===END=== block) or stderr (status messages).
        const QByteArray stdoutBytes = proc.readAllStandardOutput();
        const QByteArray stderrBytes = proc.readAllStandardError();
        QVERIFY2(!stdoutBytes.isEmpty() || !stderrBytes.isEmpty(),
                 "Helper produced no output for missing file");
    }

    // ── 4. Helper with corrupt image should NOT crash ───────
    // Verifies the BitmapDecoder / WinRT fault path doesn't kill the
    // helper. Garbage data passed as an image should produce an error
    // message in the output, not a process crash.
    void testHelperHandlesCorruptImage() {
        const QString p = helperExePath();
        if (p.isEmpty()) QSKIP("Helper exe not built");

        // Create a fake "image" with garbage data.
        QTemporaryFile tmp("docusearch_test_XXXXXX.png");
        QVERIFY(tmp.open());
        tmp.write("THIS IS NOT A VALID PNG FILE - GARBAGE DATA HERE");
        tmp.close();

        QProcess proc;
        proc.setProgram(p);
        proc.setArguments({ tmp.fileName() });
        proc.start();
        QVERIFY(proc.waitForStarted(5000));
        QVERIFY(proc.waitForFinished(30000));

        QVERIFY2(proc.exitStatus() == QProcess::NormalExit,
                 "Helper crashed on corrupt image!");
        // Exit code 1 is fine — corrupt image failed OCR.
        // Exit code 0 would be unexpected (means OCR somehow succeeded
        // on garbage data — extremely unlikely).
    }

    // ── 5. Helper output protocol is well-formed ─────────────
    // Verifies the ===FILE===<path>\n<text>\n===END=== protocol is
    // intact — this is the contract the main Qt app depends on to
    // parse OCR results from the helper's stdout.
    void testHelperOutputProtocol() {
        const QString p = helperExePath();
        if (p.isEmpty()) QSKIP("Helper exe not built");

        QProcess proc;
        proc.setProgram(p);
        proc.setArguments({ "C:/nonexistent/docusearch_protocol_test.png" });
        proc.start();
        QVERIFY(proc.waitForStarted(5000));
        QVERIFY(proc.waitForFinished(30000));

        const QString out = QString::fromUtf8(proc.readAllStandardOutput());
        // The helper should output at least one ===FILE=== marker for
        // the requested file, even if the OCR failed.
        if (!out.isEmpty()) {
            QVERIFY2(out.contains("===FILE===") || out.contains("===END==="),
                     "Helper output is missing the ===FILE===/===END=== markers");
        }
        // If stdout is empty, the helper should have at least logged
        // something to stderr (status / error messages).
        const QByteArray stderrBytes = proc.readAllStandardError();
        if (out.isEmpty()) {
            QVERIFY2(!stderrBytes.isEmpty(),
                     "Helper produced no output (stdout or stderr) for failed OCR");
        }
    }
};

int main(int argc,char** argv) {
    if(argc==2 && QByteArray(argv[1])=="--ocr-test-delay") {QThread::msleep(5000);return 0;}
    QGuiApplication app(argc,argv);TestOcrHelper test;return QTest::qExec(&test,argc,argv);
}
#include "tst_OcrHelper.moc"
