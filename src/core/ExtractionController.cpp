// ============================================================
// ExtractionController.cpp - the extraction session state machine
// ============================================================
// Ported from MainWindow::onExtract / onOcrTaskCompleted /
// extractAndIndexFile / getExtractionStatusString (v1.7.20) with two
// deliberate differences:
//   1. UI calls (statusBar, progress bar, Extract button, stats
//      badges) became signals — the controller is headless.
//   2. The QFutureWatcher continuation reads the CONTROLLER'S CURRENT
//      session instead of a captured one. The v1.7.20 code connected
//      the continuation ONCE (guarded by "if (!extractWatcher_)") and
//      captured the first session's state/total/maxFiles by value —
//      every later session's results failed the generation check and
//      were dropped, so the tick re-extracted todo[0] forever with no
//      DB writes. That is exactly the "wiring bug logic tests cannot
//      catch" class; tst_Wiring drives a second session to prove the
//      fix.
// ============================================================

#include "ExtractionController.h"

#include "Constants.h"
#include "BackgroundWorkload.h"
#include "FileUtils.h"
#include "Logger.h"
#include "SehTranslator.h"
#include "database/FileRepository.h"

#include <QCoreApplication>
#include <QEvent>
#include <QDateTime>
#include <QFileInfo>
#include <QSharedPointer>
#include <QTimer>
#include <QtConcurrent/QtConcurrentRun>

#include <sqlite3.h>

namespace DocuSearch {
namespace {
// A flagged scan remains pending even when a partial native text layer exists.
void writeOcrState(sqlite3* raw, qint64 fileId, const char* indexing, const char* ocr) {
    if (!raw) return;
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(raw,
            "UPDATE Files SET indexing_status=?1, ocr_status=?2 WHERE id=?3;",
            -1, &st, nullptr) != SQLITE_OK) return;
    sqlite3_bind_text(st, 1, indexing, -1, SQLITE_STATIC);
    sqlite3_bind_text(st, 2, ocr, -1, SQLITE_STATIC);
    sqlite3_bind_int64(st, 3, fileId);
    sqlite3_step(st);
    sqlite3_finalize(st);
}
void clearEmbeddings(sqlite3* raw, qint64 id) {
    for (const char* sql : {"DELETE FROM BgeEmbeddings WHERE file_id=?1;",
                            "DELETE FROM EmbeddingChunks WHERE file_id=?1;"}) {
        sqlite3_stmt* st = nullptr;
        if (sqlite3_prepare_v2(raw, sql, -1, &st, nullptr) == SQLITE_OK) {
            sqlite3_bind_int64(st, 1, id);
            sqlite3_step(st);
            sqlite3_finalize(st);
        }
    }
}
} // namespace

// ============================================================
// Construction / destruction
// ============================================================

ExtractionController::ExtractionController(QObject* parent)
    : QObject(parent)
{
    // EAGER construction — the historical bug this class exists to
    // prevent was a pool "declared but never constructed", possible
    // only because construction was lazy inside the handler.
    ensurePool();

    // The watcher lives for the controller's lifetime and its
    // continuation reads the CURRENT session — never a captured one.
    m_watcher = new QFutureWatcher<ExtractionResult>(this);
    connect(m_watcher, &QFutureWatcher<ExtractionResult>::finished,
            this, [this]() {
        m_inFlight = false;
        const auto state = m_session;
        const qint64 fid = state ? state->current.fileId : 0;
        if (fid > 0) m_dupGuard.dequeue(fid);
        if (m_dbResetting) return;
        // Session cancelled or replaced while this file was in
        // flight — drop the result, touch nothing.
        if (!state || state->sessionGen != m_sessionGen || m_cancelFlag.load()) return;

        try {
            const ExtractionTodo& item = state->current;
            sqlite3* raw = m_db ? m_db->raw() : nullptr;
            ExtractionResult result = m_watcher->result();
            QString extractedText = result.text.trimmed().isEmpty() ? QString() : result.text;
            QString source = result.source.isEmpty() ? "native" : result.source;

            DS_INFO("Extract",
                QString("DONE  file %1/%2: %3 — %4 chars, source=%5%6")
                    .arg(state->idx + 1).arg(state->maxFiles)
                    .arg(item.path).arg(extractedText.size()).arg(source)
                    .arg(result.needsOcr ? " (needs OCR)" : ""));

            if (extractedText.size() > Constants::kMaxExtractTextChars) {
                extractedText = extractedText.left(Constants::kMaxExtractTextChars) + "\n\n[... text truncated for memory ...]";
            }

            if (raw) {
                // v1.7.9: write DocumentText EVEN when the extracted text
                // is empty — an empty-but-valid document is DONE; leaving
                // no row made the integrity pass requeue it on every
                // launch. SearchIndex still only gets real content.
                QByteArray textBytes = extractedText.toUtf8();
                QByteArray srcBytes = source.toUtf8();
                qint64 charCount = extractedText.size();
                qint64 now = QDateTime::currentSecsSinceEpoch();

                sqlite3_stmt* upd = nullptr;
                sqlite3_prepare_v2(raw,
                    "INSERT INTO DocumentText (file_id, extracted_text, text_source, char_count, updated_at) "
                    "VALUES (?1, ?2, ?3, ?4, ?5) "
                    "ON CONFLICT(file_id) DO UPDATE SET "
                    "  extracted_text=excluded.extracted_text, "
                    "  text_source=excluded.text_source, "
                    "  char_count=excluded.char_count, "
                    "  updated_at=excluded.updated_at;",
                    -1, &upd, nullptr);
                if (upd) {
                    sqlite3_bind_int64(upd, 1, item.fileId);
                    sqlite3_bind_text(upd, 2, textBytes.constData(), -1, SQLITE_TRANSIENT);
                    sqlite3_bind_text(upd, 3, srcBytes.constData(), -1, SQLITE_TRANSIENT);
                    sqlite3_bind_int64(upd, 4, charCount);
                    sqlite3_bind_int64(upd, 5, now);
                    sqlite3_step(upd);
                    sqlite3_finalize(upd);
                }

                if (result.needsOcr) {
                    writeOcrState(raw, item.fileId, "needs_ocr", "pending");
                    clearEmbeddings(raw, item.fileId);
                    state->discoveredOcr = true;
                } else {
                    execFileContentDone(raw, item.fileId);
                }

                sqlite3_stmt* del = nullptr;
                sqlite3_prepare_v2(raw, "DELETE FROM SearchIndex WHERE file_id=?1;",
                                   -1, &del, nullptr);
                if (del) {
                    sqlite3_bind_int64(del, 1, item.fileId);
                    sqlite3_step(del);
                    sqlite3_finalize(del);
                }

                if (!extractedText.isEmpty()) {
                    QByteArray fn = state->currentFileName.toUtf8();
                    QByteArray pth = item.path.toUtf8();
                    QByteArray ext = item.ext.toUtf8();
                    sqlite3_stmt* ins = nullptr;
                    sqlite3_prepare_v2(raw,
                        "INSERT INTO SearchIndex (filename, content, path, extension, file_id) "
                        "VALUES (?1, ?2, ?3, ?4, ?5);",
                        -1, &ins, nullptr);
                    if (ins) {
                        sqlite3_bind_text(ins, 1, fn.constData(), -1, SQLITE_TRANSIENT);
                        sqlite3_bind_text(ins, 2, textBytes.constData(), -1, SQLITE_TRANSIENT);
                        sqlite3_bind_text(ins, 3, pth.constData(), -1, SQLITE_TRANSIENT);
                        sqlite3_bind_text(ins, 4, ext.constData(), -1, SQLITE_TRANSIENT);
                        sqlite3_bind_int64(ins, 5, item.fileId);
                        sqlite3_step(ins);
                        sqlite3_finalize(ins);
                    }
                }

                // NOTE: BGE embedding generation during extraction is DISABLED.
                // (Runs on the dedicated embedding pool via the AI backfill
                // instead — see EmbeddingController::ensureBackfill().)

                ++state->done;
            } else {
                ++state->failed;
            }
        } catch (const std::exception& e) {
            DS_WARN("Extract", QString("Post-extract error: %1").arg(e.what()));
            const auto st = m_session;
            if (st) ++st->failed;
        } catch (...) {
            const auto st = m_session;
            if (st) ++st->failed;
        }

        // v1.7.4: refresh the "N indexed" badge after EVERY file so the
        // counter visibly climbs while extraction runs.
        emit statsDirty();
        m_filesCompleted.fetch_add(1);
        if (m_session) ++m_session->idx;
    });
}

