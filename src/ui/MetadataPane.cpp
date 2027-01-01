// ============================================================
// MetadataPane.cpp - File metadata display matching reference design
// ============================================================

#include "MetadataPane.h"
#include "IconUtils.h"
#include "../core/StringUtils.h"
#include "../core/Constants.h"

#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QScrollArea>
#include <QApplication>
#include <QPalette>
#include <QTextDocument>
#include <QTextOption>
#include <QSizePolicy>
#include <QEvent>
#include <QResizeEvent>
#include <QtMath>

namespace DocuSearch {

namespace {

// Exact, selectable values wrap even long unbroken filenames/hash runs.
class WrappedMetaValue final : public QTextEdit {
public:
    explicit WrappedMetaValue(QWidget* parent) : QTextEdit(parent) {
        setObjectName("metaValue");
        setReadOnly(true);
        setAcceptRichText(false);
        setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
        setFocusPolicy(Qt::ClickFocus);
        setFrameShape(QFrame::NoFrame);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setLineWrapMode(QTextEdit::WidgetWidth);
        setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
        document()->setDocumentMargin(0);
        setMinimumWidth(0);
        QSizePolicy policy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        policy.setHeightForWidth(true);
        setSizePolicy(policy);
        connect(this, &QTextEdit::textChanged, this, [this] { updateGeometry(); });
    }
    QSize minimumSizeHint() const override { return QSize(0, fontMetrics().height() + 2); }
    QSize sizeHint() const override {
        return QSize(200, heightForWidth(qMax(1, width() > 10 ? width() : 200)));
    }
    int heightForWidth(int width) const override {
        QTextDocument measure;
        measure.setDefaultFont(font());
        measure.setDocumentMargin(0);
        measure.setDefaultTextOption(document()->defaultTextOption());
        measure.setPlainText(toPlainText());
        measure.setTextWidth(qMax(1, width - 2 * frameWidth()));
        return qMax(fontMetrics().height() + 2,
                    qCeil(measure.size().height()) + 2 * frameWidth() + 2);
    }
protected:
    void changeEvent(QEvent* event) override {
        QTextEdit::changeEvent(event);
        if (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange)
            updateGeometry();
    }
};
void setMetaValue(QTextEdit* value, const QString& text) {
    if (value->toPlainText() != text) value->setPlainText(text);
    value->setToolTip(text);
}
// Preserve the original compact, inline icon / caption / value rows.
class MetaRow final : public QWidget {
public:
    MetaRow(QWidget* parent,const QString& caption,QTextEdit** valueOut):QWidget(parent) {
        setObjectName("metadataSection");
        rowLayout_=new QHBoxLayout(this);
        auto* icon=new QLabel(this);
        icon->setObjectName("metaIconLabel");
        icon->setFixedSize(18,18);
        label_=new QLabel(caption,this);
        label_->setObjectName("metaLabel");
        label_->setWordWrap(true);
        label_->setAlignment(Qt::AlignLeft|Qt::AlignTop);
        auto* value=new WrappedMetaValue(this);
        value->setPlainText("-");
        rowLayout_->addWidget(icon,0,Qt::AlignTop);
        rowLayout_->addWidget(label_,0,Qt::AlignTop);
        rowLayout_->addWidget(value,1);
        applyMetrics(false);
        *valueOut=value;
    }
protected:
    void resizeEvent(QResizeEvent* event) override {
        QWidget::resizeEvent(event);
        const bool compact=event->size().width()<280;
        if(compact!=compact_) applyMetrics(compact);
    }
private:
    void applyMetrics(bool compact) {
        compact_=compact;
        const int margin=compact?7:12;
        rowLayout_->setContentsMargins(margin,5,margin,5);
        rowLayout_->setSpacing(compact?6:8);
        label_->setFixedWidth(compact?64:86);
    }
    QHBoxLayout* rowLayout_=nullptr;
    QLabel* label_=nullptr;
    bool compact_=false;
};
QWidget* makeMetaRow(QWidget* parent,const QString& labelText,QTextEdit** valueOut) {
    return new MetaRow(parent,labelText,valueOut);
}

} // namespace

MetadataPane::MetadataPane(QWidget* parent) : QWidget(parent) {
    setObjectName("metadataPanel");

    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);

    // ---- Header ----
    auto* header = new QWidget(this);
    auto* hLay = new QHBoxLayout(header);
    hLay->setContentsMargins(16, 12, 16, 12);
    hLay->setSpacing(6);

