/*
 * PROJECT:     ReactOS AppModel Deployment
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     appxreg, installs package files and registers loose layouts from the command line
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "appxdeploy.hpp"
#include <stdio.h>
#include <wchar.h>

namespace
{
    VOID
    Usage()
    {
        fwprintf(stderr,
                 L"Usage:\n"
                 L"  appxreg install <.msix, .appx or .msixbundle file>\n"
                 L"  appxreg register <folder> [-external <path>] [-nodevmode]\n"
                 L"  appxreg unregister <package full name>\n"
                 L"  appxreg list\n"
                 L"\n"
                 L"Every command also takes -root <HKCU\\key> and -folders <path>, which put the registration\n"
                 L"under that registry key and folder instead of the real store, classes and LocalAppData;\n"
                 L"installed packages then go to <path>\\WindowsApps.\n"
                 L"-nodevmode registers without development mode, like Add-AppxPackage -DisableDevelopmentMode.\n"
                 L"install takes unsigned or untrusted packages only in developer mode, without checking the signature.\n");
    }

    int
    Report(
        _In_ HRESULT Status,
        _In_ const std::wstring &Error)
    {
        if (SUCCEEDED(Status))
            return 0;
        if (Error.empty())
            fwprintf(stderr, L"appxreg: failed with 0x%08lx\n", Status);
        else
            fwprintf(stderr, L"appxreg: %ls (0x%08lx)\n", Error.c_str(), Status);
        return 1;
    }
}

int
wmain(
    _In_ int argc,
    _In_reads_(argc) wchar_t **argv)
{
    PCWSTR Command = nullptr;
    PCWSTR Target = nullptr;
    PCWSTR External = nullptr;
    PCWSTR RegistryRoot = nullptr;
    PCWSTR FolderRoot = nullptr;
    DWORD Options = 0;
    std::wstring Error;
    AxRoots Roots;
    HRESULT Status;

    for (int Index = 1; Index < argc; Index++)
    {
        PCWSTR Argument = argv[Index];
        bool HasValue = Index + 1 < argc;

        if (!_wcsicmp(Argument, L"-root") && HasValue)
            RegistryRoot = argv[++Index];
        else if (!_wcsicmp(Argument, L"-folders") && HasValue)
            FolderRoot = argv[++Index];
        else if (!_wcsicmp(Argument, L"-external") && HasValue)
            External = argv[++Index];
        else if (!_wcsicmp(Argument, L"-nodevmode"))
            Options |= AX_REGISTER_NO_DEVELOPMENT_MODE;
        else if (!Command)
            Command = Argument;
        else if (!Target)
            Target = Argument;
        else
            Command = nullptr;
    }
    if (!Command || (!Target && _wcsicmp(Command, L"list")))
    {
        Usage();
        return 2;
    }

    Status = Roots.Open(RegistryRoot, FolderRoot);
    if (FAILED(Status))
        return Report(Status, L"cannot open the registration roots");

    if (!_wcsicmp(Command, L"install"))
    {
        std::wstring FullName;
        DWORD Result;

        Status = AxInstallPackage(Roots, Target, FullName, &Result, Error);
        if (Result & AX_INSTALL_SIGNATURE_UNCHECKED)
            wprintf(L"Developer mode: the signature of %ls was not checked\n", Target);
        if (SUCCEEDED(Status))
            wprintf(L"Installed %ls\n", FullName.c_str());
        return Report(Status, Error);
    }
    if (!_wcsicmp(Command, L"register"))
    {
        std::wstring FullName;

        Status = AxRegisterPackage(Roots, Target, External, Options, FullName, Error);
        if (SUCCEEDED(Status))
            wprintf(L"Registered %ls\n", FullName.c_str());
        return Report(Status, Error);
    }
    if (!_wcsicmp(Command, L"unregister"))
    {
        Status = AxUnregisterPackage(Roots, Target, Error);
        if (SUCCEEDED(Status))
            wprintf(L"Unregistered %ls\n", Target);
        return Report(Status, Error);
    }
    if (!_wcsicmp(Command, L"list"))
    {
        std::vector<std::wstring> FullNames;

        Status = AxListPackages(Roots, FullNames);
        for (const auto &FullName : FullNames)
            wprintf(L"%ls\n", FullName.c_str());
        return Report(Status, L"cannot read the package store");
    }

    Usage();
    return 2;
}
