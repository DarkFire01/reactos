# Run from an amd64 MSVC build directory after building wificx and wdiwifi.
param([switch]$Sanitize)

$ErrorActionPreference = 'Stop'
$command = ninja -t commands drivers/network/wificx/CMakeFiles/wificx_lib.dir/api.c.obj |
    Select-Object -Last 1
if ($LASTEXITCODE -or !$command) { throw 'Cannot read WiFiCx build flags.' }
$flags = $command -split ' ' | Where-Object { $_ -match '^-[DI]' -and $_ -notmatch '^-D(__RELFILE__|__RUNTIME_CHECKS__|DBG=)' }
$options = @()
$linkOptions = @()
if ($Sanitize)
{
    $options += '/fsanitize=address', '/Z7'
    $linkOptions += '/DEBUG'
}
& cl.exe @options /nologo /MT /O2 /X /Gy /Gw /W3 /GS- /wd4200 /wd4214 /wd4244 /we4013 /DDBG=0 @flags "$PSScriptRoot\wifi.c" /Fowifi-unit.obj /Fewifi-unit.exe /link @linkOptions /opt:ref /incremental:no
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& .\wifi-unit.exe
exit $LASTEXITCODE
