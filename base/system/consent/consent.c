/*
 * PROJECT:     ReactOS Consent UI
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Consent and credential prompts for User Account Control
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/* INCLUDES *****************************************************************/

#include <stdarg.h>
#include <stdlib.h>

#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#include <winuser.h>
#include <wingdi.h>
#include <shellapi.h>
#include <strsafe.h>

#define NTOS_MODE_USER
#include <ndk/rtlfuncs.h>
#include <ndk/sefuncs.h>
#include <ndk/obfuncs.h>
#include <ndk/mmfuncs.h>
#include <ndk/psfuncs.h>

#include <uacprompt.h>

#include "resource.h"

#ifndef IDI_SHIELD
#define IDI_SHIELD MAKEINTRESOURCEW(32518)
#endif

/* advapi32, not in the public headers we build with */
BOOL
WINAPI
LogonUserExExW(
    _In_ LPWSTR lpszUsername,
    _In_opt_ LPWSTR lpszDomain,
    _In_opt_ LPWSTR lpszPassword,
    _In_ DWORD dwLogonType,
    _In_ DWORD dwLogonProvider,
    _In_opt_ PTOKEN_GROUPS pTokenGroups,
    _Out_opt_ PHANDLE phToken,
    _Out_opt_ PSID *ppLogonSid,
    _Out_opt_ PVOID *ppProfileBuffer,
    _Out_opt_ LPDWORD pdwProfileLength,
    _Out_opt_ PQUOTA_LIMITS pQuotaLimits);

/* GLOBALS ******************************************************************/

typedef struct _CONSENT_CONTEXT
{
    PUAC_PROMPT_REQUEST Request;
    HANDLE CallerToken;
    PCWSTR ExecutablePath;
    PCWSTR CommandLine;
    HBITMAP Snapshot;
    HWND Backdrop;
    HANDLE Token;
    BOOL CallerIsAdmin;
} CONSENT_CONTEXT, *PCONSENT_CONTEXT;

static HINSTANCE ConsentInstance;
static const WCHAR BackdropClass[] = L"ConsentBackdrop";

/* FUNCTIONS ****************************************************************/

/**
 * @brief Reads the request block out of AppInfo and takes copies of the handles it names.
 */
static
NTSTATUS
ConsentReadRequest(
    _In_ HANDLE AppInfoProcess,
    _In_ ULONG Size,
    _In_ PVOID Address,
    _Out_ PCONSENT_CONTEXT Context)
{
    PUAC_PROMPT_REQUEST Request;
    PWCHAR End;
    NTSTATUS Status;

    if (Size < sizeof(*Request) || Size > UAC_PROMPT_MAX_REQUEST)
        return STATUS_INVALID_PARAMETER;

    Request = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, Size + sizeof(WCHAR));
    if (!Request)
        return STATUS_NO_MEMORY;

    Status = NtReadVirtualMemory(AppInfoProcess, Address, Request, Size, NULL);
    if (!NT_SUCCESS(Status))
        goto Failed;

    if (Request->Size != Size ||
        Request->ExecutablePathOffset < sizeof(*Request) ||
        Request->ExecutablePathOffset >= Size ||
        Request->CommandLineOffset < sizeof(*Request) ||
        Request->CommandLineOffset >= Size ||
        Request->PromptKind < UAC_PROMPT_SILENT ||
        Request->PromptKind > UAC_PROMPT_CREDENTIALS)
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Failed;
    }

    /* The extra character allocated above ends the last string */
    End = (PWCHAR)((PUCHAR)Request + Size);
    *End = UNICODE_NULL;

    Status = NtDuplicateObject(AppInfoProcess,
                               (HANDLE)(ULONG_PTR)Request->CallerToken,
                               NtCurrentProcess(),
                               &Context->CallerToken,
                               0,
                               0,
                               DUPLICATE_SAME_ACCESS);
    if (!NT_SUCCESS(Status))
        goto Failed;

    Context->Request = Request;
    Context->ExecutablePath = (PCWSTR)((PUCHAR)Request + Request->ExecutablePathOffset);
    Context->CommandLine = (PCWSTR)((PUCHAR)Request + Request->CommandLineOffset);
    return STATUS_SUCCESS;

