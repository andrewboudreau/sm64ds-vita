param([string]$VitaAddress = "$(if ($env:VITA_IP) { $env:VITA_IP } elseif (Test-Path "$PSScriptRoot/../.vita-ip") { (Get-Content "$PSScriptRoot/../.vita-ip" -TotalCount 1).Trim() } else { throw "Set VITA_IP or write the Vita's IP to .vita-ip" }):1337", [switch]$PrepareOnly)
$ErrorActionPreference = 'Stop'
$build = Join-Path $PSScriptRoot '../build'
$backup = Join-Path $build 'vita-backups/7ef9c164-c951-4537-9e0d-3a90d473cfc5/ur0-config.txt'
if ((Get-FileHash $backup).Hash -ne 'F13B8837ACFAACA114581C7A83DCF4D84ABF1E56D2D67543141BFD4692F17E9B') {
    throw 'The original handheld backup has changed.'
}
$original = [IO.File]::ReadAllText($backup)
$nl = if ($original.Contains("`r`n")) { "`r`n" } else { "`n" }
$updated = $original.Replace('ur0:tai/kuio.skprx', ("ur0:tai/kuio.skprx","ur0:tai/vitacompanion_kernel.skprx","ur0:tai/udcd_uvc.skprx" -join $nl))
$updated = $updated.Replace('ur0:tai/download_enabler.suprx', ("ur0:tai/download_enabler.suprx","ur0:tai/vitacompanion.suprx" -join $nl))
$candidate = Join-Path $build 'vita-plugins/config.proposed.txt'
[IO.File]::WriteAllText($candidate, $updated, [Text.UTF8Encoding]::new($false))
if ($PrepareOnly) { Write-Output $candidate; return }

function Invoke-Ftp([string[]]$Arguments) {
    & curl.exe --silent --show-error --fail --ftp-method nocwd --connect-timeout 5 --max-time 30 @Arguments
    if ($LASTEXITCODE) { throw "FTP operation failed (curl exit $LASTEXITCODE)." }
}
$root = "ftp://$VitaAddress/ur0:/tai"
$readback = Join-Path $build 'vita-plugins/readback.tmp'
function Get-LiveHash {
    Invoke-Ftp @("$root/config.txt", '-o', $readback)
    (Get-FileHash $readback).Hash
}
function Send-Verified($source, $remoteName) {
    Invoke-Ftp @('-T', $source, "$root/$remoteName")
    Invoke-Ftp @("$root/$remoteName", '-o', $readback)
    if ((Get-FileHash $source).Hash -ne (Get-FileHash $readback).Hash) {
        throw "Read-back mismatch for $remoteName."
    }
}
$live = Get-LiveHash
if ($live -eq (Get-FileHash $candidate).Hash) { Write-Output 'Plugin configuration already installed.'; return }
if ($live -ne (Get-FileHash $backup).Hash) { throw 'Live config changed since backup. Review it before installing.' }
Send-Verified $backup 'config.before-sm64ds.txt'
foreach ($name in 'vitacompanion_kernel.skprx','udcd_uvc.skprx','vitacompanion.suprx') {
    Send-Verified (Join-Path $build "vita-plugins/$name") $name
}
Send-Verified $candidate 'config.sm64ds-new.txt'
if ((Get-LiveHash) -ne $live) { throw 'Live config changed during upload.' }
try {
    Send-Verified $candidate 'config.txt'
} catch {
    $installFailure = $_
    try {
        Send-Verified $backup 'config.txt'
    } catch {
        throw "Config verification and rollback failed. Keep the Vita running. Restore ur0:tai/config.txt from ur0:tai/config.before-sm64ds.txt in VitaShell before rebooting."
    }
    throw "Original config restored and verified after installation failed: $installFailure"
}
Write-Output 'Installed and verified. Close VitaShell FTP and reboot the Vita.'
