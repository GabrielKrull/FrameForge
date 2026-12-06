# FrameForge Preview Build Script (PowerShell)
#
# Builds only the standalone preview executable (FrameForgePreview.exe).
# The preview target is EXCLUDE_FROM_ALL, so regular builds of the main
# application never relink it while a preview window is open.
#
# Usage:
#   .\build-preview.ps1
#   .\build-preview.ps1 -BuildType Release
#   .\build-preview.ps1 -NoRun -- --type 50
#   .\build-preview.ps1 -- --no-vsync

param(
    [ValidateSet("Debug", "Release")]
    [string]$BuildType = "Debug",
    [string]$BuildDir = "build-local",
    [switch]$NoRun,
    [Parameter(ValueFromRemainingArguments = $true)]
    [string[]]$PreviewArgs
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
Set-Location $root

# Locate Visual Studio Build Tools (same path used by build.ps1)
$vcvars = "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
if (-not (Test-Path $vcvars)) {
    Write-Host "ERROR: vcvars64.bat not found at:" -ForegroundColor Red
    Write-Host "  $vcvars"
    exit 1
}

Write-Host ""
Write-Host "FrameForge Preview Build" -ForegroundColor Cyan
Write-Host "  Type:  $BuildType"
Write-Host "  Build: $BuildDir"
Write-Host ""

# Import the compiler environment without replacing this process' env.
$envScript = "`"$vcvars`" >nul 2>&1 && set PATH && set INCLUDE && set LIB && set LIBPATH"
$envOutput = cmd.exe /c $envScript
foreach ($line in $envOutput) {
    if ($line -match '^PATH=(.*)$')          { $env:PATH = $matches[1] }
    elseif ($line -match '^INCLUDE=(.*)$')   { $env:INCLUDE = $matches[1] }
    elseif ($line -match '^LIB=(.*)$')       { $env:LIB = $matches[1] }
    elseif ($line -match '^LIBPATH=(.*)$')   { $env:LIBPATH = $matches[1] }
}

if (-not (Get-Command cl.exe -ErrorAction SilentlyContinue)) {
    Write-Host "ERROR: cl.exe not found after vcvars64.bat" -ForegroundColor Red
    exit 1
}

# Configure once, or reconfigure if the requested build type changed.
# /Z7 avoids the PDB C1902 issue seen with the default Debug format.
$cacheFile = Join-Path $BuildDir "CMakeCache.txt"
$needsConfigure = -not (Test-Path $cacheFile)
if (-not $needsConfigure) {
    $cachedType = (Select-String -Path $cacheFile -Pattern '^CMAKE_BUILD_TYPE:STRING=(.*)$').Matches.Groups[1].Value
    if ($cachedType -ne $BuildType) {
        $needsConfigure = $true
    }
}

if ($needsConfigure) {
    $configureArgs = @("-G", "Ninja", "-S", ".", "-B", $BuildDir, "-DCMAKE_BUILD_TYPE=$BuildType")
    if ($BuildType -eq "Debug") {
        $configureArgs += "-DCMAKE_CXX_FLAGS_DEBUG=/Z7"
    }
    & cmake @configureArgs
    if ($LASTEXITCODE -ne 0) {
        Write-Host "ERROR: CMake configuration failed" -ForegroundColor Red
        exit 1
    }
}

& cmake --build $BuildDir --target frameforge_preview
if ($LASTEXITCODE -ne 0) {
    Write-Host ""
    Write-Host "Build failed. If a preview window is open, close it and try again." -ForegroundColor Yellow
    exit 1
}

$exe = Join-Path $BuildDir "FrameForgePreview.exe"
Write-Host ""
Write-Host "Preview executable: $exe" -ForegroundColor Green
Write-Host ""

if (-not $NoRun) {
    & $exe @PreviewArgs
}
