/*
 * PROJECT:     ReactOS AppModel Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Process state manager activation and registration
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "appcore.hpp"
#include <strsafe.h>
#include <ntsecapi.h>

extern "C"
LONG
WINAPI
GetStagedPackageOrigin(
    _In_ PCWSTR packageFullName,
    _Out_ PackageOrigin *origin);

/* Activation flags understood by the token adjustment */
#define AC_ADJUST_FROM_TOKEN        0x04000000
#define AC_ADJUST_FROM_TOKEN_MASK   0xEC000001
#define AC_ADJUST_CLAIM_MASK        0x003FFE5F
#define AC_ADJUST_HOST_MASK         0x30000002
#define AC_ADJUST_DYNAMIC_ID        0x40000000
#define AC_ADJUST_IN_PLACE          0x80000000

/* Claim bits a caller may add with PsmAdjustActivationTokenPkgClaim */
#define AC_CLAIM_ADJUST_MASK        0x00040C06

/* Present bits reported by the claims reader */
#define AC_CLAIMS_IDENTITY          0x1
#define AC_CLAIMS_PACKAGE           0x2
#define AC_CLAIMS_SKU               0x4
#define AC_CLAIMS_XBOX              0x8

#define AC_CLAIMS_BUFFER_SIZE       0x330
#define AC_FULL_NAME_BYTES          256
#define AC_APP_ID_BYTES             130
#define AC_GUID_CHARS               39

/* Application id runtime broker tokens get when no dynamic id is used */
#define AC_BROKER_APP_ID            L"runtimebroker07f4358a809ac99a64a67c1"

typedef LONG (WINAPI *AC_PSM_CREATE_KEY)(PCWSTR, PCWSTR, PVOID, PULONG);
typedef LONG (WINAPI *AC_PSM_CREATE_KEY_DYNAMIC)(PCWSTR, PCWSTR, const GUID *, PVOID, PULONG);
typedef VOID (WINAPI *AC_HAM_INITIALIZE_KEY)(PVOID, PSID, ULONG, ULONG, PVOID, PVOID, ULONG);
typedef NTSTATUS (WINAPI *AC_HAM_FIND_OR_CREATE)(PVOID, PULONG64);

namespace
{
    UNICODE_STRING SysAppIdName = RTL_CONSTANT_STRING(L"WIN://SYSAPPID");
    UNICODE_STRING GroupIdName = RTL_CONSTANT_STRING(L"WIN://SYSAPPGROUPID");
    UNICODE_STRING PackageName = RTL_CONSTANT_STRING(L"WIN://PKG");
    UNICODE_STRING BackgroundName = RTL_CONSTANT_STRING(L"WIN://BGKD");
    UNICODE_STRING HostIdName = RTL_CONSTANT_STRING(L"WIN://PKGHOSTID");
    UNICODE_STRING SkuIdName = RTL_CONSTANT_STRING(L"WP://SKUID");
    UNICODE_STRING XboxName = RTL_CONSTANT_STRING(L"XBOX://LI");

    /* Runtime brokers of dynamic packages share this id; the bytes spell "Runtime Broker " */
    const GUID BrokerDynamicId =
        { 0x746E7552, 0x6D69, 0x2065, { 0x42, 0x72, 0x6F, 0x6B, 0x65, 0x72, 0x20, 0x00 } };

    LONG ProcessActivationType;

    /* The kernel only knows real handles, so the token pseudo handles are opened here */
    NTSTATUS
    OpenQueryToken(
        _In_ HANDLE Token,
        _Out_ PHANDLE Real)
    {
        NTSTATUS Status;

        *Real = Token;
        if (Token == (HANDLE)(LONG_PTR)-4)
            return NtOpenProcessToken(NtCurrentProcess(), TOKEN_QUERY, Real);
        if (Token != (HANDLE)(LONG_PTR)-5 && Token != (HANDLE)(LONG_PTR)-6)
            return STATUS_SUCCESS;

        Status = NtOpenThreadToken(NtCurrentThread(), TOKEN_QUERY, TRUE, Real);
        if (Status == STATUS_NO_TOKEN && Token == (HANDLE)(LONG_PTR)-6)
            Status = NtOpenProcessToken(NtCurrentProcess(), TOKEN_QUERY, Real);
        if (!NT_SUCCESS(Status))
            *Real = NULL;
        return Status;
    }

    VOID
    CloseQueryToken(
        _In_ HANDLE Token,
        _In_opt_ HANDLE Real)
    {
        if (Real && Real != Token)
            NtClose(Real);
    }

    NTSTATUS
    QueryAttributes(
        _In_ HANDLE Token,
        _In_reads_(Count) PUNICODE_STRING Names,
        _In_ ULONG Count,
        _Out_writes_bytes_opt_(Length) PVOID Buffer,
        _In_ ULONG Length)
    {
        ULONG Needed = 0;
        HANDLE Real;
        NTSTATUS Status;

        Status = OpenQueryToken(Token, &Real);
        if (!NT_SUCCESS(Status))
            return Status;
        Status = NtQuerySecurityAttributesToken(Real, Names, Count, Buffer, Length, &Needed);
        CloseQueryToken(Token, Real);
        return Status;
    }