    titleLbl_ = new QLabel("Metadata", header);
    titleLbl_->setObjectName("metadataTitle");
    hLay->addWidget(titleLbl_);

    // Removed the "i" info icon — the title is self-explanatory and the
    // "i" glyph was visually noisy next to the heading text. The tooltip
    // on the title label still surfaces the same info on hover.
    titleLbl_->setToolTip("Details for the selected file. Drag the side divider to widen the panel. Select values to copy the full text.");

    hLay->addStretch();

    // NOTE: the pencil "edit" button that used to live here is gone.
    // Tags and notes are edited directly inside the Tags & Notes panel
    // below — a second edit affordance on a read-only metadata list only
    // confused users. The QSS rule for #editBtn remains harmless if the
    // objectName is ever reused.
    outer->addWidget(header);

    // ---- Scrollable metadata rows ----
    auto* scroll = new QScrollArea(this);
    scroll->setObjectName("metadataScroll");
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setFrameShape(QFrame::NoFrame);

    auto* inner = new QWidget(scroll);
    auto* innerLay = new QVBoxLayout(inner);
    innerLay->setContentsMargins(0, 0, 0, 0);
    innerLay->setSpacing(0);
    innerLay->setSizeConstraint(QLayout::SetMinimumSize);

    innerLay->addWidget(makeMetaRow(inner, "File Name",     &filename_));
    innerLay->addWidget(makeMetaRow(inner, "Path",          &path_));
    innerLay->addWidget(makeMetaRow(inner, "Type",          &type_));
    innerLay->addWidget(makeMetaRow(inner, "Size",          &size_));
    innerLay->addWidget(makeMetaRow(inner, "Created",       &created_));
    innerLay->addWidget(makeMetaRow(inner, "Modified",      &modified_));
    innerLay->addWidget(makeMetaRow(inner, "Hash", &hash_));
    innerLay->addWidget(makeMetaRow(inner, "Index",         &indexLbl_));
    innerLay->addWidget(makeMetaRow(inner, "Format", &content_));
    if (auto* caption=content_->parentWidget()->findChild<QLabel*>("metaLabel",Qt::FindDirectChildrenOnly))
        caption->setToolTip("File format capabilities, not detected document contents.");
    innerLay->addStretch();

    scroll->setWidget(inner);
    outer->addWidget(scroll, 1);

    refreshIcons();
}

void MetadataPane::clearRecord() {
    for (auto* value : {filename_, path_, type_, size_, created_, modified_, hash_, indexLbl_, content_})
        setMetaValue(value, QStringLiteral("-"));
    if (auto* caption=hash_->parentWidget()->findChild<QLabel*>("metaLabel",Qt::FindDirectChildrenOnly)) {
        caption->setText("Hash");
        caption->setToolTip("SHA-256 of the complete file when computed.");
    }
}

void MetadataPane::setRecord(const FileRecord& r) {
    setMetaValue(filename_, r.filename);
    setMetaValue(path_, r.path);
    const QString ext = r.extension.toLower();
    const bool image=Constants::kImageExtensions.contains(ext);
    setMetaValue(type_, ext.isEmpty() ? "-" : ext.toUpper() + (image?" Image":" Document"));
    setMetaValue(size_, Utils::formatFileSize(r.size));
    setMetaValue(created_, r.createdDate.toString("dd MMM yyyy hh:mm AP"));
    setMetaValue(modified_, r.modifiedDate.toString("dd MMM yyyy hh:mm AP"));
    setMetaValue(hash_, r.hash.isEmpty() ? "-" : r.hash);
    const bool prefixHash = r.size > 64ll*1024*1024 && !r.hash.isEmpty();
    if (auto* caption=hash_->parentWidget()->findChild<QLabel*>("metaLabel",Qt::FindDirectChildrenOnly)) {
        caption->setText(prefixHash?"Hash prefix":"Hash");
        caption->setToolTip(prefixHash?"SHA-256 candidate fingerprint (first 64 MiB); not full-file verification.":"SHA-256 of the complete file when computed.");
    }

    // Index status: combine indexing + OCR status into a short label.
    QString idxText;
    if (r.ocrStatus == Constants::OcrStatus::kNoText) {
        idxText = "OCR: no text";
    } else if (r.ocrStatus == Constants::OcrStatus::kDone ||
        r.indexingStatus == Constants::IndexingStatus::kOcrDone) {
        idxText = "Text + OCR";
    } else if (r.indexingStatus == Constants::IndexingStatus::kContentDone) {
        idxText = "Text";
    } else if (r.indexingStatus == Constants::IndexingStatus::kMetadataOnly) {
        idxText = "Metadata only";
    } else if (r.indexingStatus == Constants::IndexingStatus::kFailed) {
        idxText = "Failed";
    } else {
        idxText = humanizeStatus(r.indexingStatus);
    }
    setMetaValue(indexLbl_, idxText);
    if(r.ocrStatus==Constants::OcrStatus::kNoText) indexLbl_->setToolTip("OCR finished without recognizing text in the processed pages/image. Filename search remains available; existing native text is retained.");

    // File-format capability, not an assertion about actual file contents.
    if (ext == "pdf" || ext == "docx" || ext == "pptx" || ext == "xlsx" || ext == "xlsm" || ext == "doc" || ext == "xls" || ext == "ppt") {
        setMetaValue(content_, "Text + Image");
    } else if (ext == "jpg" || ext == "jpeg" || ext == "png" || ext == "bmp" ||
               ext == "tiff" || ext == "tif" || ext == "webp" || ext == "gif") {
        setMetaValue(content_, "Image only");
    } else {
        setMetaValue(content_, "Text only");
    }
}