Failed:
    RtlFreeHeap(RtlGetProcessHeap(), 0, Request);
    return Status;
}

static
DWORD
ConsentDuplicatePrimary(
    _In_ HANDLE Token,
    _Out_ PHANDLE NewToken)
{
    OBJECT_ATTRIBUTES ObjectAttributes;
    NTSTATUS Status;

    InitializeObjectAttributes(&ObjectAttributes, NULL, 0, NULL, NULL);
    Status = NtDuplicateToken(Token, 0, &ObjectAttributes, FALSE, TokenPrimary, NewToken);
    return RtlNtStatusToDosError(Status);
}

/**
 * @brief Finds the logon SID of the caller so a new logon can reach the caller's desktop.
 */
static
PTOKEN_GROUPS
ConsentGetLogonGroups(
    _In_ HANDLE Token)
{
    PTOKEN_GROUPS Groups = NULL;
    PTOKEN_GROUPS Result = NULL;
    ULONG Length = 0;
    ULONG Index;
    ULONG SidLength;
    NTSTATUS Status;

    Status = NtQueryInformationToken(Token, TokenGroups, NULL, 0, &Length);
    if (Status != STATUS_BUFFER_TOO_SMALL)
        return NULL;

    Groups = RtlAllocateHeap(RtlGetProcessHeap(), 0, Length);
    if (!Groups)
        return NULL;

    Status = NtQueryInformationToken(Token, TokenGroups, Groups, Length, &Length);
    if (!NT_SUCCESS(Status))
        goto Done;

    for (Index = 0; Index < Groups->GroupCount; Index++)
    {
        if (!(Groups->Groups[Index].Attributes & SE_GROUP_LOGON_ID))
            continue;

        SidLength = RtlLengthSid(Groups->Groups[Index].Sid);
        Result = RtlAllocateHeap(RtlGetProcessHeap(), 0, sizeof(*Result) + SidLength);
        if (!Result)
            break;

        Result->GroupCount = 1;
        Result->Groups[0].Sid = (PSID)(Result + 1);
        Result->Groups[0].Attributes = SE_GROUP_MANDATORY | SE_GROUP_ENABLED_BY_DEFAULT |
                                       SE_GROUP_ENABLED | SE_GROUP_LOGON_ID;
        RtlCopySid(SidLength, Result->Groups[0].Sid, Groups->Groups[Index].Sid);
        break;
    }

Done:
    RtlFreeHeap(RtlGetProcessHeap(), 0, Groups);
    return Result;
}

/**
 * @brief Logs on with the typed credentials, split as "domain\user", "user@domain" or "user".
 */
static
DWORD
ConsentLogon(
    _In_ PCONSENT_CONTEXT Context,
    _In_ PWSTR UserName,
    _In_ PWSTR Password,
    _Out_ PHANDLE Token)
{
    PTOKEN_GROUPS LogonGroups;
    PWSTR Domain = NULL;
    PWSTR User = UserName;
    PWSTR Separator;
    DWORD Error = ERROR_SUCCESS;

    *Token = NULL;

    Separator = wcschr(UserName, L'\\');
    if (Separator)
    {
        *Separator = UNICODE_NULL;
        Domain = UserName;
        User = Separator + 1;
    }
    else if (!wcschr(UserName, L'@'))
    {
        Domain = L".";
    }

    LogonGroups = ConsentGetLogonGroups(Context->CallerToken);
    if (!LogonUserExExW(User,
                        Domain,
                        Password,
                        LOGON32_LOGON_INTERACTIVE,
                        LOGON32_PROVIDER_DEFAULT,
                        LogonGroups,
                        Token,
                        NULL,
                        NULL,
                        NULL,
                        NULL))
    {
        Error = GetLastError();
    }

    if (Separator)
        *Separator = L'\\';
    if (LogonGroups)
        RtlFreeHeap(RtlGetProcessHeap(), 0, LogonGroups);
    return Error;
}

/**
 * @brief Turns a token from the prompt into the full token, or reports that it has none.
 */
