/*
 * PROJECT:     ReactOS AppModel Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Package identity of tokens, processes and the calling process
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "appcore.hpp"

namespace
{
    /* Full name, application id and family name of the package the token runs as */
    UNICODE_STRING SysAppIdAttribute = RTL_CONSTANT_STRING(L"WIN://SYSAPPID");

    /* Present on every token that carries package identity */
    UNICODE_STRING PackageAttribute = RTL_CONSTANT_STRING(L"WIN://PKG");

    LONG
    QueryAttribute(
        _In_ HANDLE Token,
        _In_ PUNICODE_STRING Name,
        _Outptr_ PTOKEN_SECURITY_ATTRIBUTES_INFORMATION *Information)
    {
        PTOKEN_SECURITY_ATTRIBUTES_INFORMATION Buffer = nullptr;
        ULONG Length = 0;
        NTSTATUS Status;

        *Information = nullptr;
        for (;;)
        {
            Status = NtQuerySecurityAttributesToken(Token, Name, 1, Buffer, Length, &Length);
            if (Status != STATUS_BUFFER_TOO_SMALL || !Length)
                break;
            AcFree(Buffer);
            Buffer = (PTOKEN_SECURITY_ATTRIBUTES_INFORMATION)AcAlloc(Length);
            if (!Buffer)
                return ERROR_OUTOFMEMORY;
        }

        if (Status == STATUS_NOT_FOUND || (NT_SUCCESS(Status) && (!Buffer || !Buffer->AttributeCount)))
        {
            AcFree(Buffer);
            return ERROR_NOT_FOUND;
        }
        if (!NT_SUCCESS(Status))
        {
            AcFree(Buffer);
            return (LONG)RtlNtStatusToDosError(Status);
        }
        *Information = Buffer;
        return ERROR_SUCCESS;
    }

    LONG
    OpenProcessTokenForQuery(
        _In_ HANDLE Process,
        _Out_ PHANDLE Token)
    {
        NTSTATUS Status = NtOpenProcessToken(Process, TOKEN_QUERY, Token);
        return NT_SUCCESS(Status) ? ERROR_SUCCESS : (LONG)RtlNtStatusToDosError(Status);
    }

    LONG
    ReadProcessIdentity(
        _In_ HANDLE Process,
        _In_ BOOLEAN RequirePackage,
        _Out_ PAC_TOKEN_IDENTITY Identity)
    {
        HANDLE Token;
        LONG Status;

        RtlZeroMemory(Identity, sizeof(*Identity));
        Status = OpenProcessTokenForQuery(Process, &Token);
        if (Status != ERROR_SUCCESS)
            return Status;
        Status = AcReadTokenIdentity(Token, RequirePackage, Identity);
        NtClose(Token);
        return Status;
    }

    /* The family name is the package name and the publisher id of the full name */
    ULONG
    FamilyNameParts(
        _In_ PCUNICODE_STRING FullName,
        _Out_ PCWCH *PublisherId)
    {
        ULONG Length = FullName->Length / sizeof(WCHAR);
        ULONG Name = 0;

        while (Name < Length && FullName->Buffer[Name] != L'_')
            Name++;
        *PublisherId = FullName->Buffer + (Length >= PACKAGE_PUBLISHERID_MAX_LENGTH ? Length - PACKAGE_PUBLISHERID_MAX_LENGTH : 0);
        return Name;
    }

    VOID
    WriteFamilyName(
        _In_ PCUNICODE_STRING FullName,
        _Out_writes_(PACKAGE_FAMILY_NAME_MAX_LENGTH + 1) PWSTR Out)
    {
        PCWCH PublisherId;
        ULONG Name = FamilyNameParts(FullName, &PublisherId);

        RtlCopyMemory(Out, FullName->Buffer, Name * sizeof(WCHAR));
        Out[Name] = L'_';
        RtlCopyMemory(Out + Name + 1, PublisherId, PACKAGE_PUBLISHERID_MAX_LENGTH * sizeof(WCHAR));
        Out[Name + 1 + PACKAGE_PUBLISHERID_MAX_LENGTH] = UNICODE_NULL;
    }

    UINT32
    FamilyNameLength(
        _In_ PCUNICODE_STRING FullName)
    {
        PCWCH PublisherId;
        return FamilyNameParts(FullName, &PublisherId) + 1 + PACKAGE_PUBLISHERID_MAX_LENGTH;
    }

    LONG
    CopyFullName(
        _In_ PCUNICODE_STRING FullName,
        _Inout_ UINT32 *Length,
        _Out_writes_opt_(*Length) PWSTR Out)
    {
        UINT32 Needed = FullName->Length / sizeof(WCHAR) + 1;
        LONG Status = ERROR_INSUFFICIENT_BUFFER;

        if (*Length >= Needed)
        {
            RtlCopyMemory(Out, FullName->Buffer, FullName->Length);
            Out[Needed - 1] = UNICODE_NULL;
            Status = ERROR_SUCCESS;
        }
        *Length = Needed;
        return Status;
    }

    LONG
    CopyFamilyName(
        _In_ PCUNICODE_STRING FullName,
        _Inout_ UINT32 *Length,
        _Out_writes_opt_(*Length) PWSTR Out)
    {
        UINT32 Needed = FamilyNameLength(FullName) + 1;
        LONG Status = ERROR_INSUFFICIENT_BUFFER;

        if (*Length >= Needed)
        {
            WriteFamilyName(FullName, Out);
            Status = ERROR_SUCCESS;
        }
        *Length = Needed;
        return Status;
    }

    /* Family!Application; the family part is written as soon as it fits */
    LONG
    CopyAumid(
        _In_ const AC_TOKEN_IDENTITY *Identity,
        _Inout_ UINT32 *Length,
        _Out_writes_opt_(*Length) PWSTR Out)
    {
        UINT32 Family = FamilyNameLength(Identity->FullName);
        UINT32 Application = Identity->ApplicationId ? Identity->ApplicationId->Length / sizeof(WCHAR) : 0;
        UINT32 Needed = Family + 1 + Application + 1;

        if (*Length >= Family + 1)
            WriteFamilyName(Identity->FullName, Out);
        if (*Length < Needed)
        {
            *Length = Needed;
            return ERROR_INSUFFICIENT_BUFFER;
        }

        Out[Family] = L'!';
        if (Application)
            RtlCopyMemory(Out + Family + 1, Identity->ApplicationId->Buffer, Application * sizeof(WCHAR));
        Out[Needed - 1] = UNICODE_NULL;
        *Length = Needed;
        return ERROR_SUCCESS;
    }

    LONG
    PackageError(
        _In_ LONG Status)
    {
        return (Status == ERROR_NOT_FOUND) ? APPMODEL_ERROR_NO_PACKAGE : Status;
    }

    LONG
    ApplicationError(
        _In_ LONG Status)
    {
        return (Status == ERROR_NOT_FOUND) ? APPMODEL_ERROR_NO_APPLICATION : Status;
    }

    /* The package of the calling process; fixed for its lifetime, read once */
    struct CURRENT_PACKAGE
    {
        PWSTR FullName;
        UNICODE_STRING FullNameString;
        PACKAGE_INFO_REFERENCE Graph;
        PBYTE PackageId;
        UINT32 PackageIdSize;
    };

    CURRENT_PACKAGE Current;
    INIT_ONCE CurrentOnce = INIT_ONCE_STATIC_INIT;
    INIT_ONCE CurrentGraphOnce = INIT_ONCE_STATIC_INIT;

    BOOL
    CALLBACK
    LoadCurrentPackage(
        _Inout_ PINIT_ONCE InitOnce,
        _Inout_opt_ PVOID Parameter,
        _Outptr_opt_result_maybenull_ PVOID *Context)
    {
        AC_TOKEN_IDENTITY Identity;

        UNREFERENCED_PARAMETER(InitOnce);
        UNREFERENCED_PARAMETER(Parameter);
        UNREFERENCED_PARAMETER(Context);

        if (ReadProcessIdentity(NtCurrentProcess(), TRUE, &Identity) != ERROR_SUCCESS)
            return TRUE;
        Current.FullName = AcDuplicateString(Identity.FullName->Buffer, Identity.FullName->Length / sizeof(WCHAR));
        AcFreeTokenIdentity(&Identity);
        if (Current.FullName)
            RtlInitUnicodeString(&Current.FullNameString, Current.FullName);
        return TRUE;
    }

    BOOL
    CALLBACK
    LoadCurrentGraph(
        _Inout_ PINIT_ONCE InitOnce,
        _Inout_opt_ PVOID Parameter,
        _Outptr_opt_result_maybenull_ PVOID *Context)
    {
        UINT32 Size = 0;

        UNREFERENCED_PARAMETER(InitOnce);
        UNREFERENCED_PARAMETER(Parameter);
        UNREFERENCED_PARAMETER(Context);

        if (AcOpenPackageGraph(nullptr, Current.FullName, &Current.Graph) != ERROR_SUCCESS)
            Current.Graph = nullptr;

        /* The full PACKAGE_ID when the store knows the package, the one in the name otherwise */
        if (AcFullPackageId(Current.FullName, &Size, nullptr) != ERROR_INSUFFICIENT_BUFFER)
        {
            Size = 0;
            if (PackageIdFromFullName(Current.FullName, 0, &Size, nullptr) != ERROR_INSUFFICIENT_BUFFER)
                return TRUE;
            Current.PackageId = (PBYTE)AcAlloc(Size);
            if (Current.PackageId && PackageIdFromFullName(Current.FullName, 0, &Size, Current.PackageId) == ERROR_SUCCESS)
                Current.PackageIdSize = Size;
            return TRUE;
        }
        Current.PackageId = (PBYTE)AcAlloc(Size);
        if (Current.PackageId && AcFullPackageId(Current.FullName, &Size, Current.PackageId) == ERROR_SUCCESS)
            Current.PackageIdSize = Size;
        return TRUE;
    }

    const CURRENT_PACKAGE *
    CurrentPackage(
        _In_ BOOLEAN NeedGraph)
    {
        InitOnceExecuteOnce(&CurrentOnce, LoadCurrentPackage, nullptr, nullptr);
        if (!Current.FullName)
            return nullptr;
        if (NeedGraph)
            InitOnceExecuteOnce(&CurrentGraphOnce, LoadCurrentGraph, nullptr, nullptr);
        return &Current;
    }

    /* Rebases the pointers of a PACKAGE_ID copied from Source to Target */
    PWSTR
    Rebase(
        _In_opt_ PWSTR Field,
        _In_ const BYTE *Source,
        _In_ BYTE *Target)
    {
        return Field ? (PWSTR)(Target + ((const BYTE *)Field - Source)) : nullptr;
    }
}

