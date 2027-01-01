# Docu-Search
### Your documents, easy to find — Version 1.8

Docu-Search helps you find files and the words inside them on your Windows
computer. Choose the folders you want to search; the app creates a local
search index and works in the background.

## 1. Quick start

1. Open Docu-Search and choose **Add Folder**. Select an ordinary folder or
   drive containing your documents.
2. Let Docu-Search discover your files. You can begin searching file names
   as soon as they appear.
3. Type a search in the top search box and select **Search** or press Enter.
4. Select a result to see its preview and metadata. Double-click a result
   to open the original file in its associated Windows application.

The first welcome message explains these three stages:

| Stage | What happens |
|---|---|
| **Indexing — usually fast** | Supported files and their names are discovered first. Large folders take longer. |
| **File-name search — works as files appear** | Find names without waiting for every document to be read. |
| **Extraction + OCR + AI — takes time** | Docu-Search extracts text, attempts OCR on scans/images and builds local AI embeddings when available and enabled. |

**Extracted** counts current indexed files with readable text; **Embedded**
counts current files with usable AI vectors. The lower status describes the
current processing batch and pending files, not a second extraction of
completed files. You can continue
using your computer while background work runs. Allow processing to finish
for the fullest search coverage. Closing Docu-Search saves the index;
background work resumes when you reopen it.

### What files can be indexed?

- **Documents:** PDF, DOC, DOCX, XLS, XLSX, XLSM, PPT and PPTX.
- **Images:** JPG/JPEG, PNG, TIF/TIFF, BMP, GIF and WebP.

These extensions are included in file discovery. Content extraction and
preview depend on the format and readable content. Older binary Office
formats, protected files, corrupted documents, very large images and scans
with no readable text may be searchable by name only. Text, CSV, archives,
installers and other unsupported file types are not indexed.

## 2. Find the right document

Start with a distinctive word, reference number or phrase from the document.
Try a longer part of a word when a short abbreviation produces too many
matches. Very short terms are less useful for searching inside documents.

| Example | Use it to find |
|---|---|
| `bridge inspection` | Documents matching both meaningful words. |
| `"bridge inspection"` | The phrase together. |
| `inspec` | A distinctive part of a word or file name. |
| `rail*` | A word beginning with “rail”. |
| `bridge AND inspection` | Both terms. |
| `bridge OR culvert` | Either term. |
| `inspection NOT draft` | Inspection matches excluding draft. |
| `inspection -draft` | The same exclusion in shorter form. |

Use uppercase **AND**, **OR** or **NOT** between terms. A negative-only query
needs a positive term first. Quoted phrases and filters follow the available
indexed content; an encrypted or unprocessed document may not match its text.

### Narrow results using filters

Filters can be used alone or together with search words.

| Example | What it restricts |
|---|---|
| `type:pdf` | PDF files. Use `type:docx`, `type:xlsx` or `type:pptx` for those formats. |
| `folder:"Project Reports"` | Paths containing “Project Reports”. |
| `date:2026` | Files modified during 2026. |
| `date:2026-08-15` | Files modified on that date. |
| `size:>10MB` | Files at least 10 MB. |
| `size:1MB-10MB` | Files in that size range. |
| `is:favorite` | Files marked as favorites. |
| `tag:Urgent` | Files tagged “Urgent”. |
| `is:ocr` | Files with completed, text-producing OCR. |
| `is:needs-ocr` | Files identified as needing OCR. |

For example, `inspection type:pdf date:2026` combines a content/name search
with file-type and modified-year filters. Quote multi-word folder names and
tags as needed.

### Keyword search and AI Search

Keyword results are shown first. With AI enabled and its model available,
Docu-Search also searches the local embeddings for related content. Eligible
AI-only results appear after the keyword results; AI does not change existing
keyword order.

An embedding similarity percentage is a model score, not proof of relevance.
Additional relevance safeguards limit weak or unrelated AI matches. A query
can have a high-scoring candidate but no additional accepted result. Explicit
Boolean searches retain their keyword/filter meaning without AI expansion.
The **AI Search** settings let you adjust the minimum similarity and limit
additional results; stronger safeguards can still exclude candidates.

The bundled AI model is intended primarily for English text. Meaning-based
retrieval can miss relevant files or produce related-but-not-exact matches.
Use exact words, a phrase or a filter when precision matters. You can turn
AI search off and continue using keyword search.

## 3. Preview and organize

Select a result to display its available preview and the side metadata panel.
The panel shows file name, location, format, size, dates and indexing details.
Drag the divider to give the panel more space; text can be selected and copied.
A prefix hash shown for a large file is a fingerprint, not a full-file checksum.

Use **+ Add Tag** and the notes area to organize documents without changing
their contents. Mark frequently used files as favorites. Save a useful query
in **Settings > Saved Searches**, then select it from the saved-search list
near the top search box. Saved searches run against the current index; they
do not make copies of files.

The preview is for finding and inspecting information, not editing documents
or reproducing every Office layout. Open the original file for a full editing
or viewing experience.

### Keep the library current

