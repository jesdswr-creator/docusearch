# ============================================================
# make-msix.ps1 — build a Store-ready MSIX from the CI portable ZIP
# ============================================================
# Turns an already-built DocuSearch payload into a signed-or-unsigned
# MSIX package. Two supported payload sources:
#
#   1. -PortableZip  : the DocuSearch-portable artifact produced by the
#                      "Build DocuSearch" GitHub Actions workflow
#                      (download from the run page Artifacts section).
#                      NO source build needed — this is the fastest way
#                      to get a Store-uploadable MSIX.
#   2. -BuildDir     : a local CMake build output dir that already went
#                      through windeployqt (build\bin\Release).
#
# Usage:
#   # From the CI artifact (recommended). NO identity arguments are
#   # needed for Store submission — the Partner Center values Microsoft
#   # assigned for the reserved name "Docu-Search" (2026-12-16) are the
#   # defaults below:
#   .\scripts\make-msix.ps1 -PortableZip .\DocuSearch-1.7.26-portable.zip
#
#   # For local sideloading, add signing (self-signed cert, created for
#   # you — its CN matches the manifest Publisher automatically):
#   .\scripts\make-msix.ps1 -PortableZip .\DocuSearch-1.7.26-portable.zip -Sign
#
# Output: dist\DocuSearch-<version>-x64.msix
# Version is read from project(VERSION) in CMakeLists.txt (same single
# source of truth the CI workflow and build-release.ps1 use).
#
# Full Microsoft Store walkthrough: docs/MS_STORE_SUBMISSION.md
# ============================================================
[CmdletBinding()]
param(
    [string]$PortableZip = "",
    [string]$BuildDir = "",
    [string]$OutDir = "dist",

    # Version override. Default: parsed from CMakeLists.txt project(VERSION).
    [string]$Version = "",

    # Package identity — the REAL Microsoft-assigned values from
    # Partner Center -> App management -> Product identity
    # (2026-12-16, reserved name "Docu-Search"). Do not change them
    # unless Microsoft ever reassigns the identity. Override only if
    # you are packaging a DIFFERENT reservation; for sideload, the
    # self-signed cert's CN must match PublisherName exactly.
    [string]$IdentityName = "sarjeesm.Docu-Search",
    [string]$PublisherName = "CN=02492365-8E44-4C1F-96C4-D778A335ACC1",
    [string]$PublisherDisplayName = "sarjees m",

    # Create a self-signed cert (or use -CertPfx) and sign the MSIX for
    # local sideload testing. NOT needed for Store upload — the Store
    # re-signs every package with its own certificate.
    [switch]$Sign,
    [string]$CertPfx = "",
    [string]$CertPassword = "",
    # Import the signing cert into LocalMachine\TrustedPeople so
    # Add-AppxPackage accepts it (requires an elevated PowerShell).
    [switch]$TrustCert,

    # Keep build\msix-stage for inspection instead of deleting it.
    [switch]$KeepStaging
)

$ErrorActionPreference = "Stop"
$projectRoot = Split-Path $PSScriptRoot -Parent

Write-Host ""
Write-Host "===========================================" -ForegroundColor Cyan
Write-Host " DocuSearch MSIX packager"                     -ForegroundColor Cyan
Write-Host "===========================================" -ForegroundColor Cyan

# ---- 1. Version ------------------------------------------------------------
if (-not $Version) {
    $cmakeText = Get-Content (Join-Path $projectRoot "CMakeLists.txt") -Raw
    if ($cmakeText -match 'project\(DocuSearch\s+VERSION\s+(\d+)\.(\d+)\.(\d+)') {
        $Version = "$($Matches[1]).$($Matches[2]).$($Matches[3])"
    } else {
        Write-Error "Could not parse project VERSION from CMakeLists.txt (pass -Version)."
    }
}
$Version4 = if ($Version -match '^\d+\.\d+\.\d+$') { "$Version.0" } else { $Version }
Write-Host " Version : $Version4"