const AC_PACKAGE_GRAPH *
AcCurrentPackageGraph(VOID)
{
    const CURRENT_PACKAGE *Package = CurrentPackage(TRUE);

    return Package ? (const AC_PACKAGE_GRAPH *)Package->Graph : nullptr;
}

LONG
AcReadTokenIdentity(
    _In_ HANDLE Token,
    _In_ BOOLEAN RequirePackage,
    _Out_ PAC_TOKEN_IDENTITY Identity)
{
    PTOKEN_SECURITY_ATTRIBUTES_INFORMATION SysAppId;
    PTOKEN_SECURITY_ATTRIBUTES_INFORMATION Package;
    PTOKEN_SECURITY_ATTRIBUTE_V1 Attribute;
    LONG Status;

    RtlZeroMemory(Identity, sizeof(*Identity));
    Status = QueryAttribute(Token, &SysAppIdAttribute, &SysAppId);
    if (Status != ERROR_SUCCESS)
        return Status;

    Attribute = SysAppId->Attribute.pAttributeV1;
    if (Attribute->ValueType != TOKEN_SECURITY_ATTRIBUTE_TYPE_STRING || !Attribute->ValueCount)
    {
        AcFree(SysAppId);
        return ERROR_NOT_FOUND;
    }

    if (RequirePackage)
    {
        Status = QueryAttribute(Token, &PackageAttribute, &Package);
        if (Status != ERROR_SUCCESS)
        {
            AcFree(SysAppId);
            return Status;
        }
        AcFree(Package);
    }

    Identity->Buffer = SysAppId;
    Identity->FullName = &Attribute->Values.pString[0];
    Identity->ApplicationId = (Attribute->ValueCount > 1) ? &Attribute->Values.pString[1] : nullptr;
    return ERROR_SUCCESS;
}

