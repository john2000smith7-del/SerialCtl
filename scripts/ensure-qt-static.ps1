[CmdletBinding()]
param(
    [string]$Prefix = '',

    [string]$WorkDir = '',

    [int]$Jobs = 0
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

function Test-StaticQtSdkReady {
    param([Parameter(Mandatory = $true)][string]$InstallPrefix)

    $required = @(
        'bin\qmake.exe',
        'lib\cmake\Qt5\Qt5Config.cmake',
        'lib\cmake\Qt5Quick\Qt5QuickConfig.cmake',
        'lib\cmake\Qt5QmlImportScanner\Qt5QmlImportScannerConfig.cmake',
        'lib\Qt5Core.lib',
        'lib\Qt5Gui.lib',
        'lib\Qt5Quick.lib',
        'lib\Qt5QuickControls2.lib',
        'plugins\platforms\qwindows.lib',
        'plugins\platforms\qoffscreen.lib'
    )
    foreach ($rel in $required) {
        if (-not (Test-Path -LiteralPath (Join-Path $InstallPrefix $rel) -PathType Leaf)) {
            return $false
        }
    }
    if (Test-Path -LiteralPath (Join-Path $InstallPrefix 'bin\Qt5Core.dll') -PathType Leaf) {
        throw "Qt prefix appears to be dynamic (Qt5Core.dll found), expected static Qt 5.15.2 SDK: $InstallPrefix"
    }
    return $true
}

if ([string]::IsNullOrWhiteSpace($Prefix)) {
    if (-not [string]::IsNullOrWhiteSpace($env:SERIALCTL_QT_STATIC_PREFIX)) {
        $Prefix = $env:SERIALCTL_QT_STATIC_PREFIX
    } else {
        $Prefix = 'C:\qt-static-5.15.2'
    }
}
$Prefix = [System.IO.Path]::GetFullPath($Prefix)

if (Test-StaticQtSdkReady -InstallPrefix $Prefix) {
    Write-Host "[PASS] Reusing verified static Qt 5.15.2 SDK: $Prefix"
    Write-Output $Prefix
    return
}

if ([string]::IsNullOrWhiteSpace($WorkDir)) {
    $WorkDir = Join-Path ([System.IO.Path]::GetTempPath()) 'serialctl-qt-static-5.15.2-build'
}
$WorkDir = [System.IO.Path]::GetFullPath($WorkDir)
if ($Jobs -le 0) {
    $Jobs = [Math]::Max(2, [Environment]::ProcessorCount)
}

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (-not (Test-Path -LiteralPath $vswhere -PathType Leaf)) {
    throw "vswhere.exe not found: $vswhere"
}
$vsInstall = (& $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath | Select-Object -First 1).Trim()
if ([string]::IsNullOrWhiteSpace($vsInstall)) {
    throw 'Visual Studio C++ x64 build tools were not found'
}
$vcvars = Join-Path $vsInstall 'VC\Auxiliary\Build\vcvars64.bat'
if (-not (Test-Path -LiteralPath $vcvars -PathType Leaf)) {
    throw "vcvars64.bat not found: $vcvars"
}

$archivesDir = Join-Path $WorkDir 'archives'
New-Item -ItemType Directory -Path $archivesDir -Force | Out-Null

$downloads = @(
    @{
        Name   = 'jom_1_1_4.zip'
        Sha256 = 'd533c1ef49214229681e90196ed2094691e8c4a0a0bef0b2c901debcb562682b'
        Urls   = @(
            'https://download.qt.io/official_releases/jom/jom_1_1_4.zip',
            'https://ftp.fau.de/qtproject/official_releases/jom/jom_1_1_4.zip',
            'https://mirrors.ukfast.co.uk/sites/qt.io/official_releases/jom/jom_1_1_4.zip'
        )
    },
    @{
        Name   = 'qtbase-everywhere-src-5.15.2.tar.xz'
        Sha256 = '909fad2591ee367993a75d7e2ea50ad4db332f05e1c38dd7a5a274e156a4e0f8'
        Urls   = @(
            'https://download.qt.io/archive/qt/5.15/5.15.2/submodules/qtbase-everywhere-src-5.15.2.tar.xz',
            'https://ftp.fau.de/qtproject/archive/qt/5.15/5.15.2/submodules/qtbase-everywhere-src-5.15.2.tar.xz',
            'https://mirrors.ukfast.co.uk/sites/qt.io/archive/qt/5.15/5.15.2/submodules/qtbase-everywhere-src-5.15.2.tar.xz'
        )
    },
    @{
        Name   = 'qtdeclarative-everywhere-src-5.15.2.tar.xz'
        Sha256 = 'c600d09716940f75d684f61c5bdaced797f623a86db1627da599027f6c635651'
        Urls   = @(
            'https://download.qt.io/archive/qt/5.15/5.15.2/submodules/qtdeclarative-everywhere-src-5.15.2.tar.xz',
            'https://ftp.fau.de/qtproject/archive/qt/5.15/5.15.2/submodules/qtdeclarative-everywhere-src-5.15.2.tar.xz',
            'https://mirrors.ukfast.co.uk/sites/qt.io/archive/qt/5.15/5.15.2/submodules/qtdeclarative-everywhere-src-5.15.2.tar.xz'
        )
    },
    @{
        Name   = 'qtquickcontrols2-everywhere-src-5.15.2.tar.xz'
        Sha256 = '671b6ce5f4b8ecc94db622d5d5fb29ef4ff92819be08e5ea55bfcab579de8919'
        Urls   = @(
            'https://download.qt.io/archive/qt/5.15/5.15.2/submodules/qtquickcontrols2-everywhere-src-5.15.2.tar.xz',
            'https://ftp.fau.de/qtproject/archive/qt/5.15/5.15.2/submodules/qtquickcontrols2-everywhere-src-5.15.2.tar.xz',
            'https://mirrors.ukfast.co.uk/sites/qt.io/archive/qt/5.15/5.15.2/submodules/qtquickcontrols2-everywhere-src-5.15.2.tar.xz'
        )
    }
)

foreach ($item in $downloads) {
    $dest = Join-Path $archivesDir $item.Name
    $valid = $false
    if (Test-Path -LiteralPath $dest -PathType Leaf) {
        $existingHash = (Get-FileHash -LiteralPath $dest -Algorithm SHA256).Hash.ToLowerInvariant()
        if ($existingHash -eq $item.Sha256) {
            Write-Host "[PASS] Cached archive verified: $($item.Name)"
            $valid = $true
        } else {
            Remove-Item -LiteralPath $dest -Force
        }
    }
    if (-not $valid) {
        foreach ($url in $item.Urls) {
            Write-Host "==> Downloading $($item.Name) from $url"
            $tmp = "$dest.part"
            if (Test-Path -LiteralPath $tmp) { Remove-Item -LiteralPath $tmp -Force }
            & curl.exe -fsSL --retry 3 --retry-delay 5 --connect-timeout 30 --speed-time 30 --speed-limit 10240 --max-time 300 -o $tmp $url
            if ($LASTEXITCODE -eq 0 -and (Test-Path -LiteralPath $tmp -PathType Leaf)) {
                $hash = (Get-FileHash -LiteralPath $tmp -Algorithm SHA256).Hash.ToLowerInvariant()
                if ($hash -eq $item.Sha256) {
                    Move-Item -LiteralPath $tmp -Destination $dest -Force
                    Write-Host "[PASS] Verified $($item.Name) ($hash)"
                    $valid = $true
                    break
                }
                Write-Warning "SHA-256 mismatch from $url (got $hash, expected $($item.Sha256))"
                Remove-Item -LiteralPath $tmp -Force -ErrorAction SilentlyContinue
            }
        }
    }
    if (-not $valid) {
        throw "Failed to download and verify $($item.Name)"
    }
}

$jomDir = Join-Path $WorkDir 'jom'
if (Test-Path -LiteralPath $jomDir) { Remove-Item -LiteralPath $jomDir -Recurse -Force }
Expand-Archive -LiteralPath (Join-Path $archivesDir 'jom_1_1_4.zip') -DestinationPath $jomDir -Force

foreach ($module in @('qtbase-everywhere-src-5.15.2', 'qtdeclarative-everywhere-src-5.15.2', 'qtquickcontrols2-everywhere-src-5.15.2')) {
    $srcDir = Join-Path $WorkDir $module
    if (Test-Path -LiteralPath $srcDir) { Remove-Item -LiteralPath $srcDir -Recurse -Force }
    Write-Host "==> Extracting $module.tar.xz"
    & tar.exe -xf (Join-Path $archivesDir "$module.tar.xz") -C $WorkDir
    if ($LASTEXITCODE -ne 0 -or -not (Test-Path -LiteralPath $srcDir -PathType Container)) {
        throw "Failed to extract $module.tar.xz"
    }
}

if (Test-Path -LiteralPath $Prefix) { Remove-Item -LiteralPath $Prefix -Recurse -Force }
$buildBase = Join-Path $WorkDir 'build-qtbase'
$buildDecl = Join-Path $WorkDir 'build-qtdeclarative'
$buildCtrl = Join-Path $WorkDir 'build-qtquickcontrols2'
foreach ($d in @($buildBase, $buildDecl, $buildCtrl)) {
    if (Test-Path -LiteralPath $d) { Remove-Item -LiteralPath $d -Recurse -Force }
    New-Item -ItemType Directory -Path $d -Force | Out-Null
}

$batchPath = Join-Path $WorkDir 'build-qt-static.cmd'
$batchContent = @"
@echo off
setlocal enableextensions
call "$vcvars"
if errorlevel 1 exit /b 1
set "PATH=$jomDir;%PATH%"

echo [%DATE% %TIME%] ==> Configuring qtbase 5.15.2 (static, /MT, software renderer, trimmed)
cd /d "$buildBase"
call "$WorkDir\qtbase-everywhere-src-5.15.2\configure.bat" -prefix "$Prefix" -opensource -confirm-license -release -static -static-runtime -platform win32-msvc -no-opengl -no-angle -no-openssl -no-icu -no-dbus -no-feature-sql -no-feature-testlib -no-feature-concurrent -no-feature-printer -nomake examples -nomake tests -nomake tools < NUL
if errorlevel 1 exit /b 1

echo [%DATE% %TIME%] ==> Building and installing qtbase (-j $Jobs)
jom /NOLOGO /S -j $Jobs < NUL
if errorlevel 1 exit /b 1
jom /NOLOGO /S install < NUL
if errorlevel 1 exit /b 1

echo [%DATE% %TIME%] ==> Configuring, building and installing qtdeclarative (-j $Jobs)
cd /d "$buildDecl"
"$Prefix\bin\qmake.exe" "$WorkDir\qtdeclarative-everywhere-src-5.15.2\qtdeclarative.pro" -- -no-qml-debug -no-d3d12 -no-quick-designer -no-feature-quick-particles < NUL
if errorlevel 1 exit /b 1
jom /NOLOGO /S -j $Jobs < NUL
if errorlevel 1 exit /b 1
jom /NOLOGO /S install < NUL
if errorlevel 1 exit /b 1

echo [%DATE% %TIME%] ==> Configuring, building and installing qtquickcontrols2 (-j $Jobs)
cd /d "$buildCtrl"
"$Prefix\bin\qmake.exe" "$WorkDir\qtquickcontrols2-everywhere-src-5.15.2\qtquickcontrols2.pro" -- -no-style-fusion -no-style-imagine -no-style-material -no-style-universal < NUL
if errorlevel 1 exit /b 1
jom /NOLOGO /S -j $Jobs < NUL
if errorlevel 1 exit /b 1
jom /NOLOGO /S install < NUL
if errorlevel 1 exit /b 1
echo [%DATE% %TIME%] ==> Static Qt 5.15.2 install complete
exit /b 0
"@
[IO.File]::WriteAllText($batchPath, $batchContent, [Text.UTF8Encoding]::new($false))

Write-Host "==> Building static Qt 5.15.2 SDK into $Prefix (jobs=$Jobs)"
& cmd.exe /c "`"$batchPath`""
if ($LASTEXITCODE -ne 0) {
    throw "Static Qt 5.15.2 build failed with exit code $LASTEXITCODE"
}

if (-not (Test-StaticQtSdkReady -InstallPrefix $Prefix)) {
    throw "Static Qt 5.15.2 build completed but expected SDK files are missing under $Prefix"
}

# Remove disposable source/build work tree after successful install to save disk space.
Remove-Item -LiteralPath $WorkDir -Recurse -Force -ErrorAction SilentlyContinue
Write-Host "[PASS] Built and verified static Qt 5.15.2 SDK: $Prefix"
Write-Output $Prefix
