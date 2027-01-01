"""Source-level branding and compatibility contract; no build or profile needed."""
from pathlib import Path
import re
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[1]
def read(p): return (ROOT / p).read_text(encoding="utf-8")
assertions = 0
def require(ok, name):
    global assertions
    assertions += 1
    if not ok: raise AssertionError(name)
def contains(p, text):
    require(text in read(p), f"{p}: missing {text!r}")

# Visible in-app and operating-system presentation surfaces.
for p, values in {
    "src/core/Constants.h": ['kAppDisplayName = "Docu-Search"'],
    "src/main.cpp": ['setApplicationDisplayName(Constants::kAppDisplayName)',
                     '"Docu-Search is already running.', 'Close the other Docu-Search window',
                     'Docu-Search could not start.'],
    "src/ui/MainWindow.cpp": ['.arg(Constants::kAppDisplayName, Constants::kAppVersion)',
        'Docu-Search Preview R5c (1.7.26 base)', 'QStringLiteral("Docu-Search"), titleBar_',
        'new QLabel("Docu-Search", brand)', 'Close Docu-Search?', 'Welcome to Docu-Search',
        'Docu-Search uses Windows.Media.Ocr', 'Then restart Docu-Search.',
        'Database restored. Please restart Docu-Search.', 'About Docu-Search',
        '>Docu-Search %1</h2>', 'Docu-Search_results.csv', 'not just Docu-Search'],
    "src/ui/SettingsDialog.cpp": ['Settings - Docu-Search',
        'next time Docu-Search starts', 'older Docu-Search versions'],
    "src/ui/FirstLaunchTierDetection.cpp": ['Docu-Search — First Launch Setup',
        'Docu-Search will optimize', 'Docu-Search will operate'],
    "src/ui/SplashOverlay.h": ['Qt::AlignLeft | Qt::AlignVCenter, "Docu-Search"'],
    "src/ui/NativeSplash.h": ['kClassName, L"Docu-Search", WS_POPUP'],
    "src/ui/SystemHealthDashboard.cpp": ['Docu-Search RAM'],
    "src/core/CrashHandler.cpp": ['Docu-Search has crashed.', 'L"Docu-Search Crashed"'],
    "src/embeddings/EmbeddingController.cpp": ['Docu-Search windows and try again.'],
    "src/ocr/ocr_helper_main.cpp": ['Then restart Docu-Search.'],
    "src/win/JumpList.cpp": ['QString::fromUtf8(Constants::kAppDisplayName)'],
    "resources/app.rc": ['"CompanyName",      "Docu-Search"',
        '"FileDescription",  "Docu-Search - Offline Document Search & OCR"',
        '"ProductName",      "Docu-Search"'],
    "scripts/generate_splash.py": ['word = "Docu-Search"'],
    "installer/README.txt": ['Docu-Search — Offline', 'Launch Docu-Search'],
}.items():
    for text in values: contains(p, text)

