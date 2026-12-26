[CmdletBinding()]
param(
    [string]$Prefix = '',

    [string]$WorkDir = '',

    [ValidateSet('All', 'qtbase', 'qtdeclarative', 'qtquickcontrols2')]
    [string]$Module = 'All'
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
    Write-Host "[PASS] Reusing verified static Qt 5.15.2 SDK ($Module): $Prefix"
    Write-Output $Prefix
    return
}

if ([string]::IsNullOrWhiteSpace($WorkDir)) {
    $WorkDir = Join-Path ([System.IO.Path]::GetTempPath()) 'serialctl-qt-static-5.15.2-build'
}
$WorkDir = [System.IO.Path]::GetFullPath($WorkDir)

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

$catalog = @{
    qtbase = @{
        Dir    = 'qtbase-everywhere-src-5.15.2'
        Name   = 'qtbase-everywhere-src-5.15.2.tar.xz'
        Sha256 = '909fad2591ee367993a75d7e2ea50ad4db332f05e1c38dd7a5a274e156a4e0f8'
        Urls   = @(
            'https://download.qt.io/archive/qt/5.15/5.15.2/submodules/qtbase-everywhere-src-5.15.2.tar.xz',
            'https://ftp.fau.de/qtproject/archive/qt/5.15/5.15.2/submodules/qtbase-everywhere-src-5.15.2.tar.xz',
            'https://mirrors.ukfast.co.uk/sites/qt.io/archive/qt/5.15/5.15.2/submodules/qtbase-everywhere-src-5.15.2.tar.xz'
        )
    }
    qtdeclarative = @{
        Dir    = 'qtdeclarative-everywhere-src-5.15.2'
        Name   = 'qtdeclarative-everywhere-src-5.15.2.tar.xz'
        Sha256 = 'c600d09716940f75d684f61c5bdaced797f623a86db1627da599027f6c635651'
        Urls   = @(
            'https://download.qt.io/archive/qt/5.15/5.15.2/submodules/qtdeclarative-everywhere-src-5.15.2.tar.xz',
            'https://ftp.fau.de/qtproject/archive/qt/5.15/5.15.2/submodules/qtdeclarative-everywhere-src-5.15.2.tar.xz',
            'https://mirrors.ukfast.co.uk/sites/qt.io/archive/qt/5.15/5.15.2/submodules/qtdeclarative-everywhere-src-5.15.2.tar.xz'
        )
    }
    qtquickcontrols2 = @{
        Dir    = 'qtquickcontrols2-everywhere-src-5.15.2'
        Name   = 'qtquickcontrols2-everywhere-src-5.15.2.tar.xz'
        Sha256 = '671b6ce5f4b8ecc94db622d5d5fb29ef4ff92819be08e5ea55bfcab579de8919'
        Urls   = @(
            'https://download.qt.io/archive/qt/5.15/5.15.2/submodules/qtquickcontrols2-everywhere-src-5.15.2.tar.xz',
            'https://ftp.fau.de/qtproject/archive/qt/5.15/5.15.2/submodules/qtquickcontrols2-everywhere-src-5.15.2.tar.xz',
            'https://mirrors.ukfast.co.uk/sites/qt.io/archive/qt/5.15/5.15.2/submodules/qtquickcontrols2-everywhere-src-5.15.2.tar.xz'
        )
    }
}

function Get-VerifiedArchive {
    param([Parameter(Mandatory = $true)][hashtable]$Item)

    $dest = Join-Path $archivesDir $Item.Name
    if (Test-Path -LiteralPath $dest -PathType Leaf) {
        $existingHash = (Get-FileHash -LiteralPath $dest -Algorithm SHA256).Hash.ToLowerInvariant()
        if ($existingHash -eq $Item.Sha256) {
            Write-Host "[PASS] Cached archive verified: $($Item.Name)"
            return $dest
        }
        Remove-Item -LiteralPath $dest -Force
    }
    foreach ($url in $Item.Urls) {
        Write-Host "==> Downloading $($Item.Name) from $url"
        $tmp = "$dest.part"
        if (Test-Path -LiteralPath $tmp) { Remove-Item -LiteralPath $tmp -Force }
        & curl.exe -fsSL --retry 3 --retry-delay 5 --connect-timeout 30 --speed-time 30 --speed-limit 10240 --max-time 300 -o $tmp $url
        if ($LASTEXITCODE -eq 0 -and (Test-Path -LiteralPath $tmp -PathType Leaf)) {
            $hash = (Get-FileHash -LiteralPath $tmp -Algorithm SHA256).Hash.ToLowerInvariant()
            if ($hash -eq $Item.Sha256) {
                Move-Item -LiteralPath $tmp -Destination $dest -Force
                Write-Host "[PASS] Verified $($Item.Name) ($hash)"
                return $dest
            }
            Write-Warning "SHA-256 mismatch from $url (got $hash, expected $($Item.Sha256))"
            Remove-Item -LiteralPath $tmp -Force -ErrorAction SilentlyContinue
        }
    }
    throw "Failed to download and verify $($Item.Name)"
}

