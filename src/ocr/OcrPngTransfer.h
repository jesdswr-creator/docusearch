#pragma once
#include "OcrTransferPolicy.h"
#include <QFile>
#include <QImage>
#include <QImageWriter>
#include <atomic>

namespace DocuSearch {

inline bool preferFastOcrPng(const QImage& image) {
    return !image.isNull() &&
           preferFastOcrPngDimensions(image.width(), image.height(), image.sizeInBytes());
}

// One open temporary file, no full compressed QByteArray, raster copy or
// additional helper. Qt 6.10.3's PNG writer maps compression 20 to zlib
// level 1; the image's original dimensions, format, pixels and metadata
// follow the same PNG encoding path as the legacy QImage::save.
inline OcrPngWriteResult writeOcrPng(QFile& file, const QImage& image,
                                     const std::atomic<bool>* cancel = nullptr,
                                     qint64 limit = kOcrTransferLimit) {
    const auto cancelled = [&] { return cancel && cancel->load(); };
    if (cancelled()) return OcrPngWriteResult::Cancelled;
    if (!file.isOpen() || !file.isWritable() || file.pos() != 0 ||
        file.size() != 0 || image.isNull()) return OcrPngWriteResult::Failed;
    const auto write = [&](bool fast) {
        bool ok = false;
        if (fast) {
            QImageWriter writer(&file, "PNG");
            writer.setCompression(kFastOcrPngCompression);
            ok = writer.write(image);
        } else {
            ok = image.save(&file, "PNG");
        }
        // QImageWriter may not report a final device flush error itself.
        return ok && file.flush() && file.error() == QFileDevice::NoError;
    };
    const auto reset = [&] {
        if (!file.resize(0) || !file.seek(0)) return false;
        file.unsetError();
        return file.size() == 0;
    };
    return runOcrPngTransfer(preferFastOcrPng(image), limit, write, reset,
                             [&] { return file.size(); }, cancelled);
}
} // namespace DocuSearch
