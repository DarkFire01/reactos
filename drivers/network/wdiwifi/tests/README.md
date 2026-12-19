# WDI and WiFiCx driver tests

Use an amd64 Visual Studio developer shell in a configured ReactOS Ninja build directory.

```powershell
ninja wdiwifi wificx
powershell -NoProfile -File ..\drivers\network\wdiwifi\tests\run.ps1
powershell -NoProfile -File ..\drivers\network\wdiwifi\tests\run.ps1 -Sanitize
```

The last command needs the Visual Studio AddressSanitizer component. The runner takes the include paths and definitions from the WiFiCx build, compiles the driver sources into a host executable, and runs it. A failed check prints its line number and exits with a nonzero status.

The simulated miniport controls when a send, task, or pause finishes. The tests exercise frame ownership, backpressure, cancellation, receive flags, peer removal, power save replay, station state, radio requests, cached scans, reset, and capability lists. The mocks check single-threaded callback order and pool allocation balance. They do not emulate concurrent kernel execution, firmware, DMA, or actual radio traffic.

## Hardware checks

1. Confirm the physical adapter and the loaded driver versions. Test WDI and WiFiCx clients separately.
2. Check that radio off prevents scanning and that switching it back on refreshes the BSS list.
3. Connect to a test access point. Check association, authorization, and a valid DHCP lease separately. A link-local address alone does not establish DHCP success.
4. Confirm bidirectional traffic over the wireless interface. Disconnect, reconnect, then repeat after sleep and resume.
5. Run a transfer while disabling and enabling the adapter. Verify that pause finishes, sends complete once, and the adapter can reconnect.

