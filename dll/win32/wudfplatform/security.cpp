/*
 * PROJECT:     ReactOS User Mode Driver Framework
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     SIDs, security descriptors and host tokens for IUMDFPlatformSecurity
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "platformp.h"

typedef BOOL (WINAPI *PFN_LOGON_USER_EX_EX)(
    _In_ LPWSTR UserName,
    _In_opt_ LPWSTR Domain,
    _In_opt_ LPWSTR Password,
    _In_ DWORD LogonType,
    _In_ DWORD LogonProvider,
    _In_opt_ PTOKEN_GROUPS TokenGroups,
    _Out_opt_ PHANDLE Token,
    _Out_opt_ PSID *LogonSid,
    _Out_opt_ PVOID *ProfileBuffer,
    _Out_opt_ LPDWORD ProfileLength,
    _Out_opt_ PQUOTA_LIMITS QuotaLimits);

/* Largest SID CreateWellKnownSid can produce */
#define PLATFORM_MAX_SID_SIZE 68

#ifndef SECURITY_USERMODEDRIVERHOST_ID_BASE_RID
#define SECURITY_USERMODEDRIVERHOST_ID_BASE_RID 0x54
#endif

/* The host logs on as a service in its own logon session */
#define PLATFORM_HOST_LOGON_TYPE 5

PlatformSecurity::PlatformSecurity() :
    PlatformObject<IUMDFPlatformSecurity>(NULL)
{
}

HRESULT
STDMETHODCALLTYPE
PlatformSecurity::QueryInterface(
    _In_ REFIID Iid,
    _Out_ PVOID *Object)
{
    return QueryOwn(Iid, IID_IUMDFPlatformSecurity, Object);
}

/* Builds "<Prefix><Separator><guid>" around a fresh GUID */
HRESULT
STDMETHODCALLTYPE
PlatformSecurity::AllocateGUIDString(
    _In_opt_ PCWSTR Prefix,
    _In_opt_ PCWSTR Separator,
    _Out_opt_ PWSTR *String,
    _Out_opt_ GUID *Guid)
{
    UUID NewId;
    RPC_WSTR IdText = NULL;
    RPC_STATUS RpcStatus;
    SIZE_T PrefixCch = 0;
    SIZE_T SeparatorCch = 0;
    SIZE_T IdCch = 0;
    SIZE_T TotalCch;
    PWSTR Buffer = NULL;
    HRESULT Result;

    RtlZeroMemory(&NewId, sizeof(NewId));
    if (String != NULL)
        *String = NULL;

    RpcStatus = UuidCreate(&NewId);
    if (RpcStatus != RPC_S_OK && RpcStatus != RPC_S_UUID_LOCAL_ONLY)
        return HresultFromWin32Code(RpcStatus);

    if (String == NULL)
    {
        if (Guid != NULL)
            *Guid = NewId;

        return S_OK;
    }

    RpcStatus = UuidToStringW(&NewId, &IdText);
    if (RpcStatus != RPC_S_OK)
        return HresultFromWin32Code(RpcStatus);

    if (Prefix == NULL)
        Prefix = L"";

    if (Separator == NULL)
        Separator = L"";

    Result = StringCchLengthW(Prefix, 0xFFFF, &PrefixCch);
    if (SUCCEEDED(Result))
        Result = StringCchLengthW(Separator, 0xFFFF, &SeparatorCch);
    if (SUCCEEDED(Result))
        Result = StringCchLengthW((PCWSTR)IdText, 0xFFFF, &IdCch);
    if (FAILED(Result))
        goto Exit;

    TotalCch = PrefixCch + SeparatorCch + IdCch + 2;
    Buffer = new WCHAR[TotalCch];
    if (Buffer == NULL)
    {
        Result = S_OK;
        goto Exit;
    }

    Result = StringCchPrintfW(Buffer, TotalCch, L"%s%s%s", Prefix, Separator, (PCWSTR)IdText);
    if (FAILED(Result))
    {
        delete[] Buffer;
        goto Exit;
    }

    *String = Buffer;
    if (Guid != NULL)
        *Guid = NewId;

Exit:
    RpcStringFreeW(&IdText);
    return Result;
}