Use **Settings > Indexing** to add or remove indexed folders and set exclusions.
Select **Refresh indexed folders now** to request an immediate reconciliation.
The app also refreshes folders at startup and periodically. On supported
hardware, live monitoring groups file-change notifications into background
refreshes; low-memory mode relies on periodic/manual refresh.

Removing a folder from the index does not delete the original documents.
Docu-Search avoids symbolic links and junctions during indexing. If an expected
file is absent, confirm its real location, supported extension and exclusions,
then refresh the indexed folders.

## 4. Find duplicates safely

Open **Duplicates** and wait for the check. Docu-Search groups accessible files
and verifies exact file content before reporting duplicate copies. A match
does not mean every copy is unnecessary.

Review each group and keep the copy you want. If you choose to move copies,
Docu-Search offers the **Recycle Bin (restorable)** or a folder you select, so
you can keep a recoverable copy. Verify your selection and destination before
confirmation. The app rechecks file identity/content before acting; a file
changed or removed during the process may be skipped. Nothing is automatically
deleted just because a scan found duplicates.

For critical documents, retain a separate backup before moving any copies.

## 5. Settings at a glance

| Tab | What you can do |
|---|---|
| **Indexing** | Choose indexed folders, excluded folders/extensions and request a folder refresh. |
| **Performance** | Adjust worker threads, target system CPU and pause threshold; control hashing and supported live monitoring. |
| **AI Search** | Change AI additions, minimum similarity, maximum AI results and view AI status. Generate or rebuild embeddings when needed. |
| **Saved Searches** | Save and delete frequently used queries. |
| **Backup & Restore** | Back up, restore, compact or reset the search index. |

Use **Apply** or **OK** for normal preference changes. AI search controls
save immediately, as indicated on their settings page. Open **Stats** for
indexing progress, OCR/AI activity and system-resource information.

### Back up before resetting

- **Backup Now...** creates a local ZIP of the search index. This may contain
  extracted document text, paths, tags and notes. Keep it private. It is
  **not** a backup of original documents.
- **Restore from File...** replaces the current search index with the selected
  backup, then the app restarts as required. Use a trusted backup from your
  own library; save the current index first if you wish to preserve it.
- **Vacuum Database (compact)** compacts the index.
- **Remove Database (Reset)...** clears the index and its saved searches,
  tags, notes and derived search data, while leaving preferences and original
  files on disk. The configured folders are re-scanned. Back up first. If a
folder scan, duplicate scan, backup or manual OCR is still running, wait for
that operation to finish before retrying Reset. Stop Extracting stops text
extraction/OCR, not the folder scan. A refused reset leaves the index unchanged.

## 6. OCR, performance and privacy

OCR uses Windows optical character recognition to read scanned PDF pages and
supported images. Recognition quality varies with scan clarity, orientation,
language support and file size. If OCR recognizes no readable text, the file
may still be searchable by name. Protected PDFs and oversized or malformed
files can be skipped or fail without making the original file unsafe.

Use Windows **Settings > Time & language > Language & region** to check
whether the relevant OCR language feature is installed. Names of Windows
controls vary by version.

Background indexing, OCR and AI embedding take time and use computer
resources. On lower-memory systems Docu-Search limits workers, yields to
foreground work and may pause background processing when system CPU or RAM
pressure is high. The system RAM available indicator measures the entire
computer, not just this app. **Stats** shows current activity. You can continue
keyword search while background processing is paused. Give large libraries
time and avoid unnecessary rebuilding of embeddings.

Document indexing, OCR and AI search are designed to operate locally. No cloud
account is needed for search, and the app does not upload your document
contents for ordinary indexing or AI search. Your index and backups contain
local information derived from your files; protect those files as you would
the documents themselves.

## 7. If something is not right

| Problem | Try this |
|---|---|
| A file appears by name but not its contents | Wait for the Extracted count to progress, check readability and OCR needs; search a distinctive filename. |
| No new AI results | Check that AI is ON and the model is available. Allow embeddings to finish. A high similarity can still fail a relevance safeguard; use precise keyword searches. |
| A file moved or disappeared | Use **Settings > Indexing > Refresh indexed folders now** and allow reconciliation to finish. Check the original location. |
| OCR is slow or finds nothing | Confirm the Windows OCR language feature and scan quality. Large/no-text/protected files may not yield searchable content. |
| The computer is busy | Open **Stats** and allow background work to slow or pause. Reduce worker threads or CPU target in **Performance** if needed. |
| Backup or restore fails | Select a writable backup location, ensure the archive is valid, and retain the previous index until the restore is confirmed. |
| Duplicate results are incomplete | Let indexing and fingerprint checks complete; inaccessible files cannot be verified. Re-run Duplicates after changes. |

To see this guide again, open **Help > Open Full Guide**.

*Docu-Search 1.8 — Find the document you need, without sending it to a cloud service.*

## Licences and source

Docu-Search uses the Qt Toolkit 6.10.3 under LGPLv3. The full GPLv3, LGPLv3, BSD application licence and third-party notices are included in the application folder. See THIRD-PARTY-NOTICES.md, licenses and docs/LGPL-SOURCE-AND-RELINK.md. The corresponding app source and compatible-library rebuild instructions preserve your applicable open-source rights.
