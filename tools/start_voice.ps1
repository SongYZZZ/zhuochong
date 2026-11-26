param(
    [string] $Port,
    [switch] $ShowText
)
$ErrorActionPreference = 'Stop'
if (!$Port) {
    $ports = @(Get-PnpDevice -PresentOnly -Class Ports |
        Where-Object InstanceId -match 'VID_0483&PID_374B&MI_02' |
        ForEach-Object { [regex]::Match($_.FriendlyName, 'COM\d+').Value })
    if ($ports.Count -ne 1 -or !$ports[0]) {
        throw 'Specify the ST-LINK virtual serial port, for example -Port COM28.'
    }
    $Port = $ports[0]
}
$scratch = if (Test-Path -LiteralPath 'D:/Dev/Temp') { 'D:/Dev/Temp' } else { [IO.Path]::GetTempPath() }
$token = Join-Path $scratch ('sparklife-voice-' + [guid]::NewGuid().ToString('N') + '.token')
try {
    $board = & (Join-Path $PSScriptRoot 'voice_provision.ps1') -Port $Port -TokenFile $token
    $board
    $ip = [regex]::Match(($board -join "`n"), 'Board IP: (\d+\.\d+\.\d+\.\d+)')
    if (!$ip.Success) { throw 'The board address could not be read.' }
    $gatewayArguments = @('-X', 'utf8', (Join-Path $PSScriptRoot 'voice_gateway.py'),
                          $ip.Groups[1].Value, '--token-file', $token)
    if ($ShowText) { $gatewayArguments += '--show-text' }
    & python @gatewayArguments
    if ($LASTEXITCODE) { exit $LASTEXITCODE }
}
finally {
    if (Test-Path -LiteralPath $token) { Remove-Item -LiteralPath $token }
}
