#pragma once

#include <QDialog>
#include <QDialogButtonBox>
#include <QLabel>
#include <QProgressBar>
#include <QTimer>
#include <QVBoxLayout>

namespace DocuSearch {
// QProgressDialog::setValue() processes pending events for a modal
// dialog. A worker completion can then destroy or clear the progress
// member while its timer callback is using it. Keep the window-modal
// presentation, but use an ordinary progress bar that does not pump
// the event loop. show(), hide() and reject() never enter exec().
class DuplicateProgressDialog final : public QDialog {
public:
    explicit DuplicateProgressDialog(QWidget* parent, int showDelayMs = 400)
        : QDialog(parent) {
        setWindowTitle(QStringLiteral("Duplicates"));
        setWindowModality(Qt::WindowModal);
        auto* layout = new QVBoxLayout(this);
        label_ = new QLabel(QStringLiteral("Comparing file contents..."), this);
        bar_ = new QProgressBar(this);
        bar_->setRange(0,1);
        bar_->setValue(0);
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
        layout->addWidget(label_);
        layout->addWidget(bar_);
        layout->addWidget(buttons);
        connect(buttons,&QDialogButtonBox::rejected,this,&DuplicateProgressDialog::reject);
        QTimer::singleShot(qMax(0,showDelayMs),this,[this]() {
            if (!finished_ && !cancelled_) show();
        });
    }

    void updateCounts(int done, int total) {
        if (finished_ || cancelled_) return;
        total = qMax(1,total);
        done = qBound(0,done,total);
        bar_->setMaximum(total);
        bar_->setValue(done);
        if (done > 0)
            label_->setText(QStringLiteral("Comparing file contents... %1 / %2")
                                .arg(done).arg(total));
    }

    void finish() {
        finished_ = true;
        hide(); // completion is NOT a cancellation
    }

    void reject() override {
        if (finished_ || cancelled_) return;
        cancelled_ = true;
        QDialog::reject();
    }
private:
    QLabel* label_ = nullptr;
    QProgressBar* bar_ = nullptr;
    bool finished_ = false;
    bool cancelled_ = false;
};
} // namespace DocuSearch
