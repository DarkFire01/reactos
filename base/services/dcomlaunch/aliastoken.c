/*
 * PROJECT:     ReactOS DCOM Server Process Launcher
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Activation tokens for app execution aliases
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00

#include <stdlib.h>

#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <rpc.h>
#include <rpcndr.h>
#define NTOS_MODE_USER
#include <ndk/rtlfuncs.h>
#include <ndk/setypes.h>

#include "launch.h"
#include "appxalias_s.h"

#include <wine/debug.h>

WINE_DEFAULT_DEBUG_CHANNEL(ole);

#define AX_ALIAS_TYPE_UWP 1

/* PsmAdjustActivationTokenEx2 flags of a full trust desktop application: claims 0x100005 */
#define AX_TOKEN_DESKTOP_CLAIMS 0x00100005
#define AX_TOKEN_NEW_HOST       0x20000000
#define AX_TOKEN_IN_PLACE       0x80000000

/* A foreground activation */
#define AX_TOKEN_BACKGROUND_NONE 1

typedef HRESULT (WINAPI *PFN_OPEN_ALIAS)(PCWSTR, HANDLE, PVOID *);
typedef VOID (WINAPI *PFN_CLOSE_ALIAS)(PVOID);
typedef HRESULT (WINAPI *PFN_ALIAS_TYPE)(PVOID, PULONG);
typedef HRESULT (WINAPI *PFN_ALIAS_STRING)(PVOID, PWSTR, PUINT32);
typedef NTSTATUS (WINAPI *PFN_ADJUST_ACTIVATION_TOKEN)(HANDLE, ULONG, ULONG, PCWSTR, PCWSTR, ULONG, const GUID *,
                                                       PULONG64, PCWSTR, PHANDLE);

typedef struct _AX_ALIAS_TARGET
{
    PWSTR PackageFullName;
    PWSTR ApplicationUserModelId;
    PWSTR Executable;
} AX_ALIAS_TARGET, *PAX_ALIAS_TARGET;

static HMODULE AliasModule;

static
FARPROC
AxGetAliasExport(
    _In_ PCSTR Name)
{
    HMODULE Module;

    if (!AliasModule)
    {
        Module = LoadLibraryW(L"apisethost.appexecutionalias.dll");
        if (!Module)
            return NULL;
        if (InterlockedCompareExchangePointer((PVOID *)&AliasModule, Module, NULL))
            FreeLibrary(Module);
    }
    return GetProcAddress(AliasModule, Name);
}

/* Reads one string of an open alias into a new buffer */
static
HRESULT
AxReadAliasString(
    _In_ PCSTR Export,
    _In_ PVOID Alias,
    _Outptr_ PWSTR *Text)
{
    PFN_ALIAS_STRING Read = (PFN_ALIAS_STRING)AxGetAliasExport(Export);
    UINT32 Length = 0;
    HRESULT Status;

    *Text = NULL;
    if (!Read)
        return HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);

    Read(Alias, NULL, &Length);
    if (!Length)
        return E_UNEXPECTED;
    *Text = malloc(Length * sizeof(WCHAR));
    if (!*Text)
        return E_OUTOFMEMORY;
    Status = Read(Alias, *Text, &Length);
    if (FAILED(Status))
    {
        free(*Text);
        *Text = NULL;
    }
    return Status;
}

static
VOID
AxFreeTarget(
    _Inout_ PAX_ALIAS_TARGET Target)
{
    free(Target->PackageFullName);
    free(Target->ApplicationUserModelId);
    free(Target->Executable);
    RtlZeroMemory(Target, sizeof(*Target));
}

