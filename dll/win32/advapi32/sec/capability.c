/*
 * PROJECT:     ReactOS system libraries
 * LICENSE:     LGPL-2.1+ (https://spdx.org/licenses/LGPL-2.1+)
 * PURPOSE:     Capability checks by name
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include <advapi32.h>
#include <ndk/cmfuncs.h>
#include <ndk/exfuncs.h>
#include <ndk/ketypes.h>

WINE_DEFAULT_DEBUG_CHANNEL(advapi);

BOOL
WINAPI
DeriveCapabilitySidsFromName(
    _In_ LPCWSTR CapName,
    _Outptr_result_buffer_(*CapabilityGroupSidCount) PSID **CapabilityGroupSids,
    _Out_ DWORD *CapabilityGroupSidCount,
    _Outptr_result_buffer_(*CapabilitySidCount) PSID **CapabilitySids,
    _Out_ DWORD *CapabilitySidCount);

/* Membership flags, matching CheckTokenMembershipEx */
#define ADVP_MEMBER_APPCONTAINER    0x1
#define ADVP_MEMBER_LPAC            0x2

#define ADVP_MEMBER_ACCESS          0x1

/* S-1-5-32-583, the device owners alias */
#define ADVP_ALIAS_DEVICE_OWNERS    583

static GENERIC_MAPPING AdvpMemberMapping =
{
    ADVP_MEMBER_ACCESS, ADVP_MEMBER_ACCESS, ADVP_MEMBER_ACCESS, ADVP_MEMBER_ACCESS
};

typedef struct _ADVP_SMALL_SID
{
    UCHAR Revision;
    UCHAR SubAuthorityCount;
    SID_IDENTIFIER_AUTHORITY Authority;
    ULONG SubAuthority[2];
} ADVP_SMALL_SID;

static
VOID
AdvpBuildSid(
    _Out_ ADVP_SMALL_SID *Sid,
    _In_ UCHAR Authority,
    _In_ UCHAR Count,
    _In_ ULONG First,
    _In_ ULONG Second)
{
    RtlZeroMemory(Sid, sizeof(*Sid));
    Sid->Revision = SID_REVISION;
    Sid->SubAuthorityCount = Count;
    Sid->Authority.Value[5] = Authority;
    Sid->SubAuthority[0] = First;
    Sid->SubAuthority[1] = Second;
}

/**
 * @brief
 * Opens the effective token as an impersonation token when the caller gave none.
 */
static
NTSTATUS
AdvpOpenEffectiveToken(
    _Out_ PHANDLE Token)
{
    SECURITY_QUALITY_OF_SERVICE Qos;
    OBJECT_ATTRIBUTES Attributes;
    HANDLE ProcessToken;
    NTSTATUS Status;

    Status = NtOpenThreadTokenEx(NtCurrentThread(), TOKEN_QUERY, TRUE, 0, Token);
    if (Status != STATUS_NO_TOKEN)
        return Status;

    Status = NtOpenProcessTokenEx(NtCurrentProcess(), TOKEN_QUERY | TOKEN_DUPLICATE, 0, &ProcessToken);
    if (!NT_SUCCESS(Status))
        return Status;

    Qos.Length = sizeof(Qos);
    Qos.ImpersonationLevel = SecurityImpersonation;
    Qos.ContextTrackingMode = SECURITY_STATIC_TRACKING;
    Qos.EffectiveOnly = FALSE;
    InitializeObjectAttributes(&Attributes, NULL, 0, NULL, NULL);
    Attributes.SecurityQualityOfService = &Qos;

    Status = NtDuplicateToken(ProcessToken, TOKEN_QUERY | TOKEN_IMPERSONATE, &Attributes, FALSE, TokenImpersonation, Token);
    NtClose(ProcessToken);
    return Status;
}

/**
 * @brief
 * Token membership through an access check, optionally letting AppContainer
 * and LPAC tokens in through the package SIDs.
 */