ExtractionController::~ExtractionController()
{
    shutdownForTeardown();
}

void ExtractionController::ensurePool()
{
    if (m_pool) return;
    m_pool = new QThreadPool(this);
    m_pool->setMaxThreadCount(1);
    // CRITICAL: large stack — Poppler's recursive parser blows a 1 MB
    // stack on deeply nested PDFs (the global pool had this via
    // main.cpp; the dedicated pool needs it set itself).
    m_pool->setStackSize(16 * 1024 * 1024);
}

bool ExtractionController::verifyWiring() const
{
    const bool poolOk   = m_pool != nullptr && m_pool->maxThreadCount() == 1
                          && m_pool->stackSize() == 16 * 1024 * 1024;
    const bool watcherOk = m_watcher != nullptr;
    const bool workerOk  = static_cast<bool>(m_workerFn);
    if (!poolOk || !watcherOk || !workerOk) {
        DS_WARN("Extract", QString(
            "WIRING AUDIT FAILED: pool=%1 watcher=%2 workerFn=%3")
            .arg(poolOk).arg(watcherOk).arg(workerOk));
    }
    return poolOk && watcherOk && workerOk;
}

void ExtractionController::shutdownForTeardown()
{
    invalidateSession();
    if (m_pool) { m_pool->clear(); m_pool->waitForDone(); }
}

// ============================================================
// Session control
// ============================================================

void ExtractionController::setTickIntervalMs(int ms)
{
    m_tickIntervalMs = qMax(20, ms);
    if (m_timer) m_timer->setInterval(m_tickIntervalMs);
}

int ExtractionController::filesPerMinute() const
{
    if (m_sessionStartedMs <= 0) return 0;
    const qint64 elapsed = QDateTime::currentMSecsSinceEpoch() - m_sessionStartedMs;
    if (elapsed < 1000) return 0;
    return static_cast<int>((static_cast<qint64>(m_filesCompleted.load()) * 60000) / elapsed);
}

void ExtractionController::invalidateSession()
{
    BackgroundWorkload::instance().withdraw(WorkLane::Extract);
    ++m_sessionGen;
    m_session.clear();
    m_cancelFlag.store(false);
    m_inFlight = false;
    m_ocrExpected = 0;
    m_ocrReceived = 0;
    m_ocrTextCount = m_ocrNoTextCount = m_ocrErrors = 0;
    m_dupGuard.clear();
    if (m_timer) {
        m_timer->stop();
        m_timer->deleteLater();
        m_timer = nullptr;
    }
}

void ExtractionController::invalidateForIndexReset()
{
    invalidateSession();
    // The caller drained our pool before the database transaction. Consume
    // ONLY this watcher's already-posted future notifications while the
    // old session is invalid, before it can ever be reused for new work.
    if (m_watcher)
        QCoreApplication::sendPostedEvents(m_watcher, QEvent::FutureCallOut);
    m_running.store(false);
    emit extractingChanged(false);
}

void ExtractionController::cancelSession()
{
    if (!m_running.load()) return;
    // Once native extraction drains, its timer is stopped while OCR is
    // still working. A flag alone would never be observed then (or while
    // memory-pressure pauses the timer). Cancel the OCR generation now.
    if (!m_timer || m_paused.load()) {
        const int finished=m_ocrReceived;
        const int total=m_ocrExpected;
        if (m_ocrClear) m_ocrClear();
        invalidateSession();
        m_running.store(false);
        emit extractingChanged(false);
        emit progressUpdated(0,1,false);
        emit statsDirty();emit previewDirty();
        emit statusMessage(QString("OCR cancelled (%1/%2 processed).").arg(finished).arg(total),5000);
        emit sessionFinished(0,0,total,false);
        return;
    }
    m_cancelFlag.store(true);
}