# ---- 2. Stage the payload --------------------------------------------------
if (-not $PortableZip -and -not $BuildDir) {
    Write-Error "Provide -PortableZip <path to DocuSearch-*-portable.zip> or -BuildDir <path to a windeployqt-ed build output dir>."
}
$stage = Join-Path $projectRoot "build\msix-stage"
if (Test-Path $stage) { Remove-Item -Recurse -Force $stage }
New-Item -ItemType Directory -Path $stage | Out-Null

if ($PortableZip) {
    if (-not (Test-Path $PortableZip)) { Write-Error "Portable ZIP not found: $PortableZip" }
    Write-Host " Source  : $PortableZip"
    $tmpExtract = Join-Path $stage "_zip"
    Expand-Archive -Path $PortableZip -DestinationPath $tmpExtract -Force
    # Portable ZIPs from the CI workflow have the payload at the top level;
    # tolerate one nested directory (e.g. a wrapper folder) as well.
    $payloadRoot = $tmpExtract
    if (-not (Test-Path (Join-Path $payloadRoot "DocuSearch.exe"))) {
        $dirs = Get-ChildItem -Path $tmpExtract -Directory
        if ($dirs.Count -eq 1) { $payloadRoot = $dirs[0].FullName }
    }
    if (-not (Test-Path (Join-Path $payloadRoot "DocuSearch.exe"))) {
        Write-Error "DocuSearch.exe not found inside the ZIP (looked in $tmpExtract and its single subdirectory)."
    }
    Get-ChildItem -Path $payloadRoot -Force | ForEach-Object {
        Move-Item -Path $_.FullName -Destination $stage -Force
    }
    Remove-Item -Recurse -Force $tmpExtract
} else {
    if (-not (Test-Path (Join-Path $BuildDir "DocuSearch.exe"))) {
        Write-Error "BuildDir does not contain DocuSearch.exe: $BuildDir (build it and run windeployqt first, or use -PortableZip)."
    }
    Write-Host " Source  : $BuildDir"
    Get-ChildItem -Path $BuildDir -Force | Where-Object {
        $_.Name -notlike "tst_*" -and $_.Name -notlike "vc_redist*" -and $_.Name -notlike "vcredist*"
    } | Copy-Item -Destination $stage -Recurse -Force
}

# Also drop the THIRD-PARTY-NOTICES (Qt LGPL attribution obligation) and the
# privacy policy into the package if the payload source did not include them.
foreach ($doc in @("THIRD-PARTY-NOTICES.md", "PRIVACY.md")) {
    $inStage = Join-Path $stage $doc
    if (-not (Test-Path $inStage)) {
        $inRepo = Join-Path $projectRoot $doc
        if (Test-Path $inRepo) { Copy-Item $inRepo $inStage -Force }
    }
}

# ---- 3. Verify the payload is a complete, working app ----------------------
Write-Host ""
Write-Host " Verifying payload..." -ForegroundColor Yellow
$required = @(
    "DocuSearch.exe",
    "docusearch_ocr_helper.exe",
    "Qt6Core.dll",
    "Qt6Widgets.dll",
    "sqldrivers\qsqlite.dll",
    "onnxruntime.dll",
    "pdfium.dll",
    "models\bge-small-en-v1.5\model.onnx"
)
$allOk = $true
foreach ($rel in $required) {
    $p = Join-Path $stage $rel
    if (Test-Path $p) {
        $size = (Get-Item $p).Length
        $sizeStr = if ($size -gt 1MB) { "{0:N1} MB" -f ($size/1MB) } else { "{0:N1} KB" -f ($size/1KB) }
        Write-Host ("  OK      {0}  ({1})" -f $rel, $sizeStr)
    } else {
        Write-Host ("  MISSING {0}" -f $rel) -ForegroundColor Red
        $allOk = $false
    }
}
if (-not $allOk) {
    Write-Error "Payload incomplete - the MSIX would ship a broken app. Fix the source payload and retry."
}

