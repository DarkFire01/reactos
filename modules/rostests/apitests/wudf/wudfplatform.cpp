/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Test for the IUMDFPlatform, IUMDFPlatformModule and IUMDFPlatformSecurity objects
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "wudftest.h"
#include <setupapi.h>

#define TEST_REGISTRY_KEY L"Software\\ReactOS\\WudfPlatformApitest"

static
VOID
TestPrimitives(
    _In_ IUMDFPlatform *Platform)
{
    IUMDFLock *Lock = NULL;
    IUMDFEvent *Event = NULL;
    IUMDFSemaphore *Semaphore = NULL;

    ok(Platform->AllocateLock(&Lock), "AllocateLock failed\n");
    if (Lock != NULL)
    {
        Lock->Lock();
        /* Critical sections are recursive */
        ok(Lock->TryLock(), "TryLock on an owned lock failed\n");
        Lock->Unlock();
        Lock->Unlock();
        Lock->Release();
    }

    ok(Platform->AllocateEvent(NotificationEvent, &Event), "AllocateEvent failed\n");
    if (Event != NULL)
    {
        ok(Event->GetHandle() != NULL, "event has no handle\n");
        ok(!Event->Wait(0), "new event is signaled\n");
        Event->Set();
        ok(Event->Wait(0), "set event is not signaled\n");
        ok(Event->Wait(0), "notification event reset itself\n");
        Event->Clear();
        ok(!Event->Wait(0), "cleared event is signaled\n");
        Event->Release();
    }

    Event = NULL;
    ok(Platform->AllocateEvent(SynchronizationEvent, &Event), "AllocateEvent failed\n");
    if (Event != NULL)
    {
        Event->Set();
        ok(Event->Wait(0), "set event is not signaled\n");
        ok(!Event->Wait(0), "synchronization event stayed signaled\n");
        Event->Release();
    }

    ok(Platform->AllocateSemaphore(&Semaphore), "AllocateSemaphore failed\n");
    if (Semaphore != NULL)
    {
        ok(Semaphore->GetHandle() != NULL, "semaphore has no handle\n");
        ok_eq_ulong(WaitForSingleObject(Semaphore->GetHandle(), 0), (ULONG)WAIT_TIMEOUT);
        Semaphore->Signal();
        Semaphore->Wait();
        ok_eq_ulong(WaitForSingleObject(Semaphore->GetHandle(), 0), (ULONG)WAIT_TIMEOUT);
        Semaphore->Release();
    }
}

static LONG g_TimerHits;

static
VOID
NTAPI
TestTimerCallback(
    _In_opt_ PVOID Context)
{
    ok_eq_pointer(Context, (PVOID)&g_TimerHits);
    InterlockedIncrement(&g_TimerHits);
}

static
VOID
TestTimer(
    _In_ IUMDFPlatform *Platform)
{
    IUMDFTimer *Timer = NULL;
    LARGE_INTEGER DueTime;
    ULONG Waited;

    DueTime = Platform->ConvertSecondsToTimerUnit(2);
    ok_eq_longlong(DueTime.QuadPart, -20000000LL);
    ok_eq_long(Platform->ConvertSecondsToTimerPeriodUnit(3), 3000L);

    ok(Platform->CreateTimer(&Timer), "CreateTimer failed\n");
    if (Timer == NULL)
        return;

    /* The callback is an APC on this thread */
    DueTime.QuadPart = -500000LL;
    ok(Timer->Set(DueTime, 50, TestTimerCallback, &g_TimerHits), "Set failed\n");
    for (Waited = 0; Waited < 5000 && g_TimerHits < 2; Waited += 50)
        SleepEx(50, TRUE);

    ok(g_TimerHits >= 2, "periodic timer fired %ld times\n", g_TimerHits);
    Timer->Cancel();
    Timer->Release();
}