VOID
AcFreeTokenIdentity(
    _Inout_ PAC_TOKEN_IDENTITY Identity)
{
    AcFree(Identity->Buffer);
    RtlZeroMemory(Identity, sizeof(*Identity));
}

extern "C"
LONG
WINAPI
GetPackageFullNameFromToken(
    _In_ HANDLE token,
    _Inout_ UINT32 *packageFullNameLength,
    _Out_writes_opt_(*packageFullNameLength) PWSTR packageFullName)
{
    AC_TOKEN_IDENTITY Identity;
    LONG Status;

    if (!token || !packageFullNameLength || (*packageFullNameLength && !packageFullName))
        return ERROR_INVALID_PARAMETER;
    Status = AcReadTokenIdentity(token, TRUE, &Identity);
    if (Status != ERROR_SUCCESS)
        return PackageError(Status);
    Status = CopyFullName(Identity.FullName, packageFullNameLength, packageFullName);
    AcFreeTokenIdentity(&Identity);
    return Status;
}

extern "C"
LONG
WINAPI
GetPackageFamilyNameFromToken(
    _In_ HANDLE token,
    _Inout_ UINT32 *packageFamilyNameLength,
    _Out_writes_opt_(*packageFamilyNameLength) PWSTR packageFamilyName)
{
    AC_TOKEN_IDENTITY Identity;
    LONG Status;

    if (!token || !packageFamilyNameLength || (*packageFamilyNameLength && !packageFamilyName))
        return ERROR_INVALID_PARAMETER;
    Status = AcReadTokenIdentity(token, TRUE, &Identity);
    if (Status != ERROR_SUCCESS)
        return PackageError(Status);
    Status = CopyFamilyName(Identity.FullName, packageFamilyNameLength, packageFamilyName);
    AcFreeTokenIdentity(&Identity);
    return Status;
}