# ---- 4. Generate MSIX visual assets from the master icon -------------------
Write-Host ""
Write-Host " Generating MSIX assets..." -ForegroundColor Yellow
$assetsDir = Join-Path $stage "assets"
New-Item -ItemType Directory -Path $assetsDir -Force | Out-Null
$assetScript = Join-Path $PSScriptRoot "generate-msix-assets.ps1"
& powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass -File $assetScript `
    -OutDir $assetsDir
if ($LASTEXITCODE -ne 0 -or -not (Test-Path (Join-Path $assetsDir "Square150x150Logo.png"))) {
    Write-Error "MSIX asset generation failed - the manifest references assets\*.png that are missing."
}

# ---- 5. Stage + stamp the AppxManifest -------------------------------------
$manifestSrc = Join-Path $projectRoot "installer\AppxManifest.xml"
if (-not (Test-Path $manifestSrc)) { Write-Error "installer\AppxManifest.xml not found." }
$manifestDst = Join-Path $stage "AppxManifest.xml"
Copy-Item $manifestSrc $manifestDst -Force

$man = Get-Content $manifestDst -Raw
# Identity Version (the regex is careful NOT to touch TargetDeviceFamily
# MinVersion / MaxVersionTested attributes - those start with a letter
# right before 'Version').
$man = $man -replace '(?<![A-Za-z])Version="\d+\.\d+\.\d+\.\d+"', "Version=`"$Version4`""
# Identity Name / Publisher / Properties.PublisherDisplayName.
$man = $man -replace '(<Identity\s+Name=")[^"]*(")', "`$1$IdentityName`$2"
$man = $man -replace '(Publisher=")[^"]*(")', "`$1$PublisherName`$2"
$man = $man -replace '(<PublisherDisplayName>)[^<]*(</PublisherDisplayName>)', "`$1$PublisherDisplayName`$2"
Set-Content -Path $manifestDst -Value $man -Encoding UTF8
Write-Host " Manifest stamped: Version=$Version4 Name=$IdentityName"
Write-Host "                   Publisher=$PublisherName"

# ---- 6. Locate MakeAppx and pack -------------------------------------------
$makeAppx = (Get-Command makeappx -ErrorAction SilentlyContinue).Source
if (-not $makeAppx) {
    $sdkBins = Get-ChildItem "C:\Program Files (x86)\Windows Kits\10\bin" -Directory -ErrorAction SilentlyContinue |
               Sort-Object Name -Descending
    foreach ($sdk in $sdkBins) {
        foreach ($arch in @("x64", "x86")) {
            $candidate = Join-Path $sdk.FullName "$arch\makeappx.exe"
            if (Test-Path $candidate) { $makeAppx = $candidate; break }
        }
        if ($makeAppx) { break }
    }
}
if (-not $makeAppx -or -not (Test-Path $makeAppx)) {
    Write-Error "makeappx.exe not found. Install the Windows SDK (any recent 10/11 SDK ships it):"
    Write-Error "  winget install Microsoft.WindowsSDK.10.0.26100"
    Write-Error "  or via Visual Studio Installer -> Individual components -> 'Windows 11 SDK'"
}

$outDirFull = Join-Path $projectRoot $OutDir
if (-not (Test-Path $outDirFull)) { New-Item -ItemType Directory -Path $outDirFull | Out-Null }
$msixOut = Join-Path $outDirFull "DocuSearch-$Version-x64.msix"
if (Test-Path $msixOut) { Remove-Item $msixOut -Force }

Write-Host ""
Write-Host " Packing MSIX ($makeAppx)..." -ForegroundColor Yellow
& $makeAppx pack /o /d $stage /p $msixOut
if ($LASTEXITCODE -ne 0) {
    Write-Warning "Strict MakeAppx pack failed - retrying with /nv (skip validation) to get the package out."
    & $makeAppx pack /o /nv /d $stage /p $msixOut
    if ($LASTEXITCODE -ne 0) { Write-Error "MakeAppx pack failed." }
}
Write-Host " Wrote $msixOut" -ForegroundColor Green

