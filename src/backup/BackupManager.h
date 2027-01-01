#pragma once

#include <QObject>
#include <QString>
#include <functional>

namespace DocuSearch {

// Backup the entire user data (database + tags + notes + saved searches).
// Tags/notes/saved searches are inside the SQLite DB, so backing up the
// .db file covers all of them. We additionally export a JSON manifest.
class BackupManager : public QObject {
    Q_OBJECT
public:
    explicit BackupManager(QObject* parent = nullptr);

    // Create a timestamped backup zip at backupDir(). Returns path.
    // Empty string on failure (exit code + output-size verified - the
    // compressor "finishing" is not the same as the compressor
    // "succeeding").
    QString backup(const QString& dbPath, const QString& backupDir);

    // Restore through SQLite's transactional backup API, not file replacement
    // or WAL/SHM deletion. Optional preparation validates/migrates the
    // isolated expanded DB before it may be copied into the live index.
    using PrepareRestore = std::function<bool(const QString&, QString*)>;
    bool restore(const QString& backupFile, const QString& dbPath,
                 QString* err = nullptr, PrepareRestore prepare = {});

    // List existing backups in the given directory.
    QStringList listBackups(const QString& backupDir) const;
};

} // namespace DocuSearch
