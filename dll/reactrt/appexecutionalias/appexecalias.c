/*
 * PROJECT:     ReactOS AppModel
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Reading app execution aliases and getting the tokens they start with
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include <stdlib.h>
#include <string.h>

#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <winioctl.h>
#include <appmodel.h>
#include <rpc.h>
#undef WIN32_NO_STATUS
#include <ntstatus.h>

#include <reactos/appexecalias.h>
#include "appxalias_c.h"

/* Layout of the link data every desktop alias uses: family, AUMID, executable, type */
#define ALIAS_LINK_VERSION 3

/* Tag, data length and a reserved word come before reparse data */
#define ALIAS_REPARSE_HEADER 8
#define ALIAS_MAX_DATA (16 * 1024 - ALIAS_REPARSE_HEADER)

/* An open alias: its link data, with the strings pointing into it */
typedef struct _ALIAS_DATA
{
    PBYTE Data;
    PCWSTR FamilyName;
    PCWSTR ApplicationUserModelId;
    PCWSTR Executable;
    ULONG ApplicationType;
    HANDLE Token;
} ALIAS_DATA, *PALIAS_DATA;

void __RPC_FAR * __RPC_USER
MIDL_user_allocate(
    _In_ SIZE_T Size)
{
    return malloc(Size);
}

void __RPC_USER
MIDL_user_free(
    _In_opt_ void __RPC_FAR *Pointer)
{
    free(Pointer);
}

/* What the host returns for a failure: the Win32 code in an NTSTATUS */
static
NTSTATUS
AliasStatusFromResult(
    _In_ HRESULT Result)
{
    if (SUCCEEDED(Result))
        return STATUS_SUCCESS;
    if (!(Result & 0xFFFF))
        return STATUS_UNSUCCESSFUL;
    return (NTSTATUS)(0xC0070000 | (Result & 0xFFFF));
}

/* Copies Text out with the usual length protocol: the length always comes back, NUL included */
static
HRESULT
AliasCopyOut(
    _In_ PCWSTR Text,
    _Out_writes_opt_(*Length) PWSTR Buffer,
    _Inout_ PUINT32 Length)
{
    UINT32 Room = *Length;
    SIZE_T Needed = wcslen(Text) + 1;

    *Length = (UINT32)Needed;
    if (!Buffer || Room < Needed)
        return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
    memcpy(Buffer, Text, Needed * sizeof(WCHAR));
    return S_OK;
}

/* Reads the link data of an alias, from its reparse point or from a launcher copy's trailer */
static
HRESULT
AliasReadLink(
    _In_ PCWSTR Path,
    _Outptr_result_bytebuffer_(*Size) PBYTE *Data,
    _Out_ PULONG Size)
{
    APPEXEC_LAUNCHER_TRAILER Trailer;
    LARGE_INTEGER FileSize, Offset;
    PBYTE Buffer;
    DWORD Returned;
    HRESULT Result = HRESULT_FROM_WIN32(ERROR_NOT_A_REPARSE_POINT);
    HANDLE File;

    *Data = NULL;
    *Size = 0;
    Buffer = malloc(ALIAS_REPARSE_HEADER + ALIAS_MAX_DATA);
    if (!Buffer)
        return E_OUTOFMEMORY;

    File = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                       FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (File == INVALID_HANDLE_VALUE)
    {
        Result = HRESULT_FROM_WIN32(GetLastError());
        free(Buffer);
        return Result;
    }

    if (DeviceIoControl(File, FSCTL_GET_REPARSE_POINT, NULL, 0, Buffer, ALIAS_REPARSE_HEADER + ALIAS_MAX_DATA,
                        &Returned, NULL))
    {
        ULONG Tag = *(PULONG)Buffer;
        USHORT Length = *(PUSHORT)(Buffer + 4);

        if (Tag == IO_REPARSE_TAG_APPEXECLINK && Returned >= ALIAS_REPARSE_HEADER + (ULONG)Length)
        {
            memmove(Buffer, Buffer + ALIAS_REPARSE_HEADER, Length);
            *Size = Length;
            Result = S_OK;
        }
    }
    else if (GetFileSizeEx(File, &FileSize) && FileSize.QuadPart > (LONGLONG)sizeof(Trailer))
    {
        Offset.QuadPart = FileSize.QuadPart - sizeof(Trailer);
        if (SetFilePointerEx(File, Offset, NULL, FILE_BEGIN) &&
            ReadFile(File, &Trailer, sizeof(Trailer), &Returned, NULL) && Returned == sizeof(Trailer) &&
            !memcmp(Trailer.Magic, APPEXEC_LAUNCHER_MAGIC, sizeof(Trailer.Magic)) &&
            Trailer.Tag == IO_REPARSE_TAG_APPEXECLINK && Trailer.Length <= ALIAS_MAX_DATA &&
            Trailer.Length <= Offset.QuadPart)
        {
            Offset.QuadPart -= Trailer.Length;
            if (SetFilePointerEx(File, Offset, NULL, FILE_BEGIN) &&
                ReadFile(File, Buffer, Trailer.Length, &Returned, NULL) && Returned == Trailer.Length)
            {
                *Size = Trailer.Length;
                Result = S_OK;
            }
        }
    }
    CloseHandle(File);

    if (FAILED(Result))
        free(Buffer);
    else
        *Data = Buffer;
    return Result;
}