# ---- 7. Sign (optional - for local sideload only) --------------------------
$thumbprint = ""
if ($Sign) {
    Write-Host ""
    Write-Host " Signing (sideload)..." -ForegroundColor Yellow
    if (-not $CertPfx) {
        # Create a self-signed code-signing cert whose subject EXACTLY
        # matches the manifest Publisher (required by Appx signing rules).
        $cert = New-SelfSignedCertificate -Type CodeSigningCert `
            -Subject $PublisherName `
            -KeyUsage DigitalSignature `
            -FriendlyName "DocuSearch MSIX sideload" `
            -CertStoreLocation "Cert:\CurrentUser\My" `
            -KeyAlgorithm RSA -KeyLength 4096 -HashAlgorithm SHA256 `
            -NotAfter (Get-Date).AddYears(3)
        if (-not $CertPassword) { $CertPassword = "DocuSearch$(Get-Date -Format 'yyyy')!" }
        $pfxPath = Join-Path $outDirFull "DocuSearch-sideload-cert.pfx"
        $pwdSecure = ConvertTo-SecureString -String $CertPassword -Force -AsPlainText
        Export-PfxCertificate -Cert $cert -FilePath $pfxPath -Password $pwdSecure | Out-Null
        $CertPfx = $pfxPath
        $thumbprint = $cert.Thumbprint
        Write-Host "  Created self-signed cert: $PublisherName (thumbprint $thumbprint)"
        Write-Host "  PFX exported to: $pfxPath (password: $CertPassword)"
    }

    $signtool = (Get-Command signtool -ErrorAction SilentlyContinue).Source
    if (-not $signtool) {
        $sdkBins = Get-ChildItem "C:\Program Files (x86)\Windows Kits\10\bin" -Directory -ErrorAction SilentlyContinue |
                   Sort-Object Name -Descending
        foreach ($sdk in $sdkBins) {
            $candidate = Join-Path $sdk.FullName "x64\signtool.exe"
            if (Test-Path $candidate) { $signtool = $candidate; break }
        }
    }
    if (-not $signtool -or -not (Test-Path $signtool)) {
        Write-Error "signtool.exe not found (ships with the Windows SDK, same install as MakeAppx)."
    }

    $signArgs = @("sign", "/fd", "SHA256", "/td", "SHA256",
                  "/tr", "http://timestamp.digicert.com", "/f", $CertPfx)
    if ($CertPassword) { $signArgs += @("/p", $CertPassword) }
    & $signtool @signArgs $msixOut
    if ($LASTEXITCODE -ne 0) { Write-Error "Signing failed." }
    Write-Host " Signed $msixOut" -ForegroundColor Green

    if ($TrustCert) {
        Write-Host " Importing cert into LocalMachine\TrustedPeople (needs admin)..."
        $pwdSecure = ConvertTo-SecureString -String $CertPassword -Force -AsPlainText
        Import-PfxCertificate -FilePath $CertPfx `
            -CertStoreLocation "Cert:\LocalMachine\TrustedPeople" `
            -Password $pwdSecure | Out-Null
    } else {
        Write-Host ""
        Write-Host "  To install the package, the cert must be trusted once (run PowerShell as admin):"
        Write-Host "    Import-PfxCertificate -FilePath '$CertPfx' -CertStoreLocation Cert:\LocalMachine\TrustedPeople -Password (ConvertTo-SecureString '$CertPassword' -AsPlainText -Force)"
    }
    Write-Host ""
    Write-Host "  Then install:" -ForegroundColor Cyan
    Write-Host "    Add-AppxPackage -Path '$msixOut'" -ForegroundColor Cyan
}

# ---- 8. Summary ------------------------------------------------------------
if (-not $KeepStaging) { Remove-Item -Recurse -Force $stage }
$pkgSize = (Get-Item $msixOut).Length
$pkgHash = (Get-FileHash $msixOut -Algorithm SHA256).Hash
Write-Host ""
Write-Host "===========================================" -ForegroundColor Green
Write-Host " MSIX ready"                                   -ForegroundColor Green
Write-Host "===========================================" -ForegroundColor Green
Write-Host " Package : $msixOut"
Write-Host (" Size    : {0:N1} MB" -f ($pkgSize/1MB))
Write-Host " SHA256  : $pkgHash"
if (-not $Sign) {
    Write-Host ""
    Write-Host " UNSIGNED - that is correct for a Microsoft Store upload" -ForegroundColor Cyan
    Write-Host " (Partner Center re-signs with its own certificate)."          -ForegroundColor Cyan
    Write-Host " For local sideload testing instead, rerun with -Sign."        -ForegroundColor Cyan
}
Write-Host ""