extern "C"
LONG
WINAPI
GetApplicationUserModelIdFromToken(
    _In_ HANDLE token,
    _Inout_ UINT32 *applicationUserModelIdLength,
    _Out_writes_opt_(*applicationUserModelIdLength) PWSTR applicationUserModelId)
{
    AC_TOKEN_IDENTITY Identity;
    LONG Status;

    if (!token || !applicationUserModelIdLength || (*applicationUserModelIdLength && !applicationUserModelId))
        return ERROR_INVALID_PARAMETER;
    Status = AcReadTokenIdentity(token, FALSE, &Identity);
    if (Status != ERROR_SUCCESS)
        return ApplicationError(Status);
    Status = CopyAumid(&Identity, applicationUserModelIdLength, applicationUserModelId);
    AcFreeTokenIdentity(&Identity);
    return Status;
}

extern "C"
LONG
WINAPI
GetPackageFullName(
    _In_ HANDLE hProcess,
    _Inout_ UINT32 *packageFullNameLength,
    _Out_writes_opt_(*packageFullNameLength) PWSTR packageFullName)
{
    AC_TOKEN_IDENTITY Identity;
    LONG Status;

    if (!hProcess || !packageFullNameLength || (*packageFullNameLength && !packageFullName))
        return ERROR_INVALID_PARAMETER;
    Status = ReadProcessIdentity(hProcess, TRUE, &Identity);
    if (Status != ERROR_SUCCESS)
        return PackageError(Status);
    Status = CopyFullName(Identity.FullName, packageFullNameLength, packageFullName);
    AcFreeTokenIdentity(&Identity);
    return Status;
}

