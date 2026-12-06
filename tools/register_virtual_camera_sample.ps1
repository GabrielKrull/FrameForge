#requires -RunAsAdministrator
[CmdletBinding()]
param(
    [ValidateSet('Install', 'Uninstall')]
    [string]$Action = 'Install'
)

$ErrorActionPreference = 'Stop'
$clsid = '{7B89B92E-FE71-42D0-8A41-E137D06EA184}'
$sourceDll = Join-Path $PSScriptRoot '..\build-local\Windows-Camera-reference\Samples\VirtualCamera\x64\Release\VirtualCameraMediaSource.dll'
$sourceLicense = Join-Path $PSScriptRoot '..\build-local\Windows-Camera-reference\LICENSE'
$installDirectory = Join-Path $env:ProgramData 'FrameForge\VirtualCamera'
$installedDll = Join-Path $installDirectory 'VirtualCameraMediaSource.dll'
$installedLicense = Join-Path $installDirectory 'LICENSE.txt'
$classKey = "Registry::HKEY_LOCAL_MACHINE\Software\Classes\CLSID\$clsid"
$inprocKey = Join-Path $classKey 'InprocServer32'

if ($Action -eq 'Install') {
    if (-not (Test-Path -LiteralPath $sourceDll -PathType Leaf)) {
        throw "Sample DLL not found: $sourceDll. Build the official Windows-Camera sample first."
    }
    if (-not (Test-Path -LiteralPath $sourceLicense -PathType Leaf)) {
        throw "Microsoft sample license not found: $sourceLicense"
    }

    if (Test-Path -LiteralPath $classKey) {
        $registeredPath = (Get-Item -LiteralPath $inprocKey).GetValue('')
        if ($registeredPath -ieq $installedDll) {
            Write-Output "Already registered: $installedDll"
            exit 0
        }
        throw "Refusing to replace an existing COM registration for $clsid ($registeredPath)."
    }
    if (Test-Path -LiteralPath $installDirectory) {
        throw "Refusing to overwrite existing directory: $installDirectory"
    }

    New-Item -ItemType Directory -Path $installDirectory | Out-Null
    try {
        Copy-Item -LiteralPath $sourceDll -Destination $installedDll
        Copy-Item -LiteralPath $sourceLicense -Destination $installedLicense
        New-Item -Path $classKey | Out-Null
        Set-Item -Path $classKey -Value 'FrameForge Phase 5 Media Source (Microsoft sample)'
        New-Item -Path $inprocKey | Out-Null
        Set-Item -Path $inprocKey -Value $installedDll
        New-ItemProperty -Path $inprocKey -Name ThreadingModel -Value 'Both' -PropertyType String | Out-Null
        Write-Output "Registered session-test source: $installedDll"
    }
    catch {
        if (Test-Path -LiteralPath $classKey) {
            Remove-Item -LiteralPath $classKey -Recurse -Force
        }
        if (Test-Path -LiteralPath $installedDll) {
            Remove-Item -LiteralPath $installedDll -Force
        }
        if (Test-Path -LiteralPath $installedLicense) {
            Remove-Item -LiteralPath $installedLicense -Force
        }
        if ((Test-Path -LiteralPath $installDirectory) -and
            -not (Get-ChildItem -LiteralPath $installDirectory -Force | Select-Object -First 1)) {
            Remove-Item -LiteralPath $installDirectory
        }
        throw
    }
    exit 0
}

if (-not (Test-Path -LiteralPath $classKey)) {
    Write-Output 'Source is not registered; nothing to remove.'
    exit 0
}
$registeredPath = (Get-Item -LiteralPath $inprocKey).GetValue('')
if ($registeredPath -ine $installedDll) {
    throw "Refusing to remove a registration that points elsewhere: $registeredPath"
}

Remove-Item -LiteralPath $classKey -Recurse -Force
foreach ($file in @($installedDll, $installedLicense)) {
    if (Test-Path -LiteralPath $file) {
        Remove-Item -LiteralPath $file -Force
    }
}
if ((Test-Path -LiteralPath $installDirectory) -and
    -not (Get-ChildItem -LiteralPath $installDirectory -Force | Select-Object -First 1)) {
    Remove-Item -LiteralPath $installDirectory
}
$parentDirectory = Split-Path -Parent $installDirectory
if ((Test-Path -LiteralPath $parentDirectory) -and
    -not (Get-ChildItem -LiteralPath $parentDirectory -Force | Select-Object -First 1)) {
    Remove-Item -LiteralPath $parentDirectory
}
Write-Output 'Removed only the FrameForge sample COM registration and installed files.'