/* Next NUL terminated string of the link data, or NULL past its end */
static
PCWSTR
AliasNextString(
    _In_ PBYTE Data,
    _In_ ULONG Size,
    _Inout_ PULONG Offset)
{
    PCWSTR Text = (PCWSTR)(Data + *Offset);
    SIZE_T Room;
    SIZE_T Length;

    if (*Offset >= Size)
        return NULL;
    Room = (Size - *Offset) / sizeof(WCHAR);
    Length = wcsnlen(Text, Room);
    if (Length == Room)
        return NULL;
    *Offset += (ULONG)((Length + 1) * sizeof(WCHAR));
    return Text;
}

static
HRESULT
AliasParse(
    _In_ PBYTE Data,
    _In_ ULONG Size,
    _Inout_ PALIAS_DATA Alias)
{
    ULONG Offset = sizeof(ULONG);
    PCWSTR Type;
    PWSTR End;

    if (Size < sizeof(ULONG) || *(PULONG)Data != ALIAS_LINK_VERSION || (Size & 1))
        return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);

    Alias->FamilyName = AliasNextString(Data, Size, &Offset);
    Alias->ApplicationUserModelId = AliasNextString(Data, Size, &Offset);
    Alias->Executable = AliasNextString(Data, Size, &Offset);
    Type = AliasNextString(Data, Size, &Offset);
    if (!Alias->FamilyName || !Alias->ApplicationUserModelId || !Alias->Executable || !Type ||
        !*Alias->FamilyName || !*Alias->Executable)
    {
        return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
    }
    Alias->ApplicationType = wcstoul(Type, &End, 10);
    return (End == Type) ? HRESULT_FROM_WIN32(ERROR_INVALID_DATA) : S_OK;
}

/* The package of a family registered for the user of Token, the caller's when there is none */
static
HRESULT
AliasFindFullName(
    _In_ PCWSTR FamilyName,
    _In_opt_ HANDLE Token,
    _Outptr_ PWSTR *FullName)
{
    HANDLE Previous = NULL;
    PWSTR *Names = NULL;
    PWSTR Buffer = NULL;
    UINT32 Count = 0;
    UINT32 Length = 0;
    BOOL Impersonating = FALSE;
    LONG Error;

    *FullName = NULL;
    if (Token)
    {
        if (!OpenThreadToken(GetCurrentThread(), TOKEN_IMPERSONATE, TRUE, &Previous))
            Previous = NULL;
        if (!ImpersonateLoggedOnUser(Token))
        {
            Error = GetLastError();
            if (Previous)
                CloseHandle(Previous);
            return HRESULT_FROM_WIN32(Error);
        }
        Impersonating = TRUE;
    }

    Error = GetPackagesByPackageFamily(FamilyName, &Count, NULL, &Length, NULL);
    if (Error == ERROR_INSUFFICIENT_BUFFER && Count && Length)
    {
        Names = malloc(Count * sizeof(*Names));
        Buffer = malloc(Length * sizeof(WCHAR));
        if (Names && Buffer)
            Error = GetPackagesByPackageFamily(FamilyName, &Count, Names, &Length, Buffer);
        else
            Error = ERROR_OUTOFMEMORY;
    }
    else if (Error == ERROR_SUCCESS)
    {
        Error = APPMODEL_ERROR_NO_PACKAGE;
    }

    if (Error == ERROR_SUCCESS && Count)
    {
        *FullName = _wcsdup(Names[0]);
        if (!*FullName)
            Error = ERROR_OUTOFMEMORY;
    }
    else if (Error == ERROR_SUCCESS)
    {
        Error = APPMODEL_ERROR_NO_PACKAGE;
    }
    free(Names);
    free(Buffer);

    if (Impersonating)
    {
        if (!SetThreadToken(NULL, Previous))
            RevertToSelf();
        if (Previous)
            CloseHandle(Previous);
    }
    return HRESULT_FROM_WIN32(Error);
}

