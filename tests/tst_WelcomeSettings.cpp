#include "../src/core/WelcomeSettings.h"
#include <QtTest/QtTest>
#include <QTemporaryDir>
#include <QSettings>
#include "../src/ui/WelcomeDialog.h"

class TestWelcomeSettings : public QObject {
    Q_OBJECT
private slots:
    void actualDialogLayoutAndActions() {
        using DocuSearch::WelcomeDialog;
        WelcomeDialog dlg(nullptr, QStringLiteral("Welcome to Docu-Search"),
                          "#123456", QColor("#168AAD"), "#475569");
        dlg.show();
        dlg.resize(dlg.minimumWidth(), dlg.minimumHeight());
        QCoreApplication::processEvents();
        QCOMPARE(dlg.windowTitle(), QStringLiteral("Welcome to Docu-Search"));
        const auto steps = dlg.findChildren<QWidget*>("welcomeStep");
        QCOMPARE(steps.size(), qsizetype(3));
        const QStringList headings = {
            QStringLiteral("Indexing"), QStringLiteral("File-name search"),
            QStringLiteral("Extraction + OCR + AI")
        };
        const QStringList colors = {"#10b981", "#168aad", "#8b5cf6"};
        int previousBottom = -1;
        for (qsizetype i = 0; i < steps.size(); ++i) {
            QWidget* row = steps[i];
            auto* text = row->findChild<QLabel*>("welcomeStepText");
            auto* dot = row->findChild<QLabel*>("welcomeStepDot");
            QVERIFY(text && dot && text->isVisible() && dot->isVisible());
            QVERIFY(text->text().startsWith("<b>" + headings[i]));
            QVERIFY(dot->styleSheet().contains(colors[i]));
            QVERIFY(text->wordWrap());
            QVERIFY(row->geometry().top() > previousBottom);
            qInfo() << "welcome geometry" << dlg.size() << row->geometry() << text->geometry() << "required" << text->heightForWidth(text->width()) << "sizeHint" << text->sizeHint() << "row hfw" << row->heightForWidth(row->width());
            QVERIFY(text->geometry().height() >= text->heightForWidth(text->width()));
            QVERIFY(dot->geometry().right() < text->geometry().left());
            previousBottom = row->geometry().bottom();
        }
        auto* footer = dlg.findChild<QLabel*>("welcomeFooter");
        QVERIFY(footer && footer->isVisible() && footer->text().contains("Extracted and Embedded"));
        QVERIFY(footer->geometry().top() > previousBottom);
        QVERIFY(footer->height() >= footer->heightForWidth(footer->width()));
        auto* add = dlg.findChild<QPushButton*>("primaryBtn");
        auto* later = dlg.findChild<QPushButton*>("secondaryBtn");
        QVERIFY(add && later && add->isDefault());
        QVERIFY(dlg.rect().contains(add->geometry()) && dlg.rect().contains(later->geometry()));
        QSignalSpy accepted(&dlg, &QDialog::accepted);
        QTest::mouseClick(add, Qt::LeftButton);
        QCOMPARE(accepted.count(), 1);
        dlg.show();
        QSignalSpy rejected(&dlg, &QDialog::rejected);
        QTest::mouseClick(later, Qt::LeftButton);
        QCOMPARE(rejected.count(), 1);
    }
    void freshProfileOnlyOnce() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("fresh.ini");
        {
            QSettings s(path, QSettings::IniFormat);
            QVERIFY(DocuSearch::prepareWelcomeForProfile(s, false));
            QVERIFY(DocuSearch::markWelcomeHandled(s));
        }
        {
            QSettings restart(path, QSettings::IniFormat);
            // Restart/version upgrade or reset removing the DB: no prompt.
            QVERIFY(!DocuSearch::prepareWelcomeForProfile(restart, true));
            QVERIFY(!DocuSearch::prepareWelcomeForProfile(restart, false));
            QVERIFY(restart.value("welcomeDone").toBool());
        }
    }
    void legacyIndexWithoutSettings() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("legacy-db.ini");
        {
            QSettings s(path, QSettings::IniFormat);
            QVERIFY(!DocuSearch::prepareWelcomeForProfile(s, true));
            QVERIFY(s.value("welcomeDone").toBool());
        }
        QSettings restart(path, QSettings::IniFormat);
        QVERIFY(!DocuSearch::prepareWelcomeForProfile(restart, false));
    }
    void legacySettingsWithoutIndex() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("legacy-settings.ini");
        {
            QSettings s(path, QSettings::IniFormat);
            s.setValue("geometry", QByteArray("fixture"));
            s.setValue("welcomeDone", false);
            s.sync();
            QVERIFY(!DocuSearch::prepareWelcomeForProfile(s, false));
            QCOMPARE(s.value("geometry").toByteArray(), QByteArray("fixture"));
            QVERIFY(s.value("welcomeDone").toBool());
        }
        QSettings restart(path, QSettings::IniFormat);
        QVERIFY(!DocuSearch::prepareWelcomeForProfile(restart, false));
    }
};
QTEST_MAIN(TestWelcomeSettings)
#include "tst_WelcomeSettings.moc"
