/*
 * PROJECT:     ReactOS AppModel Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     AppModel policy and the developer mode and sideloading switches
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "appcore.hpp"

extern "C"
{
#include <ndk/cmfuncs.h>
}

/* Policy enums of the Windows SDK that the ReactOS appmodel.h does not carry yet */
typedef enum AppPolicyLifecycleManagement
{
    AppPolicyLifecycleManagement_Unmanaged = 0,
    AppPolicyLifecycleManagement_Managed = 1
} AppPolicyLifecycleManagement;

typedef enum AppPolicyClrCompat
{
    AppPolicyClrCompat_Other = 0,
    AppPolicyClrCompat_ClassicDesktop = 1,
    AppPolicyClrCompat_Universal = 2,
    AppPolicyClrCompat_PackagedDesktop = 3
} AppPolicyClrCompat;

typedef enum AppPolicyCreateFileAccess
{
    AppPolicyCreateFileAccess_Full = 0,
    AppPolicyCreateFileAccess_Limited = 1
} AppPolicyCreateFileAccess;

/* AppPolicyMediaFoundationCodecLoading_InboxOnly of the Windows SDK */
#define AC_MF_INBOX_ONLY ((AppPolicyMediaFoundationCodecLoading)1)

/* Unlock settings and where they are kept */
#define AC_UNLOCK_POLICY_PATH    L"\\Registry\\Machine\\SOFTWARE\\Policies\\Microsoft\\Windows\\Appx"
#define AC_UNLOCK_SETTING_PATH   L"\\Registry\\Machine\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\AppModelUnlock"
#define AC_UNLOCK_POLICY_KEY     L"SOFTWARE\\Policies\\Microsoft\\Windows\\Appx"
#define AC_UNLOCK_DEVELOPMENT    L"AllowDevelopmentWithoutDevLicense"
#define AC_UNLOCK_SIDELOADING    L"AllowAllTrustedApps"

/* An unlock value nobody has set */
#define AC_UNLOCK_UNSET          0xFFFF

namespace
{
    /* Token attributes the policy looks at, as bits of the attribute mask */
    enum POLICY_ATTRIBUTE
    {
        AttributeAppId = 0x1,
        AttributePackage = 0x2,
        AttributeSku = 0x4,
        AttributeXbox = 0x8
    };

    /* WIN://PKG flags that pick the process class */
    enum PACKAGE_CLAIM_FLAG
    {
        ClaimFullTrust = 0x00000004,
        ClaimBackground = 0x00000008,
        ClaimDesktopBridge = 0x00000040,
        ClaimWebApp = 0x00000400,
        ClaimHostedApp = 0x00000800,
        ClaimSystemApp = 0x00004000,
        ClaimServerApp = 0x00010000,
        ClaimRelatedSet = 0x00040000,
        ClaimForcedManaged = 0x00100000
    };

    /* The process classes the tables below are indexed by */
    enum PROCESS_CLASS
    {
        ClassUniversal = 0,
        ClassFullTrust,
        ClassDesktop,
        ClassBackground,
        ClassDesktopBridge,
        ClassWebApp,
        ClassHostedApp,
        ClassServerApp,
        ClassXbox,
        ClassSystemApp,
        ClassRelatedSet,
        ClassCount
    };

    /* Policy values per class, in the numbering each AppPolicyGet* call decodes */
    const UCHAR LifecycleTable[ClassCount] = { 1, 0, 0, 0, 0, 0, 1, 0, 0, 1, 0 };
    const UCHAR WindowingTable[ClassCount] = { 1, 0, 0, 3, 0, 0, 1, 0, 1, 0, 0 };
    const UCHAR CodecTable[ClassCount] = { 1, 0, 0, 0, 0, 0, 1, 0, 1, 0, 0 };
    const UCHAR TerminationTable[ClassCount] = { 0, 1, 1, 1, 1, 1, 0, 1, 1, 1, 1 };
    const UCHAR ThreadInitTable[ClassCount] = { 0, 1, 1, 1, 1, 1, 0, 1, 1, 1, 1 };
    const UCHAR DiagnosticTable[ClassCount] = { 1, 0, 0, 1, 0, 0, 1, 0, 1, 0, 0 };
    const UCHAR CreateFileTable[ClassCount] = { 1, 0, 0, 0, 0, 1, 1, 0, 0, 0, 1 };
    const UCHAR ClrTable[ClassCount] = { 2, 3, 1, 0, 1, 3, 2, 1, 2, 3, 3 };

