/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     MIT
 * PURPOSE:     Directory notifications on an I/O completion port
 */

#include "precomp.h"

static BOOL (WINAPI *pCancelIoEx)(HANDLE, LPOVERLAPPED);

typedef struct _DIRECTORY_WATCH
{
    HANDLE Directory;
    OVERLAPPED Overlapped;
    DWORD Buffer[256];
} DIRECTORY_WATCH;

static DWORD
WINAPI
StartWatch(
    _Inout_ PVOID Parameter)
{
    DIRECTORY_WATCH *Watch = Parameter;

    if (!ReadDirectoryChangesW(Watch->Directory, Watch->Buffer, sizeof(Watch->Buffer),
                               TRUE, FILE_NOTIFY_CHANGE_FILE_NAME, NULL, &Watch->Overlapped, NULL))
    {
        return GetLastError();
    }
    return ERROR_SUCCESS;
}

static VOID
TestWatch(
    _In_ PCWSTR Directory,
    _In_ PCWSTR FileName,
    _In_ BOOL Cancel)
{
    DIRECTORY_WATCH Watch = {0};
    OVERLAPPED *Result = NULL;
    FILE_NOTIFY_INFORMATION *Change = (FILE_NOTIFY_INFORMATION *)Watch.Buffer;
    HANDLE Port, Thread, File;
    ULONG_PTR Key = 0;
    DWORD Bytes = 0, Error, ExitCode = STILL_ACTIVE;
    BOOL Success;

    Watch.Directory = CreateFileW(Directory, FILE_LIST_DIRECTORY,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                  NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, NULL);
    ok(Watch.Directory != INVALID_HANDLE_VALUE, "Open failed: %lu\n", GetLastError());
    if (Watch.Directory == INVALID_HANDLE_VALUE)
        return;

    Port = CreateIoCompletionPort(Watch.Directory, NULL, 53, 1);
    ok(Port != NULL, "Completion port failed: %lu\n", GetLastError());
    if (!Port)
        goto Cleanup;

    Thread = CreateThread(NULL, 0, StartWatch, &Watch, 0, NULL);
    ok(Thread != NULL, "CreateThread failed: %lu\n", GetLastError());
    if (!Thread)
        goto Cleanup;
    WaitForSingleObject(Thread, INFINITE);
    Success = GetExitCodeThread(Thread, &ExitCode);
    CloseHandle(Thread);
    ok(Success && ExitCode == ERROR_SUCCESS, "Watch failed: %lu\n", ExitCode);
    if (!Success || ExitCode != ERROR_SUCCESS)
        goto Cleanup;

    /* CancelIo on another thread must leave the watch active. */
    ok(CancelIo(Watch.Directory), "CancelIo failed: %lu\n", GetLastError());
    Success = GetQueuedCompletionStatus(Port, &Bytes, &Key, &Result, 50);
    Error = GetLastError();
    ok(!Success && Error == WAIT_TIMEOUT && !Result, "Early completion: %lu, %p\n", Error, Result);
    if (Result)
        goto Cleanup;

    if (Cancel)
    {
        ok(pCancelIoEx(Watch.Directory, &Watch.Overlapped), "CancelIoEx failed: %lu\n", GetLastError());
    }
    else
    {
        File = CreateFileW(FileName, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL);
        ok(File != INVALID_HANDLE_VALUE, "CreateFileW failed: %lu\n", GetLastError());
        if (File != INVALID_HANDLE_VALUE)
            CloseHandle(File);
    }

    Success = GetQueuedCompletionStatus(Port, &Bytes, &Key, &Result, 3000);
    Error = GetLastError();
    ok(Result == &Watch.Overlapped && Key == 53, "Unexpected packet: %p, %Iu\n", Result, Key);
    if (Cancel)
    {
        ok(!Success && Error == ERROR_OPERATION_ABORTED, "Cancellation returned %d, %lu\n", Success, Error);
    }
    else
    {
        ok(Success && Bytes >= FIELD_OFFSET(FILE_NOTIFY_INFORMATION, FileName),
           "Notification returned %d, %lu, %lu bytes\n", Success, Error, Bytes);
        ok_eq_ulong(Change->Action, FILE_ACTION_ADDED);
    }

Cleanup:
    CloseHandle(Watch.Directory);
    if (Port)
        CloseHandle(Port);
}

START_TEST(ReadDirectoryChangesW)
{
    WCHAR Temp[MAX_PATH], Directory[MAX_PATH], FileName[MAX_PATH];
    DWORD Length = GetTempPathW(ARRAYSIZE(Temp), Temp);

    pCancelIoEx = (void *)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "CancelIoEx");
    if (!pCancelIoEx)
    {
        win_skip("File completion ports require Vista or later for this test\n");
        return;
    }

    if (!Length || Length >= ARRAYSIZE(Temp) ||
        !GetTempFileNameW(Temp, L"rdc", 0, Directory) ||
        !DeleteFileW(Directory) || !CreateDirectoryW(Directory, NULL))
    {
        skip("Cannot create test directory: %lu\n", GetLastError());
        return;
    }

    if (SUCCEEDED(StringCchPrintfW(FileName, ARRAYSIZE(FileName), L"%s\\change.tmp", Directory)))
    {
        TestWatch(Directory, FileName, TRUE);
        TestWatch(Directory, FileName, FALSE);
        DeleteFileW(FileName);
    }
    RemoveDirectoryW(Directory);
}
