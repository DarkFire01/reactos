/*
 * PROJECT:     ReactOS Windows Storage
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     ms-appx and ms-appdata addresses, and the package folders behind them
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "storage.hpp"
#include <appmodel.h>

namespace
{
    using PackageInfoRoutine = LONG (WINAPI *)(UINT32, UINT32 *, BYTE *, UINT32 *);
    using OpenStateRoutine = PVOID (WINAPI *)(VOID);
    using StateFolderRoutine = BOOL (WINAPI *)(PVOID, ULONG, PWSTR, UINT32 *);
    using CloseStateRoutine = VOID (WINAPI *)(PVOID);

    /* The main package and the packages it depends on directly */
    constexpr UINT32 PackageGraphFlags = PACKAGE_FILTER_HEAD | PACKAGE_FILTER_DIRECT;

    enum class AppScheme
    {
        None,
        Package,
        Data
    };

    /* Ordinal comparison that ignores case */
    bool
    SameName(
        _In_ PCWSTR First,
        _In_ PCWSTR Second) noexcept
    {
        return CompareStringOrdinal(First, -1, Second, -1, TRUE) == CSTR_EQUAL;
    }

    FARPROC
    KernelRoutine(
        _In_ PCSTR Name) noexcept
    {
        HMODULE Kernel = GetModuleHandleW(L"kernel32.dll");
        return Kernel ? GetProcAddress(Kernel, Name) : nullptr;
    }

    AppScheme
    SchemeOf(
        _In_ wf::IUriRuntimeClass *Uri) noexcept
    {
        rt::String Scheme;

        if (FAILED(Uri->get_SchemeName(Scheme.Put())))
            return AppScheme::None;
        if (Scheme.View() == L"ms-appx")
            return AppScheme::Package;
        if (Scheme.View() == L"ms-appdata")
            return AppScheme::Data;
        return AppScheme::None;
    }

    int
    HexValue(
        _In_ WCHAR Char) noexcept
    {
        if (Char >= L'0' && Char <= L'9')
            return Char - L'0';
        if (Char >= L'a' && Char <= L'f')
            return Char - L'a' + 10;
        if (Char >= L'A' && Char <= L'F')
            return Char - L'A' + 10;
        return -1;
    }

    /* Appends Bytes, read as UTF-8, to Text and empties Bytes */
    HRESULT
    FlushBytes(
        _Inout_ std::string *Bytes,
        _Inout_ std::wstring *Text)
    {
        if (Bytes->empty())
            return S_OK;
        const int Needed = MultiByteToWideChar(CP_UTF8, 0, Bytes->data(), static_cast<int>(Bytes->size()), nullptr, 0);
        if (!Needed)
            return HRESULT_FROM_WIN32(GetLastError());
        const size_t Offset = Text->size();
        Text->resize(Offset + Needed);
        MultiByteToWideChar(CP_UTF8, 0, Bytes->data(), static_cast<int>(Bytes->size()), Text->data() + Offset, Needed);
        Bytes->clear();
        return S_OK;
    }

    /* Escaped bytes are read as UTF-8, and forward slashes become backslashes */
    HRESULT
    DecodePath(
        _In_ std::wstring_view Source,
        _Out_ std::wstring *Decoded)
    {
        std::string Bytes;
        HRESULT Status;

        Decoded->clear();
        for (size_t Index = 0; Index < Source.size(); Index++)
        {
            const WCHAR Char = Source[Index];
            if (Char == L'%' && Index + 2 < Source.size() && HexValue(Source[Index + 1]) >= 0 && HexValue(Source[Index + 2]) >= 0)
            {
                Bytes.push_back(static_cast<char>((HexValue(Source[Index + 1]) << 4) | HexValue(Source[Index + 2])));
                Index += 2;
                continue;
            }

            Status = FlushBytes(&Bytes, Decoded);
            if (FAILED(Status))
                return Status;
            Decoded->push_back(Char == L'/' ? L'\\' : Char);
        }
        return FlushBytes(&Bytes, Decoded);
    }

    /* The path of an address without its leading slash, decoded */
    HRESULT
    RelativePathOf(
        _In_ wf::IUriRuntimeClass *Uri,
        _Out_ std::wstring *Relative)
    {
        rt::String Path;

        HRESULT Status = Uri->get_Path(Path.Put());
        if (FAILED(Status))
            return Status;
        std::wstring_view Raw = Path.View();
        if (Raw.empty() || Raw[0] != L'/')
            return E_INVALIDARG;
        Raw.remove_prefix(1);
        return DecodePath(Raw, Relative);
    }

    std::wstring
    Join(
        _In_ const std::wstring &Folder,
        _In_ const std::wstring &Relative)
    {
        std::wstring Result(Folder);
        if (!Result.empty() && Result.back() != L'\\' && !Relative.empty())
            Result.push_back(L'\\');
        Result.append(Relative);
        return Result;
    }
}

