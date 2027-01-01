#include <QSet>
// ============================================================
// tst_Wiring.cpp — WIRING tests for the pipeline controllers
// ============================================================
//
// Answers the review that motivated v1.7.21:
//   "UI and async pipelines are untested — the exact place two
//    serious bugs once hid (OCR pool declared but never
//    constructed; extraction never wired). Logic tests can't
//    catch wiring bugs."
//
// These are NOT logic tests. They construct the REAL controllers
// headless (QtCore only, a temp sqlite database per test) and
// assert the WIRING contract:
//   • everything the controller declares is eagerly CONSTRUCTED
//     (verifyWiring) — the "declared but never constructed" class;
//   • an unwired worker is DETECTED, never silently idle;
//   • driving the real pipeline produces the real DB writes and
//     the real signal sequence (QSignalSpy) — the "never wired"
//     class;
//   • regressions for two REAL bugs this suite's design is built
//     around:
//       - the v1.7.20 busy-wait re-entrancy bug (a file extracted
//         again by a re-entering tick — each file must be
//         extracted EXACTLY ONCE);
//       - the v1.7.20 stale-capture bug (the watcher continuation
//         captured session 1's state, so every later session's
//         results were dropped and the tick re-extracted todo[0]
//         forever with no DB writes).
//
// No QtWidgets, no ONNX, no OCR engine: the embedding backfill runs
// against a FakeEmbeddingService through IEmbeddingService, and
// extraction runs against an injected deterministic worker function.
// ============================================================

#include "../src/core/ExtractionController.h"
#include "../src/core/Constants.h"
#include "../src/embeddings/EmbeddingController.h"
#include "../src/embeddings/IEmbeddingService.h"
#include "../src/database/Database.h"
#include "../src/database/IndexReset.h"
#include "../src/core/BackgroundWorkload.h"
#include "../src/database/Schema.h"
#include "../src/database/FileRepository.h"

#include <QtTest/QtTest>
#include "../src/search/SearchEngine.h"
#include <algorithm>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSet>
#include <QSharedPointer>
#include <QThreadPool>
#include <sqlite3.h>

#include <functional>
#include <memory>
#include <mutex>
#include <vector>

using namespace DocuSearch;

// Shorthands: the status strings live in inner NAMESPACES, so these
// are namespace aliases (a 'using X = namespace-name' type alias is
// ill-formed - CI-verified).
namespace IS = DocuSearch::Constants::IndexingStatus;
namespace OS = DocuSearch::Constants::OcrStatus;

// 'needs_ocr' is a raw SQL literal everywhere in the pipeline (the
// extractors write it directly); it has no Constants entry.
static const char* kNeedsOcr = "needs_ocr";

// ============================================================
// Fakes
// ============================================================

// Extraction worker: deterministic, thread-safe, optionally slow
// (slower than the test tick interval — that is the point).
struct FakeWorker {
    std::mutex mtx;
    QStringList calls;                 // every invocation, in order
    int sleepMs = 0;                   // simulated extraction time
    bool succeed = true;

    ExtractionResult operator()(const QString& path, const QString& ext) {
        Q_UNUSED(ext);
        {
            std::lock_guard<std::mutex> g(mtx);
            calls.append(path);
        }
        if (sleepMs > 0) QTest::qSleep(sleepMs);
        ExtractionResult r;
        if (succeed) {
            r.text    = QString("text of %1").arg(QFileInfo(path).fileName());
            r.source  = QStringLiteral("test");
        } else {
            r.needsOcr = true;         // scanned page: no text, wants OCR
        }
        return r;
    }
    QStringList snapshot() {
        std::lock_guard<std::mutex> g(mtx);
        return calls;
    }
    void reset() {
        std::lock_guard<std::mutex> g(mtx);
        calls.clear();
    }
};

// Embedding service: records batches, optionally "stores" embeddings
// the way BgeService would (so the drain chain can actually finish).
class FakeEmbeddingService : public IEmbeddingService {
public:
    bool ready = true;
    bool storeOnBatch = true;          // false = every file fails to embed
    struct Batch { QVector<int> fileIds; QStringList texts; };
    QList<Batch> batches;
    Database* db = nullptr;

    bool isReady() const override { return ready; }
    void embedDocumentsBatch(const QVector<int>& fileIds,
                             const QStringList& texts) override {
        Q_UNUSED(texts);
        batches.append({fileIds, texts});
        if (storeOnBatch && db) {
            sqlite3* raw = db->raw();
            for (int i=0; i<fileIds.size(); ++i) {
                const int fid=fileIds.at(i);
                const float v[384] = {1.0f};
                sqlite3_stmt* st = nullptr;
                sqlite3_prepare_v2(raw,
                    "INSERT OR REPLACE INTO BgeEmbeddings "
                    "(file_id, embedding, updated_at, algo_version) "
                    "VALUES (?1, ?2, ?3, 1);",
                    -1, &st, nullptr);
                if (st) {
                    sqlite3_bind_int64(st, 1, fid);
                    sqlite3_bind_blob(st, 2, v, sizeof(v), SQLITE_TRANSIENT);
                    sqlite3_bind_int64(st, 3, QDateTime::currentSecsSinceEpoch());
                    sqlite3_step(st);
                    sqlite3_finalize(st);
                }
                // Real BgeService also creates chunks in its first batch
                // for texts over 1000 chars; model that contract in the fake.
                if (i<texts.size() && texts.at(i).size()>1000) {
                    sqlite3_stmt* chunk=nullptr;
                    if (sqlite3_prepare_v2(raw,
                            "INSERT OR REPLACE INTO EmbeddingChunks "
                            "(file_id,chunk_index,start_offset,end_offset,embedding,status,algo_version) "
                            "VALUES (?1,0,0,1000,?2,'ready',1);",
                            -1,&chunk,nullptr)==SQLITE_OK) {
                        sqlite3_bind_int64(chunk,1,fid);
                        sqlite3_bind_blob(chunk,2,v,sizeof(v),SQLITE_TRANSIENT);
                        sqlite3_step(chunk);
                        sqlite3_finalize(chunk);
                    }
                }
            }
        }
    }
};

// ============================================================
// Test fixture — a FRESH database per test (init/cleanup)
// ============================================================

class TestWiring : public QObject {
    Q_OBJECT

    QTemporaryDir dir_;
    int dbCounter_ = 0;
    std::unique_ptr<Database>       db_;
    std::unique_ptr<FileRepository> repo_;

    bool waitForSpy(QSignalSpy& spy, int n, int timeoutMs = 15000) {
        const qint64 deadline = QDateTime::currentMSecsSinceEpoch() + timeoutMs;
        while (spy.count() < n && QDateTime::currentMSecsSinceEpoch() < deadline)
            QTest::qWait(10);
        return spy.count() >= n;
    }

