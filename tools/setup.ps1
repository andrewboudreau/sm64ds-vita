param([ValidateSet('Emulator','Handheld','Both')][string]$Target = 'Both')
$ErrorActionPreference = 'Stop'
$build = Join-Path $PSScriptRoot '../build'
New-Item -ItemType Directory -Force $build | Out-Null

function Save-Asset($url, $path) {
    curl.exe --fail --location --show-error --silent --connect-timeout 10 --output "$path.part" $url
    if ($LASTEXITCODE) { throw "Download failed: $url" }
    Move-Item -Force -LiteralPath "$path.part" -Destination $path
}

if ($Target -in 'Both','Emulator') {
    $zip = Join-Path $build 'windows-latest.zip'
    Save-Asset 'https://github.com/Vita3K/Vita3K/releases/download/continuous/windows-latest.zip' $zip
    Expand-Archive $zip (Join-Path $build 'vita3k') -Force
    Get-ChildItem (Join-Path $build 'vita3k') -Recurse -Filter Vita3K.exe | Select-Object -Expand FullName
}

if ($Target -in 'Both','Handheld') {
    $stage = Join-Path $build 'vita-plugins'
    New-Item -ItemType Directory -Force $stage | Out-Null
    Save-Asset 'https://github.com/xerpi/vita-udcd-uvc/releases/download/1.7/udcd_uvc.skprx' (Join-Path $stage 'udcd_uvc.skprx')
    $release = Invoke-RestMethod 'https://api.github.com/repos/devnoname120/vitacompanion/releases/tags/1.10'
    foreach ($asset in $release.assets) {
        if ($asset.name -in 'vitacompanion.suprx','vitacompanion_kernel.skprx' -or $asset.name -like '*.zip') {
            $dest = Join-Path $stage $asset.name
            Save-Asset $asset.browser_download_url $dest
            if ($asset.name -like '*.zip') { Expand-Archive $dest $stage -Force }
        }
    }
    foreach ($name in 'vitacompanion.suprx','vitacompanion_kernel.skprx','udcd_uvc.skprx') {
        $module = Get-ChildItem $stage -Recurse -File -Filter $name | Select-Object -First 1
        if (!$module) { throw "Missing $name. Inspect the VitaCompanion 1.10 release assets." }
        $module.FullName
    }
}