void ExtractionController::startFromDatabase()
{
    if (!m_db) return;
    // Toggle cancel if already running (the Extract button doubles as
    // "Stop Extracting").
    if (m_running.load()) {
        cancelSession();
        emit statusMessage("Cancelling extraction...", 3000);
        return;
    }

    sqlite3* raw = m_db->raw();
    if (!raw) return;

    const TodoLists lists = gatherTodoItems(raw);

    if (lists.text.isEmpty() && lists.ocr.isEmpty()) {
        // Show detailed extraction status instead of a generic message.
        emit statusMessage(extractionStatusString(), 5000);
        if (m_firstRunMode) { m_firstRunMode=false; emit firstRunDrainComplete(); }
        return;
    }
    startSessionInternal(lists.text, lists.ocr);
}

void ExtractionController::startSession(QList<ExtractionTodo> todo,
                                        QList<ExtractionTodo> ocrTodo)
{
    if (m_running.load()) return;   // tests drive sessions one at a time
    startSessionInternal(std::move(todo), std::move(ocrTodo));
}

void ExtractionController::startSessionInternal(QList<ExtractionTodo> todo,
                                                QList<ExtractionTodo> ocrTodo)
{
    m_running.store(true);
    m_cancelFlag.store(false);
    m_dbResetting = false;
    m_sessionStartedMs = QDateTime::currentMSecsSinceEpoch();
    m_filesCompleted.store(0);
    emit extractingChanged(true);

    const int total = todo.size();
    // Restore the 30-file batch limit. Processing all pending files in one
    // go was unstable (large batches + 10ms timer interval -> memory pressure
    // + UI event starvation -> crashes). The 30-file batch + 200ms interval
    // was the original stable behavior.
    //
    // v1.7.10 FIRST-RUN MODE: until the very first full extraction drain
    // finishes, sessions are 200 files and re-arm after 3 s instead of
    // 60 s — a brand-new index extracts itself end-to-end without the
    // user babysitting the Extract button. The 200 ms per-file pacing
    // is untouched, so stability is preserved.
    // v1.7.23: the first-run cap is tier-tuned (setFirstRunSessionCap;
    // LowEnd 25 / Mid 100 / HighEnd 200). The steady-state 30-file cap
    // is unchanged.
    const int sessionCap = m_firstRunMode ? m_firstRunSessionCap : 30;
    const int maxFilesThisSession = qMin(total, sessionCap);
    emit statusMessage(
        QString("Extracting %1 of %2 files... (click Stop Extracting to cancel)")
            .arg(maxFilesThisSession).arg(total));

    emit progressUpdated(0, maxFilesThisSession, true);

    // v1.7.9: hand the OCR work to the pool. The session stays open until
    // the pool drains (the last noteOcrResult tears it down), so the
    // button's "Stop Extracting" cancel covers OCR too.
    m_ocrReceived = 0;
    m_ocrExpected = 0;
    m_ocrTextCount = m_ocrNoTextCount = m_ocrErrors = 0;
    if (m_pathGate) {
        for (auto it=ocrTodo.begin();it!=ocrTodo.end();) {
            if (!m_pathGate(it->path)) it=ocrTodo.erase(it);
            else ++it;
        }
    }
    // OCR used to enqueue the ENTIRE picture library in one session,
    // so the hourly metadata refresh could never find an idle boundary.
    // Keep the queue small regardless of installed RAM; the normal rearm
    // drains successive batches without repeating committed work.
    const int ocrCap = qMax(1,qMin(25,sessionCap));
    const bool moreOcr = ocrTodo.size() > ocrCap;
    if (moreOcr) ocrTodo.resize(ocrCap);
    if (!ocrTodo.isEmpty()) {
        if (m_ocrEnqueue) {
            const int queued = m_ocrEnqueue(ocrTodo);
            m_ocrExpected = queued;
            if (queued > 0)
                emit statusMessage(
                    QString("OCR queued for %1 scanned/image file%2...")
                        .arg(queued).arg(queued == 1 ? "" : "s"), 5000);
        } else {
            DS_WARN("Extract", QString(
                "%1 OCR candidate(s) gathered but no OCR pool is wired — "
                "wiring bug; files would have been stranded forever.")
                .arg(ocrTodo.size()));
        }
    }

    auto state = QSharedPointer<SessionState>::create();
    state->todo = std::move(todo);
    state->total = total;
    state->maxFiles = maxFilesThisSession;
    state->moreOcr = moreOcr && m_ocrExpected > 0;
    ++m_sessionGen;
    state->sessionGen = m_sessionGen;
    m_session = state;

    // 200ms between files — gives the UI time to process events between
    // heavy extractions. The 10ms interval was too aggressive and caused
    // event starvation on large batches.
    m_timer = new QTimer(this);
    m_timer->setInterval(m_tickIntervalMs);
    m_timer->setSingleShot(false);

    connect(m_timer, &QTimer::timeout, this, [this, state]() {
      try {
        // Session invalidated (Stop Extracting / db reset / teardown) —
        // the timer dies with it. A file may still be in flight on the
        // pool; its continuation sees the stale generation and drops
        // the result.
        if (!m_session || state->sessionGen != m_sessionGen) {
            if (m_timer) { m_timer->stop(); m_timer->deleteLater(); m_timer = nullptr; }
            return;
        }
        // Memory-pressure pause: leave in-flight work alone, start nothing new.
        if (m_paused.load()) return;
        // The previous file is still being extracted on the pool —
        // this tick is a no-op and simply fires again one interval
        // later. (The old busy-wait version re-entered here for every
        // file slower than the timer interval.)
        if (m_inFlight) return;
        // v1.7.10: the database was removed (Settings -> Remove Database)
        // while this session ran — kill the session instead of writing
        // into the freshly created database.
        if (m_dbResetting) {
            if (m_timer) { m_timer->stop(); m_timer->deleteLater(); m_timer = nullptr; }
            return;
        }
        // Check cancel flag.
        if (m_cancelFlag.load()) {
            if (m_timer) { m_timer->stop(); m_timer->deleteLater(); m_timer = nullptr; }
            // Invalidate the in-flight continuation BEFORE the session
            // flags drop — a result landing after this point is from a
            // dead session and must write nothing.
            ++m_sessionGen;
            if (m_ocrClear) m_ocrClear();   // v1.7.9: cancel OCR too
            m_ocrExpected = 0;
            m_ocrReceived = 0;
            m_running.store(false);
            m_cancelFlag.store(false);
            m_session.clear();
            emit extractingChanged(false);
            emit statsDirty();
            emit previewDirty();
            emit statusMessage(
                QString("Extraction cancelled (%1/%2 completed).")
                    .arg(state->done + state->failed).arg(state->total), 8000);
            emit sessionFinished(state->done, state->failed, state->total, false);
            return;
        }

        sqlite3* raw = m_db ? m_db->raw() : nullptr;

        if (state->idx >= state->total || state->idx >= state->maxFiles) {
            if (m_timer) { m_timer->stop(); m_timer->deleteLater(); m_timer = nullptr; }

            // v1.7.9: OCR work runs in the pool — keep the session open
            // until it drains; the last taskCompleted tears the session
            // down and re-arms auto-extraction for any remaining batches.
            if (ocrWorkOutstanding()) {
                const int left = m_ocrExpected - m_ocrReceived
                                 + (m_ocrSize ? m_ocrSize() : 0);
                emit statusMessage(
                    QString("Text extraction done — OCR running: %1 file(s) "
                            "left (click Stop Extracting to cancel).")
                        .arg(left), 6000);
                emit progressUpdated(m_ocrReceived, qMax(1, m_ocrExpected), true);
                return;
            }

            m_running.store(false);
            m_session.clear();
            emit extractingChanged(false);
            emit progressUpdated(0, 1, false);
            emit statsDirty();
            emit previewDirty();
            if (state->idx >= state->total) {
                emit statusMessage(
                    QString("Extraction complete: %1 succeeded, %2 failed (out of %3).")
                        .arg(state->done).arg(state->failed).arg(state->total), 8000);
                emit sessionFinished(state->done, state->failed, state->total, true);

                // v1.7.10: the first FULL drain is done — first run is
                // over. The app persists firstRunDone so later sessions
                // return to the conservative 30-file/60 s cadence. (OCR
                // tasks may still be in flight; they complete on the
                // pool independently.)
                if (m_firstRunMode && !state->moreOcr) {
                    m_firstRunMode = false;
                    emit firstRunDrainComplete();
                    DS_INFO("Extract", "First-run extraction drain complete.");
                }

                // Auto-queue AI embedding generation for all newly-
                // extracted files via the standard backfill wake. The
                // pre-split code re-read SearchIndex here and called
                // bgeService_->embedDocumentsBatch directly — a SECOND
                // embedding path; the backfill reads DocumentText (the
                // authoritative store) and already drains everything
                // missing, so one wake covers the session's files and
                // the rest of the backlog with the same battle-tested
                // queue.
                emit backfillWakeRequested();
                if (state->discoveredOcr || state->moreOcr) emit autoRearmRequested(1500);
            } else {
                emit statusMessage(
                    QString("Extracted %1 of %2 — next batch runs automatically "
                            "%3 (Extract = start now).")
                        .arg(state->done + state->failed).arg(state->total)
                        .arg(m_firstRunMode ? QStringLiteral("in 3 seconds")
                                            : QStringLiteral("in 1 minute")), 8000);
                emit sessionFinished(state->done, state->failed, state->total, false);
                // Auto-continue: drain the queue without the user having to
                // click Extract after every 30-file batch. The 200ms per-file
                // pacing keeps UI responsive exactly as before; this only
                // removes the mandatory click between batches.
                // v1.7.10: first-run mode re-arms after 3 s so a new index
                // drains continuously instead of taking minutes per batch.
                emit autoRearmRequested(state->discoveredOcr ? 1500 :
                                         (m_firstRunMode ? 3 * 1000 : 60 * 1000));
            }
            return;
        }

        const ExtractionTodo& item = state->todo[state->idx];
        // Recheck the configured scope immediately before reading indexed
        // paths: an old row or moved junction may no longer be admissible.
        if (m_pathGate && !m_pathGate(item.path)) {
            ++state->idx;
            ++state->failed;
            return;
        }
        QFileInfo fi(item.path);
        emit statusMessage(
            QString("Extracting: %1 (%2/%3)...")
                .arg(fi.fileName()).arg(state->idx + 1).arg(state->maxFiles));
        emit progressUpdated(state->idx + 1, state->maxFiles, true);

        if (!QFileInfo::exists(item.path)) {
            if (raw) {
                execFileStatusUpdate(raw, item.fileId, "failed");
            }
            ++state->failed;
        } else {
            // Skip files that are too large (protects low-end systems).
            if (fi.size() > Constants::kMaxFilesizeToExtract) {
                if (raw) {
                    execFileStatusUpdate(raw, item.fileId, "skipped");
                }
                ++state->failed;
            } else {

                // Non-blocking: retry on the ordinary timer, without
                // changing the current item or status.
                auto permit = BackgroundWorkload::instance().tryEnter(WorkLane::Extract);
                if (!permit) return;

                // ── BEFORE log: filename + type + size ──────────────────
                // If the app crashes during extraction, this is the LAST
                // line in the log — it tells us exactly which file killed it.
                DS_INFO("Extract",
                    QString("START file %1/%2: %3 [%4, %5 bytes]")
                        .arg(state->idx + 1).arg(state->maxFiles)
                        .arg(item.path).arg(item.ext).arg(fi.size()));

                // HAND OFF to the dedicated pool and RETURN — no
                // busy-wait on the UI thread. The tick starts ONE file
                // and returns; the watcher continuation does the DONE
                // log, DB writes and accounting when the pool thread
                // delivers. The UI thread is fully free meanwhile —
                // typing a search during a big extraction stays instant.
                if (!m_workerFn) {
                    // Refuse loudly: an unwired pipeline must never
                    // silently spin (that is the bug class this class
                    // exists to prevent).
                    DS_WARN("Extract",
                        "No worker function wired — extraction pipeline "
                        "was never connected. Marking file failed.");
                    if (raw) {
                        execFileStatusUpdate(raw, item.fileId, "failed");
                    }
                    ++state->failed;
                    ++state->idx;
                    emit statsDirty();
                    return;
                }
                if (!m_dupGuard.tryEnqueue(item.fileId)) {
                    // Watcher (or a nested tick) already owns this file.
                    ++state->idx;
                    emit statsDirty();
                    return;
                }
                state->current = item;
                state->currentFileName = fi.fileName();
                m_inFlight = true;
                const ExtractionTodo cur = item;
                m_watcher->setFuture(QtConcurrent::run(
                    m_pool, [this, cur, permit]() -> ExtractionResult {
                        struct ReleaseAtExit {
                            std::shared_ptr<BackgroundWorkload::Permit> p;
                            ~ReleaseAtExit() { p->release(); }
                        } release{permit};
                        // SEH translator is PER-THREAD — install it on this
                        // worker so an access violation inside a parser is
                        // caught by catch(...) instead of crashing. Runs on
                        // the dedicated 16 MB-stack extraction thread (deep
                        // PDF recursion; see the pool setup).
                        installSehTranslator();
                        return m_workerFn(cur.path, cur.ext);
                    }));
                // NOTE: return BEFORE the common tail (statsDirty /
                // ++idx) — the file has not finished yet; the
                // continuation owns that accounting for this file.
                return;
            }
        }

        // The 200ms timer interval already provides CPU relief between
        // extractions. The previous adaptive CPU throttle (GetSystemTimes +
        // Sleep(100) on the main thread) was removed — it blocked the UI
        // for an extra 100ms per file and wasn't necessary with the 30-file
        // batch limit.

        // v1.7.4: refresh the "N indexed" badge after EVERY file so the
        // counter visibly climbs while extraction runs (the 20 s poll
        // alone read as a frozen number).
        emit statsDirty();

        ++state->idx;
      } catch (const std::exception& e) {
          emit statusMessage(QString("Extraction error: %1").arg(e.what()), 5000);
          if (state) ++state->idx;
      } catch (...) {
          emit statusMessage("Extraction error — skipping file.", 3000);
          if (state) ++state->idx;
      }
    });

    m_timer->start();
}

