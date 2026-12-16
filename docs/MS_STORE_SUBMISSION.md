# DocuSearch — Microsoft Store Submission Guide

This document is the complete, current playbook for selling DocuSearch
on the Microsoft Store: the final readiness check, the qualification
verdict against Microsoft's official submission guide, the name
reservation record, and the exact commands that produce the
uploadable MSIX.

---

## 1. Final readiness check (2026-12-04)

| Check | Status | Notes |
|---|---|---|
| Fresh build with artifacts | PASS | Run #362 (commit `5bc76a5`) green in 9m21s: `DocuSearch-portable` 102 MB, `DocuSearch-Setup-msi` 87.3 MB, `DocuSearch-bin` 102 MB (30-day retention) |
| Semantic search payload | PASS | CMake auto-fetches ONNX Runtime 1.18.1 from NuGet at configure time (GitHub release tags were deleted by Microsoft); workflow ZIP/MSI steps verify `onnxruntime.dll` + `model.onnx` or fail the build |
| Architecture | PASS | x64 only, `ProcessorArchitecture="x64"` |
| Minimum OS | PASS | `TargetDeviceFamily MinVersion 10.0.17763.0` — Windows 10 1809+ (Windows.Media.Ocr floor) |
| MSIX manifest | PASS | `installer/AppxManifest.xml` — v1.7.26.0, `runFullTrust` only (`broadFileSystemAccess` dropped: restricted capability a full-trust app does not need, adds review friction) |
| Version consistency | PASS | Single source: `project(DocuSearch VERSION 1.7.26)` in CMakeLists.txt → portable ZIP name, MSI ProductVersion, MSIX Identity Version (stamped at pack time) |
| Privacy policy | PASS | `PRIVACY.md` — offline app, no collection, no network; host the URL before listing (§6) |
| Third-party licenses | PASS | All components are commercial-redistribution-safe (§7); `THIRD-PARTY-NOTICES.md` ships in every package |
| Code signing | SEE §5 | Store submission: unsigned MSIX is correct (Store re-signs). Sideload: `-Sign` creates a matching self-signed cert |
| Partner Center identity | DONE | Name reserved (`Docu-Search`) and Microsoft-assigned identity baked into the manifest + script defaults (2026-12-16) — see §3 |
| Listing assets | TODO (you) | Screenshots, age rating, pricing, contact details (§6); description draft ready below |

### 1.1 Qualification vs. Microsoft's official submission guide

Mapped against
`learn.microsoft.com → Windows apps → Publish → Publish your app as an MSIX →
"Create app submission"` (checked 2026-12-16):

| Guide requirement | Status |
|---|---|
| Prereq: active Partner Center developer account | DONE — the name reservation below proves the account exists |
| Prereq: app created by reserving a name | DONE — reserved as **`Docu-Search`** (2026-12-16); manifest DisplayName aligned to match |
| Pricing and availability: markets, audience, discoverability, schedule, base price | YOU — the first four have safe defaults; **base price must be set** (consider a 30-day free trial) |
| Properties: category | YOU — set Productivity |
| Properties: privacy policy URL | READY — paste `https://github.com/jesdswr-creator/docusearch/blob/main/PRIVACY.md` (the app transmits nothing, but supply the URL anyway) |
| Properties: contact details (required for business/company accounts) | YOU — your support email |
| Age ratings: all questions required | YOU — all-"no" answers give the lowest tier (guidance in §6) |
| Packages: at least one package | READY — `make-msix.ps1 -PortableZip <zip>` produces the uploadable MSIX with NO extra arguments (identity baked in, §4) |
| Store listings: description + at least 1 screenshot (4+ recommended) | READY + YOU — paste-ready description in §6; screenshots you capture (1366×768 minimum) |
| Submission options: restricted capabilities justification | READY — `runFullTrust` is a restricted capability, so this section WILL appear; paste-ready justification in §6 |

**Verdict: the app qualifies.** Every field that can be prepared in the
repository is prepared; the remaining items are inputs only you can
provide from Partner Center and your own machine.

---

## 2. Name availability — "DocuSearch" is free

Checked on 2026-12-04 against the live Microsoft Store
(`apps.microsoft.com` search for "docusearch"): **no app named
DocuSearch exists in the Store.** The search returns only fuzzy matches
(Adobe Acrobat Reader, Drawboard PDF — generic document apps), never an
exact-name listing.

