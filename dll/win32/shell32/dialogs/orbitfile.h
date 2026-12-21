/*
 * PROJECT:     ReactOS Shell
 * LICENSE:     LGPL-2.1-or-later
 * PURPOSE:     File operation feedback shared by the shell entry points
 */
#pragma once

class OrbitTransfer
{
    struct Snapshot
    {
        UINT Operation;
        DWORD Items;
        DWORD Finished;
        ULONGLONG Total;
        ULONGLONG Done;
        ULONGLONG Current;
        ULONGLONG Copied;
        WCHAR Source[MAX_PATH];
        WCHAR Destination[MAX_PATH];
        BOOL Ready;
        BOOL Prompt;
    };

    CRITICAL_SECTION Lock;
    Snapshot Data;
    HANDLE Stop;
    HANDLE Worker;
    DWORD ThreadId;
    HANDLE Resume;
    LONG Cancelled;
    UINT BatchSize;
    UINT Request;
    int FileChoice;
    int FolderChoice;
    DWORD SkipError;
    HWND Owner;
    BOOL Active;

    static DWORD WINAPI ThreadProc(_In_ void *Context);
    static INT_PTR CALLBACK ProgressProc(_In_ HWND Window, _In_ UINT Message,
                                         _In_ WPARAM WParam, _In_ LPARAM LParam);
    void Prompt(_In_ BOOL Showing);
    void Cancel();

public:
    OrbitTransfer(_In_opt_ HWND Parent, _In_ UINT Count);
    ~OrbitTransfer();
    BOOL Enabled() const { return Active; }
    BOOL CanProceed();
    void Begin(_In_ UINT Operation, _In_ UINT Index);
    void Ready(_In_ ULONGLONG Bytes, _In_ DWORD Items);
    void Item(_In_ PCWSTR From, _In_opt_ PCWSTR To);
    void Update(_In_ ULONGLONG Bytes);
    void Finish(_In_ ULONGLONG Bytes, _In_ BOOL Transferred);
    int Conflict(_In_ UINT Operation, _In_ PCWSTR From, _In_ PCWSTR To,
                 _In_opt_ PCWSTR Alternative, _In_ BOOL Folder, _In_ BOOL Multiple);
    BOOL Delete(_In_opt_ PCWSTR Path, _In_ DWORD Items, _In_ BOOL Recycle, _In_ BOOL Fallback);
    int Failure(_In_ UINT Operation, _In_ DWORD Error, _In_opt_ PCWSTR Path,
                _In_ BOOL Retry, _In_ BOOL Multiple);
    BOOL ConfirmRename(_In_ PCWSTR From, _In_ PCWSTR To);
};
