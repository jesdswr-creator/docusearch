cmake_minimum_required(VERSION 3.21)

# ── Pin the Windows SDK to a frozen servicing level (Windows 11 22H2 SDK) ──
# CI evidence: runs #357/#358 (2026-12-02, image win22/20261123.376) fail
# deterministically in Build (Release) while run #356 (2026-09-11, image
# win22/20260907.297) built the very same b829533 fine. Audited the two
# image specs: VC tools identical (component 17.14.36510.44, MSVC runtime
# 14.44.35211), CMake identical (3.22.1/3.31.5/4.1.2), PowerShell patch-only,
# Qt pinned 6.10.3, ONNX pinned 1.18.1, PDFium chromium/8044 headers+exports audited
# against every FPDF* token the code uses, vcpkg stack ABI-consistent.
# The ONLY moved part: the Windows 11 SDK 26100, serviced in place
# (Windows SDK 10.1.26100.7705 -> 10.1.26100.9457; VS component
# 17.14.37011.9 -> 17.14.37902.18). SDK headers are included by nearly
# every translation unit, so a breaking servicing change fails the build
# deterministically. Pinning WindowsTargetPlatformVersion to 10.0.22621.0
# (installed on the image in both Sept and Dec, rarely serviced) insulates
# the build from 26100 drift. Every API the app uses (Windows.Media.Ocr,
# WinRT Foundation/Globalization/Graphics/Storage, propsys, dbghelp, shell)
# predates 22621 — verified by source audit 2026-12-02.
set(CMAKE_SYSTEM_VERSION 10.0.22621.0 CACHE STRING "Windows SDK version" FORCE)

project(DocuSearch
    VERSION 1.8.1
    DESCRIPTION "Offline Intelligent Document Search & OCR System"
    LANGUAGES CXX
)

# ============================================================
# Global settings
# ============================================================
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

# Use Qt6 autogen
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)

# Output to one bin dir for easy runtime
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

# Windows: statically link runtime so the app runs without VC++ redistributable
if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    # /EHa (instead of /EHsc) is REQUIRED for _set_se_translator() to
    # actually catch SEH exceptions in C++ try/catch blocks. Without it,
    # access violations inside Poppler/zlib/Windows.Media.Ocr still bypass our
    # catch handlers and terminate the process. See src/core/SehTranslator.h.
    add_compile_options(/permissive- /W3 /utf-8 /EHa /Zc:__cplusplus)
    add_link_options(/LARGEADDRESSAWARE)
endif()

# ============================================================
# Find dependencies
# ============================================================

# Options to disable the PDF engine entirely. With PDFium OFF, the app
# still works — just without PDF text extraction (PDFs flag as needsOcr
# and go through Windows.Media.Ocr instead).
# OCR is provided by Windows.Media.Ocr (WinRT, ships with the OS).
option(DOCUSEARCH_ENABLE_PDFIUM   "Link PDFium for PDF rendering + text extraction" ON)

# NOTE: Tesseract is no longer used. The DOCUSEARCH_ENABLE_TESSERACT option
# (present in older versions) is a no-op. OCR is provided by Windows.Media.Ocr
# (the official WinRT OCR API) loaded at runtime via a separate helper
# exe (docusearch_ocr_helper).

# Qt 6
find_package(Qt6 REQUIRED COMPONENTS
    Core
    Gui
    Widgets
    Concurrent
    Sql
    Network
    Svg
    PrintSupport
)
qt_standard_project_setup()

# SQLite — prefer system, fall back to amalgamation
find_package(SQLite3 QUIET)
if(NOT SQLite3_FOUND)
    message(STATUS "SQLite3 not found via find_package; using bundled amalgamation.")
    set(SQLITE3_BUNDLED TRUE)
endif()

# OCR — Windows.Media.Ocr (WinRT, ships with Windows 10+), called at runtime
# via a separate helper exe (docusearch_ocr_helper). No build-time OCR
# dependency, no redistributed DLLs, no model files. No licensing risk.

# ============================================================
# Semantic Search (BGE Small EN v1.5 via ONNX Runtime)
# ============================================================
# Optional. When enabled, BGE embeddings power semantic search.
# Disabled by default — users must opt-in via -DDOCUSEARCH_HAS_ONNXRUNTIME=ON
# OR by installing onnxruntime via vcpkg manifest mode.
option(DOCUSEARCH_HAS_ONNXRUNTIME "Enable ONNX Runtime for semantic search" OFF)
find_package(onnxruntime CONFIG QUIET)
if(onnxruntime_FOUND)
    set(DOCUSEARCH_HAS_ONNXRUNTIME ON)