    /* The kernel takes no pseudo token handles, so they are opened here */
    NTSTATUS
    OpenQueryToken(
        _In_ HANDLE Token,
        _Out_ PHANDLE Opened,
        _Out_ PBOOLEAN Close)
    {
        NTSTATUS Status;

        *Opened = Token;
        *Close = FALSE;
        if (Token == (HANDLE)(LONG_PTR)-4)
        {
            Status = NtOpenProcessToken(NtCurrentProcess(), TOKEN_QUERY, Opened);
        }
        else if (Token == (HANDLE)(LONG_PTR)-5)
        {
            Status = NtOpenThreadToken(NtCurrentThread(), TOKEN_QUERY, TRUE, Opened);
        }
        else if (Token == (HANDLE)(LONG_PTR)-6)
        {
            Status = NtOpenThreadToken(NtCurrentThread(), TOKEN_QUERY, TRUE, Opened);
            if (Status == STATUS_NO_TOKEN)
                Status = NtOpenProcessToken(NtCurrentProcess(), TOKEN_QUERY, Opened);
        }
        else
        {
            return STATUS_SUCCESS;
        }

        if (NT_SUCCESS(Status))
            *Close = TRUE;
        return Status;
    }

    /* Whether the token has the attribute, and its first value when it is a number */
    NTSTATUS
    QueryAttribute(
        _In_ HANDLE Token,
        _In_ PCWSTR Name,
        _Out_ PBOOLEAN Present,
        _Out_opt_ PULONG64 Number)
    {
        PTOKEN_SECURITY_ATTRIBUTES_INFORMATION Info = nullptr;
        UNICODE_STRING AttributeName;
        ULONG Length = 0;
        NTSTATUS Status;

        *Present = FALSE;
        if (Number)
            *Number = 0;
        RtlInitUnicodeString(&AttributeName, Name);

        for (;;)
        {
            Status = NtQuerySecurityAttributesToken(Token, &AttributeName, 1, Info, Length, &Length);
            if (Status != STATUS_BUFFER_TOO_SMALL || !Length)
                break;
            AcFree(Info);
            Info = (PTOKEN_SECURITY_ATTRIBUTES_INFORMATION)AcAlloc(Length);
            if (!Info)
                return STATUS_NO_MEMORY;
        }

        if (Status == STATUS_NOT_FOUND)
        {
            AcFree(Info);
            return STATUS_SUCCESS;
        }
        if (NT_SUCCESS(Status) && Info && Info->AttributeCount)
        {
            PTOKEN_SECURITY_ATTRIBUTE_V1 Attribute = Info->Attribute.pAttributeV1;

            *Present = TRUE;
            if (Number && Attribute->ValueCount &&
                (Attribute->ValueType == TOKEN_SECURITY_ATTRIBUTE_TYPE_UINT64 ||
                 Attribute->ValueType == TOKEN_SECURITY_ATTRIBUTE_TYPE_INT64))
            {
                *Number = Attribute->Values.pUint64[0];
            }
        }
        AcFree(Info);
        return Status;
    }

