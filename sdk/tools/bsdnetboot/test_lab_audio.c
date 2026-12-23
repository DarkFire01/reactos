/*
 * PROJECT:     ReactOS BSDNetBoot lab
 * LICENSE:     GPL-2.0-or-later
 * PURPOSE:     Exercise the installer using isolated registry keys and synthetic endpoints
 */

#include "lab_audio.c"
#include <stdio.h>

static AE_STATE Audio;
static UINT Checks, Failures;

static
VOID
NTAPI
Check(
    _In_ BOOL Result,
    _In_z_ PCSTR Case)
{
    ++Checks;
    if (!Result)
    {
        ++Failures;
        printf("Failed %s\n", Case);
    }
}

static
VOID
NTAPI
TestConsent(
    _In_ HKEY Machine,
    _In_ HKEY User)
{
    DWORD Deny = 2;
    WCHAR Value[16];
    DWORD Size = sizeof(Value);

    Check(ConfigureConsent(Machine, User), "missing choice");
    Check(RegGetValueW(User, MIC_DESKTOP, L"Value", RRF_RT_REG_SZ, NULL, Value, &Size) == ERROR_SUCCESS &&
          !lstrcmpW(Value, L"Allow"), "per-user desktop opt-in");
    Check(ConfigureConsent(Machine, User), "existing allow");
    RegSetKeyValueW(User, MIC_DESKTOP, L"Value", REG_SZ, L"Deny", sizeof(L"Deny"));
    Check(!ConfigureConsent(Machine, User), "desktop denial");
    Size = sizeof(Value);
    Check(RegGetValueW(User, MIC_DESKTOP, L"Value", RRF_RT_REG_SZ, NULL, Value, &Size) == ERROR_SUCCESS &&
          !lstrcmpW(Value, L"Deny"), "denial preserved");
    RegSetKeyValueW(User, MIC_DESKTOP, L"Value", REG_DWORD, &Deny, sizeof(Deny));
    Check(!ConfigureConsent(Machine, User), "malformed desktop choice");
    RegDeleteKeyValueW(User, MIC_DESKTOP, L"Value");
    RegSetKeyValueW(User, MIC_ROOT, L"Value", REG_SZ, L"Deny", sizeof(L"Deny"));
    Check(!ConfigureConsent(Machine, User), "user denial");
    RegDeleteKeyValueW(User, MIC_ROOT, L"Value");
    RegSetKeyValueW(Machine, MIC_ROOT, L"Value", REG_SZ, L"Deny", sizeof(L"Deny"));
    Check(!ConfigureConsent(Machine, User), "device denial");
    RegDeleteKeyValueW(Machine, MIC_ROOT, L"Value");
    RegSetKeyValueW(Machine, MIC_DESKTOP, L"Value", REG_SZ, L"Deny", sizeof(L"Deny"));
    Check(!ConfigureConsent(Machine, User), "machine desktop denial");
    RegDeleteKeyValueW(Machine, MIC_DESKTOP, L"Value");
    RegSetKeyValueW(Machine, L"Software\\Policies\\Microsoft\\Windows\\AppPrivacy",
                    L"LetAppsAccessMicrophone", REG_DWORD, &Deny, sizeof(Deny));
    Check(!ConfigureConsent(Machine, User), "group policy");
    Size = sizeof(Value);
    Check(RegGetValueW(User, MIC_DESKTOP, L"Value", RRF_RT_ANY, NULL, Value, &Size) == ERROR_FILE_NOT_FOUND,
          "no opt-in under a denial");
}

