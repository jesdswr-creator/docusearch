// ============================================================
// tst_QueryParser.cpp — Unit tests for search/QueryParser
// ============================================================
//
// Covers: phrase parsing, boolean operators, field filters
//         (type:, folder:, date:, favorite:, ocr:, tag:),
//         exclusion (-term), wildcard (prefix*).
//
// Uses the Qt Test framework.
// ============================================================

#include "../src/search/QueryParser.h"
#include "../src/search/SearchEngine.h"
#include "../src/database/Database.h"
#include "../src/database/Schema.h"
#include "../src/database/FileRepository.h"
#include <QSet>
#include <QDateTime>

#include <QtTest/QtTest>
#include <QString>

using DocuSearch::QueryParser;
using DocuSearch::ParsedQuery;

class TestQueryParser : public QObject {
    Q_OBJECT
private slots:

    // ---- basics -----------------------------------------------------------

    void emptyQuery() {
        const auto q = QueryParser::parse("");
        QVERIFY(q.valid);
        QVERIFY(q.ftsQuery.isEmpty());
    }
    void whitespaceOnly() {
        const auto q = QueryParser::parse("   ");
        QVERIFY(q.valid);
        QVERIFY(q.ftsQuery.isEmpty());
    }

    // ---- bare words -------------------------------------------------------

    void singleWord() {
        const auto q = QueryParser::parse("NOC");
        QVERIFY(q.valid);
        QVERIFY(q.ftsQuery.contains("\"NOC\""));
    }
    void multipleWords() {
        const auto q = QueryParser::parse("NOC examination");
        QVERIFY(q.ftsQuery.contains("\"NOC\""));
        QVERIFY(q.ftsQuery.contains("\"examination\""));
    }

    // ---- phrases ----------------------------------------------------------

    void quotedPhrase() {
        const auto q = QueryParser::parse("\"Station Development\"");
        // Should produce an FTS5 phrase token: "Station Development"
        QVERIFY(q.ftsQuery.contains("\"Station Development\""));
    }
    void phraseWithInternalQuotes() {
        // FTS5 spec: a literal " inside a phrase is represented by doubling it.
        // Input `"a""b"` (6 chars: " a " " b ") — the current parser treats
        // this as TWO separate phrases: "a" and "b". A more sophisticated
        // parser would merge them into the single phrase `a"b`. For now we
        // verify that both quoted tokens are emitted.
        const auto q = QueryParser::parse("\"a\"\"b\"");
        QVERIFY(q.ftsQuery.contains("\"a\""));
        QVERIFY(q.ftsQuery.contains("\"b\""));
    }

    // ---- boolean ----------------------------------------------------------

    void booleanAnd() {
        const auto q = QueryParser::parse("NOC AND examination");
        QCOMPARE(q.ftsQuery, QStringLiteral("\"NOC\" AND \"examination\""));
    }
    void booleanOr() {
        const auto q = QueryParser::parse("NOC OR examination");
        QCOMPARE(q.ftsQuery, QStringLiteral("\"NOC\" OR \"examination\""));
    }
    void booleanNot() {
        const auto q = QueryParser::parse("NOC NOT examination");
        QCOMPARE(q.ftsQuery, QStringLiteral("\"NOC\" NOT \"examination\""));
    }

    void malformedBooleanAndLiteralColons() {
        for (const auto& query : {"OR alpha", "alpha AND", "alpha OR NOT bravo", "-draft", "alpha -"}) {
            const auto result = QueryParser::parse(query);
            QVERIFY(!result.valid);
            QVERIFY(!result.errorMessage.isEmpty());
        }
        const auto colon = QueryParser::parse("10:30 C:\\folder\\memo.pdf unknown:value");
        QVERIFY(colon.valid);
        QVERIFY(colon.ftsQuery.contains("10:30"));
        QVERIFY(colon.ftsQuery.contains("C:\\folder\\memo.pdf"));
        QVERIFY(colon.ftsQuery.contains("unknown:value"));
        QVERIFY(!QueryParser::parse("size:large").valid);
        QVERIFY(!QueryParser::parse("date:2026-02-30").valid);
    }