static
VOID
TestMemoryAndStrings(
    _In_ IUMDFPlatform *Platform)
{
    WCHAR SystemPath[MAX_PATH];
    WCHAR Expected[MAX_PATH];
    PWSTR Copy = NULL;
    PUCHAR Memory;
    SIZE_T Cch = 0;
    HRESULT Result;
    ULONG Index;

    Memory = (PUCHAR)Platform->AllocateMemory(PagedPool, 64, 'tsTW');
    ok(Memory != NULL, "AllocateMemory failed\n");
    if (Memory != NULL)
    {
        for (Index = 0; Index < 64; Index++)
        {
            if (Memory[Index] != 0)
                break;
        }
        ok_eq_ulong(Index, 64UL);
        Platform->FreeMemory(Memory);
    }

    Result = Platform->DuplicateString('tsTW', L"umdf", &Copy, &Cch);
    ok_hr(Result, S_OK);
    if (SUCCEEDED(Result))
    {
        ok_eq_wstr(Copy, L"umdf");
        ok_eq_size(Cch, 5);
        Platform->FreeMemory(Copy);
    }

    Copy = NULL;
    Result = Platform->ConcatenateStrings('tsTW', L"wudf", L"host", &Copy, &Cch);
    ok_hr(Result, S_OK);
    if (SUCCEEDED(Result))
    {
        ok_eq_wstr(Copy, L"wudfhost");
        ok_eq_size(Cch, 9);
        Platform->FreeMemory(Copy);
    }

    /* Folded to lower case with the dots resolved */
    GetSystemDirectoryW(SystemPath, RTL_NUMBER_OF(SystemPath));
    StringCbCopyW(Expected, sizeof(Expected), SystemPath);
    CharLowerW(Expected);
    StringCbCatW(SystemPath, sizeof(SystemPath), L"\\..\\System32");

    Copy = NULL;
    Result = Platform->CanonicalizePath(SystemPath, &Copy, &Cch);
    ok_hr(Result, S_OK);
    if (SUCCEEDED(Result))
    {
        ok(_wcsicmp(Copy, Expected) == 0, "got %ls, expected %ls\n", Copy, Expected);
        ok(wcscmp(Copy, Expected) == 0, "path was not folded: %ls\n", Copy);
        ok_eq_size(Cch, wcslen(Copy));
        Platform->FreeMemory(Copy);
    }

    Copy = NULL;
    ok_hr(Platform->CanonicalizePath(L"relative\\path", &Copy, NULL), E_INVALIDARG);
    ok_hr(Platform->CanonicalizePath(L"C:\\bad|name", &Copy, NULL), E_INVALIDARG);
    ok_hr(Platform->CanonicalizePath(L"C:\\trailing.", &Copy, NULL), E_INVALIDARG);
}

static
VOID
TestRegistry(
    _In_ IUMDFPlatform *Platform)
{
    HKEY Key;
    ULONG Value = 0;
    LONG Error;

    Error = RegCreateKeyExW(HKEY_CURRENT_USER, TEST_REGISTRY_KEY, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &Key, NULL);
    ok_eq_long(Error, (LONG)ERROR_SUCCESS);
    if (Error != ERROR_SUCCESS)
        return;

    ok_hr(Platform->WriteRegistryDword(Key, L"Number", 0x1234), S_OK);
    ok_eq_int(Platform->ReadRegistryDword(Key, L"Number", &Value), ValuePresent);
    ok_eq_hex(Value, 0x1234UL);

    Value = 7;
    ok_eq_int(Platform->ReadRegistryDword(Key, L"Missing", &Value), ValueNotPresent);
    ok_eq_ulong(Value, 7UL);

    RegSetValueExW(Key, L"Text", 0, REG_SZ, (const BYTE *)L"x", sizeof(L"x"));
    ok_eq_int(Platform->ReadRegistryDword(Key, L"Text", &Value), ValueInvalid);
    ok_eq_ulong(Value, 7UL);

    RegCloseKey(Key);
    RegDeleteKeyW(HKEY_CURRENT_USER, TEST_REGISTRY_KEY);
}

