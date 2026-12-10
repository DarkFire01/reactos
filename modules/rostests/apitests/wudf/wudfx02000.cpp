/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Test for loading Wudfx02000.dll through FxFrameworkEntryUm
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "wudftest.h"

/* IID_IWudfHost2, which FxFrameworkEntryUm asks the host for */
static const GUID TestIidWudfHost2 =
    { 0xe52d7af5, 0x7598, 0x4308, { 0x98, 0x5d, 0x06, 0x15, 0x3f, 0xc4, 0x67, 0x30 } };

/* Mirrors WDF_LIBRARY_INFO as the framework hands it to the loader */
typedef struct _TEST_LIBRARY_INFO
{
    ULONG Size;
    NTSTATUS (NTAPI *LibraryCommission)(VOID);
    NTSTATUS (NTAPI *LibraryDecommission)(VOID);
    PVOID LibraryRegisterClient;
    PVOID LibraryUnregisterClient;
    struct
    {
        ULONG Major;
        ULONG Minor;
        ULONG Build;
    } Version;
} TEST_LIBRARY_INFO, *PTEST_LIBRARY_INFO;

typedef struct _TEST_UMDF_VERSION
{
    ULONG Major;
    ULONG Minor;
    ULONG Service;
} TEST_UMDF_VERSION, *PTEST_UMDF_VERSION;

typedef NTSTATUS (NTAPI *PFN_FX_FRAMEWORK_ENTRY_UM)(PWUDF_LOADER_FX_INTERFACE, PVOID);

/* Only QueryInterface and Release are used while the framework registers */
class TestHost : public IUnknown
{
public:
    TestHost() : m_References(1), m_HostQueries(0) {}

    STDMETHODIMP
    QueryInterface(
        _In_ REFIID Iid,
        _Out_ PVOID *Object) override
    {
        if (IsEqualIID(Iid, TestIidWudfHost2) || IsEqualIID(Iid, IID_IUnknown))
        {
            if (IsEqualIID(Iid, TestIidWudfHost2))
                m_HostQueries++;

            AddRef();
            *Object = this;
            return S_OK;
        }

        *Object = NULL;
        return E_NOINTERFACE;
    }

    STDMETHODIMP_(ULONG)
    AddRef(VOID) override
    {
        return InterlockedIncrement(&m_References);
    }

    STDMETHODIMP_(ULONG)
    Release(VOID) override
    {
        return InterlockedDecrement(&m_References);
    }

    LONG m_References;
    ULONG m_HostQueries;
};

static PTEST_LIBRARY_INFO g_RegisteredLibrary;
static PVOID g_RegisterContext;
static ULONG g_RegisterCalls;

static
NTSTATUS
NTAPI
TestRegisterLibrary(
    _In_ PVOID Context,
    _In_ struct _WDF_LIBRARY_INFO *LibraryInfo)
{
    g_RegisterCalls++;
    g_RegisterContext = Context;
    g_RegisteredLibrary = (PTEST_LIBRARY_INFO)LibraryInfo;
    return STATUS_SUCCESS;
}

static
VOID
TestBadLoader(
    _In_ PFN_FX_FRAMEWORK_ENTRY_UM Entry,
    _In_ IUMDFPlatform *Platform,
    _In_ TestHost *Host)
{
    WUDF_LOADER_FX_INTERFACE Loader;

    ok_ntstatus(Entry(NULL, NULL), STATUS_INVALID_PARAMETER);

    ZeroMemory(&Loader, sizeof(Loader));
    Loader.Size = sizeof(Loader) - 1;
    Loader.RegisterLibrary = TestRegisterLibrary;
    Loader.pIWudfHost = (IWudfHost *)Host;
    Loader.pUMDFPlatform = Platform;
    ok_ntstatus(Entry(&Loader, NULL), STATUS_INVALID_PARAMETER);

    Loader.Size = sizeof(Loader);
    Loader.pUMDFPlatform = NULL;
    ok_ntstatus(Entry(&Loader, NULL), STATUS_INVALID_PARAMETER);

    ok_eq_ulong(g_RegisterCalls, 0UL);
}

