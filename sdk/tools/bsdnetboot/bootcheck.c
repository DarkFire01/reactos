/*
 * PROJECT:     ReactOS lab tools
 * LICENSE:     GPL-2.0-or-later
 * PURPOSE:     Verify BSDNetBoot media and select an existing debugger entry
 */

#define UNICODE
#define _UNICODE
#include <windows.h>
#include <winternl.h>
#include <bcrypt.h>
#include <strsafe.h>
#include <stdio.h>

#pragma comment(lib, "ntdll.lib")
#pragma comment(lib, "bcrypt.lib")

ULONG __cdecl DbgPrint(_In_z_ PCSTR Format, ...);

typedef struct _LAB_FILE
{
    PCWSTR Name;
    BYTE Digest[32];
} LAB_FILE;

#include "profile.h"

static BYTE Buffer[65536];

static
VOID
NTAPI
Report(
    _In_z_ PCSTR Status)
{
    DbgPrint("BsdLab %s %s\n", RunId, Status);
    printf("BsdLab %s %s\n", RunId, Status);
    fflush(stdout);
}

static
BOOL
NTAPI
DebuggerConnected(VOID)
{
    struct
    {
        BOOLEAN Enabled;
        BOOLEAN NotPresent;
    } State;
    NTSTATUS Status;

    /* SystemKernelDebuggerInformation */
    Status = NtQuerySystemInformation((SYSTEM_INFORMATION_CLASS)35, &State, sizeof(State), NULL);
    return NT_SUCCESS(Status) && State.Enabled && !State.NotPresent;
}

static
BOOL
NTAPI
CheckFile(
    _In_z_ PCWSTR Path,
    _In_reads_bytes_(32) const BYTE *Expected)
{
    HANDLE File;
    BCRYPT_ALG_HANDLE Provider = NULL;
    BCRYPT_HASH_HANDLE Hash = NULL;
    BYTE Digest[32];
    DWORD Count;
    BOOL Match = FALSE;

    File = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return FALSE;

    if (BCryptOpenAlgorithmProvider(&Provider, BCRYPT_SHA256_ALGORITHM, NULL, 0) < 0 ||
        BCryptCreateHash(Provider, &Hash, NULL, 0, NULL, 0, 0) < 0)
    {
        goto Cleanup;
    }

    for (;;)
    {
        if (!ReadFile(File, Buffer, sizeof(Buffer), &Count, NULL))
            goto Cleanup;
        if (!Count)
            break;
        if (BCryptHashData(Hash, Buffer, Count, 0) < 0)
            goto Cleanup;
    }
    if (BCryptFinishHash(Hash, Digest, sizeof(Digest), 0) >= 0)
        Match = memcmp(Digest, Expected, sizeof(Digest)) == 0;

Cleanup:
    if (Hash)
        BCryptDestroyHash(Hash);
    if (Provider)
        BCryptCloseAlgorithmProvider(Provider, 0);
    CloseHandle(File);
    return Match;
}

static
BOOL
NTAPI
Matches(
    _In_ WCHAR Drive,
    _In_ const LAB_FILE *File)
{
    WCHAR Path[MAX_PATH];

    if (FAILED(StringCchPrintfW(Path, ARRAYSIZE(Path), L"%c:\\%s", Drive, File->Name)))
        return FALSE;

    return CheckFile(Path, File->Digest);
}

static
WCHAR
NTAPI
FindStick(VOID)
{
    DWORD Mask, Pass;
    WCHAR Drive, Found;

    for (Pass = 0; Pass < 20; Pass++)
    {
        Mask = GetLogicalDrives();
        Found = 0;
        for (Drive = L'C'; Drive <= L'Z'; Drive++)
        {
            WCHAR Root[] = L"C:\\";
            DWORD Type;
            Root[0] = Drive;
            if (!(Mask & (1u << (Drive - L'A'))))
                continue;
            Type = GetDriveTypeW(Root);
            if (Type != DRIVE_REMOVABLE && Type != DRIVE_FIXED)
                continue;

            if (!Matches(Drive, &Client) || !Matches(Drive, &Boot))
                continue;
            if (Found)
            {
                Report("ambiguous-media");
                return 0;
            }
            Found = Drive;
        }
        if (Found)
            return Found;
        Sleep(1000);
    }
    Report("no-matching-media");
    return 0;
}

static
BOOL
NTAPI
Inspect(
    _In_ WCHAR Drive)
{
    WCHAR Path[MAX_PATH];
    ULONG Index;
    BOOL Ready = TRUE;

    if (!Matches(Drive, &SetupTag))
    {
        Report("setup-tag-missing-or-changed");
        Ready = FALSE;
    }

    for (Index = 0; Index < ARRAYSIZE(SetupFiles); Index++)
    {
        if (Matches(Drive, &SetupFiles[Index]))
            continue;

        DbgPrint("BsdLab %s mismatch %ws\n", RunId, SetupFiles[Index].Name);
        printf("Mismatch: %ls\n", SetupFiles[Index].Name);
        Ready = FALSE;
    }

    StringCchPrintfW(Path, ARRAYSIZE(Path), L"%c:\\ArbStage\\amd64", Drive);
    if (GetFileAttributesW(Path) != INVALID_FILE_ATTRIBUTES)
    {
        Report("incomplete-stage");
        Ready = FALSE;
    }
    Report(Ready ? "setup-files-match" : "setup-unverified");
    return Ready;
}