static
DWORD
ConsentGetFullToken(
    _Inout_ PHANDLE Token)
{
    TOKEN_ELEVATION Elevation;
    TOKEN_LINKED_TOKEN Linked;
    ULONG Length;
    NTSTATUS Status;

    Status = NtQueryInformationToken(*Token, TokenElevation, &Elevation, sizeof(Elevation), &Length);
    if (!NT_SUCCESS(Status))
        return RtlNtStatusToDosError(Status);
    if (Elevation.TokenIsElevated)
        return ERROR_SUCCESS;

    Status = NtQueryInformationToken(*Token, TokenLinkedToken, &Linked, sizeof(Linked), &Length);
    if (Status == STATUS_NO_SUCH_LOGON_SESSION)
        return ERROR_ELEVATION_REQUIRED;
    if (!NT_SUCCESS(Status))
        return RtlNtStatusToDosError(Status);

    NtClose(*Token);
    *Token = Linked.LinkedToken;
    return ERROR_SUCCESS;
}

static
VOID
ConsentShowError(
    _In_ HWND Owner,
    _In_ UINT MessageId)
{
    WCHAR Message[256];
    WCHAR Caption[64];

    if (!LoadStringW(ConsentInstance, MessageId, Message, ARRAYSIZE(Message)))
        return;
    GetWindowTextW(Owner, Caption, ARRAYSIZE(Caption));
    MessageBoxW(Owner, Message, Caption, MB_OK | MB_ICONERROR);
}