**Verdict: keep the name `DocuSearch`. No rename needed.**

Two caveats worth knowing (neither blocks a Store listing):

- `docusearch.com` (people-lookup service) and `docusearch.eu` (an AI
  document-search product) are existing **web** businesses unrelated to
  the Store. Store name reservation is per-Partner-Center-account,
  first come first served — reserving today locks the display name for
  your account.
- Trademark distinctiveness for a *commercial product* is a separate
  legal question from Store availability. If the product grows,
  consider a distinctive modifier (e.g. "DocuSearch by
  `<YourCompany>`" in the listing subtitle); the package identity does
  not need to change.

**UPDATE 2026-12-16:** the name was reserved in Partner Center as
**`Docu-Search`** (hyphen variant). That reservation is now the
authoritative listing title. The MSIX manifest DisplayName was aligned
to `Docu-Search` in the same update, so the Start-menu entry matches
the Store listing.

---

## 3. Partner Center setup — identity values (DONE 2026-12-16)

The account is registered and the name reserved. Microsoft assigned
the following product identity (App management → Product identity);
these exact values are now baked into `installer/AppxManifest.xml`,
`make-msix.ps1` defaults and `New-SelfSignedCert.ps1`:

| Field | Value |
|---|---|
| Package/Identity Name | `sarjeesm.Docu-Search` |
| Package/Identity Publisher | `CN=02492365-8E44-4C1F-96C4-D778A335ACC1` |
| Package/Properties/PublisherDisplayName | `sarjees m` |
| Package Family Name (PFN) | `sarjeesm.Docu-Search_avewyrsb1h59m` |
| Package SID | `S-1-15-2-530551377-3854805644-2933581264-268636861-4074435196-2278150291-2075412022` |

The PFN and Package SID are not needed for a basic submission, but
keep them: the PFN is the app's stable identifier (used by
`ms-windows-store://pdp/?PFN=...` deep links and by cloud services),
and the Package SID is only required later if the app ever adds WNS
push notifications or similar identity-bound services.

A manifest/script identity mismatch is the #1 cause of "package
identity does not match this app's identity" upload rejections — with
the values above baked into all three places, that failure mode is
eliminated.

## 4. Build the MSIX for Store upload

On any Windows 10/11 machine (no source build needed — Windows SDK for
`MakeAppx` only):

```powershell
# Download DocuSearch-portable from the latest green Actions run:
#   https://github.com/jesdswr-creator/docusearch/actions
# unzip it, then from a clone of this repo:

.\scripts\make-msix.ps1 -PortableZip C:\downloads\DocuSearch-1.7.26-portable.zip
```

That is the whole command — the Partner Center identity values are the
script defaults (§3), and the manifest already carries them too.

What the script does: verifies the payload (main exe, OCR helper, Qt
DLLs + SQLite plugin, `onnxruntime.dll`, `pdfium.dll`, BGE model),
generates the manifest-referenced `assets\*.png` from the master icon,
stamps `AppxManifest.xml` with the version from `CMakeLists.txt` and
the identity values, then packs `dist\DocuSearch-<version>-x64.msix`
with MakeAppx (strict validation, `/nv` fallback to surface a readable
error).

**The package is intentionally unsigned** — Partner Center re-signs
every upload with the Store certificate; unsigned is what submission
wants. (Alternative source-build flow:
`.\scripts\build-release.ps1 -MakeMsi -MakeMsix -Zip`.)

## 5. Test the exact package locally before submitting

```powershell
.\scripts\make-msix.ps1 -PortableZip ...\DocuSearch-1.7.26-portable.zip -Sign -TrustCert
# (-Sign creates a self-signed cert whose CN matches the REAL manifest
#  Publisher (CN=02492365-...) automatically and signs the MSIX;
#  -TrustCert imports it into LocalMachine\TrustedPeople — run
#  elevated, once)
Add-AppxPackage -Path .\dist\DocuSearch-1.7.26-x64.msix
```

Then verify: Start-menu entry named **Docu-Search** published by
**sarjees m** with icon, search + index a folder on `D:\` (full-trust
file access, no consent prompt), PDF preview, OCR on a scanned image,
semantic toggle (BGE model bundled), clean uninstall under
Settings → Apps. If all pass, the same MSIX (unsigned rebuild) goes to
the Store.

## 6. Listing checklist (Partner Center submission form)

Fields marked per the official "Create app submission" guide:

- **Store listing title**: exactly `Docu-Search` — the reserved name
  appears automatically as the listing title; no need to retype it.
- **Privacy policy URL**: host `PRIVACY.md` — the GitHub blob URL
  (`https://github.com/jesdswr-creator/docusearch/blob/main/PRIVACY.md`)
  is acceptable; an own-domain page looks better for a paid product.