// ============================================================
// OCR accounting
// ============================================================

void ExtractionController::noteOcrQueued(int n)
{
    if (n <= 0) return;
    m_ocrExpected += n;
}

bool ExtractionController::noteOcrResult(qint64 fileId, const OcrResult& result, bool accountSession)
{
    if (m_dbResetting || result.isCancelled() || (accountSession && m_cancelFlag.load())) return false;
    if (!m_db || fileId <= 0) return false;
    sqlite3* raw = m_db->raw();
    if (!raw) return false;
    QString t=result.text.trimmed().isEmpty()?QString():result.text;
    const bool successful=result.succeeded() && (result.outcome!=OcrOutcome::Text || !t.isEmpty());
    const bool noText=successful && result.outcome==OcrOutcome::NoText;
    if (noText) t.clear();
    QString source=QStringLiteral("ocr"), filename,path,extension;
    sqlite3_stmt* row=nullptr;
    bool rowExists=false;
    if (sqlite3_prepare_v2(raw,"SELECT filename,path,extension FROM Files WHERE id=?1;",-1,&row,nullptr)==SQLITE_OK) {
        sqlite3_bind_int64(row,1,fileId);
        if(sqlite3_step(row)==SQLITE_ROW) {
            rowExists=true;
            auto col=[&](int n){const auto* v=sqlite3_column_text(row,n);return v?QString::fromUtf8(reinterpret_cast<const char*>(v)):QString();};
            filename=col(0);path=col(1);extension=col(2);
        }
    }
    sqlite3_finalize(row);
    if(rowExists && successful) {
        sqlite3_stmt* prior=nullptr;
        if(sqlite3_prepare_v2(raw,"SELECT extracted_text,text_source FROM DocumentText WHERE file_id=?1 AND text_source NOT IN ('ocr');",-1,&prior,nullptr)==SQLITE_OK){
            sqlite3_bind_int64(prior,1,fileId);
            if(sqlite3_step(prior)==SQLITE_ROW){
                const auto* p=sqlite3_column_text(prior,0);const auto* q=sqlite3_column_text(prior,1);
                const QString native=p?QString::fromUtf8(reinterpret_cast<const char*>(p)):QString();
                if(!native.trimmed().isEmpty()){
                    if(noText){t=native;source=q?QString::fromUtf8(reinterpret_cast<const char*>(q)):QStringLiteral("native");}
                    else {source=QStringLiteral("both");if(!t.contains(native.trimmed())) t=native+QStringLiteral("\n\n")+t;}
                }
            }
        }
        sqlite3_finalize(prior);
    }
    if(t.size()>Constants::kMaxExtractTextChars) t=t.left(Constants::kMaxExtractTextChars)+QStringLiteral("\n\n[... text truncated for memory ...]");
    // Content, derived vectors, status and latest OCR event are one transaction.
    auto statement=[&](const char* sql,const auto& bind){sqlite3_stmt* st=nullptr;bool ok=false;
        if(sqlite3_prepare_v2(raw,sql,-1,&st,nullptr)==SQLITE_OK){bind(st);ok=sqlite3_step(st)==SQLITE_DONE;}
        sqlite3_finalize(st);return ok;};
    auto bindId=[&](sqlite3_stmt* st){sqlite3_bind_int64(st,1,fileId);};
    auto bindText=[](sqlite3_stmt* st,int i,const QString& value){const auto b=value.toUtf8();sqlite3_bind_text(st,i,b.constData(),b.size(),SQLITE_TRANSIENT);};
    const bool began=rowExists && sqlite3_exec(raw,"SAVEPOINT docusearch_ocr_result;",nullptr,nullptr,nullptr)==SQLITE_OK;
    bool persisted=began;
    if(persisted && successful){
        // An empty witness row means OCR really ran, but no searchable text
        // or vector is manufactured. Existing useful native text is retained.
        persisted=statement("INSERT INTO DocumentText(file_id,extracted_text,text_source,char_count,updated_at) VALUES(?1,?2,?3,?4,?5) ON CONFLICT(file_id) DO UPDATE SET extracted_text=excluded.extracted_text,text_source=excluded.text_source,char_count=excluded.char_count,updated_at=excluded.updated_at;",
            [&](sqlite3_stmt* st){bindId(st);bindText(st,2,t);bindText(st,3,source);sqlite3_bind_int64(st,4,t.size());sqlite3_bind_int64(st,5,QDateTime::currentSecsSinceEpoch());});
        for(const char* sql:{"DELETE FROM SearchIndex WHERE file_id=?1;","DELETE FROM BgeEmbeddings WHERE file_id=?1;","DELETE FROM EmbeddingChunks WHERE file_id=?1;"})if(persisted) persisted=statement(sql,bindId);
        if(persisted&&!t.trimmed().isEmpty()) persisted=statement("INSERT INTO SearchIndex(filename,content,path,extension,file_id) VALUES(?2,?3,?4,?5,?1);",[&](sqlite3_stmt* st){bindId(st);bindText(st,2,filename);bindText(st,3,t);bindText(st,4,path);bindText(st,5,extension);});
    }
    if(persisted) persisted=statement("UPDATE Files SET indexing_status=?2,ocr_status=?3 WHERE id=?1;",[&](sqlite3_stmt* st){bindId(st);bindText(st,2,successful?QStringLiteral("content_done"):QStringLiteral("failed"));bindText(st,3,successful?(noText?QStringLiteral("no_text"):QStringLiteral("done")):QStringLiteral("failed"));});
    if(persisted) persisted=statement("DELETE FROM IndexingLog WHERE file_id=?1 AND event IN ('ocr_text','ocr_no_text','ocr_error');",bindId);
    if(persisted) persisted=statement("INSERT INTO IndexingLog(file_id,event,message,created_at) VALUES(?1,?2,?3,?4);",[&](sqlite3_stmt* st){bindId(st);bindText(st,2,successful?(noText?QStringLiteral("ocr_no_text"):QStringLiteral("ocr_text")):QStringLiteral("ocr_error"));bindText(st,3,successful?(noText?QStringLiteral("No text recognized in processed pages"):QStringLiteral("Text recognized")):(result.diagnostic.isEmpty()?QStringLiteral("OCR failed"):result.diagnostic.left(200)));sqlite3_bind_int64(st,4,QDateTime::currentSecsSinceEpoch());});
    if(persisted) persisted=sqlite3_exec(raw,"RELEASE SAVEPOINT docusearch_ocr_result;",nullptr,nullptr,nullptr)==SQLITE_OK;
    if(!persisted && began) sqlite3_exec(raw,"ROLLBACK TO SAVEPOINT docusearch_ocr_result; RELEASE SAVEPOINT docusearch_ocr_result;",nullptr,nullptr,nullptr);
    if(!persisted)DS_WARN("OCR","OCR result not committed; previous index state preserved");
    if(persisted){emit backfillWakeRequested();emit statsDirty();}

    // Session accounting — a cancel/reset already cleared the counters,
    // so late results from a cancelled queue land here harmlessly.
    if (accountSession && m_running.load() && m_ocrExpected > 0 &&
        m_ocrReceived < m_ocrExpected) {
        ++m_ocrReceived;
        if(!persisted||!successful) ++m_ocrErrors;
        else if(noText) ++m_ocrNoTextCount;
        else ++m_ocrTextCount;
        emit progressUpdated(m_ocrReceived, qMax(1, m_ocrExpected), true);
        if (m_ocrReceived >= m_ocrExpected &&
            (!m_ocrSize || m_ocrSize() == 0)) {
            // OCR can finish before the native-text batch. Never terminate
            // that session early; its timer will finish the remaining files.
            if (m_timer && m_session && m_session->idx < m_session->maxFiles) {
                m_ocrExpected = 0;
                m_ocrReceived = 0;
                m_ocrTextCount = m_ocrNoTextCount = m_ocrErrors = 0;
                return persisted;
            }
            const int finished = m_ocrExpected;
            const int textCount=m_ocrTextCount, noTextCount=m_ocrNoTextCount, errors=m_ocrErrors;
            m_ocrTextCount=m_ocrNoTextCount=m_ocrErrors=0;
            m_running.store(false);
            m_cancelFlag.store(false);
            m_ocrExpected = 0;
            m_ocrReceived = 0;
            if (m_timer) { m_timer->stop();m_timer->deleteLater();m_timer=nullptr; }
            m_session.clear();
            emit extractingChanged(false);
            emit progressUpdated(0, 1, false);
            emit statsDirty();
            emit previewDirty();
            emit statusMessage(
                QString("OCR processed %1: %2 text, %3 no text, %4 errors — checking for more work...")
                    .arg(finished).arg(textCount).arg(noTextCount).arg(errors), 6000);
            emit sessionFinished(textCount+noTextCount, errors, finished, false);
            // Re-arm extraction: any remaining text batches continue.
            emit autoRearmRequested(1500);
        }
    }
    return persisted;
}