static
VOID
ConsentInitDialog(
    _In_ HWND Dialog,
    _In_ PCONSENT_CONTEXT Context)
{
    PCWSTR FileName;
    HICON Icon;

    FileName = wcsrchr(Context->ExecutablePath, L'\\');
    FileName = FileName ? FileName + 1 : Context->ExecutablePath;
    SetDlgItemTextW(Dialog, IDC_PROGRAM_NAME, FileName);
    SetDlgItemTextW(Dialog, IDC_PROGRAM_PATH,
                    *Context->CommandLine ? Context->CommandLine : Context->ExecutablePath);

    Icon = LoadIconW(NULL, IDI_SHIELD);
    if (!Icon)
        Icon = LoadIconW(NULL, IDI_WARNING);
    SendDlgItemMessageW(Dialog, IDC_PROMPT_ICON, STM_SETICON, (WPARAM)Icon, 0);

    SetWindowPos(Dialog, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
    SetForegroundWindow(Dialog);
}

/**
 * @brief Fills the user name for an admin and checks the credentials when Yes is pressed.
 */
static
INT_PTR
CALLBACK
ConsentCredentialProc(
    _In_ HWND Dialog,
    _In_ UINT Message,
    _In_ WPARAM WParam,
    _In_ LPARAM LParam)
{
    PCONSENT_CONTEXT Context = (PCONSENT_CONTEXT)GetWindowLongPtrW(Dialog, DWLP_USER);
    WCHAR UserName[256];
    WCHAR Password[256];
    DWORD Length;
    DWORD Error;
    HANDLE Token;

    switch (Message)
    {
        case WM_INITDIALOG:
            Context = (PCONSENT_CONTEXT)LParam;
            SetWindowLongPtrW(Dialog, DWLP_USER, (LONG_PTR)Context);
            ConsentInitDialog(Dialog, Context);
            SendDlgItemMessageW(Dialog, IDC_USER_NAME, EM_LIMITTEXT, ARRAYSIZE(UserName) - 1, 0);
            SendDlgItemMessageW(Dialog, IDC_PASSWORD, EM_LIMITTEXT, ARRAYSIZE(Password) - 1, 0);

            Length = ARRAYSIZE(UserName);
            if (Context->CallerIsAdmin && ImpersonateLoggedOnUser(Context->CallerToken))
            {
                if (GetUserNameW(UserName, &Length))
                    SetDlgItemTextW(Dialog, IDC_USER_NAME, UserName);
                RevertToSelf();
                SetFocus(GetDlgItem(Dialog, IDC_PASSWORD));
                return FALSE;
            }
            return TRUE;

        case WM_COMMAND:
            switch (LOWORD(WParam))
            {
                case IDOK:
                    GetDlgItemTextW(Dialog, IDC_USER_NAME, UserName, ARRAYSIZE(UserName));
                    GetDlgItemTextW(Dialog, IDC_PASSWORD, Password, ARRAYSIZE(Password));

                    Error = ConsentLogon(Context, UserName, Password, &Token);
                    SecureZeroMemory(Password, sizeof(Password));
                    if (Error != ERROR_SUCCESS)
                    {
                        ConsentShowError(Dialog, IDS_LOGON_FAILED);
                        SetDlgItemTextW(Dialog, IDC_PASSWORD, L"");
                        SetFocus(GetDlgItem(Dialog, IDC_PASSWORD));
                        return TRUE;
                    }

                    Error = ConsentGetFullToken(&Token);
                    if (Error != ERROR_SUCCESS)
                    {
                        NtClose(Token);
                        ConsentShowError(Dialog, IDS_NOT_ADMIN);
                        SetDlgItemTextW(Dialog, IDC_PASSWORD, L"");
                        SetFocus(GetDlgItem(Dialog, IDC_USER_NAME));
                        return TRUE;
                    }

                    Context->Token = Token;
                    EndDialog(Dialog, IDOK);
                    return TRUE;

                case IDCANCEL:
                    EndDialog(Dialog, IDCANCEL);
                    return TRUE;
            }
            break;
    }

    return FALSE;
}

static
INT_PTR
CALLBACK
ConsentPromptProc(
    _In_ HWND Dialog,
    _In_ UINT Message,
    _In_ WPARAM WParam,
    _In_ LPARAM LParam)
{
    switch (Message)
    {
        case WM_INITDIALOG:
            ConsentInitDialog(Dialog, (PCONSENT_CONTEXT)LParam);
            return TRUE;

        case WM_COMMAND:
            if (LOWORD(WParam) == IDOK || LOWORD(WParam) == IDCANCEL)
            {
                EndDialog(Dialog, LOWORD(WParam));
                return TRUE;
            }
            break;
    }

    return FALSE;
}

static
LRESULT
CALLBACK
ConsentBackdropProc(
    _In_ HWND Window,
    _In_ UINT Message,
    _In_ WPARAM WParam,
    _In_ LPARAM LParam)
{
    PCONSENT_CONTEXT Context = (PCONSENT_CONTEXT)GetWindowLongPtrW(Window, GWLP_USERDATA);
    PAINTSTRUCT Paint;
    HDC MemoryDc;
    HGDIOBJ Previous;
    HDC Dc;

    switch (Message)
    {
        case WM_NCCREATE:
            SetWindowLongPtrW(Window, GWLP_USERDATA,
                              (LONG_PTR)((LPCREATESTRUCTW)LParam)->lpCreateParams);
            break;

        case WM_PAINT:
            Dc = BeginPaint(Window, &Paint);
            if (Context && Context->Snapshot)
            {
                MemoryDc = CreateCompatibleDC(Dc);
                Previous = SelectObject(MemoryDc, Context->Snapshot);
                BitBlt(Dc,
                       Paint.rcPaint.left,
                       Paint.rcPaint.top,
                       Paint.rcPaint.right - Paint.rcPaint.left,
                       Paint.rcPaint.bottom - Paint.rcPaint.top,
                       MemoryDc,
                       Paint.rcPaint.left,
                       Paint.rcPaint.top,
                       SRCCOPY);
                SelectObject(MemoryDc, Previous);
                DeleteDC(MemoryDc);
            }
            EndPaint(Window, &Paint);
            return 0;

        case WM_ERASEBKGND:
            return 1;

        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
    }

    return DefWindowProcW(Window, Message, WParam, LParam);
}

/**
 * @brief Covers the screen with a dimmed copy of itself so the prompt stands out.
 */
static
VOID
ConsentShowBackdrop(
    _Inout_ PCONSENT_CONTEXT Context)
{
    BITMAPINFO Info = { 0 };
    WNDCLASSEXW Class = { 0 };
    PULONG Pixels = NULL;
    HDC ScreenDc;
    HDC MemoryDc;
    HGDIOBJ Previous;
    INT Left = GetSystemMetrics(SM_XVIRTUALSCREEN);
    INT Top = GetSystemMetrics(SM_YVIRTUALSCREEN);
    INT Width = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    INT Height = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    SIZE_T Count;
    SIZE_T Index;

    if (Width <= 0 || Height <= 0)
        return;

    Info.bmiHeader.biSize = sizeof(Info.bmiHeader);
    Info.bmiHeader.biWidth = Width;
    Info.bmiHeader.biHeight = -Height;
    Info.bmiHeader.biPlanes = 1;
    Info.bmiHeader.biBitCount = 32;
    Info.bmiHeader.biCompression = BI_RGB;

    ScreenDc = GetDC(NULL);
    if (!ScreenDc)
        return;

    Context->Snapshot = CreateDIBSection(ScreenDc, &Info, DIB_RGB_COLORS, (PVOID *)&Pixels, NULL, 0);
    if (Context->Snapshot && Pixels)
    {
        MemoryDc = CreateCompatibleDC(ScreenDc);
        Previous = SelectObject(MemoryDc, Context->Snapshot);
        BitBlt(MemoryDc, 0, 0, Width, Height, ScreenDc, Left, Top, SRCCOPY);
        SelectObject(MemoryDc, Previous);
        DeleteDC(MemoryDc);
        GdiFlush();

        /* Halve every channel */
        Count = (SIZE_T)Width * Height;
        for (Index = 0; Index < Count; Index++)
            Pixels[Index] = (Pixels[Index] >> 1) & 0x007F7F7F;
    }
    ReleaseDC(NULL, ScreenDc);

    if (!Context->Snapshot)
        return;

    Class.cbSize = sizeof(Class);
    Class.lpfnWndProc = ConsentBackdropProc;
    Class.hInstance = ConsentInstance;
    Class.hCursor = LoadCursorW(NULL, IDC_ARROW);
    Class.lpszClassName = BackdropClass;
    RegisterClassExW(&Class);

    Context->Backdrop = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
                                        BackdropClass,
                                        NULL,
                                        WS_POPUP,
                                        Left,
                                        Top,
                                        Width,
                                        Height,
                                        NULL,
                                        NULL,
                                        ConsentInstance,
                                        Context);
    if (Context->Backdrop)
    {
        ShowWindow(Context->Backdrop, SW_SHOWNOACTIVATE);
        UpdateWindow(Context->Backdrop);
    }
}