    /* Copies a counted string; on failure the output is left empty */
    NTSTATUS
    CopyClaimString(
        _In_ PCUNICODE_STRING Source,
        _Out_writes_bytes_(*Size) PWSTR Out,
        _Inout_ PSIZE_T Size)
    {
        SIZE_T Chars = *Size / sizeof(WCHAR);
        SIZE_T Length = Source->Length / sizeof(WCHAR);

        if (!Chars)
            return STATUS_INVALID_PARAMETER;
        if (Length >= Chars)
        {
            Out[0] = UNICODE_NULL;
            return STATUS_BUFFER_OVERFLOW;
        }

        RtlCopyMemory(Out, Source->Buffer, Length * sizeof(WCHAR));
        Out[Length] = UNICODE_NULL;
        *Size = (Length + 1) * sizeof(WCHAR);
        return STATUS_SUCCESS;
    }

    /* Package identity and claims of a token, read from its security attributes */
    NTSTATUS
    QueryPackageClaims(
        _In_ HANDLE Token,
        _Out_writes_bytes_opt_(*FullNameSize) PWSTR FullName,
        _Inout_opt_ PSIZE_T FullNameSize,
        _Out_writes_bytes_opt_(*AppIdSize) PWSTR AppId,
        _Inout_opt_ PSIZE_T AppIdSize,
        _Out_opt_ GUID *DynamicId,
        _Out_opt_ PULONG64 Claims,
        _Out_opt_ PULONG64 Present)
    {
        ULONG64 Buffer[AC_CLAIMS_BUFFER_SIZE / sizeof(ULONG64)];
        PTOKEN_SECURITY_ATTRIBUTES_INFORMATION Info = (PTOKEN_SECURITY_ATTRIBUTES_INFORMATION)Buffer;
        UNICODE_STRING Names[2] = { SysAppIdName, PackageName };
        PTOKEN_SECURITY_ATTRIBUTE_V1 Identity;
        BOOLEAN HasPackage = TRUE;
        ULONG Count = (Claims || Present) ? 2 : 1;
        NTSTATUS Result = STATUS_SUCCESS;
        NTSTATUS Status;

        RtlZeroMemory(Buffer, sizeof(Buffer));
        if (Present)
            *Present = 0;

        Status = QueryAttributes(Token, Names, Count, Info, sizeof(Buffer));
        if (Status == STATUS_NOT_FOUND && Count == 2)
        {
            Status = QueryAttributes(Token, Names, 1, Info, sizeof(Buffer));
            HasPackage = FALSE;
        }
        if (!NT_SUCCESS(Status))
            return Status;
        if (!Info->AttributeCount)
            return STATUS_NOT_FOUND;

        Identity = Info->Attribute.pAttributeV1;
        if (Claims)
            *Claims = HasPackage ? Identity[1].Values.pUint64[0] : 0;

        if (Present)
        {
            *Present |= AC_CLAIMS_IDENTITY;
            if (HasPackage)
                *Present |= AC_CLAIMS_PACKAGE;
            if (QueryAttributes(Token, &SkuIdName, 1, NULL, 0) == STATUS_BUFFER_TOO_SMALL)
                *Present |= AC_CLAIMS_SKU;
            if (QueryAttributes(Token, &XboxName, 1, NULL, 0) == STATUS_BUFFER_TOO_SMALL)
                *Present |= AC_CLAIMS_XBOX;
        }

        if (!FullName != !FullNameSize)
            return STATUS_INVALID_PARAMETER;
        if (FullName)
        {
            Result = CopyClaimString(&Identity->Values.pString[0], FullName, FullNameSize);
            if (!NT_SUCCESS(Result))
                return Result;
        }

        if (AppId)
        {
            if (Identity->ValueCount < 2)
                return STATUS_ATTRIBUTE_NOT_PRESENT;
            Result = CopyClaimString(&Identity->Values.pString[1], AppId, AppIdSize);
            if (!NT_SUCCESS(Result))
                return Result;
        }

        if (DynamicId)
        {
            RtlZeroMemory(DynamicId, sizeof(*DynamicId));
            if (Identity->ValueCount > 3)
                RtlGUIDFromString(&Identity->Values.pString[3], DynamicId);
        }
        return Result;
    }

    /* Reads the first value of a single 64-bit attribute */
    NTSTATUS
    QueryQwordAttribute(
        _In_ HANDLE Token,
        _In_ PUNICODE_STRING Name,
        _In_ BOOLEAN Grow,
        _Out_ PULONG64 Value,
        _Out_ PBOOLEAN Found)
    {
        PTOKEN_SECURITY_ATTRIBUTES_INFORMATION Info;
        ULONG Length = Grow ? 0x58 : 0x60;
        ULONG Needed = 0;
        HANDLE Real;
        NTSTATUS Status;

        *Found = FALSE;
        Status = OpenQueryToken(Token, &Real);
        if (!NT_SUCCESS(Status))
            return Status;

        Info = (PTOKEN_SECURITY_ATTRIBUTES_INFORMATION)RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, Length);
        if (!Info)
        {
            CloseQueryToken(Token, Real);
            return STATUS_NO_MEMORY;
        }

        Status = NtQuerySecurityAttributesToken(Real, Name, 1, Info, Length, &Needed);
        if (Status == STATUS_BUFFER_TOO_SMALL && Grow)
        {
            RtlFreeHeap(RtlGetProcessHeap(), 0, Info);
            Length = Needed;
            Info = (PTOKEN_SECURITY_ATTRIBUTES_INFORMATION)RtlAllocateHeap(RtlGetProcessHeap(), 0, Length);
            if (!Info)
            {
                CloseQueryToken(Token, Real);
                return STATUS_NO_MEMORY;
            }
            Status = NtQuerySecurityAttributesToken(Real, Name, 1, Info, Length, &Needed);
        }
        CloseQueryToken(Token, Real);

