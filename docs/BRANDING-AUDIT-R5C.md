# Docu-Search display branding audit

Display spelling: Docu-Search (capital D and S, ASCII hyphen).

Updated source surfaces: native and custom title bar, navigation wordmark,
About, Settings, initial tier setup, OCR setup/help, close confirmation,
restore and AI rebuild feedback, startup and crash dialogs, native splash
caption and code-drawn splash, Windows JumpList description, application
display name, EXE version resource visible CompanyName/FileDescription/
ProductName, CSV export's suggested filename, OCR helper guidance, and the
installed README and future MSI display labels/shortcuts/association labels.
The previously bundled fallback splash PNG was regenerated using the
existing generator; pixel differences are confined to its wordmark
rectangle (283,329)-(797,386) on the unchanged 1080x680 canvas.
The app icon is graphical (not a spelling), unchanged.

Do not rename persistent identity. The executable DocuSearch.exe and
helper, namespaces/CMake targets, QSettings org and app DocuSearch,
AppData/database/profile/marker/IPC identifiers, backup manifest app
identifier and archive prefix, temporary jump links, resource filenames,
SQL savepoints, file association ProgIDs and MSI UpgradeCode/AUMID/registry/
install directory values remain identical. Qt applicationName remains the
internal identity; applicationDisplayName is separate. MSIX manifest
unchanged (existing display names already Docu-Search, package identity
and publisher preserved). MSI source uses a separate ProductDisplayName
variable only for displayed labels; ProductName/ProductPublisher remain
legacy identity strings. No installer or Store package was built or changed.
Legal copyright/attribution and EULA are left unchanged; changing legal
terms is outside this branding request. The old unused historical
resources/images/splash.png is not referenced by source, resource manifest,
or package generator and was not modified; the bundled icons/splash.png
and actual code-rendered splash are corrected. No translation catalogs are
tracked; the MSIX language is en-US.

Verification: run python tests/tst_BrandingAudit.py from source; it checks
visible surfaces, expected protected identifiers, and classifies remaining
old brand strings in C++ source. Native follow-up: inspect actual startup
splash, title/sidebar at 900/1280px and DPI, Settings, Help/About, OCR/setup
dialogs, export default name, file Properties, jump list tooltip, and MSI
display-only source if a package is later authorized. Ensure the preview
title remains distinct (R5c). Native build/GUI tests pending.
