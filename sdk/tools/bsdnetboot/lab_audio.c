/*
 * PROJECT:     ReactOS BSDNetBoot lab
 * LICENSE:     GPL-2.0-or-later
 * PURPOSE:     Apply the RTX lab's microphone choices at first sign-in
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmdeviceapi.h>
#include <strsafe.h>
#include "../../include/reactos/audioengine.h"

#define MIC_ROOT L"Software\\Microsoft\\Windows\\CurrentVersion\\CapabilityAccessManager\\ConsentStore\\microphone"
#define MIC_DESKTOP MIC_ROOT L"\\NonPackaged"
#define CAPTURE_ROOT L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\MMDevices\\Audio\\Capture"
#define INSTANCE_PROPERTY L"{b3f8fa53-0004-438e-9003-51a46e139bfc},2"

static
BOOL
NTAPI
LabAccount(VOID)
{
    WCHAR Computer[MAX_COMPUTERNAME_LENGTH + 1], Name[256];
    DWORD Length = ARRAYSIZE(Computer);
    HANDLE Token;
    union
    {
        TOKEN_USER User;
        BYTE Buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    } Info;
    PSID Sid;
    UCHAR Count;
    BOOL Success;

    if (!GetComputerNameW(Computer, &Length) || lstrcmpiW(Computer, L"ROS-LAB"))
        return FALSE;

    Length = ARRAYSIZE(Name);
    if (!GetUserNameW(Name, &Length) || lstrcmpiW(Name, L"Administrator") ||
        !OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
        return FALSE;

    Success = GetTokenInformation(Token, TokenUser, &Info, sizeof(Info), &Length);
    CloseHandle(Token);
    if (!Success || !IsValidSid(Info.User.User.Sid))
        return FALSE;

    Sid = Info.User.User.Sid;
    Count = *GetSidSubAuthorityCount(Sid);
    return Count && *GetSidSubAuthority(Sid, Count - 1) == DOMAIN_USER_RID_ADMIN;
}

static
BOOL
NTAPI
Missing(
    _In_ LSTATUS Status)
{
    return Status == ERROR_FILE_NOT_FOUND || Status == ERROR_PATH_NOT_FOUND;
}

static
BOOL
NTAPI
PermitsCapture(
    _In_ HKEY Root,
    _In_z_ PCWSTR Path)
{
    WCHAR Choice[16];
    DWORD Size = sizeof(Choice);
    LSTATUS Status;

    Status = RegGetValueW(Root, Path, L"Value", RRF_RT_REG_SZ, NULL, Choice, &Size);
    return Missing(Status) ||
           (Status == ERROR_SUCCESS && Size == sizeof(L"Allow") && !lstrcmpiW(Choice, L"Allow"));
}

static
BOOL
NTAPI
ConfigureConsent(
    _In_ HKEY Machine,
    _In_ HKEY User)
{
    HKEY Key;
    DWORD Policy, Size = sizeof(Policy);
    LSTATUS Status;

    Status = RegGetValueW(Machine, L"Software\\Policies\\Microsoft\\Windows\\AppPrivacy",
                          L"LetAppsAccessMicrophone", RRF_RT_REG_DWORD, NULL, &Policy, &Size);
    if (!Missing(Status) || !PermitsCapture(Machine, MIC_ROOT) ||
        !PermitsCapture(Machine, MIC_DESKTOP) || !PermitsCapture(User, MIC_ROOT))
        return FALSE;

    Status = RegCreateKeyExW(User, MIC_DESKTOP, 0, NULL, 0, KEY_QUERY_VALUE | KEY_SET_VALUE,
                             NULL, &Key, NULL);
    if (Status != ERROR_SUCCESS)
        return FALSE;

    Status = RegQueryValueExW(Key, L"Value", NULL, NULL, NULL, NULL);
    if (Status == ERROR_FILE_NOT_FOUND)
    {
        Status = RegSetValueExW(Key, L"Value", 0, REG_SZ, (const BYTE *)L"Allow", sizeof(L"Allow"));
    }
    RegCloseKey(Key);
    return Status == ERROR_SUCCESS && PermitsCapture(User, MIC_DESKTOP);
}

static
DWORD
NTAPI
FindMicrophone(
    _In_ HKEY Capture,
    _In_ const AE_STATE *State,
    _Out_ PULONG Target)
{
    static const WCHAR Hardware[] = L"{1}.USB\\VID_03F0&PID_0D84&MI_00\\";
    WCHAR Instance[512];
    ULONG Index;
    DWORD Size;
    HKEY Key;
    PCWSTR Guid;
    LSTATUS Status;

    *Target = AE_NO_ENDPOINT;
    if (State->Magic != AE_STATE_MAGIC || State->Version != AE_PROTOCOL_VERSION ||
        State->EndpointCount > AE_MAX_ENDPOINTS)
        return ERROR_INVALID_DATA;

    for (Index = 0; Index < State->EndpointCount; Index++)
    {
        const AE_ENDPOINT_STATE *Endpoint = &State->Endpoints[Index];

        if (Endpoint->Flow != AE_FLOW_CAPTURE)
            continue;
        if (FAILED(StringCchLengthW(Endpoint->Id, ARRAYSIZE(Endpoint->Id), NULL)))
            return ERROR_INVALID_DATA;
        Guid = wcsrchr(Endpoint->Id, L'{');
        if (!Guid || RegOpenKeyExW(Capture, Guid, 0, KEY_READ, &Key) != ERROR_SUCCESS)
            return ERROR_RETRY;

        /* An existing choice also matters when that microphone is unplugged. */
        Status = RegQueryValueExW(Key, L"Role:2", NULL, NULL, NULL, NULL);
        if (Status != ERROR_FILE_NOT_FOUND)
        {
            RegCloseKey(Key);
            return Status == ERROR_SUCCESS ? ERROR_ALREADY_ASSIGNED : Status;
        }

        Size = sizeof(Instance);
        Status = RegGetValueW(Key, L"Properties", INSTANCE_PROPERTY, RRF_RT_REG_SZ, NULL, Instance, &Size);
        RegCloseKey(Key);
        if (Status != ERROR_SUCCESS || Endpoint->DeviceState != DEVICE_STATE_ACTIVE ||
            _wcsnicmp(Instance, Hardware, ARRAYSIZE(Hardware) - 1))
            continue;

        if (*Target != AE_NO_ENDPOINT)
            return ERROR_DUP_NAME;
        *Target = Index;
    }

    return *Target == AE_NO_ENDPOINT ? ERROR_RETRY : ERROR_SUCCESS;
}