START_TEST(wudfx02000)
{
    WUDF_TEST_PLATFORM Test;
    WUDF_LOADER_FX_INTERFACE Loader;
    PFN_FX_FRAMEWORK_ENTRY_UM Entry;
    PTEST_UMDF_VERSION Version;
    TestHost Host;
    HMODULE Framework;
    NTSTATUS Status;
    ULONG Marker = 0x5746;

    if (!WudfTestLoadPlatform(&Test, WdfComponentTest, L"wudfx02000_apitest"))
        return;

    Framework = LoadLibraryW(L"wudfx02000.dll");
    if (Framework == NULL)
    {
        skip("wudfx02000.dll not available (%lu)\n", GetLastError());
        WudfTestUnloadPlatform(&Test);
        return;
    }

    Entry = (PFN_FX_FRAMEWORK_ENTRY_UM)GetProcAddress(Framework, "FxFrameworkEntryUm");
    Version = (PTEST_UMDF_VERSION)GetProcAddress(Framework, "Microsoft_WDF_UMDF_Version");
    ok(Entry != NULL, "FxFrameworkEntryUm missing\n");
    ok(Version != NULL, "Microsoft_WDF_UMDF_Version missing\n");

    if (Version != NULL)
    {
        ok_eq_ulong(Version->Major, 2UL);
        ok(Version->Minor >= 15, "Minor version %lu\n", Version->Minor);
    }

    if (Entry == NULL)
        goto Cleanup;

    TestBadLoader(Entry, Test.Platform, &Host);

    ZeroMemory(&Loader, sizeof(Loader));
    Loader.Size = sizeof(Loader);
    Loader.RegisterLibrary = TestRegisterLibrary;
    Loader.pIWudfHost = (IWudfHost *)&Host;
    Loader.pUMDFPlatform = Test.Platform;

    Status = Entry(&Loader, &Marker);
    ok_ntstatus(Status, STATUS_SUCCESS);
    ok_eq_ulong(g_RegisterCalls, 1UL);
    ok_eq_pointer(g_RegisterContext, (PVOID)&Marker);
    ok_eq_ulong(Host.m_HostQueries, 1UL);
    ok_eq_long(Host.m_References, 1L);

    if (g_RegisteredLibrary == NULL)
    {
        skip("RegisterLibrary did not get the library info\n");
        goto Cleanup;
    }

    ok_eq_ulong(g_RegisteredLibrary->Size, (ULONG)sizeof(TEST_LIBRARY_INFO));
    ok_eq_ulong(g_RegisteredLibrary->Version.Major, 2UL);
    if (Version != NULL)
        ok_eq_ulong(g_RegisteredLibrary->Version.Minor, Version->Minor);
    ok(g_RegisteredLibrary->LibraryCommission != NULL, "no commission routine\n");
    ok(g_RegisteredLibrary->LibraryDecommission != NULL, "no decommission routine\n");
    ok(g_RegisteredLibrary->LibraryRegisterClient != NULL, "no register client routine\n");
    ok(g_RegisteredLibrary->LibraryUnregisterClient != NULL, "no unregister client routine\n");

    if (g_RegisteredLibrary->LibraryCommission != NULL)
    {
        Status = g_RegisteredLibrary->LibraryCommission();
        ok_ntstatus(Status, STATUS_SUCCESS);

        if (NT_SUCCESS(Status) && g_RegisteredLibrary->LibraryDecommission != NULL)
            ok_ntstatus(g_RegisteredLibrary->LibraryDecommission(), STATUS_SUCCESS);
    }

Cleanup:
    /* The framework keeps platform pointers in its globals, so it stays loaded */
    WudfTestUnloadPlatform(&Test);
}
