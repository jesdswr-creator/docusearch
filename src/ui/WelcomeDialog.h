#pragma once

#include <QDialog>
#include <QLabel>
#include <QPushButton>
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QColor>
#include <QCoreApplication>

namespace DocuSearch {

// Presentation only. MainWindow owns the first-launch decision and persistence.
class WelcomeDialog final : public QDialog {
public:
    explicit WelcomeDialog(QWidget* parent, const QString& title,
                           const QString& primaryStrong, const QColor& primary,
                           const QString& muted)
        : QDialog(parent) {
        setWindowTitle(title);
        setMinimumWidth(500);
        auto* v = new QVBoxLayout(this);
        v->setContentsMargins(24, 22, 24, 18);
        v->setSpacing(8);

        auto* head = new QLabel(title, this);
        head->setStyleSheet(QStringLiteral(
            "font-size:19px; font-weight:800; background:transparent; color:%1;")
            .arg(primaryStrong));
        v->addWidget(head);
        auto* sub = new QLabel(t("Add your first folder to build your searchable library."), this);
        sub->setWordWrap(true);
        v->addWidget(sub);
        v->addSpacing(6);

        struct Step { QColor color; QString heading; QString body; };
        const Step steps[] = {
            { QColor("#10b981"), t("Indexing — usually fast"),
              t("Docu-Search discovers supported files and indexes their names first. "
                "Large folders take longer.") },
            { primary, t("File-name search — works as files appear"),
              t("Start searching file names as soon as they are discovered. "
                "Full-text results fill in as text extraction progresses.") },
            { QColor("#8b5cf6"), t("Extraction + OCR + AI — takes time"),
              t("Docu-Search extracts document text and recognizes text in scanned "
                "pages and images. If AI is enabled and available, meaning-based "
                "matches become more useful as the AI index grows.") },
        };
        for (const Step& step : steps) {
            auto* row = new QWidget(this);
            row->setObjectName(QStringLiteral("welcomeStep"));
            auto* h = new QHBoxLayout(row);
            h->setContentsMargins(0, 2, 0, 2);
            h->setSpacing(10);
            auto* dot = new QLabel(row);
            dot->setObjectName(QStringLiteral("welcomeStepDot"));
            dot->setFixedSize(12, 12);
            dot->setStyleSheet(QStringLiteral(
                "background:%1; border-radius:6px; min-width:12px; max-width:12px;")
                .arg(step.color.name()));
            h->addWidget(dot, 0, Qt::AlignTop);
            auto* txt = new QLabel(QStringLiteral("<b>%1</b><br>%2")
                .arg(step.heading.toHtmlEscaped(), step.body.toHtmlEscaped()), row);
            txt->setObjectName(QStringLiteral("welcomeStepText"));
            txt->setWordWrap(true);
            txt->setTextFormat(Qt::RichText);
            h->addWidget(txt, 1);
            v->addWidget(row);
        }
        v->addSpacing(4);
        auto* foot = new QLabel(t(
            "Keep using your computer while processing runs in the background. "
            "Allow it to finish for the fullest results. The Extracted and Embedded "
            "counts show progress. You can add more folders at any time."), this);
        foot->setObjectName(QStringLiteral("welcomeFooter"));
        foot->setWordWrap(true);
        foot->setStyleSheet(QStringLiteral(
            "font-size:11px; background:transparent; color:%1;").arg(muted));
        v->addWidget(foot);
        v->addSpacing(6);

        auto* buttons = new QHBoxLayout();
        buttons->addStretch();
        auto* later = new QPushButton(t("I'll add a folder later"), this);
        later->setObjectName(QStringLiteral("secondaryBtn"));
        auto* add = new QPushButton(t("Add my first folder"), this);
        add->setObjectName(QStringLiteral("primaryBtn"));
        add->setDefault(true);
        buttons->addWidget(later);
        buttons->addWidget(add);
        v->addLayout(buttons);
        connect(add, &QPushButton::clicked, this, &QDialog::accept);
        connect(later, &QPushButton::clicked, this, &QDialog::reject);

        // Reserve the wrapped content height at the narrowest allowed width.
        // Qt's default dialog sizeHint can underallocate the longest rich-text
        // step when nested layouts calculate height-for-width independently.
        v->activate();
        const int minHeight = qMax(v->minimumSize().height(),
                                   v->totalHeightForWidth(minimumWidth()));
        setMinimumHeight(minHeight);
        const int initialWidth = qMax(minimumWidth(), sizeHint().width());
        resize(initialWidth, qMax(minHeight, v->totalHeightForWidth(initialWidth)));
    }

private:
    static QString t(const char* text) {
        return QCoreApplication::translate("WelcomeDialog", text);
    }
};

} // namespace DocuSearch
