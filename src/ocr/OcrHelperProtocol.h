#pragma once
#include <QByteArray>
#include <QString>
#include <optional>

namespace DocuSearch {
// The Qt caller sends exactly one image. A malformed/truncated frame or an
// explicit failure never becomes searchable text, regardless of its contents.
inline std::optional<QString> parseSingleOcrReply(const QByteArray& frame) {
    const qsizetype a = frame.indexOf('\n');
    if (a < 0 || !frame.startsWith("===FILE===")) return std::nullopt;
    const qsizetype b = frame.indexOf('\n', a + 1);
    if (b < 0 || frame.mid(a + 1, b - a - 1) != "===STATUS===OK") return std::nullopt;
    const qsizetype c = frame.indexOf('\n', b + 1);
    if (c < 0 || !frame.mid(b + 1, c - b - 1).startsWith("===BYTES===")) return std::nullopt;
    bool valid = false;
    const qlonglong bytes = frame.mid(b + 12, c - b - 12).toLongLong(&valid);
    if (!valid || bytes < 0 || bytes > frame.size() - c - 1) return std::nullopt;
    const qsizetype end = c + 1 + static_cast<qsizetype>(bytes);
    if (frame.mid(end) != "\n===END===\n") return std::nullopt;
    return QString::fromUtf8(frame.mid(c + 1, static_cast<qsizetype>(bytes)));
}
}
