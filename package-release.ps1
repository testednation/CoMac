$ErrorActionPreference = "Stop"
$Root = $PSScriptRoot
$Version = (Get-Content (Join-Path $Root "VERSION") -Raw).Trim()
$ReleaseDir = Join-Path $Root "build\release"
New-Item -ItemType Directory -Force -Path $ReleaseDir | Out-Null

# 1. Ensure both x64 and x86 builds + fixtures + tests pass
& (Join-Path $Root "build.ps1") -Arch both
& (Join-Path $Root "tests\run_tests.ps1")

Add-Type -AssemblyName System.IO.Compression.FileSystem

# 2. Build Portable ZIPs (x64 & x86, both include comac.exe & mk_macho.exe)
foreach ($Arch in @("x64", "x86")) {
    $Stage = Join-Path $ReleaseDir "stage-$Arch"
    if (Test-Path $Stage) { Remove-Item -Recurse -Force $Stage }
    New-Item -ItemType Directory -Force -Path $Stage | Out-Null

    Copy-Item (Join-Path $Root "build\$Arch\comac.exe") $Stage
    Copy-Item (Join-Path $Root "build\$Arch\mk_macho.exe") $Stage
    Copy-Item -Recurse (Join-Path $Root "build\fixtures") (Join-Path $Stage "fixtures")
    Copy-Item -Recurse (Join-Path $Root "driver") (Join-Path $Stage "driver")
    Copy-Item -Recurse (Join-Path $Root "scripts") (Join-Path $Stage "scripts")
    Copy-Item (Join-Path $Root "README.md") $Stage
    Copy-Item (Join-Path $Root "VERSION") $Stage

    $ZipPath = Join-Path $ReleaseDir "CoMac-$Version-win-$Arch-portable.zip"
    if (Test-Path $ZipPath) { Remove-Item -Force $ZipPath }
    [System.IO.Compression.ZipFile]::CreateFromDirectory($Stage, $ZipPath, [System.IO.Compression.CompressionLevel]::Optimal, $false)
    Remove-Item -Recurse -Force $Stage
    Write-Host "[OK] Created $ZipPath" -ForegroundColor Green
}

# 3. Compile Inno Setup Unified Installer
$Iscc = @(
    "C:\Program Files\Inno Setup 7\ISCC.exe",
    "C:\Program Files (x86)\Inno Setup 6\ISCC.exe",
    "C:\Program Files\Inno Setup 6\ISCC.exe"
) | Where-Object { Test-Path $_ } | Select-Object -First 1
if (-not $Iscc) { throw "Inno Setup ISCC.exe not found!" }

Write-Host "=== Compiling Inno Setup Installer ($Iscc) ===" -ForegroundColor Cyan
& $Iscc "/DMyAppVersion=$Version" (Join-Path $Root "installer\CoMac.iss")
if ($LASTEXITCODE -ne 0) { throw "ISCC failed" }

# 4. Print & write SHA-256 checksums for all release artifacts
$Artifacts = @(
    (Join-Path $ReleaseDir "CoMac-$Version-Setup.exe"),
    (Join-Path $ReleaseDir "CoMac-$Version-win-x64-portable.zip"),
    (Join-Path $ReleaseDir "CoMac-$Version-win-x86-portable.zip")
)
Write-Host "`n=== Release Artifacts & SHA-256 Checksums ===" -ForegroundColor Cyan
$ShaLines = @()
foreach ($f in $Artifacts) {
    $it = Get-Item $f
    $h = (Get-FileHash $it.FullName -Algorithm SHA256).Hash.ToLower()
    $line = "{0}  {1}" -f $h, $it.Name
    $ShaLines += $line
    Write-Host ("{0} | {1} bytes | {2}" -f $it.Name, $it.Length, $h)
}
$ShaLines | Set-Content (Join-Path $ReleaseDir "SHA256SUMS.txt") -Encoding ascii