/* Self relative style block: descriptor first, then a DACL granting GENERIC_ALL to each SID */
PSECURITY_DESCRIPTOR
STDMETHODCALLTYPE
PlatformSecurity::AllocateSecurityDescriptor(
    _In_ PSID *Sids,
    _In_ ULONG SidCount)
{
    const ULONG AceOverhead = FIELD_OFFSET(ACCESS_ALLOWED_ACE, SidStart) + sizeof(ULONG);
    ULONG AclSize = sizeof(ACL) + sizeof(ULONG) * 2;
    ULONG Next;
    ULONG Index;
    PBYTE Block;
    PSECURITY_DESCRIPTOR Descriptor;
    PACL Dacl;

    for (Index = 0; Index < SidCount; Index++)
    {
        Next = AclSize + RtlLengthSid(Sids[Index]) + AceOverhead;
        if (Next < AclSize)
            return NULL;

        AclSize = Next;
    }

    Block = new BYTE[AclSize + sizeof(SECURITY_DESCRIPTOR)];
    if (Block == NULL)
        return NULL;

    Descriptor = (PSECURITY_DESCRIPTOR)Block;
    Dacl = (PACL)(Block + sizeof(SECURITY_DESCRIPTOR));

    if (!NT_SUCCESS(RtlCreateAcl(Dacl, AclSize, ACL_REVISION)))
        goto Fail;

    for (Index = 0; Index < SidCount; Index++)
    {
        if (!NT_SUCCESS(RtlAddAccessAllowedAce(Dacl, ACL_REVISION, GENERIC_ALL, Sids[Index])))
            goto Fail;
    }

    if (!NT_SUCCESS(RtlCreateSecurityDescriptor(Descriptor, SECURITY_DESCRIPTOR_REVISION)) ||
        !NT_SUCCESS(RtlSetDaclSecurityDescriptor(Descriptor, TRUE, Dacl, FALSE)))
    {
        goto Fail;
    }

    return Descriptor;

Fail:
    delete[] Block;
    return NULL;
}

PSID
STDMETHODCALLTYPE
PlatformSecurity::AllocateWellKnownSid(
    _In_ ULONG SidType)
{
    DWORD Size = PLATFORM_MAX_SID_SIZE;
    PBYTE Sid = new BYTE[PLATFORM_MAX_SID_SIZE];

    if (Sid == NULL)
        return NULL;

    if (!CreateWellKnownSid((WELL_KNOWN_SID_TYPE)SidType, NULL, Sid, &Size))
    {
        delete[] Sid;
        return NULL;
    }

    return Sid;
}

/* Always the service SID of WudfSvc, whatever name the caller passes */
PSID
STDMETHODCALLTYPE
PlatformSecurity::AllocateServiceSid(
    _In_ PCWSTR ServiceName)
{
    UNICODE_STRING Name;
    ULONG Length = 0;
    PBYTE Sid;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(ServiceName);

    RtlInitUnicodeString(&Name, L"WudfSvc");

    Status = RtlCreateServiceSid(&Name, NULL, &Length);
    if (Status != STATUS_BUFFER_TOO_SMALL)
    {
        UmdfDbgPrint("UMDF: Service SID size query failed %#x\n", Status);
        return NULL;
    }

    Sid = new BYTE[Length];
    if (Sid == NULL)
        return NULL;

    Status = RtlCreateServiceSid(&Name, Sid, &Length);
    if (!NT_SUCCESS(Status))
    {
        UmdfDbgPrint("UMDF: Service SID creation failed %#x\n", Status);
        delete[] Sid;
        return NULL;
    }

    return Sid;
}

PSID
STDMETHODCALLTYPE
PlatformSecurity::AllocateMySid(VOID)
{
    return NULL;
}

VOID
STDMETHODCALLTYPE
PlatformSecurity::FreeSid(
    _In_ PSID Sid)
{
    delete[] (PBYTE)Sid;
}

