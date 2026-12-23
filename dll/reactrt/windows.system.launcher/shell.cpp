/*
 * PROJECT:     ReactOS Windows System Launcher
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Launching URIs, files and folders through the shell
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "launcher.hpp"

#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <strsafe.h>

namespace
{
    constexpr HRESULT NoAssociation = HRESULT_FROM_WIN32(ERROR_NO_ASSOCIATION);
    constexpr HRESULT Cancelled = HRESULT_FROM_WIN32(ERROR_CANCELLED);

    /* An association exists when the shell can name the command that opens the key */
    bool
    HasOpenCommand(
        _In_ PCWSTR Key)
    {
        WCHAR Command[MAX_PATH * 2];
        DWORD Length = ARRAYSIZE(Command);
        const HRESULT Status = AssocQueryStringW(ASSOCF_NOTRUNCATE, ASSOCSTR_COMMAND, Key, nullptr, Command, &Length);

        return SUCCEEDED(Status) || Status == E_POINTER;
    }

    /* The window dialogs of a launch belong to: the one the options name, else the caller's active window */
    HWND
    PickOwner(
        _In_ const LnLaunchSettings &Settings)
    {
        return Settings.Owner ? Settings.Owner : GetActiveWindow();
    }

    /* Asks the user before an untrusted launch goes ahead */
    bool
    ConfirmUntrusted(
        _In_opt_ HWND Owner,
        _In_ const std::wstring &Target)
    {
        WCHAR Title[128];
        WCHAR Format[256];
        WCHAR Text[1024];
        const HINSTANCE Module = LnInstance();

        if (!LoadStringW(Module, IDS_SWITCH_APPS_TITLE, Title, ARRAYSIZE(Title)) ||
            !LoadStringW(Module, IDS_SWITCH_APPS_TEXT, Format, ARRAYSIZE(Format)))
        {
            return false;
        }
        StringCchPrintfW(Text, ARRAYSIZE(Text), Format, Target.c_str());
        return MessageBoxW(Owner, Text, Title, MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES;
    }

    HRESULT
    Execute(
        _Inout_ SHELLEXECUTEINFOW &Info)
    {
        Info.cbSize = sizeof(Info);
        Info.fMask |= SEE_MASK_FLAG_NO_UI | SEE_MASK_NOASYNC;
        if (ShellExecuteExW(&Info))
            return S_OK;

        const DWORD Error = GetLastError();
        if (Error == ERROR_NO_ASSOCIATION)
            return NoAssociation;
        if (Error == ERROR_CANCELLED)
            return Cancelled;
        return HRESULT_FROM_WIN32(Error ? Error : ERROR_GEN_FAILURE);
    }

    /* Extension the MIME database gives a content type, empty when it knows none */
    std::wstring
    ExtensionForContentType(
        _In_ const std::wstring &ContentType)
    {
        std::wstring Key = L"MIME\\Database\\Content Type\\" + ContentType;
        WCHAR Extension[64];
        DWORD Size = sizeof(Extension);

        if (RegGetValueW(HKEY_CLASSES_ROOT, Key.c_str(), L"Extension", RRF_RT_REG_SZ, nullptr, Extension, &Size) != ERROR_SUCCESS)
            return std::wstring();
        return Extension;
    }
}

bool
LnSchemeHasHandler(
    _In_ const std::wstring &Scheme) noexcept
{
    return !Scheme.empty() && HasOpenCommand(Scheme.c_str());
}

bool
LnExtensionHasHandler(
    _In_ const std::wstring &Extension) noexcept
{
    return !Extension.empty() && HasOpenCommand(Extension.c_str());
}

