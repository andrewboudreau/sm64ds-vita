param([string]$VitaAddress = "$(if ($env:VITA_IP) { $env:VITA_IP } elseif (Test-Path "$PSScriptRoot/../.vita-ip") { (Get-Content "$PSScriptRoot/../.vita-ip" -TotalCount 1).Trim() } else { throw "Set VITA_IP or write the Vita's IP to .vita-ip" }):1337")
$ErrorActionPreference = 'Stop'
$directory = Join-Path $PSScriptRoot ("../build/vita-backups/" + [guid]::NewGuid())
New-Item -ItemType Directory -Path $directory -Force | Out-Null
$found = $false
foreach ($drive in 'ux0', 'ur0') {
    $path = Join-Path $directory "$drive-config.txt"
    $url = "ftp://$VitaAddress/${drive}:/tai/config.txt"
    curl.exe --ftp-method nocwd --silent --show-error --fail --connect-timeout 4 --max-time 15 $url -o "$path.part"
    if ($LASTEXITCODE -eq 78) { continue }
    if ($LASTEXITCODE) { throw "Unable to read $url (curl exit $LASTEXITCODE)." }
    Move-Item -LiteralPath "$path.part" -Destination $path
    Write-Host "Saved ${drive}:/tai/config.txt to $path"
    Get-Content -LiteralPath $path
    $found = $true
}
if (!$found) { throw 'Neither tai/config.txt was readable through VitaShell FTP.' }