static
VOID
NTAPI
TestVoice(
    _In_ HKEY Capture)
{
    static const WCHAR Quad[] = L"{1}.USB\\VID_03F0&PID_0D84&MI_00\\test";
    static const WCHAR Other[] = L"{1}.USB\\VID_03F0&PID_02B5&MI_00\\test";
    ULONG Target;
    SYSTEMTIME Now;

    Audio.Magic = AE_STATE_MAGIC;
    Audio.Version = AE_PROTOCOL_VERSION;
    Audio.EndpointCount = 2;
    Audio.Endpoints[0].Flow = Audio.Endpoints[1].Flow = AE_FLOW_CAPTURE;
    Audio.Endpoints[0].DeviceState = Audio.Endpoints[1].DeviceState = DEVICE_STATE_ACTIVE;
    StringCchCopyW(Audio.Endpoints[0].Id, AE_ID_LENGTH, L"{0.0.1.00000000}.{A}");
    StringCchCopyW(Audio.Endpoints[1].Id, AE_ID_LENGTH, L"{0.0.1.00000000}.{B}");
    RegSetKeyValueW(Capture, L"{A}\\Properties", INSTANCE_PROPERTY, REG_SZ, Other, sizeof(Other));
    RegSetKeyValueW(Capture, L"{B}\\Properties", INSTANCE_PROPERTY, REG_SZ, Other, sizeof(Other));
    Check(FindMicrophone(Capture, &Audio, &Target) == ERROR_RETRY, "other USB devices");
    RegSetKeyValueW(Capture, L"{B}\\Properties", INSTANCE_PROPERTY, REG_SZ, Quad, sizeof(Quad));
    Check(FindMicrophone(Capture, &Audio, &Target) == ERROR_SUCCESS && Target == 1, "unique QuadCast");
    Audio.Endpoints[1].Flow = AE_FLOW_RENDER;
    Check(FindMicrophone(Capture, &Audio, &Target) == ERROR_RETRY, "ignore headphones");
    Audio.Endpoints[1].Flow = AE_FLOW_CAPTURE;
    Audio.Endpoints[1].DeviceState = DEVICE_STATE_UNPLUGGED;
    Check(FindMicrophone(Capture, &Audio, &Target) == ERROR_RETRY, "unplugged");
    Audio.Endpoints[1].DeviceState = DEVICE_STATE_ACTIVE;
    RegSetKeyValueW(Capture, L"{A}\\Properties", INSTANCE_PROPERTY, REG_SZ, Quad, sizeof(Quad));
    Check(FindMicrophone(Capture, &Audio, &Target) == ERROR_DUP_NAME, "ambiguous");
    GetSystemTime(&Now);
    RegSetKeyValueW(Capture, L"{A}", L"Role:2", REG_BINARY, &Now, sizeof(Now));
    Audio.Endpoints[0].DeviceState = DEVICE_STATE_UNPLUGGED;
    Check(FindMicrophone(Capture, &Audio, &Target) == ERROR_ALREADY_ASSIGNED, "saved voice choice");
    FillMemory(Audio.Endpoints[0].Id, sizeof(Audio.Endpoints[0].Id), 'A');
    Check(FindMicrophone(Capture, &Audio, &Target) == ERROR_INVALID_DATA, "unterminated endpoint ID");
    Audio.Endpoints[0].Id[0] = 0;
    Audio.Version++;
    Check(FindMicrophone(Capture, &Audio, &Target) == ERROR_INVALID_DATA, "protocol mismatch");
}

int
wmain(VOID)
{
    WCHAR Path[128];
    HKEY Root, Machine = NULL, User = NULL, Capture = NULL;
    DWORD Disposition;

    StringCchPrintfW(Path, ARRAYSIZE(Path), L"Software\\BsdAudioTest-%lu-%llu",
                     GetCurrentProcessId(), GetTickCount64());
    if (RegCreateKeyExW(HKEY_CURRENT_USER, Path, 0, NULL, 0, KEY_ALL_ACCESS, NULL,
                        &Root, &Disposition) != ERROR_SUCCESS || Disposition != REG_CREATED_NEW_KEY)
        return 1;

    if (RegCreateKeyW(Root, L"Machine", &Machine) == ERROR_SUCCESS &&
        RegCreateKeyW(Root, L"User", &User) == ERROR_SUCCESS &&
        RegCreateKeyW(Root, L"Capture", &Capture) == ERROR_SUCCESS)
    {
        TestConsent(Machine, User);
        TestVoice(Capture);
    }
    else
        ++Failures;

    if (Capture)
        RegCloseKey(Capture);
    if (User)
        RegCloseKey(User);
    if (Machine)
        RegCloseKey(Machine);
    RegCloseKey(Root);
    if (RegDeleteTreeW(HKEY_CURRENT_USER, Path) != ERROR_SUCCESS)
        ++Failures;
    printf("%u checks, %u failures\n", Checks, Failures);
    return Failures != 0;
}