    void actualBooleanAndFieldSearchResults() {
        using namespace DocuSearch;
        Database db; QString error;
        QVERIFY(db.open(":memory:", &error)); QVERIFY(Schema::initialize(db));
        FileRepository repo(db); SearchEngine engine(db, repo);
        auto add = [&](const QString& name, const QString& text, const QString& ext, int year, qint64 size, bool ocr, bool indexed) {
            FileRecord r; r.path = "D:/fixture/" + name; r.filename = name; r.extension=ext;
            r.createdDate=QDate(year,1,1).startOfDay(); r.modifiedDate=r.createdDate; r.size=size;
            const auto id=repo.upsertFile(r);
            if (id <= 0 || (indexed && !repo.updateContent(id,text,ocr?"ocr":"native","content_done",ocr?"done":"not_needed"))) return qint64(0);
            return id;
        };
        const auto alpha=add("first.pdf","alpha only","pdf",2026,2048,true,true);
        const auto bravo=add("second.pdf","bravo only","pdf",2025,1024,false,true);
        const auto both=add("alpha-name.pdf","alpha bravo","pdf",2026,4096,false,true);
        const auto neither=add("other.docx","charlie","docx",2026,5000,false,true);
        const auto nameOnly=add("alpha pending.pdf","","pdf",2026,1024,false,false);
        QVERIFY(alpha && bravo && both && neither && nameOnly);
        auto ids=[&](const QString& query) { QSet<qint64> result; for (const auto& hit : engine.search(query,50)) result.insert(hit.fileId); return result; };
        QCOMPARE(ids("alpha OR bravo"), (QSet<qint64>{alpha,bravo,both,nameOnly}));
        QCOMPARE(ids("alpha AND bravo"), (QSet<qint64>{both}));
        QCOMPARE(ids("alpha NOT bravo"), (QSet<qint64>{alpha,nameOnly}));
        QCOMPARE(ids("alpha -bravo type:pdf"), (QSet<qint64>{alpha,nameOnly}));
        QCOMPARE(ids("alpha OR bravo date:2026 size:2KB-3KB is:ocr"), (QSet<qint64>{alpha}));
        QCOMPARE(ids("date:2025"), (QSet<qint64>{bravo}));
        QCOMPARE(ids("is:ocr"), (QSet<qint64>{alpha}));
        QVERIFY(ids("alpha OR").isEmpty());
    }

    // ---- exclusion --------------------------------------------------------

    void exclusionPrefix() {
        const auto q = QueryParser::parse("NOC -draft");
        QVERIFY(q.ftsQuery.contains("NOT"));
        QVERIFY(q.ftsQuery.contains("\"draft\""));
    }

    // ---- wildcards --------------------------------------------------------

    void prefixWildcard() {
        const auto q = QueryParser::parse("rail*");
        // FTS5 supports prefix queries via the * suffix on a bare token
        QCOMPARE(q.ftsQuery, QStringLiteral("\"rail\"*"));
    }

    // ---- field filters ----------------------------------------------------

    void typeFilter() {
        const auto q = QueryParser::parse("type:pdf");
        QCOMPARE(q.typeFilter, QString("pdf"));
    }
    void typeFilter_caseInsensitive() {
        const auto q = QueryParser::parse("type:PDF");
        QCOMPARE(q.typeFilter, QString("pdf"));
    }
    void extAliasForType() {
        const auto q = QueryParser::parse("ext:docx");
        QCOMPARE(q.typeFilter, QString("docx"));
    }
    void folderFilter() {
        const auto q = QueryParser::parse("folder:Railway");
        QCOMPARE(q.folderFilter, QString("Railway"));
    }
    void folderFilter_quoted() {
        const auto q = QueryParser::parse("folder:\"My Documents\"");
        QCOMPARE(q.folderFilter, QString("My Documents"));
    }
    void pathAliasForFolder() {
        const auto q = QueryParser::parse("path:project");
        QCOMPARE(q.folderFilter, QString("project"));
    }
    void dateFilter_year() {
        const auto q = QueryParser::parse("date:2026");
        QCOMPARE(q.dateFilter, QString("2026"));
    }
    void yearAliasForDate() {
        const auto q = QueryParser::parse("year:2024");
        QCOMPARE(q.dateFilter, QString("2024"));
    }
    void dateFilter_fullDate() {
        const auto q = QueryParser::parse("date:2026-06-15");
        QCOMPARE(q.dateFilter, QString("2026-06-15"));
    }

    // ---- favorites / ocr --------------------------------------------------

    void favoritesFlag() {
        const auto q = QueryParser::parse("favorite:1");
        QVERIFY(q.favoritesOnly);
    }
    void favoritesFlag_alias() {
        const auto q = QueryParser::parse("fav:1");
        QVERIFY(q.favoritesOnly);
    }
    void favoritesFlag_bare() {
        // "favorite:" with no value should also enable
        const auto q = QueryParser::parse("favorite:");
        QVERIFY(q.favoritesOnly);
    }
    void ocrFlag() {
        const auto q = QueryParser::parse("ocr:1");
        QVERIFY(q.ocrOnly);
    }

    // ---- tag filter (the bit we just implemented) -------------------------

