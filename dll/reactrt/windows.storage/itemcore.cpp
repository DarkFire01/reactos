/*
 * PROJECT:     ReactOS Windows Storage
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Path checks, error mapping and item lookup shared by the file API
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "storage.hpp"
#include <shlwapi.h>

namespace
{
    /* Cloud placeholder errors, all reported as 0x800704C6 */
    bool
    IsPlaceholderError(
        _In_ HRESULT Status) noexcept
    {
        switch (static_cast<ULONG>(Status))
        {
            case 0x80270042:
            case 0x80270045:
            case 0x80270046:
            case 0x800704C6:
                return true;
        }
        return false;
    }

    bool
    LongPathsEnabled() noexcept
    {
        using LongPathsProc = BOOLEAN(NTAPI *)(VOID);

        HMODULE Ntdll = GetModuleHandleW(L"ntdll.dll");
        LongPathsProc Query = Ntdll ? reinterpret_cast<LongPathsProc>(GetProcAddress(Ntdll, "RtlAreLongPathsEnabled")) : nullptr;
        return Query && Query();
    }

    /* Characters PathIsValidChar refuses for the classes ValidateCanonicalPath asks about */
    bool
    IsBadPathChar(
        _In_ WCHAR Char) noexcept
    {
        if (Char < 0x20)
            return true;
        return wcschr(L"*?\"<>|", Char) != nullptr;
    }

    /* A path canonicalizes to something else when it has a "." or ".." segment */
    bool
    IsCanonical(
        _In_ std::wstring_view Path) noexcept
    {
        size_t Start = 0;
        while (Start <= Path.size())
        {
            size_t End = Path.find(L'\\', Start);
            if (End == std::wstring_view::npos)
                End = Path.size();
            const std::wstring_view Segment = Path.substr(Start, End - Start);
            if (Segment == L"." || Segment == L"..")
                return false;
            Start = End + 1;
        }
        return true;
    }
}

/**
 * @brief
 * Maps an error to the one the file API hands back for it. Sharing violations read as access
 * denied, as they do for a caller with no captured context.
 */
HRESULT
WsConvertFileError(
    _In_ HRESULT Status) noexcept
{
    if (SUCCEEDED(Status))
        return S_OK;

    switch (static_cast<ULONG>(Status))
    {
        case 0x80070003:
        case 0x80270023:
        case 0x80270024:
            return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);

        case 0x80030005:
        case 0x80070021:
        case 0x80070322:
        case 0x80270021:
        case 0x80270022:
        case 0x80070020:
        case 0x80270027:
        case 0x80270028:
            return E_ACCESSDENIED;

        case 0x80070050:
        case 0x80030050:
            return HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);

        case 0x80030057:
        case 0x800700DE:
            return E_INVALIDARG;

        case 0x80270032:
            return HRESULT_FROM_WIN32(ERROR_HANDLE_DISK_FULL);

        case 0x8027003F:
            return HRESULT_FROM_WIN32(ERROR_WRITE_PROTECT);
    }

    if (IsPlaceholderError(Status))
        return HRESULT_FROM_WIN32(ERROR_NO_NETWORK);
    return Status;
}

/**
 * @brief
 * Checks a path the way ValidateCanonicalPath does: no embedded null, no bad characters, no
 * relative segments, and absolute unless WsPathRelative is set.
 */
HRESULT
WsCheckPath(
    _In_ std::wstring_view Path,
    _In_ ULONG Flags,
    _Out_ std::wstring *Checked) noexcept
{
    Checked->clear();
    if (Path.empty() || Path.find(L'\0') != std::wstring_view::npos)
        return E_INVALIDARG;
    if (Path.size() >= MAX_PATH && !LongPathsEnabled())
        return HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE);

    std::wstring Copy;
    try
    {
        Copy.assign(Path);
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }

    for (WCHAR &Char : Copy)
    {
        if (Char == L'/')
        {
            if (!(Flags & WsPathSlashes))
                return HRESULT_FROM_WIN32(ERROR_BAD_PATHNAME);
            Char = L'\\';
        }
        else if (IsBadPathChar(Char))
        {
            return HRESULT_FROM_WIN32(ERROR_BAD_PATHNAME);
        }
    }

    if (!IsCanonical(Copy))
        return E_INVALIDARG;
    if (!(Flags & WsPathRelative) && PathIsRelativeW(Copy.c_str()))
        return E_INVALIDARG;

    *Checked = std::move(Copy);
    return S_OK;
}

HRESULT
WsTrimPath(
    _In_ HSTRING Path,
    _Out_ std::wstring *Trimmed) noexcept
{
    try
    {
        Trimmed->assign(rt::View(Path));
        if (!PathIsRootW(Trimmed->c_str()))
        {
            while (!Trimmed->empty() && (Trimmed->back() == L'\\' || Trimmed->back() == L'/'))
                Trimmed->pop_back();
        }
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
    return S_OK;
}

/**
 * @brief
 * Checks a name handed to a folder for a new or renamed item: it must be a relative path that
 * is already canonical, and only hold characters the file system takes in a name.
 */
HRESULT
WsCheckName(
    _In_ HSTRING Name,
    _Out_ std::wstring *Checked) noexcept
{
    Checked->clear();
    if (WindowsIsStringEmpty(Name))
        return E_INVALIDARG;

    std::wstring Copy;
    try
    {
        Copy.assign(rt::View(Name));
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }

    if (!PathIsRelativeW(Copy.c_str()) || !IsCanonical(Copy))
    {
        RoOriginateError(E_INVALIDARG, nullptr);
        return E_INVALIDARG;
    }

    /* The file system takes 255 characters in a name */
    for (size_t Index = 0; Index < Copy.size(); Index++)
    {
        if (Copy[Index] < 0x20 || wcschr(L"\\/:*?\"<>|", Copy[Index]))
            return HRESULT_FROM_WIN32(ERROR_INVALID_NAME);
        if (Index >= 255)
            return HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE);
    }

    *Checked = std::move(Copy);
    return S_OK;
}