static
VOID
ConsentHideBackdrop(
    _Inout_ PCONSENT_CONTEXT Context)
{
    if (Context->Backdrop)
        DestroyWindow(Context->Backdrop);
    if (Context->Snapshot)
        DeleteObject(Context->Snapshot);
    Context->Backdrop = NULL;
    Context->Snapshot = NULL;
}

/**
 * @brief Shows the prompt the request asks for and returns the elevated token.
 */
static
DWORD
ConsentGetToken(
    _Inout_ PCONSENT_CONTEXT Context)
{
    TOKEN_LINKED_TOKEN Linked;
    HANDLE Token = NULL;
    ULONG Length;
    INT_PTR Result;
    DWORD Error;

    if (NT_SUCCESS(NtQueryInformationToken(Context->CallerToken,
                                           TokenLinkedToken,
                                           &Linked,
                                           sizeof(Linked),
                                           &Length)))
    {
        Context->CallerIsAdmin = TRUE;
        NtClose(Linked.LinkedToken);
    }

    if (Context->Request->PromptKind == UAC_PROMPT_CREDENTIALS)
    {
        ConsentShowBackdrop(Context);
        Result = DialogBoxParamW(ConsentInstance,
                                 MAKEINTRESOURCEW(IDD_CREDENTIALS),
                                 Context->Backdrop,
                                 ConsentCredentialProc,
                                 (LPARAM)Context);
        ConsentHideBackdrop(Context);
        if (Result != IDOK)
            return ERROR_CANCELLED;

        Token = Context->Token;
        Context->Token = NULL;
    }
    else
    {
        if (Context->Request->PromptKind == UAC_PROMPT_CONSENT)
        {
            ConsentShowBackdrop(Context);
            Result = DialogBoxParamW(ConsentInstance,
                                     MAKEINTRESOURCEW(IDD_CONSENT),
                                     Context->Backdrop,
                                     ConsentPromptProc,
                                     (LPARAM)Context);
            ConsentHideBackdrop(Context);
            if (Result != IDOK)
                return ERROR_CANCELLED;
        }

        Error = ConsentDuplicatePrimary(Context->CallerToken, &Token);
        if (Error != ERROR_SUCCESS)
            return Error;

        Error = ConsentGetFullToken(&Token);
        if (Error != ERROR_SUCCESS)
        {
            NtClose(Token);
            return Error;
        }
    }

    Context->Token = Token;
    return ERROR_SUCCESS;
}

