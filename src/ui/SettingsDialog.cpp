// ============================================================
// SettingsDialog.cpp
// ============================================================

#include "SettingsDialog.h"
#include "../core/Constants.h"
#include "../database/FileRepository.h"
#include "../database/Database.h"
#include "../backup/BackupManager.h"
#include "../core/Config.h"
#include "../core/SystemProfile.h"
#include "../core/TierConfig.h"
#include "../ocr/WindowsOcrEngine.h"

#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QFormLayout>
#include <QTabWidget>
#include <QGroupBox>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QMessageBox>
#include <QPushButton>
#include <QLabel>
#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QListWidget>
#include <QSlider>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QDesktopServices>
#include <QUrl>
#include <QStandardPaths>
#include <QCheckBox>
#include <QLineEdit>
#include <QComboBox>
#include <QScrollArea>
#include <QScreen>
#include <QGuiApplication>
#include <sqlite3.h>

namespace DocuSearch {

// Role used to store the SavedSearches row id on each QListWidgetItem.
// We need the id so the Delete button can call repo_->deleteSearch(id).
static constexpr int kSearchIdRole = Qt::UserRole + 1;
// And the query text in a second role for display/edit.
static constexpr int kSearchQueryRole = Qt::UserRole + 2;

// Low-res screens (1366x768 laptops, small DPI-scaled windows) cannot fit
// the taller settings tabs; QTabWidget silently clips the overflow — the
// "crumbled buttons/text" report. Wrapping every page in a frameless,
// transparent QScrollArea lets the content breathe at ANY dialog size.
QWidget* wrapInScroll(QWidget* page) {
    auto* sa = new QScrollArea(page->parentWidget());
    sa->setWidgetResizable(true);
    sa->setFrameShape(QFrame::NoFrame);
    sa->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    sa->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    sa->viewport()->setAutoFillBackground(false);
    sa->setWidget(page);
    return sa;
}

SettingsDialog::SettingsDialog(const AppSettings& current,
                               FileRepository* repo,
                               Database* db,
                               QWidget* parent)
    : QDialog(parent), current_(current), repo_(repo), db_(db) {
    setWindowTitle("Settings - Docu-Search");
    // Size relative to the screen actually shown on: the old fixed
    // 780x640 minimum overflowed short displays and crushed the tab bar.
    const QRect scr = (screen()
        ? screen()->availableGeometry()
        : QGuiApplication::primaryScreen()->availableGeometry());
    setMinimumWidth(qMin(780, scr.width() - 48));
    setMinimumHeight(qMin(640, scr.height() - 96));
    resize(qBound(600, qMin(860, scr.width() - 64), 860),
           qBound(480, qMin(700, scr.height() - 110), 700));

    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(12, 12, 12, 12);
    outer->setSpacing(8);
    auto* tabs  = new QTabWidget(this);
    outer->addWidget(tabs);

    // -------- Indexing tab --------
    auto* indexingTab = new QWidget(this);
    auto* idxLay = new QVBoxLayout(indexingTab);
    idxLay->setContentsMargins(12, 12, 12, 12);
    idxLay->setSpacing(10);

    // Drives
    auto* drvBox = new QGroupBox("Indexed Drives / Folders", this);
    auto* drvLay = new QVBoxLayout(drvBox);
    drvLay->setSpacing(6);
    drivesList_ = new QListWidget(this);
    drivesList_->addItems(current_.indexedDrives);
    drivesList_->setMinimumHeight(80);
    drvLay->addWidget(drivesList_);
    auto* drvRow = new QHBoxLayout();
    drvRow->setSpacing(6);
    driveInput_ = new QLineEdit(this);
    driveInput_->setPlaceholderText("e.g., D:\\  (or click Browse...)");
    auto* browseBtn = new QPushButton("Browse...", this);
    browseBtn->setMinimumWidth(80);
    auto* addDrvBtn = new QPushButton("Add", this);
    addDrvBtn->setMinimumWidth(70);
    auto* rmDrvBtn  = new QPushButton("Remove", this);
    rmDrvBtn->setMinimumWidth(70);
    drvRow->addWidget(driveInput_, 1);
    drvRow->addWidget(browseBtn);
    drvRow->addWidget(addDrvBtn);
    drvRow->addWidget(rmDrvBtn);
    drvLay->addLayout(drvRow);
    idxLay->addWidget(drvBox);
    auto* refreshIndexBtn=new QPushButton("Refresh indexed folders now",this);
    refreshIndexBtn->setToolTip("Refresh the currently applied folder list. If indexing is active, refresh runs between batches.");
    idxLay->addWidget(refreshIndexBtn);
    connect(refreshIndexBtn,&QPushButton::clicked,this,[this] {emit refreshIndexRequested();});

    // Excludes
    auto* exBox = new QGroupBox("Excluded Folders", this);
    auto* exLay = new QVBoxLayout(exBox);
    exLay->setSpacing(6);
    excludesList_ = new QListWidget(this);
    excludesList_->addItems(current_.excludedFolders);
    excludesList_->setMinimumHeight(60);
    exLay->addWidget(excludesList_);
    auto* exRow = new QHBoxLayout();
    exRow->setSpacing(6);
    excludeInput_ = new QLineEdit(this);
    excludeInput_->setPlaceholderText("e.g., D:\\Movies");
    auto* browseExBtn = new QPushButton("Browse...", this);
    browseExBtn->setMinimumWidth(80);
    auto* addExBtn = new QPushButton("Add", this);
    addExBtn->setMinimumWidth(70);
    auto* rmExBtn  = new QPushButton("Remove", this);
    rmExBtn->setMinimumWidth(70);
    exRow->addWidget(excludeInput_, 1);
    exRow->addWidget(browseExBtn);
    exRow->addWidget(addExBtn);
    exRow->addWidget(rmExBtn);
    exLay->addLayout(exRow);
    idxLay->addWidget(exBox);

    // Excluded extensions
    auto* extBox = new QGroupBox("Excluded Extensions (in addition to defaults)", this);
    auto* extLay = new QVBoxLayout(extBox);
    extLay->setSpacing(6);
    excludedExtList_ = new QListWidget(this);
    excludedExtList_->addItems(current_.excludedExtensions);
    excludedExtList_->setMinimumHeight(60);
    extLay->addWidget(excludedExtList_);
    auto* extRow = new QHBoxLayout();
    extRow->setSpacing(6);
    extInput_ = new QLineEdit(this);
    extInput_->setPlaceholderText("e.g., iso");
    auto* addExtBtn = new QPushButton("Add", this);
    addExtBtn->setMinimumWidth(70);
    auto* rmExtBtn  = new QPushButton("Remove", this);
    rmExtBtn->setMinimumWidth(70);
    extRow->addWidget(extInput_, 1);
    extRow->addWidget(addExtBtn);
    extRow->addWidget(rmExtBtn);
    extLay->addLayout(extRow);
    idxLay->addWidget(extBox);

    idxLay->addStretch();
    tabs->addTab(wrapInScroll(indexingTab), "Indexing");

    // -------- Performance tab --------
    auto* perfTab = new QWidget(this);
    auto* perfLay = new QFormLayout(perfTab);
    perfLay->setVerticalSpacing(10);
    perfLay->setContentsMargins(4, 12, 4, 12);
    threadsSpin_ = new QSpinBox(this);
    threadsSpin_->setRange(1, 4);
    threadsSpin_->setValue(current_.maxWorkerThreads);
    // v1.7.11: this spinbox now REALLY sets the OCR worker pool size
    // (it was a placebo — the pool was hardcoded to 2 threads). The pool
    // is built once at startup, so be honest about when it applies.
    threadsSpin_->setToolTip(
        "Maximum OCR workers (1-4, limited by system resources).\n"
        "Takes effect the next time Docu-Search starts.");
    cpuTargetSpin_ = new QSpinBox(this);
    cpuTargetSpin_->setRange(5, 95);
    cpuTargetSpin_->setValue(current_.cpuTargetPct);
    cpuPauseSpin_ = new QSpinBox(this);
    cpuPauseSpin_->setRange(20, 99);
    cpuPauseSpin_->setValue(current_.cpuPauseThresholdPct);
    pauseOnHeavyCheck_ = new QCheckBox("Pause indexing when system CPU exceeds threshold", this);
    pauseOnHeavyCheck_->setChecked(current_.pauseOnHeavyLoad);
    // v1.7.11: lazyOcrCheck_ is created HIDDEN (same convention as
    // darkModeCheck_): its only consumer is the legacy Indexer subsystem,
    // which is disabled in this build — showing a checkbox that does
    // nothing erodes trust in the whole dialog. The field still
    // round-trips through result() so settings files keep it.
    lazyOcrCheck_ = new QCheckBox("Run OCR during re-indexing (not at search time)", this);
    lazyOcrCheck_->setChecked(current_.lazyOcrEnabled);
    lazyOcrCheck_->setVisible(false);
    hashFilesCheck_ = new QCheckBox(
        "Compute file fingerprints during scanning (speeds up duplicate detection)",
        this);
    // This is a PRE-COMPUTE switch, not a feature switch.
    // Detect Duplicates now fingerprints its candidates itself when a
    // stored hash is missing or out of date, so turning this off only
    // makes that check slower - it can no longer make it come back
    // empty. The old wording ("for duplicate detection") sent users
    // hunting for a setting that was never the reason duplicates were
    // being missed.
    hashFilesCheck_->setToolTip(
        "Fingerprints files while scanning so Detect Duplicates is faster."
        "\nTurning this off skips pre-computation; Detect Duplicates still "
        "fingerprints and verifies accessible candidate files.");
    hashFilesCheck_->setChecked(current_.hashLargeFiles);
    monitorCheck_ = new QCheckBox("Monitor indexed drives for live changes", this);
    monitorCheck_->setChecked(current_.monitorFileChanges);
    const bool liveAvailable=TierConfigManager::getConfig(SystemProfiler::instance()->tier()).enableLiveIndexing;
    monitorCheck_->setEnabled(liveAvailable);
    auto* refreshMode=new QLabel(liveAvailable
        ? "Live monitoring queues a background folder refresh when files change. Changes are grouped to limit disk work; periodic refresh also runs at startup and hourly."
        : "Low-memory mode: live monitoring is disabled. Folder changes are refreshed at startup and hourly between indexing batches. Use Refresh indexed folders now for an immediate request.",this);
    refreshMode->setWordWrap(true);

    perfLay->addRow("Worker threads", threadsSpin_);
    perfLay->addRow("Target CPU %", cpuTargetSpin_);
    perfLay->addRow("Pause threshold %", cpuPauseSpin_);
    perfLay->addRow("", pauseOnHeavyCheck_);
    perfLay->addRow("", hashFilesCheck_);
    perfLay->addRow("", monitorCheck_);
    perfLay->addRow("",refreshMode);
    tabs->addTab(wrapInScroll(perfTab), "Performance");

    // -------- OCR tab -------- REMOVED.
    // The OCR tab was info-only (just described Windows.Media.Ocr +
    // listed languages). The status bar already shows OCR status with
    // a click-for-info indicator. No hidden QWidgets are allocated —
    // the AppSettings.tessdataPath and
    // .ocrLanguage fields are preserved verbatim from `current_` in result()
    // so legacy settings files don't lose data on round-trip.

    // -------- Limits tab -------- REMOVED.
    // The Limits tab was read-only info (extraction/OCR/database caps).
    // Users can't change these from the UI — they're compile-time constants.
    // Removed to keep the Settings dialog focused on actionable settings.

    // -------- Appearance tab removed --------
    // Theme toggle is now a compact button in the status bar (🌙/☀).
    // darkModeCheck_ still created (hidden) for settings I/O compatibility.
    darkModeCheck_ = new QCheckBox(this);
    darkModeCheck_->setVisible(false);
    darkModeCheck_->setChecked(current_.darkMode);

    // -------- Semantic Search tab --------
    // Shows BGE model status, embedding count, and search parameters.
    auto* semTab = new QWidget(this);
    auto* semLay = new QVBoxLayout(semTab);
    semLay->setSpacing(10);

    // Model status group
    auto* modelGroup = new QGroupBox("AI Model", this);
    auto* modelLay = new QVBoxLayout(modelGroup);

    // Check model in multiple possible locations (matching MainWindow logic).
    const QString exeDir = QCoreApplication::applicationDirPath();
    const QString appData = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    const QStringList modelCandidates = {
        exeDir + "/models/bge-small-en-v1.5/model.onnx",
        exeDir + "/bge-small-en-v1.5/model.onnx",
        appData + "/models/bge-small-en-v1.5/model.onnx",
        appData + "/bge-small-en-v1.5/model.onnx",
    };
    bool modelExists = false;
    QString modelPath;
    for (const auto& candidate : modelCandidates) {
        if (QFileInfo::exists(candidate)) {
            modelExists = true;
            modelPath = candidate;
            break;
        }
    }

    auto* modelStatusLbl = new QLabel(
        modelExists
            ? QString("Status: <b>✓ Ready</b><br>Path: %1").arg(modelPath)
            : QString("Status: <b>Not found</b><br>"
                      "Searched:<br>"
                      "<code>%1/models/bge-small-en-v1.5/model.onnx</code><br>"
                      "<code>%1/bge-small-en-v1.5/model.onnx</code><br>"
                      "<code>%2/models/bge-small-en-v1.5/model.onnx</code><br><br>"
                      "Use the portable ZIP which includes the model pre-bundled.")
                      .arg(exeDir, appData),
        this);
    modelStatusLbl->setTextFormat(Qt::RichText);
    modelStatusLbl->setWordWrap(true);
    modelLay->addWidget(modelStatusLbl);

    auto* dlBtn = new QPushButton("Open Model Download Page", this);
    connect(dlBtn, &QPushButton::clicked, []() {
        QDesktopServices::openUrl(QUrl(
            "https://huggingface.co/BAAI/bge-small-en-v1.5"));
    });
    modelLay->addWidget(dlBtn);
    semLay->addWidget(modelGroup);

    // Search parameters group
    auto* searchGroup = new QGroupBox("Search Settings", this);
    auto* searchLay = new QVBoxLayout(searchGroup);

    // Read current AI settings from SemanticSettings table so sliders
    // show the actual current values, not hardcoded defaults.
    // (threshVal fallback 45 = the engine default, m_threshold.)
    int weightVal = 30, threshVal = 45, topkVal = 20;
    if (db_) {
        sqlite3* raw = db_->raw();
        if (raw) {
            sqlite3_stmt* s = nullptr;
            if (sqlite3_prepare_v2(raw,
                "SELECT key, value FROM SemanticSettings;", -1, &s, nullptr) == SQLITE_OK) {
                while (sqlite3_step(s) == SQLITE_ROW) {
                    const char* key = reinterpret_cast<const char*>(sqlite3_column_text(s, 0));
                    const char* val = reinterpret_cast<const char*>(sqlite3_column_text(s, 1));
                    if (!key || !val) continue;
                    QString k = QString::fromUtf8(key);
                    QString v = QString::fromUtf8(val);
                    if (k == "semantic_weight") weightVal = qRound(v.toFloat() * 100);
                    else if (k == "similarity_threshold") threshVal = qRound(v.toFloat() * 100);
                    else if (k == "top_k") topkVal = v.toInt();
                }
                sqlite3_finalize(s);
            }
        }
    }

    auto* weightLbl = new QLabel(QString("AI additions: %1% (0% = keyword only)").arg(weightVal),this);
    searchLay->addWidget(weightLbl);
    auto* weightSlider=new QSlider(Qt::Horizontal,this);
    weightSlider->setRange(0,100); weightSlider->setValue(weightVal);
    weightSlider->setToolTip("Controls how many AI-only matches can be added. Keyword result order is preserved.");
    searchLay->addWidget(weightSlider);
    auto* threshLbl=new QLabel(QString("Minimum similarity: %1%").arg(threshVal),this);
    searchLay->addWidget(threshLbl);
    auto* threshSlider=new QSlider(Qt::Horizontal,this);
    threshSlider->setRange(0,100);threshSlider->setValue(threshVal);
    threshSlider->setToolTip("Candidate similarity threshold. Additional relevance checks still apply to AI-only matches.");
    searchLay->addWidget(threshSlider);
    auto* topkLbl=new QLabel("Maximum AI Results",this);
    searchLay->addWidget(topkLbl);
    auto* topkSpin=new QSpinBox(this);
    topkSpin->setRange(5,100);topkSpin->setValue(topkVal);
    searchLay->addWidget(topkSpin);
    auto* liveNote=new QLabel("AI search controls are saved immediately when changed.",this);
    liveNote->setWordWrap(true);searchLay->addWidget(liveNote);

    const auto persist=[this](const char* key,const QString& value) {
        if (!db_ || !db_->raw()) return false;
        sqlite3_stmt* st=nullptr;
        if (sqlite3_prepare_v2(db_->raw(),
            "INSERT INTO SemanticSettings(key,value) VALUES(?1,?2) ON CONFLICT(key) DO UPDATE SET value=excluded.value",
            -1,&st,nullptr)!=SQLITE_OK) {sqlite3_finalize(st);return false;}
        const auto bytes=value.toUtf8();
        sqlite3_bind_text(st,1,key,-1,SQLITE_TRANSIENT);
        sqlite3_bind_text(st,2,bytes.constData(),-1,SQLITE_TRANSIENT);
        const bool ok=sqlite3_step(st)==SQLITE_DONE;
        sqlite3_finalize(st);return ok;
    };
    connect(weightSlider,&QSlider::valueChanged,this,
        [this,persist,weightSlider,weightLbl,previous=weightSlider->value()](int value) mutable {
            if (!persist("semantic_weight",QString::number(value/100.0,'f',2))) {
                const QSignalBlocker blocker(weightSlider);weightSlider->setValue(previous);
                QMessageBox::warning(this,"AI Settings","Could not save the AI additions setting.");return;
            }
            previous=value;weightLbl->setText(QString("AI additions: %1% (0% = keyword only)").arg(value));
            emit aiWeightChanged(value/100.0f);
        });
    connect(threshSlider,&QSlider::valueChanged,this,
        [this,persist,threshSlider,threshLbl,previous=threshSlider->value()](int value) mutable {
            if (!persist("similarity_threshold",QString::number(value/100.0,'f',2))) {
                const QSignalBlocker blocker(threshSlider);threshSlider->setValue(previous);
                QMessageBox::warning(this,"AI Settings","Could not save the similarity setting.");return;
            }
            previous=value;threshLbl->setText(QString("Minimum similarity: %1%").arg(value));
            emit aiThresholdChanged(value/100.0f);
        });
    connect(topkSpin,qOverload<int>(&QSpinBox::valueChanged),this,
        [this,persist,topkSpin,previous=topkSpin->value()](int value) mutable {
            if (!persist("top_k",QString::number(value))) {
                const QSignalBlocker blocker(topkSpin);topkSpin->setValue(previous);
                QMessageBox::warning(this,"AI Settings","Could not save the result limit.");return;
            }
            previous=value;emit aiTopKChanged(value);
        });

    semLay->addWidget(searchGroup);

    // Embedding status group
    auto* embGroup = new QGroupBox("AI Status", this);
    auto* embLay = new QVBoxLayout(embGroup);
    auto* embLbl = new QLabel(
        "Embeddings are generated automatically when documents are extracted.\n"
        "If you enabled semantic search AFTER documents were already indexed,\n"
        "click the button below to backfill embeddings for all existing documents.\n\n"
        "Check the AI tooltip and the Embedded count for progress.", this);
    embLbl->setWordWrap(true);
    embLay->addWidget(embLbl);

    auto* embedAllBtn = new QPushButton("Generate AI Embeddings for All Documents", this);
    embedAllBtn->setToolTip(
        "Build AI embeddings for every indexed document that is missing one.\n"
        "Runs in the background; see the AI tooltip and Embedded count.");
    embLay->addWidget(embedAllBtn);

    // Wire up the "Embed All" button to a signal that MainWindow will handle.
    connect(embedAllBtn, &QPushButton::clicked, this, [this]() {
        // Emit a signal that MainWindow connects to.
        // We use a dynamic property + emit pattern since SettingsDialog
        // doesn't have a direct reference to BgeService.
        emit embedAllRequested();
    });

    // ---- Rebuild (full-quality re-embed) --------------------------------
    // Embeddings produced before the v1.6.6 tokenizer fix were computed
    // from text truncated at 128 tokens. This button clears every stored
    // embedding and lets the standard backfill recompute them from the
    // full document text (up to 512 tokens), sharpening AI results.
    auto* rebuildNote = new QLabel(
        "Embeddings created by older Docu-Search versions were computed\n"
        "from only the first ~500 characters of each document. Rebuilding\n"
        "rebuilds each document embedding and up to 50 overlapping text chunks.\n"
        "Keyword search is not affected during the rebuild.", this);
    rebuildNote->setWordWrap(true);
    embLay->addWidget(rebuildNote);

    auto* rebuildBtn = new QPushButton("Rebuild All AI Embeddings", this);
    rebuildBtn->setToolTip(
        "Deletes ALL stored AI embeddings and regenerates them from the\n"
        "indexed text, within the model and chunk limits. Use after upgrading,\n"
        "or whenever AI results feel imprecise. See the AI tooltip and Embedded count; large libraries take a while.");
    embLay->addWidget(rebuildBtn);

    connect(rebuildBtn, &QPushButton::clicked, this, [this]() {
        const auto answer = QMessageBox::question(
            this, "Rebuild AI Embeddings",
            "Delete ALL existing AI embeddings and rebuild them from the\n"
            "indexed text (up to 50 chunks per file)?\n\n"
            "  - AI (semantic) results return gradually as the rebuild\n"
            "    progresses; keyword search is not affected.\n"
            "  - Large libraries can take from minutes to a few hours.\n"
            "  - Check the AI tooltip and Embedded count for progress.\n\n"
            "Continue?",
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (answer != QMessageBox::Yes) return;
        emit rebuildEmbeddingsRequested();
    });

    semLay->addWidget(embGroup);

    semLay->addStretch();
    tabs->addTab(wrapInScroll(semTab), "AI Search");

    // -------- Saved searches tab --------
    auto* savTab = new QWidget(this);
    auto* savLay = new QVBoxLayout(savTab);
    savLay->setSpacing(10);
    savedList_ = new QListWidget(this);
    savedList_->setSelectionMode(QAbstractItemView::SingleSelection);
    savLay->addWidget(new QLabel("Existing saved searches:", this));
    savLay->addWidget(savedList_);
    auto* savForm = new QFormLayout();
    savedNameEdit_  = new QLineEdit(this);
    savedNameEdit_->setPlaceholderText("e.g., Invoices 2024");
    savedQueryEdit_ = new QLineEdit(this);
    savedQueryEdit_->setPlaceholderText("e.g., invoice type:pdf date:>2024-01-01");
    savForm->addRow("Name",  savedNameEdit_);
    savForm->addRow("Query", savedQueryEdit_);
    savLay->addLayout(savForm);
    auto* savRow = new QHBoxLayout();
    auto* addSavBtn = new QPushButton("Save", this);
    auto* rmSavBtn  = new QPushButton("Delete Selected", this);
    savRow->addWidget(addSavBtn);
    savRow->addWidget(rmSavBtn);
    savRow->addStretch();
    savLay->addLayout(savRow);
    savLay->addWidget(new QLabel(
        "Tip: saving a search with an existing name will overwrite it.", this));
    tabs->addTab(wrapInScroll(savTab), "Saved Searches");

    // -------- Backup / Restore tab --------
    auto* bkTab = new QWidget(this);
    auto* bkLay = new QVBoxLayout(bkTab);
    bkLay->setSpacing(10);
    auto* bkHelp = new QLabel(
        "Back up the search index (database file) to a .zip archive.\n"
        "Restore will overwrite your current database - the app must "
        "restart afterwards.", this);
    bkHelp->setWordWrap(true);
    bkLay->addWidget(bkHelp);
    auto* backupBtn = new QPushButton("Backup Now...", this);
    auto* restoreBtn = new QPushButton("Restore from File...", this);
    auto* vacuumBtn  = new QPushButton("Vacuum Database (compact)", this);
    // v1.7.10: clean-slate reset requested by the user — delete the whole
    // index database and rebuild it from the configured folders.
    auto* removeDbBtn = new QPushButton("Remove Database (Reset)...", this);
    removeDbBtn->setToolTip(
        "Clears the search index and starts fresh (preferences kept).\n"
        "Your files on disk are NOT touched - only the index.\n"
        "The configured folders are re-scanned automatically.");
    bkLay->addWidget(backupBtn);
    bkLay->addWidget(restoreBtn);
    bkLay->addWidget(vacuumBtn);
    bkLay->addSpacing(14);
    bkLay->addWidget(removeDbBtn);
    bkLay->addStretch();
    tabs->addTab(wrapInScroll(bkTab), "Backup & Restore");

    // -------- Buttons --------
    auto* btns = new QDialogButtonBox(
        QDialogButtonBox::Ok | QDialogButtonBox::Apply | QDialogButtonBox::Cancel,
        this);
    outer->addWidget(btns);
    connect(btns, &QDialogButtonBox::accepted, this, [this] { emit settingsCommitRequested(result()); });
    connect(btns, &QDialogButtonBox::rejected, this, &QDialog::reject);
    // Apply button: emit settingsApplied so MainWindow can persist +
    // live-apply the new settings without closing the dialog.
    if (auto* applyBtn = btns->button(QDialogButtonBox::Apply)) {
        connect(applyBtn, &QPushButton::clicked, this, &SettingsDialog::onApply);
    }

    // Wire up actions
    connect(browseBtn, &QPushButton::clicked, this, [this]{
        const QString d = QFileDialog::getExistingDirectory(this, "Choose folder");
        if (!d.isEmpty()) driveInput_->setText(d);
    });
    connect(browseExBtn, &QPushButton::clicked, this, [this]{
        const QString d = QFileDialog::getExistingDirectory(this, "Choose folder");
        if (!d.isEmpty()) excludeInput_->setText(d);
    });
    connect(addDrvBtn, &QPushButton::clicked, this, &SettingsDialog::onAddDrive);
    connect(rmDrvBtn,  &QPushButton::clicked, this, &SettingsDialog::onRemoveDrive);
    connect(addExBtn,  &QPushButton::clicked, this, &SettingsDialog::onAddExclude);
    connect(rmExBtn,   &QPushButton::clicked, this, &SettingsDialog::onRemoveExclude);
    connect(addExtBtn, &QPushButton::clicked, this, &SettingsDialog::onAddExcludedExt);
    connect(rmExtBtn,  &QPushButton::clicked, this, &SettingsDialog::onRemoveExcludedExt);
    connect(addSavBtn, &QPushButton::clicked, this, &SettingsDialog::onSaveSearch);
    connect(rmSavBtn,  &QPushButton::clicked, this, &SettingsDialog::onDeleteSearch);
    connect(backupBtn, &QPushButton::clicked, this, &SettingsDialog::onBackupNow);
    connect(restoreBtn,&QPushButton::clicked, this, &SettingsDialog::onRestoreNow);
    connect(vacuumBtn, &QPushButton::clicked, this, &SettingsDialog::onVacuumDb);
    connect(removeDbBtn, &QPushButton::clicked, this, &SettingsDialog::onRemoveDbNow);

    // Clicking a saved search loads it into the name/query editors so
    // the user can edit it (saving with the same name overwrites).
    connect(savedList_, &QListWidget::itemClicked, this, [this](QListWidgetItem* item){
        savedNameEdit_->setText(item->text());
        savedQueryEdit_->setText(item->data(kSearchQueryRole).toString());
    });

    populateSavedSearches();
}

void SettingsDialog::populateSavedSearches() {
    savedList_->clear();
    if (!repo_) {
        // No repository (e.g., running in a unit test). Show nothing.
        return;
    }
    // repo_->savedSearches() returns QList<{id, name}>. We pull the
    // query for each via savedSearchQuery(id) so the user can re-edit.
    auto list = repo_->savedSearches();
    for (const auto& p : list) {
        const qint64 id = p.first;
        const QString& name = p.second;
        const QString query = repo_->savedSearchQuery(id);
        auto* item = new QListWidgetItem(name);
        item->setData(kSearchIdRole,    id);
        item->setData(kSearchQueryRole, query);
        // Tooltip shows the query so the user can preview without clicking.
        item->setToolTip(query.isEmpty() ? QStringLiteral("No query stored")
                                          : query);
        savedList_->addItem(item);
    }
}

AppSettings SettingsDialog::result() const {
    AppSettings s = current_;
    s.indexedDrives.clear();
    for (int i = 0; i < drivesList_->count(); ++i)
        s.indexedDrives << drivesList_->item(i)->text();
    s.excludedFolders.clear();
    for (int i = 0; i < excludesList_->count(); ++i)
        s.excludedFolders << excludesList_->item(i)->text();
    s.excludedExtensions.clear();
    for (int i = 0; i < excludedExtList_->count(); ++i)
        s.excludedExtensions << excludedExtList_->item(i)->text();

    s.maxWorkerThreads     = threadsSpin_->value();
    s.cpuTargetPct         = cpuTargetSpin_->value();
    s.cpuPauseThresholdPct = cpuPauseSpin_->value();
    s.pauseOnHeavyLoad     = pauseOnHeavyCheck_->isChecked();
    s.lazyOcrEnabled       = lazyOcrCheck_->isChecked();
    s.hashLargeFiles       = hashFilesCheck_->isChecked();
    s.monitorFileChanges   = monitorCheck_->isChecked();
    s.tessdataPath         = current_.tessdataPath;  // legacy field preserved (OCR tab removed)
    s.ocrLanguage          = current_.ocrLanguage;   // legacy field preserved (OCR tab removed)
    s.darkMode             = darkModeCheck_->isChecked();
    return s;
}

void SettingsDialog::onAddDrive() {
    const QString t = driveInput_->text().trimmed();
    if (t.isEmpty()) return;
    if (drivesList_->findItems(t, Qt::MatchExactly).isEmpty())
        drivesList_->addItem(t);
    driveInput_->clear();
}

void SettingsDialog::onRemoveDrive() {
    auto* cur = drivesList_->currentItem();
    if (cur) delete cur;
}

void SettingsDialog::onAddExclude() {
    const QString t = excludeInput_->text().trimmed();
    if (t.isEmpty()) return;
    if (excludesList_->findItems(t, Qt::MatchExactly).isEmpty())
        excludesList_->addItem(t);
    excludeInput_->clear();
}

void SettingsDialog::onRemoveExclude() {
    auto* cur = excludesList_->currentItem();
    if (cur) delete cur;
}

void SettingsDialog::onAddExcludedExt() {
    QString t = extInput_->text().trimmed().toLower();
    if (t.startsWith('.')) t = t.mid(1);
    if (t.isEmpty()) return;
    if (excludedExtList_->findItems(t, Qt::MatchExactly).isEmpty())
        excludedExtList_->addItem(t);
    extInput_->clear();
}

void SettingsDialog::onRemoveExcludedExt() {
    auto* cur = excludedExtList_->currentItem();
    if (cur) delete cur;
}

void SettingsDialog::onSaveSearch() {
    const QString name = savedNameEdit_->text().trimmed();
    const QString query = savedQueryEdit_->text().trimmed();
    if (name.isEmpty()) {
        QMessageBox::warning(this, "Save Search",
            "Please enter a name for this saved search.");
        return;
    }
    if (query.isEmpty()) {
        QMessageBox::warning(this, "Save Search",
            "Please enter a search query to save.");
        return;
    }
    if (!repo_) {
        QMessageBox::warning(this, "Save Search",
            "Database is not available - changes cannot be saved.");
        return;
    }
    // saveSearch uses INSERT ... ON CONFLICT(search_name) DO UPDATE,
    // so saving with an existing name will overwrite the previous query.
    const qint64 id = repo_->saveSearch(name, query);
    if (id == 0) {
        QMessageBox::warning(this, "Save Search",
            "Failed to save the search to the database.");
        return;
    }
    // Refresh the list from the DB so the new/updated entry appears
    // with the correct id and tooltip.
    populateSavedSearches();
    // Select the just-saved entry so the user gets visual feedback.
    const auto matches = savedList_->findItems(name, Qt::MatchExactly);
    if (!matches.isEmpty()) {
        savedList_->setCurrentItem(matches.first());
    }
    savedNameEdit_->clear();
    savedQueryEdit_->clear();
}

void SettingsDialog::onDeleteSearch() {
    auto* cur = savedList_->currentItem();
    if (!cur) {
        QMessageBox::information(this, "Delete Search",
            "Select a saved search to delete first.");
        return;
    }
    const QString name = cur->text();
    const auto rc = QMessageBox::question(
        this, "Delete Search",
        QStringLiteral("Delete saved search \"%1\"?").arg(name),
        QMessageBox::Yes | QMessageBox::No);
    if (rc != QMessageBox::Yes) return;

    const qint64 id = cur->data(kSearchIdRole).toLongLong();
    if (!repo_ || id<=0 || !repo_->deleteSearch(id)) {
        QMessageBox::warning(this,"Delete Search","The saved search could not be deleted.");
        return;
    }
    populateSavedSearches();
}

void SettingsDialog::onApply() {
    // Emit the signal so MainWindow can persist + live-apply.
    // MainWindow is responsible for calling saveSettings(), applyTheme(),
    // updateIndexStats(), etc., and for showing a status-bar message.
    emit settingsApplied(result());
}

void SettingsDialog::onBackupNow() {
    const QString path = QFileDialog::getExistingDirectory(this, "Backup destination");
    if (path.isEmpty()) return;

    BackupManager bm;
    const QString out = bm.backup(Config::instance().dbPath(), path);
    if (!out.isEmpty())
        QMessageBox::information(this, "Backup",
            "Backup created:\n" + out);
    else
        QMessageBox::warning(this, "Backup",
            "Backup failed. Check that the database is not in use and "
            "that you have write permission to the destination folder.");
}

void SettingsDialog::onRestoreNow() {
    const QString path = QFileDialog::getOpenFileName(this, "Restore from",
        QString(), "Zip files (*.zip)");
    if (path.isEmpty()) return;
    QMessageBox::StandardButton rc = QMessageBox::question(
        this, "Restore",
        "Restoring will replace the current index, saved searches, tags, notes and AI settings.\n"
        "Your files and configured folders are not changed.\n\n"
        "Continue?",
        QMessageBox::Yes | QMessageBox::No);
    if (rc != QMessageBox::Yes) return;

    // MainWindow owns the writer barrier and transaction. It closes this
    // dialog only on success, so failure can be retried.
    emit restoreRequested(path);
}

void SettingsDialog::onVacuumDb() {
    if (!repo_) {
        QMessageBox::warning(this, "Vacuum",
            "Database is not available - cannot vacuum.");
        return;
    }
    // VACUUM can take a few seconds on large databases. We don't run it
    // in a background thread here because:
    //   1. The SQLite C API requires that VACUUM runs on the same
    //      connection that owns the database, and our Database object
    //      is not thread-safe for DDL.
    //   2. For a typical user database (<100 MB) VACUUM completes in
    //      under 2 seconds, which is acceptable for a modal dialog.
    setEnabled(false);
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const bool ok = repo_->vacuum();
    QApplication::restoreOverrideCursor();
    setEnabled(true);
    if (ok) {
        QMessageBox::information(this, "Vacuum",
            "Database vacuumed successfully.\n"
            "Unused space has been reclaimed.");
    } else {
        QMessageBox::warning(this, "Vacuum",
            "Vacuum failed. The database may be in use by another "
            "operation - try again later.");
    }
}

// v1.7.10: clean-slate reset. Double-confirm, then hand the actual
// removal to MainWindow (it owns the Database object, the OCR pool and
// the extraction session — the dialog must not touch them).
void SettingsDialog::onRemoveDbNow() {
    const auto ret = QMessageBox::warning(
        this, QStringLiteral("Remove Database"),
        QStringLiteral(
            "This clears the ENTIRE search index:\n\n"
            "  • every indexed file entry, extracted text and AI embedding\n"
            "  • tags, notes and saved searches\n\n"
            "Your files on disk are NOT touched — only the index. The "
            "configured folders are re-scanned automatically afterwards. Preferences and backups are kept.\n\n"
            "Remove the database and rebuild the index from scratch?"),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (ret != QMessageBox::Yes) return;

    // MainWindow closes this dialog only after the reset commits.
    emit removeDatabaseRequested();
}

} // namespace DocuSearch