        if (NT_SUCCESS(Status) && Info->AttributeCount)
        {
            *Value = Info->Attribute.pAttributeV1[0].Values.pUint64[0];
            *Found = TRUE;
        }
        RtlFreeHeap(RtlGetProcessHeap(), 0, Info);
        return Status;
    }

    NTSTATUS
    SetAttributes(
        _In_ HANDLE Token,
        _In_ PTOKEN_SECURITY_ATTRIBUTE_V1 Attributes,
        _In_ PTOKEN_SECURITY_ATTRIBUTE_OPERATION Operations,
        _In_ ULONG Count)
    {
        TOKEN_SECURITY_ATTRIBUTES_AND_OPERATION_INFORMATION Change;
        TOKEN_SECURITY_ATTRIBUTES_INFORMATION Info;
        ULONG Privilege = SE_TCB_PRIVILEGE;
        PVOID State = NULL;
        NTSTATUS Status;

        Info.Version = TOKEN_SECURITY_ATTRIBUTES_INFORMATION_VERSION_V1;
        Info.Reserved = 0;
        Info.AttributeCount = Count;
        Info.Attribute.pAttributeV1 = Attributes;
        Change.Attributes = &Info;
        Change.Operations = Operations;

        Status = RtlAcquirePrivilege(&Privilege, 1, RTL_ACQUIRE_PRIVILEGE_PROCESS, &State);
        if (!NT_SUCCESS(Status))
            return Status;
        Status = NtSetInformationToken(Token, TokenSecurityAttributes, &Change, sizeof(Change));
        RtlReleasePrivilege(State);
        return Status;
    }

    /* Removing an attribute the token never had is not an error */
    NTSTATUS
    DeleteAttribute(
        _In_ HANDLE Token,
        _In_ PCUNICODE_STRING Name,
        _In_ USHORT Type)
    {
        TOKEN_SECURITY_ATTRIBUTE_OPERATION Operation = TOKEN_SECURITY_ATTRIBUTE_OPERATION_DELETE;
        TOKEN_SECURITY_ATTRIBUTE_V1 Attribute;
        NTSTATUS Status;

        RtlZeroMemory(&Attribute, sizeof(Attribute));
        Attribute.Name = *Name;
        Attribute.ValueType = Type;

        Status = SetAttributes(Token, &Attribute, &Operation, 1);
        if (Status == STATUS_NOT_FOUND)
            return STATUS_SUCCESS;
        return Status;
    }

    VOID
    FormatGuid(
        _In_ const GUID *Guid,
        _Out_writes_(AC_GUID_CHARS) PWSTR Out)
    {
        StringCchPrintfW(Out,
                         AC_GUID_CHARS,
                         L"{%08lX-%04hX-%04hX-%02X%02X-%02X%02X%02X%02X%02X%02X}",
                         Guid->Data1,
                         Guid->Data2,
                         Guid->Data3,
                         Guid->Data4[0],
                         Guid->Data4[1],
                         Guid->Data4[2],
                         Guid->Data4[3],
                         Guid->Data4[4],
                         Guid->Data4[5],
                         Guid->Data4[6],
                         Guid->Data4[7]);
    }

    BOOLEAN
    NewGuid(
        _Out_ GUID *Guid)
    {
        if (!RtlGenRandom(Guid, sizeof(*Guid)))
            return FALSE;
        Guid->Data3 = (USHORT)((Guid->Data3 & 0x0FFF) | 0x4000);
        Guid->Data4[0] = (UCHAR)((Guid->Data4[0] & 0x3F) | 0x80);
        return TRUE;
    }

    BOOLEAN
    IsNullGuid(
        _In_ const GUID *Guid)
    {
        static const GUID Zero = { 0 };
        return RtlEqualMemory(Guid, &Zero, sizeof(*Guid));
    }

    PVOID
    FindExport(
        _In_ PCWSTR Module,
        _In_ PCSTR Name)
    {
        WCHAR Path[MAX_PATH];
        HMODULE Library = GetModuleHandleW(Module);
        UINT Length;

        if (!Library)
        {
            Length = GetSystemDirectoryW(Path, ARRAYSIZE(Path));
            if (!Length || Length >= ARRAYSIZE(Path))
                return NULL;
            if (FAILED(StringCchCatW(Path, ARRAYSIZE(Path), L"\\")) ||
                FAILED(StringCchCatW(Path, ARRAYSIZE(Path), Module)))
            {
                return NULL;
            }
            Library = LoadLibraryW(Path);
            if (!Library)
                return NULL;
        }
        return (PVOID)GetProcAddress(Library, Name);
    }

    /* The host id names the background host of an extension through the resource manager */
    NTSTATUS
    GenerateHostId(
        _In_ HANDLE Token,
        _In_ PCWSTR FullName,
        _In_ PCWSTR AppId,
        _In_opt_ const GUID *DynamicId,
        _In_ ULONG BackgroundType,
        _In_ ULONG Flags,
        _Out_ PULONG64 HostId)
    {
        ULONG64 UserBuffer[0x58 / sizeof(ULONG64)];
        UCHAR HostKey[0x418];
        UCHAR Key[464];
        HANDLE Impersonation = NULL;
        HANDLE Real = NULL;
        AC_PSM_CREATE_KEY_DYNAMIC CreateDynamicKey;
        AC_HAM_FIND_OR_CREATE FindOrCreate;
        AC_HAM_INITIALIZE_KEY InitializeKey;
        AC_PSM_CREATE_KEY CreateKey;
        ULONG64 Created = 0;
        ULONG KeySize = sizeof(Key);
        ULONG Session = 0;
        ULONG Returned;
        ULONG Kind;
        NTSTATUS Status;

        RtlZeroMemory(HostKey, sizeof(HostKey));
        if (NtCurrentTeb()->IsImpersonating)
        {
            Status = NtOpenThreadToken(NtCurrentThread(), TOKEN_IMPERSONATE | TOKEN_QUERY, TRUE, &Impersonation);
            if (!NT_SUCCESS(Status))
                return Status;
        }

        Status = OpenQueryToken(Token, &Real);
        if (NT_SUCCESS(Status))
            Status = NtQueryInformationToken(Real, TokenSessionId, &Session, sizeof(Session), &Returned);
        if (NT_SUCCESS(Status))
            Status = NtQueryInformationToken(Real, TokenUser, UserBuffer, sizeof(UserBuffer), &Returned);
        CloseQueryToken(Token, Real);
        if (!NT_SUCCESS(Status))
            goto Exit;

        if (DynamicId)
        {
            CreateDynamicKey = (AC_PSM_CREATE_KEY_DYNAMIC)FindExport(L"kernelbase.dll", "PsmCreateKeyWithDynamicId");
            Status = CreateDynamicKey ? CreateDynamicKey(FullName, AppId, DynamicId, Key, &KeySize) : STATUS_PROCEDURE_NOT_FOUND;
        }
        else
        {
            CreateKey = (AC_PSM_CREATE_KEY)FindExport(L"kernelbase.dll", "PsmCreateKey");
            Status = CreateKey ? CreateKey(FullName, AppId, Key, &KeySize) : STATUS_PROCEDURE_NOT_FOUND;
        }
        if (!NT_SUCCESS(Status))
            goto Exit;

        if (Flags & 0x10000000)
        {
            if (BackgroundType != 1)
            {
                Status = STATUS_INVALID_PARAMETER_MIX;
                goto Exit;
            }
            Kind = 3;
        }
        else if (BackgroundType == 2)
        {
            Kind = 1;
        }
        else if (BackgroundType <= 1)
        {
            Kind = 0;
        }
        else if (BackgroundType == 3)
        {
            Kind = 2;
        }
        else
        {
            Status = STATUS_INVALID_PARAMETER_5;
            goto Exit;
        }

        InitializeKey = (AC_HAM_INITIALIZE_KEY)FindExport(L"rmclient.dll", "HamHostIdInitializeKey");
        FindOrCreate = (AC_HAM_FIND_OR_CREATE)FindExport(L"rmclient.dll", "HamHostIdFindOrCreate");
        if (!InitializeKey || !FindOrCreate)
        {
            Status = STATUS_PROCEDURE_NOT_FOUND;
            goto Exit;
        }

        InitializeKey(Key, ((PTOKEN_USER)UserBuffer)->User.Sid, Session, Kind, NULL, HostKey, KeySize);

        /* The host store is reached as the process, not as the client */
        if (Impersonation)
            RevertToSelf();
        Status = FindOrCreate(HostKey, &Created);
        if (Impersonation)
            NtSetInformationThread(NtCurrentThread(), ThreadImpersonationToken, &Impersonation, sizeof(Impersonation));

        if (NT_SUCCESS(Status))
        {
            *HostId = Created;
            Status = STATUS_SUCCESS;
        }

Exit:
        if (Impersonation)
            NtClose(Impersonation);
        return Status;
    }

    NTSTATUS
    CheckFlagCombinations(
        _In_ ULONG Flags,
        _In_ ULONG BackgroundType,
        _In_opt_ PULONG64 HostId,
        _In_opt_ PHANDLE NewToken)
    {
        if ((Flags & 0x2001) == 0x2000 ||
            (Flags & 0x8001) == 0x8000 ||
            (Flags & 0x100001) == 0x100000 ||
            (Flags & 0x803) == 0x2 ||
            (Flags & 0x200001) == 0x200000 ||
            (Flags & 0x101A0) == 0x10000)
        {
            return STATUS_INVALID_PARAMETER_2;
        }

        if (HostId && (Flags & AC_ADJUST_HOST_MASK))
            return STATUS_INVALID_PARAMETER_8;
        if (BackgroundType >= 4)
            return STATUS_INVALID_PARAMETER_3;
        if ((Flags & 0x08000000) && BackgroundType > 1)
            return STATUS_INVALID_PARAMETER_MIX;
        if (!(Flags & AC_ADJUST_IN_PLACE) && !NewToken)
            return STATUS_INVALID_PARAMETER_6;
        return STATUS_SUCCESS;
    }

    VOID
    FillAttribute(
        _Out_ PTOKEN_SECURITY_ATTRIBUTE_V1 Attribute,
        _In_ PCUNICODE_STRING Name,
        _In_ USHORT Type,
        _In_ ULONG Flags,
        _In_ ULONG Count,
        _In_ PVOID Values)
    {
        Attribute->Name = *Name;
        Attribute->ValueType = Type;
        Attribute->Reserved = 0;
        Attribute->Flags = Flags;
        Attribute->ValueCount = Count;
        Attribute->Values.pString = (PUNICODE_STRING)Values;
    }

    /* Gives a token the package identity, claims and host of an activation */
    NTSTATUS
    AdjustToken(
        _In_ HANDLE Token,
        _In_ ULONG Flags,
        _In_ ULONG BackgroundType,
        _In_opt_ PCWSTR FullName,
        _In_opt_ PCWSTR Aumid,
        _In_ PackageOrigin Origin,
        _In_opt_ const GUID *DynamicId,
        _In_opt_ PULONG64 HostId,
        _In_opt_ PCWSTR GroupId,
        _Out_opt_ PHANDLE NewToken)
    {
        TOKEN_SECURITY_ATTRIBUTE_OPERATION Operations[5];
        TOKEN_SECURITY_ATTRIBUTE_V1 Attributes[5];
        WCHAR TokenFullName[AC_FULL_NAME_BYTES / sizeof(WCHAR)];
        WCHAR TokenAppId[AC_APP_ID_BYTES / sizeof(WCHAR)];
        WCHAR Family[PACKAGE_FAMILY_NAME_MAX_LENGTH + 1];
        WCHAR GuidText[AC_GUID_CHARS];
        UNICODE_STRING Identity[4];
        UNICODE_STRING Group;
        SIZE_T FullNameSize = sizeof(TokenFullName);
        SIZE_T AppIdSize = sizeof(TokenAppId);
        ULONG64 Present = 0;
        ULONG64 Package = 0;
        ULONG64 Background;
        ULONG64 Host = (ULONG64)-1;
        GUID TokenDynamicId;
        GUID Generated;
        PCWSTR AppId;
        HANDLE Target = NULL;
        BOOLEAN AddHost;
        UINT32 FamilyLength;
        ULONG IdentityCount = 3;
        ULONG AttributeFlags;
        ULONG Claims;
        ULONG Count = 0;
        LONG Error;
        NTSTATUS Status;

        if (Flags & AC_ADJUST_FROM_TOKEN)
        {
            if ((Flags & AC_ADJUST_FROM_TOKEN_MASK) != Flags)
                return STATUS_INVALID_PARAMETER_2;
            if (FullName || Aumid || DynamicId || Origin || HostId)
                return STATUS_INVALID_PARAMETER_MIX;

            QueryPackageClaims(Token, TokenFullName, &FullNameSize, TokenAppId, &AppIdSize,
                               &TokenDynamicId, &Package, &Present);
            if ((Present & (AC_CLAIMS_IDENTITY | AC_CLAIMS_PACKAGE)) != (AC_CLAIMS_IDENTITY | AC_CLAIMS_PACKAGE))
                return STATUS_INVALID_PARAMETER_1;

            FullName = TokenFullName;
            AppId = TokenAppId;
            DynamicId = IsNullGuid(&TokenDynamicId) ? NULL : &TokenDynamicId;
            Origin = (PackageOrigin)(UCHAR)(Package >> 32);
            Claims = (ULONG)Package;
        }
        else
        {
            AppId = Aumid ? wcschr(Aumid, L'!') : NULL;
            if (!AppId)
                return STATUS_INVALID_PARAMETER_5;
            AppId += 1;

            Claims = Flags & AC_ADJUST_CLAIM_MASK;
            if (Claims & 0x4000)
                Claims |= 0x20;
        }

        if (Origin == PackageOrigin_Unknown && FullName && FullName[0])
            GetStagedPackageOrigin(FullName, &Origin);

        Status = CheckFlagCombinations(Flags, BackgroundType, HostId, NewToken);
        if (!NT_SUCCESS(Status))
            return Status;

        RtlZeroMemory(Attributes, sizeof(Attributes));
        Status = RtlInitUnicodeStringEx(&Identity[0], FullName);
        if (NT_SUCCESS(Status))
            Status = RtlInitUnicodeStringEx(&Identity[1], AppId);
        if (!NT_SUCCESS(Status))
            return Status;

        FamilyLength = ARRAYSIZE(Family);
        Error = PackageFamilyNameFromFullName(FullName, &FamilyLength, Family);
        if (Error != ERROR_SUCCESS)
            return (Error > 0) ? (NTSTATUS)(0xC0070000 | (Error & 0xFFFF)) : (NTSTATUS)Error;
        Status = RtlInitUnicodeStringEx(&Identity[2], Family);
        if (!NT_SUCCESS(Status))
            return Status;

        if (Flags & AC_ADJUST_DYNAMIC_ID)
        {
            if (!DynamicId)
            {
                if (!NewGuid(&Generated))
                    return STATUS_UNSUCCESSFUL;
                DynamicId = &Generated;
            }
            FormatGuid(DynamicId, GuidText);
            RtlInitUnicodeString(&Identity[3], GuidText);
            IdentityCount = 4;
        }

        if (Flags & AC_ADJUST_IN_PLACE)
        {
            Target = Token;
        }
        else
        {
            Status = NtDuplicateToken(Token, 0, NULL, FALSE, TokenPrimary, &Target);
            if (!NT_SUCCESS(Status))
                return Status;
        }

        /* Clear every attribute this function owns before writing the new set */
        Status = DeleteAttribute(Target, &SysAppIdName, TOKEN_SECURITY_ATTRIBUTE_TYPE_STRING);
        if (NT_SUCCESS(Status))
            Status = DeleteAttribute(Target, &GroupIdName, TOKEN_SECURITY_ATTRIBUTE_TYPE_STRING);
        if (NT_SUCCESS(Status) && (Claims || Origin))
            Status = DeleteAttribute(Target, &PackageName, TOKEN_SECURITY_ATTRIBUTE_TYPE_UINT64);
        if (NT_SUCCESS(Status) && (HostId || (Flags & AC_ADJUST_HOST_MASK) || DynamicId))
            Status = DeleteAttribute(Target, &HostIdName, TOKEN_SECURITY_ATTRIBUTE_TYPE_UINT64);
        if (NT_SUCCESS(Status))
            Status = DeleteAttribute(Target, &BackgroundName, TOKEN_SECURITY_ATTRIBUTE_TYPE_UINT64);
        if (!NT_SUCCESS(Status))
            goto Exit;

        if (Flags & 0x100)
            AttributeFlags = 0x80;
        else
            AttributeFlags = (Flags & 0x80) ? TOKEN_SECURITY_ATTRIBUTE_NON_INHERITABLE : 0;

        FillAttribute(&Attributes[Count], &SysAppIdName, TOKEN_SECURITY_ATTRIBUTE_TYPE_STRING,
                      AttributeFlags, IdentityCount, Identity);
        Count += 1;

        if (GroupId)
        {
            Status = RtlInitUnicodeStringEx(&Group, GroupId);
            if (!NT_SUCCESS(Status))
                goto Exit;
            FillAttribute(&Attributes[Count], &GroupIdName, TOKEN_SECURITY_ATTRIBUTE_TYPE_STRING,
                          AttributeFlags, 1, &Group);
            Count += 1;
        }

        if (Claims || Origin)
        {
            /* Claims in the low dword, origin in the low byte of the high dword */
            Package = (Package & 0xFFFFFF0000000000ULL) | ((ULONG64)(UCHAR)Origin << 32) | Claims;
            FillAttribute(&Attributes[Count], &PackageName, TOKEN_SECURITY_ATTRIBUTE_TYPE_UINT64,
                          AttributeFlags, 1, &Package);
            Count += 1;
        }

        if (BackgroundType >= 2)
        {
            Background = BackgroundType;
            FillAttribute(&Attributes[Count], &BackgroundName, TOKEN_SECURITY_ATTRIBUTE_TYPE_INT64,
                          AttributeFlags, 1, &Background);
            Count += 1;
        }

        AddHost = TRUE;
        if (HostId && *HostId != (ULONG64)-1)
        {
            Host = *HostId;
        }
        else if ((Flags & AC_ADJUST_HOST_MASK) || DynamicId)
        {
            Status = GenerateHostId(Token, FullName, AppId, DynamicId, BackgroundType, Flags, &Host);
            if (!NT_SUCCESS(Status))
                goto Exit;
        }
        else
        {
            AddHost = FALSE;
        }

        if (AddHost)
        {
            FillAttribute(&Attributes[Count], &HostIdName, TOKEN_SECURITY_ATTRIBUTE_TYPE_UINT64,
                          AttributeFlags, 1, &Host);
            Count += 1;
        }

        for (ULONG Index = 0; Index < Count; Index++)
            Operations[Index] = TOKEN_SECURITY_ATTRIBUTE_OPERATION_ADD;

        Status = SetAttributes(Target, Attributes, Operations, Count);
        if (NT_SUCCESS(Status))
        {
            if (NewToken)
                *NewToken = Target;
            Target = NULL;
            Status = STATUS_SUCCESS;
        }

Exit:
        if (Target && Target != Token)
            NtClose(Target);
        return Status;
    }
}

