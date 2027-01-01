#include "../src/database/IndexReset.h"
#include <chrono>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>

using Db = std::unique_ptr<sqlite3, decltype(&sqlite3_close)>;
static int checks = 0;
static void check(bool ok, const char* why) {
    ++checks;
    if (!ok) throw std::runtime_error(why);
}
static void sql(sqlite3* db, const std::string& s) {
    check(sqlite3_exec(db, s.c_str(), nullptr, nullptr, nullptr) == SQLITE_OK, s.c_str());
}
static long long count(sqlite3* db, const std::string& query) {
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db, query.c_str(), -1, &stmt, nullptr) != SQLITE_OK)
        throw std::runtime_error(query);
    auto result = sqlite3_step(stmt) == SQLITE_ROW ? sqlite3_column_int64(stmt, 0) : -1;
    sqlite3_finalize(stmt);
    return result;
}
static void seed(sqlite3* db) {
    sql(db, "INSERT INTO Files DEFAULT VALUES; INSERT INTO SearchIndex VALUES('known phrase');");
    for (const char* t : DocuSearch::kIndexResetTables)
        if (std::strcmp(t,"Files") && std::strcmp(t,"SearchIndex"))
            sql(db, std::string("INSERT INTO ") + t + " VALUES(1)");
}
static void verify(sqlite3* db, int n) {
    for (const char* t : DocuSearch::kIndexResetTables)
        check(count(db, std::string("SELECT count(*) FROM ") + t) == n, t);
}
int main() {
    const std::string path = "atomic-reset-fixture-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".sqlite";
    struct Cleanup { std::string p; ~Cleanup() {
        for (const char* s : {"", "-wal", "-shm"}) std::remove((p+s).c_str());
    }} cleanup{path};
    try {
        sqlite3* raw = nullptr;
        check(sqlite3_open(path.c_str(), &raw) == SQLITE_OK, "open");
        Db db(raw, sqlite3_close);
        sql(raw, "PRAGMA journal_mode=WAL; CREATE TABLE Files(id INTEGER PRIMARY KEY AUTOINCREMENT); "
                 "CREATE TABLE Settings(value TEXT); INSERT INTO Settings VALUES('keep'); "
                 "CREATE TABLE SemanticSettings(value TEXT); INSERT INTO SemanticSettings VALUES('keep'); "
                 "CREATE VIRTUAL TABLE SearchIndex USING fts5(content);");
        for (const char* t : DocuSearch::kIndexResetTables)
            if (std::strcmp(t,"Files") && std::strcmp(t,"SearchIndex"))
                sql(raw, std::string("CREATE TABLE ") + t + "(value INTEGER)");
        seed(raw);
        sqlite3_busy_timeout(raw, 50);
        std::string error;
        sqlite3* ro = nullptr;
        check(sqlite3_open_v2(path.c_str(), &ro, SQLITE_OPEN_READONLY, nullptr) == SQLITE_OK, "reader open");
        Db reader(ro, sqlite3_close);
        sql(ro, "BEGIN");
        check(count(ro,"SELECT count(*) FROM Files") == 1, "reader snapshot");
        check(DocuSearch::clearSearchIndex(raw,error), "reset with external WAL reader");
        verify(raw,0);
        check(count(ro,"SELECT count(*) FROM Files") == 1, "old snapshot coherent");
        sql(ro,"COMMIT");
        check(count(ro,"SELECT count(*) FROM Files") == 0, "fresh snapshot empty");
        check(count(raw,"SELECT count(*) FROM SearchIndex WHERE SearchIndex MATCH 'known'") == 0, "FTS empty");
        check(count(raw,"SELECT count(*) FROM Settings WHERE value='keep'") == 1, "settings retained");
        check(count(raw,"SELECT count(*) FROM SemanticSettings WHERE value='keep'") == 1, "AI preferences retained");
        reader.reset();
        seed(raw);
        check(count(raw,"SELECT id FROM Files") > 1, "old ID not recycled");
        sqlite3* rw = nullptr;
        check(sqlite3_open(path.c_str(),&rw) == SQLITE_OK, "writer open");
        Db writer(rw,sqlite3_close);
        sql(rw,"BEGIN IMMEDIATE");
        check(!DocuSearch::clearSearchIndex(raw,error) && !error.empty(), "competing writer blocks reset");
        verify(raw,1);
        sql(rw,"ROLLBACK"); writer.reset();
        sql(raw,"CREATE TRIGGER block_reset BEFORE DELETE ON Notes BEGIN SELECT RAISE(ABORT,'test'); END;");
        check(!DocuSearch::clearSearchIndex(raw,error) && !error.empty(), "mid-transaction failure");
        verify(raw,1);
        sql(raw,"DROP TRIGGER block_reset");
        check(DocuSearch::clearSearchIndex(raw,error), "reset without reader");
        check(DocuSearch::clearSearchIndex(raw,error), "empty reset idempotent");
        verify(raw,0);
        // Non-WAL network-style journal: reader may prevent COMMIT.
        // The helper must rollback a failed commit, not leave an empty
        // uncommitted database or say success.
        sql(raw,"PRAGMA journal_mode=DELETE");
        seed(raw);
        ro = nullptr;
        check(sqlite3_open_v2(path.c_str(), &ro, SQLITE_OPEN_READONLY, nullptr) == SQLITE_OK, "rollback-journal reader open");
        reader.reset(ro);
        sql(ro,"BEGIN");
        check(count(ro,"SELECT count(*) FROM Files") == 1, "rollback-journal reader active");
        check(!DocuSearch::clearSearchIndex(raw,error) && !error.empty(), "locked commit must fail");
        verify(raw,1);
        sql(ro,"COMMIT"); reader.reset();
        check(DocuSearch::clearSearchIndex(raw,error), "reset after reader releases rollback-journal lock");
        verify(raw,0);
        check(sqlite3_get_autocommit(raw) != 0, "no leaked transaction");
        std::cout << checks << " atomic reset assertions passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAILED: " << e.what() << "\n";
        return 1;
    }
}