# Old identifiers remain exact; no data migration, Store re-registration,
# packaging identity change or broken acceptance profile.
for p, values in {
    "src/core/Constants.h": ['kAppName        = "DocuSearch"', 'kOrgName        = "DocuSearch"',
        'kOrgDomain      = "docusearch.local"', 'kDbFileName     = "docusearch.db"'],
    "src/main.cpp": ['setApplicationName(Constants::kAppName)', 'setOrganizationName(Constants::kOrgName)',
        '"docusearch-single-instance"', '"DOCUSEARCH_TEST_PROFILE"',
        '".docusearch-acceptance-profile"'.lstrip('"'), 'DocuSearch isolated profile v1',
        'canonical + "/settings"', 'canonical + "/settings-system"'],
    "src/core/Config.cpp": ['Constants::kOrgName, Constants::kAppName', '"/data"'],
    "src/backup/BackupManager.cpp": ['manifest["app"]="DocuSearch"', '"docusearch_backup_"'],
    "src/ui/MainWindow.cpp": ['QSettings::UserScope, "DocuSearch", "DocuSearch"',
        ':/icons/DocuSearch-256.png'],
    "src/ui/NativeSplash.h": ['L"DocuSearchSplashWnd"'],
    "src/win/JumpList.cpp": ['"/DocuSearch_"'],
    "src/ocr/WindowsOcrEngine.cpp": ['"/docusearch_ocr_helper.exe"'],
    "resources/app.rc": ['"InternalName",     "DocuSearch"', '"OriginalFilename", "DocuSearch.exe"'],
    "resources/DocuSearch.exe.manifest": ['name="DocuSearch.DocuSearch"'],
    "CMakeLists.txt": ['project(DocuSearch', 'add_executable(DocuSearch WIN32',
        'add_executable(docusearch_ocr_helper'],
    "installer/DocuSearch.wxs": ['ProductName       = "DocuSearch"', 'ProductPublisher  = "DocuSearch"',
        'ProductDisplayName = "Docu-Search"', 'ProductUpgradeCode = "8F4E2D9A-1B6C-4E3F-9A2D-7C5B8E1F0A23"',
        'Id="INSTALLFOLDER" Name="$(var.ProductName)"',
        'Value="$(var.ProductPublisher).$(var.ProductName)"',
        'Target="[BinFolder]DocuSearch.exe"', 'https://github.com/jesdswr-creator/docusearch',
        'Key="SOFTWARE\\$(var.ProductPublisher)\\$(var.ProductName)'],
}.items():
    for text in values: contains(p, text)
wix = read("installer/DocuSearch.wxs")
require(wix.count('Command="Open with Docu-Search"') == 4, "four extension display names")
require(wix.count('Description="Launch $(var.ProductDisplayName)"') == 2, "two shortcut captions")

# Exact Store identity and existing local app IDs.
manifest = ET.fromstring(read("installer/AppxManifest.xml"))
ns = {"a":"http://schemas.microsoft.com/appx/manifest/foundation/windows10",
      "uap":"http://schemas.microsoft.com/appx/manifest/uap/windows10"}
identity = manifest.find("a:Identity", ns)
require(identity.attrib["Name"] == "sarjeesm.Docu-Search", "Store identity")
require(identity.attrib["Publisher"] == "CN=02492365-8E44-4C1F-96C4-D778A335ACC1", "Store publisher")
require(manifest.find("a:Properties/a:DisplayName", ns).text == "Docu-Search", "Store display")
app = manifest.find("a:Applications/a:Application", ns)
require(app.attrib["Id"] == "DocuSearch" and app.attrib["Executable"] == "DocuSearch.exe", "app identity")
require(app.find("uap:VisualElements", ns).attrib["DisplayName"] == "Docu-Search", "tile display")

# Exhaustively scan quoted C++ strings for the old spelling. Ignore
# comments and permit only identified technical/compatibility literals.
matcher = re.compile(r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\])*"', re.S)
allowed = {"DocuSearch isolated profile v1", ":/icons/DocuSearch-256.png",
           "/DocuSearch_", "DocuSearchSplashWnd", "DocuSearch::LogEntry"}
for p in (ROOT/"src").rglob("*"):
    if p.suffix not in {".cpp", ".h"}: continue
    source = p.read_text(encoding="utf-8", errors="replace")
    for match in matcher.finditer(source):
        lit=match.group()
        if not lit.startswith('"'): continue
        if "DocuSearch" in lit:
            # Bare legacy name is allowed only in known identity contexts.
            line = source[source.rfind("\n", 0, match.start())+1 : source.find("\n", match.end())]
            rel = str(p.relative_to(ROOT))
            identity = lit == '"DocuSearch"' and (
                rel == "src/core/Constants.h" and ("kAppName" in line or "kOrgName" in line)
                or rel == "src/backup/BackupManager.cpp" and 'manifest["app"]' in line
                or rel == "src/ui/MainWindow.cpp" and '"DocuSearch", "DocuSearch"' in line
            )
            require(identity or lit[1:-1] in allowed,
                    f"unclassified old-brand literal {rel}: {lit}")
        if "Docu Search" in lit:
            require(False, f"space-separated old brand in {p.relative_to(ROOT)}")
print(f"{assertions} branding and identity assertions passed")
