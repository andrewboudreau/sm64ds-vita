param([string]$VitaAddress = $(if ($env:VITA_IP) { $env:VITA_IP } elseif (Test-Path "$PSScriptRoot/../.vita-ip") { (Get-Content "$PSScriptRoot/../.vita-ip" -TotalCount 1).Trim() } else { throw "Set VITA_IP or write the Vita's IP to .vita-ip" }))
$ErrorActionPreference = 'Stop'
function Send-Command([string]$command) {
    $client = [Net.Sockets.TcpClient]::new()
    try {
        if (!$client.ConnectAsync($VitaAddress, 1338).Wait(5000)) {
            throw "Timed out connecting to VitaCompanion at $VitaAddress."
        }
        $stream = $client.GetStream()
        $stream.ReadTimeout = 5000
        $bytes = [Text.Encoding]::ASCII.GetBytes("$command`n")
        $stream.Write($bytes, 0, $bytes.Length)
        $client.Client.Shutdown([Net.Sockets.SocketShutdown]::Send)
        $reader = [IO.StreamReader]::new($stream)
        $reader.ReadToEnd()
    } finally { $client.Dispose() }
}
Send-Command 'version'
Send-Command 'launch SMDSPR001'
Read-Host 'Press Enter when the Vita shows the blue probe screen' | Out-Null
Send-Command 'press cross; wait 1s; release cross'
