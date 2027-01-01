// ============================================================
// BackupManager.cpp
// ============================================================
//
// v1.7.23 hardening pass (audit B2, docs/AUDIT-2026-09-09.md):
//  - compressor exit codes and output size are verified (a finished
//    QProcess is not a successful archive);
//  - restore() expands into a same-volume temp dir, validates the
//    SQLite header, then copies transactionally - a failed restore can no
//    longer destroy the live database and reopen a blank, schema-less
//    file;
//  - PowerShell paths are single-quote-escaped (an apostrophe in a
//    user or folder name used to truncate the command);
//  - compressor timeouts scale with payload size (30 s flat failed on
//    multi-GB libraries);
//  - the manifest carries the real app version.

#include "BackupManager.h"
#include "../core/Logger.h"
#include "../core/Constants.h"
#include "../database/SqliteAtomicCopy.h"

#include <QFile>
#include <QDir>
#include <QDateTime>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QTemporaryDir>
#include <QElapsedTimer>
#include <QThread>
#include <QUuid>
#include <QCryptographicHash>
#include <sqlite3.h>

namespace DocuSearch {

namespace {

// PowerShell single-quotes a path by doubling embedded quotes
// (' -> '').
QString psQuote(const QString& path) {
    QString quoted = path;
    quoted.replace(QLatin1Char('\''), QStringLiteral("''"));
    return QStringLiteral("'") + quoted + QStringLiteral("'");
}

// Compress-Archive throughput is roughly 5-20 MB/s: 30 s base plus
// 1 s per 5 MB of payload, capped at +10 min.
int compressorTimeoutMs(qint64 payloadBytes) {
    const qint64 scaled = payloadBytes / (5LL * 1024 * 1024);
    return 30000 + static_cast<int>(qMin<qint64>(scaled, 600) * 1000);
}

} // namespace

BackupManager::BackupManager(QObject* parent) : QObject(parent) {}

QString BackupManager::backup(const QString& dbPath, const QString& backupDir) {
    const QFileInfo dbInfo(dbPath);
    if (!dbInfo.isFile() || !QDir().mkpath(backupDir)) {
        DS_ERROR("Backup", "Source database or backup directory is unavailable");
        return {};
    }
    // Private same-volume staging. Copying an open .db or checkpointing WAL
    // does not guarantee a consistent snapshot when another writer is active.
    QTemporaryDir stage(QDir(backupDir).filePath(".docusearch-backup-XXXXXX"));
    if (!stage.isValid()) {
        DS_ERROR("Backup", "Cannot create backup staging directory");
        return {};
    }
    const QString snapshot=stage.filePath(dbInfo.fileName());
    sqlite3* source=nullptr;
    sqlite3* target=nullptr;
    bool copied=false;
    if (sqlite3_open_v2(dbPath.toUtf8().constData(),&source,
                        SQLITE_OPEN_READONLY|SQLITE_OPEN_FULLMUTEX,nullptr)==SQLITE_OK &&
        sqlite3_open_v2(snapshot.toUtf8().constData(),&target,
                        SQLITE_OPEN_READWRITE|SQLITE_OPEN_CREATE,nullptr)==SQLITE_OK) {
        sqlite3_busy_timeout(source,1000);
        sqlite3_busy_timeout(target,1000);
        if (auto* copy=sqlite3_backup_init(target,"main",source,"main")) {
            QElapsedTimer timer;timer.start();
            int rc=SQLITE_OK;
            const int timeout=compressorTimeoutMs(dbInfo.size());
            do {
                rc=sqlite3_backup_step(copy,256);
                if (rc==SQLITE_BUSY || rc==SQLITE_LOCKED) QThread::msleep(50);
            } while ((rc==SQLITE_OK || rc==SQLITE_BUSY || rc==SQLITE_LOCKED)
                     && timer.elapsed()<timeout);
            const int finish=sqlite3_backup_finish(copy);
            copied=(rc==SQLITE_DONE && finish==SQLITE_OK);
        }
    }
    if (target) sqlite3_close(target);
    if (source) sqlite3_close(source);
    const qint64 dbBytes=QFileInfo(snapshot).size();
    if (!copied || dbBytes<=0) {
        DS_ERROR("Backup", "SQLite online backup could not create a consistent snapshot");
        return {};
    }
    QFile db(snapshot);
    QCryptographicHash digest(QCryptographicHash::Sha256);
    if (!db.open(QIODevice::ReadOnly) || !digest.addData(&db)) {
        DS_ERROR("Backup", "Cannot read the completed database snapshot");
        return {};
    }
    db.close();
    const QString stamp=QDateTime::currentDateTime().toString("yyyyMMdd_HHmmss_zzz");
    QJsonObject manifest;
    manifest["app"]="DocuSearch";
    manifest["version"]=QString::fromLatin1(Constants::kAppVersion);
    manifest["timestamp"]=stamp;
    manifest["dbSize"]=dbBytes;
    manifest["sha256"]=QString::fromLatin1(digest.result().toHex());
    const QString manifestPath=stage.filePath("manifest.json");
    const QByteArray json=QJsonDocument(manifest).toJson(QJsonDocument::Indented);
    QFile mf(manifestPath);
    if (!mf.open(QIODevice::WriteOnly) || mf.write(json)!=json.size() || !mf.flush()) {
        DS_ERROR("Backup", "Cannot write backup manifest");
        return {};
    }
    // Explicitly close both inputs before the Windows compressor opens them.
    mf.close();
    const QString archive=stage.filePath("archive.zip");
    const QString outZip=QDir(backupDir).filePath("docusearch_backup_"+stamp+"-"+
                       QUuid::createUuid().toString(QUuid::WithoutBraces).left(8)+".zip");
    QProcess proc;
#ifdef Q_OS_WIN
    const QString script=QString(
        "$ErrorActionPreference='Stop'; Add-Type -AssemblyName System.IO.Compression; Add-Type -AssemblyName System.IO.Compression.FileSystem; "
        "$z=[IO.Compression.ZipFile]::Open(%3,[IO.Compression.ZipArchiveMode]::Create); "
        "try { [void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile($z,%1,%4,[IO.Compression.CompressionLevel]::Optimal); "
        "[void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile($z,%2,'manifest.json',[IO.Compression.CompressionLevel]::Optimal) } "
        "finally { $z.Dispose() }")
        .arg(psQuote(snapshot),psQuote(manifestPath),psQuote(archive),psQuote(dbInfo.fileName()));
    proc.start("powershell.exe",{"-NoProfile","-NonInteractive","-Command",script});
#else
    proc.start("zip",{"-j",archive,snapshot,manifestPath});
#endif
    if (!proc.waitForStarted(3000)) {
        DS_ERROR("Backup","Failed to start compressor");
        return {};
    }
    if (!proc.waitForFinished(compressorTimeoutMs(dbBytes))) {
        proc.kill();proc.waitForFinished(3000);
        DS_ERROR("Backup","Compressor timeout");
        return {};
    }
    const QString errTail=QString::fromUtf8(proc.readAllStandardError().left(400));
    if (proc.exitStatus()!=QProcess::NormalExit || proc.exitCode()!=0 ||
        !QFileInfo(archive).isFile() || QFileInfo(archive).size()<=0) {
        DS_ERROR("Backup",QString("Compressor failed or archive missing (rc=%1): %2")
                 .arg(proc.exitCode()).arg(errTail));
        return {};
    }
    // Publish only a completed archive; no partially written ZIP in backupDir.
    if (!QFile::rename(archive,outZip)) {
        DS_ERROR("Backup","Cannot move completed backup archive into destination");
        return {};
    }
    DS_INFO("Backup","Created: "+outZip);
    return outZip;
}

bool BackupManager::restore(const QString& backupFile, const QString& dbPath,
                            QString* err, PrepareRestore prepare) {
    const auto fail = [err](const QString& why) {
        if (err) *err = why;
        DS_ERROR("Backup", "Restore failed: " + why);
        return false;
    };

    if (!QFileInfo::exists(backupFile))
        return fail("backup file not found");
    const QFileInfo dbInfo(dbPath);
    if (!QFileInfo(dbInfo.absolutePath()).isDir())
        return fail("database directory missing");

    // Expand into a same-volume temp dir first: the live database is
    // not touched until a valid, verified copy exists. Same volume
    // keeps the final move a rename instead of a cross-device copy.
    QTemporaryDir temporary(QDir(dbInfo.absolutePath()).filePath(".docusearch-restore-XXXXXX"));
    if (!temporary.isValid()) return fail("cannot create temporary restore directory");
    const QString tmp=temporary.path();
    const auto discardTmp=[]() {}; // RAII cleanup of only our own unique staging directory
    const QString expandedDb =
        tmp + "/" + dbInfo.fileName();

    QProcess proc;
#ifdef Q_OS_WIN
    const QString script = QString(
        "$ErrorActionPreference='Stop'; Add-Type -AssemblyName System.IO.Compression; Add-Type -AssemblyName System.IO.Compression.FileSystem; "
        "[IO.Compression.ZipFile]::ExtractToDirectory(%1,%2)")
        .arg(psQuote(backupFile), psQuote(tmp));
    proc.start("powershell.exe", {"-NoProfile", "-NonInteractive", "-Command", script});
#else
    proc.start("unzip", {"-o", backupFile, "-d", tmp});
#endif
    if (!proc.waitForStarted(3000)) {
        discardTmp();
        return fail("cannot start the archive extractor");
    }
    if (!proc.waitForFinished(
            compressorTimeoutMs(QFileInfo(backupFile).size()))) {
        proc.kill();
        proc.waitForFinished(3000);
        discardTmp();
        return fail("archive extractor timeout");
    }
    if (proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0) {
        const QString errTail = QString::fromUtf8(
            proc.readAllStandardError().left(400));
        discardTmp();
        return fail(QString("archive extractor failed (rc=%1) %2")
                        .arg(proc.exitCode())
                        .arg(errTail.trimmed()));
    }

    // Verify the expanded file really is a SQLite database before it
    // may replace the live one. A zip of nothing, or a torn copy,
    // must never leave the app with a blank database. (Header check:
    // every SQLite 3 file starts with "SQLite format 3\0".)
    {
        QFile f(expandedDb);
        if (!f.open(QIODevice::ReadOnly)) {
            discardTmp();
            return fail("archive contains no database file");
        }
        const QByteArray header = f.read(16);
        f.close();
        if (header != QByteArrayLiteral("SQLite format 3\x00")) {
            discardTmp();
            return fail("archive database is not a valid SQLite file");
        }
    }

    // New backups carry the exact snapshot SHA-256. Older ZIPs remain
    // readable; all candidates must also pass SQLite quick_check.
    QFile mf(QDir(tmp).filePath("manifest.json"));
    if (mf.exists()) {
        if (!mf.open(QIODevice::ReadOnly)) return fail("cannot read backup manifest");
        const auto manifest=QJsonDocument::fromJson(mf.readAll()).object();
        mf.close();
        const auto expected=manifest.value("sha256").toString();
        if (!expected.isEmpty()) {
            QFile file(expandedDb);
            QCryptographicHash digest(QCryptographicHash::Sha256);
            if (!file.open(QIODevice::ReadOnly) || !digest.addData(&file) ||
                QString::fromLatin1(digest.result().toHex())!=expected.toLower())
                return fail("database snapshot checksum mismatch");
        }
    }
    sqlite3* check=nullptr;
    sqlite3_stmt* query=nullptr;
    bool valid=false;
    if (sqlite3_open_v2(expandedDb.toUtf8().constData(),&check,SQLITE_OPEN_READONLY,nullptr)==SQLITE_OK
        && sqlite3_prepare_v2(check,"PRAGMA quick_check;",-1,&query,nullptr)==SQLITE_OK
        && sqlite3_step(query)==SQLITE_ROW) {
        const auto* value=sqlite3_column_text(query,0);
        valid=value && QByteArray(reinterpret_cast<const char*>(value))=="ok";
    }
    sqlite3_finalize(query);
    if (check) sqlite3_close(check);
    if (!valid) return fail("database integrity check failed");

    // The archive checksum and integrity were verified above. Apply any
    // schema compatibility checks/migrations to the private staging DB,
    // never to the live database until the candidate is ready.
    if (prepare) {
        QString prepareError;
        if (!prepare(expandedDb, &prepareError))
            return fail("backup schema is not compatible: " + prepareError);
    }

    const QString dbFile = dbInfo.absoluteFilePath();
    const bool existing = QFileInfo::exists(dbFile);
    // For a previously absent destination, create a staging copy and
    // publish by rename only after success. For a live DB use SQLite's
    // own transaction and do not remove/rename any database sidecars.
    const QString targetPath = existing ? dbFile : temporary.filePath("restored-new.db");
    sqlite3* source = nullptr;
    sqlite3* target = nullptr;
    std::string copyError;
    bool copied = false;
    if (sqlite3_open_v2(expandedDb.toUtf8().constData(), &source,
                        SQLITE_OPEN_READONLY|SQLITE_OPEN_FULLMUTEX, nullptr) == SQLITE_OK &&
        sqlite3_open_v2(targetPath.toUtf8().constData(), &target,
                        SQLITE_OPEN_READWRITE|SQLITE_OPEN_FULLMUTEX|
                        (existing ? 0 : SQLITE_OPEN_CREATE), nullptr) == SQLITE_OK) {
        sqlite3_busy_timeout(source, 500);
        sqlite3_busy_timeout(target, 500);
        copied = copySqliteSnapshot(target, source, compressorTimeoutMs(QFileInfo(expandedDb).size()), copyError);
    } else {
        copyError = "Cannot open snapshot or destination database";
    }
    if (target) sqlite3_close(target);
    if (source) sqlite3_close(source);
    if (!copied) return fail(QString::fromStdString(copyError));
    if (!existing && !QFile::rename(targetPath,dbFile))
        return fail("destination appeared or could not be published");
    DS_INFO("Backup", "Restored: " + backupFile + " -> " + dbFile);
    return true;
}

QStringList BackupManager::listBackups(const QString& backupDir) const {
    QDir d(backupDir);
    if (!d.exists()) return {};
    QStringList out;
    for (const QFileInfo& fi : d.entryInfoList({"*.zip"}, QDir::Files, QDir::Time))
        out << fi.absoluteFilePath();
    return out;
}

} // namespace DocuSearch
