/*
 * PROJECT:     ReactOS Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Proxy/stub DLL for the Windows Runtime activation path
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include <windef.h>
#include <winbase.h>
#include <objbase.h>

/* The factory CLSID Windows registers for these interfaces; proxy.dlldata.c refers to it through PROXY_CLSID */
CLSID CLSID_OneCoreUAPCommonProxyStub =
    { 0x95e15d0a, 0x66e6, 0x93d9, { 0xc5, 0x3c, 0x76, 0xe6, 0x21, 0x9d, 0x33, 0x41 } };

BOOL
WINAPI
DllMain(
    _In_ HINSTANCE Instance,
    _In_ DWORD Reason,
    _In_opt_ PVOID Reserved)
{
    UNREFERENCED_PARAMETER(Instance);
    UNREFERENCED_PARAMETER(Reason);
    UNREFERENCED_PARAMETER(Reserved);

    return TRUE;
}