static
VOID
TestProcessState(
    _In_ IUMDFPlatform *Platform)
{
    WUDF_OBJECT_TRACKING_SETTINGS Settings;
    WUDF_OBJECT_TRACKING_SETTINGS ReadBack;
    IUMDFStackTracker *Tracker;
    IUMDFPlatformIo *Io = NULL;
    IUMDFTraceSession *Session = NULL;
    WUDF_TRACE_SESSION_SETTINGS TraceSettings;
    BOOL User, Kernel;
    HRESULT Result;

    /* A test component has no host lifetime id */
    ok_eq_pointer(Platform->GetLifetimeId(), NULL);
    ok(Platform->GetLogDirectory() != NULL, "no log directory\n");
    ok(Platform->GetTlsIndex() != TLS_OUT_OF_INDEXES, "no TLS slot\n");
    ok(!Platform->IsRunningInSecureMode(), "running in secure mode\n");
    ok(!Platform->IsSecureProcess(), "secure process\n");

    User = Platform->IsUserDebuggerPresent();
    Kernel = Platform->IsKernelDebuggerPresent();
    ok_eq_bool(User, IsDebuggerPresent());
    ok_eq_bool(Platform->IsAnyDebuggerPresent(), (User || Kernel));

    Platform->SetDebugMode(TRUE);
    Platform->SetDebugMode(FALSE);

    Result = Platform->GetPlatformIo(&Io);
    ok_hr(Result, S_OK);
    if (Io != NULL)
    {
        /* Nothing is pending on this thread, so there is nothing to cancel */
        SetLastError(0xdeadbeef);
        ok(!Io->CancelSynchronousIo(L"apitest", GetCurrentThread()), "CancelSynchronousIo succeeded\n");
        ok(GetLastError() != 0xdeadbeef, "last error was not set\n");
        Io->Release();
    }

    Result = Platform->CreateActivityTrace(L"WudfApitestSession", L"WudfApitest", FALSE, &Session);
    ok_hr(Result, S_OK);
    if (Session != NULL)
    {
        ZeroMemory(&TraceSettings, sizeof(TraceSettings));
        Session->GetSettings(&TraceSettings);
        ok(TraceSettings.StartNewTraceSession, "new session does not start a trace\n");
        ok(TraceSettings.PrivateTrace, "new session is not private\n");
        ok(!TraceSettings.TruncateExistingLog, "new session truncates the log\n");
        ok_eq_ulong(TraceSettings.MaximumLogFileMb, 1UL);
        Session->Release();
    }

    Settings.TrackObjects = TRUE;
    Settings.TrackRefCounts = FALSE;
    Settings.MaxRefCountChangesToTrack = 10;
    Settings.MaxStackDepthToTrack = 5;
    ok_hr(Platform->ConfigureObjectTracking(&Settings), S_OK);

    ZeroMemory(&ReadBack, sizeof(ReadBack));
    Platform->GetObjectTrackingSettings(&ReadBack);
    ok_eq_int(ReadBack.TrackObjects, TRUE);
    ok_eq_int(ReadBack.TrackRefCounts, FALSE);
    ok_eq_ulong(ReadBack.MaxRefCountChangesToTrack, 10UL);
    ok_eq_ulong(ReadBack.MaxStackDepthToTrack, 5UL);

    Tracker = Platform->GetStackTracker();
    ok(Tracker != NULL, "no stack tracker\n");
    if (Tracker != NULL)
        Tracker->Release();

    Platform->SetCrashReportHardwareId(L"ROOT\\WUDFAPITEST");
    Platform->RemoveCrashReportHardwareId(L"ROOT\\WUDFAPITEST");
}

static
VOID
TestDevices(
    _In_ IUMDFPlatform *Platform)
{
    IUMDFPlatform2 *Platform2 = NULL;
    DO_DEVINFO_DATA Device;
    FX_EXT_RDP_DATA RdpData;
    PWSTR Value = (PWSTR)InvalidPointer;
    ULONG ValueCch = 1;
    HRESULT Result;

    ZeroMemory(&Device, sizeof(Device));
    Device.cbSize = sizeof(Device);

    ok(Platform->GetDeviceRegistryPropertyString(INVALID_HANDLE_VALUE, &Device, SPDRP_HARDWAREID,
                                                 &Value, &ValueCch) != ERROR_SUCCESS,
       "property read from no device set succeeded\n");
    ok_eq_pointer(Value, NULL);
    ok_eq_ulong(ValueCch, 0UL);

    Result = Platform->QueryInterface(IID_IUMDFPlatform2, (PVOID *)&Platform2);
    ok_hr(Result, S_OK);
    if (Platform2 == NULL)
        return;

    FillMemory(&RdpData, sizeof(RdpData), 0xAA);
    ok(!Platform2->QueryExtRdpData(INVALID_HANDLE_VALUE, &Device, &RdpData), "QueryExtRdpData succeeded\n");
    ok_eq_ulong(RdpData.SessionId, 0UL);

    Platform2->StoreExtRdpData(&RdpData);
    Platform2->SetVerifierErrorCode(0);
    Platform2->SetVerifierBugCheckParameters(0, 0, 0, 0, 0);
    Platform2->Release();
}

