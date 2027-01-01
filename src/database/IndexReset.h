#pragma once
#include <sqlite3.h>
#include <string>

namespace DocuSearch {

// Caller must own the main connection and quiesce all index producers.
// Keep the database file, journal, schema, preferences and ID sequences.
// Deleting live WAL/SHM files is unsafe, even if an external reader is
// the only remaining handle. SQLite arbitrates reader/writer locking.
inline constexpr const char* kIndexResetTables[] = {
    "SearchIndex", "EmbeddingChunks", "BgeEmbeddings", "DocumentText",
    "Tags", "Notes", "IndexingLog", "SavedSearches", "Files"
};

inline bool clearSearchIndex(sqlite3* db, std::string& error) {
    error.clear();
    if (!db || !sqlite3_get_autocommit(db)) {
        error = "Database is not open or another transaction is active";
        return false;
    }
    const auto run = [&](const std::string& sql) {
        if (sqlite3_exec(db, sql.c_str(), nullptr, nullptr, nullptr) == SQLITE_OK)
            return true;
        error = sqlite3_errmsg(db);
        return false;
    };
    if (!run("BEGIN IMMEDIATE")) return false;
    const auto fail = [&]() {
        if (!sqlite3_get_autocommit(db) &&
            sqlite3_exec(db, "ROLLBACK", nullptr, nullptr, nullptr) != SQLITE_OK)
            error += "; rollback failed: " + std::string(sqlite3_errmsg(db));
        return false;
    };
    for (const char* table : kIndexResetTables)
        if (!run(std::string("DELETE FROM ") + table)) return fail();
    // Verify every table inside the same transaction, before committing.
    for (const char* table : kIndexResetTables) {
        sqlite3_stmt* stmt = nullptr;
        const std::string sql = std::string("SELECT EXISTS(SELECT 1 FROM ") + table + ")";
        const int rc = sqlite3_prepare_v2(db, sql.c_str(), -1, &stmt, nullptr);
        const bool empty = rc == SQLITE_OK && sqlite3_step(stmt) == SQLITE_ROW
                           && sqlite3_column_int(stmt, 0) == 0;
        if (!empty) error = std::string("Could not verify empty table: ") + table;
        sqlite3_finalize(stmt);
        if (!empty) return fail();
    }
    if (!run("COMMIT")) return fail();
    return true;
}
} // namespace DocuSearch