- **Screenshots**: 1-10 images, minimum 1366x768 (4+ recommended by
  the guide) — capture the main window mid-search, the preview pane,
  settings, duplicates view.
- **Description** (paste-ready draft):

  > Docu-Search — find anything inside your documents, fully offline.
  >
  > Docu-Search is a desktop document search engine for Windows 10 and
  > Windows 11. It indexes your PDF, Word, Excel, PowerPoint and text
  > files on your own machine — nothing ever leaves your PC.
  >
  > • Full-text search across every indexed folder, with instant
  >   results and in-app previews
  > • Semantic AI search powered by a bundled local embedding model
  >   (BGE) — find documents by meaning, not just keywords
  > • Built-in OCR makes scanned PDFs and images searchable
  > • PDF preview powered by PDFium, duplicate detection, flexible
  >   index management
  > • 100% offline: no account, no telemetry, no network access
  >
  > Works on Windows 10 (1809+) and Windows 11, x64.

- **Age rating**: questionnaire (every question required) — no
  violence/ads/user-generated content → lowest tier ("Everyone").
- **Pricing and availability**: markets, audience, discoverability and
  schedule all have safe defaults — the only field you must actively
  set is **base price**. The 30-day free trial is the standard pattern
  for paid utilities in the Store.
- **Category**: Productivity.
- **Notes for certification** (paste into both "Notes for
  certification" AND Submission options → restricted capabilities —
  this answers the restricted-capability review question):

  > DocuSearch is a desktop document-search utility built on Qt 6. It
  > declares `runFullTrust` because it is a full Win32 application:
  > it indexes the user's local documents (PDF/Office/text/images)
  > into a local SQLite index, renders PDFs via PDFium, OCRs scans
  > via the OS-provided Windows.Media.Ocr API, and runs semantic
  > search with a bundled local model (BGE Small EN, Apache-2.0). The
  > app is fully offline: no network access, no telemetry, no
  > accounts. It needs full-trust desktop execution exactly like any
  > classic Win32 app packaged with the Desktop Bridge.

- **Certification common pitfalls**: package identity now matches the
  reservation automatically (values baked in, §3) — the remaining
  classic pitfall is versioning: each new submission needs an
  incremented `Identity Version` (bump `project(VERSION ...)` in
  CMakeLists.txt — every filename/version stamps from there); no
  admin-privilege requirement at runtime (the MSIX runs per-user, the
  MSI is the only elevated installer and is not submitted to the
  Store).

## 7. Redistribution license audit (why selling is allowed)

| Component | License | Commercial use |
|---|---|---|
| Qt 6.10.3 (dynamic DLLs) | LGPLv3 | Allowed with obligations met: unmodified DLLs ship separately from the app and can be replaced by the user; `THIRD-PARTY-NOTICES.md` is bundled; license text available via the notices file |
| ONNX Runtime 1.18.1 | MIT | Free, including commercial |
| PDFium (`bblanchon/pdfium-binaries`) | BSD-3-style | Free, including commercial; license shipped as `docs/PDFIUM_LICENSE.txt` |
| BGE Small EN v1.5 (BAAI) | Apache 2.0 | Free, including commercial redistribution of the ONNX model |
| SQLite (vcpkg / amalgamation) | Public domain | Free |
| zlib | zlib license | Free |
| Windows.Media.Ocr | Windows built-in API | Royalty-free public API for any Windows app (`docs/OCR_LICENSING.md`) |
| Windows SDK (MakeAppx/signtool) | SDK license | Packaging tools, standard use |

No GPL component ships (Poppler was replaced by PDFium for exactly
this reason).

## 8. After submission

- Certification typically takes hours to a few days for a desktop app.
- Each update: bump `CMakeLists.txt` version → CI builds → new
  portable ZIP → `make-msix.ps1 -PortableZip <zip>` → submit (Version
  auto-increments from the single source; identity values never
  change).
- The MSI and portable ZIP remain for direct distribution; the Store
  listing is additive, not a replacement.