endif()

# PDFium (BSD-3-style via bblanchon/pdfium-binaries) — renders PDFs and
# extracts text. Replaces Poppler (GPL): no GPL obligations for commercial
# distribution, exact page geometry, zero transitive DLL dependencies.
# Point PDFIUM_ROOT at an extracted pdfium-windows-x64 package
# (include/fpdfview.h + lib/pdfium.dll.lib + pdfium.dll).
set(PDFIUM_ROOT "" CACHE PATH "Root of the PDFium SDK (include/ + lib/)")
# PDFium release archives are not consistent about whether the SDK is
# placed directly under the root or under an extra (version/platform)
# directory.  Search recursively as well as the conventional locations;
# otherwise CI can download a valid SDK and silently build without PDFium.
find_path(PDFIUM_INCLUDE_DIR fpdfview.h
    HINTS "${PDFIUM_ROOT}" "$ENV{PDFIUM_ROOT}"
    PATH_SUFFIXES include pdfium/include)
if(NOT PDFIUM_INCLUDE_DIR AND PDFIUM_ROOT)
    file(GLOB_RECURSE PDFIUM_HEADER_CANDIDATES
        "${PDFIUM_ROOT}/fpdfview.h")
    list(LENGTH PDFIUM_HEADER_CANDIDATES PDFIUM_HEADER_COUNT)
    if(PDFIUM_HEADER_COUNT GREATER 0)
        list(GET PDFIUM_HEADER_CANDIDATES 0 PDFIUM_HEADER)
        get_filename_component(PDFIUM_INCLUDE_DIR "${PDFIUM_HEADER}" DIRECTORY)
    endif()
endif()
find_library(PDFIUM_LIBRARY
    NAMES pdfium.dll.lib pdfium
    HINTS "${PDFIUM_ROOT}" "$ENV{PDFIUM_ROOT}"
    PATH_SUFFIXES lib bin)
if(NOT PDFIUM_LIBRARY AND PDFIUM_ROOT)
    file(GLOB_RECURSE PDFIUM_LIBRARY_CANDIDATES
        "${PDFIUM_ROOT}/*.lib")
    list(LENGTH PDFIUM_LIBRARY_CANDIDATES PDFIUM_LIBRARY_COUNT)
    if(PDFIUM_LIBRARY_COUNT GREATER 0)
        list(GET PDFIUM_LIBRARY_CANDIDATES 0 PDFIUM_LIBRARY)
    endif()
endif()
if(DOCUSEARCH_ENABLE_PDFIUM AND PDFIUM_INCLUDE_DIR AND PDFIUM_LIBRARY)
    add_library(Pdfium::Lib INTERFACE IMPORTED)
    set_target_properties(Pdfium::Lib PROPERTIES
        INTERFACE_INCLUDE_DIRECTORIES "${PDFIUM_INCLUDE_DIR}"
        INTERFACE_LINK_LIBRARIES      "${PDFIUM_LIBRARY}"
    )
    set(DOCUSEARCH_HAS_PDFIUM TRUE)
    message(STATUS "PDFium: ${PDFIUM_LIBRARY}")
else()
    if(DOCUSEARCH_ENABLE_PDFIUM)
        message(WARNING "PDFium not found (set PDFIUM_ROOT). PDF preview/extraction will be disabled in this build.")
    endif()
    set(DOCUSEARCH_HAS_PDFIUM FALSE)
endif()

# Minizip (for OOXML .zip reading) — usually bundled with zlib
find_package(ZLIB REQUIRED)