    qint64 seedFile(const QString& name, const QString& ext,
                    const QString& status, const QString& ocrStatus,
                    qint64 size = 128) {
        const QString path = dir_.filePath(name);
        QFile f(path);
        if (f.open(QIODevice::WriteOnly)) {
            f.write(QByteArray(int(size), 'x'));
        }
        FileRecord r;
        r.path            = QDir::toNativeSeparators(path);
        r.filename        = name;
        r.extension       = ext;
        r.size            = size;
        r.createdDate     = QDateTime::currentDateTime();
        r.modifiedDate    = QDateTime::currentDateTime();
        r.indexingStatus  = status;
        r.ocrStatus       = ocrStatus;
        repo_->upsertFile(r);
        FileRecord out;
        if (!repo_->getByPath(r.path, out)) return 0;
        return out.id;
    }

    qint64 fileRowStatus(qint64 fileId, QString* statusOut) {
        sqlite3* raw = db_->raw();
        sqlite3_stmt* s = nullptr;
        qint64 rows = 0;
        if (sqlite3_prepare_v2(raw,
                "SELECT indexing_status FROM Files WHERE id=?1;",
                -1, &s, nullptr) == SQLITE_OK) {
            sqlite3_bind_int64(s, 1, fileId);
            if (sqlite3_step(s) == SQLITE_ROW) {
                ++rows;
                if (statusOut) {
                    const unsigned char* t = sqlite3_column_text(s, 0);
                    *statusOut = t ? QString::fromUtf8(reinterpret_cast<const char*>(t)) : QString();
                }
            }
            sqlite3_finalize(s);
        }
        return rows;
    }

    bool documentTextEquals(qint64 fileId, const QString& expected) {
        sqlite3* raw = db_->raw();
        sqlite3_stmt* s = nullptr;
        bool ok = false;
        if (sqlite3_prepare_v2(raw,
                "SELECT extracted_text FROM DocumentText WHERE file_id=?1;",
                -1, &s, nullptr) == SQLITE_OK) {
            sqlite3_bind_int64(s, 1, fileId);
            if (sqlite3_step(s) == SQLITE_ROW) {
                const unsigned char* t = sqlite3_column_text(s, 0);
                ok = t && expected == QString::fromUtf8(reinterpret_cast<const char*>(t));
            }
            sqlite3_finalize(s);
        }
        return ok;
    }

    int documentTextRows(qint64 fileId) {
        sqlite3* raw = db_->raw();
        sqlite3_stmt* s = nullptr;
        int rows = 0;
        if (sqlite3_prepare_v2(raw,
                "SELECT COUNT(*) FROM DocumentText WHERE file_id=?1;",
                -1, &s, nullptr) == SQLITE_OK) {
            sqlite3_bind_int64(s, 1, fileId);
            if (sqlite3_step(s) == SQLITE_ROW)
                rows = sqlite3_column_int(s, 0);
            sqlite3_finalize(s);
        }
        return rows;
    }

    void seedDocumentText(qint64 fileId, const QString& text) {
        sqlite3_exec(db_->raw(),
            QString("INSERT OR REPLACE INTO DocumentText "
                    "(file_id, extracted_text, text_source, char_count, updated_at) "
                    "VALUES (%1, '%2', 'native', %3, 100);")
                .arg(fileId).arg(text).arg(text.size()).toUtf8().constData(),
            nullptr, nullptr, nullptr);
    }

    // Builds the todo list for the given file ids (path/extension come
    // from the repository rows). Q_ASSERT (not QVERIFY): this is a
    // non-void helper, so the test macros cannot return from it.
    QList<ExtractionController::ExtractionTodo> todosFor(
            std::initializer_list<qint64> ids) {
        QList<ExtractionController::ExtractionTodo> todo;
        for (qint64 id : ids) {
            FileRecord rec;
            if (!repo_->getById(id, rec)) qFatal("Missing seeded file in wiring fixture");
            todo.append({id, rec.path, rec.extension});
        }
        return todo;
    }

private slots:
    void initTestCase() {
        QVERIFY(dir_.isValid());
    }

    // FRESH database before EVERY test — no cross-test coupling in
    // what the backfill/scan queries select.
    void init() {
        db_ = std::make_unique<Database>();
        QString err;
        const QString path = dir_.filePath(QString("wiring%1.db").arg(++dbCounter_));
        QVERIFY2(db_->open(path, &err), qPrintable(err));
        Schema::initialize(*db_);
        repo_ = std::make_unique<FileRepository>(*db_);
    }

    void cleanup() {
        repo_.reset();
        db_.reset();
    }

    // --------------------------------------------------------
    // 1. CONSTRUCTION CONTRACT — "declared but never constructed"
    // --------------------------------------------------------
    void wiringContractEagerConstruction() {
        ExtractionController ex;
        ex.setDatabase(db_.get());
        ex.setWorkerFn([](const QString&, const QString&) {
            ExtractionResult r; return r;
        });
        QVERIFY(ex.verifyWiring());
        QVERIFY(ex.extractionPool() != nullptr);
        QCOMPARE(ex.extractionPool()->maxThreadCount(), 1);
        // 16 MB stacks — Poppler recursion guard
        QCOMPARE(int(ex.extractionPool()->stackSize()), 16 * 1024 * 1024);
        QVERIFY(!ex.isRunning());

        EmbeddingController em;
        em.setDatabase(db_.get());
        QVERIFY(em.verifyWiring());
        QVERIFY(em.embeddingPool() != nullptr);
        QCOMPARE(em.embeddingPool()->maxThreadCount(), 1);
    }

    // An unwired worker must be DETECTED (verifyWiring false) and the
    // pipeline must fail loudly — never spin silently forever.
    void unwiredWorkerIsDetected() {
        ExtractionController ex;             // NO setWorkerFn call
        ex.setDatabase(db_.get());
        ex.setTickIntervalMs(20);
        QVERIFY(!ex.verifyWiring());         // the audit catches it

        const qint64 id = seedFile("unwired.pdf", "pdf",
                                   IS::kMetadataOnly,
                                   OS::kNotNeeded);
        QVERIFY(id > 0);

        QSignalSpy finishedSpy(&ex, &ExtractionController::sessionFinished);
        ex.startFromDatabase();
        QVERIFY(waitForSpy(finishedSpy, 1));
        QCOMPARE(finishedSpy.at(0).at(0).toInt(), 0);   // done == 0
        QCOMPARE(finishedSpy.at(0).at(1).toInt(), 1);   // failed == 1
        QString st;
        QCOMPARE(fileRowStatus(id, &st), (qint64)1);
        QCOMPARE(st, QString(IS::kFailed));      // marked failed, not lost
    }