    /* The package claims of a token; a token without package identity has none */
    NTSTATUS
    QueryClaims(
        _In_ HANDLE Token,
        _Out_ PULONG Attributes,
        _Out_ PULONG Flags)
    {
        BOOLEAN Close;
        BOOLEAN Present;
        ULONG64 Claim;
        HANDLE Opened;
        NTSTATUS Status;

        *Attributes = 0;
        *Flags = 0;
        Status = OpenQueryToken(Token, &Opened, &Close);
        if (!NT_SUCCESS(Status))
            return Status;

        Status = QueryAttribute(Opened, L"WIN://SYSAPPID", &Present, nullptr);
        if (NT_SUCCESS(Status) && Present)
        {
            *Attributes |= AttributeAppId;
            Status = QueryAttribute(Opened, L"WIN://PKG", &Present, &Claim);
            if (NT_SUCCESS(Status) && Present)
            {
                *Attributes |= AttributePackage;
                *Flags = (ULONG)Claim;
            }
            if (NT_SUCCESS(Status))
                Status = QueryAttribute(Opened, L"WP://SKUID", &Present, nullptr);
            if (NT_SUCCESS(Status) && Present)
                *Attributes |= AttributeSku;
            if (NT_SUCCESS(Status))
                Status = QueryAttribute(Opened, L"XBOX://LI", &Present, nullptr);
            if (NT_SUCCESS(Status) && Present)
                *Attributes |= AttributeXbox;
        }

        if (Close)
            NtClose(Opened);
        return Status;
    }

    PROCESS_CLASS
    ClassifyProcess(
        _In_ ULONG Attributes,
        _In_ ULONG Flags)
    {
        if (!(Attributes & AttributeAppId))
            return ClassDesktop;
        if (Attributes & AttributeXbox)
            return ClassXbox;
        if (Flags & ClaimServerApp)
            return ClassServerApp;
        if (Flags & ClaimSystemApp)
            return ClassSystemApp;
        if (Flags & ClaimFullTrust)
            return ClassFullTrust;
        if (Flags & ClaimWebApp)
            return ClassWebApp;
        if (Flags & ClaimHostedApp)
            return ClassHostedApp;
        if (Flags & ClaimDesktopBridge)
            return ClassDesktopBridge;
        if (Flags & ClaimBackground)
            return ClassBackground;
        return (Flags & ClaimRelatedSet) ? ClassRelatedSet : ClassUniversal;
    }

    /* Looks up one policy of the token; errors come back as the status the export returns */
    LONG
    ReadPolicy(
        _In_ HANDLE Token,
        _In_ const UCHAR *Table,
        _Out_ PULONG Value,
        _Out_opt_ PULONG ClaimFlags)
    {
        ULONG Attributes;
        ULONG Flags;
        NTSTATUS Status;

        *Value = 0;
        if (ClaimFlags)
            *ClaimFlags = 0;
        Status = QueryClaims(Token, &Attributes, &Flags);
        if (!NT_SUCCESS(Status))
            return (LONG)(Status | 0x10000000);

        *Value = Table[ClassifyProcess(Attributes, Flags)];
        if (ClaimFlags)
            *ClaimFlags = Flags;
        return ERROR_SUCCESS;
    }

    /* Reads one unlock value; a missing key or value, or one of the wrong shape, reads as unset */
    NTSTATUS
    ReadUnlockSetting(
        _In_ PCWSTR KeyPath,
        _In_ PCWSTR Name,
        _Out_ PDWORD Value)
    {
        UCHAR Buffer[FIELD_OFFSET(KEY_VALUE_PARTIAL_INFORMATION, Data) + 3 * sizeof(ULONG)];
        PKEY_VALUE_PARTIAL_INFORMATION Info = (PKEY_VALUE_PARTIAL_INFORMATION)Buffer;
        OBJECT_ATTRIBUTES Attributes;
        UNICODE_STRING KeyName;
        UNICODE_STRING ValueName;
        HANDLE Key;
        ULONG Length;
        NTSTATUS Status;

        *Value = AC_UNLOCK_UNSET;
        RtlInitUnicodeString(&KeyName, KeyPath);
        RtlInitUnicodeString(&ValueName, Name);
        InitializeObjectAttributes(&Attributes, &KeyName, OBJ_CASE_INSENSITIVE, nullptr, nullptr);

        Status = NtOpenKey(&Key, KEY_READ, &Attributes);
        if (NT_SUCCESS(Status))
        {
            Status = NtQueryValueKey(Key, &ValueName, KeyValuePartialInformation, Info, sizeof(Buffer), &Length);
            if (NT_SUCCESS(Status))
            {
                DWORD Data = *(UNALIGNED DWORD *)Info->Data;

                if (Info->Type == REG_DWORD && Info->DataLength >= sizeof(DWORD) &&
                    (Data <= 1 || Data == AC_UNLOCK_UNSET))
                {
                    *Value = Data;
                }
            }
            NtClose(Key);
        }

        if (Status == STATUS_OBJECT_NAME_NOT_FOUND || Status == STATUS_OBJECT_PATH_NOT_FOUND)
        {
            *Value = AC_UNLOCK_UNSET;
            Status = STATUS_SUCCESS;
        }
        return Status;
    }