static
NTSTATUS
AdvpCheckMembership(
    _In_opt_ HANDLE TokenHandle,
    _In_ PSID Sid,
    _In_ ULONG Flags,
    _Out_ PBOOLEAN IsMember)
{
    UCHAR AclBuffer[sizeof(ACL) + 3 * (sizeof(ACCESS_ALLOWED_ACE) + SECURITY_MAX_SID_SIZE)];
    UCHAR PrivilegeBuffer[sizeof(PRIVILEGE_SET) + 4 * sizeof(LUID_AND_ATTRIBUTES)];
    ULONG PrivilegeLength = sizeof(PrivilegeBuffer);
    PACL Dacl = (PACL)AclBuffer;
    SECURITY_DESCRIPTOR Descriptor;
    ADVP_SMALL_SID PackageSid;
    ACCESS_MASK Granted = 0;
    NTSTATUS AccessStatus = STATUS_SUCCESS;
    HANDLE Token = TokenHandle;
    NTSTATUS Status;

    *IsMember = FALSE;

    if (Flags & ~(ADVP_MEMBER_APPCONTAINER | ADVP_MEMBER_LPAC))
        return STATUS_INVALID_PARAMETER;

    if (!Token)
    {
        Status = AdvpOpenEffectiveToken(&Token);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    RtlCreateSecurityDescriptor(&Descriptor, SECURITY_DESCRIPTOR_REVISION);
    RtlSetOwnerSecurityDescriptor(&Descriptor, Sid, FALSE);
    RtlSetGroupSecurityDescriptor(&Descriptor, Sid, FALSE);
    RtlCreateAcl(Dacl, sizeof(AclBuffer), ACL_REVISION2);
    if (RtlValidSid(Sid))
        RtlAddAccessAllowedAce(Dacl, ACL_REVISION2, ADVP_MEMBER_ACCESS, Sid);

    if (Flags & (ADVP_MEMBER_APPCONTAINER | ADVP_MEMBER_LPAC))
    {
        AdvpBuildSid(&PackageSid, 15, 2, SECURITY_APP_PACKAGE_BASE_RID, SECURITY_BUILTIN_PACKAGE_ANY_PACKAGE);
        RtlAddAccessAllowedAce(Dacl, ACL_REVISION2, ADVP_MEMBER_ACCESS, &PackageSid);
    }

    if (Flags & ADVP_MEMBER_LPAC)
    {
        AdvpBuildSid(&PackageSid, 15, 2, SECURITY_APP_PACKAGE_BASE_RID, SECURITY_BUILTIN_PACKAGE_ANY_RESTRICTED_PACKAGE);
        RtlAddAccessAllowedAce(Dacl, ACL_REVISION2, ADVP_MEMBER_ACCESS, &PackageSid);
    }

    RtlSetDaclSecurityDescriptor(&Descriptor, TRUE, Dacl, FALSE);

    Status = NtAccessCheck(&Descriptor,
                           Token,
                           ADVP_MEMBER_ACCESS,
                           &AdvpMemberMapping,
                           (PPRIVILEGE_SET)PrivilegeBuffer,
                           &PrivilegeLength,
                           &Granted,
                           &AccessStatus);
    if (NT_SUCCESS(Status))
    {
        if (NT_SUCCESS(AccessStatus))
            *IsMember = (Granted == ADVP_MEMBER_ACCESS);
        else if (AccessStatus != STATUS_ACCESS_DENIED)
            Status = AccessStatus;
    }

    if (Token != TokenHandle)
        NtClose(Token);

    return Status;
}

static
NTSTATUS
AdvpIsAppContainerToken(
    _In_opt_ HANDLE TokenHandle,
    _Out_ PBOOLEAN IsAppContainer)
{
    HANDLE Token = TokenHandle;
    ULONG Value = 0;
    ULONG Length;
    NTSTATUS Status;

    *IsAppContainer = FALSE;

    if (!Token)
    {
        Status = AdvpOpenEffectiveToken(&Token);
        if (!NT_SUCCESS(Status))
            return Status;
    }

    Status = NtQueryInformationToken(Token, TokenIsAppContainer, &Value, sizeof(Value), &Length);
    if (NT_SUCCESS(Status))
        *IsAppContainer = (Value != 0);

    if (Token != TokenHandle)
        NtClose(Token);

    return Status;
}

/**
 * @brief
 * On multi session SKUs a capability listed under AdminCapabilities is held
 * only by SYSTEM and administrators.
 */
static
BOOLEAN
AdvpIsAdminOnlyCapability(
    _In_ PCUNICODE_STRING Name)
{
    UNICODE_STRING KeyName = RTL_CONSTANT_STRING(L"\\Registry\\Machine\\Software\\Microsoft\\SecurityManager\\AdminCapabilities");
    OBJECT_ATTRIBUTES Attributes;
    UCHAR Buffer[16];
    HANDLE Key;
    ULONG Length;
    NTSTATUS Status;

    if (!SharedUserData->DbgMultiSessionSku)
        return FALSE;

    InitializeObjectAttributes(&Attributes, &KeyName, OBJ_CASE_INSENSITIVE, NULL, NULL);
    if (!NT_SUCCESS(NtOpenKey(&Key, KEY_READ, &Attributes)))
        return FALSE;

    Status = NtQueryValueKey(Key, (PUNICODE_STRING)Name, KeyValuePartialInformation, Buffer, sizeof(Buffer), &Length);
    NtClose(Key);

    return (NT_SUCCESS(Status) || Status == STATUS_BUFFER_OVERFLOW);
}

/**
 * @brief
 * Applies the license policy for system capabilities. "DO" limits the
 * capability to device owners, "IU" to interactive users, and both only for
 * AppContainer tokens.
 */
static
NTSTATUS
AdvpApplySystemCapabilityPolicy(
    _In_opt_ HANDLE TokenHandle,
    _In_ PCUNICODE_STRING Name,
    _Inout_ PBOOLEAN HasCapability)
{
    static const WCHAR Prefix[] = L"Security-System-Capability-";
    UNICODE_STRING PolicyName;
    ADVP_SMALL_SID Sid;
    PWSTR Value = NULL;
    ULONG Type = 0;
    ULONG Size = 0;
    BOOLEAN Allowed = FALSE;
    BOOLEAN IsAppContainer = FALSE;
    NTSTATUS Status;

    PolicyName.Length = 0;
    PolicyName.MaximumLength = (USHORT)(sizeof(Prefix) + Name->Length);
    PolicyName.Buffer = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, PolicyName.MaximumLength);
    if (!PolicyName.Buffer)
        return STATUS_NO_MEMORY;

    RtlAppendUnicodeToString(&PolicyName, Prefix);
    RtlAppendUnicodeStringToString(&PolicyName, Name);

    Status = NtQueryLicenseValue(&PolicyName, &Type, NULL, 0, &Size);
    if (Status == STATUS_BUFFER_TOO_SMALL)
    {
        Value = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, Size + sizeof(WCHAR));
        if (!Value)
            Status = STATUS_NO_MEMORY;
        else
            Status = NtQueryLicenseValue(&PolicyName, &Type, Value, Size, &Size);
    }

    RtlFreeHeap(RtlGetProcessHeap(), 0, PolicyName.Buffer);

    /* No policy leaves the answer alone */
    if (Status == STATUS_OBJECT_NAME_NOT_FOUND)
    {
        Status = STATUS_SUCCESS;
        goto Done;
    }

    *HasCapability = FALSE;
    if (!NT_SUCCESS(Status))
        goto Done;

    if (!Value || Type != REG_SZ || Size == 0 || (Size & 1))
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Done;
    }

    if (wcsncmp(Value, L"DO", 2) == 0 && Size >= 2 * sizeof(WCHAR))
    {
        AdvpBuildSid(&Sid, 5, 2, SECURITY_BUILTIN_DOMAIN_RID, ADVP_ALIAS_DEVICE_OWNERS);
    }
    else if (wcsncmp(Value, L"IU", 2) == 0 && Size >= 2 * sizeof(WCHAR))
    {
        AdvpBuildSid(&Sid, 5, 1, SECURITY_INTERACTIVE_RID, 0);
    }
    else
    {
        Status = STATUS_UNSUCCESSFUL;
        goto Done;
    }

    Status = AdvpCheckMembership(TokenHandle, &Sid, ADVP_MEMBER_LPAC, &Allowed);
    if (NT_SUCCESS(Status) && Allowed)
    {
        Status = AdvpIsAppContainerToken(TokenHandle, &IsAppContainer);
        if (NT_SUCCESS(Status) && IsAppContainer)
            *HasCapability = TRUE;
    }

