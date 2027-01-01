// ============================================================
// FileUtils.cpp
// ============================================================

#include "FileUtils.h"
#include "Constants.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QDateTime>
#include <QCryptographicHash>
#include <QCoreApplication>

#ifdef Q_OS_WIN
#  include <windows.h>
#  include <shlwapi.h>
#endif

#include <functional>

namespace DocuSearch {
namespace FileUtils {

QString extensionOf(const QString& path) {
    const int dot = path.lastIndexOf('.');
    if (dot < 0) return {};
    // Don't treat trailing dot as ext
    QString ext = path.mid(dot + 1).toLower();
    if (ext.contains('/') || ext.contains('\\')) return {};
    return ext;
}

bool hasExtension(const QString& path, const QStringList& exts) {
    const QString e = extensionOf(path);
    return exts.contains(e, Qt::CaseInsensitive);
}

bool isUnderAny(const QString& path, const QStringList& excludes) {
    // Normalize both path and exclude to forward slashes for comparison,
    // so the function works identically on Windows (backslash) and POSIX
    // (forward slash). We compare case-insensitively because Windows paths
    // are case-insensitive and the cost is negligible for short strings.
    auto normalize = [](QString s) {
        s = s.trimmed();
        if (s.isEmpty()) return QString();
        s = QDir::cleanPath(s.replace('\\', '/')).toLower();
        if (!s.endsWith('/')) s += '/';
        return s;
    };
    const QString n = normalize(QDir::toNativeSeparators(path));
    for (const auto& ex : excludes) {
        const QString prefix=normalize(ex);
        if (!prefix.isEmpty() && n.startsWith(prefix, Qt::CaseInsensitive)) return true;
    }
    return false;
}

QString toNative(const QString& path) {
    return QDir::toNativeSeparators(path);
}

bool isReparsePoint(const QString& path) {
    const QFileInfo fi(path);
    if (fi.isSymLink()) return true;
#ifdef Q_OS_WIN
    // NTFS junctions, mount points and other reparse entries are not ordinary
    // directories. Inspect their attributes without following the target.
    QString native=QDir::toNativeSeparators(fi.absoluteFilePath());
    if (!native.startsWith(QStringLiteral("\\\\?\\"))) {
        if (native.startsWith(QStringLiteral("\\\\")))
            native=QStringLiteral("\\\\?\\UNC\\")+native.mid(2);
        else native=QStringLiteral("\\\\?\\")+native;
    }
    const DWORD attrs=GetFileAttributesW(reinterpret_cast<LPCWSTR>(native.utf16()));
    if (attrs==INVALID_FILE_ATTRIBUTES) return fi.exists(); // uncertain existing entry: fail closed
    return (attrs&FILE_ATTRIBUTE_REPARSE_POINT)!=0;
#else
    return false;
#endif
}

bool hasReparseAncestor(const QString& path,const QString& root) {
    const QDir base(QFileInfo(root).absoluteFilePath());
    const QString relative=base.relativeFilePath(QFileInfo(path).absoluteFilePath());
    if (QDir::isAbsolutePath(relative)||relative==".."||relative.startsWith("../")) return true;
    QString current=base.absolutePath();
    if (isReparsePoint(current)) return true;
    for (const auto& part:relative.split('/',Qt::SkipEmptyParts)) {
        if (part==".") continue;
        current=QDir(current).filePath(part);
        if (isReparsePoint(current)) return true;
    }
    return false;
}

bool isSafeTraversalRoot(const QString& root) {
    if (!QDir::isAbsolutePath(root)) return false;
    const QString absolute=QDir::cleanPath(QDir::fromNativeSeparators(root));
    QString boundary=QStringLiteral("/");
#ifdef Q_OS_WIN
    if (absolute.size()>=3 && absolute.at(1)==':' && absolute.at(2)=='/')
        boundary=absolute.left(3);
    else if (absolute.startsWith("//")) {
        const auto parts=absolute.mid(2).split('/',Qt::SkipEmptyParts);
        if (parts.size()<2) return false;
        boundary="//"+parts.at(0)+"/"+parts.at(1);
    } else return false;
#endif
    return !hasReparseAncestor(absolute,boundary);
}

void walkDirectory(const QString& root,
                   const QStringList& excludeDirs,
                   const std::function<bool(const QFileInfo&)>& callback) {
    // Explicit stack: pruning before enumeration prevents walking excluded
    // subtrees and following links outside the authorized folder.
    const QString absolute=QFileInfo(root).absoluteFilePath();
    if (!isSafeTraversalRoot(root)||isUnderAny(absolute,excludeDirs)||!QFileInfo(absolute).isDir()) return;
    QStringList pending{absolute};
    while (!pending.isEmpty()) {
        const QString folder=pending.takeLast();
        if (isUnderAny(folder,excludeDirs)||hasReparseAncestor(folder,absolute)) continue;
        QDirIterator it(folder,QDir::Files|QDir::Dirs|QDir::NoDotAndDotDot,QDirIterator::NoIteratorFlags);
        while (it.hasNext()) {
            it.next();
            const QFileInfo info=it.fileInfo();
            const QString abs=info.absoluteFilePath();
            if (isUnderAny(abs,excludeDirs)||info.isHidden()||isReparsePoint(abs)) continue;
            if (info.isDir()) pending.append(abs);
            else if (info.isFile()&&!hasReparseAncestor(abs,absolute)&&!callback(info)) return;
        }
    }
}

QString sha256OfFile(const QString& path, qint64 maxBytes) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return {};
    QCryptographicHash h(QCryptographicHash::Sha256);
    constexpr qint64 kBuf = 1 << 16;
    QByteArray buf;
    qint64 total = 0;
    for (;;) {
        const qint64 want = maxBytes > 0 ? qMin(kBuf, maxBytes - total) : kBuf;
        if (want <= 0) break;
        buf = f.read(want);
        if (f.error() != QFileDevice::NoError) return {};
        if (buf.isEmpty()) {
            if (!f.atEnd()) return {};
            break;
        }
        h.addData(buf);
        total += buf.size();
        if (maxBytes > 0 && total >= maxBytes) break;
    }
    return h.result().toHex();
}

QByteArray readHead(const QString& path, qint64 maxBytes) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return {};
    return f.read(maxBytes);
}

QDateTime filetimeToQDateTime(quint64 filetime) {
    // FILETIME is 100-ns intervals since 1601-01-01 UTC
    const qint64 unix100ns = static_cast<qint64>(filetime) - 116444736000000000LL;
    const qint64 ms = unix100ns / 10000;
    return QDateTime::fromMSecsSinceEpoch(ms);
}

bool isReadableFile(const QString& path) {
    const QFileInfo fi(path);
    if (!fi.exists() || !fi.isFile()) return false;
    if (fi.isHidden()) return false;
    return fi.isReadable();
}

}} // namespace DocuSearch::Utils
