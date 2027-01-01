#pragma once
#include <sqlite3.h>
#include <chrono>
#include <string>
#include <thread>

namespace DocuSearch {

// SQLite's backup API owns the destination transaction until DONE; an
// incomplete copy is rolled back by backup_finish. Never unlink a live
// destination, WAL or SHM file. Caller must exclude its own other writers
// and use a separate source handle. External readers obey SQLite locks.
inline bool copySqliteSnapshot(sqlite3* dest, sqlite3* source,
                               int timeoutMs, std::string& error) {
    error.clear();
    if (!dest || !source || dest == source || !sqlite3_get_autocommit(dest)) {
        error = "Invalid snapshot handles or destination transaction"; return false;
    }
    auto* backup = sqlite3_backup_init(dest, "main", source, "main");
    if (!backup) { error = sqlite3_errmsg(dest); return false; }
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(timeoutMs);
    int rc;
    auto lastProgress = std::chrono::steady_clock::now();
    do {
        rc = sqlite3_backup_step(backup, 256);
        if (rc == SQLITE_OK) lastProgress = std::chrono::steady_clock::now();
        if (rc == SQLITE_BUSY || rc == SQLITE_LOCKED) {
            if (std::chrono::steady_clock::now() - lastProgress >= std::chrono::seconds(2))
                break;
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
        }
    } while ((rc == SQLITE_OK || rc == SQLITE_BUSY || rc == SQLITE_LOCKED) &&
             std::chrono::steady_clock::now() < deadline);
    const int finish = sqlite3_backup_finish(backup);
    if (rc == SQLITE_DONE && finish == SQLITE_OK) return true;
    error = "SQLite snapshot copy did not commit (step " + std::to_string(rc) +
            ", finish " + std::to_string(finish) + "): " + sqlite3_errmsg(dest);
    return false;
}
} // namespace DocuSearch