extern "C"
NTSTATUS
WINAPI
PsmAdjustActivationTokenEx2(
    _In_ HANDLE Token,
    _In_ ULONG Flags,
    _In_ ULONG BackgroundType,
    _In_opt_ PCWSTR PackageFullName,
    _In_opt_ PCWSTR ApplicationUserModelId,
    _In_ PackageOrigin Origin,
    _In_opt_ const GUID *DynamicId,
    _In_opt_ PULONG64 HostId,
    _In_opt_ PCWSTR GroupId,
    _Out_opt_ PHANDLE NewToken)
{
    return AdjustToken(Token, Flags, BackgroundType, PackageFullName, ApplicationUserModelId,
                       Origin, DynamicId, HostId, GroupId, NewToken);
}

extern "C"
NTSTATUS
WINAPI
PsmAdjustActivationTokenEx(
    _In_ HANDLE Token,
    _In_ ULONG Flags,
    _In_ ULONG BackgroundType,
    _In_opt_ PCWSTR PackageFullName,
    _In_opt_ PCWSTR ApplicationUserModelId,
    _In_ PackageOrigin Origin,
    _In_opt_ const GUID *DynamicId,
    _In_opt_ PULONG64 HostId,
    _Out_opt_ PHANDLE NewToken)
{
    return AdjustToken(Token, Flags, BackgroundType, PackageFullName, ApplicationUserModelId,
                       Origin, DynamicId, HostId, NULL, NewToken);
}

