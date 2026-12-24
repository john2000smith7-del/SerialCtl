[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)] [string]$Directory,
    [Parameter(Mandatory = $true)] [string]$Verifier,
    [switch]$StaticGui,
    [string]$ExpectedProductVersion = ''
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

if ($StaticGui) {
    $allowed = @('OLE32.dll', 'KERNEL32.dll', 'USER32.dll', 'GDI32.dll', 'SHELL32.dll', 'OLEAUT32.dll',
        'ADVAPI32.dll', 'USERENV.dll', 'VERSION.dll', 'NETAPI32.dll', 'WS2_32.dll', 'WINMM.dll',
        'IPHLPAPI.dll', 'IMM32.dll', 'UxTheme.dll', 'dwmapi.dll', 'WTSAPI32.dll', 'WINHTTP.dll', 'CRYPT32.dll', 'SETUPAPI.dll')
    $verifierArgs = @{
        Path = (Join-Path $Directory 'serialctl-qt.exe')
        Architecture = 'x64'
        Subsystem = 'GUI'
        AllowedDll = $allowed
    }
    if (-not [string]::IsNullOrWhiteSpace($ExpectedProductVersion)) {
        $verifierArgs['ExpectedProductVersion'] = $ExpectedProductVersion
    }
    & $Verifier @verifierArgs
    return
}

$imports = [ordered]@{
    'serialctl-telnet.exe' = @('WS2_32.dll', 'SHELL32.dll', 'ADVAPI32.dll', 'OLE32.dll', 'SETUPAPI.dll', 'CRYPT32.dll', 'KERNEL32.dll', 'USER32.dll')
    'serialctl-power.exe' = @('WS2_32.dll', 'SHELL32.dll', 'ADVAPI32.dll', 'OLE32.dll', 'KERNEL32.dll')
    'serialctl-ai.exe' = @('WINHTTP.dll', 'ADVAPI32.dll', 'OLE32.dll', 'CRYPT32.dll', 'KERNEL32.dll')
}
foreach ($name in $imports.Keys) {
    & $Verifier -Path (Join-Path $Directory $name) -Architecture x64 -Subsystem CUI -AllowedDll $imports[$name]
}