    /* The policy value wins over the user's setting unless it is unset */
    NTSTATUS
    ReadUnlockState(
        _In_ PCWSTR Name,
        _Out_ PDWORD Value)
    {
        NTSTATUS Status = ReadUnlockSetting(AC_UNLOCK_POLICY_PATH, Name, Value);

        if (NT_SUCCESS(Status) && *Value == AC_UNLOCK_UNSET)
            Status = ReadUnlockSetting(AC_UNLOCK_SETTING_PATH, Name, Value);
        return Status;
    }

    HRESULT
    HresultFromStatus(
        _In_ NTSTATUS Status)
    {
        return HRESULT_FROM_WIN32(RtlNtStatusToDosError(Status));
    }

    HRESULT
    WriteUnlockState(
        _In_ PCWSTR Name,
        _In_ BOOL Enable)
    {
        OBJECT_ATTRIBUTES Attributes;
        UNICODE_STRING KeyName;
        UNICODE_STRING ValueName;
        DWORD Policy;
        DWORD Data = Enable ? 1 : 0;
        HANDLE Key;
        NTSTATUS Status;

        /* A machine policy owns the switch while it is set */
        Status = ReadUnlockSetting(AC_UNLOCK_POLICY_PATH, Name, &Policy);
        if (!NT_SUCCESS(Status))
            return HresultFromStatus(Status);
        if (Policy != AC_UNLOCK_UNSET)
            return HRESULT_FROM_WIN32(ERROR_ACCESS_DISABLED_BY_POLICY);

        RtlInitUnicodeString(&KeyName, AC_UNLOCK_SETTING_PATH);
        RtlInitUnicodeString(&ValueName, Name);
        InitializeObjectAttributes(&Attributes, &KeyName, OBJ_CASE_INSENSITIVE, nullptr, nullptr);
        Status = NtCreateKey(&Key, KEY_WRITE, &Attributes, 0, nullptr, 0, nullptr);
        if (!NT_SUCCESS(Status))
            return HresultFromStatus(Status);
        Status = NtSetValueKey(Key, &ValueName, 0, REG_DWORD, &Data, sizeof(Data));
        NtClose(Key);
        return HresultFromStatus(Status);
    }

    /* The policy value of an unlock setting, without the user's choice */
    HRESULT
    ReadUnlockPolicy(
        _In_ PCWSTR Name,
        _Out_ PDWORD Value)
    {
        DWORD Size = sizeof(*Value);
        LONG Error;

        *Value = AC_UNLOCK_UNSET;
        Error = RegGetValueW(HKEY_LOCAL_MACHINE, AC_UNLOCK_POLICY_KEY, Name, RRF_RT_REG_DWORD, nullptr, Value, &Size);
        if (Error == ERROR_FILE_NOT_FOUND)
            return S_OK;
        return HRESULT_FROM_WIN32(Error);
    }
}

extern "C"
LONG
WINAPI
AppPolicyGetClrCompat(
    _In_ HANDLE processToken,
    _Out_ AppPolicyClrCompat *policy)
{
    ULONG Value;
    LONG Status;

    if (!processToken || !policy)
        return ERROR_INVALID_PARAMETER;
    *policy = AppPolicyClrCompat_Other;
    Status = ReadPolicy(processToken, ClrTable, &Value, nullptr);
    if (Status != ERROR_SUCCESS)
        return Status;
    if (Value > AppPolicyClrCompat_PackagedDesktop)
        return ERROR_NOT_FOUND;
    *policy = (AppPolicyClrCompat)Value;
    return ERROR_SUCCESS;
}

