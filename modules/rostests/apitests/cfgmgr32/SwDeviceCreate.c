/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests for SwDeviceCreate and the calls on its handle
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <winerror.h>
#include <initguid.h>
#include <swdevice.h>

DEFINE_GUID(GUID_TEST_SW_INTERFACE, 0x6b7c3a52, 0x1d4e, 0x4f0b, 0x9a, 0x61, 0x2c, 0x85, 0xe4, 0x17, 0x30, 0xd9);

typedef struct _TEST_CREATE
{
    HANDLE Done;
    HRESULT Result;
    WCHAR InstanceId[MAX_PATH];
} TEST_CREATE, *PTEST_CREATE;

static
VOID
WINAPI
TestCreateCallback(
    _In_ HSWDEVICE hSwDevice,
    _In_ HRESULT CreateResult,
    _In_opt_ PVOID pContext,
    _In_opt_ PCWSTR pszDeviceInstanceId)
{
    PTEST_CREATE Test = pContext;

    Test->Result = CreateResult;
    if (pszDeviceInstanceId)
        lstrcpynW(Test->InstanceId, pszDeviceInstanceId, MAX_PATH);
    SetEvent(Test->Done);
}

static
VOID
TestBadParameters(VOID)
{
    SW_DEVICE_CREATE_INFO Info;
    HSWDEVICE Device = (HSWDEVICE)1;
    HRESULT hr;

    ZeroMemory(&Info, sizeof(Info));
    Info.cbSize = sizeof(Info);
    Info.pszInstanceId = L"RosTest";

    hr = SwDeviceCreate(NULL, L"HTREE\\ROOT\\0", &Info, 0, NULL, TestCreateCallback, NULL, &Device);
    ok_hex(hr, E_INVALIDARG);
    ok(Device == NULL, "Device is %p\n", Device);

    hr = SwDeviceCreate(L"RosTest", NULL, &Info, 0, NULL, TestCreateCallback, NULL, &Device);
    ok_hex(hr, E_INVALIDARG);

    hr = SwDeviceCreate(L"RosTest", L"HTREE\\ROOT\\0", NULL, 0, NULL, TestCreateCallback, NULL, &Device);
    ok_hex(hr, E_INVALIDARG);

    hr = SwDeviceCreate(L"RosTest", L"HTREE\\ROOT\\0", &Info, 0, NULL, NULL, NULL, &Device);
    ok_hex(hr, E_INVALIDARG);

    hr = SwDeviceCreate(L"RosTest", L"HTREE\\ROOT\\0", &Info, 1, NULL, TestCreateCallback, NULL, &Device);
    ok_hex(hr, E_INVALIDARG);

    Info.cbSize = sizeof(Info) - 1;
    hr = SwDeviceCreate(L"RosTest", L"HTREE\\ROOT\\0", &Info, 0, NULL, TestCreateCallback, NULL, &Device);
    ok_hex(hr, E_INVALIDARG);

    Info.cbSize = sizeof(Info);
    Info.pszInstanceId = NULL;
    hr = SwDeviceCreate(L"RosTest", L"HTREE\\ROOT\\0", &Info, 0, NULL, TestCreateCallback, NULL, &Device);
    ok_hex(hr, E_INVALIDARG);
}

static
VOID
TestCreateDevice(VOID)
{
    SW_DEVICE_CREATE_INFO Info;
    SW_DEVICE_LIFETIME Lifetime;
    TEST_CREATE Test;
    HSWDEVICE Device = NULL;
    PWSTR Interface = NULL;
    HRESULT hr;
    DWORD Wait;

    ZeroMemory(&Test, sizeof(Test));
    Test.Done = CreateEventW(NULL, TRUE, FALSE, NULL);
    Test.Result = E_PENDING;

    ZeroMemory(&Info, sizeof(Info));
    Info.cbSize = sizeof(Info);
    Info.pszInstanceId = L"RosTest";
    Info.pszzHardwareIds = L"RosTest\\HwId\0";
    Info.pszDeviceDescription = L"ReactOS software device test";
    Info.CapabilityFlags = SWDeviceCapabilitiesRemovable | SWDeviceCapabilitiesSilentInstall |
                           SWDeviceCapabilitiesNoDisplayInUI;

    hr = SwDeviceCreate(L"RosTest", L"HTREE\\ROOT\\0", &Info, 0, NULL, TestCreateCallback, &Test, &Device);
    if (hr == HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED))
    {
        skip("SwDeviceCreate needs an administrator\n");
        CloseHandle(Test.Done);
        return;
    }
    ok_hex(hr, S_OK);
    if (FAILED(hr))
    {
        CloseHandle(Test.Done);
        return;
    }

    Wait = WaitForSingleObject(Test.Done, 30000);
    ok(Wait == WAIT_OBJECT_0, "Wait returned %lu\n", Wait);
    ok_hex(Test.Result, S_OK);
    ok(!lstrcmpiW(Test.InstanceId, L"SWD\\RosTest\\RosTest"), "Instance id is %S\n", Test.InstanceId);

    hr = SwDeviceGetLifetime(Device, &Lifetime);
    ok_hex(hr, S_OK);
    ok_int(Lifetime, SWDeviceLifetimeHandle);

    hr = SwDeviceSetLifetime(Device, SWDeviceLifetimeMax);
    ok_hex(hr, E_INVALIDARG);

    hr = SwDeviceInterfaceRegister(Device, &GUID_TEST_SW_INTERFACE, NULL, 0, NULL, TRUE, &Interface);
    ok_hex(hr, S_OK);
    if (SUCCEEDED(hr))
    {
        ok(Interface && !wcsncmp(Interface, L"\\\\?\\", 4), "Interface is %S\n", Interface);

        hr = SwDeviceInterfaceSetState(Device, Interface, FALSE);
        ok_hex(hr, S_OK);

        SwMemFree(Interface);
    }

    SwDeviceClose(Device);
    CloseHandle(Test.Done);
}

START_TEST(SwDeviceCreate)
{
    TestBadParameters();
    TestCreateDevice();
}
