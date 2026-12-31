[CmdletBinding()]
param(
    [ValidateSet('x64', 'All')]
    [string]$Architecture = 'All',

    [ValidateSet('Debug', 'Release', 'RelWithDebInfo', 'MinSizeRel')]
    [string]$Configuration = 'Release',

    [switch]$Clean,

    [switch]$ProductionOnly,

    # Optional production-only compilation. The default still builds all targets.
    [ValidateSet('serialctl')]
    [string]$Target
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'common.ps1')

$repositoryRoot = Get-SerialCtlRepositoryRoot
$buildRoot = Get-SerialCtlBuildRoot -RepositoryRoot $repositoryRoot
$cmakePath = Get-RequiredCommandPath -Name 'cmake.exe'
$generator = Get-SerialCtlVisualStudioGenerator -CMakePath $cmakePath
$buildTesting = if ($ProductionOnly) { 'OFF' } else { 'ON' }
$useQtStatic = Test-SerialCtlUsesQtStatic -RepositoryRoot $repositoryRoot

$parallelArgs = @('--parallel')
if ($env:SERIALCTL_BUILD_JOBS -match '^[1-9][0-9]*$') {
    $jobs = [int]$env:SERIALCTL_BUILD_JOBS
    $parallelArgs = @('--parallel', "$jobs", '--', "/m:$jobs", "/p:CL_MPcount=$jobs")
}

if ($useQtStatic) {
    $qtPrefix = Get-SerialCtlQtStaticPrefix -RepositoryRoot $repositoryRoot
    & (Join-Path $PSScriptRoot 'ensure-qt-static.ps1') -Prefix $qtPrefix | Out-Null
    $qtSourceDir = Join-Path $repositoryRoot 'src\qt'
    $qtPrefixForward = $qtPrefix.Replace('\', '/')
    foreach ($item in @(Resolve-SerialCtlArchitectures -Architecture $Architecture)) {
        $buildDirectory = Get-SerialCtlBuildDirectory -Architecture $item -RepositoryRoot $repositoryRoot
        if ($Clean) {
            Remove-SerialCtlSafeDirectory -Path $buildDirectory -AllowedParent $buildRoot
        }
        $platform = Get-SerialCtlCMakePlatform -Architecture $item
        $configureArgs = @(
            '-S', $qtSourceDir,
            '-B', $buildDirectory,
            '-G', $generator
        )
        if ($generator -match 'Visual Studio 18') {
            $configureArgs += @('-T', 'v143')
        }
        $configureArgs += @(
            '-A', $platform,
            "-DCMAKE_PREFIX_PATH=$qtPrefixForward",
            '-DSERIALCTL_QT_STATIC_EXPERIMENT=ON',
            '-DSERIALCTL_QT_OFFLINE_VOICE_ENABLED=OFF',
            "-DSERIALCTL_QT_TESTS=$buildTesting"
        )
        Invoke-SerialCtlExternalCommand -FilePath $cmakePath -Description "Configure Qt static $item" -Arguments $configureArgs
        $buildArguments = @(
            '--build', $buildDirectory,
            '--config', $Configuration
        )
        if ($Target -eq 'serialctl' -or $ProductionOnly) {
            $buildArguments += @('--target', 'serialctl-qt', 'qt_check_static_layout')
        }
        $buildArguments += $parallelArgs
        Invoke-SerialCtlExternalCommand -FilePath $cmakePath -Description "Build Qt static $item $Configuration" -Arguments $buildArguments
    }
    Write-Host "[PASS] SerialCtl Qt static build completed: $Architecture / $Configuration"
    return
}

foreach ($item in @(Resolve-SerialCtlArchitectures -Architecture $Architecture)) {
    $buildDirectory = Get-SerialCtlBuildDirectory -Architecture $item -RepositoryRoot $repositoryRoot
    if ($Clean) {
        Remove-SerialCtlSafeDirectory -Path $buildDirectory -AllowedParent $buildRoot
    }

    $platform = Get-SerialCtlCMakePlatform -Architecture $item
    Invoke-SerialCtlExternalCommand -FilePath $cmakePath -Description "Configure $item" -Arguments @(
        '-S', $repositoryRoot,
        '-B', $buildDirectory,
        '-G', $generator,
        '-A', $platform,
        "-DBUILD_TESTING=$buildTesting"
    )
    $buildArguments = @(
        '--build', $buildDirectory,
        '--config', $Configuration
    )
    if ($Target) { $buildArguments += @('--target', $Target) }
    $buildArguments += $parallelArgs
    Invoke-SerialCtlExternalCommand -FilePath $cmakePath -Description "Build $item $Configuration" -Arguments $buildArguments
}

Write-Host "[PASS] SerialCtl build completed: $Architecture / $Configuration"