/* Opens the alias the way its caller sees it, so a user only reaches packages registered for them */
static
HRESULT
AxReadAliasAsUser(
    _In_ HANDLE ClientToken,
    _In_ PCWSTR AliasPath,
    _Out_ PAX_ALIAS_TARGET Target)
{
    PFN_OPEN_ALIAS Open = (PFN_OPEN_ALIAS)AxGetAliasExport("OpenAppExecutionAliasForUserEx");
    PFN_CLOSE_ALIAS Close = (PFN_CLOSE_ALIAS)AxGetAliasExport("CloseAppExecutionAliasEx");
    PFN_ALIAS_TYPE GetType = (PFN_ALIAS_TYPE)AxGetAliasExport("GetAppExecutionAliasApplicationType");
    PVOID Alias = NULL;
    ULONG Type = 0;
    HRESULT Status;

    RtlZeroMemory(Target, sizeof(*Target));
    if (!Open || !Close || !GetType)
        return HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
    if (!ImpersonateLoggedOnUser(ClientToken))
        return HRESULT_FROM_WIN32(GetLastError());

    Status = Open(AliasPath, ClientToken, &Alias);
    if (SUCCEEDED(Status) && !Alias)
        Status = HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    if (SUCCEEDED(Status))
        Status = GetType(Alias, &Type);

    /* A UWP alias activates through its AUMID and needs no token */
    if (SUCCEEDED(Status) && Type == AX_ALIAS_TYPE_UWP)
        Status = HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
    if (SUCCEEDED(Status))
        Status = AxReadAliasString("GetAppExecutionAliasPackageFullNameEx", Alias, &Target->PackageFullName);
    if (SUCCEEDED(Status))
        Status = AxReadAliasString("GetAppExecutionAliasApplicationUserModelIdEx", Alias, &Target->ApplicationUserModelId);
    if (SUCCEEDED(Status))
        Status = AxReadAliasString("GetAppExecutionAliasExecutableEx", Alias, &Target->Executable);
    if (Alias)
        Close(Alias);
    RevertToSelf();

    if (FAILED(Status))
        AxFreeTarget(Target);
    return Status;
}

/* The executable has to be a file of the package the alias names */
static
HRESULT
AxCheckExecutable(
    _In_ HANDLE ClientToken,
    _In_ PAX_ALIAS_TARGET Target)
{
    PWSTR InstallPath;
    SIZE_T Length;
    HRESULT Status;

    Status = RtGetInstallPath(ClientToken, Target->PackageFullName, &InstallPath);
    if (FAILED(Status))
        return Status;

    Length = wcslen(InstallPath);
    if (Length && InstallPath[Length - 1] == L'\\')
        Length--;
    if (_wcsnicmp(Target->Executable, InstallPath, Length) || Target->Executable[Length] != L'\\' ||
        wcsstr(Target->Executable + Length, L"\\..\\"))
    {
        ERR("%s is outside %s\n", debugstr_w(Target->Executable), debugstr_w(InstallPath));
        Status = E_ACCESSDENIED;
    }
    free(InstallPath);
    return Status;
}

/* Gives a primary token the identity of a full trust application, a new host first */
static
HRESULT
AxMakeActivationToken(
    _In_ HANDLE ClientToken,
    _In_ HANDLE Token,
    _In_ PAX_ALIAS_TARGET Target)
{
    PFN_ADJUST_ACTIVATION_TOKEN Adjust;
    ULONG64 HostId;
    BOOLEAN WasEnabled;
    NTSTATUS Status;

    Adjust = (PFN_ADJUST_ACTIVATION_TOKEN)RtGetAppCoreExport("PsmAdjustActivationTokenEx2");
    if (!Adjust)
        return HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);

    Status = RtlAdjustPrivilege(SE_TCB_PRIVILEGE, TRUE, FALSE, &WasEnabled);
    if (!NT_SUCCESS(Status))
        return HRESULT_FROM_NT(Status);

    Status = Adjust(Token, AX_TOKEN_DESKTOP_CLAIMS | AX_TOKEN_NEW_HOST | AX_TOKEN_IN_PLACE, AX_TOKEN_BACKGROUND_NONE,
                    Target->PackageFullName, Target->ApplicationUserModelId, 0, NULL, NULL, NULL, NULL);

    /* The host manager may not run here, so fall back to a host id of our own */
    if (!NT_SUCCESS(Status))
    {
        WARN("no new host for %s, %#lx\n", debugstr_w(Target->ApplicationUserModelId), Status);
        HostId = RtMakeHostId(ClientToken, Target->ApplicationUserModelId);
        Status = Adjust(Token, AX_TOKEN_DESKTOP_CLAIMS | AX_TOKEN_IN_PLACE, AX_TOKEN_BACKGROUND_NONE,
                        Target->PackageFullName, Target->ApplicationUserModelId, 0, NULL, &HostId, NULL, NULL);
    }

    if (!WasEnabled)
        RtlAdjustPrivilege(SE_TCB_PRIVILEGE, FALSE, FALSE, &WasEnabled);
    return NT_SUCCESS(Status) ? S_OK : HRESULT_FROM_NT(Status);
}