function Expand-TarXzArchive {
    param(
        [Parameter(Mandatory = $true)][string]$ArchivePath,
        [Parameter(Mandatory = $true)][string]$DestinationDir
    )

    # Windows Server 2022 bsdtar (C:\Windows\System32\tar.exe) hangs indefinitely on
    # Qt 5.15.2 .tar.xz archives. Use 7z.exe (preinstalled on GitHub windows-2022)
    # with a Python stdlib tarfile fallback.
    $sevenZipCmd = Get-Command '7z.exe' -ErrorAction SilentlyContinue | Select-Object -First 1
    $sevenZipPath = if ($null -ne $sevenZipCmd) {
        $sevenZipCmd.Source
    } elseif (Test-Path -LiteralPath 'C:\Program Files\7-Zip\7z.exe' -PathType Leaf) {
        'C:\Program Files\7-Zip\7z.exe'
    } else {
        $null
    }

    if ($sevenZipPath) {
        $tarName = [System.IO.Path]::GetFileNameWithoutExtension($ArchivePath)
        $tarPath = Join-Path $DestinationDir $tarName
        if (Test-Path -LiteralPath $tarPath) { Remove-Item -LiteralPath $tarPath -Force }
        Write-Host ("[{0}] ==> Decompressing .xz with 7z: {1}" -f (Get-Date -Format 'HH:mm:ss'), (Split-Path $ArchivePath -Leaf))
        & $sevenZipPath x $ArchivePath "-o$DestinationDir" -y -aoa -bd | Out-Null
        if ($LASTEXITCODE -ne 0 -or -not (Test-Path -LiteralPath $tarPath -PathType Leaf)) {
            throw "7z failed to decompress $ArchivePath (exit code $LASTEXITCODE)"
        }
        Write-Host ("[{0}] ==> Unpacking .tar with 7z: {1}" -f (Get-Date -Format 'HH:mm:ss'), $tarName)
        & $sevenZipPath x $tarPath "-o$DestinationDir" -y -aoa -bd | Out-Null
        $tarExit = $LASTEXITCODE
        Remove-Item -LiteralPath $tarPath -Force -ErrorAction SilentlyContinue
        if ($tarExit -ne 0) {
            throw "7z failed to unpack $tarPath (exit code $tarExit)"
        }
        Write-Host ("[{0}] [PASS] Extracted with 7z: {1}" -f (Get-Date -Format 'HH:mm:ss'), (Split-Path $ArchivePath -Leaf))
        return
    }

    $pythonCmd = Get-Command 'python.exe' -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($null -eq $pythonCmd) {
        $pythonCmd = Get-Command 'python' -ErrorAction SilentlyContinue | Select-Object -First 1
    }
    if ($null -eq $pythonCmd) {
        throw "Neither 7z.exe nor python is available to extract $ArchivePath safely"
    }
    Write-Host ("[{0}] ==> Extracting with Python tarfile: {1}" -f (Get-Date -Format 'HH:mm:ss'), (Split-Path $ArchivePath -Leaf))
    & $pythonCmd.Source -c "import sys, tarfile; tarfile.open(sys.argv[1], 'r:xz').extractall(sys.argv[2])" $ArchivePath $DestinationDir
    if ($LASTEXITCODE -ne 0) {
        throw "Python tarfile failed to extract $ArchivePath (exit code $LASTEXITCODE)"
    }
    Write-Host ("[{0}] [PASS] Extracted with Python tarfile: {1}" -f (Get-Date -Format 'HH:mm:ss'), (Split-Path $ArchivePath -Leaf))
}

function Repair-QtMsvc2022Headers {
    param(
        [Parameter(Mandatory = $true)][string]$ModuleName,
        [Parameter(Mandatory = $true)][string]$SourceDir
    )

    # Stock Qt 5.15.2 omits #include <limits> in several headers that specialize or use
    # std::numeric_limits, which fails under MSVC 2022 STL header cleanup.
    $candidates = switch ($ModuleName) {
        'qtbase' {
            @(
                'src\corelib\global\qfloat16.h',
                'src\corelib\text\qbytearraymatcher.h',
                'src\corelib\tools\qoffsetstringarray_p.h'
            )
        }
        'qtdeclarative' {
            @(
                'src\qmldebug\qqmlprofilerevent_p.h',
                'src\qml\jsruntime\qv4global_p.h',
                'src\qml\compiler\qv4bytecodegenerator_p.h'
            )
        }
        default { @() }
    }

    foreach ($rel in $candidates) {
        $fullPath = Join-Path $SourceDir $rel
        if (-not (Test-Path -LiteralPath $fullPath -PathType Leaf)) { continue }
        $text = [System.IO.File]::ReadAllText($fullPath)
        if ($text -match '(?m)^\s*#\s*include\s*<limits>') { continue }
        $patched = ([regex]'(?m)^([ \t]*#[ \t]*include\b)').Replace($text, "#include <limits>`r`n`$1", 1)
        if ($patched -ne $text) {
            [System.IO.File]::WriteAllText($fullPath, $patched, [System.Text.UTF8Encoding]::new($false))
            Write-Host "  [patch] Added #include <limits> to $rel"
        }
    }
}