/* Asks DcomLaunch for the token the alias's application starts with */
static
HRESULT
AliasRequestToken(
    _In_ PCWSTR Path,
    _In_opt_ HANDLE UserToken,
    _Out_ PHANDLE Token,
    _Outptr_ PWSTR *FullName)
{
    RPC_WSTR StringBinding = NULL;
    RPC_BINDING_HANDLE Binding = NULL;
    ULONGLONG Remote = 0;
    PWSTR Name = NULL;
    RPC_STATUS RpcStatus;
    HRESULT Result;

    *Token = NULL;
    *FullName = NULL;
    RpcStatus = RpcStringBindingComposeW(NULL, (RPC_WSTR)AX_ALIAS_PROTSEQ, NULL, (RPC_WSTR)AX_ALIAS_ENDPOINT, NULL,
                                         &StringBinding);
    if (RpcStatus == RPC_S_OK)
    {
        RpcStatus = RpcBindingFromStringBindingW(StringBinding, &Binding);
        RpcStringFreeW(&StringBinding);
    }
    if (RpcStatus != RPC_S_OK)
        return HRESULT_FROM_WIN32(RpcStatus);

    RpcTryExcept
    {
        Result = AxGetAliasActivationToken(Binding, (WCHAR *)Path, (ULONGLONG)(ULONG_PTR)UserToken, &Remote, &Name);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        Result = HRESULT_FROM_WIN32(RpcExceptionCode());
    }
    RpcEndExcept;
    RpcBindingFree(&Binding);

    if (SUCCEEDED(Result) && (!Remote || !Name))
        Result = E_UNEXPECTED;
    if (FAILED(Result))
    {
        if (Remote)
            CloseHandle((HANDLE)(ULONG_PTR)Remote);
        MIDL_user_free(Name);
        return Result;
    }
    *Token = (HANDLE)(ULONG_PTR)Remote;
    *FullName = Name;
    return S_OK;
}

static
VOID
AliasClose(
    _In_ PALIAS_DATA Alias)
{
    if (Alias->Token)
        CloseHandle(Alias->Token);
    free(Alias->Data);
    free(Alias);
}

HRESULT
WINAPI
OpenAppExecutionAliasForUserEx(
    _In_ PCWSTR Path,
    _In_opt_ HANDLE Token,
    _Outptr_result_maybenull_ PVOID *Alias)
{
    PALIAS_DATA Opened;
    ULONG Size;
    HRESULT Result;

    if (!Alias)
        return E_POINTER;
    *Alias = NULL;
    if (!Path)
        return E_INVALIDARG;

    Opened = calloc(1, sizeof(*Opened));
    if (!Opened)
        return E_OUTOFMEMORY;
    Result = AliasReadLink(Path, &Opened->Data, &Size);
    if (SUCCEEDED(Result))
        Result = AliasParse(Opened->Data, Size, Opened);
    if (SUCCEEDED(Result) && Token &&
        !DuplicateHandle(GetCurrentProcess(), Token, GetCurrentProcess(), &Opened->Token, 0, FALSE,
                         DUPLICATE_SAME_ACCESS))
    {
        Opened->Token = NULL;
        Result = HRESULT_FROM_WIN32(GetLastError());
    }
    if (FAILED(Result))
    {
        AliasClose(Opened);
        return Result;
    }
    *Alias = Opened;
    return S_OK;
}

