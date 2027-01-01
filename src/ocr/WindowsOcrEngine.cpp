// ============================================================
// WindowsOcrEngine.cpp - Windows.Media.Ocr wrapper via helper exe
// ============================================================
//
// Wraps the docusearch_ocr_helper.exe subprocess. The helper uses
// C++/WinRT to call Windows.Media.Ocr.OcrEngine.RecognizeAsync —
// the same OCR engine that powers Windows Search, Snipping Tool,
// and the Photos app.
//
// Availability model:
//   Windows.Media.Ocr is part of the Windows 10+ runtime. The only
//   file we ship is the helper exe. No DLLs, no model files, no
//   install scripts.
//
// Class name WindowsOcrEngine is kept for backward compatibility
// with existing code that references it.
// ============================================================

#include "WindowsOcrEngine.h"
#include "OcrHelperProtocol.h"
#include "OcrPngTransfer.h"
#include "../core/Logger.h"

#include <QImage>
#include <QFileInfo>
#include <QDir>
#include <QCoreApplication>
#include <QFile>
#include <QProcess>
#include <QDateTime>
#include <QElapsedTimer>
#include <QTemporaryFile>
#include <QStringList>
#include <atomic>

namespace DocuSearch {

WindowsOcrEngine::WindowsOcrEngine() = default;
WindowsOcrEngine::~WindowsOcrEngine() = default;

WindowsOcrEngine& WindowsOcrEngine::instance() {
    static WindowsOcrEngine inst;
    static const bool initialCheck = (inst.init(), true);
    Q_UNUSED(initialCheck);
    return inst;
}

bool WindowsOcrEngine::init() {
    const QString appDir = QCoreApplication::applicationDirPath();
    const QString helper = appDir + "/docusearch_ocr_helper.exe";

    if (!QFileInfo::exists(helper)) {
        DS_WARN("OCR", "OCR helper exe not found: " + helper);
        initialized_ = false;
        return false;
    }

    // Windows.Media.Ocr is always available on Windows 10 1809+.
    // We optimistically mark available_=true so the status bar shows
    // "Ready" until/unless a real OCR call surfaces a "no language
    // packs" message from the helper.
    available_ = true;
    noLanguagePacks_ = false;
    initialized_ = true;
    DS_INFO("OCR", "Windows.Media.Ocr helper present — OCR available.");
    return true;
}

OcrResult WindowsOcrEngine::ocrImage(const QImage& img, const std::atomic<bool>* cancel) {
    if (cancel && cancel->load()) return OcrResult::cancelled();
    if (!initialized_) return OcrResult::failure(QStringLiteral("OCR helper not initialized"));
    if (img.isNull()) return OcrResult::failure(QStringLiteral("Cannot decode image"));
    // Unique OS-created file, automatically removed on every exit path.
    QTemporaryFile file(QDir::tempPath() + QStringLiteral("/docusearch_ocr_XXXXXX.png"));
    if (!file.open()) return OcrResult::failure(QStringLiteral("Cannot create temporary OCR image"));
    const QString path = file.fileName();
    switch (writeOcrPng(file, img, cancel)) {
    case OcrPngWriteResult::Cancelled: return OcrResult::cancelled();
    case OcrPngWriteResult::TooLarge:
        return OcrResult::failure(QStringLiteral("Encoded OCR image exceeds 20 MiB"));
    case OcrPngWriteResult::Failed:
        return OcrResult::failure(QStringLiteral("Cannot encode OCR image"));
    case OcrPngWriteResult::Ready: break;
    }
    file.close();
    return ocrFile(path, cancel);
}

OcrResult WindowsOcrEngine::ocrFile(const QString& path, const std::atomic<bool>* cancel) {
    if (cancel && cancel->load()) return OcrResult::cancelled();
    if (!initialized_) return OcrResult::failure(QStringLiteral("OCR helper not initialized"));
    if (!QFileInfo::exists(path)) return OcrResult::failure(QStringLiteral("File missing or inaccessible"));

    // Normalize to native Windows separators. The OCR helper exe calls
    // WinRT's StorageFile::GetFileFromPathAsync which throws
    // IllegalArgumentException ("The path contains one or more invalid
    // characters") when the path uses forward slashes — even though
    // CreateFileW and most Win32 APIs accept them. This is the fix
    // for the bug reported as:
    //   "The specified path (C:/Users/.../Temp/docusearch_ocr_page_0.png)
    //    contains one or more invalid characters."
    const QString nativePath = QDir::toNativeSeparators(path);

    const QString helper = QCoreApplication::applicationDirPath() + "/docusearch_ocr_helper.exe";

    QProcess proc;
    proc.setProgram(helper);
    proc.setArguments({nativePath});
    proc.setWorkingDirectory(QCoreApplication::applicationDirPath());

    proc.start();
    if (!proc.waitForStarted(5000)) {
        DS_WARN("OCR", "Failed to start OCR helper");
        return OcrResult::failure(QStringLiteral("OCR helper could not start"));
    }
    const auto waited=waitForOcrHelper(proc,120000,cancel);
    if(waited!=OcrWaitResult::Finished) {
        if(waited==OcrWaitResult::TimedOut) DS_WARN("OCR","OCR helper timed out");
        return classifyOcrHelperResult(QProcess::CrashExit,1,{},waited==OcrWaitResult::TimedOut,waited==OcrWaitResult::Cancelled);
    }

    // Capture stderr so we can surface setup errors in the log.
    bool missingLanguagePacks = false;
    const QByteArray stderrBytes = proc.readAllStandardError();
    if (!stderrBytes.isEmpty()) {
        const QString err = QString::fromUtf8(stderrBytes).trimmed();
        // The helper prints "[OCR] ..." info messages to stderr. Only
        // log as warning if it actually looks like an error.
        if (err.contains("ERROR", Qt::CaseInsensitive) ||
            err.contains("not found", Qt::CaseInsensitive)) {
            DS_WARN("OCR", "Helper stderr: " + err);
        } else {
            DS_INFO("OCR", "Helper stderr: " + err);
        }

        // Surface the "no OCR language packs" condition to the status bar.
        if (err.contains("No OCR language", Qt::CaseInsensitive)) {
            missingLanguagePacks = true;
            noLanguagePacks_ = true;
            available_ = false;
        }
    }

    auto result = classifyOcrHelperResult(proc.exitStatus(), proc.exitCode(), proc.readAllStandardOutput());
    if (!result.succeeded()) {
        if (missingLanguagePacks) result.diagnostic = QStringLiteral("No OCR language packs installed");
        DS_WARN("OCR", result.diagnostic);
    } else {
        available_ = true;
        noLanguagePacks_ = false;
    }
    return result;
}

QStringList WindowsOcrEngine::availableLanguages() {
    // Windows.Media.Ocr exposes the installed OCR language packs via
    // OcrEngine::AvailableRecognizerLanguages(). We don't want to spawn
    // the helper just to list languages, so we return the common set
    // here. For an exact list, the Settings dialog calls this and shows
    // "Multi-language auto-detect" — the helper picks the user's
    // profile languages at startup.
    return {"auto", "en", "en-US", "en-GB", "zh", "zh-Hans-CN",
            "zh-Hant-TW", "ja", "ko", "de", "fr", "es", "it", "pt",
            "ru", "ar", "hi"};
}

bool WindowsOcrEngine::isAvailable() const {
    return available_ && !noLanguagePacks_;
}

} // namespace DocuSearch