function Invoke-QtModuleBuild {
    param([Parameter(Mandatory = $true)][string]$Name)

    $item = $catalog[$Name]
    $archive = Get-VerifiedArchive -Item $item
    $srcDir = Join-Path $WorkDir $item.Dir
    if (Test-Path -LiteralPath $srcDir) { Remove-Item -LiteralPath $srcDir -Recurse -Force }
    Write-Host "==> Extracting $($item.Name)"
    Expand-TarXzArchive -ArchivePath $archive -DestinationDir $WorkDir
    if (-not (Test-Path -LiteralPath $srcDir -PathType Container)) {
        throw "Failed to extract $($item.Name): expected directory $srcDir"
    }
    Repair-QtMsvc2022Headers -ModuleName $Name -SourceDir $srcDir

    $buildDir = Join-Path $WorkDir ("build-$Name")
    if (Test-Path -LiteralPath $buildDir) { Remove-Item -LiteralPath $buildDir -Recurse -Force }
    New-Item -ItemType Directory -Path $buildDir -Force | Out-Null

    if ($Name -eq 'qtbase') {
        if (Test-Path -LiteralPath $Prefix) { Remove-Item -LiteralPath $Prefix -Recurse -Force }
        $configureCmd = "call `"$srcDir\configure.bat`" -prefix `"$Prefix`" -opensource -confirm-license -release -static -static-runtime -platform win32-msvc -mp -make-tool nmake -no-opengl -no-angle -no-openssl -no-icu -no-dbus -no-feature-sql -no-feature-testlib -no-feature-concurrent -no-feature-printer -nomake examples -nomake tests -nomake tools < NUL"
    } elseif ($Name -eq 'qtdeclarative') {
        $configureCmd = "`"$Prefix\bin\qmake.exe`" `"$srcDir\qtdeclarative.pro`" -- -no-qml-debug -no-d3d12 -no-quick-designer -no-feature-quick-particles < NUL"
    } elseif ($Name -eq 'qtquickcontrols2') {
        $configureCmd = "`"$Prefix\bin\qmake.exe`" `"$srcDir\qtquickcontrols2.pro`" -- -no-style-fusion -no-style-imagine -no-style-material -no-style-universal < NUL"
    }

    $batchPath = Join-Path $WorkDir ("build-$Name.cmd")
    # Use native nmake + MSVC /MP (-mp) instead of jom to avoid jom jobserver deadlocks on Windows Server 2022 CI.
    $batchContent = @"
@echo off
setlocal enableextensions
call "$vcvars"
if errorlevel 1 exit /b 1

echo [%DATE% %TIME%] ==> Configuring $Name
cd /d "$buildDir"
$configureCmd
if errorlevel 1 exit /b 1

echo [%DATE% %TIME%] ==> Building $Name (nmake + /MP)
nmake /NOLOGO /S < NUL
if errorlevel 1 exit /b 1

echo [%DATE% %TIME%] ==> Installing $Name
nmake /NOLOGO /S install < NUL
if errorlevel 1 exit /b 1
echo [%DATE% %TIME%] ==> Finished $Name
exit /b 0
"@
    [IO.File]::WriteAllText($batchPath, $batchContent, [Text.UTF8Encoding]::new($false))

    Write-Host "==> Building static Qt 5.15.2 module: $Name (nmake + /MP)"
    & cmd.exe /c "`"$batchPath`""
    if ($LASTEXITCODE -ne 0) {
        throw "Static Qt 5.15.2 module '$Name' build failed with exit code $LASTEXITCODE"
    }

    # Reclaim disk space immediately after each module installs into $Prefix.
    Remove-Item -LiteralPath $buildDir -Recurse -Force -ErrorAction SilentlyContinue
    Remove-Item -LiteralPath $srcDir -Recurse -Force -ErrorAction SilentlyContinue
    Remove-Item -LiteralPath $archive -Force -ErrorAction SilentlyContinue
    Remove-Item -LiteralPath $batchPath -Force -ErrorAction SilentlyContinue
}

$modulesToBuild = if ($Module -eq 'All') {
    @('qtbase', 'qtdeclarative', 'qtquickcontrols2')
} else {
    @($Module)
}

Push-Location -LiteralPath ([System.IO.Path]::GetTempPath())
try {
    foreach ($mod in $modulesToBuild) {
        Invoke-QtModuleBuild -Name $mod
    }
} finally {
    Pop-Location
}

if ($Module -eq 'All' -or $Module -eq 'qtquickcontrols2') {
    if (-not (Test-StaticQtSdkReady -InstallPrefix $Prefix)) {
        throw "Static Qt 5.15.2 build completed but expected SDK files are missing under $Prefix"
    }
    Remove-Item -LiteralPath $WorkDir -Recurse -Force -ErrorAction SilentlyContinue
    Write-Host "[PASS] Built and verified static Qt 5.15.2 SDK: $Prefix"
} else {
    Write-Host "[PASS] Built and installed static Qt 5.15.2 module '$Module' into: $Prefix"
}
Write-Output $Prefix