/* Reads the token privilege array into a fresh buffer */
static
DWORD
QueryTokenPrivileges(
    _In_ HANDLE Token,
    _Out_ PTOKEN_PRIVILEGES *Privileges,
    _Out_ PDWORD PrivilegesSize)
{
    DWORD Size = 0;
    PBYTE Buffer;
    DWORD Error;

    GetTokenInformation(Token, TokenPrivileges, NULL, 0, &Size);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER)
        return GetLastError();

    Buffer = new BYTE[Size];
    if (Buffer == NULL)
        return ERROR_OUTOFMEMORY;

    if (!GetTokenInformation(Token, TokenPrivileges, Buffer, Size, &Size))
    {
        Error = GetLastError();
        delete[] Buffer;
        *Privileges = NULL;
        *PrivilegesSize = 0;
        return Error;
    }

    *Privileges = (PTOKEN_PRIVILEGES)Buffer;
    *PrivilegesSize = Size;
    return ERROR_SUCCESS;
}

/* Turns SeTcbPrivilege on or off in the process token, reporting the old state */
static
DWORD
SetTcbPrivilege(
    _In_ BOOLEAN Enable,
    _Out_opt_ PBOOLEAN WasEnabled)
{
    HANDLE Token = NULL;
    PTOKEN_PRIVILEGES Privileges = NULL;
    DWORD PrivilegesSize = 0;
    DWORD Error;
    ULONG Index;

    if (!OpenProcessToken(GetCurrentProcess(),
                          TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY | READ_CONTROL,
                          &Token))
    {
        return GetLastError();
    }

    Error = QueryTokenPrivileges(Token, &Privileges, &PrivilegesSize);
    if (Error != ERROR_SUCCESS)
        goto Exit;

    Error = ERROR_PRIVILEGE_NOT_HELD;
    for (Index = 0; Index < Privileges->PrivilegeCount; Index++)
    {
        if (Privileges->Privileges[Index].Luid.LowPart != SE_TCB_PRIVILEGE ||
            Privileges->Privileges[Index].Luid.HighPart != 0)
        {
            continue;
        }

        if (WasEnabled != NULL)
            *WasEnabled = (Privileges->Privileges[Index].Attributes & SE_PRIVILEGE_ENABLED) != 0;

        if (Enable)
            Privileges->Privileges[Index].Attributes |= SE_PRIVILEGE_ENABLED;
        else
            Privileges->Privileges[Index].Attributes &= ~SE_PRIVILEGE_ENABLED;

        if (AdjustTokenPrivileges(Token, FALSE, Privileges, PrivilegesSize, NULL, NULL))
            Error = ERROR_SUCCESS;
        else
            Error = GetLastError();

        break;
    }

    delete[] (PBYTE)Privileges;

Exit:
    CloseHandle(Token);
    return Error;
}

/* Default DACL for objects the host creates: SYSTEM and the host get full access */
static
DWORD
SetHostDefaultDacl(
    _In_ HANDLE Token,
    _In_ PSID HostSid)
{
    BYTE SystemSid[PLATFORM_MAX_SID_SIZE];
    BYTE OwnerRightsSid[PLATFORM_MAX_SID_SIZE];
    DWORD SystemSize = sizeof(SystemSid);
    DWORD OwnerRightsSize = sizeof(OwnerRightsSid);
    TOKEN_DEFAULT_DACL DefaultDacl;
    DWORD AclSize;
    DWORD Error = ERROR_SUCCESS;
    PACL Dacl;

    RtlZeroMemory(SystemSid, sizeof(SystemSid));
    RtlZeroMemory(OwnerRightsSid, sizeof(OwnerRightsSid));

    if (!CreateWellKnownSid(WinLocalSystemSid, NULL, SystemSid, &SystemSize))
        return GetLastError();

    if (!CreateWellKnownSid(WinCreatorOwnerRightsSid, NULL, OwnerRightsSid, &OwnerRightsSize))
        return GetLastError();

    AclSize = SystemSize + OwnerRightsSize + RtlLengthSid(HostSid) + 44;
    Dacl = (PACL)LocalAlloc(LPTR, AclSize);
    if (Dacl == NULL)
        return GetLastError();

    if (!InitializeAcl(Dacl, AclSize, ACL_REVISION) ||
        !AddAccessAllowedAce(Dacl, ACL_REVISION, GENERIC_ALL, SystemSid) ||
        !AddAccessAllowedAce(Dacl, ACL_REVISION, READ_CONTROL, OwnerRightsSid) ||
        !AddAccessAllowedAce(Dacl, ACL_REVISION, GENERIC_ALL, HostSid))
    {
        Error = GetLastError();
        goto Exit;
    }

    DefaultDacl.DefaultDacl = Dacl;
    if (!SetTokenInformation(Token, TokenDefaultDacl, &DefaultDacl, sizeof(DefaultDacl)))
    {
        Error = GetLastError();

        /* A default DACL that does not fit the token is not fatal */
        if (Error == ERROR_ALLOTTED_SPACE_EXCEEDED)
            Error = ERROR_SUCCESS;
    }

Exit:
    LocalFree(Dacl);
    return Error;
}