extern "C"
NTSTATUS
WINAPI
PsmAdjustActivationTokenWithDynamicId(
    _In_ HANDLE Token,
    _In_ ULONG Flags,
    _In_ ULONG BackgroundType,
    _In_opt_ PCWSTR PackageFullName,
    _In_opt_ PCWSTR ApplicationUserModelId,
    _In_ PackageOrigin Origin,
    _In_opt_ const GUID *DynamicId,
    _Out_opt_ PHANDLE NewToken)
{
    return AdjustToken(Token, Flags, BackgroundType, PackageFullName, ApplicationUserModelId,
                       Origin, DynamicId, NULL, NULL, NewToken);
}

extern "C"
NTSTATUS
WINAPI
PsmAdjustActivationToken(
    _In_ HANDLE Token,
    _In_ ULONG Flags,
    _In_ ULONG BackgroundType,
    _In_opt_ PCWSTR PackageFullName,
    _In_opt_ PCWSTR ApplicationUserModelId,
    _In_ PackageOrigin Origin,
    _Out_opt_ PHANDLE NewToken)
{
    return AdjustToken(Token, Flags, BackgroundType, PackageFullName, ApplicationUserModelId,
                       Origin, NULL, NULL, NULL, NewToken);
}

extern "C"
NTSTATUS
WINAPI
PsmAdjustActivationTokenPkgClaim(
    _In_ HANDLE Token,
    _In_ ULONG Claims)
{
    TOKEN_SECURITY_ATTRIBUTE_OPERATION Operation = TOKEN_SECURITY_ATTRIBUTE_OPERATION_REPLACE;
    TOKEN_SECURITY_ATTRIBUTE_V1 Attribute;
    ULONG64 Package = 0;
    NTSTATUS Status;

    if (Claims & ~AC_CLAIM_ADJUST_MASK)
        return STATUS_INVALID_PARAMETER;

    Status = QueryPackageClaims(Token, NULL, NULL, NULL, NULL, NULL, &Package, NULL);
    if (!NT_SUCCESS(Status))
        return Status;

    Package |= Claims;
    FillAttribute(&Attribute, &PackageName, TOKEN_SECURITY_ATTRIBUTE_TYPE_UINT64, 0, 1, &Package);
    return SetAttributes(Token, &Attribute, &Operation, 1);
}