/**
 * @brief
 * Finds the item at Path. Leading and trailing spaces are ignored; a volume root, which has no
 * find data of its own, reads as a plain directory.
 */
HRESULT
WsQueryItem(
    _In_ const std::wstring &Path,
    _Out_ WsItemInfo *Info) noexcept
{
    try
    {
        Info->Path = Path;
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }

    std::wstring Lookup;
    try
    {
        const size_t First = Path.find_first_not_of(L' ');
        const size_t Last = Path.find_last_not_of(L' ');
        if (First != std::wstring::npos)
            Lookup = Path.substr(First, Last - First + 1);
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
    if (Lookup.empty())
        return E_INVALIDARG;

    if (PathIsRootW(Lookup.c_str()))
    {
        WIN32_FILE_ATTRIBUTE_DATA Data;
        if (!GetFileAttributesExW(Lookup.c_str(), GetFileExInfoStandard, &Data))
            return HRESULT_FROM_WIN32(GetLastError());
        Info->Attributes = FILE_ATTRIBUTE_DIRECTORY;
        Info->Created = Data.ftCreationTime;
        Info->Modified = Data.ftLastWriteTime;
        Info->Size = 0;
        return S_OK;
    }

    WIN32_FIND_DATAW Data;
    HANDLE Find = FindFirstFileExW(Lookup.c_str(), FindExInfoBasic, &Data, FindExSearchNameMatch, nullptr, 0);
    if (Find == INVALID_HANDLE_VALUE)
    {
        const DWORD Error = GetLastError();
        return HRESULT_FROM_WIN32(Error == ERROR_NO_MORE_FILES ? ERROR_FILE_NOT_FOUND : Error);
    }
    FindClose(Find);

    Info->Attributes = Data.dwFileAttributes;
    Info->Created = Data.ftCreationTime;
    Info->Modified = Data.ftLastWriteTime;
    Info->Size = (static_cast<UINT64>(Data.nFileSizeHigh) << 32) | Data.nFileSizeLow;
    return S_OK;
}

HRESULT
WsFileTimeToDateTime(
    _In_ const FILETIME &Time,
    _Out_ wf::DateTime *Value) noexcept
{
    const INT64 Ticks = static_cast<INT64>((static_cast<UINT64>(Time.dwHighDateTime) << 32) | Time.dwLowDateTime);

    Value->UniversalTime = 0;
    if (Ticks < 0)
        return E_BOUNDS;
    Value->UniversalTime = Ticks;
    return S_OK;
}

HRESULT
WsOpenStorageFile(
    _In_ const std::wstring &Path,
    _Outptr_ ws::IStorageFile **File) noexcept
{
    WsItemInfo Info;

    *File = nullptr;
    const HRESULT Status = WsQueryItem(Path, &Info);
    if (FAILED(Status))
        return Status;
    return WsCreateStorageFile(Info, File);
}

HRESULT
WsOpenStorageFolder(
    _In_ const std::wstring &Path,
    _Outptr_ ws::IStorageFolder **Folder) noexcept
{
    WsItemInfo Info;

    *Folder = nullptr;
    const HRESULT Status = WsQueryItem(Path, &Info);
    if (FAILED(Status))
        return Status;
    return WsCreateStorageFolder(Info, Folder);
}

HRESULT
WsGetItemPath(
    _In_ IUnknown *Item,
    _Out_ std::wstring *Path) noexcept
{
    rt::ComPtr<ws::IStorageItem> Storage;
    rt::String Value;

    Path->clear();
    if (!Item)
        return E_INVALIDARG;
    HRESULT Status = Item->QueryInterface(__uuidof(ws::IStorageItem), Storage.PutVoid());
    if (SUCCEEDED(Status))
        Status = Storage->get_Path(Value.Put());
    if (FAILED(Status))
        return Status;
    if (Value.Empty())
        return E_INVALIDARG;
    try
    {
        Path->assign(Value.View());
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
    return S_OK;
}

/**
 * @brief
 * Reads the "Content Type" value of an extension from HKEY_CLASSES_ROOT; a missing value is an
 * empty content type.
 */
std::wstring
WsContentTypeFromExtension(
    _In_ PCWSTR Extension)
{
    WCHAR Value[260];
    DWORD Size = sizeof(Value);

    if (!*Extension || RegGetValueW(HKEY_CLASSES_ROOT, Extension, L"Content Type", RRF_RT_REG_SZ, nullptr, Value, &Size) != ERROR_SUCCESS)
        return std::wstring();
    return std::wstring(Value);
}