static ULONG g_ModuleChanges;

static
VOID
NTAPI
TestModuleChange(
    _In_opt_ PVOID Context,
    _In_ const WUDF_LOADED_MODULE *Module,
    _In_ WDF_MODULE_INFO_CHANGE_TYPE Change)
{
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(Module);
    UNREFERENCED_PARAMETER(Change);

    g_ModuleChanges++;
}

static
VOID
TestModules(
    _In_ IUMDFPlatform *Platform,
    _In_ HMODULE PlatformModule)
{
    IUMDFPlatformModule *Modules = NULL;
    WUDF_LOADED_MODULE_LIST First = NULL;
    WUDF_LOADED_MODULE_LIST Second = NULL;
    WUDF_MODULE_VERSION_DATA Version = NULL;
    const WUDF_LOADED_MODULE *Found;
    WCHAR Path[MAX_PATH];
    VS_FIXEDFILEINFO *Fixed;
    PCWSTR Text;
    PVOID Value = NULL;
    ULONG ValueCb = 0;
    HRESULT Result;

    Result = Platform->QueryInterface(IID_IUMDFPlatformModule, (PVOID *)&Modules);
    ok_hr(Result, S_OK);
    if (Modules == NULL)
        return;

    Result = Modules->CaptureLoadedModuleList(&First);
    ok_hr(Result, S_OK);
    if (SUCCEEDED(Result))
    {
        Found = Modules->FindLoadedModule(First, (PVOID)GetProcAddress(PlatformModule, "WdfGetLpcInterface"));
        ok(Found != NULL, "WUDFPlatform.dll not in the module list\n");
        if (Found != NULL)
        {
            ok_eq_pointer(Found->DllBase, (PVOID)PlatformModule);
            ok(Found->IsWudfComponent, "WUDFPlatform.dll is not a UMDF component\n");
            ok(_wcsicmp(Found->BaseModuleName, L"wudfplatform.dll") == 0, "base name %ls\n", Found->BaseModuleName);
        }

        Found = Modules->FindLoadedModule(First, (PVOID)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtClose"));
        ok(Found != NULL, "ntdll.dll not in the module list\n");
        if (Found != NULL)
            ok(!Found->IsWudfComponent, "ntdll.dll is a UMDF component\n");

        ok_eq_pointer(Modules->FindDriverModule(First, NULL, NULL), NULL);

        Result = Modules->CaptureLoadedModuleList(&Second);
        ok_hr(Result, S_OK);
        if (SUCCEEDED(Result))
        {
            Modules->CompareLoadedModuleLists(First, Second, TestModuleChange, NULL);
            ok_eq_ulong(g_ModuleChanges, 0UL);
            Modules->ReleaseLoadedModuleList(Second);
        }

        Modules->ReleaseLoadedModuleList(First);
    }

    GetSystemDirectoryW(Path, RTL_NUMBER_OF(Path));
    StringCbCatW(Path, sizeof(Path), L"\\kernel32.dll");

    Result = Modules->GetModuleVersionData(Path, &Version);
    ok_hr(Result, S_OK);
    if (SUCCEEDED(Result))
    {
        Fixed = Modules->QueryVersionFixedFileInfo(Version);
        ok(Fixed != NULL, "no fixed file info\n");
        if (Fixed != NULL)
            ok_eq_hex(Fixed->dwSignature, 0xFEEF04BDUL);

        Text = Modules->QueryVersionString(Version, L"FileVersion", L"none");
        ok(Text != NULL && wcscmp(Text, L"none") != 0, "no FileVersion string\n");

        Text = Modules->QueryVersionString(Version, L"NoSuchValue", L"none");
        ok(Text != NULL && wcscmp(Text, L"none") == 0, "missing value gave %ls\n", Text);

        ok_hr(Modules->QueryVersionValue(Version, L"\\", &Value, &ValueCb), S_OK);
        ok_eq_ulong(ValueCb, (ULONG)sizeof(VS_FIXEDFILEINFO));

        Modules->ReleaseModuleVersionData(Version);
    }

    Modules->Release();
}

static
VOID
TestSecurity(
    _In_ IUMDFPlatform *Platform)
{
    IUMDFPlatformSecurity *Security = NULL;
    PSECURITY_DESCRIPTOR Descriptor;
    PSID Sids[2];
    PSID Expected = NULL;
    PWSTR Text = NULL;
    HANDLE Token = NULL;
    PSID HostSid = NULL;
    GUID Guid;
    HRESULT Result;

    Result = Platform->GetPlatformSecurity(&Security);
    ok_hr(Result, S_OK);
    if (Security == NULL)
        return;

    Result = Security->AllocateGUIDString(L"Host", L"-", &Text, &Guid);
    ok_hr(Result, S_OK);
    if (SUCCEEDED(Result))
    {
        ok(wcsncmp(Text, L"Host-", 5) == 0, "GUID string %ls\n", Text);
        ok_eq_size(wcslen(Text), (SIZE_T)(5 + 36));
        Platform->FreeMemory(Text);
    }

    Sids[0] = Security->AllocateWellKnownSid(WinLocalSystemSid);
    ok(Sids[0] != NULL, "no LocalSystem SID\n");
    if (Sids[0] != NULL && ConvertStringSidToSidW(L"S-1-5-18", &Expected))
    {
        ok(EqualSid(Sids[0], Expected), "LocalSystem SID mismatch\n");
        LocalFree(Expected);
    }

    Sids[1] = Security->AllocateServiceSid(L"WudfSvc");
    ok(Sids[1] != NULL, "no service SID\n");
    if (Sids[1] != NULL && ConvertSidToStringSidW(Sids[1], &Text))
    {
        ok(wcsncmp(Text, L"S-1-5-80-", 9) == 0, "service SID %ls\n", Text);
        LocalFree(Text);
    }

    if (Sids[0] != NULL && Sids[1] != NULL)
    {
        Descriptor = Security->AllocateSecurityDescriptor(Sids, 2);
        ok(Descriptor != NULL, "AllocateSecurityDescriptor failed\n");
        if (Descriptor != NULL)
        {
            ok(IsValidSecurityDescriptor(Descriptor), "descriptor is not valid\n");
            Platform->FreeMemory(Descriptor);
        }
    }

    Security->FreeSid(Sids[0]);
    Security->FreeSid(Sids[1]);

    /* No host SID is kept for the current process */
    ok_eq_pointer(Security->AllocateMySid(), NULL);

    /* Without the TCB privilege the raw Win32 error comes back, not an HRESULT */
    Result = Security->CreateHostTokenAndSid(L"WudfApitest", L"NT AUTHORITY", &Token, &HostSid);
    ok(Result == S_OK || Result == (HRESULT)ERROR_PRIVILEGE_NOT_HELD, "CreateHostTokenAndSid returned 0x%lx\n", Result);
    if (Result == S_OK)
    {
        ok(Token != NULL, "no token\n");
        ok(HostSid != NULL, "no SID\n");
    }
    Security->FreeHostTokenAndSid(Token, HostSid);
    Security->FreeHostTokenAndSid(NULL, NULL);

    Security->Release();
}

START_TEST(wudfplatform)
{
    WUDF_TEST_PLATFORM Test;
    IUnknown *Unknown = NULL;

    if (!WudfTestLoadPlatform(&Test, WdfComponentTest, L"wudfplatform_apitest"))
        return;

    ok_hr(Test.Platform->QueryInterface(IID_IUnknown, (PVOID *)&Unknown), S_OK);
    if (Unknown != NULL)
        Unknown->Release();

    TestPrimitives(Test.Platform);
    TestTimer(Test.Platform);
    TestMemoryAndStrings(Test.Platform);
    TestRegistry(Test.Platform);
    TestProcessState(Test.Platform);
    TestDevices(Test.Platform);
    TestModules(Test.Platform, Test.Module);
    TestSecurity(Test.Platform);

    WudfTestUnloadPlatform(&Test);
}