    // --------------------------------------------------------
    // 2. GATHER SQL — the pure selection split
    // --------------------------------------------------------
    void gatherTodoItemsSplitsTextAndOcrWork() {
        const qint64 txtPdf = seedFile("doc1.pdf", "pdf",
                                       IS::kMetadataOnly, OS::kNotNeeded);
        const qint64 ocrPdf = seedFile("scan1.pdf", "pdf",
                                       kNeedsOcr,   OS::kPending);
        const qint64 img    = seedFile("pic1.png", "png",
                                       IS::kMetadataOnly, OS::kPending);
        const qint64 txt    = seedFile("note.txt", "txt",
                                       IS::kMetadataOnly, OS::kNotNeeded);
        const qint64 done   = seedFile("done.pdf", "pdf",
                                       IS::kContentDone, OS::kNotNeeded);

        const auto lists = ExtractionController::gatherTodoItems(db_->raw());

        QVector<qint64> textIds, ocrIds;
        for (const auto& t : lists.text) textIds.append(t.fileId);
        for (const auto& t : lists.ocr)  ocrIds.append(t.fileId);

        QVERIFY(textIds.contains(txtPdf));   // metadata pdf -> text pipeline
        QVERIFY(ocrIds.contains(ocrPdf));    // needs_ocr pdf -> OCR pool
        QVERIFY(ocrIds.contains(img));       // pending image -> OCR pool
        QVERIFY(!textIds.contains(txt));     // txt retired...
        QVERIFY(!ocrIds.contains(txt));
        QString st;
        fileRowStatus(txt, &st);
        QCOMPARE(st, QString(IS::kSkipped));   // ...to 'skipped'
        QVERIFY(!textIds.contains(ocrPdf));
        QVERIFY(!textIds.contains(done));
        QVERIFY(!ocrIds.contains(done));
        QVERIFY(!textIds.contains(img));
    }

    // --------------------------------------------------------
    // 3. SESSION: once-only extraction (re-entrancy regression)
    // --------------------------------------------------------
    void sessionExtractsEachFileExactlyOnce() {
        const qint64 f1 = seedFile("a1.pdf", "pdf", IS::kMetadataOnly, OS::kNotNeeded);
        const qint64 f2 = seedFile("a2.pdf", "pdf", IS::kMetadataOnly, OS::kNotNeeded);
        const qint64 f3 = seedFile("a3.pdf", "pdf", IS::kMetadataOnly, OS::kNotNeeded);

        auto worker = QSharedPointer<FakeWorker>::create();
        worker->sleepMs = 80;             // SLOWER than the 20 ms tick

        ExtractionController ex;
        ex.setDatabase(db_.get());
        const auto w = worker;
        ex.setWorkerFn([w](const QString& p, const QString& e) { return (*w)(p, e); });
        ex.setTickIntervalMs(20);

        QSignalSpy runningSpy(&ex, &ExtractionController::extractingChanged);
        QSignalSpy finishedSpy(&ex, &ExtractionController::sessionFinished);
        QSignalSpy statsSpy(&ex, &ExtractionController::statsDirty);

        ex.startSession(todosFor({f1, f2, f3}), {});
        QVERIFY(ex.isRunning());

        QVERIFY(waitForSpy(finishedSpy, 1));
        QCOMPARE(finishedSpy.at(0).at(0).toInt(), 3);     // done
        QCOMPARE(finishedSpy.at(0).at(1).toInt(), 0);     // failed
        QCOMPARE(finishedSpy.at(0).at(3).toBool(), true); // completedAll
        QVERIFY(!ex.isRunning());

        // THE CONTRACT: every file extracted EXACTLY once.
        const QStringList calls = worker->snapshot();
        QCOMPARE(calls.size(), 3);
        QSet<QString> unique;
        for (const QString& c : calls) unique.insert(c);
        QCOMPARE(unique.size(), 3);

        // DB accounting actually happened (the "never wired" class).
        QVERIFY(documentTextEquals(f1, "text of a1.pdf"));
        QVERIFY(documentTextEquals(f2, "text of a2.pdf"));
        QVERIFY(documentTextEquals(f3, "text of a3.pdf"));
        QString st;
        fileRowStatus(f1, &st);
        QCOMPARE(st, QString(IS::kContentDone));
        QVERIFY(statsSpy.count() >= 3);

        // Signal sequence: on at start, off at end.
        QVERIFY(runningSpy.count() >= 2);
        QCOMPARE(runningSpy.at(0).at(0).toBool(), true);
        QCOMPARE(runningSpy.at(runningSpy.count() - 1).at(0).toBool(), false);
    }

    // --------------------------------------------------------
    // 4. SECOND SESSION (the v1.7.20 stale-capture regression).
    //    The old continuation captured session 1's state — every
    //    later session's results were dropped and the tick spun on
    //    todo[0] forever. This test FAILS on that code.
    // --------------------------------------------------------
    void secondSessionIsFullyAccounted() {
        const qint64 f1 = seedFile("b1.pdf", "pdf", IS::kMetadataOnly, OS::kNotNeeded);
        const qint64 f2 = seedFile("b2.pdf", "pdf", IS::kMetadataOnly, OS::kNotNeeded);
        const qint64 f3 = seedFile("b3.pdf", "pdf", IS::kMetadataOnly, OS::kNotNeeded);

        auto worker = QSharedPointer<FakeWorker>::create();

        ExtractionController ex;
        ex.setDatabase(db_.get());
        const auto w = worker;
        ex.setWorkerFn([w](const QString& p, const QString& e) { return (*w)(p, e); });
        ex.setTickIntervalMs(20);

        QSignalSpy finishedSpy(&ex, &ExtractionController::sessionFinished);

        // Session A: one file, must complete.
        ex.startSession(todosFor({f1}), {});
        QVERIFY(waitForSpy(finishedSpy, 1));
        QCOMPARE(finishedSpy.at(0).at(0).toInt(), 1);
        QVERIFY(documentTextEquals(f1, "text of b1.pdf"));

        // Session B: two NEW files — results MUST be accounted.
        finishedSpy.clear();
        worker->reset();
        ex.startSession(todosFor({f2, f3}), {});
        QVERIFY(waitForSpy(finishedSpy, 1));
        QCOMPARE(finishedSpy.at(0).at(0).toInt(), 2);      // done == 2
        QVERIFY(!ex.isRunning());
        const QStringList calls = worker->snapshot();
        QCOMPARE(calls.size(), 2);                          // exactly once each
        QVERIFY(documentTextEquals(f2, "text of b2.pdf"));  // DB writes happened
        QVERIFY(documentTextEquals(f3, "text of b3.pdf"));
    }

