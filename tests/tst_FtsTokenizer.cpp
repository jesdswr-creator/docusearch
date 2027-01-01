// Integration tests against the same raw SQLite library that the app
// links, not Qt's separately built QSQLITE driver. unicode61 is a legacy
// tokenizer contract; fresh production databases use trigram.
#include <QtTest/QtTest>
#include <QString>
#include <sqlite3.h>
#include <memory>
#include "../src/database/Database.h"
#include "../src/database/Schema.h"

class TestFtsTokenizer : public QObject {
    Q_OBJECT
private:
    sqlite3* db = nullptr;

    static bool exec(sqlite3* handle, const QString& sql) {
        char* error = nullptr;
        const int rc = sqlite3_exec(handle, sql.toUtf8().constData(),
                                    nullptr, nullptr, &error);
        if (rc != SQLITE_OK)
            qWarning() << "SQL failed:" << (error ? error : sqlite3_errmsg(handle))
                       << "\nSQL:" << sql;
        sqlite3_free(error);
        return rc == SQLITE_OK;
    }

    static void expectIds(sqlite3* handle, const QString& match,
                          const QList<qint64>& expected) {
        sqlite3_stmt* raw = nullptr;
        const int prepared = sqlite3_prepare_v2(handle,
            "SELECT file_id FROM SearchIndex WHERE SearchIndex MATCH ? ORDER BY file_id;",
            -1,&raw,nullptr);
        std::unique_ptr<sqlite3_stmt,decltype(&sqlite3_finalize)> stmt(raw,&sqlite3_finalize);
        QVERIFY2(prepared == SQLITE_OK, sqlite3_errmsg(handle));
        const auto query = match.toUtf8();
        QCOMPARE(sqlite3_bind_text(stmt.get(),1,query.constData(),
                                  static_cast<int>(query.size()),SQLITE_TRANSIENT),SQLITE_OK);
        QList<qint64> ids;
        int rc;
        while ((rc=sqlite3_step(stmt.get())) == SQLITE_ROW)
            ids.append(sqlite3_column_int64(stmt.get(),0));
        QVERIFY2(rc == SQLITE_DONE,sqlite3_errmsg(handle));
        QCOMPARE(ids,expected);
    }

    bool insert(const QString& sql) { return exec(db,sql); }

private slots:
    void initTestCase() {
        QCOMPARE(sqlite3_open(":memory:",&db),SQLITE_OK);
        QVERIFY(exec(db,"CREATE VIRTUAL TABLE SearchIndex USING fts5("
                     "filename, content, path UNINDEXED, extension UNINDEXED, "
                     "file_id UNINDEXED, tokenize = 'unicode61 remove_diacritics 2');"));
    }
    void init() {
        // Isolate each fixture: the case-insensitivity sample also
        // contains "quick brown", so leaving it in the table made the
        // subsequent phrase test compare the wrong file id.
        QVERIFY(exec(db,"DELETE FROM SearchIndex;"));
    }
    void cleanupTestCase() {
        if (db) sqlite3_close(db);
        db=nullptr;
    }

    void testBasicMatch() {
        QVERIFY(insert("INSERT INTO SearchIndex VALUES "
                       "('doc.pdf','Hello world from DocuSearch','/x/doc.pdf','pdf',1);"));
        expectIds(db,"hello",{1});
    }
    void testCaseInsensitive() {
        QVERIFY(insert("INSERT INTO SearchIndex VALUES "
                       "('a.txt','The Quick Brown FOX','/x/a.txt','txt',2);"));
        expectIds(db,"quick",{2}); expectIds(db,"QUICK",{2}); expectIds(db,"Fox",{2});
    }
    void testDiacriticRemoval() {
        QVERIFY(insert(QString::fromUtf8("INSERT INTO SearchIndex VALUES "
                       "('b.txt','café résumé naïve façade','/x/b.txt','txt',3);")));
        expectIds(db,"cafe",{3}); expectIds(db,"resume",{3});
        expectIds(db,"naive",{3}); expectIds(db,"facade",{3});
    }
    void testPhraseQuery() {
        QVERIFY(insert("INSERT INTO SearchIndex VALUES "
                       "('c.txt','The quick brown fox jumps','/x/c.txt','txt',4);"));
        expectIds(db,"\"quick brown\"",{4}); expectIds(db,"\"brown quick\"",{});
        // A second matching row is valid, not an arbitrary first hit.
        QVERIFY(insert("INSERT INTO SearchIndex VALUES "
                       "('d.txt','A quick brown horse','/x/d.txt','txt',9);"));
        expectIds(db,"\"quick brown\"",{4,9});
    }
    void testBooleanOperators() {
        QVERIFY(insert("INSERT INTO SearchIndex VALUES "
                       "('d.txt','apple banana cherry','/x/d.txt','txt',5);"));
        expectIds(db,"apple banana",{5}); expectIds(db,"apple OR grape",{5});
        expectIds(db,"apple NOT grape",{5}); expectIds(db,"apple NOT banana",{});
    }
    void testNumbersAndSpecial() {
        QVERIFY(insert("INSERT INTO SearchIndex VALUES "
                       "('e.txt','Invoice 2024-01-15 amount $1,234.56','/x/e.txt','txt',6);"));
        expectIds(db,"2024",{6}); expectIds(db,"invoice",{6});
    }
    void testCjkContent() {
        QVERIFY(insert(QString::fromUtf8("INSERT INTO SearchIndex VALUES "
                       "('f.txt','你好世界 北京 上海','/x/f.txt','txt',7);")));
        // Separately spaced CJK token is searchable; no within-token
        // segmentation. Assert the real contract, don't accept either.
        expectIds(db,QString::fromUtf8("北京"),{7});
        expectIds(db,QString::fromUtf8("你好"),{});
    }
    void testEmptyAndWhitespace() {
        QVERIFY(insert("INSERT INTO SearchIndex VALUES "
                       "('g.txt','   ','/x/g.txt','txt',8);"));
        expectIds(db,"nonexistent",{});
    }
    void testFreshProductionTrigramSchema() {
        // Create the actual application schema using its Database and
        // Schema sources linked by this test's existing TEST_SOURCES.
        DocuSearch::Database actual;
        QString error;
        QVERIFY2(actual.open(":memory:",&error),qPrintable(error));
        QVERIFY(DocuSearch::Schema::initialize(actual));
        auto* handle = actual.raw();
        QVERIFY(exec(handle,QString::fromUtf8("INSERT INTO SearchIndex VALUES "
                     "('p.pdf','The Quick Brown FOX 你好世界 北京 上海 café résumé','/x/p.pdf','pdf',11);")));
        QVERIFY(exec(handle,"INSERT INTO SearchIndex VALUES "
                     "('q.pdf','The slow blue fox','/x/q.pdf','pdf',12);"));
        expectIds(handle,"QUICK",{11}); expectIds(handle,"fox",{11,12});
        expectIds(handle,"\"quick brown\"",{11}); expectIds(handle,"\"brown quick\"",{});
        // Unicode61's diacritic and CJK expectations aren't identical
        // to trigram. Pin current SQLite MATCH behavior of the fresh
        // schema (not app fallback or query-parser behavior).
        expectIds(handle,QString::fromUtf8("好世界"),{11});
        expectIds(handle,QString::fromUtf8("北京"),{});
        expectIds(handle,QString::fromUtf8("café"),{11});
        expectIds(handle,"cafe",{});
    }
};

QTEST_GUILESS_MAIN(TestFtsTokenizer)
#include "tst_FtsTokenizer.moc"