# ============================================================
# OCR Helper — Windows.Media.Ocr (official WinRT OCR API)
# ============================================================
# Standalone console exe that uses C++/WinRT to call
# Windows.Media.Ocr.OcrEngine.RecognizeAsync — the same OCR engine that
# powers Windows Search, the Snipping Tool, and the Photos app.
#
# This is the officially-supported, royalty-free OCR API for any
# Windows app (commercial included — see docs/OCR_LICENSING.md).
#
# Architecture notes:
#   • runtimeobject.lib pulls in /INCLUDE:WINRT_CRT_MAIN which conflicts
#     with Qt's WIN32 entry point. We link it ONLY in the helper exe
#     target (a plain console app — no Qt entry point conflict).
#   • C++/WinRT headers ship with the Windows 10 SDK 17763+. No need to
#     invoke cppwinrt.exe — the Windows SDK is sufficient.
#   • windowsapp.lib provides the unified delay-load thunks for all
#     Windows.* APIs and is the recommended way to consume WinRT.
#
# Nothing else needs to ship with this helper — no DLLs, no model
# files, no install scripts. Windows.Media.Ocr is part of the OS.
#
# v1.7.11: target is Windows-only. It consumes C++/WinRT headers, so on
# non-Windows hosts (CI sanity configures/builds) it can never compile —
# declaring it unconditionally broke exactly the cross-platform checks
# the comments in this file promise.

