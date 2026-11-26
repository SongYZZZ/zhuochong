[CmdletBinding(DefaultParameterSetName = 'Gateway')]
param(
    [Parameter(Mandatory)] [string] $Port,
    [Parameter(Mandatory, ParameterSetName = 'Gateway')] [string] $TokenFile,
    [Parameter(Mandatory, ParameterSetName = 'Direct')] [switch] $Direct,
    [string] $Lab5Config
)
$ErrorActionPreference = 'Stop'
if (!$Lab5Config) { $Lab5Config = Join-Path $PSScriptRoot '../../lab05_iot/applications/lab5_config.h' }
$Lab5Config = (Resolve-Path -LiteralPath $Lab5Config).Path
$lab5 = [IO.File]::ReadAllText($Lab5Config)

function Read-Setting([string] $Name) {
    $m = [regex]::Match($lab5, '(?m)^\s*#\s*define\s+' + $Name + '\s+"((?:[^"\\]|\\.)*)"')
    if (!$m.Success) { throw "Missing $Name in Lab 5 configuration." }
    return [regex]::Unescape($m.Groups[1].Value)
}

$ssid = [Text.Encoding]::UTF8.GetBytes((Read-Setting 'LAB5_WIFI_SSID'))
$password = [Text.Encoding]::UTF8.GetBytes((Read-Setting 'LAB5_WIFI_PASSWORD'))
if ($ssid.Length -lt 1 -or $ssid.Length -gt 32 -or $password.Length -gt 32) {
    throw 'The Lab 5 Wi-Fi credentials exceed the RW007 configuration limits.'
}
if ($Direct) {
    $apiKey = $env:DEEPSEEK_API_KEY
    if (!$apiKey) {
        $masked = Read-Host 'DeepSeek API key' -AsSecureString
        $pointer = [Runtime.InteropServices.Marshal]::SecureStringToBSTR($masked)
        try { $apiKey = [Runtime.InteropServices.Marshal]::PtrToStringBSTR($pointer) }
        finally {
            [Runtime.InteropServices.Marshal]::ZeroFreeBSTR($pointer)
            $masked.Dispose()
        }
    }
    if ($apiKey -cnotmatch '\A[A-Za-z0-9_.-]{8,80}\z') {
        throw 'The API key has an invalid length or character.'
    }
    $keyBytes = [Text.Encoding]::ASCII.GetBytes($apiKey)
    $apiKey = $null
    $frame = [byte[]]::new(155)
    [Text.Encoding]::ASCII.GetBytes('SLD1').CopyTo($frame, 0)
    $frame[4] = $ssid.Length
    $frame[5] = $password.Length
    $frame[6] = $keyBytes.Length
    $ssid.CopyTo($frame, 7)
    $password.CopyTo($frame, 39)
    $keyBytes.CopyTo($frame, 71)
    [Array]::Clear($keyBytes, 0, $keyBytes.Length)
    [uint32] $crc = 4294967295
    [uint32] $polynomial = 3988292384
    for ($i = 0; $i -lt 151; $i++) {
        $crc = $crc -bxor [uint32]$frame[$i]
        for ($bit = 0; $bit -lt 8; $bit++) {
            $carry = $crc -band 1
            $crc = $crc -shr 1
            if ($carry) { $crc = $crc -bxor $polynomial }
        }
    }
    [BitConverter]::GetBytes([uint32]($crc -bxor [uint32]4294967295)).CopyTo($frame, 151)
} else {
    $TokenFile = [IO.Path]::GetFullPath($TokenFile)
    if (Test-Path -LiteralPath $TokenFile) {
        $token = [IO.File]::ReadAllBytes($TokenFile)
        if ($token.Length -ne 16) { throw 'The existing local session token has an invalid length.' }
    } else {
        $token = [byte[]]::new(16)
        $rng = [Security.Cryptography.RandomNumberGenerator]::Create()
        try { $rng.GetBytes($token) }
        finally { $rng.Dispose() }
        [IO.File]::WriteAllBytes($TokenFile, $token)
    }
    $frame = [byte[]]::new(86)
    [Text.Encoding]::ASCII.GetBytes('SLC1').CopyTo($frame, 0)
    $frame[4] = $ssid.Length
    $frame[5] = $password.Length
    $ssid.CopyTo($frame, 6)
    $password.CopyTo($frame, 38)
    $token.CopyTo($frame, 70)
}

$serial = [System.IO.Ports.SerialPort]::new($Port, 115200, 'None', 8, 'One')
$serial.DtrEnable = $true
$serial.WriteTimeout = 1000
try {
    $serial.Open()
    $serial.DiscardInBuffer()
    $serial.Write("`r")
    Start-Sleep -Milliseconds 100
    $command = if ($Direct) { 'petnet direct' } else { 'petnet' }
    $serial.Write("$command`r")
    $clock = [Diagnostics.Stopwatch]::StartNew()
    $raw = ''
    while ($clock.Elapsed.TotalSeconds -lt 4 -and
           $raw -notmatch '\[voice\] (?:config binary ready|config rejected)') {
        $raw += $serial.ReadExisting()
        Start-Sleep -Milliseconds 20
    }
    if ($raw -notmatch '\[voice\] config binary ready') {
        if ($raw -match '\[voice\] config rejected') {
            $raw -split '\r?\n' | Where-Object { $_ -match '\[(direct|voice)\]' }
            throw 'The board declined to start configuration. Check voice status and flash availability.'
        }
        throw 'Voice provisioning command did not respond. Check the selected board and firmware.'
    }
    for ($offset = 0; $offset -lt $frame.Length; $offset += 32) {
        $count = [Math]::Min(32, $frame.Length - $offset)
        $serial.Write($frame, $offset, $count)
        Start-Sleep -Milliseconds 12
    }
    $clock.Restart()
    $raw = ''
    while ($clock.Elapsed.TotalSeconds -lt 30) {
        $raw += $serial.ReadExisting()
        if ($raw -match '\[voice\] config rejected') { throw 'Board rejected the provisioning frame.' }
        if ($Direct) {
            if ($raw -match '\[direct\] DeepSeek ready') {
                'Settings saved. The board is connected directly to DeepSeek.'
                return
            }
            Start-Sleep -Milliseconds 50
            continue
        }
        $ip = [regex]::Match($raw, '\[voice\] ip=(\d+\.\d+\.\d+\.\d+) port=37420')
        if ($ip.Success) {
            "Board IP: $($ip.Groups[1].Value)"
            return
        }
        Start-Sleep -Milliseconds 50
    }
    if ($Direct) {
        $raw -split '\r?\n' | Where-Object { $_ -match '\[(direct|voice)\]' }
        if ($raw -match '\[direct\] configuration saved') {
            throw 'Settings were saved, but DeepSeek has not become ready yet. Check the hotspot and API status.'
        }
        throw 'The board did not confirm saving the direct voice configuration.'
    }
    $diagnostic = [regex]::Matches($raw, '\[voice\] (Wi-Fi connect=-?\d+|config accepted|listen failed)')
    $diagnostic | ForEach-Object Value
    throw 'The board did not obtain an address and open the voice port. Check the Lab 5 hotspot.'
}
finally {
    $serial.Dispose()
    [Array]::Clear($frame, 0, $frame.Length)
}