/* Copies the logon SID out of a token, or its user SID when it has none. Free with LocalFree. */
static
DWORD
CopyTokenLogonSid(
    _In_ HANDLE Token,
    _Out_ PSID *Sid)
{
    PTOKEN_GROUPS Groups = NULL;
    PTOKEN_USER User = NULL;
    PSID Source = NULL;
    DWORD Size = 0;
    DWORD Length;
    DWORD Error = ERROR_SUCCESS;
    ULONG Index;

    *Sid = NULL;

    GetTokenInformation(Token, TokenGroups, NULL, 0, &Size);
    Groups = (PTOKEN_GROUPS)new BYTE[Size];
    if (Groups == NULL)
        return ERROR_NOT_ENOUGH_MEMORY;

    if (!GetTokenInformation(Token, TokenGroups, Groups, Size, &Size))
    {
        Error = GetLastError();
        goto Exit;
    }

    for (Index = 0; Index < Groups->GroupCount; Index++)
    {
        if (Groups->Groups[Index].Attributes & SE_GROUP_LOGON_ID)
        {
            Source = Groups->Groups[Index].Sid;
            break;
        }
    }

    if (Source == NULL)
    {
        Size = 0;
        GetTokenInformation(Token, TokenUser, NULL, 0, &Size);
        User = (PTOKEN_USER)new BYTE[Size];
        if (User == NULL)
        {
            Error = ERROR_NOT_ENOUGH_MEMORY;
            goto Exit;
        }

        if (!GetTokenInformation(Token, TokenUser, User, Size, &Size))
        {
            Error = GetLastError();
            goto Exit;
        }

        Source = User->User.Sid;
    }

    Length = GetLengthSid(Source);
    *Sid = LocalAlloc(LMEM_FIXED, Length);
    if (*Sid == NULL)
    {
        Error = GetLastError();
        goto Exit;
    }

    CopySid(Length, *Sid, Source);

Exit:
    delete[] (PBYTE)User;
    delete[] (PBYTE)Groups;
    return Error;
}

/*
 * kb only: advapi32 has no LogonUserExExW, so the host gets a plain service
 * logon without the S-1-5-84 groups.
 */
static
DWORD
LogonHostWithoutGroups(
    _In_ PCWSTR UserName,
    _In_ PCWSTR Domain,
    _Out_ HANDLE *Token,
    _Out_ PSID *Sid)
{
    DWORD Error;

    *Token = NULL;
    *Sid = NULL;

    if (!LogonUserW((LPWSTR)UserName,
                    (LPWSTR)Domain,
                    (LPWSTR)L"_SC_WUDFHost",
                    PLATFORM_HOST_LOGON_TYPE,
                    LOGON32_PROVIDER_DEFAULT,
                    Token))
    {
        return GetLastError();
    }

    Error = CopyTokenLogonSid(*Token, Sid);
    if (Error != ERROR_SUCCESS)
    {
        CloseHandle(*Token);
        *Token = NULL;
    }

    return Error;
}