    // --------------------------------------------------------
    // 5. CANCEL: session-gen drops the in-flight result
    // --------------------------------------------------------
    void cancelMidSessionDropsLateResults() {
        const qint64 f1 = seedFile("c1.pdf", "pdf", IS::kMetadataOnly, OS::kNotNeeded);
        const qint64 f2 = seedFile("c2.pdf", "pdf", IS::kMetadataOnly, OS::kNotNeeded);

        auto worker = QSharedPointer<FakeWorker>::create();
        worker->sleepMs = 250;

        ExtractionController ex;
        ex.setDatabase(db_.get());
        const auto w = worker;
        ex.setWorkerFn([w](const QString& p, const QString& e) { return (*w)(p, e); });
        ex.setTickIntervalMs(20);

        QSignalSpy finishedSpy(&ex, &ExtractionController::sessionFinished);
        QSignalSpy runningSpy(&ex, &ExtractionController::extractingChanged);

        ex.startSession(todosFor({f1, f2}), {});

        // Wait for file 1 to complete, then cancel while file 2 runs.
        QTRY_VERIFY(documentTextEquals(f1, "text of c1.pdf"));
        QTRY_VERIFY(worker->snapshot().size() >= 2);
        QVERIFY(ex.isRunning());
        ex.cancelSession();

        QVERIFY(waitForSpy(finishedSpy, 1));
        QCOMPARE(finishedSpy.at(0).at(3).toBool(), false);  // not completedAll
        QCOMPARE(runningSpy.at(runningSpy.count() - 1).at(0).toBool(), false);

        // The in-flight file 2 lands AFTER the cancel: its result must
        // write NOTHING (session generation bumped before flags dropped).
        QTest::qWait(600);   // let the pool thread finish + continuation fire
        QString st;
        fileRowStatus(f2, &st);
        QVERIFY(st != QString(IS::kContentDone));
        QCOMPARE(documentTextRows(f2), 0);
    }

    // --------------------------------------------------------
    // 6. DB RESET: late OCR results must not write
    // --------------------------------------------------------
    void extractionGovernorPausesAndResumesWithoutDroppingFile() {
        auto& governor = DocuSearch::BackgroundWorkload::instance();
        struct Restore { ~Restore() {
            DocuSearch::BackgroundWorkload::instance().withdraw(DocuSearch::WorkLane::Extract);
            DocuSearch::BackgroundWorkload::instance().update(4096,0,0,false,30,80,true);
        }} restore;
        governor.update(4096,0,95,true,30,80,true);
        const qint64 id = seedFile("governor.pdf", "pdf", IS::kMetadataOnly, OS::kNotNeeded);
        auto worker = QSharedPointer<FakeWorker>::create();
        ExtractionController ex;
        ex.setDatabase(db_.get());
        ex.setWorkerFn([worker](const QString& path, const QString& ext) { return (*worker)(path, ext); });
        ex.setTickIntervalMs(20);
        QSignalSpy finished(&ex, &ExtractionController::sessionFinished);
        ex.startSession(todosFor({id}), {});
        QTest::qWait(200);
        QVERIFY(worker->snapshot().isEmpty());
        QCOMPARE(documentTextRows(id), 0);
        governor.update(4096,0,0,false,30,80,true);
        QVERIFY(waitForSpy(finished, 1));
        QCOMPARE(worker->snapshot().size(), 1);
        QVERIFY(documentTextEquals(id, "text of governor.pdf"));
    }

    void indexResetDrainsNativeAndDropsLateCompletions() {
        const qint64 old = seedFile("reset-old.pdf", "pdf", IS::kMetadataOnly, OS::kNotNeeded);
        auto worker = QSharedPointer<FakeWorker>::create();
        worker->sleepMs = 150;
        ExtractionController ex;
        ex.setDatabase(db_.get());
        ex.setWorkerFn([worker](const QString& path, const QString& ext) { return (*worker)(path, ext); });
        ex.setTickIntervalMs(20);
        ex.startSession(todosFor({old}), {});
        QTRY_VERIFY(!worker->snapshot().isEmpty());
        QVERIFY(ex.extractionPool()->waitForDone(2500));
        ex.setDbResetting(true);
        std::string error;
        QVERIFY2(DocuSearch::clearSearchIndex(db_->raw(), error), error.c_str());
        ex.invalidateForIndexReset();
        QVERIFY(!ex.isRunning());
        ex.setDbResetting(false);
        QTest::qWait(100);
        QCOMPARE(documentTextRows(old), 0);
        const qint64 next = seedFile("reset-new.pdf", "pdf", IS::kMetadataOnly, OS::kNotNeeded);
        QVERIFY(next > old);
        QSignalSpy completed(&ex, &ExtractionController::sessionFinished);
        ex.startSession(todosFor({next}), {});
        QVERIFY(waitForSpy(completed, 1));
        QVERIFY(documentTextEquals(next, "text of reset-new.pdf"));
    }

    void dbResetDropsLateOcrResults() {
        const qint64 f1 = seedFile("d1.png", "png", kNeedsOcr, OS::kPending);

        ExtractionController ex;
        ex.setDatabase(db_.get());
        ex.setWorkerFn([](const QString&, const QString&) {
            ExtractionResult r; return r;
        });
        ex.setDbResetting(true);
        ex.noteOcrResult(f1, OcrResult::recognized("should not be written"));
        QCOMPARE(documentTextRows(f1), 0);
    }