extern "C"
NTSTATUS
WINAPI
PsmQueryBackgroundActivationType(
    _In_ HANDLE Token,
    _Out_ PULONG BackgroundType)
{
    ULONG64 Value = 0;
    BOOLEAN Found;
    LONG Type = 1;
    NTSTATUS Status;

    if (Token == (HANDLE)(LONG_PTR)-4 && ProcessActivationType)
    {
        *BackgroundType = (ULONG)ProcessActivationType;
        return STATUS_SUCCESS;
    }

    Status = QueryQwordAttribute(Token, &BackgroundName, TRUE, &Value, &Found);
    if (Status != STATUS_SUCCESS && Status != STATUS_NOT_FOUND)
        return Status;
    if (Status == STATUS_SUCCESS && Found)
        Type = (LONG)Value;

    if (Token == (HANDLE)(LONG_PTR)-4)
        InterlockedCompareExchange(&ProcessActivationType, Type, 0);
    *BackgroundType = (ULONG)Type;
    return STATUS_SUCCESS;
}

extern "C"
NTSTATUS
WINAPI
PsmCreateBrokerToken(
    _In_ HANDLE ProcessToken,
    _In_ HANDLE BaseToken,
    _In_ ULONG BrokerType,
    _In_ ULONG Flags,
    _Out_ PHANDLE BrokerToken)
{
    WCHAR FullName[AC_FULL_NAME_BYTES / sizeof(WCHAR)];
    WCHAR Aumid[1 + AC_APP_ID_BYTES / sizeof(WCHAR)];
    SIZE_T FullNameSize = sizeof(FullName);
    SIZE_T AppIdSize = AC_APP_ID_BYTES;
    const GUID *DynamicId = NULL;
    ULONG64 Package = 0;
    HANDLE Token = NULL;
    ULONG Adjust;
    NTSTATUS Status;

    if (BrokerType > 1)
        return STATUS_INVALID_PARAMETER_3;
    if ((Flags & ~0xFUL) || (Flags & 0xC) == 0xC)
        return STATUS_INVALID_PARAMETER_4;
    if (!(Flags & 2) && !NtCurrentTeb()->IsImpersonating)
        return STATUS_NO_IMPERSONATION_TOKEN;

    Status = NtDuplicateToken(BaseToken, 0, NULL, FALSE, TokenPrimary, &Token);
    if (!NT_SUCCESS(Status))
        return Status;

    Aumid[0] = L'!';
    Status = QueryPackageClaims(ProcessToken, FullName, &FullNameSize, Aumid + 1, &AppIdSize,
                                NULL, &Package, NULL);
    if (Status == STATUS_NOT_FOUND)
    {
        /* An unpackaged caller gets a plain copy of the base token */
        *BrokerToken = Token;
        return STATUS_SUCCESS;
    }
    if (!NT_SUCCESS(Status))
        goto Fail;

    Adjust = (Flags & 1) ? 0 : (ULONG)Package;
    if (BrokerType == 1)
    {
        Adjust |= AC_ADJUST_DYNAMIC_ID;
        DynamicId = &BrokerDynamicId;
    }
    else
    {
        StringCbCopyW(Aumid + 1, AC_APP_ID_BYTES, AC_BROKER_APP_ID);
    }

    Adjust |= 0x40;
    if (Flags & 8)
        Adjust |= 0x100;
    else if (Flags & 4)
        Adjust |= 0x80;

    Status = AdjustToken(Token, Adjust | AC_ADJUST_IN_PLACE, 0, FullName, Aumid,
                         (PackageOrigin)(UCHAR)(Package >> 32), DynamicId, NULL, NULL, NULL);
    if (NT_SUCCESS(Status))
    {
        *BrokerToken = Token;
        return STATUS_SUCCESS;
    }

Fail:
    NtClose(Token);
    return Status;
}

