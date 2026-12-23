/*
 * PROJECT:     ReactOS AppModel Deployment
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     App execution aliases in %LOCALAPPDATA%\Microsoft\WindowsApps
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "precomp.hpp"
#include <winioctl.h>
#include <reactos/appexecalias.h>

namespace
{
    /* Layout 3: family name, AUMID, target and application type */
    const ULONG LinkVersion = 3;

    /* Application type of a full trust desktop application */
    const WCHAR DesktopApplication[] = L"0";

    /* Tag, data length and a reserved word come before the data */
    const ULONG ReparseHeaderSize = 8;

    /* The most data a reparse point holds */
    const ULONG MaxReparseData = 16 * 1024 - ReparseHeaderSize;

    /* Volumes without reparse points get a copy of this launcher with the link data appended */
    const WCHAR LauncherName[] = L"\\appxalias.exe";

    VOID
    AppendString(
        _Inout_ std::vector<BYTE> &Data,
        _In_ const std::wstring &Text)
    {
        const BYTE *Start = (const BYTE *)Text.c_str();

        Data.insert(Data.end(), Start, Start + (Text.size() + 1) * sizeof(WCHAR));
    }

    std::vector<BYTE>
    BuildLink(
        _In_ const std::wstring &FamilyName,
        _In_ const std::wstring &Aumid,
        _In_ const std::wstring &Target)
    {
        std::vector<BYTE> Data(sizeof(LinkVersion));

        memcpy(Data.data(), &LinkVersion, sizeof(LinkVersion));
        AppendString(Data, FamilyName);
        AppendString(Data, Aumid);
        AppendString(Data, Target);
        AppendString(Data, DesktopApplication);
        return Data;
    }

    /* The first string of link data, the family name */
    bool
    LinkFamily(
        _In_reads_bytes_(Size) const BYTE *Data,
        _In_ ULONG Size,
        _Out_ std::wstring &FamilyName)
    {
        ULONG Version;
        PCWSTR Text;
        size_t Chars;

        FamilyName.clear();
        if (Size < sizeof(Version) + sizeof(WCHAR))
            return false;
        memcpy(&Version, Data, sizeof(Version));
        if (Version != LinkVersion)
            return false;
        Text = (PCWSTR)(Data + sizeof(Version));
        Chars = (Size - sizeof(Version)) / sizeof(WCHAR);
        FamilyName.assign(Text, wcsnlen(Text, Chars));
        return FamilyName.size() < Chars;
    }

    bool
    IsUnsupported(
        _In_ DWORD Error)
    {
        return Error == ERROR_INVALID_FUNCTION || Error == ERROR_NOT_SUPPORTED || Error == ERROR_INVALID_PARAMETER ||
               Error == ERROR_NOT_A_REPARSE_POINT;
    }

    /* Writes Path as an IO_REPARSE_TAG_APPEXECLINK reparse point, like the deployment service does */
    DWORD
    WriteReparseLink(
        _In_ const std::wstring &Path,
        _In_ const std::vector<BYTE> &Link)
    {
        std::vector<BYTE> Buffer(ReparseHeaderSize + Link.size());
        ULONG Tag = IO_REPARSE_TAG_APPEXECLINK;
        USHORT Length = (USHORT)Link.size();
        DWORD Returned;
        DWORD Error = ERROR_SUCCESS;
        HANDLE File;

        if (Link.size() > MaxReparseData)
            return ERROR_INVALID_PARAMETER;
        memcpy(&Buffer[0], &Tag, sizeof(Tag));
        memcpy(&Buffer[4], &Length, sizeof(Length));
        memcpy(&Buffer[ReparseHeaderSize], Link.data(), Link.size());

        File = CreateFileW(Path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                           FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        if (File == INVALID_HANDLE_VALUE)
            return GetLastError();
        if (!DeviceIoControl(File, FSCTL_SET_REPARSE_POINT, Buffer.data(), (DWORD)Buffer.size(), nullptr, 0, &Returned,
                             nullptr))
        {
            Error = GetLastError();
        }
        CloseHandle(File);
        if (Error != ERROR_SUCCESS)
            DeleteFileW(Path.c_str());
        return Error;
    }

    /* A copy of the launcher with the link data and a trailer appended past the image */
    DWORD
    WriteLauncherLink(
        _In_ const std::wstring &Path,
        _In_ const std::vector<BYTE> &Link)
    {
        WCHAR Launcher[MAX_PATH];
        APPEXEC_LAUNCHER_TRAILER End;
        DWORD Written;
        DWORD Error = ERROR_SUCCESS;
        HANDLE File;
        UINT Used;

        Used = GetSystemDirectoryW(Launcher, RTL_NUMBER_OF(Launcher) - RTL_NUMBER_OF(LauncherName));
        if (!Used || Used >= RTL_NUMBER_OF(Launcher) - RTL_NUMBER_OF(LauncherName))
            return ERROR_PATH_NOT_FOUND;
        wcscat(Launcher, LauncherName);
        if (!CopyFileW(Launcher, Path.c_str(), FALSE))
            return GetLastError();

        End.Length = (ULONG)Link.size();
        End.Tag = IO_REPARSE_TAG_APPEXECLINK;
        memcpy(End.Magic, APPEXEC_LAUNCHER_MAGIC, sizeof(End.Magic));

        File = CreateFileW(Path.c_str(), FILE_APPEND_DATA | SYNCHRONIZE, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL,
                           nullptr);
        if (File == INVALID_HANDLE_VALUE)
        {
            Error = GetLastError();
        }
        else
        {
            if (!WriteFile(File, Link.data(), (DWORD)Link.size(), &Written, nullptr) || Written != Link.size() ||
                !WriteFile(File, &End, sizeof(End), &Written, nullptr) || Written != sizeof(End))
            {
                Error = GetLastError();
            }
            CloseHandle(File);
        }
        if (Error != ERROR_SUCCESS)
            DeleteFileW(Path.c_str());
        return Error;
    }

    /* The family an alias file belongs to, read from either kind of link */
    bool
    ReadLinkFamily(
        _In_ const std::wstring &Path,
        _Out_ std::wstring &FamilyName)
    {
        std::vector<BYTE> Buffer(ReparseHeaderSize + MaxReparseData);
        LARGE_INTEGER Size;
        LARGE_INTEGER Offset;
        APPEXEC_LAUNCHER_TRAILER End;
        DWORD Returned;
        bool Found = false;
        HANDLE File;

        FamilyName.clear();
        File = CreateFileW(Path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                           FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        if (File == INVALID_HANDLE_VALUE)
            return false;

        if (DeviceIoControl(File, FSCTL_GET_REPARSE_POINT, nullptr, 0, Buffer.data(), (DWORD)Buffer.size(), &Returned,
                            nullptr))
        {
            ULONG Tag;
            USHORT Length;

            memcpy(&Tag, &Buffer[0], sizeof(Tag));
            memcpy(&Length, &Buffer[4], sizeof(Length));
            if (Tag == IO_REPARSE_TAG_APPEXECLINK && Returned >= ReparseHeaderSize + Length)
                Found = LinkFamily(&Buffer[ReparseHeaderSize], Length, FamilyName);
        }
        else if (GetFileSizeEx(File, &Size) && Size.QuadPart > (LONGLONG)sizeof(End))
        {
            Offset.QuadPart = Size.QuadPart - sizeof(End);
            if (SetFilePointerEx(File, Offset, nullptr, FILE_BEGIN) &&
                ReadFile(File, &End, sizeof(End), &Returned, nullptr) && Returned == sizeof(End) &&
                !memcmp(End.Magic, APPEXEC_LAUNCHER_MAGIC, sizeof(End.Magic)) && End.Tag == IO_REPARSE_TAG_APPEXECLINK &&
                End.Length <= MaxReparseData && End.Length <= Offset.QuadPart)
            {
                Offset.QuadPart -= End.Length;
                if (SetFilePointerEx(File, Offset, nullptr, FILE_BEGIN) &&
                    ReadFile(File, Buffer.data(), End.Length, &Returned, nullptr) && Returned == End.Length)
                {
                    Found = LinkFamily(Buffer.data(), End.Length, FamilyName);
                }
            }
        }
        CloseHandle(File);
        return Found;
    }

    /* A reparse point where the volume has them, a launcher copy where it does not */
    HRESULT
    WriteAlias(
        _In_ const std::wstring &Path,
        _In_ const std::vector<BYTE> &Link)
    {
        DWORD Error;

        if (!DeleteFileW(Path.c_str()) && GetLastError() != ERROR_FILE_NOT_FOUND)
            return HRESULT_FROM_WIN32(GetLastError());

        Error = WriteReparseLink(Path, Link);
        if (IsUnsupported(Error))
        {
            OutputDebugStringW(AxFormat(L"appxdeploy: no reparse points for %ls (%lu), writing a launcher\n",
                                        Path.c_str(), Error).c_str());
            Error = WriteLauncherLink(Path, Link);
        }
        return HRESULT_FROM_WIN32(Error);
    }

    HRESULT
    CreateFolder(
        _In_ const std::wstring &Path)
    {
        if (CreateDirectoryW(Path.c_str(), nullptr) || GetLastError() == ERROR_ALREADY_EXISTS)
            return S_OK;
        return HRESULT_FROM_WIN32(GetLastError());
    }

    /* Puts the alias folder on the user's PATH the way the default profile has it on Windows */
    HRESULT
    AddToUserPath(
        _In_ const AxRoots &Roots)
    {
        static const WCHAR Folder[] = L"%USERPROFILE%\\AppData\\Local\\Microsoft\\WindowsApps";
        std::wstring Expanded = Roots.LocalAppData() + L"\\Microsoft\\WindowsApps";
        std::wstring Current;
        std::wstring Search;
        AxKey Environment;
        LONG Status;

        Status = Environment.Create(Roots.User(), L"Environment");
        if (Status != ERROR_SUCCESS)
            return HRESULT_FROM_WIN32(Status);
        Status = Environment.ReadString(L"Path", Current);
        if (Status != ERROR_SUCCESS && Status != ERROR_FILE_NOT_FOUND)
            return HRESULT_FROM_WIN32(Status);

        Search = L";" + Current + L";";
        for (WCHAR &Char : Search)
            Char = towlower(Char);
        for (std::wstring Entry : { std::wstring(Folder), Expanded })
        {
            for (WCHAR &Char : Entry)
                Char = towlower(Char);
            if (Search.find(L";" + Entry + L";") != std::wstring::npos ||
                Search.find(L";" + Entry + L"\\;") != std::wstring::npos)
            {
                return S_OK;
            }
        }

        if (!Current.empty() && Current.back() != L';')
            Current += L";";
        Current += Roots.TestFolders() ? Expanded : std::wstring(Folder);
        return HRESULT_FROM_WIN32(Environment.SetString(L"Path", Current, REG_EXPAND_SZ));
    }

    bool
    IsDesktopApplication(
        _In_ const AxApplication &Application)
    {
        if (!Application.RuntimeBehavior.empty())
            return Application.RuntimeBehavior == L"packagedClassicApp" || Application.RuntimeBehavior == L"win32App";
        return Application.EntryPoint == L"Windows.FullTrustApplication";
    }
}

HRESULT
AxWriteAliases(
    _In_ const AxRoots &Roots,
    _In_ const AxManifest &Manifest)
{
    std::wstring Root = Roots.LocalAppData() + L"\\Microsoft\\WindowsApps";
    std::wstring Family = Root + L"\\" + Manifest.FamilyName;
    bool Any = false;
    HRESULT Status;

    for (const auto &Application : Manifest.Applications)
    {
        if (!Application.Aliases.empty() && !IsDesktopApplication(Application))
        {
            OutputDebugStringW(AxFormat(L"appxdeploy: aliases of %ls!%ls skipped, only full trust applications get them\n",
                                        Manifest.FamilyName.c_str(), Application.Id.c_str()).c_str());
            continue;
        }
        for (const auto &Alias : Application.Aliases)
        {
            const std::wstring &Executable = Alias.Executable.empty() ? Application.Executable : Alias.Executable;
            std::vector<BYTE> Link;

            if (Executable.empty())
                continue;
            if (!Any)
            {
                Status = CreateFolder(Roots.LocalAppData() + L"\\Microsoft");
                if (SUCCEEDED(Status))
                    Status = CreateFolder(Root);
                if (SUCCEEDED(Status))
                    Status = CreateFolder(Family);
                if (FAILED(Status))
                    return Status;
                Any = true;
            }

            Link = BuildLink(Manifest.FamilyName, Manifest.FamilyName + L"!" + Application.Id,
                             Manifest.Folder + L"\\" + Executable);

            /* The family folder always holds the alias; the shared one unless another family took the name */
            Status = WriteAlias(Family + L"\\" + Alias.Name, Link);
            if (SUCCEEDED(Status))
            {
                std::wstring Shared = Root + L"\\" + Alias.Name;
                std::wstring Owner;

                if (GetFileAttributesW(Shared.c_str()) != INVALID_FILE_ATTRIBUTES && ReadLinkFamily(Shared, Owner) &&
                    _wcsicmp(Owner.c_str(), Manifest.FamilyName.c_str()))
                {
                    OutputDebugStringW(AxFormat(L"appxdeploy: alias %ls belongs to %ls, keeping it\n", Alias.Name.c_str(),
                                                Owner.c_str()).c_str());
                }
                else
                {
                    Status = WriteAlias(Shared, Link);
                }
            }
            if (FAILED(Status))
                return Status;
        }
    }
    return Any ? AddToUserPath(Roots) : S_OK;
}

HRESULT
AxDeleteAliases(
    _In_ const AxRoots &Roots,
    _In_ const std::wstring &FamilyName)
{
    std::wstring Root = Roots.LocalAppData() + L"\\Microsoft\\WindowsApps";
    std::wstring Family = Root + L"\\" + FamilyName;
    WIN32_FIND_DATAW Found;
    HANDLE Search;

    Search = FindFirstFileW((Family + L"\\*").c_str(), &Found);
    if (Search == INVALID_HANDLE_VALUE)
        return S_OK;
    do
    {
        std::wstring Shared = Root + L"\\" + Found.cFileName;
        std::wstring Owner;

        if (Found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            continue;
        if (ReadLinkFamily(Shared, Owner) && !_wcsicmp(Owner.c_str(), FamilyName.c_str()))
            DeleteFileW(Shared.c_str());
    } while (FindNextFileW(Search, &Found));
    FindClose(Search);
    return AxDeleteTree(Family);
}