    // --------------------------------------------------------
    // 7. OCR session accounting ends the session + re-arms
    // --------------------------------------------------------
    void ocrNoTextIsCompletedFilenameSearchableNotEmbeddedOrRetried() {
        const auto blank=seedFile("blank-photo.png","png",IS::kMetadataOnly,OS::kPending);
        const auto genuine=seedFile("text-image.png","png",IS::kMetadataOnly,OS::kPending);
        const auto err=seedFile("corrupt-image.png","png",IS::kMetadataOnly,OS::kPending);
        const auto cancelled=seedFile("cancel-image.png","png",IS::kMetadataOnly,OS::kPending);
        ExtractionController ex;ex.setDatabase(db_.get());ex.setFileRepository(repo_.get());
        QVERIFY(ex.noteOcrResult(blank,OcrResult::recognized("  \n"),false));
        QVERIFY(ex.noteOcrResult(genuine,OcrResult::recognized("recognized phrase 527"),false));
        QVERIFY(ex.noteOcrResult(err,OcrResult::failure("Cannot read image"),false));
        QVERIFY(!ex.noteOcrResult(cancelled,OcrResult::cancelled(),false));
        FileRecord r;QVERIFY(repo_->getById(blank,r));QCOMPARE(r.indexingStatus,QString("content_done"));QCOMPARE(r.ocrStatus,QString("no_text"));
        QVERIFY(documentTextEquals(blank,QString()));QCOMPARE(documentTextRows(err),0);QCOMPARE(documentTextRows(cancelled),0);
        QVERIFY(repo_->getById(err,r));QCOMPARE(r.ocrStatus,QString("failed"));
        QVERIFY(repo_->getById(cancelled,r));QCOMPARE(r.ocrStatus,QString("pending"));
        SearchEngine search(*db_,*repo_); const auto hits=search.search("blank-photo",50);
        QVERIFY(std::any_of(hits.begin(),hits.end(),[&](const SearchHit& hit){return hit.fileId==blank;}));
        const auto pending=ExtractionController::gatherTodoItems(db_->raw());
        QVERIFY(std::none_of(pending.ocr.begin(),pending.ocr.end(),[&](const auto& x){return x.fileId==blank||x.fileId==err;}));
        const auto counts=repo_->countOcrOutcomes();QVERIFY(counts.valid);QCOMPARE(counts.noText,qint64(1));QCOMPARE(counts.text,qint64(1));QCOMPARE(counts.errors,qint64(1));
        qint64 extracted=-1, embedded=-1;QVERIFY(repo_->countExtractedAndEmbedded(extracted,embedded));QCOMPARE(extracted,qint64(1));QCOMPARE(embedded,qint64(0));
    }
    void ocrNoTextPreservesNativeAndQueuedCancellationCannotOverwrite() {
        const auto id=seedFile("native-mixed.pdf","pdf",kNeedsOcr,OS::kPending);
        QVERIFY(repo_->updateContent(id,"Existing native text","native",kNeedsOcr,"pending"));
        ExtractionController ex;ex.setDatabase(db_.get());ex.setFileRepository(repo_.get());
        QVERIFY(ex.noteOcrResult(id,OcrResult::recognized({}),false));QVERIFY(documentTextEquals(id,"Existing native text"));
        FileRecord r;QVERIFY(repo_->getById(id,r));QCOMPARE(r.ocrStatus,QString("no_text"));
        auto stale=OcrResult::recognized("stale OCR text");stale.cancellation=std::make_shared<std::atomic<bool>>(true);
        QVERIFY(!ex.noteOcrResult(id,stale,false));QVERIFY(documentTextEquals(id,"Existing native text"));
        QVERIFY(ex.noteOcrResult(id,OcrResult::failure("OCR helper timed out"),false));QVERIFY(documentTextEquals(id,"Existing native text"));
        QVERIFY(repo_->getById(id,r));QCOMPARE(r.ocrStatus,QString("failed"));
    }
    void ocrTransactionFailureNeverAdvertisesNoTextSuccess() {
        const auto id=seedFile("transaction-test.png","png",IS::kMetadataOnly,OS::kPending);
        QVERIFY(db_->exec("CREATE TRIGGER refuse_ocr BEFORE INSERT ON IndexingLog BEGIN SELECT RAISE(ABORT,'test write failure'); END;"));
        ExtractionController ex;ex.setDatabase(db_.get());ex.setFileRepository(repo_.get());
        QVERIFY(!ex.noteOcrResult(id,OcrResult::recognized({}),false));
        QCOMPARE(documentTextRows(id),0);FileRecord r;QVERIFY(repo_->getById(id,r));QCOMPARE(r.ocrStatus,QString("pending"));
    }

    void nativeResultFailureRetainsCommittedTextAndRetries() {
        const auto id=seedFile("retry-native.pdf","pdf",IS::kMetadataOnly,OS::kNotNeeded);
        QVERIFY(repo_->updateContent(id,"old body","native",IS::kMetadataOnly,OS::kNotNeeded));
        QVERIFY(db_->exec("CREATE TRIGGER reject_native BEFORE UPDATE ON DocumentText BEGIN SELECT RAISE(ABORT,'test'); END;"));
        ExtractionController ex;ex.setDatabase(db_.get());ex.setTickIntervalMs(20);
        ex.setWorkerFn([](const QString&,const QString&){ExtractionResult r;r.text="new body";return r;});
        QSignalSpy done(&ex,&ExtractionController::sessionFinished),rearm(&ex,&ExtractionController::autoRearmRequested);
        ex.startSession(todosFor({id}),{});QVERIFY(waitForSpy(done,1));QCOMPARE(done[0][0].toInt(),0);QCOMPARE(done[0][1].toInt(),1);
        QVERIFY(documentTextEquals(id,"old body"));FileRecord record;QVERIFY(repo_->getById(id,record));QCOMPARE(record.indexingStatus,QString(IS::kMetadataOnly));
        QVERIFY(!rearm.isEmpty());QCOMPARE(rearm[0][0].toInt(),30000);
        QVERIFY(db_->exec("DROP TRIGGER reject_native"));ex.startSession(todosFor({id}),{});QVERIFY(waitForSpy(done,2));QCOMPARE(done[1][0].toInt(),1);QVERIFY(documentTextEquals(id,"new body"));
    }

    void flaggedPdfRequeuesOnceAndPreservesPartialText() {
        const auto scan=seedFile("blank-scan.pdf","pdf",IS::kMetadataOnly,OS::kNotNeeded);
        const auto mixed=seedFile("mixed-scan.pdf","pdf",IS::kMetadataOnly,OS::kNotNeeded);
        ExtractionController ex;
        ex.setDatabase(db_.get());
        ex.setFileRepository(repo_.get());
        ex.setTickIntervalMs(20);
        ex.setWorkerFn([](const QString& path,const QString&) {
            ExtractionResult r;
            r.text=path.contains("blank-scan") ? QStringLiteral("\n \t") : QStringLiteral("native title");
            r.source=QStringLiteral("native");
            r.needsOcr=true;
            return r;
        });
        QSignalSpy finished(&ex,&ExtractionController::sessionFinished);
        QSignalSpy rearm(&ex,&ExtractionController::autoRearmRequested);
        ex.startSession(todosFor({scan,mixed}),{});
        QVERIFY(waitForSpy(finished,1));
        QVERIFY(!ex.isRunning());
        QCOMPARE(finished.at(0).at(0).toInt(),2);
        QCOMPARE(finished.at(0).at(1).toInt(),0);
        QVERIFY(documentTextEquals(scan,QString()));
        QVERIFY(documentTextEquals(mixed,"native title"));
        QVERIFY(rearm.count()>=1);
        const auto todo=ExtractionController::gatherTodoItems(db_->raw());
        QCOMPARE(todo.ocr.size(),2);
        QCOMPARE(todo.text.size(),0);
        QList<qint64> queued;
        ex.setOcrHooks([&](const QList<ExtractionController::ExtractionTodo>& tasks) {
            for (const auto& task:tasks) queued.append(task.fileId);
            return int(tasks.size());
        }, []{}, []{return 0;});
        ex.startFromDatabase();
        QCOMPARE(queued.size(),2);
        QVERIFY(queued.contains(scan));
        QVERIFY(queued.contains(mixed));
        QVERIFY(ex.ocrWorkOutstanding());
        ex.noteOcrResult(scan, OcrResult::recognized("scanned body"));
        QVERIFY(ex.isRunning());
        ex.noteOcrResult(mixed, OcrResult::recognized("scanned appendix"));
        QVERIFY(!ex.isRunning());
        QVERIFY(documentTextEquals(scan,"scanned body"));
        QVERIFY(documentTextEquals(mixed,"native title\n\nscanned appendix"));
        QCOMPARE(ExtractionController::gatherTodoItems(db_->raw()).ocr.size(),0);
        FileRecord record;
        QVERIFY(repo_->getById(scan,record));
        QCOMPARE(record.ocrStatus,QString(OS::kDone));
    }