extern "C"
LONG
WINAPI
GetPackageFamilyName(
    _In_ HANDLE hProcess,
    _Inout_ UINT32 *packageFamilyNameLength,
    _Out_writes_opt_(*packageFamilyNameLength) PWSTR packageFamilyName)
{
    AC_TOKEN_IDENTITY Identity;
    LONG Status;

    if (!hProcess || !packageFamilyNameLength || (*packageFamilyNameLength && !packageFamilyName))
        return ERROR_INVALID_PARAMETER;
    Status = ReadProcessIdentity(hProcess, TRUE, &Identity);
    if (Status != ERROR_SUCCESS)
        return PackageError(Status);
    Status = CopyFamilyName(Identity.FullName, packageFamilyNameLength, packageFamilyName);
    AcFreeTokenIdentity(&Identity);
    return Status;
}

extern "C"
LONG
WINAPI
GetApplicationUserModelId(
    _In_ HANDLE hProcess,
    _Inout_ UINT32 *applicationUserModelIdLength,
    _Out_writes_opt_(*applicationUserModelIdLength) PWSTR applicationUserModelId)
{
    AC_TOKEN_IDENTITY Identity;
    LONG Status;

    if (!hProcess || !applicationUserModelIdLength || (*applicationUserModelIdLength && !applicationUserModelId))
        return ERROR_INVALID_PARAMETER;
    Status = ReadProcessIdentity(hProcess, FALSE, &Identity);
    if (Status != ERROR_SUCCESS)
        return ApplicationError(Status);
    Status = CopyAumid(&Identity, applicationUserModelIdLength, applicationUserModelId);
    AcFreeTokenIdentity(&Identity);
    return Status;
}

extern "C"
LONG
WINAPI
GetPackageId(
    _In_ HANDLE hProcess,
    _Inout_ UINT32 *bufferLength,
    _Out_writes_bytes_opt_(*bufferLength) BYTE *buffer)
{
    WCHAR FullName[PACKAGE_FULL_NAME_MAX_LENGTH + 1];
    AC_TOKEN_IDENTITY Identity;
    ULONG Length;
    LONG Status;

    if (!hProcess || !bufferLength || (*bufferLength && !buffer))
        return ERROR_INVALID_PARAMETER;
    Status = ReadProcessIdentity(hProcess, TRUE, &Identity);
    if (Status != ERROR_SUCCESS)
        return PackageError(Status);

    Length = Identity.FullName->Length / sizeof(WCHAR);
    if (Length + 1 > RTL_NUMBER_OF(FullName))
    {
        AcFreeTokenIdentity(&Identity);
        return ERROR_INSUFFICIENT_BUFFER;
    }
    RtlCopyMemory(FullName, Identity.FullName->Buffer, Length * sizeof(WCHAR));
    FullName[Length] = UNICODE_NULL;
    AcFreeTokenIdentity(&Identity);
    return AcFullPackageId(FullName, bufferLength, buffer);
}

extern "C"
LONG
WINAPI
GetCurrentPackageFullName(
    _Inout_ UINT32 *packageFullNameLength,
    _Out_writes_opt_(*packageFullNameLength) PWSTR packageFullName)
{
    const CURRENT_PACKAGE *Package;

    if (!packageFullNameLength || (*packageFullNameLength && !packageFullName))
        return ERROR_INVALID_PARAMETER;
    Package = CurrentPackage(FALSE);
    if (!Package)
        return APPMODEL_ERROR_NO_PACKAGE;
    return CopyFullName(&Package->FullNameString, packageFullNameLength, packageFullName);
}

extern "C"
LONG
WINAPI
GetCurrentPackageFamilyName(
    _Inout_ UINT32 *packageFamilyNameLength,
    _Out_writes_opt_(*packageFamilyNameLength) PWSTR packageFamilyName)
{
    const CURRENT_PACKAGE *Package;

    if (!packageFamilyNameLength || (*packageFamilyNameLength && !packageFamilyName))
        return ERROR_INVALID_PARAMETER;
    Package = CurrentPackage(FALSE);
    if (!Package)
        return APPMODEL_ERROR_NO_PACKAGE;
    return CopyFamilyName(&Package->FullNameString, packageFamilyNameLength, packageFamilyName);
}

