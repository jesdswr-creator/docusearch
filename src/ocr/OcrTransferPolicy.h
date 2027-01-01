#pragma once
#include <cstdint>

namespace DocuSearch {
inline constexpr std::int64_t kOcrTransferLimit = 20ll * 1024 * 1024;
inline constexpr std::int64_t kFastOcrRawBudget = 18ll * 1024 * 1024;
inline constexpr int kFastOcrPngCompression = 20;

enum class OcrPngWriteResult { Ready, Failed, TooLarge, Cancelled };

// The actual raster size counts 16-bit pixels/scanline padding; the
// four-byte row budget also accounts for conversion of smaller formats.
// Division avoids overflowing on a hostile or invalid dimension.
constexpr bool preferFastOcrPngDimensions(std::int64_t width, std::int64_t height,
                                          std::int64_t bytes) {
    return width > 0 && height > 0 && bytes > 0 && bytes <= kFastOcrRawBudget &&
           width <= kFastOcrRawBudget / 4 / height;
}

// The writer streams into a single fresh file. On fast failure/oversize,
// truncate that same file before trying the legacy encoding. Cancellation
// never starts another encode or permits a helper invocation.
template<class Writer, class Reset, class Size, class IsCancelled>
OcrPngWriteResult runOcrPngTransfer(bool fast, std::int64_t limit,
                                    Writer write, Reset reset, Size size,
                                    IsCancelled cancelled) {
    using R = OcrPngWriteResult;
    if (cancelled()) return R::Cancelled;
    if (limit <= 0) return R::Failed;
    if (fast) {
        const bool ok = write(true);
        if (cancelled()) return R::Cancelled;
        const auto bytes = size();
        if (ok && bytes > 0 && bytes <= limit) return R::Ready;
        if (!reset()) return R::Failed;
        if (cancelled()) return R::Cancelled;
    }
    const bool ok = write(false);
    if (cancelled()) return R::Cancelled;
    const auto bytes = size();
    if (!ok || bytes <= 0) return R::Failed;
    return bytes <= limit ? R::Ready : R::TooLarge;
}
} // namespace DocuSearch