void MetadataPane::refreshIcons() {
    // Use the muted secondary color from the design (#6b7280).
    // We use a hardcoded color rather than palette so the icons stay
    // the same shade of gray in both light and dark mode (the design
    // uses #6b7280 for metadata icons in both modes).
    QColor iconColor("#6b7280");

    // Walk the scroll area's inner layout to find each row's icon label.
    auto* scroll = findChild<QScrollArea*>();
    if (!scroll) return;
    auto* inner = scroll->widget();
    if (!inner) return;
    auto* v = inner->layout();
    if (!v) return;

    const QStringList icons = {
        "file", "folder", "file", "upload", "calendar",
        "calendar", "lock", "search", "image"
    };
    for (int i = 0; i < 9 && i < v->count(); ++i) {
        auto* item = v->itemAt(i);
        if (!item) continue;
        auto* row = qobject_cast<QWidget*>(item->widget());
        if (!row) continue;
        auto* h = row->layout();
        if (!h || h->count() < 1) continue;
        auto* iconLbl = qobject_cast<QLabel*>(h->itemAt(0)->widget());
        if (!iconLbl) continue;
        iconLbl->setPixmap(loadLucidePixmap(icons[i], iconColor, 16, row->devicePixelRatio()));
    }
}

QString MetadataPane::humanizeStatus(const QString& s) const {
    if (s == Constants::IndexingStatus::kPending)      return "Pending";
    if (s == Constants::IndexingStatus::kMetadataOnly) return "Metadata only";
    if (s == Constants::IndexingStatus::kContentDone)  return "Content indexed";
    if (s == Constants::IndexingStatus::kOcrDone)      return "OCR complete";
    if (s == Constants::IndexingStatus::kFailed)       return "Failed";
    if (s == Constants::OcrStatus::kNotNeeded)         return "Not needed";
    if (s == Constants::OcrStatus::kDone)              return "Done";
    if (s == Constants::OcrStatus::kNoText)            return "No text recognized";
    if (s == Constants::OcrStatus::kPending)           return "Pending";
    if (s == Constants::OcrStatus::kFailed)            return "Failed";
    if (s == Constants::OcrStatus::kSkipped)           return "Skipped";
    if (s == Constants::OcrStatus::kRunning)           return "Running";
    if (s == Constants::IndexingStatus::kSkipped)      return "Skipped";
    if (s == "done")                                    return "Done";
    return s.isEmpty() ? "-" : s;
}

QString MetadataPane::colorForStatus(const QString& s) const {
    if (s == Constants::IndexingStatus::kContentDone)  return "#2E7D32";
    if (s == Constants::IndexingStatus::kOcrDone)      return "#2E7D32";
    if (s == Constants::OcrStatus::kDone)              return "#2E7D32";
    if (s == "done")                                    return "#2E7D32";
    if (s == Constants::IndexingStatus::kPending)      return "#E07B00";
    if (s == Constants::IndexingStatus::kMetadataOnly) return "#E07B00";
    if (s == Constants::OcrStatus::kPending)           return "#E07B00";
    if (s == Constants::IndexingStatus::kFailed)       return "#C62828";
    if (s == Constants::OcrStatus::kFailed)            return "#C62828";
    if (s == Constants::OcrStatus::kNotNeeded)         return "#808080";
    return "#808080";
}

} // namespace DocuSearch