    void tagFilter_basic() {
        const auto q = QueryParser::parse("tag:Urgent");
        QCOMPARE(q.tagFilter, QString("Urgent"));
    }
    void tagFilter_quoted() {
        const auto q = QueryParser::parse("tag:\"For Review\"");
        QCOMPARE(q.tagFilter, QString("For Review"));
    }
    void tagFilter_empty() {
        // tag: with empty value should NOT set the filter
        const auto q = QueryParser::parse("tag:");
        QVERIFY(q.tagFilter.isEmpty());
    }

    // ---- semanticText (clean natural-language query for the AI) -----------
    // Regression: the AI used to embed the RAW search-bar string, which
    // carried FTS5 syntax (type:pdf, AND, -draft, rail*) that
    // BGE-small-en-v1.5 has never seen — the query vector drifted away
    // from the user's words and unrelated documents came back as "AI
    // matches". semanticText must contain ONLY the user's words.

    void semanticText_bareWords() {
        const auto q = QueryParser::parse("NOC examination");
        QCOMPARE(q.semanticText, QString("NOC examination"));
    }

    void semanticText_fieldFiltersDropped() {
        const auto q = QueryParser::parse("type:pdf folder:Railway date:2026 NOC examination");
        QCOMPARE(q.semanticText, QString("NOC examination"));
        QCOMPARE(q.typeFilter,   QString("pdf"));
        QCOMPARE(q.folderFilter, QString("Railway"));
    }

    void semanticText_filtersAfterWords() {
        const auto q = QueryParser::parse("NOC examination type:pdf");
        QCOMPARE(q.semanticText, QString("NOC examination"));
    }

    void semanticText_booleanOperatorsDropped() {
        const auto q = QueryParser::parse("NOC AND examination");
        QCOMPARE(q.semanticText, QString("NOC examination"));
        QVERIFY(q.ftsQuery.contains("AND"));   // FTS side unchanged
    }

    void semanticText_hyphenNegationDropped() {
        const auto q = QueryParser::parse("NOC -draft");
        QCOMPARE(q.semanticText, QString("NOC"));
    }

    void semanticText_bareNotExcludesNextWord() {
        const auto q = QueryParser::parse("NOC NOT examination");
        QCOMPARE(q.semanticText, QString("NOC"));
    }

    void semanticText_negatedPhraseDropped() {
        const auto q = QueryParser::parse("NOC NOT \"draft report\"");
        QCOMPARE(q.semanticText, QString("NOC"));
    }

    void semanticText_phraseIncluded() {
        const auto q = QueryParser::parse("\"Station Development\" report");
        QCOMPARE(q.semanticText, QString("Station Development report"));
    }

    void semanticText_wildcardStripped() {
        const auto q = QueryParser::parse("rail* report");
        QCOMPARE(q.semanticText, QString("rail report"));
    }

    void semanticText_plusNormalizedToSpace() {
        const auto q = QueryParser::parse("NOC+examination");
        QCOMPARE(q.semanticText, QString("NOC examination"));
    }

    void semanticText_stopwordsKeptForAiButDroppedForFts() {
        // Stopwords are the user's words — the AI sees them; only the
        // FTS5 side strips them.
        const auto q = QueryParser::parse("the NOC procedure");
        QCOMPARE(q.semanticText, QString("the NOC procedure"));
        QVERIFY(!q.ftsQuery.contains("\"the\""));
    }

    void semanticText_pureFilterQueryIsEmpty() {
        // A pure-filter query has no words to embed — the semantic scan
        // must be skipped, NOT run on the raw "type:pdf" text.
        const auto q = QueryParser::parse("type:pdf");
        QVERIFY(q.semanticText.isEmpty());
    }

    void semanticText_emptyQueryIsEmpty() {
        const auto q = QueryParser::parse("");
        QVERIFY(q.semanticText.isEmpty());
    }

    void semanticText_whitespaceCollapsed() {
        const auto q = QueryParser::parse("NOC    examination");
        QCOMPARE(q.semanticText, QString("NOC examination"));
    }

    // ---- combined ---------------------------------------------------------

    void combinedFiltersAndText() {
        const auto q = QueryParser::parse("type:pdf folder:Railway NOC examination");
        QCOMPARE(q.typeFilter,   QString("pdf"));
        QCOMPARE(q.folderFilter, QString("Railway"));
        QVERIFY(q.ftsQuery.contains("\"NOC\""));
        QVERIFY(q.ftsQuery.contains("\"examination\""));
    }
    void everythingQuery() {
        // The headline example from the spec
        const auto q = QueryParser::parse("\"Executive Lounge\" type:pdf date:2026");
        QVERIFY(q.ftsQuery.contains("\"Executive Lounge\""));
        QCOMPARE(q.typeFilter, QString("pdf"));
        QCOMPARE(q.dateFilter, QString("2026"));
    }
};

QTEST_GUILESS_MAIN(TestQueryParser)
#include "tst_QueryParser.moc"
