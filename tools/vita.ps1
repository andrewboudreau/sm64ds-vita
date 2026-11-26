<#
Drive the handheld from the PC: build, deploy, launch, input, screenshots.

  .\tools\vita.ps1 status                  # VitaCompanion version + wake screen
  .\tools\vita.ps1 build                   # docker compose build of all VPKs
  .\tools\vita.ps1 deploy opening          # push build/vita/tests/opening.self as eboot.bin, relaunch
  .\tools\vita.ps1 launch opening          # or a title ID such as SMDSOP001
  .\tools\vita.ps1 quit                    # quit all apps
  .\tools\vita.ps1 press cross 300ms       # tap a button (hold time optional)
  .\tools\vita.ps1 hold right 2s           # same, longer default
  .\tools\vita.ps1 cmd 'press up; wait 1s; release up'   # raw VitaCompanion script
  .\tools\vita.ps1 shot [path]             # USB capture -> build/vita-current.png
  .\tools\vita.ps1 ls ux0:/app/SMDSOP001/  # FTP listing
  .\tools\vita.ps1 touch 128,96 [frames]   # stylus on the DS bottom screen for N frames (sm64ds polls a file over FTP)
  .\tools\vita.ps1 put <local> <remote>    # FTP upload, e.g. ux0:/data/sm64ds/x.bin
  .\tools\vita.ps1 get <remote> <local>    # FTP download
  .\tools\vita.ps1 loop opening            # build + deploy + launch + shot
  .\tools\vita.ps1 log [path]              # FTP ux0:data/sm64ds/sm64ds.log -> build/sm64ds.log, show the tail
  .\tools\vita.ps1 crash [all]             # newest sm64ds crash dump: dismiss the dialog, parse, symbolize (all: every thread)
  .\tools\vita.ps1 package [rom.nds]       # private VPK with your own ROM inside -> build/private/sm64ds-private.vpk
                                           # (no path: the ROM already on the Vita at ux0:data/sm64ds/rom.nds)

Buttons accepted by VitaCompanion `press`: cross circle square triangle up down
left right l r start select ps (one name per press; touch/analog syntax unknown).
Deploying an eboot only works for an app already installed from its VPK once.
#>
param(
    [Parameter(Position = 0)][string]$Action = 'status',
    [Parameter(Position = 1)][string]$Arg1,
    [Parameter(Position = 2)][string]$Arg2,
    [string]$Address = $(if ($env:VITA_IP) { $env:VITA_IP } elseif (Test-Path "$PSScriptRoot/../.vita-ip") { (Get-Content "$PSScriptRoot/../.vita-ip" -TotalCount 1).Trim() } else { '' })
)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$build = Join-Path $root 'build'
if (!$Address -and $Action -notin @('build', 'help')) { throw 'Set VITA_IP, or write the Vita''s IP address to .vita-ip in the repository root.' }

# Short app names -> title ID and the .self the build produces for it.
$apps = @{
    probe   = @{ Id = 'SMDSPR001'; Self = 'vita/tests/probe.self'; Test = $true }
    opening = @{ Id = 'SMDSOP001'; Self = 'vita/tests/opening.self'; Test = $true }
    sm64ds  = @{ Id = 'SMDS00001'; Self = 'vita/sm64ds.self' }
}
function Resolve-App([string]$name) {
    if ($apps.ContainsKey($name)) { return $apps[$name] }
    foreach ($a in $apps.Values) { if ($a.Id -eq $name) { return $a } }
    return @{ Id = $name; Self = $null }
}

function Send-Vita([string]$script) {
    $client = [Net.Sockets.TcpClient]::new()
    try {
        if (!$client.ConnectAsync($Address, 1338).Wait(4000)) {
            throw "VitaCompanion not reachable at ${Address}:1338 (Vita asleep, off Wi-Fi, or plugin not loaded)."
        }
        $stream = $client.GetStream()
        $bytes = [Text.Encoding]::ASCII.GetBytes("$script`n")
        $stream.Write($bytes, 0, $bytes.Length)
        $client.Client.Shutdown([Net.Sockets.SocketShutdown]::Send)
        $stream.ReadTimeout = 30000
        [IO.StreamReader]::new($stream).ReadToEnd().Trim()
    } finally { $client.Dispose() }
}

function Invoke-Ftp([string[]]$curlArgs) {
    & curl.exe --silent --show-error --fail --ftp-method nocwd --connect-timeout 5 --max-time 120 @curlArgs
    if ($LASTEXITCODE) { throw "FTP failed (curl exit $LASTEXITCODE): $($curlArgs -join ' ')" }
}
function Ftp-Url([string]$remote) { "ftp://${Address}:1337/" + $remote.TrimStart('/') }