extern "C"
NTSTATUS
WINAPI
PsmCreateMatchToken(
    _In_ HANDLE ProcessToken,
    _In_ HANDLE BaseToken,
    _In_ ULONG Flags,
    _Out_ PHANDLE MatchToken)
{
    WCHAR FullName[AC_FULL_NAME_BYTES / sizeof(WCHAR)];
    WCHAR Aumid[1 + AC_APP_ID_BYTES / sizeof(WCHAR)];
    SIZE_T FullNameSize = sizeof(FullName);
    SIZE_T AppIdSize = AC_APP_ID_BYTES;
    PULONG64 HostIdPointer;
    GUID DynamicIdBuffer;
    const GUID *DynamicId = NULL;
    ULONG64 Package = 0;
    ULONG64 HostId = (ULONG64)-1;
    ULONG BackgroundType = 0;
    HANDLE Token = NULL;
    BOOLEAN Found;
    ULONG Claims = 0;
    ULONG Adjust;
    NTSTATUS Status;

    if (Flags & ~0x3FUL)
        return STATUS_INVALID_PARAMETER_3;
    if (!(Flags & 2) && !NtCurrentTeb()->IsImpersonating)
        return STATUS_NO_IMPERSONATION_TOKEN;

    Status = NtDuplicateToken(BaseToken, 0, NULL, FALSE, TokenPrimary, &Token);
    if (!NT_SUCCESS(Status))
        return Status;

    RtlZeroMemory(&DynamicIdBuffer, sizeof(DynamicIdBuffer));
    Aumid[0] = L'!';
    Status = QueryPackageClaims(ProcessToken, FullName, &FullNameSize, Aumid + 1, &AppIdSize,
                                &DynamicIdBuffer, &Package, NULL);
    if (!(Flags & 1))
        Claims = (ULONG)Package;
    if (Status == STATUS_NOT_FOUND)
    {
        *MatchToken = Token;
        return STATUS_SUCCESS;
    }
    if (!NT_SUCCESS(Status))
        goto Fail;

    if (!IsNullGuid(&DynamicIdBuffer) && (Flags & 4))
    {
        Claims |= AC_ADJUST_DYNAMIC_ID;
        DynamicId = &DynamicIdBuffer;
    }

    Adjust = Claims;
    if (Flags & 8)
        Adjust |= 0x40;
    if (Flags & 0x20)
        Adjust |= 0x100;
    else if (Flags & 0x10)
        Adjust |= 0x80;

    HostIdPointer = &HostId;
    if (Flags & 4)
    {
        Status = PsmQueryBackgroundActivationType(ProcessToken, &BackgroundType);
        if (!NT_SUCCESS(Status))
            goto Fail;

        /* The match token takes the host of the process when it has one */
        Status = QueryQwordAttribute(ProcessToken, &HostIdName, FALSE, &HostId, &Found);
        if (NT_SUCCESS(Status) && !Found)
            Status = STATUS_NOT_FOUND;
        if (Status == STATUS_NOT_FOUND)
            HostIdPointer = NULL;
        else if (!NT_SUCCESS(Status))
            goto Fail;
    }

    Status = AdjustToken(Token, Adjust | AC_ADJUST_IN_PLACE, BackgroundType, FullName, Aumid,
                         (PackageOrigin)(UCHAR)(Package >> 32), DynamicId, HostIdPointer, NULL, NULL);
    if (NT_SUCCESS(Status))
    {
        *MatchToken = Token;
        return STATUS_SUCCESS;
    }

Fail:
    NtClose(Token);
    return Status;
}