bool ExtractionController::ocrWorkOutstanding() const
{
    return m_ocrExpected > 0 &&
           (m_ocrReceived < m_ocrExpected ||
            (m_ocrSize && m_ocrSize() > 0));
}

// ============================================================
// Todo gathering (pure SQL — unit-testable)
// ============================================================

// ── v1.7.25 SQL hygiene: prepared-statement status setters ─────────
// One prepared statement per call — the per-file accounting runs a few
// dozen times per session on a worker connection, so caching is not
// worth the state; correctness (bound parameter, no interpolation) is.
void ExtractionController::execFileStatusUpdate(sqlite3* raw, qint64 fileId,
                                                const char* status) {
    if (!raw) return;
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(raw,
            "UPDATE Files SET indexing_status=?1 WHERE id=?2;",
            -1, &st, nullptr) != SQLITE_OK)
        return;
    sqlite3_bind_text(st, 1, status, -1, SQLITE_STATIC);
    sqlite3_bind_int64(st, 2, fileId);
    sqlite3_step(st);
    sqlite3_finalize(st);
}

void ExtractionController::execFileContentDone(sqlite3* raw, qint64 fileId) {
    if (!raw) return;
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(raw,
            "UPDATE Files SET indexing_status='content_done', "
            "ocr_status='not_needed' WHERE id=?1;",
            -1, &st, nullptr) != SQLITE_OK)
        return;
    sqlite3_bind_int64(st, 1, fileId);
    sqlite3_step(st);
    sqlite3_finalize(st);
}