static
BOOL
NTAPI
AudioRequest(
    _In_ HANDLE Pipe,
    _In_ const AE_REQUEST *Request)
{
    AE_REPLY Reply;
    DWORD Count;

    return WriteFile(Pipe, Request, Request->Header.Size, &Count, NULL) &&
           Count == Request->Header.Size &&
           ReadFile(Pipe, &Reply, sizeof(Reply), &Count, NULL) &&
           Count >= sizeof(Reply.Header) && SUCCEEDED(Reply.Header.Status);
}

static
DWORD
NTAPI
ConfigureVoice(VOID)
{
    const AE_STATE *State;
    AE_REQUEST Request = {0};
    HANDLE Mapping, Pipe;
    HKEY Capture;
    LONG Sequence, Defaults;
    ULONG Target;
    DWORD Status = ERROR_RETRY;

    Mapping = OpenFileMappingW(FILE_MAP_READ, FALSE, AE_STATE_SECTION_NAME);
    if (!Mapping)
        return ERROR_RETRY;
    State = MapViewOfFile(Mapping, FILE_MAP_READ, 0, 0, sizeof(*State));
    CloseHandle(Mapping);
    if (!State)
        return ERROR_RETRY;

    Sequence = State->DeviceSequence;
    Defaults = State->DefaultSequence;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, CAPTURE_ROOT, 0, KEY_READ, &Capture) != ERROR_SUCCESS)
        goto Done;
    Status = FindMicrophone(Capture, State, &Target);
    RegCloseKey(Capture);
    if (Status != ERROR_SUCCESS)
        goto Done;

    Status = ERROR_RETRY;
    Pipe = CreateFileW(AE_PIPE_NAME, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING,
                       SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, NULL);
    if (Pipe == INVALID_HANDLE_VALUE)
        goto Done;

    Request.Hello.Header.Command = AeCommandHello;
    Request.Hello.Header.Size = sizeof(Request.Hello);
    Request.Hello.Version = AE_PROTOCOL_VERSION;
    Request.Hello.ProcessId = GetCurrentProcessId();
    if (AudioRequest(Pipe, &Request) && Sequence == State->DeviceSequence && Defaults == State->DefaultSequence)
    {
        Request.SetDefault.Header.Command = AeCommandSetDefault;
        Request.SetDefault.Header.Size = sizeof(Request.SetDefault);
        Request.SetDefault.Endpoint = Target;
        Request.SetDefault.Role = eCommunications;
        if (AudioRequest(Pipe, &Request) && State->DefaultEndpoint[AE_FLOW_CAPTURE][eCommunications] == Target)
            Status = ERROR_SUCCESS;
    }
    CloseHandle(Pipe);
Done:
    UnmapViewOfFile(State);
    return Status;
}

int
WINAPI
wWinMain(
    _In_ HINSTANCE Instance,
    _In_opt_ HINSTANCE Previous,
    _In_ PWSTR Arguments,
    _In_ int Show)
{
    DWORD Attempt, Status;

    UNREFERENCED_PARAMETER(Instance);
    UNREFERENCED_PARAMETER(Previous);
    UNREFERENCED_PARAMETER(Show);

    if (lstrcmpW(Arguments, L"/QuadCast") || !LabAccount() ||
        !ConfigureConsent(HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER))
        return ERROR_ACCESS_DENIED;

    for (Attempt = 0; Attempt < 30; ++Attempt)
    {
        Status = ConfigureVoice();
        if (Status == ERROR_ALREADY_ASSIGNED)
            return ERROR_SUCCESS;
        if (Status != ERROR_RETRY)
            return Status;
        Sleep(1000);
    }
    return ERROR_TIMEOUT;
}