extern "C"
LONG
WINAPI
AppPolicyGetCreateFileAccess(
    _In_ HANDLE processToken,
    _Out_ AppPolicyCreateFileAccess *policy)
{
    ULONG Value;
    LONG Status;

    if (!processToken || !policy)
        return ERROR_INVALID_PARAMETER;
    *policy = AppPolicyCreateFileAccess_Full;
    Status = ReadPolicy(processToken, CreateFileTable, &Value, nullptr);
    if (Status != ERROR_SUCCESS)
        return Status;
    if (Value > AppPolicyCreateFileAccess_Limited)
        return ERROR_NOT_FOUND;
    *policy = (AppPolicyCreateFileAccess)Value;
    return ERROR_SUCCESS;
}

extern "C"
LONG
WINAPI
AppPolicyGetLifecycleManagement(
    _In_ HANDLE processToken,
    _Out_ AppPolicyLifecycleManagement *policy)
{
    ULONG Value;
    ULONG Flags;
    LONG Status;

    if (!processToken || !policy)
        return ERROR_INVALID_PARAMETER;
    *policy = AppPolicyLifecycleManagement_Unmanaged;
    Status = ReadPolicy(processToken, LifecycleTable, &Value, &Flags);
    if (Status != ERROR_SUCCESS)
        return Status;

    /* Some packages are put under lifecycle management whatever their class */
    if (Flags & ClaimForcedManaged)
        Value = 1;
    *policy = (Value == 1) ? AppPolicyLifecycleManagement_Managed : AppPolicyLifecycleManagement_Unmanaged;
    return ERROR_SUCCESS;
}

extern "C"
LONG
WINAPI
AppPolicyGetMediaFoundationCodecLoading(
    _In_ HANDLE processToken,
    _Out_ AppPolicyMediaFoundationCodecLoading *policy)
{
    ULONG Value;
    LONG Status;

    if (!processToken || !policy)
        return ERROR_INVALID_PARAMETER;
    *policy = AppPolicyMediaFoundationCodecLoading_All;
    Status = ReadPolicy(processToken, CodecTable, &Value, nullptr);
    if (Status != ERROR_SUCCESS)
        return Status;
    *policy = Value ? AC_MF_INBOX_ONLY : AppPolicyMediaFoundationCodecLoading_All;
    return ERROR_SUCCESS;
}

extern "C"
LONG
WINAPI
AppPolicyGetProcessTerminationMethod(
    _In_ HANDLE processToken,
    _Out_ AppPolicyProcessTerminationMethod *policy)
{
    ULONG Value;
    LONG Status;

    if (!processToken || !policy)
        return ERROR_INVALID_PARAMETER;
    *policy = AppPolicyProcessTerminationMethod_ExitProcess;
    Status = ReadPolicy(processToken, TerminationTable, &Value, nullptr);
    if (Status != ERROR_SUCCESS)
        return Status;

    /* Table value 1 asks for ExitProcess, 0 for TerminateProcess */
    *policy = Value ? AppPolicyProcessTerminationMethod_ExitProcess : AppPolicyProcessTerminationMethod_TerminateProcess;
    return ERROR_SUCCESS;
}

extern "C"
LONG
WINAPI
AppPolicyGetShowDeveloperDiagnostic(
    _In_ HANDLE processToken,
    _Out_ AppPolicyShowDeveloperDiagnostic *policy)
{
    ULONG Value;
    LONG Status;

    if (!processToken || !policy)
        return ERROR_INVALID_PARAMETER;
    *policy = AppPolicyShowDeveloperDiagnostic_None;
    Status = ReadPolicy(processToken, DiagnosticTable, &Value, nullptr);
    if (Status != ERROR_SUCCESS)
        return Status;

    /* Table value 1 hides the diagnostics, 0 shows them */
    *policy = Value ? AppPolicyShowDeveloperDiagnostic_None : AppPolicyShowDeveloperDiagnostic_ShowUI;
    return ERROR_SUCCESS;
}