/* ReactOS has no process state manager service, so the activation channel never opens */

extern "C"
NTSTATUS
WINAPI
PsmActivateApplicationByToken(
    _In_ ULONG Reason,
    _In_ HANDLE Token)
{
    UNREFERENCED_PARAMETER(Reason);
    UNREFERENCED_PARAMETER(Token);
    return STATUS_UNSUCCESSFUL;
}

extern "C"
NTSTATUS
WINAPI
PsmRegisterApplicationProcess(
    _In_ HANDLE Process,
    _In_ ULONG Flags)
{
    UNREFERENCED_PARAMETER(Process);
    UNREFERENCED_PARAMETER(Flags);
    return STATUS_UNSUCCESSFUL;
}

extern "C"
NTSTATUS
WINAPI
PsmRegisterDesktopProcess(
    _In_ HANDLE Process,
    _In_ ULONG Flags)
{
    UNREFERENCED_PARAMETER(Process);
    UNREFERENCED_PARAMETER(Flags);
    return STATUS_NOT_SUPPORTED;
}

extern "C"
NTSTATUS
WINAPI
PsmRegisterServiceProcess(
    _In_ HANDLE Process,
    _In_opt_ PVOID Key,
    _In_ ULONG KeySize,
    _In_opt_ PVOID Context,
    _In_opt_ PVOID Reserved,
    _In_ ULONG Flags)
{
    UNREFERENCED_PARAMETER(Process);
    UNREFERENCED_PARAMETER(Key);
    UNREFERENCED_PARAMETER(KeySize);
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(Reserved);
    UNREFERENCED_PARAMETER(Flags);
    return STATUS_UNSUCCESSFUL;
}

extern "C"
NTSTATUS
WINAPI
PsmRegisterDesktopProcessWithAppContainerToken(
    _In_ HANDLE Process,
    _In_ ULONG Flags,
    _In_ HANDLE AppContainerToken)
{
    UNREFERENCED_PARAMETER(Process);
    UNREFERENCED_PARAMETER(Flags);
    UNREFERENCED_PARAMETER(AppContainerToken);
    return STATUS_UNSUCCESSFUL;
}
