# ============================================================
# generate-msix-assets.ps1 — MSIX visual assets from the master icon
# ============================================================
# Produces every PNG the installer/AppxManifest.xml references, from
# resources/icons/DocuSearch-256.png (falls back to DocuSearch.ico).
#
# Invoked by scripts/make-msix.ps1 via Windows PowerShell 5.1
# (powershell.exe), which always ships System.Drawing — newer pwsh 7.x
# dropped System.Drawing.Common from its default assemblies. It also
# runs fine directly in Windows PowerShell.
#
# Asset set (matches the manifest):
#   StoreLogo.png            50 x 50
#   Square44x44Logo.png      44 x 44
#   Square71x71Logo.png      71 x 71
#   Square150x150Logo.png   150 x 150
#   Square310x310Logo.png   310 x 310
#   Wide310x150Logo.png     310 x 150   (letterboxed)
#   SplashScreen.png        620 x 300   (letterboxed)
#
# Wide/splash variants are letterboxed on a TRANSPARENT canvas (the
# manifest supplies the tile/splash background color), matching the
# behavior of scripts/build-release.ps1 stage 7a.
# ============================================================
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$OutDir,
    [string]$ProjectRoot = (Split-Path (Split-Path $PSScriptRoot -Parent) -Parent)
)

$ErrorActionPreference = "Stop"

# ---- Locate the master icon -------------------------------------------------
$masterPng = Join-Path $ProjectRoot "resources\icons\DocuSearch-256.png"
$masterIco = Join-Path $ProjectRoot "resources\icons\DocuSearch.ico"

Add-Type -AssemblyName System.Drawing

$src = $null
if (Test-Path $masterPng) {
    $src = [System.Drawing.Image]::FromFile($masterPng)
} elseif (Test-Path $masterIco) {
    # Icon constructor picks the closest frame (the .ico bundles 7 sizes,
    # including 256x256).
    $icon = New-Object System.Drawing.Icon($masterIco, 256, 256)
    $src = $icon.ToBitmap()
} else {
    Write-Error "Master icon not found: neither $masterPng nor $masterIco exists."
}

if ($src.Width -lt 128 -or $src.Height -lt 128) {
    Write-Warning ("Master icon is small ({0}x{1}) - large tiles will look soft. Prefer a 256x256 master." -f $src.Width, $src.Height)
}

# ---- Emit the asset set -----------------------------------------------------
if (-not (Test-Path $OutDir)) { New-Item -ItemType Directory -Path $OutDir -Force | Out-Null }

$assetSizes = [ordered]@{
    "StoreLogo.png"         = @(50, 50)
    "Square44x44Logo.png"   = @(44, 44)
    "Square71x71Logo.png"   = @(71, 71)
    "Square150x150Logo.png" = @(150, 150)
    "Square310x310Logo.png" = @(310, 310)
    "Wide310x150Logo.png"   = @(310, 150)
    "SplashScreen.png"      = @(620, 300)
}

foreach ($entry in $assetSizes.GetEnumerator()) {
    $w = $entry.Value[0]
    $h = $entry.Value[1]
    $bmp = New-Object System.Drawing.Bitmap $w, $h
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
    $g.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::HighQuality
    $g.PixelOffsetMode = [System.Drawing.Drawing2D.PixelOffsetMode]::HighQuality
    # Letterbox: center a min(w,h)-sized square on the canvas so the
    # square master icon is never stretched on wide/splash variants.
    $side = [Math]::Min($w, $h)
    $x = [int](($w - $side) / 2)
    $y = [int](($h - $side) / 2)
    $g.DrawImage($src, $x, $y, $side, $side)
    $outPath = Join-Path $OutDir $entry.Key
    $bmp.Save($outPath, [System.Drawing.Imaging.ImageFormat]::Png)
    $g.Dispose()
    $bmp.Dispose()
    Write-Host ("  {0}  ({1}x{2})" -f $entry.Key, $w, $h)
}

$src.Dispose()
Write-Host "MSIX assets written to $OutDir"
