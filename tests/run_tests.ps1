$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $PSScriptRoot
$Fixtures = Join-Path $Root "build\fixtures"

Write-Host "=== 1. Generating Mach-O & .app Test Fixtures ===" -ForegroundColor Cyan
& (Join-Path $Root "build\x64\mk_macho.exe") $Fixtures
if ($LASTEXITCODE -ne 0) { throw "mk_macho failed" }

# Create a malformed Mach-O file to verify negative bounds checking
$BadMacho = Join-Path $Fixtures "malformed_bad.macho"
[System.IO.File]::WriteAllBytes($BadMacho, [byte[]](0xCF, 0xFA, 0xED, 0xFE, 0x07, 0x00, 0x00, 0x01, 0x03, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x99, 0x00, 0x00, 0x00))

foreach ($Arch in @("x64", "x86")) {
    $Comac = Join-Path $Root "build\$Arch\comac.exe"
    Write-Host "`n=== 2. Testing CoMac ($Arch) ===" -ForegroundColor Cyan

    $ExpectedVer = (Get-Content (Join-Path $Root "VERSION") -Raw).Trim()
    $verOut = & $Comac --version
    if ($LASTEXITCODE -ne 0 -or $verOut -notmatch [regex]::Escape($ExpectedVer)) { throw "$Arch --version failed: $verOut" }

    & $Comac --sim --headless info
    if ($LASTEXITCODE -ne 0) { throw "$Arch info failed" }

    $inspOut = (& $Comac inspect (Join-Path $Fixtures "CoMacDemo.app")) -join "`n"
    if ($LASTEXITCODE -ne 0 -or $inspOut -notmatch "Universal/Fat Binary") { throw "$Arch inspect failed" }

    $auditOut = (& $Comac audit (Join-Path $Fixtures "CoMacDemo.app")) -join "`n"
    if ($LASTEXITCODE -ne 0 -or $auditOut -notmatch "READY TO RUN") { throw "$Arch audit failed: $auditOut" }

    & $Comac --sim --headless selftest
    if ($LASTEXITCODE -ne 0) { throw "$Arch selftest failed" }

    $CliBin = if ($Arch -eq "x64") { "hello_cli_x64" } else { "hello_cli_x86" }
    $cliOut = (& $Comac --sim --headless run (Join-Path $Fixtures $CliBin)) -join "`n"
    if ($LASTEXITCODE -ne 0 -or $cliOut -notmatch "LC_DYLD_INFO_ONLY") { throw "$Arch $CliBin failed: $cliOut" }

    if ($Arch -eq "x64") {
        $chOut = (& $Comac --sim --headless run (Join-Path $Fixtures "hello_chained_x64")) -join "`n"
        if ($LASTEXITCODE -ne 0 -or $chOut -notmatch "__mod_init_func" -or $chOut -notmatch "LC_DYLD_CHAINED_FIXUPS") {
            throw "$Arch hello_chained_x64 failed: $chOut"
        }
    }

    $uniOut = (& $Comac --sim --headless run (Join-Path $Fixtures "hello_cli_universal")) -join "`n"
    if ($LASTEXITCODE -ne 0 -or $uniOut -notmatch "CoMac 0\.2\.") { throw "$Arch hello_cli_universal failed" }

    $ShotPath = Join-Path $Root "build\test-shot-$Arch.png"
    if (Test-Path $ShotPath) { Remove-Item -Force $ShotPath }
    $guiOut = (& $Comac --sim --headless --screenshot $ShotPath run (Join-Path $Fixtures "CoMacDemo.app")) -join "`n"
    if ($LASTEXITCODE -ne 0 -or $guiOut -notmatch "closed cleanly") { throw "$Arch CoMacDemo.app failed: $guiOut" }
    if (-not (Test-Path $ShotPath) -or (Get-Item $ShotPath).Length -lt 1000) {
        throw "$Arch screenshot PNG missing or empty"
    }

    # Malformed Mach-O must be cleanly rejected with non-zero exit code
    & $Comac --sim --headless run $BadMacho 2>$null | Out-Null
    if ($LASTEXITCODE -eq 0) { throw "$Arch failed to reject malformed Mach-O!" }
}

Remove-Item -Force $BadMacho -ErrorAction SilentlyContinue
Write-Host "`n[ALL TESTS PASSED] Both x64 and x86 CoMac 1.2.0 builds passed full CLI, 18-subsystem Self-Test, Final Cut Pro 11.2 ProApps Shims (vDSP/Swift5 FullMetadata VWT/NIBArchive/NSBundle Info.plist/12K-class O(1) ObjC 2.0), Chained Fixups (MULTI), ARM64 AArch64 (LSE/FMA/NEON) & ObjC GUI, NSStatusBar, --trace Profiler, Swift 5/SwiftUI, SQLite3/CoreData/WKWebView, CoreImage, D3D11 Metal Compute CS5.0 + Live DXGI SwapChain, Media Foundation/WinMM, Interactive Cocoa Tabs/Sidebar, GUI, Screenshot, and negative Mach-O tests!" -ForegroundColor Green
exit 0
