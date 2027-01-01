# Demonstrate actual LGPL-compatible replacement of the public application's
# Qt SVG library with a separately rebuilt, modified shared library.
# Run from an x64 VS2022 developer shell, using an existing same-version Qt
# SDK and a completed isolated Docu-Search release build. No install needed.
param(
    [Parameter(Mandatory=$true)][string]$QtRoot,
    [string]$AppBin,
    [ValidateSet("All","Build","Verify")][string]$Mode = "All",
    [string]$WorkDirectory
)
$ErrorActionPreference = 'Stop'
$nl = [string][char]10
$QtRoot = (Resolve-Path $QtRoot).Path
if ($Mode -ne 'Build') {
    if (!$AppBin) { throw 'AppBin is required for runtime verification' }
    $AppBin = (Resolve-Path $AppBin).Path
}
if ($Mode -ne 'All' -and !$WorkDirectory) { throw 'Split modes require an explicit disposable WorkDirectory' }
$work = if ($WorkDirectory) { $WorkDirectory } else { Join-Path ([IO.Path]::GetTempPath()) ("docu-qt-relink-" + [guid]::NewGuid().ToString('N').Substring(0,10)) }
if ($Mode -eq 'Verify') { $work = (Resolve-Path $work).Path }
else {
    if (Test-Path -LiteralPath $work) { throw 'Refusing to reuse existing Qt replacement work directory' }
    $null = New-Item -ItemType Directory $work
}
$build = Join-Path $work 'build'
$p = $null
$oldProfile = $env:DOCUSEARCH_TEST_PROFILE
$oldMarker = $env:DOCUSEARCH_QT_RELINK_MARKER
try {
    if ($Mode -ne 'Verify') {
    $archive = Join-Path $work "qtsvg.tar.xz"
    # Use a Qt-listed mirror first; retry from the vendor's primary archive.
    # Both endpoints must produce the identical official source digest.
    $expected = 'B3223FE005F6A4C7F21F34E4EE6CE0094737CFF9503BA15BBB171AC18794F76D'
    $urls = @(
        'https://ftp.fau.de/qtproject/archive/qt/6.10/6.10.3/submodules/qtsvg-everywhere-src-6.10.3.tar.xz',
        'https://download.qt.io/archive/qt/6.10/6.10.3/submodules/qtsvg-everywhere-src-6.10.3.tar.xz'
    )
    $verified = $false
    foreach ($url in $urls) {
        Write-Host "Downloading pinned Qt SVG source from $url (90-second limit)"
        Remove-Item -LiteralPath $archive -Force -ErrorAction SilentlyContinue
        & curl.exe --fail --location --connect-timeout 15 --max-time 90 --silent --show-error --output $archive $url
        if ($LASTEXITCODE -eq 0 -and (Test-Path -LiteralPath $archive)) {
            if ((Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash -eq $expected) {
                $verified = $true
                break
            }
            Write-Warning 'Qt SVG source archive hash mismatch; trying next official endpoint.'
        }
    }
    if (!$verified) { throw 'Could not retrieve hash-verified Qt SVG source within bounded download time' }
    Write-Host 'Qt SVG source hash verified; extracting source.'
    # Windows tar.exe hung on this valid xz archive in hosted CI. Python's
    # bundled liblzma avoids that tool and filters paths and special entries.
    & python -c "import sys, tarfile; f=tarfile.open(sys.argv[1], 'r:xz'); f.extractall(sys.argv[2], filter='data'); print('Extracted %d validated archive members' % len(f.getmembers())); f.close()" $archive $work
    if ($LASTEXITCODE) { throw 'Qt source extraction failed' }
    Write-Host 'Qt SVG source extraction completed.'
    $source = Join-Path $work 'qtsvg-everywhere-src-6.10.3'
    $renderer = Join-Path $source 'src/svg/qsvgrenderer.cpp'
    $text = [IO.File]::ReadAllText($renderer)
    $anchor = 'bool QSvgRenderer::load(const QByteArray &contents)' + $nl + '{'
    $normalized = $text.Replace(([string][char]13+$nl),$nl)
    if (!$normalized.Contains($anchor)) { throw 'Unexpected Qt SVG source; no modification applied' }
    $normalized = $normalized.Replace('#include "qdebug.h"',('#include "qdebug.h"'+$nl+'#include <QFile>'))
    $modification = @'
bool QSvgRenderer::load(const QByteArray &contents)
{
    // Deliberate compatible LGPL modification, observable only with an
    // explicit diagnostic marker path. No modification to real user files.
    const QString relinkMarker = qEnvironmentVariable("DOCUSEARCH_QT_RELINK_MARKER");
    if (!relinkMarker.isEmpty()) {
        QFile markerFile(relinkMarker);
        if (markerFile.open(QIODevice::WriteOnly | QIODevice::Append))
            markerFile.write("Docu-Search: modified Qt SVG loaded\n");
    }
'@
    $normalized = $normalized.Replace($anchor,$modification)
    [IO.File]::WriteAllText($renderer,$normalized,[Text.UTF8Encoding]::new($false))
    $null = New-Item -ItemType Directory $build
    Write-Host 'Configuring modified Qt SVG module against matching Qt 6.10.3 SDK with Ninja Release.'
    & cmake -S $source -B $build -G Ninja "-DCMAKE_PREFIX_PATH=$QtRoot" -DCMAKE_BUILD_TYPE:STRING=Release -DQT_BUILD_TESTS=OFF -DQT_BUILD_EXAMPLES=OFF -DQT_BUILD_EXAMPLES_BY_DEFAULT=OFF
    if ($LASTEXITCODE -ne 0 -or !(Test-Path -LiteralPath (Join-Path $build 'CMakeCache.txt')) -or !(Test-Path -LiteralPath (Join-Path $build 'build.ninja'))) {
        throw 'Qt SVG module CMake configure failed'
    }
    $cache = Get-Content -LiteralPath (Join-Path $build 'CMakeCache.txt') -Raw
    if ($cache -notmatch '(?m)^CMAKE_BUILD_TYPE:STRING=Release
?$') { throw 'Qt SVG module is not configured as Release' }
    Write-Host 'Compiling modified Qt SVG module.'
    & cmake --build $build --config Release --parallel 2
    if ($LASTEXITCODE) { throw 'Modified Qt SVG compilation failed' }
    }
    $built = @(Get-ChildItem -LiteralPath $build -Recurse -File -Filter 'Qt6Svg.dll')
    if ($built.Count -ne 1) { throw 'Expected exactly one modified shared Qt SVG library' }
    $new = $built[0]
    if ($Mode -eq 'Build') {
        Get-FileHash -LiteralPath $new.FullName -Algorithm SHA256 | Select-Object -ExpandProperty Hash | Set-Content -LiteralPath (Join-Path $work 'built-svg.sha256') -Encoding ascii
        Write-Host 'Compiled modified shared Qt SVG library; same-job application acceptance remains mandatory.'
        return
    }
    if ($Mode -eq 'Verify' -and (Get-FileHash -LiteralPath $new.FullName).Hash -ne (Get-Content -LiteralPath (Join-Path $work 'built-svg.sha256') -Raw).Trim()) { throw 'Modified Qt build hash mismatch' }
    $oldHash = (Get-FileHash (Join-Path $AppBin 'Qt6Svg.dll')).Hash
    $newHash = (Get-FileHash $new.FullName).Hash
    if ($oldHash -eq $newHash) { throw 'Qt library did not change' }
    Write-Host 'Preparing disposable copy to test replacement Qt SVG library.'
    $copy = Join-Path $work 'runnable'
    $null = New-Item -ItemType Directory $copy
    Get-ChildItem -LiteralPath $AppBin | Where-Object { $_.Name -notlike 'tst_*' } | Copy-Item -Recurse -Force -Destination $copy
    Copy-Item -LiteralPath $new.FullName -Destination (Join-Path $copy 'Qt6Svg.dll') -Force
    $exe = Join-Path $copy 'DocuSearch.exe'
    if ((Get-FileHash $exe).Hash -ne (Get-FileHash (Join-Path $AppBin 'DocuSearch.exe')).Hash) { throw 'App binary changed in relink test' }
    $profile = Join-Path $work 'profile'
    $null=New-Item -ItemType Directory $profile
    [IO.File]::WriteAllText((Join-Path $profile '.docusearch-acceptance-profile'),'DocuSearch isolated profile v1',[Text.UTF8Encoding]::new($false))
    $settings = Join-Path $profile 'settings/DocuSearch'
    $null = New-Item -ItemType Directory -Path $settings -Force
    $iniPath = Join-Path $settings 'DocuSearch.ini'
    $iniLines = @('[General]','welcomeDone=true','monitorFileChanges=false','closeConfirmAsk=false')
    [IO.File]::WriteAllLines($iniPath,$iniLines,[Text.UTF8Encoding]::new($false))
    $actualIni = [IO.File]::ReadAllLines($iniPath)
    if ($actualIni.Count -ne $iniLines.Count -or ($actualIni -join $nl) -cne ($iniLines -join $nl)) { throw 'Invalid isolated test settings' }
    Write-Host 'Verified isolated profile INI lines; welcome handled and close confirmation disabled for unattended acceptance.'
    $env:DOCUSEARCH_TEST_PROFILE = $profile
    $env:DOCUSEARCH_QT_RELINK_MARKER = Join-Path $work 'modified-qt-marker.txt'
    Write-Host 'Starting unchanged application executable with rebuilt shared Qt SVG library.'
    $p = Start-Process -FilePath $exe -WorkingDirectory $copy -PassThru
    $ready=$false
    for($i=0;$i -lt 90;$i++) {
        Start-Sleep -Seconds 1
        $p.Refresh()
        if ($p.HasExited) { throw 'Application exited before modified Qt test' }
        if ($p.MainWindowTitle -match 'Docu-Search Preview 1\.8\.1 RC' -and $p.MainWindowHandle -ne 0 -and $p.Responding -and (Test-Path $env:DOCUSEARCH_QT_RELINK_MARKER)) {
            $ready=$true
            break
        }
    }
    if (!$ready) { throw 'Modified Qt was not demonstrably exercised in the responsive application' }
    # The app's startup reveal safety timer force-shows a hidden MainWindow
    # after 1200ms. Closing earlier can reopen an otherwise closed window.
    Start-Sleep -Seconds 5
    $p.Refresh()
    if ($p.HasExited -or !$p.Responding -or $p.MainWindowHandle -eq 0 -or $p.MainWindowTitle -notmatch 'Docu-Search Preview 1\.8\.1 RC') {
        throw 'Modified Qt app did not retain a responsive actual main window after startup settled'
    }
    $marker = Get-Content -LiteralPath $env:DOCUSEARCH_QT_RELINK_MARKER -Raw
    if (!$marker.Contains('Docu-Search: modified Qt SVG loaded')) { throw 'Modified-library execution marker not found' }
    $loaded = @($p.Modules | Where-Object { $_.ModuleName -ieq 'Qt6Svg.dll' })
    if ($loaded.Count -ne 1 -or $loaded[0].FileName -ne (Join-Path $copy 'Qt6Svg.dll')) { throw 'Wrong Qt SVG module loaded' }
    if ((Get-FileHash -LiteralPath $loaded[0].FileName).Hash -ne $newHash) { throw 'Loaded Qt SVG does not match compiled modified DLL' }
    Write-Host "Verified same application binary loading user-modified shared Qt SVG: original=$oldHash modified=$newHash"
    Write-Host "Responsive actual main window '$($p.MainWindowTitle)' and modification execution marker verified; no vendor certificate or Store entitlement."
    if (!$p.CloseMainWindow()) { throw 'Modified Qt main window could not close' }
    if (!$p.WaitForExit(30000)) {
        $p.Refresh()
        Write-Host "Close timeout: title='$($p.MainWindowTitle)', responding=$($p.Responding), handle=$($p.MainWindowHandle)"
        Get-ChildItem -LiteralPath (Join-Path $profile 'data/logs') -File -ErrorAction SilentlyContinue | ForEach-Object { Get-Content -LiteralPath $_.FullName -Tail 20 }
        throw 'Modified Qt app did not close normally within 30 seconds'
    }
    if ($p.ExitCode -ne 0) { throw "Modified Qt app unexpected exit code $($p.ExitCode)" }
    Write-Host 'Modified Qt app closed normally with exit code 0.'
    if ((Get-FileHash (Join-Path $AppBin 'Qt6Svg.dll')).Hash -ne $oldHash) { throw 'Original Qt library changed' }
} finally {
    if ($p -and !$p.HasExited) { Stop-Process -Id $p.Id -Force } # only disposable process created above
    $env:DOCUSEARCH_TEST_PROFILE = $oldProfile
    $env:DOCUSEARCH_QT_RELINK_MARKER = $oldMarker
    # Modified executable/library is purposely not distributed or installed.
}