VOID
WINAPI
CloseAppExecutionAliasEx(
    _In_opt_ PVOID Alias)
{
    if (Alias)
        AliasClose(Alias);
}

HRESULT
WINAPI
GetAppExecutionAliasApplicationType(
    _In_ PVOID Alias,
    _Out_ PULONG Type)
{
    *Type = ((PALIAS_DATA)Alias)->ApplicationType;
    return S_OK;
}

HRESULT
WINAPI
GetAppExecutionAliasApplicationUserModelIdEx(
    _In_ PVOID Alias,
    _Out_writes_opt_(*Length) PWSTR Buffer,
    _Inout_ PUINT32 Length)
{
    return AliasCopyOut(((PALIAS_DATA)Alias)->ApplicationUserModelId, Buffer, Length);
}

HRESULT
WINAPI
GetAppExecutionAliasExecutableEx(
    _In_ PVOID Alias,
    _Out_writes_opt_(*Length) PWSTR Buffer,
    _Inout_ PUINT32 Length)
{
    return AliasCopyOut(((PALIAS_DATA)Alias)->Executable, Buffer, Length);
}

HRESULT
WINAPI
GetAppExecutionAliasPackageFamilyNameEx(
    _In_ PVOID Alias,
    _Out_writes_opt_(*Length) PWSTR Buffer,
    _Inout_ PUINT32 Length)
{
    return AliasCopyOut(((PALIAS_DATA)Alias)->FamilyName, Buffer, Length);
}

HRESULT
WINAPI
GetAppExecutionAliasPackageFullNameEx(
    _In_ PVOID Alias,
    _Out_writes_opt_(*Length) PWSTR Buffer,
    _Inout_ PUINT32 Length)
{
    PALIAS_DATA Opened = Alias;
    PWSTR FullName;
    HRESULT Result;

    Result = AliasFindFullName(Opened->FamilyName, Opened->Token, &FullName);
    if (FAILED(Result))
    {
        *Length = 0;
        return Result;
    }
    Result = AliasCopyOut(FullName, Buffer, Length);
    free(FullName);
    return Result;
}

/* Hosted applications are not supported, so the host id and parameters are empty */
HRESULT
WINAPI
GetHostIdEx(
    _In_ PVOID Alias,
    _Out_writes_opt_(*Length) PWSTR Buffer,
    _Inout_ PUINT32 Length)
{
    UNREFERENCED_PARAMETER(Alias);
    return AliasCopyOut(L"", Buffer, Length);
}

HRESULT
WINAPI
GetHostParametersEx(
    _In_ PVOID Alias,
    _Out_writes_opt_(*Length) PWSTR Buffer,
    _Inout_ PUINT32 Length)
{
    UNREFERENCED_PARAMETER(Alias);
    return AliasCopyOut(L"", Buffer, Length);
}

HRESULT
WINAPI
AliasNotImplemented(VOID)
{
    return E_NOTIMPL;
}