    void watcherClearsStaleWhitespaceAndRequestsOcr() {
        const auto id=seedFile("watched-scan.pdf","pdf",IS::kContentDone,OS::kNotNeeded);
        seedDocumentText(id,"old text");
        FileRecord record;
        QVERIFY(repo_->getById(id,record));
        ExtractionController ex;
        ex.setDatabase(db_.get());
        ex.setFileRepository(repo_.get());
        ex.setWorkerFn([](const QString&,const QString&) {
            ExtractionResult r; r.text=QStringLiteral("\n"); r.needsOcr=true; return r;
        });
        QSignalSpy rearm(&ex,&ExtractionController::autoRearmRequested);
        QVERIFY(ex.extractAndIndexFile(record.path));
        QVERIFY(documentTextEquals(id,QString()));
        QVERIFY(repo_->getById(id,record));
        QCOMPARE(record.indexingStatus,QString(kNeedsOcr));
        QCOMPARE(record.ocrStatus,QString(OS::kPending));
        QCOMPARE(ExtractionController::gatherTodoItems(db_->raw()).ocr.size(),1);
        QCOMPARE(rearm.count(),1);
    }

    void whitespaceAndPendingOcrAreNotEmbedded() {
        const auto blank=seedFile("blank.pdf","pdf",IS::kContentDone,OS::kNotNeeded);
        const auto pending=seedFile("pending.pdf","pdf",kNeedsOcr,OS::kPending);
        const auto valid=seedFile("valid.pdf","pdf",IS::kContentDone,OS::kNotNeeded);
        seedDocumentText(blank,QStringLiteral("\n \t"));
        seedDocumentText(pending,"partial text awaiting OCR");
        seedDocumentText(valid,"valid text");
        FakeEmbeddingService fake;
        fake.db=db_.get();
        EmbeddingController em;
        em.setDatabase(db_.get());
        em.attachService(&fake);
        QCOMPARE(em.countMissingEmbeddings(),qint64(1));
        em.ensureBackfill();
        QCOMPARE(fake.batches.size(),1);
        QCOMPARE(fake.batches.at(0).fileIds,QVector<int>{int(valid)});
        QCOMPARE(em.countMissingEmbeddings(),qint64(0));
    }

    void largeOcrBacklogYieldsAtBoundedBatchBoundary() {
        for(int i=0;i<31;++i) QVERIFY(seedFile(QString("bounded-%1.png").arg(i),"png",kNeedsOcr,OS::kPending)>0);
        ExtractionController ex;ex.setDatabase(db_.get());ex.setFirstRunMode(true);ex.setFirstRunSessionCap(25);
        ex.setTickIntervalMs(20);QList<qint64> queued;QSet<qint64> seen;
        ex.setOcrHooks([&](const QList<ExtractionController::ExtractionTodo>& tasks){
            queued.clear();for(const auto& t:tasks)queued.append(t.fileId);return int(tasks.size());
        },[]{},[]{return 0;});
        QSignalSpy rearm(&ex,&ExtractionController::autoRearmRequested);
        ex.startFromDatabase();QCOMPARE(queued.size(),25);
        for(auto id:queued){QVERIFY(!seen.contains(id));seen.insert(id);QVERIFY(ex.noteOcrResult(id,OcrResult::recognized("body")));}
        QVERIFY(!ex.isRunning());QVERIFY(rearm.count()>0); // safe refresh boundary, six untouched remain
        ex.startFromDatabase();QCOMPARE(queued.size(),6);
        for(auto id:queued){QVERIFY(!seen.contains(id));seen.insert(id);QVERIFY(ex.noteOcrResult(id,OcrResult::recognized("body")));}
        QVERIFY(!ex.isRunning());QCOMPARE(seen.size(),31);
        QCOMPARE(ExtractionController::gatherTodoItems(db_->raw()).ocr.size(),0);
    }

    void ocrOnlySessionCanCancelAfterNativeTimerStops() {
        const auto id=seedFile("cancel-ocr-only.png","png",kNeedsOcr,OS::kPending);
        ExtractionController ex;ex.setDatabase(db_.get());ex.setWorkerFn([](const QString&,const QString&){return ExtractionResult{};});
        ex.setTickIntervalMs(20);bool cleared=false;
        ex.setOcrHooks({},[&]{cleared=true;},[](){return 0;});
        ex.startSession({},{});ex.noteOcrQueued(1);
        QTest::qWait(100);QVERIFY(ex.isRunning());QVERIFY(ex.ocrWorkOutstanding());
        ex.cancelSession();QVERIFY(cleared);QVERIFY(!ex.isRunning());QVERIFY(!ex.ocrWorkOutstanding());
        auto old=OcrResult::recognized("Late OCR text");old.cancellation=std::make_shared<std::atomic<bool>>(true);
        QVERIFY(!ex.noteOcrResult(id,old));QCOMPARE(documentTextRows(id),0);
    }

    void ocrAccountingEndsSession() {
        const qint64 f1 = seedFile("e1.png", "png", kNeedsOcr, OS::kPending);
        const qint64 f2 = seedFile("e2.png", "png", kNeedsOcr, OS::kPending);

        ExtractionController ex;
        ex.setDatabase(db_.get());
        ex.setWorkerFn([](const QString&, const QString&) {
            ExtractionResult r; return r;
        });
        ex.setTickIntervalMs(20);

        QSignalSpy runningSpy(&ex, &ExtractionController::extractingChanged);
        QSignalSpy rearmSpy(&ex, &ExtractionController::autoRearmRequested);
        QSignalSpy progressSpy(&ex, &ExtractionController::progressUpdated);

        ex.startSession({}, {});      // OCR-only session (text todo empty)
        ex.noteOcrQueued(2);
        QVERIFY(ex.ocrWorkOutstanding());

        ex.noteOcrResult(f1, OcrResult::recognized("ocr text one"));
        QVERIFY(ex.isRunning());      // still one result outstanding
        ex.noteOcrResult(f2, OcrResult::recognized("ocr text two"));
        QVERIFY(!ex.ocrWorkOutstanding());
        QVERIFY(!ex.isRunning());     // session ended with the last result

        QVERIFY(documentTextEquals(f1, "ocr text one"));
        QVERIFY(documentTextEquals(f2, "ocr text two"));
        QVERIFY(progressSpy.count() >= 2);
        QVERIFY(rearmSpy.count() >= 1);                        // auto re-arm wake
        QCOMPARE(rearmSpy.at(0).at(0).toInt(), 1500);
        QCOMPARE(runningSpy.at(runningSpy.count() - 1).at(0).toBool(), false);
    }

