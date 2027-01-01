// ============================================================
// main.cpp — Clean, minimal entry point for DocuSearch
// ============================================================

#include "core/Config.h"
#include "core/Constants.h"
#include "core/Logger.h"
#include "core/SehTranslator.h"
#include "core/CrashHandler.h"
#include "core/SystemProfile.h"
#include "core/TierConfig.h"
#include "database/Database.h"
#include "database/Schema.h"
#include "ui/MainWindow.h"
#include "ui/NativeSplash.h"

#include <QApplication>
#include <QStyleFactory>
#include <QPalette>
#include <QColor>
#include <QIcon>
#include <QThread>
#include <QThreadPool>
#include <QTimer>
#include <QElapsedTimer>
#include <QSharedMemory>
#include <QSettings>
#include <QStandardPaths>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QCryptographicHash>
#include <QMessageBox>
#include <QFuture>
#include <QFutureWatcher>
#include <QtConcurrent>
#include <memory>
#include <stdexcept>

using namespace DocuSearch;

int main(int argc, char* argv[]) {
    // Install the crash handler FIRST — before anything that might crash.
    DocuSearch::installCrashHandler();
    DocuSearch::installSehTranslator();

    // Detect system profile (constructs the process-wide singleton on
    // this thread so Database::open on the splash worker can read it
    // without a first-call race).
    const SystemProfile profile = SystemProfiler::instance()->profile();
    DS_INFO("App", QString("Detected system: %1").arg(SystemProfiler::tierName(profile.tier)));

    const TierConfig tierCfg = TierConfigManager::getConfig(profile.tier);
    const int maxThreads = tierCfg.extractionWorkers + 2;
    QThreadPool::globalInstance()->setMaxThreadCount(maxThreads);
    QThreadPool::globalInstance()->setStackSize(tierCfg.threadStackSize * 1024);

    QApplication::setHighDpiScaleFactorRoundingPolicy(
        Qt::HighDpiScaleFactorRoundingPolicy::Round);

    QApplication app(argc, argv);
    app.setApplicationName(Constants::kAppName);
    app.setApplicationDisplayName(Constants::kAppDisplayName);
    app.setApplicationVersion(Constants::kAppVersion);
    app.setOrganizationName(Constants::kOrgName);
    app.setOrganizationDomain(Constants::kOrgDomain);

    // A deliberately opt-in isolated profile for acceptance testing.
    // A new empty directory is required; a marked existing profile can reopen.
    // Never redirect the normal installed app automatically.
    QString instanceKey = QStringLiteral("docusearch-single-instance");
    const QString profileArg = qEnvironmentVariable("DOCUSEARCH_TEST_PROFILE");
    if (!profileArg.isEmpty()) {
        QDir dir(profileArg);
        if (!QDir::isAbsolutePath(profileArg) ||
            (!dir.exists() && !QDir().mkpath(profileArg))) return 2;
        const QString canonical = QFileInfo(dir.absolutePath()).canonicalFilePath();
        if (canonical.isEmpty()) return 2;
        QFile marker(canonical + "/.docusearch-acceptance-profile");
        const QString expected = QStringLiteral("DocuSearch isolated profile v1");
        if (!marker.exists()) {
            if (!dir.entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden).isEmpty())
                return 2;
            if (!marker.open(QIODevice::WriteOnly | QIODevice::NewOnly)) return 2;
            if (marker.write(expected.toUtf8()) != expected.toUtf8().size()) return 2;
            marker.close();
        } else {
            if (!marker.open(QIODevice::ReadOnly) || marker.readAll() != expected.toUtf8())
                return 2;
            marker.close();
        }
        qputenv("DOCUSEARCH_TEST_PROFILE", canonical.toUtf8());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, canonical + "/settings");
        QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, canonical + "/settings-system");
        QStandardPaths::setTestModeEnabled(true);
        instanceKey += "-" + QString::fromLatin1(QCryptographicHash::hash(
            canonical.toUtf8(), QCryptographicHash::Sha256).toHex());
    }
    // ── v1.7.8: SINGLE-INSTANCE GUARD ──
    auto* instanceGuard = new QSharedMemory(instanceKey);
    bool anotherInstance = false;
    if (instanceGuard->attach(QSharedMemory::ReadOnly)) {
        anotherInstance = true;
        instanceGuard->detach();
    } else if (!instanceGuard->create(1)) {
        anotherInstance = true;
    }
    if (anotherInstance) {
        QMessageBox::warning(nullptr, QStringLiteral("Docu-Search"),
            QStringLiteral("Docu-Search is already running.\n\n"
                           "Close the other Docu-Search window (it may be "
                           "minimized to the taskbar) and try again."));
        delete instanceGuard;
        return 0;
    }

    // Initialize the logger AFTER QApplication.
    DocuSearch::Logger::instance().init(
        DocuSearch::Config::instance().logDir(),
#ifdef QT_NO_DEBUG
        DocuSearch::LogLevel::Info,
#else
        DocuSearch::LogLevel::Debug,
#endif
        /*mirrorToStderr=*/false);

    DS_INFO("App", QString("Detected system: %1 | %2 GB RAM | %3 cores%4")
                      .arg(SystemProfiler::tierName(profile.tier))
                      .arg(profile.totalRAM / (1LL << 30))
                      .arg(profile.cpuCores)
                      .arg(profile.hasSSD ? QStringLiteral(" | SSD")
                                          : QStringLiteral(" | HDD")));

    app.setWindowIcon(QIcon(":/icons/DocuSearch-256.png"));
    QApplication::setStyle(QStyleFactory::create("Fusion"));

    // ── Splash screen: show IMMEDIATELY ──
    const AppSettings saved = DocuSearch::Config::instance().load();
    DocuSearch::NativeSplash splash;
    {
        DocuSearch::SplashThemeColors c;
        if (saved.darkMode) {
            c.cardTop    = QColor("#1b212b");
            c.cardBottom = QColor("#2b3547");
            c.title      = QColor("#e8edf5");
            c.muted      = QColor("#97a3b8");
            c.caption    = QColor("#cbd5e1");
            c.accent     = QColor("#4d8df6");
            c.slot       = QColor(255, 255, 255, 28);
            c.shadow     = QColor(2, 8, 20, 120);
        } else {
            c.cardTop    = QColor("#ffffff");
            c.cardBottom = QColor("#f2f4f8");
            c.title      = QColor("#151f2c");
            c.muted      = QColor("#667188");
            c.caption    = QColor("#3f4b5e");
            c.accent     = QColor("#2563eb");
            c.slot       = QColor(21, 31, 44, 26);
            c.shadow     = QColor(21, 31, 44, 50);
        }
        splash.setThemeColors(c);
    }
    splash.show();
    app.processEvents();

    // ── Theme-aware startup palette ──
    QPalette pal;
    if (saved.darkMode) {
        pal.setColor(QPalette::Window,          QColor("#1c1c1c"));
        pal.setColor(QPalette::Base,            QColor("#262626"));
        pal.setColor(QPalette::AlternateBase,   QColor("#2d2d2d"));
        pal.setColor(QPalette::WindowText,      QColor("#f5f5f5"));
        pal.setColor(QPalette::Text,            QColor("#f5f5f5"));
        pal.setColor(QPalette::ButtonText,      QColor("#f5f5f5"));
        pal.setColor(QPalette::Button,          QColor("#2d2d2d"));
        pal.setColor(QPalette::Highlight,       QColor("#4cc2ff"));
        pal.setColor(QPalette::HighlightedText, QColor("#003049"));
        pal.setColor(QPalette::ToolTipBase,     QColor("#2d2d2d"));
        pal.setColor(QPalette::ToolTipText,     QColor("#f5f5f5"));
        pal.setColor(QPalette::Disabled, QPalette::WindowText,  QColor(110, 110, 110));
        pal.setColor(QPalette::Disabled, QPalette::Text,        QColor(110, 110, 110));
        pal.setColor(QPalette::Disabled, QPalette::ButtonText,  QColor(110, 110, 110));
    } else {
        pal.setColor(QPalette::Window,          QColor("#f2f1ee"));
        pal.setColor(QPalette::Base,            QColor("#ffffff"));
        pal.setColor(QPalette::AlternateBase,   QColor("#faf9f7"));
        pal.setColor(QPalette::WindowText,      QColor("#1b1b1b"));
        pal.setColor(QPalette::Text,            QColor("#1b1b1b"));
        pal.setColor(QPalette::ButtonText,      QColor("#1b1b1b"));
        pal.setColor(QPalette::Button,          QColor("#ffffff"));
        pal.setColor(QPalette::Highlight,       QColor("#0067c0"));
        pal.setColor(QPalette::HighlightedText, QColor("#ffffff"));
        pal.setColor(QPalette::ToolTipBase,     QColor("#1b1b1b"));
        pal.setColor(QPalette::ToolTipText,     QColor("#ffffff"));
        pal.setColor(QPalette::Disabled, QPalette::WindowText,  QColor(160, 160, 160));
        pal.setColor(QPalette::Disabled, QPalette::Text,        QColor(160, 160, 160));
        pal.setColor(QPalette::Disabled, QPalette::ButtonText,  QColor(160, 160, 160));
    }
    QApplication::setPalette(pal);

    // ── Construct MainWindow once the event loop is running ──
    std::unique_ptr<DocuSearch::MainWindow> w;
    QElapsedTimer splashClock;
    splashClock.start();
    // v1.7.26: splash floor lowered 1000 ms -> 300 ms. The full second
    // minimum kept the splash on screen long after the window was ready
    // to show; a short floor is enough to avoid a one-frame flash while
    // still letting the fade finish cleanly on fast machines.
    constexpr int kMinSplashMs = 300;

    bool windowShown = false;
    auto showWindowAndDropSplash = [&]() {
        windowShown = true;
        splash.fadeOutAndClose([&w]() {
            if (w) w->show();
        });
        // ── v1.7.25: THE REVEAL NEVER DEPENDS ON ONE MECHANISM ──
        // The splash fade above is the polite, ordered reveal; if it
        // somehow fails to deliver, the window force-shows 1.2 s later.
        // An app that keeps RUNNING but never shows its window (splash
        // gone, nothing on screen, process alive in task manager) is the
        // worst failure a launcher can have — this makes it impossible.
        QTimer::singleShot(1200, &app, [&w]() {
            if (w && !w->isVisible()) {
                DS_WARN("App", "Splash fade did not reveal the window — "
                               "forcing show().");
                w->show();
            }
        });
    };

    // ── v1.7.20: PRE-OPEN THE DATABASE ON A BACKGROUND THREAD ──
    struct StartupDb {
        std::unique_ptr<DocuSearch::Database> db;
        QString error;
    };
    auto startup = std::make_shared<StartupDb>();
    startup->db = std::make_unique<DocuSearch::Database>();
    const QString dbPath = DocuSearch::Config::instance().dbPath();
    // Capture before the background open creates the database.
    const bool offerWelcome = Config::instance().prepareFirstLaunchWelcome(QFileInfo::exists(dbPath));

    auto* dbWatch = new QFutureWatcher<void>(&app);
    QObject::connect(dbWatch, &QFutureWatcher<void>::finished, &app,
        [&app, &w, &splash, &splashClock, &showWindowAndDropSplash, startup, dbWatch, offerWelcome]() {
            dbWatch->deleteLater();
            if (!startup->db || !startup->db->isOpen() || !startup->error.isEmpty()) {
                const QString err = startup->error.isEmpty()
                                        ? QStringLiteral("unknown error")
                                        : startup->error;
                DS_ERROR("App", QString("Startup DB unavailable: %1").arg(err));
                // v1.7.25: fade the splash FIRST, then show the error box.
                // The splash is a WS_EX_TOPMOST layered window — a modal
                // box shown while it is up renders BEHIND it, invisible;
                // the user sees only a splash that never goes away.
                splash.fadeOutAndClose([err]() {
                    QMessageBox::critical(nullptr, QStringLiteral("Database Error"),
                        QStringLiteral("Failed to prepare database:\n") + err);
                    QTimer::singleShot(0, qApp,
                                       []() { QApplication::quit(); });
                });
                return;
            }
            QElapsedTimer ctorClock;
            ctorClock.start();
            try {
                w = std::make_unique<DocuSearch::MainWindow>(
                        std::move(startup->db), offerWelcome);
            } catch (const std::exception& e) {
                DS_ERROR("App", QString("MainWindow construction failed: %1")
                                    .arg(e.what()));
                splash.fadeOutAndClose([]() {
                    QMessageBox::critical(nullptr, QStringLiteral("Startup Error"),
                        QStringLiteral("Docu-Search could not start. Please check the application log."));
                    QTimer::singleShot(0, qApp,
                                       []() { QApplication::quit(); });
                });
                return;
            } catch (...) {
                DS_ERROR("App", "MainWindow construction failed: "
                                "unknown exception");
                splash.fadeOutAndClose([]() {
                    QMessageBox::critical(nullptr, QStringLiteral("Startup Error"),
                        QStringLiteral("Docu-Search could not start. Please check the application log."));
                    QTimer::singleShot(0, qApp,
                                       []() { QApplication::quit(); });
                });
                return;
            }
            DS_INFO("App", QString("MainWindow constructed in %1 ms")
                                .arg(ctorClock.elapsed()));
            const int remain =
                kMinSplashMs - static_cast<int>(splashClock.elapsed());
            if (remain > 0) {
                QTimer::singleShot(remain, &app, showWindowAndDropSplash);
            } else {
                showWindowAndDropSplash();
            }
        });
    dbWatch->setFuture(QtConcurrent::run([startup, dbPath]() {
        QElapsedTimer dbClock;
        dbClock.start();
        QString err;
        if (!startup->db->open(dbPath, &err)) {
            startup->error = err;
            DS_ERROR("App", QString("Background database open failed: %1")
                                .arg(startup->error));
            return;
        }
        if (!DocuSearch::Schema::initialize(*startup->db) ||
            !DocuSearch::Schema::migrate(*startup->db)) {
            startup->error = QStringLiteral("schema initialization failed");
            DS_ERROR("App", "Background schema initialize/migrate failed.");
            return;
        }
        DS_INFO("App", QString("Database pre-opened on the background "
                               "thread in %1 ms").arg(dbClock.elapsed()));
    }));

    // ── v1.7.8: SPLASH SAFETY NET ──
    QTimer::singleShot(30 * 1000, &app, [&splash, &windowShown, &w, &splashClock]() {
        if (!windowShown) {
            DS_WARN("App", QString("Main window not visible %1 ms after "
                                   "launch — dropping the splash so nothing "
                                   "hides behind it.").arg(splashClock.elapsed()));
            splash.fadeOutAndClose();
            // ── v1.7.25: if the window was fully constructed but its
            // reveal was lost (or construction is about to finish),
            // SHOW IT — a running-but-windowless process is worse than
            // a slightly out-of-order reveal.
            if (w && !w->isVisible()) {
                DS_WARN("App", "MainWindow exists but was never shown — "
                               "showing it from the safety net.");
                w->show();
                windowShown = true;
            }
        }
    });

    return app.exec();
}
