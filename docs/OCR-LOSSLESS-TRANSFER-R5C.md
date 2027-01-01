# Lossless OCR temporary PNG transfer (R5c source checkpoint)

Scope: optimize only the existing image-to-temporary-PNG handoff to
Windows.Media.Ocr. No OCR resolution, pixel values, rotation passes,
language, page cap, worker count, admission limits or helper protocol
change. This is not an OCR quality or measured Windows speed claim.

Qt 6.10.3 source review (official tag): qimagewriter.cpp lines 216-223,
607-640; qpnghandler.cpp lines 150-159, 719-725 and 953-967:
https://github.com/qt/qtbase/blob/v6.10.3/src/gui/image/qimagewriter.cpp
https://github.com/qt/qtbase/blob/v6.10.3/src/gui/image/qpnghandler.cpp
The default leaves libpng's compression level unspecified; explicit
QImageWriter compression 20 maps to zlib level 1 (20*9/91, integer).
The encoder's pixels, metadata and row conversions are unchanged.
The same file is used, without an extra complete raster or encoded array.

Fast encoding is limited to inputs whose actual raw bytes and potential
four-byte raster both fit 18 MiB. The dimension check is overflow-safe.
Larger images use the original PNG writer. Fast oversize/failure retries
the original encoder only after successfully truncating/rewinding the
same file. Empty, failed, or unflushable output is rejected; both encoders
must produce at most 20 MiB before starting the helper (same shared
constant as the helper's file-size guard). Cancellation before/during
an encode prevents a second encode and/or helper start. Qt's PNG write
itself is synchronous and is not interrupted mid-encode; the existing
helper cancellation applies once invoked.

Independent synthetic Pillow RGB PNG encoding benchmark on the cloud,
1240x1754 pixels, median of five file writes (milliseconds / bytes):
- Clean synthetic text: level 6 80.1 ms / 233180 B; level 1 43.4 ms / 266924 B.
- Noisy synthetic text: 857.4 ms / 3429892 B; 166.8 ms / 2941608 B.
- Gradient: 52.4 ms / 10396 B; 28.2 ms / 34129 B.
All decoded pixels equal the original. This is three synthetic images
through Pillow/libpng-style zlib, not Qt, WinRT OCR, actual documents,
end-to-end performance, or measured memory improvement. Faster encoding
can produce larger temporary files (content dependent). Native tests
must measure wall/CPU, helper+parent peak/private RAM and output parity.

Regression targets: tst_OcrTransferPolicy (compiled standalone cloud,
28 checks including dimension/overflow, exact cap, partial/failed write
fallback, failed reset, oversize, cancellation), tst_OcrHelper (native
pending: six pixel formats, rotations, exact decoded pixels, color/DPI,
offset/text metadata, large-image legacy byte equivalence, inherited
QFile short/failing write, strict cap, cancellation, real WinRT blank
and known-text exact result comparison). Also run prior combined R5c
native and physical 4 GB/16 GB validation checklist. No live app or
Store release was changed.