    // --------------------------------------------------------
    // 8. BACKFILL: drain, chain, complete (via the interface seam)
    // --------------------------------------------------------
    void historicalOrphansDoNotRunBackfillOrExtraction() {
        const auto live=seedFile("live.pdf","pdf",IS::kContentDone,OS::kNotNeeded);
        const auto pending=seedFile("pending.pdf","pdf",IS::kMetadataOnly,OS::kPending);
        const auto fossil=seedFile("historic.pdf","pdf",IS::kContentDone,OS::kNotNeeded);
        seedDocumentText(live,"current readable text");
        seedDocumentText(fossil,"historical text to preserve");
        FakeEmbeddingService fake; fake.db=db_.get();
        fake.embedDocumentsBatch({int(fossil)},{"historical text"});
        fake.batches.clear();
        QVERIFY(db_->exec(QString("UPDATE DocumentText SET updated_at=9999999999 WHERE file_id=%1").arg(fossil)));
        QVERIFY(db_->exec("PRAGMA foreign_keys=OFF"));
        QVERIFY(db_->exec(QString("DELETE FROM Files WHERE id=%1").arg(fossil)));
        QVERIFY(db_->exec("PRAGMA foreign_keys=ON"));
        EmbeddingController em; em.setDatabase(db_.get()); em.attachService(&fake);
        QCOMPARE(em.countMissingEmbeddings(),qint64(1));
        em.ensureBackfill();
        QCOMPARE(fake.batches.size(),1);
        QCOMPARE(fake.batches[0].fileIds,QVector<int>{int(live)});
        QCOMPARE(em.countMissingEmbeddings(),qint64(0));
        const auto todo=ExtractionController::gatherTodoItems(db_->raw());
        QCOMPARE(todo.text.size(),1); QCOMPARE(todo.text[0].fileId,pending);
        sqlite3_stmt* st=nullptr;
        QCOMPARE(sqlite3_prepare_v2(db_->raw(),"SELECT COUNT(*) FROM BgeEmbeddings WHERE file_id=?1",-1,&st,nullptr),SQLITE_OK);
        sqlite3_bind_int64(st,1,fossil); QCOMPARE(sqlite3_step(st),SQLITE_ROW);
        QCOMPARE(sqlite3_column_int(st,0),1); sqlite3_finalize(st);
        QVERIFY(documentTextEquals(fossil,"historical text to preserve"));
    }

    void backfillDrainsBacklog() {
        const qint64 f1 = seedFile("g1.pdf", "pdf", IS::kContentDone, OS::kNotNeeded);
        const qint64 f2 = seedFile("g2.pdf", "pdf", IS::kContentDone, OS::kNotNeeded);
        const qint64 f3 = seedFile("g3.pdf", "pdf", IS::kContentDone, OS::kNotNeeded);
        for (qint64 id : {f1, f2, f3}) seedDocumentText(id, "body text");

        FakeEmbeddingService fake;
        fake.db = db_.get();

        EmbeddingController em;
        em.setDatabase(db_.get());
        em.attachService(&fake);
        QVERIFY(em.verifyWiring());

        QSignalSpy chipSpy(&em, &EmbeddingController::chipChanged);
        QCOMPARE(em.countMissingEmbeddings(), (qint64)3);
        em.ensureBackfill();

        QCOMPARE(fake.batches.size(), 1);
        QCOMPARE(fake.batches.at(0).fileIds.size(), 3);
        QCOMPARE(em.countMissingEmbeddings(), (qint64)0);

        // The service reports the batch done — the drain is complete.
        em.noteEmbeddingFinished(3, 0);
        QCOMPARE(em.countMissingEmbeddings(), (qint64)0);
        QCOMPARE(em.isBackfillRunning(), false);
        QVERIFY(chipSpy.count() >= 1);
        QCOMPARE(chipSpy.at(chipSpy.count() - 1).at(0).toString(), QString("OFF"));
    }

    // --------------------------------------------------------
    // 8b. BACKFILL: the batch text budget (v1.7.26 low-RAM fix).
    // Six ~3 MB documents: normal mode loads all of them in ONE batch
    // (18 MB < 24 MB budget); pressure mode stops early at the 8 MB
    // budget and the rest ride the next chained batch — no starvation,
    // the drain still completes. (Fresh database per test — the fake
    // stores embeddings, so the two modes must not share state.)
    // --------------------------------------------------------
    void backfillNormalBatchUnderBudgetLoadsAll() {
        for (int i = 0; i < 6; ++i) {
            const qint64 id = seedFile(
                QString("big%1.pdf").arg(i), "pdf",
                IS::kContentDone, OS::kNotNeeded);
            seedDocumentText(id, QString(3 * 1024 * 1024, QChar('a')));
        }

        FakeEmbeddingService fake;
        fake.db = db_.get();

        EmbeddingController em;
        em.setDatabase(db_.get());
        em.attachService(&fake);
        QVERIFY(em.verifyWiring());

        em.ensureBackfill();
        QCOMPARE(fake.batches.size(), 1);
        QCOMPARE(fake.batches.at(0).fileIds.size(), 6);
        qint64 batchBytes = 0;
        for (const QString& t : fake.batches.at(0).texts)
            batchBytes += t.toUtf8().size();
        QVERIFY(batchBytes <= EmbeddingController::kBatchTextBytesNormal);
    }

