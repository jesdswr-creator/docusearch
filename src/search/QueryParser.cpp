// ============================================================
// QueryParser.cpp
// ============================================================

#include "QueryParser.h"
#include "../core/StringUtils.h"

#include <QRegularExpression>
#include <QStringList>
#include <QSet>
#include <QDateTime>
#include <cmath>
#include <limits>

namespace DocuSearch {

ParsedQuery QueryParser::parse(const QString& raw) {
    ParsedQuery q;
    q.valid = true;

    QString s = raw.trimmed();
    if (s.isEmpty()) return q;

    // Tokenize while respecting quotes and field:value pairs
    QStringList ftsTokens, allFtsTokens;
    auto addTerm = [&](const QString& term, bool include = true) {
        allFtsTokens.append(term);
        if (include) ftsTokens.append(term);
    };
    QList<QPair<QString, QString>> fields;
    // v1.7.15: words collected for the NATURAL-LANGUAGE semantic query
    // (see ParsedQuery::semanticText). Field filters, boolean operators
    // and negations are deliberately left out — BGE-small-en-v1.5 has
    // never seen FTS5 syntax, so embedding it steered the query vector
    // away from the words the user actually typed.
    QStringList semTokens;
    bool semNegateNext = false;  // set by a bare NOT: its next word is excluded

    int i = 0;
    const int n = s.size();
    while (i < n) {
        // Skip whitespace
        while (i < n && s[i].isSpace()) ++i;
        if (i >= n) break;

        // Field:value?
        static const QRegularExpression fieldRe("^(\\w+):");
        auto m = fieldRe.match(s.mid(i));
        static const QSet<QString> supportedFields = {"type", "ext", "folder", "path", "date", "year", "size", "favorite", "fav", "ocr", "is", "tag"};
        if (m.hasMatch() && supportedFields.contains(m.captured(1).toLower())) {
            const QString field = m.captured(1).toLower();
            i += m.capturedLength();
            // Value can be quoted or unquoted
            QString val;
            if (i < n && s[i] == '"') {
                ++i;
                int start = i;
                while (i < n && s[i] != '"') ++i;
                val = s.mid(start, i - start);
                if (i < n) ++i; // consume closing quote
            } else {
                int start = i;
                while (i < n && !s[i].isSpace()) ++i;
                val = s.mid(start, i - start);
            }
            fields.append({field, val});
            continue;
        }

        // Quoted phrase
        if (s[i] == '"') {
            ++i;
            int start = i;
            while (i < n && s[i] != '"') ++i;
            QString phrase = s.mid(start, i - start).trimmed();
            if (i < n) ++i;
            if (!phrase.isEmpty()) {
                // FTS5 phrase syntax: "phrase"
                addTerm(Utils::fts5Quote(phrase));
                // A phrase is natural language — it belongs in the
                // semantic query too (unless a preceding NOT negated it).
                if (!semNegateNext) semTokens.append(phrase);
            }
            semNegateNext = false;
            continue;
        }

        // Bare word - could be term or AND/OR/NOT
        int start = i;
        while (i < n && !s[i].isSpace()) ++i;
        QString tok = s.mid(start, i - start);
        if (tok.isEmpty()) continue;

        // Boolean operators (case-sensitive)
        if (tok == "AND" || tok == "OR" || tok == "NOT") {
            // Pass through to FTS5. AND/OR are not words the user wants
            // embedded; a bare NOT negates the NEXT term, which must not
            // be embedded at all (embedding an excluded word would pull
            // the query vector toward exactly the wrong documents).
            q.explicitBoolean = true;
            allFtsTokens.append(tok);
            if (tok == "NOT") semNegateNext = true;
            continue;
        }

        if (tok.startsWith('-')) {
            // Exclusion - convert to FTS5 NOT syntax
            q.explicitBoolean = true;
            allFtsTokens.append("NOT");
            if (tok.size() > 1) addTerm(Utils::fts5Quote(tok.mid(1)));
            // Excluded word: deliberately left out of the semantic query.
            semNegateNext = false;
            continue;
        }

        if (tok.contains('*')) {
            // Prefix wildcard - FTS5 supports "prefix*"
            // Quote the prefix itself, so punctuation cannot inject FTS syntax.
            QString prefix = tok;
            if (prefix.endsWith('*')) prefix.chop(1);
            addTerm(Utils::fts5Quote(prefix) + (tok.endsWith('*') ? "*" : ""));
            // Semantic side: embed the bare prefix ("rail*" → "rail").
            if (!semNegateNext) {
                QString w = tok;
                w.remove(QLatin1Char('*'));
                w = w.trimmed();
                if (!w.isEmpty()) semTokens.append(w);
            }
            semNegateNext = false;
            continue;
        }

        {
            // Plain word — part of the semantic query (stopwords stay:
            // they are the user's words and the model handles them; only
            // the FTS side below drops them).
            if (!semNegateNext) semTokens.append(tok);
            semNegateNext = false;

            // Skip common English stop words to reduce noise.
            // "of", "the", "a", "in" etc. match almost every document.
            static const QSet<QString> stopWords = {
                // Articles & prepositions
                "of", "the", "a", "an", "in", "is", "to", "for", "and", "or",
                "on", "at", "by", "it", "as", "be", "was", "are", "from",
                "that", "this", "with", "has", "have", "had", "but", "all",
                // Pronouns
                "her", "his", "its", "she", "him", "you", "your", "they",
                "them", "we", "us", "our", "my", "me", "so", "if", "no",
                "do", "did",
                // Formal/correspondence prepositions
                "regarding", "about", "concerning", "pertaining", "re",
                "into", "onto", "upon", "than", "then", "there", "here",
                "where", "when", "why", "how", "what", "which", "who",
                "will", "would", "could", "should", "may", "might", "can"
                // NOTE: Document-type words (letter, note, report, memo, etc.)
                // are NOT stop words. They are REQUIRED search terms so the
                // user can filter by document type:
                //   "letter regarding minz pay fixation" → finds LETTERS only
                //   "note regarding minz pay fixation" → finds NOTES only
                // Filename search catches them in filenames, FTS5 catches
                // them in content. If neither has the word, the document
                // is not returned — which is correct behavior.
            };
            addTerm(Utils::fts5Quote(tok), !stopWords.contains(tok.toLower()));
        }
    }

    // Build FTS5 query string.
    // CRITICAL: Join tokens with explicit AND so that "one plustwo marklist"
    // matches documents containing ALL words, not ANY word. Without explicit
    // AND, FTS5 treats space-separated tokens as OR by default, which returns
    // far too many results.
    if (q.explicitBoolean) {
        // Explicit operators take precedence over implicit conjunction. Do
        // not strip stopwords here: this would change the user's expression.
        bool previousTerm = false;
        for (const QString& token : allFtsTokens) {
            const bool op = token == "AND" || token == "OR" || token == "NOT";
            if (op) {
                if (!previousTerm) { q.valid = false; break; }
                q.booleanTokens.append(token); previousTerm = false;
            } else {
                if (previousTerm) q.booleanTokens.append("AND");
                q.booleanTokens.append(token); previousTerm = true;
            }
        }
        if (!previousTerm) q.valid = false;
        if (q.valid) q.ftsQuery = q.booleanTokens.join(' ');
        else {
            q.booleanTokens.clear();
            q.errorMessage = "Use AND, OR or NOT between search terms; a negative-only search requires a positive term.";
        }
    } else q.ftsQuery = ftsTokens.join(" AND ");

    // Apply field filters
    for (const auto& f : fields) {
        const QString& field = f.first;
        const QString& val   = f.second;
        if (field == "type" || field == "ext") {
            q.typeFilter = val.toLower();
        } else if (field == "folder" || field == "path") {
            q.folderFilter = val;
        } else if (field == "date" || field == "year") {
            q.dateFilter = val;
        } else if (field == "size") {
            // "size:>10MB" or "size:1MB-10MB"
            if (val.startsWith(">")) q.sizeMin = val.mid(1);
            else if (val.startsWith("<")) q.sizeMax = val.mid(1);
            else if (val.contains('-')) {
                const auto bounds = val.split('-');
                if (bounds.size() == 2) { q.sizeMin = bounds[0]; q.sizeMax = bounds[1]; }
                else { q.valid = false; q.errorMessage = "Invalid size range."; }
            } else q.sizeMin = val;
        } else if (field == "favorite" || field == "fav") {
            q.favoritesOnly = (val == "1" || val.toLower() == "true" || val.isEmpty());
        } else if (field == "ocr") {
            q.ocrOnly = true;
        } else if (field == "is") {
            // is:favorite, is:ocr, is:needs-ocr — low-3 enhancement
            const QString v = val.toLower();
            if (v == "favorite" || v == "fav")      q.favoritesOnly = true;
            else if (v == "ocr")                    q.ocrOnly = true;
            else if (v == "needs-ocr" || v == "needsocr") q.needsOcrOnly = true;
        } else if (field == "tag") {
            // Tag filtering is applied as a sub-join against the Tags table in
            // SearchEngine (Tags are NOT in the FTS5 index - they live in a
            // separate normalized table with UNIQUE(file_id, tag)).
            if (!val.isEmpty()) q.tagFilter = val;
        } else {
            // Unknown field - treat as a regular term
            if (!q.ftsQuery.isEmpty()) q.ftsQuery += " ";
            q.ftsQuery += Utils::fts5Quote(val);
            // The value is a search term, so it belongs in the semantic
            // query too ("foo:bar" → the user wants documents about "bar").
            if (!val.trimmed().isEmpty()) semTokens.append(val.trimmed());
        }
    }

    // Validate and compile advanced filters once. A malformed filter must
    // not silently broaden an explicit search.
    if (!q.dateFilter.isEmpty()) {
        QDate begin, end;
        static const QRegularExpression yearPattern("^[0-9]{4}$");
        if (yearPattern.match(q.dateFilter).hasMatch()) {
            begin = QDate(q.dateFilter.toInt(), 1, 1); end = begin.addYears(1);
        } else { begin = QDate::fromString(q.dateFilter, Qt::ISODate); end = begin.addDays(1); }
        if (!begin.isValid() || !end.isValid()) { q.valid = false; q.errorMessage = "Use date:YYYY or date:YYYY-MM-DD."; }
        else { q.dateStart = begin.startOfDay().toSecsSinceEpoch(); q.dateEnd = end.startOfDay().toSecsSinceEpoch(); }
    }
    auto parseSize = [](const QString& input) -> qint64 {
        static const QRegularExpression re("^([0-9]+(?:\\.[0-9]+)?)([KMGT]?B)?$", QRegularExpression::CaseInsensitiveOption);
        const auto match = re.match(input.trimmed());
        if (!match.hasMatch()) return -1;
        const QString units = match.captured(2).toUpper();
        const int power = units.isEmpty() || units == "B" ? 0 : QString("KMGT").indexOf(units.front())+1;
        bool ok = false;
        const double bytes = match.captured(1).toDouble(&ok) * std::pow(1024.0, power);
        if (!ok || !std::isfinite(bytes) || bytes < 0 || bytes >= double(std::numeric_limits<qint64>::max())) return -1;
        return static_cast<qint64>(bytes);
    };
    if (!q.sizeMin.isEmpty()) q.minBytes = parseSize(q.sizeMin);
    if (!q.sizeMax.isEmpty()) q.maxBytes = parseSize(q.sizeMax);
    if ((!q.sizeMin.isEmpty() && q.minBytes < 0) || (!q.sizeMax.isEmpty() && q.maxBytes < 0) ||
        (q.minBytes >= 0 && q.maxBytes >= 0 && q.minBytes > q.maxBytes)) {
        q.valid = false; q.errorMessage = "Use a valid size filter, for example size:>10MB or size:1MB-10MB.";
    }

    // v1.7.15: build the natural-language semantic query text.
    // "+ " is DocuSearch's "and" separator (A+B ≡ "A B") — normalize it
    // to whitespace so the embedding sees plain words, then collapse any
    // doubled spaces and trim.
    QString sem;
    for (const QString& w : semTokens) {
        QString norm = w;
        norm.replace('+', ' ');
        if (!sem.isEmpty()) sem += ' ';
        sem += norm;
    }
    {
        // Collapse runs of whitespace (e.g. "A++B" → "A  B" above).
        static const QRegularExpression wsRe(QStringLiteral("[\\s]+"));
        sem.replace(wsRe, QStringLiteral(" "));
    }
    q.semanticText = sem.trimmed();

    return q;
}

} // namespace DocuSearch