/* Logs the host account on with a unique logon SID; returns a Win32 error code */
HRESULT
STDMETHODCALLTYPE
PlatformSecurity::CreateHostTokenAndSid(
    _In_ PCWSTR UserName,
    _In_ PCWSTR Domain,
    _Out_ HANDLE *Token,
    _Out_ PSID *Sid)
{
    SID_IDENTIFIER_AUTHORITY NtAuthority = SECURITY_NT_AUTHORITY;
    PFN_LOGON_USER_EX_EX LogonUserExEx;
    PTOKEN_GROUPS Groups = NULL;
    PSID SessionSid = NULL;
    PSID ServiceGroupSid = NULL;
    BOOLEAN TcbWasEnabled = FALSE;
    LUID SessionLuid = { 0, 0 };
    DWORD Error;

    if (!AllocateLocallyUniqueId(&SessionLuid) ||
        !AllocateAndInitializeSid(&NtAuthority, 6, SECURITY_USERMODEDRIVERHOST_ID_BASE_RID,
                                  SessionLuid.HighPart, SessionLuid.LowPart, 0, 0, 0, 0, 0,
                                  &SessionSid) ||
        !AllocateAndInitializeSid(&NtAuthority, 6, SECURITY_USERMODEDRIVERHOST_ID_BASE_RID,
                                  0, 0, 0, 0, 0, 0, 0, &ServiceGroupSid))
    {
        Error = GetLastError();
        goto Exit;
    }

    Groups = (PTOKEN_GROUPS)new BYTE[FIELD_OFFSET(TOKEN_GROUPS, Groups) + 2 * sizeof(SID_AND_ATTRIBUTES)];
    if (Groups == NULL)
    {
        Error = GetLastError();
        goto Exit;
    }

    Groups->GroupCount = 2;
    Groups->Groups[0].Sid = SessionSid;
    Groups->Groups[0].Attributes = SE_GROUP_LOGON_ID | SE_GROUP_OWNER | SE_GROUP_ENABLED |
                                   SE_GROUP_ENABLED_BY_DEFAULT | SE_GROUP_MANDATORY;
    Groups->Groups[1].Sid = ServiceGroupSid;
    Groups->Groups[1].Attributes = SE_GROUP_ENABLED | SE_GROUP_ENABLED_BY_DEFAULT | SE_GROUP_MANDATORY;

    Error = SetTcbPrivilege(TRUE, &TcbWasEnabled);
    if (Error != ERROR_SUCCESS)
        goto Exit;

    /* advapi32 on ReactOS may not carry LogonUserExExW yet */
    LogonUserExEx = (PFN_LOGON_USER_EX_EX)GetProcAddress(GetModuleHandleW(L"advapi32.dll"),
                                                         "LogonUserExExW");
    if (LogonUserExEx == NULL)
    {
        Error = LogonHostWithoutGroups(UserName, Domain, Token, Sid);
        if (Error == ERROR_SUCCESS)
            Error = SetHostDefaultDacl(*Token, *Sid);

        if (Error != ERROR_SUCCESS && *Token != NULL)
        {
            CloseHandle(*Token);
            *Token = NULL;
            LocalFree(*Sid);
            *Sid = NULL;
        }
    }
    else if (!LogonUserExEx((LPWSTR)UserName, (LPWSTR)Domain, NULL, PLATFORM_HOST_LOGON_TYPE,
                            LOGON32_PROVIDER_DEFAULT, Groups, Token, Sid, NULL, NULL, NULL))
    {
        Error = GetLastError();
    }
    else
    {
        Error = SetHostDefaultDacl(*Token, *Sid);
        if (Error != ERROR_SUCCESS)
        {
            CloseHandle(*Token);
            *Token = NULL;
        }
    }

    SetTcbPrivilege(TcbWasEnabled, NULL);

Exit:
    delete[] (PBYTE)Groups;

    if (SessionSid != NULL)
        LocalFree(SessionSid);

    if (ServiceGroupSid != NULL)
        LocalFree(ServiceGroupSid);

    return (HRESULT)Error;
}

VOID
STDMETHODCALLTYPE
PlatformSecurity::FreeHostTokenAndSid(
    _In_opt_ HANDLE Token,
    _In_opt_ PSID Sid)
{
    if (Token != NULL)
        CloseHandle(Token);

    if (Sid != NULL)
        LocalFree(Sid);
}