    void backfillPressureBudgetBoundsBatchAndDrains() {
        for (int i = 0; i < 6; ++i) {
            const qint64 id = seedFile(
                QString("prs%1.pdf").arg(i), "pdf",
                IS::kContentDone, OS::kNotNeeded);
            seedDocumentText(id, QString(3 * 1024 * 1024, QChar('a')));
        }

        FakeEmbeddingService fake;   // stores embeddings per batch
        fake.db = db_.get();

        EmbeddingController em;
        em.setDatabase(db_.get());
        em.attachService(&fake);
        em.setPressureMode(true);

        em.ensureBackfill();
        QCOMPARE(fake.batches.size(), 1);
        const int firstBatch = fake.batches.at(0).fileIds.size();
        QVERIFY2(firstBatch > 0 && firstBatch < 6,
                 "pressure budget must bound the batch below all six");
        qint64 batchBytes = 0;
        for (const QString& t : fake.batches.at(0).texts)
            batchBytes += t.toUtf8().size();
        // The budget is checked AFTER adding a file, so the batch may
        // overshoot by at most one document (3 MB ASCII = 3 MB UTF-8).
        QVERIFY2(batchBytes <=
                     EmbeddingController::kBatchTextBytesPressure
                     + 3 * 1024 * 1024,
                 "batch must stay within budget + one document");
        QCOMPARE(em.isBackfillRunning(), true);

        // The fake stores embeddings for the batch, so the remaining
        // documents arrive with the next chained batch (250 ms pressure
        // delay) and the drain completes — throttled, never stalled.
        int delivered=0;
        for (int guard=0;guard<12 && em.isBackfillRunning();++guard) {
            QTRY_VERIFY_WITH_TIMEOUT(fake.batches.size()>delivered,2000);
            em.noteEmbeddingFinished(fake.batches.at(delivered).fileIds.size(),0);
            ++delivered;
            if (em.countMissingEmbeddings()>0 || em.countMissingChunkDocs()>0)
                QTRY_VERIFY_WITH_TIMEOUT(fake.batches.size()>delivered,2000);
            else break;
        }
        QVERIFY(fake.batches.size() >= 2);
        QCOMPARE(em.countMissingEmbeddings(), (qint64)0);
        QCOMPARE(em.countMissingChunkDocs(), (qint64)0);
        QCOMPARE(em.isBackfillRunning(), false);
    }

    // --------------------------------------------------------
    // 9. BACKFILL: the all-fail deadlock guard stops the chain
    // --------------------------------------------------------
    void backfillDeadlockGuardStopsAfterTwoAllFailBatches() {
        const qint64 f1 = seedFile("h1.pdf", "pdf", IS::kContentDone, OS::kNotNeeded);
        seedDocumentText(f1, "doomed text");

        FakeEmbeddingService fake;
        fake.db = db_.get();
        fake.storeOnBatch = false;     // every "embedding" fails to store

        EmbeddingController em;
        em.setDatabase(db_.get());
        em.attachService(&fake);

        QSignalSpy statusSpy(&em, &EmbeddingController::statusMessage);
        em.ensureBackfill();
        QCOMPARE(fake.batches.size(), 1);
        em.noteEmbeddingFinished(0, 1);        // batch 1: all failed
        QTest::qWait(120);                     // chain singleShot (25 ms)
        QCOMPARE(fake.batches.size(), 2);      // batch 2 re-queued (retry once)
        em.noteEmbeddingFinished(0, 1);        // batch 2: all failed again
        QTest::qWait(120);                     // chain must NOT re-queue
        QCOMPARE(fake.batches.size(), 2);      // paused — no batch 3
        bool paused = false;
        for (int i = 0; i < statusSpy.count(); ++i)
            if (statusSpy.at(i).at(0).toString().contains("paused"))
                paused = true;
        QVERIFY(paused);
    }

    // --------------------------------------------------------
    // 10. REBUILD: purge chain wipes rows, then re-embeds
    // --------------------------------------------------------
    void rebuildHandoverReachesBackfill() {
        const qint64 f1 = seedFile("q1.pdf", "pdf", IS::kContentDone, OS::kNotNeeded);
        seedDocumentText(f1, "rebuildable body");
        {
            const float v[2] = {0.5f, 0.5f};
            sqlite3* raw = db_->raw();
            sqlite3_stmt* st = nullptr;
            sqlite3_prepare_v2(raw,
                "INSERT INTO BgeEmbeddings (file_id, embedding, updated_at, algo_version) "
                "VALUES (?1, ?2, 1, 0);",
                -1, &st, nullptr);
            sqlite3_bind_int64(st, 1, f1);
            sqlite3_bind_blob(st, 2, v, sizeof(v), SQLITE_TRANSIENT);
            sqlite3_step(st);
            sqlite3_finalize(st);
        }

        FakeEmbeddingService fake;
        fake.db = db_.get();

        EmbeddingController em;
        em.setDatabase(db_.get());
        em.attachService(&fake);

        QSignalSpy blockedSpy(&em, &EmbeddingController::rebuildBlocked);
        em.startRebuild();
        QCOMPARE(blockedSpy.count(), 0);

        // Purge chain (25 ms ticks) empties the tables, then hands over
        // to the backfill — the fake's first batch is the proof.
        const qint64 deadline = QDateTime::currentMSecsSinceEpoch() + 15000;
        while (fake.batches.isEmpty() &&
               QDateTime::currentMSecsSinceEpoch() < deadline)
            QTest::qWait(10);
        QVERIFY(!fake.batches.isEmpty());      // re-embed started
        QCOMPARE(fake.batches.last().fileIds.size(), 1);
        QCOMPARE(fake.batches.last().fileIds.at(0), int(f1));
        em.noteEmbeddingFinished(fake.batches.last().fileIds.size(), 0);
        QCOMPARE(em.countMissingEmbeddings(), (qint64)0);
    }

    // --------------------------------------------------------
    // 11. STATS QUERIES (pure SQL)
    // --------------------------------------------------------
    void statsQueriesCountMissing() {
        const qint64 fresh   = seedFile("s1.pdf", "pdf", IS::kContentDone, OS::kNotNeeded);
        const qint64 stale   = seedFile("s2.pdf", "pdf", IS::kContentDone, OS::kNotNeeded);
        const qint64 noVec   = seedFile("s3.pdf", "pdf", IS::kContentDone, OS::kNotNeeded);
        const qint64 longDoc = seedFile("s4.pdf", "pdf", IS::kContentDone, OS::kNotNeeded);
        for (qint64 id : {fresh, stale, noVec}) seedDocumentText(id, "t");
        seedDocumentText(longDoc, QString(1100, 'w'));

        EmbeddingController em;
        em.setDatabase(db_.get());

        // 'fresh' gets a CURRENT-algo embedding (not missing any more).
        FakeEmbeddingService good;
        good.db = db_.get();
        em.attachService(&good);
        good.embedDocumentsBatch(QVector<int>{int(fresh)}, {"x"});

        QCOMPARE(em.countMissingEmbeddings(), (qint64)3);  // stale+noVec+longDoc

        // Give longDoc a current embedding: it drops out of the doc
        // count but appears in the CHUNK-missing count (>1000 chars).
        FakeEmbeddingService g2;
        g2.db = db_.get();
        em.attachService(&g2);
        g2.embedDocumentsBatch(QVector<int>{int(longDoc)}, {"y"});

        QCOMPARE(em.countMissingEmbeddings(), (qint64)2);  // stale+noVec
        QCOMPARE(em.countMissingChunkDocs(),  (qint64)1);  // longDoc, no chunks
    }

    void cleanupTestCase() {
        // nothing beyond the per-test cleanup
    }
};

QTEST_GUILESS_MAIN(TestWiring)
#include "tst_Wiring.moc"
