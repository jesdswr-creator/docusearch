# Docu-Search 1.8.1 — source, Qt licences and rebuilding

Docu-Search is distributed under the BSD 3-Clause licence (see LICENSE).
Qt 6.10.3 is dynamically linked under its GNU LGPLv3 terms.
Full GPLv3, LGPLv3 and third-party notices are included in the licenses directory.

## Exact source

The corresponding Docu-Search 1.8.1 source is available at https://github.com/jesdswr-creator/docusearch,
including CMakeLists.txt, vcpkg.json, scripts and the Windows build workflow.
The release package contains the exact source revision in SOURCE-PROVENANCE.txt.

Qt base and Qt SVG 6.10.3 source (vendor-published SHA-256):
- https://download.qt.io/archive/qt/6.10/6.10.3/submodules/qtbase-everywhere-src-6.10.3.tar.xz
  SHA256 383dc907816338f0cba72088a524c07458dfc69ce684ca9132fcc4fe91c24b0b
- https://download.qt.io/archive/qt/6.10/6.10.3/submodules/qtsvg-everywhere-src-6.10.3.tar.xz
  SHA256 b3223fe005f6a4c7f21f34e4ee6ce0094737cff9503ba15bbb171ac18794f76d

These are direct version-specific upstream downloads; the shipped Qt build's
available configuration summaries are included in SOURCE-PROVENANCE.txt.
The Qt modules and plug-ins are not modified by Docu-Search. If an exact source
download is unavailable, use the project's support channel to request it.
This source access is not conditioned on buying a commercial Qt licence.

## Build and relink on your own Windows computer

The Store's signed application installation is protected by Windows. Do not
alter the protected installation, disable signature enforcement, or obtain
publisher signing keys. Build a standalone executable from the public BSD
application source and compatible shared Qt libraries in a writable directory.
The application's source and applicable open-source terms permit such use.

1. Build Qt 6.10.3 base and SVG as shared release libraries for Windows x64,
   using Microsoft Visual Studio 2022 C++ toolset, CMake and Ninja, following
   https://doc.qt.io/qt-6.10/windows-building.html. Use the shipped vendor
   configuration information and compatible enabled features. Modify the Qt
   source as desired, and keep a copy of your changes and applicable licences.
2. Build Docu-Search from the exact source revision. Use the same build
   prerequisites as .github/workflows/build.yml: MSVC x64, vcpkg x64-windows
   with SQLite3 3.55.0/FTS5 and zlib 1.4, PDFium chromium/8044,
   ONNX Runtime CPU x64 1.18.1, the locally bundled BGE model revision
   5c38ec7c405ec4b44b94cc5a9bb96e735b38267a.
   Configure CMAKE_PREFIX_PATH to your modified compatible Qt installation,
   PDFIUM_ROOT and ONNXRUNTIME_ROOT to the respective packages.

   ```powershell
   cmake -B build -S . -DCMAKE_TOOLCHAIN_FILE="$env:VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" -DCMAKE_PREFIX_PATH="$env:MODIFIED_QT_ROOT" -DVCPKG_TARGET_TRIPLET=x64-windows -DVCPKG_MANIFEST_MODE=ON -DDOCUSEARCH_BUILD_TESTS=ON -DDOCUSEARCH_PREVIEW_ENABLE_TESTS=ON -DDOCUSEARCH_ENABLE_TESSERACT=OFF -DDOCUSEARCH_ENABLE_PDFIUM=ON -DPDFIUM_ROOT="$env:PDFIUM_ROOT" -DDOCUSEARCH_HAS_ONNXRUNTIME=ON -DONNXRUNTIME_ROOT="$env:ONNXRUNTIME_ROOT"
   cmake --build build --config Release
   ctest --test-dir build -C Release --output-on-failure
   ```
3. Follow the workflow deployment steps for libraries/plugins/model and
   notices. Use windeployqt from your modified Qt installation. Install
   documented OS/compiler prerequisites. Do not copy unrelated OS system
   DLLs; Windows supplies ICU. All replacement Qt modules and plugins
   must be interface-compatible. Run your executable from its own
   writable folder. No Store entitlement or publisher certificate is
   required to build or run the public BSD application source.
4. The repository includes scripts/test-qt-relink.ps1, the CI diagnostic
   procedure to build a modified Qt SVG library and test replacement in
   an isolated writable copy of the running application. It does not
   alter the actual Store package, original Qt installation, or any user
   library. Check the run results for what has been verified; the full
   Qt-base rebuild on every supported Windows version is not implied.

You may modify, relink, debug and redistribute in accordance with the BSD,
LGPL and other applicable component licences. No additional permission is
required from the Docu-Search publisher to exercise those granted rights.