function Save-Shot([string]$out) {
    if (!$out) { $out = Join-Path $build 'vita-current.png' }
    # Skip the first frames: the dshow device hands back a stale/black frame on open.
    & ffmpeg -nostdin -loglevel error -f dshow -i video=PSVita -vf 'select=eq(n\,15)' `
        -frames:v 1 -update 1 -y $out
    if ($LASTEXITCODE) { throw 'USB capture failed (is OBS holding the PSVita device, or the cable unplugged?).' }
    Write-Output $out
}

switch ($Action) {
    'status' { Send-Vita 'version'; Send-Vita 'screen on'; Send-Vita 'nosleep on' }
    'cmd'    { Send-Vita $Arg1 }
    'launch' { Send-Vita 'screen on' | Out-Null; Send-Vita "launch $((Resolve-App $Arg1).Id)" }
    'quit'   { Send-Vita $(if ($Arg1) { "quit $((Resolve-App $Arg1).Id)" } else { 'quit all' }) }
    { $_ -in 'press', 'hold' } {
        $ms = if ($Arg2) { $Arg2 } elseif ($Action -eq 'hold') { '1s' } else { '150ms' }
        Send-Vita "press $Arg1; wait $ms; release $Arg1"
    }
    'shot'   { Save-Shot $Arg1 }
    'ls'     { Invoke-Ftp @((Ftp-Url $Arg1)) }
    'put'    { Invoke-Ftp @('-T', $Arg1, (Ftp-Url $Arg2)) }
    'touch'  {
        # Stylus on the DS bottom screen at (X, Y) dots for N frames (default 6): sm64ds polls
        # ux0:data/sm64ds/touch.cmd every 15 frames (platform/vita/main.c remote_touch).
        $parts = $Arg1 -split '[ ,]+'
        $frames = if ($Arg2) { $Arg2 } else { '6' }
        $tmp = Join-Path $build 'touch.cmd'
        [IO.File]::WriteAllText($tmp, "$($parts[0]) $($parts[1]) $frames`n")  # the newline marks it complete
        Invoke-Ftp @('-T', $tmp, (Ftp-Url 'ux0:/data/sm64ds/touch.cmd'))
    }
    'warp'   {
        # Debug level change in a running stage: `warp '6 0 1'` = sublevel 6 (Bob-omb Battlefield), entrance 0, star 1.
        # sm64ds polls ux0:data/sm64ds/warp.cmd every 15 frames and calls the game's LoadLevel (main.c remote_warp).
        # Also `warp pos` (log the player's position) and `warp 'tp 189 0 300 -600'` (move the player to the first
        # actor with ID 189, King Bob-omb, offset in game units); a fifth number picks the Nth such actor (0 = first).
        $tmp = Join-Path $build 'warp.cmd'
        [IO.File]::WriteAllText($tmp, "$(($Arg1 -split '[ ,]+') -join ' ')`n")
        Invoke-Ftp @('-T', $tmp, (Ftp-Url 'ux0:/data/sm64ds/warp.cmd'))
    }
    'get'    { Invoke-Ftp @((Ftp-Url $Arg1), '-o', $Arg2) }
    'log'    { $out = if ($Arg1) { $Arg1 } else { Join-Path $build 'sm64ds.log' }; Invoke-Ftp @((Ftp-Url 'ux0:/data/sm64ds/sm64ds.log'), '-o', $out); Get-Content $out -Tail 60 }
    'crash'  {
        # The newest eboot.bin core dump in ux0:data, parsed with tools/vita_core.py and symbolized
        # against build/vita/sm64ds in the SDK container.
        Send-Vita 'press cross; wait 150ms; release cross' | Out-Null
        $name = (Invoke-Ftp @((Ftp-Url 'ux0:/data/'), '--list-only') | Where-Object { $_ -match '^psp2core-\d+-0x[0-9a-f]+-eboot\.bin\.psp2dmp$' } |
                 Sort-Object { [long]($_ -split '-')[1] } | Select-Object -Last 1)
        if (!$name) { throw 'No eboot.bin core dump in ux0:data.' }
        $cores = Join-Path $build 'cores'
        New-Item -ItemType Directory -Force $cores | Out-Null
        Invoke-Ftp @((Ftp-Url "ux0:/data/$name"), '-o', (Join-Path $cores $name))
        Write-Output $name
        Push-Location $root
        try {
            # `crash all`: every thread's registers and stack (the dump of a hung game).
            # build/cores/last.txt is written here from the container's output: a file the container writes can read
            # back stale on the Windows side for a while.
            $all = if ($Arg1 -eq 'all') { '--all' } else { '' }
            $lines = docker compose run --rm sdk sh -c "python3 tools/vita_core.py build/cores/$name --elf build/vita/sm64ds $all" 2>&1 |
                Where-Object { $_ -notmatch '^ ?Container ' }
            $lines | Set-Content (Join-Path $cores 'last.txt')
            $lines | Where-Object { $_ -notmatch '^module' } | ForEach-Object { $_.Substring(0, [Math]::Min(220, $_.Length)) }
        } finally { Pop-Location }
    }
    'build'  {
        Push-Location $root
        # CMAKE_ARGS passes through, e.g. -DSM64DS_BUILD_TESTS=ON for the probe/opening tests.
        try { docker compose run --rm -e "CMAKE_ARGS=$env:CMAKE_ARGS" sdk; if ($LASTEXITCODE) { throw "build failed ($LASTEXITCODE)" } }
        finally { Pop-Location }
    }
    'package' {
        # A private VPK: the built sm64ds.vpk plus the owner's ROM as app0:rom.nds, which the app reads before
        # ux0:data/sm64ds/rom.nds. It stays under build/ (gitignored): never commit, upload or share it.
        $vpk = Join-Path $build 'vita/sm64ds.vpk'
        if (!(Test-Path $vpk)) { throw "No $vpk yet: run .\tools\vita.ps1 build first." }
        $out = Join-Path $build 'private'
        New-Item -ItemType Directory -Force $out | Out-Null
        $rom = $Arg1
        if (!$rom) {
            $rom = Join-Path $out 'rom.nds'
            if (!(Test-Path $rom)) { Invoke-Ftp @((Ftp-Url 'ux0:/data/sm64ds/rom.nds'), '-o', $rom) | Out-Null }
        }
        $bytes = [IO.File]::ReadAllBytes((Resolve-Path $rom))
        if ($bytes.Length -lt 0x200 -or [Text.Encoding]::ASCII.GetString($bytes, 0x0c, 4) -ne 'ASMP') {
            throw "$rom is not Super Mario 64 DS (Europe, game code ASMP)."
        }
        $dest = Join-Path $out 'sm64ds-private.vpk'
        Copy-Item $vpk $dest -Force
        Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
        $zip = [IO.Compression.ZipFile]::Open($dest, [IO.Compression.ZipArchiveMode]::Update)
        try {
            $old = $zip.GetEntry('rom.nds'); if ($old) { $old.Delete() }
            [IO.Compression.ZipFileExtensions]::CreateEntryFromFile($zip, (Resolve-Path $rom), 'rom.nds',
                [IO.Compression.CompressionLevel]::Optimal) | Out-Null
        } finally { $zip.Dispose() }
        "Private VPK: $dest ($([math]::Round((Get-Item $dest).Length / 1MB, 1)) MB). Install it with VitaShell; keep it to yourself."
    }
    { $_ -in 'deploy', 'loop' } {
        $app = Resolve-App $Arg1
        if (!$app.Self) { throw "Unknown app '$Arg1'. Known: $($apps.Keys -join ', ')" }
        if ($Action -eq 'loop') {
            if ($app.Test) { $env:CMAKE_ARGS = '-DSM64DS_BUILD_TESTS=ON' }
            & $PSCommandPath build -Address $Address
        }
        $self = Join-Path $build $app.Self
        Send-Vita "quit $($app.Id)" | Out-Null
        Invoke-Ftp @('-T', $self, (Ftp-Url "ux0:/app/$($app.Id)/eboot.bin"))
        $tmp = Join-Path $build 'eboot.readback'
        Invoke-Ftp @((Ftp-Url "ux0:/app/$($app.Id)/eboot.bin"), '-o', $tmp)
        if ((Get-FileHash $self).Hash -ne (Get-FileHash $tmp).Hash) { throw 'eboot read-back mismatch' }
        Remove-Item $tmp
        Write-Output "Deployed $($app.Self) -> ux0:/app/$($app.Id)/eboot.bin (verified)"
        Send-Vita 'screen on' | Out-Null
        Send-Vita "launch $($app.Id)"
        if ($Action -eq 'loop') { Start-Sleep -Seconds 2; Save-Shot }
    }
    default { throw "Unknown action '$Action'. See the header of $PSCommandPath." }
}