ExtractionController::TodoLists
ExtractionController::gatherTodoItems(sqlite3* raw)
{
    TodoLists out;
    if (!raw) return out;
    struct TodoItem { qint64 fileId; QString path; QString ext; };

    // Retire plain-text-ish types the user excluded from extraction.
    // Leaving them as 'metadata_only' made them look like pending work
    // forever; 'skipped' is honest and keeps them filename-searchable.
    sqlite3_exec(raw,
        "UPDATE Files SET indexing_status='skipped' "
        "WHERE indexing_status='metadata_only' "
        "AND lower(extension) IN ('txt','csv','md','rtf','log');",
        nullptr, nullptr, nullptr);

    sqlite3_stmt* s = nullptr;
    const char* sql =
        "SELECT id, path, extension FROM Files "
        "WHERE indexing_status = 'metadata_only' "
        "AND extension IN ("
        "'pdf','doc','docx',"
        "'xls','xlsx','xlsm',"
        "'ppt','pptx') "
        "ORDER BY id;";
    if (sqlite3_prepare_v2(raw, sql, -1, &s, nullptr) == SQLITE_OK) {
        while (sqlite3_step(s) == SQLITE_ROW) {
            ExtractionTodo it;
            it.fileId = sqlite3_column_int64(s, 0);
            const unsigned char* p = sqlite3_column_text(s, 1);
            const unsigned char* e = sqlite3_column_text(s, 2);
            it.path = p ? QString::fromUtf8(reinterpret_cast<const char*>(p)) : QString();
            it.ext  = e ? QString::fromUtf8(reinterpret_cast<const char*>(e)) : QString();
            out.text.append(it);
        }
        sqlite3_finalize(s);
    }

    // v1.7.9: gather OCR work — this used to be collected by NOBODY.
    // needs_ocr rows (scanned PDFs, garbled text layers flagged by the
    // extractors) and images (ocr_status 'pending' from the scan) were
    // invisible, so "Extract" said there was nothing to do while those
    // files never became searchable. They run on the OCR worker pool
    // (PDFium page renders + Windows OCR), not the text-extractor
    // pipeline.
    sqlite3_stmt* o = nullptr;
    const char* ocrSql =
        "SELECT id, path, extension FROM Files "
        "WHERE (indexing_status = 'needs_ocr' "
        "       AND extension IN ('pdf','doc','docx',"
        "                        'xls','xlsx','xlsm','ppt','pptx')) "
        "   OR (extension IN ('jpg','jpeg','png','tif','tiff',"
        "                     'bmp','gif','webp') "
        "       AND indexing_status IN ('metadata_only','needs_ocr') "
        "       AND ocr_status IN ('pending','needs_ocr')) "
        "ORDER BY id;";
    if (sqlite3_prepare_v2(raw, ocrSql, -1, &o, nullptr) == SQLITE_OK) {
        while (sqlite3_step(o) == SQLITE_ROW) {
            ExtractionTodo it;
            it.fileId = sqlite3_column_int64(o, 0);
            const unsigned char* p = sqlite3_column_text(o, 1);
            const unsigned char* e = sqlite3_column_text(o, 2);
            it.path = p ? QString::fromUtf8(reinterpret_cast<const char*>(p)) : QString();
            it.ext  = e ? QString::fromUtf8(reinterpret_cast<const char*>(e)) : QString();
            out.ocr.append(it);
        }
        sqlite3_finalize(o);
    }
    return out;
}