/**
 * @brief Puts the token into AppInfo and writes its handle where AppInfo waits for it.
 */
static
DWORD
ConsentReturnToken(
    _In_ HANDLE AppInfoProcess,
    _In_ PCONSENT_CONTEXT Context)
{
    HANDLE Remote = NULL;
    ULONG64 Value;
    NTSTATUS Status;

    Status = NtDuplicateObject(NtCurrentProcess(),
                               Context->Token,
                               AppInfoProcess,
                               &Remote,
                               0,
                               0,
                               DUPLICATE_SAME_ACCESS);
    if (!NT_SUCCESS(Status))
        return RtlNtStatusToDosError(Status);

    /* AppInfo is a process of our own bitness, so the slot is handle sized */
    Value = (ULONG64)(ULONG_PTR)Remote;
    Status = NtWriteVirtualMemory(AppInfoProcess,
                                  (PVOID)(ULONG_PTR)Context->Request->ResultToken,
                                  &Value,
                                  sizeof(HANDLE),
                                  NULL);
    if (!NT_SUCCESS(Status))
    {
        NtDuplicateObject(AppInfoProcess, Remote, NULL, NULL, 0, 0, DUPLICATE_CLOSE_SOURCE);
        return RtlNtStatusToDosError(Status);
    }

    return ERROR_SUCCESS;
}

INT
WINAPI
wWinMain(
    _In_ HINSTANCE Instance,
    _In_opt_ HINSTANCE PrevInstance,
    _In_ LPWSTR CmdLine,
    _In_ INT ShowCmd)
{
    CONSENT_CONTEXT Context = { 0 };
    OBJECT_ATTRIBUTES ObjectAttributes;
    CLIENT_ID ClientId;
    HANDLE AppInfoProcess = NULL;
    ULONG_PTR Address = 0;
    ULONG ProcessId = 0;
    ULONG Size = 0;
    PWSTR *Arguments;
    INT Count = 0;
    NTSTATUS Status;
    DWORD Error;

    UNREFERENCED_PARAMETER(PrevInstance);
    UNREFERENCED_PARAMETER(CmdLine);
    UNREFERENCED_PARAMETER(ShowCmd);

    ConsentInstance = Instance;

    Arguments = CommandLineToArgvW(GetCommandLineW(), &Count);
    if (!Arguments)
        return ERROR_NOT_ENOUGH_MEMORY;

    if (Count >= 4)
    {
        ProcessId = wcstoul(Arguments[1], NULL, 10);
        Size = wcstoul(Arguments[2], NULL, 10);
        Address = (ULONG_PTR)_wcstoui64(Arguments[3], NULL, 16);
    }
    LocalFree(Arguments);

    if (!ProcessId || (ProcessId & 3) || !Size || !Address)
        return ERROR_INVALID_PARAMETER;

    ClientId.UniqueProcess = UlongToHandle(ProcessId);
    ClientId.UniqueThread = NULL;
    InitializeObjectAttributes(&ObjectAttributes, NULL, 0, NULL, NULL);
    Status = NtOpenProcess(&AppInfoProcess,
                           PROCESS_VM_READ | PROCESS_VM_WRITE | PROCESS_DUP_HANDLE,
                           &ObjectAttributes,
                           &ClientId);
    if (!NT_SUCCESS(Status))
        return RtlNtStatusToDosError(Status);

    Status = ConsentReadRequest(AppInfoProcess, Size, (PVOID)Address, &Context);
    if (!NT_SUCCESS(Status))
    {
        NtClose(AppInfoProcess);
        return RtlNtStatusToDosError(Status);
    }

    Error = ConsentGetToken(&Context);
    if (Error == ERROR_SUCCESS)
        Error = ConsentReturnToken(AppInfoProcess, &Context);

    if (Context.Token)
        NtClose(Context.Token);
    NtClose(Context.CallerToken);
    RtlFreeHeap(RtlGetProcessHeap(), 0, Context.Request);
    NtClose(AppInfoProcess);
    return Error;
}

/* EOF */