HRESULT
__stdcall
AxGetAliasActivationToken(
    _In_ handle_t Binding,
    _In_ WCHAR *AliasPath,
    _In_ ULONGLONG UserToken,
    _Out_ ULONGLONG *ActivationToken,
    _Out_ WCHAR **PackageFullName)
{
    AX_ALIAS_TARGET Target;
    HANDLE Caller = NULL, ClientToken = NULL, Primary = NULL, Remote = NULL;
    ULONG CallerId = 0;
    RPC_STATUS RpcStatus;
    HRESULT Status;
    SIZE_T Size;

    *ActivationToken = 0;
    *PackageFullName = NULL;
    RtlZeroMemory(&Target, sizeof(Target));

    RpcStatus = I_RpcBindingInqLocalClientPID(Binding, &CallerId);
    if (RpcStatus != RPC_S_OK)
        return E_ACCESSDENIED;

    Caller = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_DUP_HANDLE, FALSE, CallerId);
    if (!Caller)
        return HRESULT_FROM_WIN32(GetLastError());

    /* The token CreateProcessAsUser was given, or the caller's own */
    if (UserToken)
    {
        if (!DuplicateHandle(Caller, (HANDLE)(ULONG_PTR)UserToken, GetCurrentProcess(), &ClientToken,
                             TOKEN_QUERY | TOKEN_DUPLICATE | TOKEN_IMPERSONATE, FALSE, 0))
        {
            ClientToken = NULL;
        }
    }
    else if (!OpenProcessToken(Caller, TOKEN_QUERY | TOKEN_DUPLICATE | TOKEN_IMPERSONATE, &ClientToken))
    {
        ClientToken = NULL;
    }
    if (!ClientToken)
    {
        Status = HRESULT_FROM_WIN32(GetLastError());
        goto Quit;
    }

    Status = AxReadAliasAsUser(ClientToken, AliasPath, &Target);
    if (SUCCEEDED(Status))
        Status = AxCheckExecutable(ClientToken, &Target);
    if (FAILED(Status))
        goto Quit;

    if (!DuplicateTokenEx(ClientToken, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenPrimary, &Primary))
    {
        Primary = NULL;
        Status = HRESULT_FROM_WIN32(GetLastError());
        goto Quit;
    }
    Status = AxMakeActivationToken(ClientToken, Primary, &Target);
    if (FAILED(Status))
        goto Quit;

    Size = (wcslen(Target.PackageFullName) + 1) * sizeof(WCHAR);
    *PackageFullName = MIDL_user_allocate(Size);
    if (!*PackageFullName)
    {
        Status = E_OUTOFMEMORY;
        goto Quit;
    }
    RtlCopyMemory(*PackageFullName, Target.PackageFullName, Size);

    if (!DuplicateHandle(GetCurrentProcess(), Primary, Caller, &Remote, 0, FALSE, DUPLICATE_SAME_ACCESS))
    {
        Status = HRESULT_FROM_WIN32(GetLastError());
        MIDL_user_free(*PackageFullName);
        *PackageFullName = NULL;
        goto Quit;
    }
    *ActivationToken = (ULONGLONG)(ULONG_PTR)Remote;
    TRACE("%s runs as %s\n", debugstr_w(AliasPath), debugstr_w(Target.PackageFullName));

Quit:
    if (FAILED(Status))
        ERR("no activation token for %s, %#lx\n", debugstr_w(AliasPath), Status);
    AxFreeTarget(&Target);
    if (Primary)
        CloseHandle(Primary);
    if (ClientToken)
        CloseHandle(ClientToken);
    CloseHandle(Caller);
    return Status;
}

VOID
AxAliasStartListening(VOID)
{
    RPC_STATUS Status;

    Status = RpcServerUseProtseqEpW((RPC_WSTR)AX_ALIAS_PROTSEQ, RPC_C_PROTSEQ_MAX_REQS_DEFAULT,
                                    (RPC_WSTR)AX_ALIAS_ENDPOINT, NULL);
    if (Status != RPC_S_OK && Status != RPC_S_DUPLICATE_ENDPOINT)
    {
        ERR("RpcServerUseProtseqEpW failed, %lu\n", Status);
        return;
    }

    Status = RpcServerRegisterIfEx(IAxAliasToken_v1_0_s_ifspec, NULL, NULL, RPC_IF_AUTOLISTEN,
                                   RPC_C_LISTEN_MAX_CALLS_DEFAULT, NULL);
    if (Status != RPC_S_OK)
        ERR("RpcServerRegisterIfEx failed, %lu\n", Status);
}
