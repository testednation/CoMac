param(
    [ValidateSet("x64", "x86", "both")]
    [string]$Arch = "both"
)

$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $PSScriptRoot
$KitsRoot = "C:\Program Files (x86)\Windows Kits\10"

function Find-VsBuildDir {
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    if (Test-Path $vswhere) {
        $inst = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2>$null
        if ($inst) {
            $cand = Join-Path $inst "VC\Auxiliary\Build"
            if (Test-Path $cand) { return $cand }
        }
    }
    $fallbacks = @(
        "C:\Program Files\Microsoft Visual Studio\2022\Enterprise\VC\Auxiliary\Build",
        "C:\Program Files\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build",
        "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build",
        "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build"
    )
    foreach ($f in $fallbacks) {
        if (Test-Path $f) { return $f }
    }
    throw "Visual Studio C++ Build Tools (vcvars*.bat) not found."
}

$VsBuild = Find-VsBuildDir

# Locate WDK km headers
$KmVersion = Get-ChildItem "$KitsRoot\Include" -ErrorAction SilentlyContinue |
    Where-Object { Test-Path (Join-Path $_.FullName "km\ntddk.h") } |
    Sort-Object Name -Descending |
    Select-Object -First 1 -ExpandProperty Name

if (-not $KmVersion) {
    Write-Host "[WARN] Windows Driver Kit (WDK) km\ntddk.h not found under $KitsRoot\Include." -ForegroundColor Yellow
    Write-Host "       Install WDK via: winget install Microsoft.WindowsWDK.10.0.26100" -ForegroundColor Yellow
    Write-Host "       Proceeding to assemble passage_x64.asm / passage_x86.asm to verify MASM syntax." -ForegroundColor Cyan
}

function Build-DriverArch([string]$TargetArch) {
    $OutDir = Join-Path $Root "build\$TargetArch\driver"
    New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

    if ($TargetArch -eq "x64") {
        $VcVars = Join-Path $VsBuild "vcvars64.bat"
        $AsmFile = Join-Path $Root "driver\passage_x64.asm"
        $AsmObj  = Join-Path $OutDir "passage_x64.obj"
        $AsmCmd  = "ml64 /nologo /c /Fo`"$AsmObj`" `"$AsmFile`""
        $KmLib   = "$KitsRoot\Lib\$KmVersion\km\x64"
        $Machine = "X64"
        $ArchDef = "/D_AMD64_"
    } else {
        $VcVars = Join-Path $VsBuild "vcvarsamd64_x86.bat"
        $AsmFile = Join-Path $Root "driver\passage_x86.asm"
        $AsmObj  = Join-Path $OutDir "passage_x86.obj"
        $AsmCmd  = "ml /nologo /c /safeseh /Fo`"$AsmObj`" `"$AsmFile`""
        $KmLib   = "$KitsRoot\Lib\$KmVersion\km\x86"
        $Machine = "X86"
        $ArchDef = "/D_X86_"
    }

    Write-Host "=== Assembling $TargetArch Passage Page Switcher ===" -ForegroundColor Cyan
    cmd /c "`"$VcVars`" >nul && $AsmCmd"
    if ($LASTEXITCODE -ne 0) { throw "MASM failed for $TargetArch" }

    if (-not $KmVersion) {
        Write-Host "[INFO] Skipping comac.sys link for $TargetArch (WDK not installed). Object assembled: $AsmObj" -ForegroundColor Yellow
        return
    }

    $KmInc = "$KitsRoot\Include\$KmVersion\km"
    $SharedInc = "$KitsRoot\Include\$KmVersion\shared"
    $SysOut = Join-Path $OutDir "comac.sys"

    Write-Host "=== Compiling & Linking comac.sys ($TargetArch, WDK $KmVersion) ===" -ForegroundColor Cyan
    $CompileCmd = "cl /nologo /std:c11 /kernel /GS- /W3 /O2 /D_KERNEL_MODE $ArchDef " +
                  "/I`"$Root\include`" /I`"$KmInc`" /I`"$SharedInc`" " +
                  "/Fo`"$OutDir\\`" /c `"$Root\driver\comac_driver.c`" `"$Root\driver\comac_monitor.c`""
    $LinkCmd = "link /nologo /DRIVER /SUBSYSTEM:NATIVE /ENTRY:DriverEntry /MACHINE:$Machine " +
               "/NODEFAULTLIB /OUT:`"$SysOut`" " +
               "`"$OutDir\comac_driver.obj`" `"$OutDir\comac_monitor.obj`" `"$AsmObj`" " +
               "`"$KmLib\ntoskrnl.lib`" `"$KmLib\hal.lib`" `"$KmLib\wdmsec.lib`""

    cmd /c "`"$VcVars`" >nul && $CompileCmd && $LinkCmd"
    if ($LASTEXITCODE -ne 0) { throw "WDK build failed for $TargetArch" }
    Write-Host "[OK] Built $SysOut" -ForegroundColor Green
}

if ($Arch -eq "both" -or $Arch -eq "x64") { Build-DriverArch "x64" }
if ($Arch -eq "both" -or $Arch -eq "x86") { Build-DriverArch "x86" }