// ============================================================
// Single-file pipeline (FileWatcher add/modify)
// ============================================================

bool ExtractionController::extractAndIndexFile(const QString& path)
{
    if (!m_repo || !m_db) return false;
    if (m_paused.load()) return false;

    // SAFETY: only files the injected settings gate admits (indexed
    // folders, excluded folders, excluded extensions). The file
    // watcher should only fire for these, but this is a defensive
    // check in case a watch was added for a folder the user later
    // removed from Settings.
    if (m_pathGate && !m_pathGate(path)) return false;

    // Check if extension is supported.
    // v1.7.7: one central allowlist rules every ingest path.
    const QString ext = FileUtils::extensionOf(path).toLower();
    if (!Constants::isIndexableExtension(ext)) return false;

    const QFileInfo fi(path);
    if (!fi.exists()) return false;

    FileRecord r;
    r.path         = FileUtils::toNative(path);
    r.filename     = fi.fileName();
    r.extension    = FileUtils::extensionOf(path);
    r.size         = fi.size();
    r.createdDate  = fi.birthTime();
    r.modifiedDate = fi.lastModified();
    r.indexingStatus = Constants::IndexingStatus::kPending;
    r.ocrStatus      = Constants::OcrStatus::kPending;
    m_repo->upsertFile(r);

    FileRecord recForGuard;
    if (!m_repo->getByPath(r.path, recForGuard)) return true;
    if (!m_dupGuard.tryEnqueue(recForGuard.id)) return true;  // session already owns it

    // Extract text immediately for the new/changed file (single-file
    // extraction — fast and non-blocking enough for the main thread).
    if (fi.size() <= Constants::kMaxFilesizeToExtract) {
        try {
            if (!m_workerFn) {
                m_dupGuard.dequeue(recForGuard.id);
                DS_WARN("Watcher",
                    "No worker function wired — single-file extraction "
                    "pipeline was never connected (wiring bug).");
                return true;
            }
            auto result = m_workerFn(path, ext);
            QString extractedText = result.text.trimmed().isEmpty() ? QString() : result.text;
            if (extractedText.size() > Constants::kMaxExtractTextChars) {
                extractedText = extractedText.left(Constants::kMaxExtractTextChars);
            }

            sqlite3* raw = m_db->raw();
            if (!raw) {
                m_dupGuard.dequeue(recForGuard.id);
                return true;
            }

            FileRecord rec;
            if (!m_repo->getByPath(r.path, rec)) {
                m_dupGuard.dequeue(recForGuard.id);
                return true;  // row vanished
            }
            const qint64 fileId = rec.id;

            {
                // Record empty and partial native results too, replacing
                // stale content when a watched file becomes a scanned PDF.
                const qint64 now = QDateTime::currentSecsSinceEpoch();
                sqlite3_stmt* upd = nullptr;
                sqlite3_prepare_v2(raw,
                    "INSERT INTO DocumentText (file_id, extracted_text, text_source, char_count, updated_at) "
                    "VALUES (?1, ?2, ?3, ?4, ?5) "
                    "ON CONFLICT(file_id) DO UPDATE SET "
                    "  extracted_text=excluded.extracted_text, "
                    "  text_source=excluded.text_source, "
                    "  char_count=excluded.char_count, "
                    "  updated_at=excluded.updated_at;",
                    -1, &upd, nullptr);
                if (upd) {
                    QByteArray textBytes = extractedText.toUtf8();
                    QByteArray srcBytes = (result.source.isEmpty() ? "native" : result.source).toUtf8();
                    sqlite3_bind_int64(upd, 1, fileId);
                    sqlite3_bind_text(upd, 2, textBytes.constData(), -1, SQLITE_TRANSIENT);
                    sqlite3_bind_text(upd, 3, srcBytes.constData(), -1, SQLITE_TRANSIENT);
                    sqlite3_bind_int64(upd, 4, extractedText.size());
                    sqlite3_bind_int64(upd, 5, now);
                    sqlite3_step(upd);
                    sqlite3_finalize(upd);

                    // Update Files status without losing an OCR request.
                    if (result.needsOcr) {
                        writeOcrState(raw, fileId, "needs_ocr", "pending");
                        if (m_session) m_session->discoveredOcr = true;
                        else emit autoRearmRequested(1500);
                    } else {
                        execFileContentDone(raw, fileId);
                    }

                    // Update SearchIndex (delete + insert = clean FTS row).
                    sqlite3_stmt* del = nullptr;
                    sqlite3_prepare_v2(raw, "DELETE FROM SearchIndex WHERE file_id=?1;", -1, &del, nullptr);
                    if (del) { sqlite3_bind_int64(del, 1, fileId); sqlite3_step(del); sqlite3_finalize(del); }

                    QByteArray fn = fi.fileName().toUtf8();
                    QByteArray pth = r.path.toUtf8();
                    QByteArray extB = ext.toUtf8();
                    sqlite3_stmt* ins = nullptr;
                    sqlite3_prepare_v2(raw,
                        "INSERT INTO SearchIndex (filename, content, path, extension, file_id) "
                        "VALUES (?1, ?2, ?3, ?4, ?5);",
                        -1, &ins, nullptr);
                    if (ins) {
                        sqlite3_bind_text(ins, 1, fn.constData(), -1, SQLITE_TRANSIENT);
                        sqlite3_bind_text(ins, 2, textBytes.constData(), -1, SQLITE_TRANSIENT);
                        sqlite3_bind_text(ins, 3, pth.constData(), -1, SQLITE_TRANSIENT);
                        sqlite3_bind_text(ins, 4, extB.constData(), -1, SQLITE_TRANSIENT);
                        sqlite3_bind_int64(ins, 5, fileId);
                        sqlite3_step(ins);
                        sqlite3_finalize(ins);
                    }
                }
            }

            // v1.7.5: the file's content just changed — any stored AI
            // embedding was computed from the OLD text and must not
            // survive. Drop both embedding tables for this file; the
            // background backfill queue re-embeds it from the new text
            // (EmbeddingController::ensureBackfill runs ONNX off the
            // main thread).
            clearEmbeddings(raw, fileId);
            emit backfillWakeRequested();
        } catch (...) {
            // Extraction failed — file stays as 'pending', user can retry.
            DS_INFO("Watcher", "Extraction failed for: " + path);
        }
    }
    m_dupGuard.dequeue(recForGuard.id);
    return true;
}