NTSTATUS
WINAPI
LoadAppExecutionAliasInfoEx2(
    _In_ PCWSTR Path,
    _In_opt_ HANDLE UserToken,
    _In_ ULONG Flags,
    _Outptr_ PAPPEXEC_ALIAS_INFO *Info)
{
    PAPPEXEC_ALIAS_INFO Result = NULL;
    PALIAS_DATA Alias = NULL;
    PWSTR FullName = NULL;
    HANDLE Token = NULL;
    SIZE_T NameSize, ExeSize, AumidSize;
    PBYTE Next;
    HRESULT Status;

    UNREFERENCED_PARAMETER(Flags);

    if (!Info)
        return STATUS_INVALID_PARAMETER;
    *Info = NULL;

    Status = OpenAppExecutionAliasForUserEx(Path, UserToken, (PVOID *)&Alias);
    if (FAILED(Status))
        return AliasStatusFromResult(Status);

    /* A desktop application starts with package claims only DcomLaunch can give its token */
    if (Alias->ApplicationType != APPEXEC_ALIAS_TYPE_UWP)
        Status = AliasRequestToken(Path, UserToken, &Token, &FullName);
    else
        Status = AliasFindFullName(Alias->FamilyName, UserToken, &FullName);
    if (FAILED(Status))
        goto Quit;

    NameSize = (wcslen(FullName) + 1) * sizeof(WCHAR);
    ExeSize = (wcslen(Alias->Executable) + 1) * sizeof(WCHAR);
    AumidSize = (wcslen(Alias->ApplicationUserModelId) + 1) * sizeof(WCHAR);
    Result = calloc(1, sizeof(*Result) + NameSize + ExeSize + AumidSize);
    if (!Result)
    {
        Status = E_OUTOFMEMORY;
        goto Quit;
    }

    Next = (PBYTE)(Result + 1);
    memcpy(Next, FullName, NameSize);
    Result->PackageFullName = (PCWSTR)Next;
    Next += NameSize;
    memcpy(Next, Alias->Executable, ExeSize);
    Result->Executable = (PCWSTR)Next;
    Next += ExeSize;
    memcpy(Next, Alias->ApplicationUserModelId, AumidSize);
    Result->ApplicationUserModelId = (PCWSTR)Next;
    Result->ApplicationType = Alias->ApplicationType;
    Result->ActivationToken = Token;
    Token = NULL;
    *Info = Result;

Quit:
    if (Token)
        CloseHandle(Token);
    free(FullName);
    AliasClose(Alias);
    return AliasStatusFromResult(Status);
}

NTSTATUS
WINAPI
LoadAppExecutionAliasInfoEx(
    _In_ PCWSTR Path,
    _In_opt_ HANDLE UserToken,
    _Outptr_ PAPPEXEC_ALIAS_INFO *Info)
{
    return LoadAppExecutionAliasInfoEx2(Path, UserToken, 1, Info);
}

VOID
WINAPI
FreeAppExecutionAliasInfoEx(
    _In_opt_ PAPPEXEC_ALIAS_INFO Info)
{
    if (!Info)
        return;
    if (Info->ActivationToken)
        CloseHandle(Info->ActivationToken);
    free(Info);
}

/* License rundown and process registration are left to the activation token */
NTSTATUS
WINAPI
CompleteAppExecutionAliasProcessCreationEx(
    _In_ HANDLE Process,
    _In_ HANDLE Thread,
    _In_ ULONG ApplicationType,
    _In_opt_ PCWSTR FileName,
    _In_opt_ PCWSTR CommandLine,
    _In_opt_ PVOID Environment,
    _Out_ PULONG Result)
{
    UNREFERENCED_PARAMETER(Process);
    UNREFERENCED_PARAMETER(Thread);
    UNREFERENCED_PARAMETER(ApplicationType);
    UNREFERENCED_PARAMETER(FileName);
    UNREFERENCED_PARAMETER(CommandLine);
    UNREFERENCED_PARAMETER(Environment);

    *Result = 0;
    return STATUS_SUCCESS;
}

NTSTATUS
WINAPI
CompletePackagedProcessCreationEx(
    _In_ HANDLE Process,
    _In_ HANDLE Thread,
    _In_ ULONG Unused1,
    _In_ ULONG Unused2,
    _In_ ULONG Unused3,
    _In_ ULONG Unused4,
    _In_ ULONG Unused5,
    _In_ ULONG Unused6,
    _Out_opt_ PULONG Result)
{
    UNREFERENCED_PARAMETER(Process);
    UNREFERENCED_PARAMETER(Thread);
    UNREFERENCED_PARAMETER(Unused1);
    UNREFERENCED_PARAMETER(Unused2);
    UNREFERENCED_PARAMETER(Unused3);
    UNREFERENCED_PARAMETER(Unused4);
    UNREFERENCED_PARAMETER(Unused5);
    UNREFERENCED_PARAMETER(Unused6);
    UNREFERENCED_PARAMETER(Result);
    return STATUS_SUCCESS;
}

VOID
WINAPI
PerformAppxLicenseRundownEx(
    _In_opt_ PCWSTR PackageFullName,
    _In_opt_ HANDLE Token)
{
    UNREFERENCED_PARAMETER(PackageFullName);
    UNREFERENCED_PARAMETER(Token);
}
