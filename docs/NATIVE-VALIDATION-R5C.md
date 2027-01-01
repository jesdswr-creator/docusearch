# R5c combined preview — native acceptance checklist

The cloud build verifies policy and transaction primitives, not the Windows GUI.
Use isolated preview profiles only, with an unchanged original installation.
Do not publish, merge, or replace Store binaries until native verification.

1. Build MSVC x64 with current pinned Qt, PDFium, ONNX, Windows OCR helper,
   SQLite; enable preview regression targets; run all suites. In particular:
   tst_BackgroundWorkloadStandalone (release/NDEBUG), tst_Wiring (governor
   extraction pause/resume and reset late callbacks), tst_ExtractorFuzz (real
   OCR worker queue cancellation/recovery, PDF raster pixel equivalence 4
   rotations at 72/150 DPI), tst_OcrHelper (Unicode, blank/text/corrupt,
   timeout/cancel), tst_IndexReset, tst_WelcomeSettings, tst_AiStatusPresentation.
   Verify the OCR language pack and helper are present.
2. Fresh real profile: one welcome after visible startup; Add folder/Later/X
   persist; reopen/reset/update and legacy DB/settings profile must not show
   it again. AI label stays ON/OFF through background processing, unavailable
   model displays correctly. No fake full coverage while index partial.
3. Separate synthetic baseline with known text and true blank images,
   multipage/rotated PDFs, Office docs, mixed Unicode paths. Verify text,
   no-text, corrupt error, and cancelled outcomes, no meaningless vectors.
   Compare extracted/OCR text with R5b, and rendered images pixel-for-pixel.
4. Mixed continuous OCR/native/embedding workload, with 4GB physical and
   16GB physical Windows when authorized. Monitor total process WS including
   OCR child helper(s), system available RAM/paging/CPU, and actual user
   interaction/query latency. Test under recent input and CPU saturation,
   then recovery; all three lanes must make progress under healthy idle.
   Verify existing work finishes safe steps, no new OCR under critical
   pressure, no new governed work under emergency or configured high-CPU
   threshold, and no cap on foreground search/manual OCR.
5. Reset during OCR CPU pause and BGE admission wait (must cancel wait, not
   deadlock), and during in-flight work, external WAL reader and competing
   writer. Reset after initial scan/backup/manual OCR if these operations
   are still active: explicit retry rather than unsafe wipe. Assert nine
   tables empty before rescan, original files/backups/settings intact,
   no stale callbacks, no false success. Test close/reopen during paused
   admission and actual long decoder (shutdown can wait for decoder).
6. Actual indexed-library exact/Boolean/meaning-based search, preview,
   metadata/duplicates, filename-only blank OCR, re-indexed document
   IDs, backup/restore and settings UI. Compare root-boundary checks.
7. No absolute CPU or RAM claims: admission caps simultaneous background
   compute and resident OCR documents, not OS total CPU, working set or
   per-file model/decoder allocation. Folder discovery/hash, model init,
   manual OCR/search and watcher-driven extraction are not governed by
   these permits; measure independently. Under pressure, already-loaded
   OCR inputs may remain resident until safe steps resume or cancellation.
   No forced thread termination; uninterruptible decoders can delay exit.