/* An empty name means the main package; any other name must match a package in the graph */
HRESULT
WsGetPackagePath(
    _In_ std::wstring_view PackageName,
    _Out_ std::wstring *Path) noexcept
{
    auto GetInfo = reinterpret_cast<PackageInfoRoutine>(KernelRoutine("GetCurrentPackageInfo"));
    UINT32 Size = 0;
    UINT32 Count = 0;

    if (!GetInfo)
        return WsNoPackage;

    try
    {
        LONG Error = GetInfo(PackageGraphFlags, &Size, nullptr, &Count);
        if (Error != ERROR_INSUFFICIENT_BUFFER)
            return Error == ERROR_SUCCESS ? WsNoPackage : HRESULT_FROM_WIN32(Error);

        std::vector<BYTE> Buffer(Size);
        Error = GetInfo(PackageGraphFlags, &Size, Buffer.data(), &Count);
        if (Error != ERROR_SUCCESS)
            return HRESULT_FROM_WIN32(Error);
        if (!Count)
            return E_FAIL;

        const PACKAGE_INFO *Packages = reinterpret_cast<const PACKAGE_INFO *>(Buffer.data());
        UINT32 Found = 0;
        if (!PackageName.empty())
        {
            const std::wstring Wanted(PackageName);
            for (Found = 0; Found < Count; Found++)
            {
                if (Packages[Found].packageId.name && SameName(Packages[Found].packageId.name, Wanted.c_str()))
                    break;
            }
            if (Found == Count)
                return E_FAIL;
        }

        if (!Packages[Found].path)
            return E_FAIL;
        Path->assign(Packages[Found].path);
        return S_OK;
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
}

HRESULT
WsGetStateFolder(
    _In_ ULONG Bucket,
    _Out_ std::wstring *Path) noexcept
{
    auto Open = reinterpret_cast<OpenStateRoutine>(KernelRoutine("OpenState"));
    auto Folder = reinterpret_cast<StateFolderRoutine>(KernelRoutine("GetStateFolder"));
    auto Close = reinterpret_cast<CloseStateRoutine>(KernelRoutine("CloseState"));
    HRESULT Status;

    if (!Open || !Folder || !Close)
        return WsNoPackage;

    PVOID State = Open();
    if (!State)
    {
        const DWORD Error = GetLastError();
        return Error ? HRESULT_FROM_WIN32(Error) : WsNoPackage;
    }

    try
    {
        UINT32 Length = 0;
        if (Folder(State, Bucket, nullptr, &Length))
        {
            Status = E_UNEXPECTED;
        }
        else if (GetLastError() != ERROR_INSUFFICIENT_BUFFER)
        {
            Status = HRESULT_FROM_WIN32(GetLastError());
        }
        else
        {
            std::wstring Buffer(Length, L'\0');
            if (!Folder(State, Bucket, Buffer.data(), &Length))
            {
                Status = HRESULT_FROM_WIN32(GetLastError());
            }
            else
            {
                Buffer.resize(wcsnlen(Buffer.c_str(), Buffer.size()));
                *Path = std::move(Buffer);
                Status = S_OK;
            }
        }
    }
    catch (...)
    {
        Status = E_OUTOFMEMORY;
    }
    Close(State);
    return Status;
}

HRESULT
WsCheckAppUri(
    _In_ wf::IUriRuntimeClass *Uri) noexcept
{
    rt::String Path;
    std::wstring Checked;

    if (SchemeOf(Uri) == AppScheme::None)
        return E_INVALIDARG;
    const HRESULT Status = Uri->get_Path(Path.Put());
    if (FAILED(Status))
        return Status;
    return WsCheckPath(Path.View(), WsPathRelative | WsPathSlashes, &Checked);
}

/*
 * ms-appx paths are taken from the package folder as they are; resource qualifiers are not
 * resolved. ms-appdata paths start with the name of a state folder.
 */
HRESULT
WsResolveAppUri(
    _In_ wf::IUriRuntimeClass *Uri,
    _Out_ std::wstring *Path) noexcept
{
    static const struct
    {
        const wchar_t *Name;
        ULONG Bucket;
    } StateFolders[] = {
        { L"local", 1 },
        { L"roaming", 2 },
        { L"temp", 3 },
        { L"localcache", 4 },
    };

    try
    {
        std::wstring Relative;
        std::wstring Folder;
        rt::String Host;

        const AppScheme Scheme = SchemeOf(Uri);
        if (Scheme == AppScheme::None)
            return E_INVALIDARG;

        HRESULT Status = RelativePathOf(Uri, &Relative);
        if (SUCCEEDED(Status))
            Status = Uri->get_Host(Host.Put());
        if (FAILED(Status))
            return Status;

        if (Scheme == AppScheme::Package)
        {
            Status = WsGetPackagePath(Host.View(), &Folder);
            if (FAILED(Status))
                return Status;
            *Path = Join(Folder, Relative);
            return S_OK;
        }

        /* The host, when there is one, has to name the package too */
        if (!Host.View().empty())
        {
            Status = WsGetPackagePath(Host.View(), &Folder);
            if (FAILED(Status))
                return Status;
        }

        const size_t Slash = Relative.find(L'\\');
        const std::wstring First = Relative.substr(0, Slash);
        const std::wstring Rest = Slash == std::wstring::npos ? std::wstring() : Relative.substr(Slash + 1);
        for (const auto &Entry : StateFolders)
        {
            if (!SameName(First.c_str(), Entry.Name))
                continue;
            Status = WsGetStateFolder(Entry.Bucket, &Folder);
            if (FAILED(Status))
                return Status;
            *Path = Join(Folder, Rest);
            return S_OK;
        }
        return E_INVALIDARG;
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
}