extern "C"
LONG
WINAPI
AppPolicyGetThreadInitializationType(
    _In_ HANDLE processToken,
    _Out_ AppPolicyThreadInitializationType *policy)
{
    ULONG Value;
    LONG Status;

    if (!processToken || !policy)
        return ERROR_INVALID_PARAMETER;
    *policy = AppPolicyThreadInitializationType_None;
    Status = ReadPolicy(processToken, ThreadInitTable, &Value, nullptr);
    if (Status != ERROR_SUCCESS)
        return Status;

    /* Table value 1 leaves threads alone, 0 initializes WinRT on them */
    *policy = Value ? AppPolicyThreadInitializationType_None : AppPolicyThreadInitializationType_InitializeWinRT;
    return ERROR_SUCCESS;
}

extern "C"
LONG
WINAPI
AppPolicyGetWindowingModel(
    _In_ HANDLE processToken,
    _Out_ AppPolicyWindowingModel *policy)
{
    static const AppPolicyWindowingModel Models[] =
    {
        AppPolicyWindowingModel_ClassicDesktop,
        AppPolicyWindowingModel_Universal,
        AppPolicyWindowingModel_ClassicPhone,
        AppPolicyWindowingModel_None
    };
    ULONG Value;
    LONG Status;

    if (!processToken || !policy)
        return ERROR_INVALID_PARAMETER;
    *policy = AppPolicyWindowingModel_None;
    Status = ReadPolicy(processToken, WindowingTable, &Value, nullptr);
    if (Status != ERROR_SUCCESS)
        return Status;
    if (Value >= RTL_NUMBER_OF(Models))
        return ERROR_NOT_FOUND;
    *policy = Models[Value];
    return ERROR_SUCCESS;
}

extern "C"
HRESULT
WINAPI
IsDeveloperModeEnabled(
    _Out_ BOOL *isEnabled)
{
    DWORD Value;
    NTSTATUS Status;

    if (!isEnabled)
        return E_POINTER;

    /* ReactOS has no lockdown mode, so only the unlock setting decides */
    Status = ReadUnlockState(AC_UNLOCK_DEVELOPMENT, &Value);
    if (!NT_SUCCESS(Status))
        return HresultFromStatus(Status);
    *isEnabled = (Value == 1);
    return S_OK;
}

extern "C"
HRESULT
WINAPI
IsDeveloperModePolicyApplied(
    _Out_ BOOL *isPolicyApplied)
{
    DWORD Value;
    HRESULT hr = ReadUnlockPolicy(AC_UNLOCK_DEVELOPMENT, &Value);

    if (SUCCEEDED(hr))
        *isPolicyApplied = (Value < 2);
    return hr;
}

extern "C"
HRESULT
WINAPI
IsSideloadingEnabled(
    _Out_ BOOL *isEnabled)
{
    DWORD Value;
    NTSTATUS Status;

    if (!isEnabled)
        return E_POINTER;

    /* Trusted apps install unless a policy turns them off; there is no user setting */
    Status = ReadUnlockSetting(AC_UNLOCK_POLICY_PATH, AC_UNLOCK_SIDELOADING, &Value);
    if (!NT_SUCCESS(Status))
        return HresultFromStatus(Status);
    *isEnabled = (Value != 0);
    return S_OK;
}

extern "C"
HRESULT
WINAPI
IsSideloadingPolicyApplied(
    _Out_ BOOL *isPolicyApplied)
{
    DWORD Value;
    HRESULT hr = ReadUnlockPolicy(AC_UNLOCK_SIDELOADING, &Value);

    if (SUCCEEDED(hr))
        *isPolicyApplied = (Value < 2);
    return hr;
}

extern "C"
HRESULT
WINAPI
SetIsDeveloperModeEnabled(
    _In_ BOOL enable)
{
    return WriteUnlockState(AC_UNLOCK_DEVELOPMENT, enable);
}

extern "C"
HRESULT
WINAPI
SetIsSideloadingEnabled(
    _In_ BOOL enable)
{
    return WriteUnlockState(AC_UNLOCK_SIDELOADING, enable);
}