#if MENU_CHANGE
static
BOOL
NTAPI
SwitchMenu(
    _In_ WCHAR Drive)
{
    WCHAR Path[] = L"?:\\freeldr.ini";
    WCHAR Saved[] = L"?:\\freeldr.pre-net";
    WCHAR Temp[] = L"?:\\freeldr.pending";
    const BYTE *Before = MENU_CHANGE == 1 ? Original.Digest : Network.Digest;
    const BYTE *After = MENU_CHANGE == 1 ? Network.Digest : Original.Digest;
    HANDLE File;
    DWORD Count, Written;
    BOOL Complete;

    Path[0] = Saved[0] = Temp[0] = Drive;
    if (CheckFile(Path, After))
        return TRUE;
    if (!CheckFile(Path, Before))
        return FALSE;

    if (MENU_CHANGE == 1)
    {
        if (!CheckFile(Saved, Before) && !CopyFileW(Path, Saved, TRUE))
            return FALSE;
    }
    if (!CheckFile(Saved, Original.Digest))
        return FALSE;

    File = CreateFileW(Saved, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return FALSE;

    Complete = ReadFile(File, Buffer, sizeof(Buffer), &Count, NULL);
    CloseHandle(File);
    if (!Complete || Count != MenuSize || Count > sizeof(Buffer) - 3 || MenuOffset > Count)
        return FALSE;

    if (MENU_CHANGE == 1)
    {
        memmove(Buffer + MenuOffset + 3, Buffer + MenuOffset, Count - MenuOffset);
        memcpy(Buffer + MenuOffset, "Net", 3);
        Count += 3;
    }

    File = CreateFileW(Temp, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return FALSE;
    Complete = WriteFile(File, Buffer, Count, &Written, NULL) && Written == Count && FlushFileBuffers(File);
    CloseHandle(File);
    SecureZeroMemory(Buffer, sizeof(Buffer));

    if (!Complete || !CheckFile(Temp, After) || !CheckFile(Path, Before) ||
        !MoveFileExW(Temp, Path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
    {
        DeleteFileW(Temp);
        return FALSE;
    }

    return CheckFile(Path, After);
}
#endif

static
VOID
NTAPI
RunChecks(VOID)
{
    WCHAR Drive;
    BOOL Connected = DebuggerConnected();
    BOOL Ready, LiveNet;

    Report(Connected ? "debugger-connected" : "debugger-unconfirmed");
    Drive = FindStick();
    if (!Drive)
        return;

    Report("media-matched");
    LiveNet = Matches(Drive, &Network);
    if (LiveNet)
        Report("menu-livenet");
    else if (Matches(Drive, &Original))
        Report("menu-live");
    else
        Report("menu-unrecognized");

    Ready = Inspect(Drive);
#if MENU_CHANGE
    if (!SwitchMenu(Drive))
        Report("menu-change-failed");
    else
        Report(MENU_CHANGE == 1 ? "livenet-verified" : "original-verified");
#else
    Report(Connected && LiveNet && Ready ? "probe-passed" : "probe-blocked");
#endif
}

int
wmain(
    _In_ int Argc,
    _In_reads_(Argc) WCHAR **Argv)
{
    WCHAR Cmd[MAX_PATH];
    STARTUPINFOW Startup = {sizeof(Startup)};
    PROCESS_INFORMATION Process;
    FILE *Console;

    if (Argc != 2 || _wcsicmp(Argv[1], L"-mini") ||
        !ExpandEnvironmentStringsW(L"%SystemRoot%\\BsdLab.tag", Cmd, ARRAYSIZE(Cmd)) ||
        GetFileAttributesW(Cmd) == INVALID_FILE_ATTRIBUTES)
    {
        return 1;
    }

    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX);
    AllocConsole();
    _wfreopen_s(&Console, L"CONOUT$", L"w", stdout);
    Report("started");
    RunChecks();
    Report("requesting-restart");
    Sleep(10000);
    ExpandEnvironmentStringsW(L"%SystemRoot%\\system32\\shutdown.exe -r -t 0", Cmd, ARRAYSIZE(Cmd));
    if (!CreateProcessW(NULL, Cmd, NULL, NULL, FALSE, 0, NULL, NULL, &Startup, &Process))
    {
        Report("restart-failed");
        return 1;
    }
    WaitForSingleObject(Process.hProcess, INFINITE);
    CloseHandle(Process.hThread);
    CloseHandle(Process.hProcess);
    return 0;
}
