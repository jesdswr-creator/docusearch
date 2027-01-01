// ============================================================
// FileWatcher.cpp - Windows ReadDirectoryChangesW implementation
// ============================================================

#include "FileWatcher.h"
#include <cstddef>
#include "../core/Logger.h"
#include "../core/FileUtils.h"
#include "../core/Constants.h"

#ifdef Q_OS_WIN
#  include <windows.h>
#  include <shlwapi.h>
#endif

#include <QFileInfo>
#include <QDir>

namespace DocuSearch {

#ifdef Q_OS_WIN

class WatchThread : public QThread {
public:
    WatchThread(FileWatcher* owner, FileWatcher::WatchCtx* ctx)
        : QThread(owner), owner_(owner), ctx_(ctx) {
        setObjectName(QString("FileWatcher-%1").arg(ctx_->rootDir));
    }
protected:
    void run() override { owner_->workerLoop(ctx_); }
private:
    FileWatcher* owner_;
    FileWatcher::WatchCtx* ctx_;
};

// Helper to convert wide string to QString
static inline QString fromWchar(const wchar_t* w, int len) {
    return QString::fromWCharArray(w, len);
}

#endif // Q_OS_WIN

FileWatcher::FileWatcher(QObject* parent) : QObject(parent) {}

FileWatcher::~FileWatcher() { stop(); }

bool FileWatcher::addWatch(const QString& rootDir) {
#ifdef Q_OS_WIN
    if (!FileUtils::isSafeTraversalRoot(rootDir) || !QFileInfo(rootDir).isDir()) return false;
    const QString native = QDir::toNativeSeparators(rootDir);
    if (isWatched(native)) return true;
    const std::wstring w = native.toStdWString();

    HANDLE h = CreateFileW(
        w.c_str(),
        FILE_LIST_DIRECTORY,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED | FILE_FLAG_OPEN_REPARSE_POINT,
        nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        DS_ERROR("FileWatcher", QString("CreateFileW failed for %1: err=%2")
                 .arg(native).arg(GetLastError()));
        return false;
    }

    BY_HANDLE_FILE_INFORMATION actual{};
    if (!GetFileInformationByHandle(h,&actual) ||
        (actual.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
        CloseHandle(h);
        return false;
    }

    auto ctx = std::make_unique<WatchCtx>();
    ctx->dirHandle = h;
    ctx->overlapped = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!ctx->overlapped) { CloseHandle(h); return false; }
    ctx->buffer.resize(Constants::kFileWatcherBufferBytes);
    ctx->rootDir = native;
    ctx->stopping.store(false);

    auto* thread = new WatchThread(this, ctx.get());
    ctx->thread = thread;
    WatchCtx* raw = ctx.get();
    contexts_.push_back(std::move(ctx));
    thread->start();

    DS_INFO("FileWatcher", QString("Watching: %1").arg(native));
    return true;
#else
    Q_UNUSED(rootDir);
    emit logMessage("FileWatcher not implemented on this platform");
    return false;
#endif
}

void FileWatcher::addWatches(const QStringList& roots) {
    for (const auto& r : roots) addWatch(r);
}

// v1.7.4: stop exactly one root's watch thread. Mirrors the teardown
// sequence of stop() but only for the matching context, then removes it
// from the context list so a later addWatch for the same root starts fresh.
bool FileWatcher::removeWatch(const QString& rootDir) {
    const QString wanted = QDir::toNativeSeparators(rootDir);
#ifdef Q_OS_WIN
    for (auto it = contexts_.begin(); it != contexts_.end(); ++it) {
        if ((*it)->rootDir.compare(wanted, Qt::CaseInsensitive) != 0) continue;
        WatchCtx* ctx = it->get();
        ctx->stopping.store(true);
        CancelIoEx(ctx->dirHandle, nullptr);
        if (ctx->thread && ctx->thread->isRunning()) {
            ctx->thread->quit();
            // The thread must release its OVERLAPPED buffer before the
            // context/handles can be destroyed.
            ctx->thread->wait();
        }
        if (ctx->overlapped) CloseHandle(ctx->overlapped);
        if (ctx->dirHandle != INVALID_HANDLE_VALUE) CloseHandle(ctx->dirHandle);
        contexts_.erase(it);
        DS_INFO("FileWatcher", QString("Stopped watching: %1").arg(wanted));
        return true;
    }
    DS_WARN("FileWatcher", QString("removeWatch: no active watch for %1").arg(wanted));
    return false;
#else
    Q_UNUSED(rootDir);
    return false;
#endif
}

bool FileWatcher::isWatched(const QString& rootDir) const {
    const QString wanted = QDir::toNativeSeparators(rootDir);
#ifdef Q_OS_WIN
    for (const auto& ctx : contexts_) {
        if (ctx->rootDir.compare(wanted, Qt::CaseInsensitive) == 0) return true;
    }
#else
    Q_UNUSED(rootDir);
#endif
    return false;
}

void FileWatcher::stop() {
#ifdef Q_OS_WIN
    for (auto& ctx : contexts_) {
        ctx->stopping.store(true);
        CancelIoEx(ctx->dirHandle, nullptr);
    }
    for (auto& ctx : contexts_) {
        if (ctx->thread && ctx->thread->isRunning()) {
            ctx->thread->quit();
            // The thread must release its OVERLAPPED buffer before the
            // context/handles can be destroyed.
            ctx->thread->wait();
        }
    }
    for (auto& ctx : contexts_) {
        if (ctx->overlapped) CloseHandle(ctx->overlapped);
        if (ctx->dirHandle != INVALID_HANDLE_VALUE) CloseHandle(ctx->dirHandle);
    }
    contexts_.clear();
#endif
}

void FileWatcher::workerLoop(WatchCtx* ctx) {
#ifdef Q_OS_WIN
    const DWORD filter = FILE_NOTIFY_CHANGE_FILE_NAME |
                         FILE_NOTIFY_CHANGE_DIR_NAME |
                         FILE_NOTIFY_CHANGE_ATTRIBUTES |
                         FILE_NOTIFY_CHANGE_SIZE |
                         FILE_NOTIFY_CHANGE_LAST_WRITE |
                         FILE_NOTIFY_CHANGE_CREATION |
                         FILE_NOTIFY_CHANGE_SECURITY;

    OVERLAPPED ov{};
    ov.hEvent = ctx->overlapped;

    while (!ctx->stopping.load()) {
        DWORD bytesReturned = 0;
        ZeroMemory(ctx->buffer.data(), ctx->buffer.size());
        ResetEvent(ov.hEvent);

        if (!ReadDirectoryChangesW(
                ctx->dirHandle,
                ctx->buffer.data(),
                static_cast<DWORD>(ctx->buffer.size()),
                TRUE,                       // recursive
                filter,
                &bytesReturned,
                &ov,
                nullptr)) {
            DS_ERROR("FileWatcher", "ReadDirectoryChangesW failed");
            break;
        }

        // Stop can race submission of this request. Cancel this exact
        // OVERLAPPED and wait for its completion before freeing the
        // stack/buffer (CancelIoEx alone is asynchronous).
        if (ctx->stopping.load()) {
            CancelIoEx(ctx->dirHandle,&ov);
            GetOverlappedResult(ctx->dirHandle,&ov,&bytesReturned,TRUE);
            break;
        }
        DWORD waitRc = WaitForSingleObject(ov.hEvent, INFINITE);
        if (ctx->stopping.load()) {
            CancelIoEx(ctx->dirHandle,&ov);
            GetOverlappedResult(ctx->dirHandle,&ov,&bytesReturned,TRUE);
            break;
        }
        if (waitRc != WAIT_OBJECT_0) continue;

        if (!GetOverlappedResult(ctx->dirHandle, &ov, &bytesReturned, FALSE)) {
            const DWORD err = GetLastError();
            // ERROR_NOTIFY_ENUM_DIR: the kernel buffer overflowed —
            // file changes were lost. This happens on deep directory
            // trees or high-frequency changes. We must do a full rescan
            // to catch up.
            // v1.7.4 FIX: the old code set stopping=true and broke out of
            // the loop, which PERMANENTLY killed this root's watch thread —
            // every later change was invisible and the index went stale
            // (deleted/moved files kept showing in search). Now: report,
            // ask the owner to reconcile with a scan, and keep watching.
            if (err == ERROR_NOTIFY_ENUM_DIR) {
                DS_WARN("FileWatcher",
                    "Buffer overflow — some file changes were missed. "
                    "Requesting reconciling rescan; watch stays active.");
                emit rescanRequested(ctx->rootDir);
                // Brief cool-down before re-arming, chopped into short
                // slices so a stop()/removeWatch() request is honored
                // within ~100 ms (a plain Sleep(3000) here would ignore
                // the stop flag and race the handle teardown).
                for (int i = 0; i < 30 && !ctx->stopping.load(); ++i)
                    Sleep(100);
                continue;
            }
            DS_WARN("FileWatcher", "GetOverlappedResult failed");
            continue;
        }
        if (bytesReturned == 0) continue;
        if (bytesReturned>ctx->buffer.size()) {emit rescanRequested(ctx->rootDir);continue;}

        // Iterate FILE_NOTIFY_INFORMATION records. Each record has:
        //   NextEntryOffset (DWORD) - byte offset to the next record, 0 = last
        //   Action              (DWORD)
        //   FileNameLength      (DWORD) - in bytes
        //   FileName[]          (WCHAR[]) - NOT null-terminated
        // For renames, Windows emits an OLD_NAME record immediately followed by a
        // NEW_NAME record. We pair them up so callers see a single renamed() signal.
        BYTE* base = reinterpret_cast<BYTE*>(ctx->buffer.data());
        DWORD pos=0;
        constexpr DWORD headerSize=offsetof(FILE_NOTIFY_INFORMATION,FileName);
        const auto validRecord=[&](DWORD offset) {
            if(offset>bytesReturned || bytesReturned-offset<headerSize)return false;
            const auto* info=reinterpret_cast<const FILE_NOTIFY_INFORMATION*>(base+offset);
            const DWORD remaining=bytesReturned-offset;
            return info->FileNameLength%sizeof(wchar_t)==0 && info->FileNameLength<=remaining-headerSize &&
                (!info->NextEntryOffset || (info->NextEntryOffset>=headerSize+info->FileNameLength &&
                  info->NextEntryOffset<=remaining-headerSize && info->NextEntryOffset%alignof(DWORD)==0));
        };
        const auto fullPath=[&](const FILE_NOTIFY_INFORMATION* info) {
            return ctx->rootDir + (ctx->rootDir.endsWith('\\')?"":"\\") +
                QString::fromWCharArray(info->FileName,info->FileNameLength/sizeof(wchar_t));
        };
        for(;;) {
            if(!validRecord(pos)) {emit rescanRequested(ctx->rootDir);break;}
            const auto* info=reinterpret_cast<const FILE_NOTIFY_INFORMATION*>(base+pos);
            const QString full=fullPath(info);
            DWORD nextOffset=info->NextEntryOffset;
            switch(info->Action) {
            case FILE_ACTION_ADDED: emit fileAdded(full);break;
            case FILE_ACTION_MODIFIED: emit fileModified(full);break;
            case FILE_ACTION_RENAMED_OLD_NAME:
                if(nextOffset && validRecord(pos+nextOffset)) {
                    const auto* next=reinterpret_cast<const FILE_NOTIFY_INFORMATION*>(base+pos+nextOffset);
                    if(next->Action==FILE_ACTION_RENAMED_NEW_NAME) {
                        emit fileRenamed(full,fullPath(next));
                        nextOffset=next->NextEntryOffset ? nextOffset+next->NextEntryOffset : 0;
                        break;
                    }
                }
                // A lone OLD event does not prove a deletion or paired move.
                emit rescanRequested(ctx->rootDir);break;
            case FILE_ACTION_RENAMED_NEW_NAME: emit fileAdded(full);emit rescanRequested(ctx->rootDir);break;
            case FILE_ACTION_REMOVED: emit fileDeleted(full);break;
            default: break;
            }
            if(!nextOffset)break;
            pos+=nextOffset;
        }
    }
#else
    Q_UNUSED(ctx);
#endif
}

} // namespace DocuSearch
