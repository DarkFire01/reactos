# Run in an amd64 MSVC build directory.
$ErrorActionPreference = 'Stop'
$command = ninja.exe -t commands drivers/network/tcpip/ip/CMakeFiles/ip.dir/transport/datagram/datagram.c.obj |
    Select-Object -Last 1
if ($LASTEXITCODE -or !$command) { throw 'Cannot read the IP build flags.' }
$flags = $command -split ' ' | Where-Object { $_ -match '^-[DI]' -and $_ -notmatch '^-D(__RELFILE__|__RUNTIME_CHECKS__|DBG=)' }
& cl.exe /nologo /MT /O2 /X /Gy /Gw /W3 /wd4244 /we4013 /DDBG=0 @flags "$PSScriptRoot\route.c" /Foroute-test.obj /Feroute-test.exe /link legacy_stdio_definitions.lib /opt:ref /incremental:no
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& .\route-test.exe
exit $LASTEXITCODE
