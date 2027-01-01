param(
    [ValidateSet("x64", "x86", "both")]
    [string]$Arch = "both"
)

$ErrorActionPreference = "Stop"
$Root = $PSScriptRoot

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

$CoreSources = @(
    "kernel\coxnu_main.c",
    "kernel\coxnu_macho.c",
    "kernel\coxnu_arm64.c",
    "kernel\coxnu_syscall.c",
    "kernel\coxnu_vfs.c",
    "runtime\dyld_shim.c",
    "runtime\libsystem_shim.c",
    "runtime\objc_shim.c",
    "runtime\corefoundation_shim.c",
    "runtime\foundation_shim.c",
    "runtime\nib_shim.c",
    "runtime\cxx_shim.c",
    "runtime\swift_shim.c",
    "runtime\swift_abi.c",
    "runtime\swiftui_shim.c",
    "runtime\network_security_shim.c",
    "runtime\coregraphics_shim.c",
    "runtime\quartzcore_shim.c",
    "runtime\appkit_shim.c",
    "runtime\appkit_drawing_shim.c",
    "runtime\media_gpu_shim.c",
    "runtime\d3d11_metal_shim.c",
    "runtime\avfoundation_shim.c",
    "runtime\webkit_coredata_shim.c",
    "runtime\cocoa_extended_shim.c",
    "runtime\proapps_media_shim.c",
    "runtime\proapps_swift_cxx_shim.c",
    "host\comac_backend.c",
    "host\comac_cofs.c",
    "host\comac_cowin.c",
    "host\comac_main.c"
) | ForEach-Object { "`"$(Join-Path $Root $_)`"" }

function Build-Arch([string]$TargetArch) {
    $OutDir = Join-Path $Root "build\$TargetArch"
    $ObjDir = Join-Path $OutDir "obj"
    New-Item -ItemType Directory -Force -Path $ObjDir | Out-Null

    if ($TargetArch -eq "x64") {
        $VcVars   = Join-Path $VsBuild "vcvars64.bat"
        $ThunkAsm = Join-Path $Root "runtime\sysv_thunk_x64.asm"
        $ThunkObj = Join-Path $ObjDir "sysv_thunk_x64.obj"
        $AsmCmd   = "ml64 /nologo /c /Fo`"$ThunkObj`" `"$ThunkAsm`""
    } else {
        $VcVars   = Join-Path $VsBuild "vcvarsamd64_x86.bat"
        $ThunkAsm = Join-Path $Root "runtime\sysv_thunk_x86.asm"
        $ThunkObj = Join-Path $ObjDir "sysv_thunk_x86.obj"
        $AsmCmd   = "ml /nologo /c /safeseh /Fo`"$ThunkObj`" `"$ThunkAsm`""
    }

    Write-Host "`n================ Building CoMac ($TargetArch) ================" -ForegroundColor Cyan

    $SrcList = $CoreSources -join " "
    $ExeOut  = Join-Path $OutDir "comac.exe"
    $ClCmd   = "cl /nologo /std:c11 /MT /W3 /O2 /D_CRT_SECURE_NO_WARNINGS /I`"$Root\include`" /Fo`"$ObjDir\\`" /Fe`"$ExeOut`" $SrcList `"$ThunkObj`" user32.lib gdi32.lib"

    cmd /c "`"$VcVars`" >nul && $AsmCmd && $ClCmd"
    if ($LASTEXITCODE -ne 0) { throw "Build failed for $TargetArch" }
    Write-Host "[OK] Built $ExeOut" -ForegroundColor Green

    $MkOut = Join-Path $OutDir "mk_macho.exe"
    $MkCmd = "cl /nologo /std:c11 /MT /W3 /O2 /D_CRT_SECURE_NO_WARNINGS /I`"$Root\include`" /Fo`"$ObjDir\\`" /Fe`"$MkOut`" `"$Root\tools\mk_macho.c`""
    cmd /c "`"$VcVars`" >nul && $MkCmd"
    if ($LASTEXITCODE -ne 0) { throw "mk_macho.exe build failed for $TargetArch" }
    Write-Host "[OK] Built $MkOut" -ForegroundColor Green
}

# Build Ring-0 passage switchers (and comac.sys if WDK is installed)
& (Join-Path $Root "driver\build-driver.ps1") -Arch $Arch

if ($Arch -eq "both" -or $Arch -eq "x64") { Build-Arch "x64" }
if ($Arch -eq "both" -or $Arch -eq "x86") { Build-Arch "x86" }
