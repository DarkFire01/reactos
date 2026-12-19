#include "settings.h"
#include <strsafe.h>

HRESULT
FormatAddress(
    _In_ const Settings &Data,
    _Out_writes_(Count) PWSTR Text,
    _In_ SIZE_T Count)
{
    if (Data.Port == 3389)
        return StringCchCopyW(Text, Count, Data.Host);
    return StringCchPrintfW(Text, Count, wcschr(Data.Host, L':') ? L"[%s]:%lu" : L"%s:%lu",
                            Data.Host, Data.Port);
}

static DWORD
Decode(
    _Inout_updates_bytes_(Length) BYTE *Bytes,
    _In_ DWORD Length,
    _Out_writes_(Length + 1) WCHAR *Text)
{
    if (!Length)
    {
        Text[0] = 0;
        return ERROR_SUCCESS;
    }
    if (Length >= 2 && Bytes[0] == 0xff && Bytes[1] == 0xfe)
    {
        if (Length & 1)
            return ERROR_INVALID_DATA;
        Length = Length / 2 - 1;
        CopyMemory(Text, Bytes + 2, Length * sizeof(*Text));
    }
    else
    {
        bool Bom = Length >= 3 && Bytes[0] == 0xef && Bytes[1] == 0xbb && Bytes[2] == 0xbf;
        if (Bom)
        {
            Bytes += 3;
            Length -= 3;
        }
        int Count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (PSTR)Bytes, Length, Text, Length);
        if (!Count && !Bom)
            Count = MultiByteToWideChar(CP_ACP, 0, (PSTR)Bytes, Length, Text, Length);
        if (!Count && Length)
            return ERROR_NO_UNICODE_TRANSLATION;
        Length = Count;
    }
    Text[Length] = 0;
    return wcslen(Text) == Length ? ERROR_SUCCESS : ERROR_INVALID_DATA;
}

DWORD
LoadSettings(
    _In_z_ PCWSTR Path,
    _Inout_ Settings &Data)
{
    HANDLE File = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return GetLastError();
    LARGE_INTEGER Size;
    DWORD Error = ERROR_SUCCESS;
    if (!GetFileSizeEx(File, &Size))
        Error = GetLastError();
    else if (Size.QuadPart > 1024 * 1024)
        Error = ERROR_FILE_TOO_LARGE;
    else
    {
        DWORD Length = Size.LowPart;
        SIZE_T Capacity = (Length + 1) * sizeof(WCHAR) + Length;
        WCHAR *Text = (WCHAR *)HeapAlloc(GetProcessHeap(), 0, Capacity);
        if (!Text)
        {
            Error = ERROR_OUTOFMEMORY;
        }
        else
        {
            BYTE *Bytes = (BYTE *)(Text + Length + 1);
            DWORD Read;
            if (!ReadFile(File, Bytes, Length, &Read, NULL))
                Error = GetLastError();
            else if (Read != Length)
                Error = ERROR_READ_FAULT;
            else
                Error = Decode(Bytes, Length, Text);
            if (!Error)
                Error = ParseRecords(Data, Text);
            SecureZeroMemory(Text, Capacity);
            HeapFree(GetProcessHeap(), 0, Text);
        }
    }
    CloseHandle(File);
    return Error;
}

DWORD
SaveSettings(
    _In_z_ PCWSTR Path,
    _In_ const Settings &Data)
{
    WCHAR Text[1024];
    HRESULT Status = StringCchPrintfW(Text, ARRAYSIZE(Text),
        L"\xfeffscreen mode id:i:%u\r\ndesktopwidth:i:%lu\r\ndesktopheight:i:%lu\r\n"
        L"session bpp:i:%lu\r\nfull address:s:%s\r\nserver port:i:%lu\r\n"
        L"administrative session:i:%u\r\nspan monitors:i:%u\r\nprompt for credentials:i:1\r\n"
        L"authentication level:i:%u\r\n",
        Data.Full ? 2 : 1, Data.Width, Data.Height, Data.Depth, Data.Host, Data.Port,
        Data.Admin ? 1 : 0, Data.Span ? 1 : 0, Data.RequireAuthentication ? 1 : 2);
    if (FAILED(Status))
        return ERROR_INSUFFICIENT_BUFFER;
    WCHAR Directory[MAX_PATH], Temp[MAX_PATH];
    PWSTR Name;
    DWORD Length = GetFullPathNameW(Path, ARRAYSIZE(Directory), Directory, &Name);
    if (!Length || Length >= ARRAYSIZE(Directory) || !Name)
        return ERROR_INVALID_NAME;
    *Name = 0;
    if (!GetTempFileNameW(Directory, L"rdp", 0, Temp))
        return GetLastError();
    DWORD Error = ERROR_SUCCESS;
    HANDLE File = CreateFileW(Temp, GENERIC_WRITE, 0, NULL, TRUNCATE_EXISTING, 0, NULL);
    if (File == INVALID_HANDLE_VALUE)
    {
        Error = GetLastError();
    }
    else
    {
        DWORD Written;
        DWORD Bytes = (DWORD)(wcslen(Text) * sizeof(*Text));
        if (!WriteFile(File, Text, Bytes, &Written, NULL))
            Error = GetLastError();
        else if (Written != Bytes)
            Error = ERROR_WRITE_FAULT;
        if (!CloseHandle(File) && !Error)
            Error = GetLastError();
    }
    if (!Error && !MoveFileExW(Temp, Path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        Error = GetLastError();
    if (Error)
        DeleteFileW(Temp);
    return Error;
}
