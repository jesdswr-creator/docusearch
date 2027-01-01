#pragma once
#include <QString>
#include <QMetaType>
#include <utility>
#include <atomic>
#include <memory>

namespace DocuSearch {
enum class OcrOutcome { Text, NoText, Error, Cancelled };
// A successfully decoded image with no recognized characters is distinct
// from an unreadable image, missing language pack, timeout, or cancellation.
struct OcrResult {
    OcrOutcome outcome = OcrOutcome::Error;
    QString text;
    QString diagnostic;
    std::shared_ptr<std::atomic<bool>> cancellation;
    bool isCancelled() const { return outcome == OcrOutcome::Cancelled || (cancellation && cancellation->load()); }
    bool succeeded() const { return outcome == OcrOutcome::Text || outcome == OcrOutcome::NoText; }
    static OcrResult recognized(QString text) {
        text = text.trimmed();
        return {text.isEmpty() ? OcrOutcome::NoText : OcrOutcome::Text, std::move(text), {}};
    }
    static OcrResult failure(QString reason) { return {OcrOutcome::Error, {}, std::move(reason)}; }
    static OcrResult cancelled() { return {OcrOutcome::Cancelled, {}, {}}; }
};

// A failed optional rotation cannot invalidate recognized text from a
// working rotation. Without any text, however, every attempted rotation
// must succeed before we assert that OCR found nothing.
class OcrOrientationResults {
public:
    void add(const OcrResult& value, int rank) {
        if (value.isCancelled()) { cancelled_ = true; return; }
        if (!value.succeeded()) { if (error_.isEmpty()) error_ = value.diagnostic.isEmpty() ? QStringLiteral("OCR attempt failed") : value.diagnostic; return; }
        sampled_ = true;
        if (value.outcome == OcrOutcome::Text && (best_.isEmpty() || rank > bestRank_)) {
            best_ = value.text; bestRank_ = rank;
        }
    }
    QString bestText() const { return best_; }
    OcrResult result() const {
        if (cancelled_) return OcrResult::cancelled();
        if (!best_.isEmpty()) return OcrResult::recognized(best_);
        if (!error_.isEmpty()) return OcrResult::failure(error_);
        return sampled_ ? OcrResult::recognized({}) : OcrResult::failure(QStringLiteral("No OCR attempt completed"));
    }
private:
    QString best_, error_;
    int bestRank_ = -1;
    bool sampled_ = false, cancelled_ = false;
};

// Only an entirely successful set of attempted PDF pages is no-text/success.
// If a page failed, retain prior indexed content rather than replace it with
// a misleading claim of complete OCR. The usual explicit page cap remains.
class OcrPageResults {
public:
    void add(const OcrResult& page) {
        if (page.isCancelled()) { cancelled_ = true; return; }
        if (!page.succeeded()) { if (error_.isEmpty()) error_ = page.diagnostic.isEmpty() ? QStringLiteral("PDF page OCR failed") : page.diagnostic; return; }
        ++processed_;
        if (!page.text.isEmpty()) { if (!text_.isEmpty()) text_ += QLatin1Char('\n'); text_ += page.text; }
    }
    OcrResult result() const {
        if (cancelled_) return OcrResult::cancelled();
        if (!error_.isEmpty()) return OcrResult::failure(error_);
        if (processed_ == 0) return OcrResult::failure(QStringLiteral("No PDF pages processed"));
        return OcrResult::recognized(text_);
    }
private:
    QString text_, error_;
    int processed_ = 0;
    bool cancelled_ = false;
};
}
Q_DECLARE_METATYPE(DocuSearch::OcrResult)
