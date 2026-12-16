[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)] [string]$Directory,
    [Parameter(Mandatory = $true)] [string]$Verifier
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$imports = [ordered]@{
    'serialctl-telnet.exe' = @('WS2_32.dll', 'SHELL32.dll', 'ADVAPI32.dll', 'OLE32.dll', 'SETUPAPI.dll', 'CRYPT32.dll', 'KERNEL32.dll', 'USER32.dll')
    'serialctl-power.exe' = @('WS2_32.dll', 'SHELL32.dll', 'ADVAPI32.dll', 'OLE32.dll', 'KERNEL32.dll')
    'serialctl-ai.exe' = @('WINHTTP.dll', 'ADVAPI32.dll', 'OLE32.dll', 'CRYPT32.dll', 'KERNEL32.dll')
}
foreach ($name in $imports.Keys) {
    & $Verifier -Path (Join-Path $Directory $name) -Architecture x64 -Subsystem CUI -AllowedDll $imports[$name]
}
