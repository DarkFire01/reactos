/*
 * PROJECT:     ReactOS User Mode Driver Framework
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Driver host process entry point
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "hostp.h"

static const WCHAR HostDriverDirectory[] = L"\\Drivers\\UMDF\\";

/* Unhandled exception and dump modes only apply to a custom pool */
static
VOID
HostSelectPool(
    _In_ const HOST_COMMAND_LINE *CommandLine,
    _Out_ PBOOL CustomPool,
    _Out_ PWDF_CUSTOMPOOL_OPTIONS Options)
{
    *CustomPool = FALSE;
    ZeroMemory(Options, sizeof(*Options));

    if (HostIsDevicePoolingEnabled() && _wcsicmp(CommandLine->DeviceGroupId, L"WudfDefaultDevicePool") == 0)
        return;

    HostGetCustomPoolOptions(CommandLine, Options);
    *CustomPool = HostIsDevicePoolingEnabled();
}

static
HRESULT
HostBuildDriverRoot(VOID)
{
    g_DriverRootPathCch = g_SystemPathCch + RTL_NUMBER_OF(HostDriverDirectory);

    g_DriverRootPath = new WCHAR[g_DriverRootPathCch];
    if (g_DriverRootPath == NULL)
    {
        HOST_TRACE("WUDFHost: no memory for the driver root\n");
        return E_OUTOFMEMORY;
    }

    return StringCchPrintfW(g_DriverRootPath, g_DriverRootPathCch, L"%s%s", g_SystemPath, HostDriverDirectory);
}

/*
 * Brings up the platform, the host tables and the four server ports, then
 * runs until the driver manager sends ExitProcess.
 */
static
VOID
HostMain(
    _In_ const HOST_COMMAND_LINE *CommandLine)
{
    HostPortServer *Server = NULL;
    WDF_CUSTOMPOOL_OPTIONS Options;
    BOOL CustomPool;
    BOOLEAN PlatformReady = FALSE;
    BOOLEAN ComReady = FALSE;
    RPC_STATUS RpcStatus;
    NTSTATUS Status;
    HRESULT Result;

    HeapSetInformation(NULL, HeapEnableTerminationOnCorruption, NULL, 0);

    Result = g_Host.Initialize();
    if (FAILED(Result))
        goto Exit;

    RpcStatus = UuidFromStringW((RPC_WSTR)CommandLine->LifetimeId, &g_LifetimeId);
    if (RpcStatus != RPC_S_OK)
    {
        HOST_TRACE("WUDFHost: bad lifetime id %S (%ld)\n", CommandLine->LifetimeId, RpcStatus);
        Result = HRESULT_FROM_WIN32(RpcStatus);
        goto Exit;
    }

    g_SystemPathCch = GetSystemDirectoryW(g_SystemPath, RTL_NUMBER_OF(g_SystemPath));
    if (g_SystemPathCch == 0)
    {
        Result = HRESULT_FROM_WIN32(GetLastError());
        goto Exit;
    }

    Result = HostGetDiagnosticsRoot(g_DiagnosticsRoot, RTL_NUMBER_OF(g_DiagnosticsRoot));
    if (FAILED(Result))
        goto Exit;

    HostSelectPool(CommandLine, &CustomPool, &Options);

    Result = GetAndInitializePlatformObject(WdfComponentHost,
                                            g_DiagnosticsRoot,
                                            TRUE,
                                            CustomPool,
                                            &Options,
                                            L"WudfHost_ext_",
                                            L"WUDFTrace",
                                            &g_LifetimeId,
                                            &g_Platform);
    if (FAILED(Result))
        goto Exit;

    Result = HostLibraryInitialize(g_Platform);
    if (FAILED(Result))
        goto Exit;

    Result = InitializePlatformLibrary(g_Platform);
    if (FAILED(Result))
        goto Exit;

    Result = g_Platform->QueryInterface(IID_IUMDFPlatformModule, (PVOID *)&g_PlatformModule);
    if (FAILED(Result))
        goto Exit;

    Status = WdfGetLpcInterface(&g_LpcFactory);
    if (!NT_SUCCESS(Status))
    {
        HOST_TRACE("WUDFHost: WdfGetLpcInterface failed %#lx\n", Status);
        Result = HRESULT_FROM_NT(Status);
        goto Exit;
    }

    PlatformReady = TRUE;
    HostConfigureObjectTracking(CommandLine->HostGuid);

    Result = HostBuildDriverRoot();
    if (FAILED(Result))
        goto Exit;

    Result = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    if (FAILED(Result))
        goto Exit;

    ComReady = TRUE;

    Result = g_IrpTable.Initialize();
    if (SUCCEEDED(Result))
        Result = g_DeviceStackTable.Initialize();
    if (SUCCEEDED(Result))
        Result = g_ModuleTable.Initialize();
    if (FAILED(Result))
        goto Exit;

    SetPlatformErrorReportingCallbacks((PVOID)HostCheckForIfrInformation,
                                       (PVOID)HostSearchForMatchingIfrInformation);

    Result = HostPortServer::Create(&Server);
    if (FAILED(Result))
        goto Exit;

    Result = Server->Start(CommandLine);

Exit:
    if (SUCCEEDED(Result))
        Server->WaitForExit();
    else
        HOST_TRACE("WUDFHost: startup failed %#lx\n", Result);

    HostFreeDeviceStacks();
    HostVerifyIrpTableEmpty();
    SetPlatformErrorReportingCallbacks(NULL, NULL);

    if (Server != NULL)
        delete Server;

    HostCleanupObjectTracking();

    delete[] g_DriverRootPath;
    g_DriverRootPath = NULL;

    if (PlatformReady)
    {
        ShutdownPlatformLibrary();
        HostLibraryShutdown();
    }

    if (g_PlatformModule != NULL)
    {
        g_PlatformModule->Release();
        g_PlatformModule = NULL;
    }

    if (g_LpcFactory != NULL)
    {
        g_LpcFactory->Release();
        g_LpcFactory = NULL;
    }

    if (g_Platform != NULL)
    {
        g_Platform->Release();
        g_Platform = NULL;
    }

    if (ComReady)
        CoUninitialize();

    g_Host.Shutdown();
}

EXTERN_C
INT
__cdecl
wmain(
    _In_ INT Argc,
    _In_reads_(Argc) PWSTR *Argv)
{
    HostParseCommandLine(&g_CommandLine, Argc, Argv);

    g_ModuleLoadTimeoutSeconds = g_CommandLine.ModuleLoadTimeoutSeconds;
    HostBreakOnStart(g_CommandLine.HostGuid, g_CommandLine.DebugBreakTimeoutSeconds);

    HostMain(&g_CommandLine);
    return 0;
}