if(WIN32)
add_executable(docusearch_ocr_helper src/ocr/ocr_helper_main.cpp)
if(MSVC)
    set_property(TARGET docusearch_ocr_helper PROPERTY
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
    # windowsapp.lib = unified WinRT delay-load thunks (recommended).
    # runtimeobject.lib = WinRT apartment init + RoGetActivationFactory.
    target_link_libraries(docusearch_ocr_helper PRIVATE
        windowsapp runtimeobject)
    target_compile_options(docusearch_ocr_helper PRIVATE
        /std:c++20 /W3 /permissive- /utf-8 /EHa /Zc:__cplusplus /await
    )
    target_compile_definitions(docusearch_ocr_helper PRIVATE
        NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE _CRT_SECURE_NO_WARNINGS
    )
endif()
endif()

# ============================================================
# Bundled SQLite3 (fallback)
# ============================================================
if(SQLITE3_BUNDLED)
    set(SQLITE3_AMALGAMATION ${CMAKE_SOURCE_DIR}/third_party/sqlite3/sqlite3.c)
    if(EXISTS ${SQLITE3_AMALGAMATION})
        add_library(sqlite3_bundled STATIC ${SQLITE3_AMALGAMATION})
        target_include_directories(sqlite3_bundled PUBLIC ${CMAKE_SOURCE_DIR}/third_party/sqlite3)
        target_compile_definitions(sqlite3_bundled PRIVATE
            SQLITE_ENABLE_FTS5
            SQLITE_ENABLE_JSON1
            SQLITE_ENABLE_RTREE
            SQLITE_THREADSAFE=1
            SQLITE_HAS_CODEC=0
            SQLITE_OMIT_LOAD_EXTENSION=1
            SQLITE_DEFAULT_MEMSTATUS=0
            SQLITE_DEFAULT_WAL_SYNCHRONOUS=1
            SQLITE_LIKE_DOESNT_MATCH_BLOBS
            SQLITE_DQS=0
            SQLITE_MAX_EXPR_DEPTH=0
            SQLITE_OMIT_DEPRECATED
        )
        add_library(SQLite::SQLite3 ALIAS sqlite3_bundled)
    else()
        message(FATAL_ERROR "SQLite3 amalgamation not found at ${SQLITE3_AMALGAMATION}. "
            "Install SQLite3 dev package or download amalgamation into third_party/sqlite3/.")
    endif()
endif()

# Force dynamic CRT (/MD) to match Qt6EntryPoint.lib which was compiled
# with /MD. Without this, the linker uses static CRT (/MT) from vcpkg's
# static libs, causing:
#   LNK4098: defaultlib 'msvcrt.lib' conflicts with use of other libs
#   LNK2019: unresolved external symbol main (Qt6EntryPoint can't find
#            main because it expects dynamic CRT linkage)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")

# ============================================================
# Application sources
# ============================================================
set(APP_SOURCES
    # core
    src/core/Logger.cpp
    src/core/Config.cpp
    src/core/StringUtils.cpp
    src/core/TextQuality.cpp
    src/core/FileUtils.cpp
    src/core/SehTranslator.cpp
    src/core/CrashHandler.cpp
    src/core/SystemProfile.cpp
    src/core/TierConfig.cpp
    src/core/MemoryMonitor.cpp
    src/core/GracefulDegradation.cpp
    src/core/DuplicateExtractionGuard.cpp
    # v1.7.21: headless extraction-session controller (wiring-tested)
    src/core/ExtractionController.cpp
    # v1.7.24: the scan pipeline + the duplicate scanner, extracted
    # from MainWindow (wiring-tested; own worker connections)
    src/core/ScanPipelineController.cpp
    src/core/DuplicateScanController.cpp
    # database
    src/database/Database.cpp
    src/database/Schema.cpp
    src/database/FileRepository.cpp
    # documents
    src/documents/TextExtractor.cpp
    src/pdf/PdfiumDocument.cpp
    src/documents/PdfExtractor.cpp
    src/documents/DocxExtractor.cpp
    src/documents/XlsxExtractor.cpp
    src/documents/PptxExtractor.cpp
    src/documents/DocumentExtractorRegistry.cpp
    # ocr
    src/ocr/WindowsOcrEngine.cpp
    src/ocr/OcrWorkerPool.cpp
    # indexer (v1.7.11: legacy Indexer/ContentIndexer/MetadataIndexer
    # deleted - the direct-scan pipeline in MainWindow replaced them.
    # PriorityScheduler stays: standalone, unit-tested utility.)
    src/indexer/PriorityScheduler.cpp
    # search
    src/search/QueryParser.cpp
    src/search/SearchEngine.cpp
    # monitoring
    src/monitoring/FileWatcher.cpp
    # preview
    src/preview/TextPreview.cpp
    src/preview/ImagePreview.cpp
    src/preview/PdfPreview.cpp
    src/preview/OfficePreview.cpp
    src/preview/FilePreviewPane.cpp
    # embeddings (semantic search)
    # v1.7.21: headless embedding-backfill controller (wiring-tested)
    src/embeddings/EmbeddingController.cpp
    src/embeddings/BgeTokenizer.cpp
    src/embeddings/BgeEmbeddingEngine.cpp
    src/embeddings/BgeEmbeddingDb.cpp
    src/embeddings/BgeService.cpp
    # search (hybrid)
    src/search/HybridSearchEngine.cpp
    src/search/SemanticSearchThrottle.cpp
    # settings
    src/settings/SettingsManager.cpp
    # backup
    src/backup/BackupManager.cpp
    # windows native (Win11 backdrop + jump list) — only compiled on Windows
    $<$<PLATFORM_ID:Windows>:src/win/JumpList.cpp>
    # ui
    src/ui/Theme.cpp
    src/ui/SearchBar.cpp
    src/ui/ResultsPane.cpp
    src/ui/ResultItemDelegate.cpp
    src/ui/PreviewPane.cpp
    src/ui/MetadataPane.cpp
    src/ui/TagsNotesPane.cpp
    src/ui/IndexingProgress.cpp
    src/ui/SettingsDialog.cpp
    src/ui/SwitchControl.cpp
    src/ui/FirstLaunchTierDetection.cpp
    src/ui/SystemHealthDashboard.cpp
    src/ui/TitleBarWidget.cpp
    src/ui/MainWindow.cpp
    # entry
    src/main.cpp
)

set(APP_HEADERS
    src/core/Logger.h
    src/core/Config.h
    src/core/Constants.h
    src/core/Types.h
    src/core/StringUtils.h
    src/core/FileUtils.h
    src/core/SehTranslator.h
    src/core/CrashHandler.h
    src/core/SystemProfile.h
    src/core/TierConfig.h
    src/core/MemoryMonitor.h
    src/core/GracefulDegradation.h
    src/core/DuplicateExtractionGuard.h
    # v1.7.21: headless pipeline controllers
    src/core/ExtractionController.h
    src/embeddings/EmbeddingController.h
    src/embeddings/IEmbeddingService.h
    src/database/Database.h
    src/database/Schema.h
    src/database/FileRepository.h
    src/documents/IDocumentExtractor.h
    src/documents/TextExtractor.h
    src/pdf/PdfiumDocument.h
    src/documents/PdfExtractor.h
    src/documents/DocxExtractor.h
    src/documents/XlsxExtractor.h
    src/documents/PptxExtractor.h
    src/documents/DocumentExtractorRegistry.h
    src/ocr/WindowsOcrEngine.h
    src/ocr/OcrWorkerPool.h
    src/indexer/PriorityScheduler.h
    src/search/QueryParser.h
    src/search/SearchEngine.h
    src/monitoring/FileWatcher.h
    src/preview/IFilePreview.h
    src/preview/TextPreview.h
    src/preview/ImagePreview.h
    src/preview/PdfPreview.h
    src/preview/OfficePreview.h
    src/preview/FilePreviewPane.h
    src/embeddings/BgeTokenizer.h
    src/embeddings/BgeEmbeddingEngine.h
    src/embeddings/BgeEmbeddingDb.h
    src/embeddings/BgeService.h
    src/search/HybridSearchEngine.h
    src/search/SemanticSearchThrottle.h
    src/settings/SettingsManager.h
    src/backup/BackupManager.h
    src/win/JumpList.h
    src/ui/Theme.h
    src/ui/IconUtils.h
    src/ui/DropDownCombo.h
    src/ui/SplashOverlay.h
    src/ui/NativeSplash.h
    src/ui/ModernTooltip.h
    src/ui/SearchBar.h
    src/ui/ResultsPane.h
    src/ui/ResultItemDelegate.h
    src/ui/PreviewPane.h
    src/ui/MetadataPane.h
    src/ui/TagsNotesPane.h
    src/ui/IndexingProgress.h
    src/ui/SettingsDialog.h
    src/ui/SwitchControl.h
    src/ui/FirstLaunchTierDetection.h
    src/ui/SystemHealthDashboard.h
    src/ui/TitleBarWidget.h
    src/ui/MainWindow.h
)

add_executable(DocuSearch WIN32 ${APP_SOURCES} ${APP_HEADERS} resources/app.qrc)

# ---- Windows 11 resources: manifest + icon + version info ----------------
# rc.exe compiles app.rc → app.res, which the linker embeds into DocuSearch.exe.
# The .rc references DocuSearch.exe.manifest and icons/DocuSearch.ico, so both
# must exist at configure time. On non-Windows hosts (e.g., CI sanity builds)
# we skip the RC step so the project still configures cleanly.
if(WIN32)
    set(APP_RC ${CMAKE_SOURCE_DIR}/resources/app.rc)
    target_sources(DocuSearch PRIVATE ${APP_RC})
    source_group("Resources" FILES
        ${APP_RC}
        ${CMAKE_SOURCE_DIR}/resources/DocuSearch.exe.manifest
        ${CMAKE_SOURCE_DIR}/resources/icons/DocuSearch.ico
    )
    # Tell MSVC to compile .rc as UTF-8 with BOM-aware parsing
    if(MSVC)
        set_source_files_properties(${APP_RC} PROPERTIES
            COMPILE_FLAGS "/utf-8 /nologo")
        # CRITICAL: app.rc already embeds the manifest via RT_MANIFEST.
        # Tell the MSVC linker to NOT also generate and embed a default
        # manifest (otherwise we get CVTRES CVT1100: duplicate resource).
        set_target_properties(DocuSearch PROPERTIES
            LINK_FLAGS "/MANIFEST:NO")
    endif()
endif()

target_include_directories(DocuSearch PRIVATE
    ${CMAKE_SOURCE_DIR}/src
    ${CMAKE_SOURCE_DIR}/src/core
    ${CMAKE_SOURCE_DIR}/src/database
    ${CMAKE_SOURCE_DIR}/src/documents
)

target_link_libraries(DocuSearch PRIVATE
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    Qt6::Concurrent
    Qt6::Sql
    Qt6::Network
    Qt6::Svg
    Qt6::PrintSupport
    SQLite::SQLite3
    ZLIB::ZLIB
    # dbghelp (MiniDumpWriteDump) moved to the WIN32 block below —
    # linking it unconditionally broke non-Windows sanity builds.
)

# OCR: No link needed — Windows.Media.Ocr is consumed via the separate
# docusearch_ocr_helper.exe target (see add_executable above). The helper
# links runtimeobject.lib + windowsapp.lib; the main Qt app does NOT.

if(DOCUSEARCH_HAS_PDFIUM)
    target_link_libraries(DocuSearch PRIVATE Pdfium::Lib)
    target_compile_definitions(DocuSearch PRIVATE DOCUSEARCH_HAS_PDFIUM=1)
    message(STATUS "PDFium: enabled")
else()
    message(WARNING "PDFium not found — PDF preview/extraction will be stubbed.")
endif()

# ── ONNX Runtime auto-fetch (configure-time rescue) ─────────
# 2026-12-02: Microsoft deleted the v1.18.1 tag (and every other release
# tag) from github.com/microsoft/onnxruntime — ALL /releases/download/
# URLs return 404 (probed v1.18.1..v1.24.0; even the tag PAGE is 404).
# The CI workflow's "Download ONNX Runtime" step therefore fails and its
# continue-on-error swallows the failure, so configure receives
# -DONNXRUNTIME_ROOT="" (empty). An empty -D still DEFINES the variable,
# which used to silently take the "root" wiring branch below with a bogus
# include dir and die ~17 min into Build with:
#   error C1083: Cannot open include file: 'onnxruntime_cxx_api.h'
#   (BgeEmbeddingEngine.cpp — runs #357/#358/#360)
#
# Rescue: when semantic search is requested but no CMake target and no
# usable ONNXRUNTIME_ROOT exist, fetch the official NuGet package
# Microsoft.ML.OnnxRuntime (same MIT bits as the deleted zip: headers in
# build/native/include, DLL + import lib in runtimes/win-x64/native) at
# CONFIGURE time, normalize it into <build>/onnxruntime/include + /lib and
# continue. The POST_BUILD copy below then drops onnxruntime.dll into
# build/bin/Release, which also satisfies the workflow's portable-ZIP and
# MSI harvest verification steps. The package is hash-pinned (verified
# byte-identical on both api.nuget.org v3-flatcontainer and www.nuget.org
# v2 endpoints) and both endpoints are tried for redundancy.
if(DOCUSEARCH_HAS_ONNXRUNTIME
   AND NOT TARGET onnxruntime::onnxruntime
   AND NOT TARGET onnxruntime)
    if(NOT DEFINED ONNXRUNTIME_ROOT
       OR "${ONNXRUNTIME_ROOT}" STREQUAL ""
       OR NOT EXISTS "${ONNXRUNTIME_ROOT}/include/onnxruntime_cxx_api.h")
        set(_ortVersion "1.18.1")
        set(_ortRoot    "${CMAKE_BINARY_DIR}/onnxruntime")
        set(_ortStamp   "${_ortRoot}/include/onnxruntime_cxx_api.h")
        set(_ortDir     "${CMAKE_BINARY_DIR}/_ort")
        set(_ortNupkg   "${_ortDir}/Microsoft.ML.OnnxRuntime.${_ortVersion}.zip")
        set(_ortExtract "${_ortDir}/extract")
        if(NOT EXISTS "${_ortStamp}")
            set(_ortHash "e1fdeb5359407c948569905b4eb76af50b8bdb38b2bd3f2ad6516fe4a7186d6a")
            set(_ortUrls
                "https://www.nuget.org/api/v2/package/Microsoft.ML.OnnxRuntime/${_ortVersion}"
                "https://api.nuget.org/v3-flatcontainer/microsoft.ml.onnxruntime/${_ortVersion}/microsoft.ml.onnxruntime.${_ortVersion}.nupkg")
            set(_ortOk FALSE)
            foreach(_ortUrl IN LISTS _ortUrls)
                message(STATUS "ONNX Runtime: auto-fetching ${_ortVersion} from NuGet "
                               "(GitHub release tags deleted; trying ${_ortUrl})")
                file(REMOVE "${_ortNupkg}")
                file(DOWNLOAD "${_ortUrl}" "${_ortNupkg}"
                     EXPECTED_HASH SHA256=${_ortHash}
                     TIMEOUT 900
                     STATUS _ortDlStatus)
                list(GET _ortDlStatus 0 _ortDlCode)
                if(NOT _ortDlCode EQUAL 0)
                    message(WARNING "ONNX Runtime: download failed from ${_ortUrl} — ${_ortDlStatus}")
                    continue()
                endif()
                file(SIZE "${_ortNupkg}" _ortDlSize)
                if(_ortDlSize LESS 90000000)
                    message(WARNING "ONNX Runtime: downloaded file suspiciously small "
                                    "(${_ortDlSize} bytes) from ${_ortUrl}")
                    continue()
                endif()
                file(REMOVE_RECURSE "${_ortExtract}")
                file(MAKE_DIRECTORY "${_ortExtract}")
                # NOTE: file(ARCHIVE_EXTRACT <archive> DESTINATION <dir>) — the
                # positional form valid since CMake 3.18 — is REJECTED by newer
                # CMake (the signature became keyworded:
                # file(ARCHIVE_EXTRACT INPUT <archive> ...)), which killed run
                # #361's configure right after a successful download + hash
                # check ("file Unrecognized argument"). `cmake -E tar xf`
                # (libarchive) has been stable since CMake 2.8 on every
                # version, old and new.
                execute_process(COMMAND "${CMAKE_COMMAND}" -E tar xf "${_ortNupkg}"
                                WORKING_DIRECTORY "${_ortExtract}"
                                RESULT_VARIABLE _ortExtRes)
                if(NOT _ortExtRes EQUAL 0)
                    message(WARNING "ONNX Runtime: extraction failed "
                                    "(cmake -E tar, result=${_ortExtRes})")
                    continue()
                endif()
                file(COPY "${_ortExtract}/build/native/include" DESTINATION "${_ortRoot}")
                file(COPY
                     "${_ortExtract}/runtimes/win-x64/native/onnxruntime.dll"
                     "${_ortExtract}/runtimes/win-x64/native/onnxruntime.lib"
                     DESTINATION "${_ortRoot}/lib")
                if(EXISTS "${_ortStamp}"
                   AND EXISTS "${_ortRoot}/lib/onnxruntime.dll"
                   AND EXISTS "${_ortRoot}/lib/onnxruntime.lib")
                    set(_ortOk TRUE)
                    break()
                endif()
                message(WARNING "ONNX Runtime: extracted layout unexpected from ${_ortUrl}")
            endforeach()
            file(REMOVE_RECURSE "${_ortDir}")
            if(NOT _ortOk)
                message(FATAL_ERROR
                    "DOCUSEARCH_HAS_ONNXRUNTIME is ON but ONNX Runtime could not be obtained. "
                    "Microsoft deleted the GitHub release tags (all onnxruntime-win-x64 zips "
                    "return 404) and the NuGet fallback (Microsoft.ML.OnnxRuntime "
                    "${_ortVersion}) failed too. Provide pre-built ONNX Runtime yourself — "
                    "include/onnxruntime_cxx_api.h + lib/onnxruntime.lib + lib/onnxruntime.dll "
                    "— then pass -DONNXRUNTIME_ROOT=<path>.")
            endif()
            message(STATUS "ONNX Runtime: NuGet package normalized at ${_ortRoot} (semantic search ready)")
        endif()
        # Shadow the (possibly empty) cache variable with the auto-fetched
        # root so the wiring block below uses it for this configure pass.
        set(ONNXRUNTIME_ROOT "${_ortRoot}")
    endif()
endif()

# ── ONNX Runtime (optional, for BGE semantic search) ────────
if(DOCUSEARCH_HAS_ONNXRUNTIME)
    if(TARGET onnxruntime::onnxruntime)
        target_link_libraries(DocuSearch PRIVATE onnxruntime::onnxruntime)
        target_compile_definitions(DocuSearch PRIVATE DOCUSEARCH_HAS_ONNXRUNTIME=1)
        message(STATUS "ONNX Runtime: enabled via vcpkg target (semantic search available)")
    elseif(TARGET onnxruntime)
        target_link_libraries(DocuSearch PRIVATE onnxruntime)
        target_compile_definitions(DocuSearch PRIVATE DOCUSEARCH_HAS_ONNXRUNTIME=1)
        message(STATUS "ONNX Runtime: enabled via onnxruntime target (semantic search available)")
    elseif(DEFINED ONNXRUNTIME_ROOT AND NOT "${ONNXRUNTIME_ROOT}" STREQUAL "")
        # Fallback: use pre-built ONNX Runtime binaries at ONNXRUNTIME_ROOT.
        # This is the typical layout from Microsoft's GitHub releases (and,
        # since 2026-12-02, the layout the auto-fetch block above normalizes
        # from the official NuGet package):
        #   <root>/include/  — headers
        #   <root>/lib/      — onnxruntime.lib (import) + onnxruntime.dll
        # Some older releases put the DLL in <root>/bin/ — check both.
        # Fail at configure time (seconds) instead of at compile time
        # (~17 min) if the root does not actually contain the headers.
        if(NOT EXISTS "${ONNXRUNTIME_ROOT}/include/onnxruntime_cxx_api.h")
            message(FATAL_ERROR
                "ONNXRUNTIME_ROOT=${ONNXRUNTIME_ROOT} does not contain "
                "include/onnxruntime_cxx_api.h. Refusing to define "
                "DOCUSEARCH_HAS_ONNXRUNTIME=1 without headers — that is exactly what "
                "produced error C1083 ~17 minutes into runs #357/#358/#360.")
        endif()
        target_include_directories(DocuSearch PRIVATE "${ONNXRUNTIME_ROOT}/include")
        target_link_libraries(DocuSearch PRIVATE
            "${ONNXRUNTIME_ROOT}/lib/onnxruntime.lib")
        # Find the DLL — it could be in lib/ (newer releases) or bin/ (older).
        set(ONNXRUNTIME_DLL_PATH "")
        if(EXISTS "${ONNXRUNTIME_ROOT}/lib/onnxruntime.dll")
            set(ONNXRUNTIME_DLL_PATH "${ONNXRUNTIME_ROOT}/lib/onnxruntime.dll")
        elseif(EXISTS "${ONNXRUNTIME_ROOT}/bin/onnxruntime.dll")
            set(ONNXRUNTIME_DLL_PATH "${ONNXRUNTIME_ROOT}/bin/onnxruntime.dll")
        endif()
        if(ONNXRUNTIME_DLL_PATH)
            add_custom_command(TARGET DocuSearch POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${ONNXRUNTIME_DLL_PATH}"
                "$<TARGET_FILE_DIR:DocuSearch>")
            target_compile_definitions(DocuSearch PRIVATE DOCUSEARCH_HAS_ONNXRUNTIME=1)
            message(STATUS "ONNX Runtime: enabled via ONNXRUNTIME_ROOT=${ONNXRUNTIME_ROOT} "
                           "(DLL: ${ONNXRUNTIME_DLL_PATH})")
        else()
            message(WARNING "DOCUSEARCH_HAS_ONNXRUNTIME is ON and ONNXRUNTIME_ROOT is set, "
                            "but onnxruntime.dll not found in lib/ or bin/. "
                            "Semantic search will be compiled in but may fail to load.")
            target_compile_definitions(DocuSearch PRIVATE DOCUSEARCH_HAS_ONNXRUNTIME=1)
        endif()
    else()
        message(FATAL_ERROR
            "DOCUSEARCH_HAS_ONNXRUNTIME is ON but no onnxruntime CMake target was found "
            "and ONNXRUNTIME_ROOT is unset or empty (the auto-fetch block did not run or "
            "did not complete). Provide pre-built ONNX Runtime "
            "(include/onnxruntime_cxx_api.h + lib/onnxruntime.lib + lib/onnxruntime.dll) "
            "and pass -DONNXRUNTIME_ROOT=<path>, or install onnxruntime via vcpkg manifest "
            "mode. Configure fails here (seconds) instead of compiling "
            "DOCUSEARCH_HAS_ONNXRUNTIME=1 without headers and dying with error C1083 "
            "~17 min later (runs #357/#358/#360).")
    endif()
else()
    message(STATUS "ONNX Runtime: disabled (semantic search unavailable; "
                    "keyword-only search will work)")
endif()

target_compile_definitions(DocuSearch PRIVATE
    QT_DISABLE_DEPRECATED_BEFORE=0x060000
    NOMINMAX
    WIN32_LEAN_AND_MEAN
    UNICODE
    _UNICODE
    _CRT_SECURE_NO_WARNINGS
)

# Windows-specific link libs
if(WIN32)
    target_link_libraries(DocuSearch PRIVATE
        dbghelp    # MiniDumpWriteDump for crash handler
        psapi      # process info for CPU throttling
        shlwapi    # path utilities
        shell32
        ole32
        oleaut32
        uuid
        winmm
        dwmapi     # DwmSetWindowAttribute (Win11 Mica backdrop)
        propsys    # IPropertyStore for jump-list tasks
        comctl32   # Common Controls v6 (manifest-driven)
        # NOTE: runtimeobject.lib is NOT linked to the main Qt app.
        # It pulls in /INCLUDE:WINRT_CRT_MAIN which conflicts with Qt's
        # WIN32 entry point (LNK2019: unresolved external symbol main).
        # All WinRT calls live in the separate docusearch_ocr_helper.exe
        # target — a plain console exe where WINRT_CRT_MAIN fits cleanly.
    )
endif()

# Install targets (for packaging)
install(TARGETS DocuSearch RUNTIME DESTINATION bin)
# v1.7.11: resources/themes install rule removed - base.qss is compiled into
# the qrc and read via :/themes/base.qss; dark.qss/light.qss were dead files
# nothing loaded (deleted).

# ============================================================
# Tests (optional)
# ============================================================
option(DOCUSEARCH_BUILD_TESTS "Build unit tests" OFF)
if(DOCUSEARCH_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
