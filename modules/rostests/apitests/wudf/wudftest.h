/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Shared helpers for the user mode driver framework tests
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <stdio.h>

#define WIN32_NO_STATUS
#define _INC_WINDOWS
#define COM_NO_WINDOWS_H

#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <winnls.h>
#include <objbase.h>
#include <winver.h>
#include <sddl.h>
#undef WIN32_NO_STATUS
#include <ntstatus.h>

#define NTOS_MODE_USER
#include <ndk/rtlfuncs.h>
#include <ndk/obfuncs.h>
#include <ndk/lpctypes.h>

#include <strsafe.h>

#include <wdfplatform.h>
#include <wudflpc.h>
#include <wudfloader.h>

typedef HRESULT (NTAPI *PFN_GET_AND_INITIALIZE_PLATFORM)(WdfComponentType,
                                                        PCWSTR,
                                                        BOOL,
                                                        BOOL,
                                                        PWDF_CUSTOMPOOL_OPTIONS,
                                                        PCWSTR,
                                                        PCWSTR,
                                                        const GUID *,
                                                        IUMDFPlatform **);
typedef HRESULT (NTAPI *PFN_INITIALIZE_PLATFORM_LIBRARY)(IUMDFPlatform *);
typedef VOID (NTAPI *PFN_SHUTDOWN_PLATFORM_LIBRARY)(VOID);
typedef NTSTATUS (NTAPI *PFN_WDF_GET_LPC_INTERFACE)(IUMDFLPCInterface **);

/* What a test needs from WUDFPlatform.dll */
typedef struct _WUDF_TEST_PLATFORM
{
    HMODULE Module;
    IUMDFPlatform *Platform;
    PFN_SHUTDOWN_PLATFORM_LIBRARY Shutdown;
    PFN_WDF_GET_LPC_INTERFACE GetLpcInterface;
} WUDF_TEST_PLATFORM, *PWUDF_TEST_PLATFORM;

/* Loads WUDFPlatform.dll and brings up a platform object for the given component */
static inline
BOOLEAN
WudfTestLoadPlatform(
    _Out_ PWUDF_TEST_PLATFORM Test,
    _In_ WdfComponentType Component,
    _In_ PCWSTR Identifier)
{
    PFN_GET_AND_INITIALIZE_PLATFORM GetAndInitialize;
    PFN_INITIALIZE_PLATFORM_LIBRARY InitializeLibrary;
    WCHAR Root[MAX_PATH];
    HRESULT Result;

    ZeroMemory(Test, sizeof(*Test));

    Test->Module = LoadLibraryW(L"wudfplatform.dll");
    if (Test->Module == NULL)
    {
        skip("wudfplatform.dll not available (%lu)\n", GetLastError());
        return FALSE;
    }

    GetAndInitialize = (PFN_GET_AND_INITIALIZE_PLATFORM)GetProcAddress(Test->Module, "GetAndInitializePlatformObject");
    InitializeLibrary = (PFN_INITIALIZE_PLATFORM_LIBRARY)GetProcAddress(Test->Module, "InitializePlatformLibrary");
    Test->Shutdown = (PFN_SHUTDOWN_PLATFORM_LIBRARY)GetProcAddress(Test->Module, "ShutdownPlatformLibrary");
    Test->GetLpcInterface = (PFN_WDF_GET_LPC_INTERFACE)GetProcAddress(Test->Module, "WdfGetLpcInterface");

    ok(GetAndInitialize != NULL, "GetAndInitializePlatformObject missing\n");
    ok(InitializeLibrary != NULL, "InitializePlatformLibrary missing\n");
    ok(Test->Shutdown != NULL, "ShutdownPlatformLibrary missing\n");
    ok(Test->GetLpcInterface != NULL, "WdfGetLpcInterface missing\n");
    if (!GetAndInitialize || !InitializeLibrary || !Test->Shutdown || !Test->GetLpcInterface)
        return FALSE;

    if (GetTempPathW(RTL_NUMBER_OF(Root), Root) == 0)
        StringCbCopyW(Root, sizeof(Root), L"C:\\");

    Result = GetAndInitialize(Component, Root, FALSE, FALSE, NULL, Identifier, NULL, NULL, &Test->Platform);
    ok_hr(Result, S_OK);
    if (FAILED(Result) || Test->Platform == NULL)
        return FALSE;

    Result = InitializeLibrary(Test->Platform);
    ok_hr(Result, S_OK);
    return SUCCEEDED(Result);
}

static inline
VOID
WudfTestUnloadPlatform(
    _Inout_ PWUDF_TEST_PLATFORM Test)
{
    if (Test->Platform != NULL)
    {
        Test->Shutdown();
        Test->Platform->Release();
        Test->Platform = NULL;
    }

    /* The library keeps its globals until the process ends, like the real hosts */
}