// ============================================================
// Status string (pure SQL — unit-testable)
// ============================================================

QString ExtractionController::extractionStatusString()
{
    if (!m_db) return "Database not open.";
    sqlite3* raw = m_db->raw();
    if (!raw) return "Database not accessible.";

    int total = 0, done = 0, failed = 0, pending = 0, needsOcr = 0, skipped = 0;
    sqlite3_stmt* s = nullptr;
    if (sqlite3_prepare_v2(raw,
        "SELECT indexing_status, COUNT(*) FROM Files GROUP BY indexing_status;",
        -1, &s, nullptr) == SQLITE_OK) {
        while (sqlite3_step(s) == SQLITE_ROW) {
            const char* status = reinterpret_cast<const char*>(sqlite3_column_text(s, 0));
            const int count = sqlite3_column_int(s, 1);
            total += count;
            QString sStr = status ? QString::fromUtf8(status) : "";
            if (sStr == "content_done") done += count;
            else if (sStr == "failed") failed += count;
            else if (sStr == "pending") pending += count;
            else if (sStr == "metadata_only") pending += count;
            else if (sStr == "needs_ocr") needsOcr += count;
            else if (sStr == "skipped") skipped += count;
        }
        sqlite3_finalize(s);
    }

    if (pending == 0 && needsOcr == 0) {
        return QString("All files extracted: %1 done, %2 failed, %3 skipped (total: %4)")
            .arg(done).arg(failed).arg(skipped).arg(total);
    }
    return QString("Extraction: %1 done, %2 pending, %3 need OCR, %4 failed (total: %5)")
        .arg(done).arg(pending).arg(needsOcr).arg(failed).arg(total);
}

} // namespace DocuSearch