Done:
    if (Value)
        RtlFreeHeap(RtlGetProcessHeap(), 0, Value);
    return Status;
}

static
NTSTATUS
AdvpCapabilityCheck(
    _In_opt_ HANDLE TokenHandle,
    _In_ PCUNICODE_STRING Name,
    _Out_ PBOOLEAN HasCapability)
{
    PSID *GroupSids = NULL;
    PSID *CapabilitySids = NULL;
    DWORD GroupCount = 0;
    DWORD CapabilityCount = 0;
    ADVP_SMALL_SID Sid;
    BOOLEAN IsSystem = FALSE;
    BOOLEAN IsAdmin = FALSE;
    BOOLEAN Member = FALSE;
    BOOLEAN NeedCapability = FALSE;
    NTSTATUS Status;
    DWORD Index;

    *HasCapability = FALSE;

    if (!DeriveCapabilitySidsFromName(Name->Buffer, &GroupSids, &GroupCount, &CapabilitySids, &CapabilityCount))
        return (GetLastError() == ERROR_NOT_ENOUGH_MEMORY) ? STATUS_NO_MEMORY : STATUS_UNSUCCESSFUL;

    if (AdvpIsAdminOnlyCapability(Name))
    {
        AdvpBuildSid(&Sid, 5, 1, SECURITY_LOCAL_SYSTEM_RID, 0);
        Status = AdvpCheckMembership(TokenHandle, &Sid, 0, &IsSystem);
        if (NT_SUCCESS(Status) && !IsSystem)
        {
            AdvpBuildSid(&Sid, 5, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS);
            Status = AdvpCheckMembership(TokenHandle, &Sid, 0, &IsAdmin);
        }
        NeedCapability = (IsSystem || IsAdmin);
    }
    else
    {
        /* The capability group admits the token, otherwise SYSTEM, administrators or interactive users */
        Status = AdvpCheckMembership(TokenHandle, GroupSids[0], ADVP_MEMBER_LPAC, &Member);
        if (NT_SUCCESS(Status) && !Member)
        {
            AdvpBuildSid(&Sid, 5, 1, SECURITY_LOCAL_SYSTEM_RID, 0);
            Status = AdvpCheckMembership(TokenHandle, &Sid, 0, &IsSystem);
            if (NT_SUCCESS(Status) && !IsSystem)
            {
                AdvpBuildSid(&Sid, 5, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS);
                Status = AdvpCheckMembership(TokenHandle, &Sid, 0, &IsAdmin);
                if (NT_SUCCESS(Status) && !IsAdmin)
                {
                    AdvpBuildSid(&Sid, 5, 1, SECURITY_INTERACTIVE_RID, 0);
                    Status = AdvpCheckMembership(TokenHandle, &Sid, ADVP_MEMBER_LPAC, &Member);
                }
            }
        }
        NeedCapability = (Member || IsSystem || IsAdmin);
    }

    if (NT_SUCCESS(Status) && NeedCapability)
        Status = RtlCheckTokenCapability(TokenHandle, CapabilitySids[0], HasCapability);

    if (NT_SUCCESS(Status) && *HasCapability && !IsSystem && !IsAdmin)
        Status = AdvpApplySystemCapabilityPolicy(TokenHandle, Name, HasCapability);

    for (Index = 0; Index < GroupCount; Index++)
        LocalFree(GroupSids[Index]);
    for (Index = 0; Index < CapabilityCount; Index++)
        LocalFree(CapabilitySids[Index]);
    LocalFree(GroupSids);
    LocalFree(CapabilitySids);

    return Status;
}

/**
 * @brief
 * Checks whether a token holds a named capability.
 *
 * @param[in] TokenHandle
 * Token to check, or NULL for the effective token.
 *
 * @param[in] CapabilityName
 * Capability name, such as "internetClient".
 *
 * @param[out] HasCapability
 * Receives the answer.
 */
NTSTATUS
WINAPI
CapabilityCheck(
    _In_opt_ HANDLE TokenHandle,
    _In_ PCWSTR CapabilityName,
    _Out_ PBOOLEAN HasCapability)
{
    UNICODE_STRING Name;
    SIZE_T Length;

    if (!CapabilityName || !HasCapability)
        return STATUS_INVALID_PARAMETER;

    Length = 0;
    while (Length < UNICODE_STRING_MAX_CHARS && CapabilityName[Length])
        Length++;
    if (Length >= UNICODE_STRING_MAX_CHARS)
        return STATUS_INVALID_PARAMETER;

    Name.Buffer = (PWSTR)CapabilityName;
    Name.Length = (USHORT)(Length * sizeof(WCHAR));
    Name.MaximumLength = Name.Length + sizeof(WCHAR);

    return AdvpCapabilityCheck(TokenHandle, &Name, HasCapability);
}

/* EOF */