extern "C"
LONG
WINAPI
GetCurrentPackageId(
    _Inout_ UINT32 *bufferLength,
    _Out_writes_bytes_opt_(*bufferLength) BYTE *buffer)
{
    const CURRENT_PACKAGE *Package;
    const PACKAGE_ID *Source;
    PACKAGE_ID *Target;
    UINT32 Available;

    if (!bufferLength || (*bufferLength && !buffer))
        return ERROR_INVALID_PARAMETER;
    Package = CurrentPackage(TRUE);
    if (!Package || !Package->PackageIdSize)
        return APPMODEL_ERROR_NO_PACKAGE;

    Available = *bufferLength;
    *bufferLength = Package->PackageIdSize;
    if (Available < Package->PackageIdSize)
        return ERROR_INSUFFICIENT_BUFFER;

    RtlCopyMemory(buffer, Package->PackageId, Package->PackageIdSize);
    Source = (const PACKAGE_ID *)Package->PackageId;
    Target = (PACKAGE_ID *)buffer;
    Target->name = Rebase(Source->name, Package->PackageId, buffer);
    Target->publisher = Rebase(Source->publisher, Package->PackageId, buffer);
    Target->resourceId = Rebase(Source->resourceId, Package->PackageId, buffer);
    Target->publisherId = Rebase(Source->publisherId, Package->PackageId, buffer);
    return ERROR_SUCCESS;
}

extern "C"
LONG
WINAPI
GetCurrentApplicationUserModelId(
    _Inout_ UINT32 *applicationUserModelIdLength,
    _Out_writes_opt_(*applicationUserModelIdLength) PWSTR applicationUserModelId)
{
    return GetApplicationUserModelId(NtCurrentProcess(), applicationUserModelIdLength, applicationUserModelId);
}

extern "C"
LONG
WINAPI
GetCurrentPackagePath2(
    _In_ PackagePathType packagePathType,
    _Inout_ UINT32 *pathLength,
    _Out_writes_opt_(*pathLength) PWSTR path)
{
    const CURRENT_PACKAGE *Package;

    if (!pathLength || (*pathLength && !path))
        return ERROR_INVALID_PARAMETER;
    Package = CurrentPackage(FALSE);
    if (!Package)
        return APPMODEL_ERROR_NO_PACKAGE;
    return AcStagedPackagePath(Package->FullName, FALSE, packagePathType, pathLength, path);
}

extern "C"
LONG
WINAPI
GetCurrentPackagePath(
    _Inout_ UINT32 *pathLength,
    _Out_writes_opt_(*pathLength) PWSTR path)
{
    return GetCurrentPackagePath2(PackagePathType_Install, pathLength, path);
}

namespace
{
    /* The calling process only sees its static graph unless dynamic entries are asked for */
    UINT32
    CurrentGraphFlags(
        _In_ UINT32 Flags)
    {
        return (Flags & PACKAGE_FILTER_DYNAMIC) ? Flags : (Flags | PACKAGE_FILTER_STATIC);
    }
}

VOID
AcReplaceCurrentPackageGraph(
    _In_ PACKAGE_INFO_REFERENCE Reference)
{
    /* Readers may still hold the old graph, so it stays allocated */
    (VOID)CurrentPackage(TRUE);
    InterlockedExchangePointer((PVOID *)&Current.Graph, Reference);
}

extern "C"
LONG
WINAPI
GetCurrentPackageInfo(
    _In_ const UINT32 flags,
    _Inout_ UINT32 *bufferLength,
    _Out_writes_bytes_opt_(*bufferLength) BYTE *buffer,
    _Out_opt_ UINT32 *count)
{
    HRESULT Result = GetCurrentPackageInfo3(CurrentGraphFlags(flags), PackagePathType_Install, bufferLength, buffer, count);

    return AC_WIN32_FROM_HRESULT(Result);
}

extern "C"
LONG
WINAPI
GetCurrentPackageInfo2(
    _In_ const UINT32 flags,
    _In_ PackagePathType packagePathType,
    _Inout_ UINT32 *bufferLength,
    _Out_writes_bytes_opt_(*bufferLength) BYTE *buffer,
    _Out_opt_ UINT32 *count)
{
    HRESULT Result = GetCurrentPackageInfo3(CurrentGraphFlags(flags), (UINT32)packagePathType, bufferLength, buffer, count);

    return AC_WIN32_FROM_HRESULT(Result);
}
