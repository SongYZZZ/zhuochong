param([ValidateRange(1,20)][int] $Samples = 1, [ValidateRange(1,30)][int] $Interval = 3, [string] $Firmware = "")
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$studio = if ($env:RTT_STUDIO_HOME) { $env:RTT_STUDIO_HOME } else { 'D:/RT-ThreadStudio' }
$programmer = Join-Path $studio 'repo/Extract/Debugger_Support_Packages/STMicroelectronics/ST-LINK_Debugger/1.6.0/tools/bin/STM32_Programmer_CLI.exe'
$nm = Join-Path $studio 'repo/Extract/ToolChain_Support_Packages/ARM/GNU_Tools_for_ARM_Embedded_Processors/5.4.1/bin/arm-none-eabi-nm.exe'
$elf = if ($Firmware) { (Resolve-Path -LiteralPath $Firmware).Path } else { Join-Path $root 'rt-thread.elf' }
$symbols = @{}
& $nm -S -n $elf | ForEach-Object {
    if ($_ -match '^([0-9a-f]+) [0-9a-f]+ [bBdD] (snapshot|stats|rt_tick|started|key_interrupts|missed_events|matrix_ok|block_counter|profile_version)$') {
        $symbols[$Matches[2]] = [Convert]::ToUInt32($Matches[1],16)
    }
}
if ($symbols.Count -lt 9) { throw 'Debug symbols not found. Build the matching ELF first.' }
$baseAddress = ($symbols.Values | Measure-Object -Minimum).Minimum -band 0xfffffffc
$maxAddress = ($symbols.Values | Measure-Object -Maximum).Maximum + 512
$size = [int]($maxAddress - $baseAddress)
$tempParent = (Resolve-Path -LiteralPath 'D:/Dev/Temp').Path
$payload = Join-Path $tempParent ('sparklife-ram-' + [Guid]::NewGuid().ToString('N') + '.bin')
function word($symbol, $offset = 0) {
    [BitConverter]::ToUInt32($script:data, [int]($symbols[$symbol] - $baseAddress + $offset))
}
function half($symbol, $offset) {
    [BitConverter]::ToInt16($script:data, [int]($symbols[$symbol] - $baseAddress + $offset))
}
function byte_at($symbol, $offset = 0) {
    $script:data[[int]($symbols[$symbol] - $baseAddress + $offset)]
}
try {
    for ($i = 0; $i -lt $Samples; $i++) {
        $out = & $programmer -c port=SWD mode=HOTPLUG freq=1800 -u ('0x{0:X8}' -f $baseAddress) ('0x{0:X}' -f $size) $payload 2>&1
        if ($LASTEXITCODE -ne 0 -or !(Test-Path -LiteralPath $payload) -or !(($out -join "`n").Contains('Data read successfully'))) {
            $out
            throw 'Could not read live RAM over SWD.'
        }
        $script:data = [IO.File]::ReadAllBytes($payload)
        [pscustomobject]@{
            tick = word rt_tick
            ready = byte_at started
            lcd = ('{0:X}' -f (word stats 52))
            led = byte_at matrix_ok
            ledFrames = word stats 0
            ledCrc = ('{0:X8}' -f (word stats 28))
            ledCenter = word stats 32
            page = byte_at snapshot 176
            mood = byte_at snapshot 178
            dark = byte_at snapshot 180
            sensors = ('{0:X}' -f (byte_at snapshot 202))
            save = byte_at snapshot 203
            seq = word stats 48
            interactions = word snapshot
            food = word snapshot 24
            lux10 = word snapshot 192
            temp10 = half snapshot 196
            humidity10 = half snapshot 198
            proximity = half snapshot 200
            accel = "$(half stats 72),$(half stats 74),$(half stats 76)"
            lean = "$(half stats 78),$(half stats 80)"
            imu = word stats 4
            ap = word stats 8
            aht = word stats 12
            pcm = word stats 16
            dma = word block_counter
            audiopeak = word stats 56
            audiofloor = word stats 60
            claps = word stats 64
            frames = word stats 20
            slowest = word stats 24
            irq = word key_interrupts
            drops = word missed_events
            shakes = word stats 88
            shakeMs = word stats 92
        } | ConvertTo-Json -Compress
        if ($i + 1 -lt $Samples) { Start-Sleep -Seconds $Interval }
    }
} finally {
    if (Test-Path -LiteralPath $payload) { Remove-Item -LiteralPath $payload }
}
