// ============================================================
// SearchEngine.cpp
// ============================================================

#include "SearchEngine.h"
#include "QueryParser.h"
#include "../database/Database.h"
#include "../database/FileRepository.h"
#include "../core/Logger.h"
#include "../core/StringUtils.h"

#include <sqlite3.h>
#include <QDateTime>
#include <QSettings>
#include <QVariant>
#include <QSet>
#include <QHash>
#include <QRegularExpression>
#include <algorithm>

namespace DocuSearch {

namespace {
void bindText(sqlite3_stmt* s, int idx, const QString& v) {
    const QByteArray u = v.toUtf8();
    sqlite3_bind_text(s, idx, u.constData(), u.size(), SQLITE_TRANSIENT);
}
QString colText(sqlite3_stmt* s, int idx) {
    const unsigned char* t = sqlite3_column_text(s, idx);
    return t ? QString::fromUtf8(reinterpret_cast<const char*>(t)) : QString();
}

// Escape a string for use in a LIKE ? ESCAPE '\\' clause.
QString likeEscape(const QString& s) {
    QString out = s;
    out.replace('\\', "\\\\").replace('%', "\\%").replace('_', "\\_");
    return out;
}
// Shared filter helpers keep filename, FTS, and fallback paths identical.
void appendAdvancedFilters(QString& sql, const ParsedQuery& q, const QString& alias) {
    if (!q.dateFilter.isEmpty()) sql += " AND " + alias + "modified_date >= ? AND " + alias + "modified_date < ? ";
    if (q.minBytes >= 0) sql += " AND " + alias + "size >= ? ";
    if (q.maxBytes >= 0) sql += " AND " + alias + "size <= ? ";
    if (q.ocrOnly) sql += " AND " + alias + "ocr_status = 'done' ";
}
void bindAdvancedFilters(sqlite3_stmt* stmt, int& idx, const ParsedQuery& q) {
    if (!q.dateFilter.isEmpty()) { sqlite3_bind_int64(stmt, idx++, q.dateStart); sqlite3_bind_int64(stmt, idx++, q.dateEnd); }
    if (q.minBytes >= 0) sqlite3_bind_int64(stmt, idx++, q.minBytes);
    if (q.maxBytes >= 0) sqlite3_bind_int64(stmt, idx++, q.maxBytes);
}
} // namespace

SearchEngine::SearchEngine(Database& db, FileRepository& repo, QObject* parent)
    : QObject(parent), db_(db), repo_(repo) {}

QStringList SearchEngine::splitSearchWords(const QString& raw) {
    // 1) Remove field: filters (e.g., type:pdf, folder:"My Docs").
    static const QRegularExpression fieldRe("(?:^|(?<=\\s))(?:type|ext|folder|path|date|year|size|favorite|fav|ocr|is|tag):(\"[^\"]*\"|\\S*)", QRegularExpression::CaseInsensitiveOption);
    QString s = raw;
    s.remove(fieldRe);
    // 2) Replace '+' with space so A+B is treated the same as "A B".
    s.replace('+', ' ');
    // 3) Tokenize respecting quoted phrases.
    QStringList words;
    int i = 0;
    const int n = s.size();
    while (i < n) {
        while (i < n && s[i].isSpace()) ++i;
        if (i >= n) break;
        if (s[i] == '"') {
            // Quoted phrase - keep contents as a single token.
            ++i;
            int start = i;
            while (i < n && s[i] != '"') ++i;
            QString phrase = s.mid(start, i - start).trimmed();
            if (!phrase.isEmpty()) words.append(phrase);
            if (i < n) ++i;  // consume closing quote
        } else {
            int start = i;
            while (i < n && !s[i].isSpace()) ++i;
            QString tok = s.mid(start, i - start).trimmed();
            if (!tok.isEmpty()) words.append(tok);
        }
    }
    // FTS5 boolean operators don't apply to filename LIKE matching - drop them.
    words.removeAll("AND");
    words.removeAll("OR");
    words.removeAll("NOT");

    // Filter out common English stop words so they don't pollute results.
    // "of", "the", "a", "in", "is", "to" etc. match almost every document
    // and add noise. Only filter if there are other meaningful words left.
    static const QSet<QString> stopWords = {
        "of", "the", "a", "an", "in", "is", "to", "for", "and", "or",
        "on", "at", "by", "it", "as", "be", "was", "are", "from", "that",
        "this", "with", "has", "have", "had", "not", "but", "all",
        "her", "his", "its", "she", "him", "you", "your", "they", "them",
        "we", "us", "our", "my", "me", "so", "if", "no", "do", "did",
        "regarding", "about", "concerning", "pertaining", "re",
        // Common shorthand used in office correspondence — filler, not
        // search intent, so it must not count toward the keyword gate.
        "reg", "ref", "wrt", "dtd", "dt",
        "into", "onto", "upon", "than", "then", "there", "here",
        "where", "when", "why", "how", "what", "which", "who",
        "will", "would", "could", "should", "may", "might", "can"
        // NOTE: letter, note, report, memo etc. are NOT stop words.
        // They filter by document type: "letter pay fixation" finds
        // letters, "note pay fixation" finds notes.
    };
    QStringList filtered;
    for (const auto& w : words) {
        if (!stopWords.contains(w.toLower())) {
            filtered.append(w);
        }
    }
    // Only use filtered list if it's non-empty (don't strip ALL words).
    if (!filtered.isEmpty()) {
        words = filtered;
    }

    return words;
}

QList<SearchHit> SearchEngine::search(const QString& rawQuery, int limit) {
    QList<SearchHit> results;
    sqlite3* raw = db_.raw();
    if (!raw) return results;

    const ParsedQuery q = QueryParser::parse(rawQuery);
    if (!q.valid) return results;
    const QStringList words = splitSearchWords(rawQuery);

    // ---------------------------------------------------------------
    // Filename search - always run. Generates one LIKE ? per word,
    // all ANDed, so "A B" and "A+B" both match filenames containing
    // both words in any order.
    // ---------------------------------------------------------------
    QList<SearchHit> filenameHits;
    {
        QString sql = "SELECT id, path, filename, extension, size, "
                      "modified_date, is_favorite "
                      "FROM Files WHERE 1=1 ";
        QStringList nameBindings;
        if (q.explicitBoolean) {
            // FTS evaluates the indexed filename + body together, including
            // exclusions. Only use filename fallback for not-yet indexed
            // rows; otherwise a negative match in content could leak in.
            sql += " AND id NOT IN (SELECT file_id FROM SearchIndex WHERE file_id IS NOT NULL) AND (";
            for (QString token : q.booleanTokens) {
                if (token == "AND" || token == "OR") sql += " " + token + " ";
                else if (token == "NOT") sql += " AND NOT ";
                else {
                    if (token.endsWith('*')) token.chop(1);
                    token = token.mid(1, token.size()-2);
                    token.replace("\"\"", "\"");
                    sql += "(filename LIKE ? ESCAPE '\\')";
                    nameBindings.append("%" + likeEscape(token) + "%");
                }
            }
            sql += ") ";
        } else {
            for (const auto& word : words) {
                sql += " AND filename LIKE ? ESCAPE '\\' ";
                nameBindings.append("%" + likeEscape(word) + "%");
            }
        }
        if (!q.typeFilter.isEmpty())   sql += " AND extension = ? ";
        if (!q.folderFilter.isEmpty()) sql += " AND path LIKE ? ESCAPE '\\' ";
        if (q.favoritesOnly)          sql += " AND is_favorite = 1 ";
        if (q.needsOcrOnly)           sql += " AND indexing_status = 'needs_ocr' ";
        if (!q.tagFilter.isEmpty())   sql += " AND id IN (SELECT file_id FROM Tags WHERE tag = ?) ";
        appendAdvancedFilters(sql, q, "");
        sql += " ORDER BY modified_date DESC LIMIT " + QString::number(limit) + ";";

        sqlite3_stmt* s = nullptr;
        if (sqlite3_prepare_v2(raw, sql.toUtf8().constData(), -1, &s, nullptr) == SQLITE_OK) {
            int idx = 1;
            for (const auto& value : nameBindings) bindText(s, idx++, value);
            if (!q.typeFilter.isEmpty())   bindText(s, idx++, q.typeFilter);
            if (!q.folderFilter.isEmpty()) bindText(s, idx++, "%" + likeEscape(q.folderFilter) + "%");
            if (!q.tagFilter.isEmpty())    bindText(s, idx++, q.tagFilter);
            bindAdvancedFilters(s, idx, q);
            while (sqlite3_step(s) == SQLITE_ROW) {
                SearchHit h;
                h.fileId       = sqlite3_column_int64(s, 0);
                h.path         = colText(s, 1);
                h.filename     = colText(s, 2);
                h.extension    = colText(s, 3);
                h.size         = sqlite3_column_int64(s, 4);
                h.modifiedDate = QDateTime::fromSecsSinceEpoch(sqlite3_column_int64(s, 5));
                h.isFavorite   = sqlite3_column_int(s, 6) != 0;
                filenameHits.append(h);
            }
            sqlite3_finalize(s);
        } else {
            DS_WARN("Search", QString("Filename query prepare failed: %1")
                                .arg(sqlite3_errmsg(raw)));
        }
    }

    // If there's no FTS5 query, we're done - return filename hits.
    if (q.ftsQuery.isEmpty()) {
        return filenameHits;
    }

    // ---------------------------------------------------------------
    // FTS5 content search - use empty snippet markers ('', '') so
    // results don't contain HTML like <b>...</b>.
    // ---------------------------------------------------------------
    QList<SearchHit> ftsHits;
    try {
        QString sql = "SELECT f.id, f.path, f.filename, f.extension, f.size, "
                      "f.modified_date, f.is_favorite, "
                      "snippet(SearchIndex, 1, '', '', '...', 16) AS snip, "
                      "bm25(SearchIndex) AS score "
                      "FROM SearchIndex s JOIN Files f ON f.id = s.file_id "
                      "WHERE SearchIndex MATCH ? ";
        if (!q.typeFilter.isEmpty())   sql += " AND f.extension = ? ";
        if (!q.folderFilter.isEmpty()) sql += " AND f.path LIKE ? ESCAPE '\\' ";
        if (q.favoritesOnly)          sql += " AND f.is_favorite = 1 ";
        if (q.needsOcrOnly)           sql += " AND f.indexing_status = 'needs_ocr' ";
        if (!q.tagFilter.isEmpty())   sql += " AND f.id IN (SELECT file_id FROM Tags WHERE tag = ?) ";
        appendAdvancedFilters(sql, q, "f.");
        sql += " ORDER BY score ASC LIMIT " + QString::number(limit) + ";";

        sqlite3_stmt* s = nullptr;
        if (sqlite3_prepare_v2(raw, sql.toUtf8().constData(), -1, &s, nullptr) == SQLITE_OK) {
            int idx = 1;
            const QByteArray fts = q.ftsQuery.toUtf8();
            sqlite3_bind_text(s, idx++, fts.constData(), fts.size(), SQLITE_TRANSIENT);
            if (!q.typeFilter.isEmpty())   bindText(s, idx++, q.typeFilter);
            if (!q.folderFilter.isEmpty()) bindText(s, idx++, "%" + likeEscape(q.folderFilter) + "%");
            if (!q.tagFilter.isEmpty())    bindText(s, idx++, q.tagFilter);
            bindAdvancedFilters(s, idx, q);

            while (sqlite3_step(s) == SQLITE_ROW) {
                SearchHit h;
                h.fileId       = sqlite3_column_int64(s, 0);
                h.path         = colText(s, 1);
                h.filename     = colText(s, 2);
                h.extension    = colText(s, 3);
                h.size         = sqlite3_column_int64(s, 4);
                h.modifiedDate = QDateTime::fromSecsSinceEpoch(sqlite3_column_int64(s, 5));
                h.isFavorite   = sqlite3_column_int(s, 6) != 0;
                h.snippet      = colText(s, 7);
                h.score        = static_cast<float>(sqlite3_column_double(s, 8));
                ftsHits.append(h);
            }
            sqlite3_finalize(s);
        } else {
            // FTS5 query parse error - fall back silently to filename hits.
            DS_WARN("Search", QString("FTS prepare failed, filename-only: %1")
                                .arg(sqlite3_errmsg(raw)));
        }
    } catch (...) {
        DS_WARN("Search", "FTS search threw exception, returning filename hits only");
    }

    // ---------------------------------------------------------------
    // Merge: v1.7.4 — FILENAME matches first, then content matches.
    // The old order (content first, filename last) pushed the file the
    // user was actually looking for to the END of the list: every
    // document that merely MENTIONS the query words outranked a document
    // whose NAME matches ("intended result came at last"). A filename
    // hit is the strongest intent signal we have, so it now leads.
    // Dedupe by fileId keeps a file that matches both by name and
    // content exactly once (the content version carries the snippet —
    // re-point it onto the hoisted hit below).
    // ---------------------------------------------------------------
    {
        // Map fileId → FTS hit so name+content matches keep their snippet.
        QHash<qint64, int> ftsIdx;
        for (int i = 0; i < ftsHits.size(); ++i)
            ftsIdx.insert(ftsHits[i].fileId, i);

        QSet<qint64> seen;
        seen.reserve(ftsHits.size() + filenameHits.size());
        // Pass 1: filename matches (modified_date DESC from SQL), with the
        // FTS snippet/score attached when the file also matched by content.
        for (const auto& h : filenameHits) {
            if (seen.contains(h.fileId)) continue;
            seen.insert(h.fileId);
            const auto it = ftsIdx.constFind(h.fileId);
            if (it != ftsIdx.constEnd()) {
                SearchHit merged = ftsHits[*it];   // snippet + bm25 score
                if (merged.filename.isEmpty())    merged.filename = h.filename;
                if (merged.path.isEmpty())        merged.path = h.path;
                if (merged.extension.isEmpty())   merged.extension = h.extension;
                if (merged.size <= 0)             merged.size = h.size;
                if (!merged.modifiedDate.isValid()) merged.modifiedDate = h.modifiedDate;
                merged.isFavorite = merged.isFavorite || h.isFavorite;
                results.append(merged);
            } else {
                results.append(h);
            }
        }
        // Pass 2: remaining content matches by BM25 rank.
        for (const auto& h : ftsHits) {
            if (seen.contains(h.fileId)) continue;
            seen.insert(h.fileId);
            results.append(h);
        }
    }
    if (results.size() > limit) results = results.mid(0, limit);

    // ── P0.3 + P0.4: Two-pass search with soft document-type words ──
    // Trigger second pass if:
    //   - Zero results (strict AND found nothing)
    //   - OR fewer than 3 results (too few, might be wrong type)
    // AND the query contains document-type words (letter, note, report, etc.)
    // that may not appear in the body text.
    if (!q.explicitBoolean && results.size() < 3 && !words.isEmpty()) {
        // Document-type words that describe WHAT the file is, not its content.
        static const QSet<QString> docTypeWords = {
            "letter", "report", "note", "memo", "memorandum", "application",
            "document", "file", "notice", "circular", "order",
            "notification", "communication", "email", "mail"
        };

        // Check if any of the search words are document-type words.
        QStringList contentWords;
        bool hasDocTypeWord = false;
        for (const auto& w : words) {
            if (docTypeWords.contains(w.toLower())) {
                hasDocTypeWord = true;
            } else {
                contentWords.append(w);
            }
        }

        // Only do second pass if we dropped at least one word.
        if (hasDocTypeWord && !contentWords.isEmpty() && contentWords.size() < words.size()) {
            DS_INFO("Search", "Two-pass: strict search found nothing, "
                    "retrying without document-type words.");

            // Rebuild FTS5 query with content-only words.
            QStringList ftsTokens2;
            for (const auto& w : contentWords) {
                ftsTokens2.append(Utils::fts5Quote(w));
            }
            QString ftsQuery2 = ftsTokens2.join(" AND ");

            // Filename search with content-only words.
            {
                QString sql = "SELECT id, path, filename, extension, size, "
                              "modified_date, is_favorite FROM Files WHERE 1=1 ";
                for (int i = 0; i < contentWords.size(); ++i) {
                    sql += " AND filename LIKE ? ESCAPE '\\' ";
                }
                if (!q.typeFilter.isEmpty())   sql += " AND extension = ? ";
                if (!q.folderFilter.isEmpty()) sql += " AND path LIKE ? ESCAPE '\\' ";
                if (q.favoritesOnly)          sql += " AND is_favorite = 1 ";
                if (q.needsOcrOnly)           sql += " AND indexing_status = 'needs_ocr' ";
                if (!q.tagFilter.isEmpty())   sql += " AND id IN (SELECT file_id FROM Tags WHERE tag = ?) ";
                appendAdvancedFilters(sql, q, "");
                sql += " ORDER BY modified_date DESC LIMIT " + QString::number(limit) + ";";

                sqlite3_stmt* s = nullptr;
                if (sqlite3_prepare_v2(raw, sql.toUtf8().constData(), -1, &s, nullptr) == SQLITE_OK) {
                    int idx = 1;
                    for (const auto& w : contentWords) {
                        bindText(s, idx++, "%" + likeEscape(w) + "%");
                    }
                    if (!q.typeFilter.isEmpty())   bindText(s, idx++, q.typeFilter);
                    if (!q.folderFilter.isEmpty()) bindText(s, idx++, "%" + likeEscape(q.folderFilter) + "%");
                    if (!q.tagFilter.isEmpty())    bindText(s, idx++, q.tagFilter);
                    bindAdvancedFilters(s, idx, q);
                    while (sqlite3_step(s) == SQLITE_ROW) {
                        SearchHit h;
                        h.fileId       = sqlite3_column_int64(s, 0);
                        h.path         = colText(s, 1);
                        h.filename     = colText(s, 2);
                        h.extension    = colText(s, 3);
                        h.size         = sqlite3_column_int64(s, 4);
                        h.modifiedDate = QDateTime::fromSecsSinceEpoch(sqlite3_column_int64(s, 5));
                        h.isFavorite   = sqlite3_column_int(s, 6) != 0;
                        h.snippet      = "[Fallback: no letter/note found — showing all matches]";
                        filenameHits.append(h);
                    }
                    sqlite3_finalize(s);
                }
            }

            // FTS5 content search with content-only words.
            if (!ftsQuery2.isEmpty()) {
                try {
                    QString sql = "SELECT f.id, f.path, f.filename, f.extension, f.size, "
                                  "f.modified_date, f.is_favorite, "
                                  "snippet(SearchIndex, 1, '', '', '...', 16) AS snip, "
                                  "bm25(SearchIndex) AS score "
                                  "FROM SearchIndex s JOIN Files f ON f.id = s.file_id "
                                  "WHERE SearchIndex MATCH ? ";
                    if (!q.typeFilter.isEmpty())   sql += " AND f.extension = ? ";
                    if (!q.folderFilter.isEmpty()) sql += " AND f.path LIKE ? ESCAPE '\\' ";
                    if (q.favoritesOnly)          sql += " AND f.is_favorite = 1 ";
                    if (q.needsOcrOnly)           sql += " AND f.indexing_status = 'needs_ocr' ";
                    if (!q.tagFilter.isEmpty())   sql += " AND f.id IN (SELECT file_id FROM Tags WHERE tag = ?) ";
                    appendAdvancedFilters(sql, q, "f.");
                    sql += " ORDER BY score ASC LIMIT " + QString::number(limit) + ";";

                    sqlite3_stmt* s = nullptr;
                    if (sqlite3_prepare_v2(raw, sql.toUtf8().constData(), -1, &s, nullptr) == SQLITE_OK) {
                        int idx = 1;
                        const QByteArray fts = ftsQuery2.toUtf8();
                        sqlite3_bind_text(s, idx++, fts.constData(), fts.size(), SQLITE_TRANSIENT);
                        if (!q.typeFilter.isEmpty())   bindText(s, idx++, q.typeFilter);
                        if (!q.folderFilter.isEmpty()) bindText(s, idx++, "%" + likeEscape(q.folderFilter) + "%");
                        if (!q.tagFilter.isEmpty())    bindText(s, idx++, q.tagFilter);
                        bindAdvancedFilters(s, idx, q);

                        while (sqlite3_step(s) == SQLITE_ROW) {
                            SearchHit h;
                            h.fileId       = sqlite3_column_int64(s, 0);
                            h.path         = colText(s, 1);
                            h.filename     = colText(s, 2);
                            h.extension    = colText(s, 3);
                            h.size         = sqlite3_column_int64(s, 4);
                            h.modifiedDate = QDateTime::fromSecsSinceEpoch(sqlite3_column_int64(s, 5));
                            h.isFavorite   = sqlite3_column_int(s, 6) != 0;
                            h.snippet      = colText(s, 7);
                            h.score        = static_cast<float>(sqlite3_column_double(s, 8));
                            ftsHits.append(h);
                        }
                        sqlite3_finalize(s);
                    }
                } catch (...) {}
            }

            // Merge fallback results (same v1.7.4 order: filename first).
            // v1.7.4 CRITICAL: `results` must be REBUILT here, not appended
            // to. ftsHits/filenameHits ACCUMULATE across both passes, so the
            // old append-only merge re-added every strict-pass hit a second
            // time — the user literally saw the same file listed twice
            // ("duplicates ... single file is showing") whenever the
            // two-pass fallback fired (queries containing letter/note/
            // report-style words).
            {
                results.clear();
                QHash<qint64, int> ftsIdx2;
                for (int i = 0; i < ftsHits.size(); ++i)
                    ftsIdx2.insert(ftsHits[i].fileId, i);
                QSet<qint64> seen2;
                seen2.reserve(ftsHits.size() + filenameHits.size());
                for (const auto& h : filenameHits) {
                    if (seen2.contains(h.fileId)) continue;
                    seen2.insert(h.fileId);
                    const auto it = ftsIdx2.constFind(h.fileId);
                    if (it != ftsIdx2.constEnd()) results.append(ftsHits[*it]);
                    else                          results.append(h);
                }
                for (const auto& h : ftsHits) {
                    if (seen2.contains(h.fileId)) continue;
                    seen2.insert(h.fileId);
                    results.append(h);
                }
            }
            if (results.size() > limit) results = results.mid(0, limit);
        }
    }
    return results;
}

QList<SearchHit> SearchEngine::searchByFilename(const QString& term, int limit) {
    QList<SearchHit> results;
    sqlite3* raw = db_.raw();
    if (!raw) return results;

    const QStringList words = splitSearchWords(term);
    if (words.isEmpty()) return results;

    QString sql = "SELECT id, path, filename, extension, size, modified_date, is_favorite "
                  "FROM Files WHERE 1=1 ";
    for (int i = 0; i < words.size(); ++i) {
        sql += " AND filename LIKE ? ESCAPE '\\' ";
    }
    sql += " ORDER BY modified_date DESC LIMIT " + QString::number(limit) + ";";

    sqlite3_stmt* s = nullptr;
    if (sqlite3_prepare_v2(raw, sql.toUtf8().constData(), -1, &s, nullptr) != SQLITE_OK)
        return results;

    int idx = 1;
    for (const auto& w : words) {
        bindText(s, idx++, "%" + likeEscape(w) + "%");
    }

    while (sqlite3_step(s) == SQLITE_ROW) {
        SearchHit h;
        h.fileId      = sqlite3_column_int64(s, 0);
        h.path        = colText(s, 1);
        h.filename    = colText(s, 2);
        h.extension   = colText(s, 3);
        h.size        = sqlite3_column_int64(s, 4);
        h.modifiedDate= QDateTime::fromSecsSinceEpoch(sqlite3_column_int64(s, 5));
        h.isFavorite  = sqlite3_column_int(s, 6) != 0;
        results.append(h);
    }
    sqlite3_finalize(s);
    return results;
}

QStringList SearchEngine::recentSearches(int max) const {
    QSettings s;
    s.beginGroup("recentSearches");
    return s.value("list").toStringList().mid(0, max);
}

void SearchEngine::recordSearch(const QString& q) {
    if (q.trimmed().isEmpty()) return;
    QSettings s;
    s.beginGroup("recentSearches");
    QStringList list = s.value("list").toStringList();
    list.removeAll(q);
    list.prepend(q);
    if (list.size() > 50) list = list.mid(0, 50);
    s.setValue("list", list);
}

} // namespace DocuSearch
