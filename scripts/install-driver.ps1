param(
    [ValidateSet("x64", "x86")]
    [string]$Arch = "x64",
    [switch]$Uninstall
)

$ErrorActionPreference = "Stop"
$Root = Split-Path -Parent $PSScriptRoot

$Candidates = @(
    (Join-Path $Root "build\$Arch\driver\comac.sys"),
    (Join-Path $Root "driver\$Arch\comac.sys"),
    (Join-Path $Root "driver\comac.sys")
)
$SysPath = $Candidates | Where-Object { Test-Path $_ } | Select-Object -First 1

if ($Uninstall) {
    Write-Host "Stopping and removing CoMacMonitor service..." -ForegroundColor Yellow
    sc.exe stop CoMacMonitor 2>$null | Out-Null
    sc.exe delete CoMacMonitor 2>$null | Out-Null
    Write-Host "[OK] CoMacMonitor service removed." -ForegroundColor Green
    exit 0
}

if (-not $SysPath) {
    throw "Driver binary comac.sys not found for $Arch. Build it first with .\driver\build-driver.ps1 (requires WDK)."
}

Write-Host "=== CoMac Ring-0 Driver Test-Signing & Installation ($Arch) ===" -ForegroundColor Cyan
Write-Host "WARNING: Ring-0 cooperative drivers require Test Signing Mode and Secure Boot/HVCI disabled." -ForegroundColor Yellow

$CerPath = Join-Path $env:TEMP "comac-test.cer"
$Cert = Get-ChildItem Cert:\LocalMachine\My | Where-Object { $_.Subject -eq "CN=CoMac Test Signing" } | Select-Object -First 1
if (-not $Cert) {
    $Cert = New-SelfSignedCertificate -Type CodeSigningCert -Subject "CN=CoMac Test Signing" -CertStoreLocation Cert:\LocalMachine\My
    Export-Certificate -Cert $Cert -FilePath $CerPath | Out-Null
    Import-Certificate -FilePath $CerPath -CertStoreLocation Cert:\LocalMachine\Root | Out-Null
    Import-Certificate -FilePath $CerPath -CertStoreLocation Cert:\LocalMachine\TrustedPublisher | Out-Null
}

$sig = Set-AuthenticodeSignature -FilePath $SysPath -Certificate $Cert
if ($sig.Status -ne "Valid") {
    throw "Failed to sign $SysPath (Status=$($sig.Status))"
}
Write-Host "[OK] Test-signed $SysPath" -ForegroundColor Green

# Idempotent service registration
sc.exe query CoMacMonitor 2>$null | Out-Null
if ($LASTEXITCODE -eq 0) {
    sc.exe stop CoMacMonitor 2>$null | Out-Null
    sc.exe delete CoMacMonitor 2>$null | Out-Null
    Start-Sleep -Milliseconds 500
}

sc.exe create CoMacMonitor type= kernel start= demand binPath= "$SysPath" | Out-Null
if ($LASTEXITCODE -ne 0) { throw "sc.exe create CoMacMonitor failed ($LASTEXITCODE)" }

sc.exe start CoMacMonitor
if ($LASTEXITCODE -ne 0) { throw "sc.exe start CoMacMonitor failed ($LASTEXITCODE)" }
Write-Host "[OK] CoMacMonitor Ring-0 driver started." -ForegroundColor Green