HRESULT
LnShellLaunchUri(
    _In_ const std::wstring &Uri,
    _In_ const LnLaunchSettings &Settings) noexcept
{
    try
    {
        const size_t Colon = Uri.find(L':');
        if (Colon == std::wstring::npos || !LnSchemeHasHandler(Uri.substr(0, Colon)))
            return NoAssociation;

        const HWND Owner = PickOwner(Settings);
        if (Settings.TreatAsUntrusted && !ConfirmUntrusted(Owner, Uri))
            return Cancelled;

        SHELLEXECUTEINFOW Info = {};
        Info.hwnd = Owner;
        Info.lpFile = Uri.c_str();
        Info.nShow = SW_SHOWNORMAL;
        return Execute(Info);
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
}

HRESULT
LnShellLaunchFile(
    _In_ const std::wstring &Path,
    _In_ const LnLaunchSettings &Settings) noexcept
{
    try
    {
        const HWND Owner = PickOwner(Settings);

        /* The picker lets the user choose, so it runs even when nothing is registered yet */
        if (Settings.DisplayApplicationPicker)
        {
            if (Settings.TreatAsUntrusted && !ConfirmUntrusted(Owner, Path))
                return Cancelled;

            OPENASINFO Open = {};
            Open.pcszFile = Path.c_str();
            Open.oaifInFlags = OAIF_ALLOW_REGISTRATION | OAIF_EXEC;
            return SHOpenWithDialog(Owner, &Open);
        }

        /* A content type picks the handler of its extension instead of the file's own */
        std::wstring Extension;
        if (!Settings.ContentType.empty())
            Extension = ExtensionForContentType(Settings.ContentType);
        if (Extension.empty())
            Extension = PathFindExtensionW(Path.c_str());
        if (!LnExtensionHasHandler(Extension))
            return NoAssociation;

        if (Settings.TreatAsUntrusted && !ConfirmUntrusted(Owner, Path))
            return Cancelled;

        SHELLEXECUTEINFOW Info = {};
        Info.hwnd = Owner;
        Info.lpFile = Path.c_str();
        Info.nShow = SW_SHOWNORMAL;
        if (!Settings.ContentType.empty() && _wcsicmp(Extension.c_str(), PathFindExtensionW(Path.c_str())) != 0)
        {
            Info.fMask |= SEE_MASK_CLASSNAME;
            Info.lpClass = Extension.c_str();
        }

        const HRESULT Status = Execute(Info);
        if (SUCCEEDED(Status))
            SHAddToRecentDocs(SHARD_PATHW, Path.c_str());
        return Status;
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
}

HRESULT
LnShellOpenFolder(
    _In_ const std::wstring &Path,
    _In_ const std::vector<std::wstring> &Select,
    _In_opt_ HWND Owner) noexcept
{
    HRESULT Status;

    if (Select.empty())
    {
        SHELLEXECUTEINFOW Info = {};
        Info.hwnd = Owner;
        Info.lpVerb = L"open";
        Info.lpFile = Path.c_str();
        Info.nShow = SW_SHOWNORMAL;
        Status = Execute(Info);
    }
    else
    {
        /* Selection names the items as children of the folder */
        PIDLIST_ABSOLUTE Folder = nullptr;
        std::vector<PIDLIST_ABSOLUTE> Items;

        Status = SHParseDisplayName(Path.c_str(), nullptr, &Folder, 0, nullptr);
        if (SUCCEEDED(Status))
        {
            try
            {
                Items.reserve(Select.size());
                for (const std::wstring &Name : Select)
                {
                    PIDLIST_ABSOLUTE Item = nullptr;
                    if (SUCCEEDED(SHParseDisplayName(Name.c_str(), nullptr, &Item, 0, nullptr)))
                        Items.push_back(Item);
                }

                std::vector<PCUITEMID_CHILD> Children;
                for (PIDLIST_ABSOLUTE Item : Items)
                    Children.push_back(ILFindLastID(Item));
                Status = SHOpenFolderAndSelectItems(Folder, (UINT)Children.size(), Children.data(), 0);
            }
            catch (...)
            {
                Status = E_OUTOFMEMORY;
            }

            for (PIDLIST_ABSOLUTE Item : Items)
                ILFree(Item);
            ILFree(Folder);
        }
    }

    if (SUCCEEDED(Status))
        SHAddToRecentDocs(SHARD_PATHW, Path.c_str());
    return Status;
}
