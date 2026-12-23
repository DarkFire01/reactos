/*
 * PROJECT:     ReactOS Windows System Launcher
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Activation entry points and error helpers of Windows.System.Launcher.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "launcher.hpp"

namespace
{
    HINSTANCE Instance;

    /* The brokered and internal launcher classes need services this system does not have */
    const rt::ClassEntry LnClasses[] = {
        { L"Windows.System.FolderLauncherOptions", LnCreateFolderLauncherOptionsFactory },
        { L"Windows.System.Launcher", LnCreateLauncherFactory },
        { L"Windows.System.LauncherOptions", LnCreateLauncherOptionsFactory },
    };
}

HINSTANCE
LnInstance(VOID) noexcept
{
    return Instance;
}

HRESULT
LnOriginateResourceError(
    _In_ HRESULT Status,
    _In_ UINT StringId) noexcept
{
    PCWSTR Text = nullptr;
    const int Length = LoadStringW(Instance, StringId, reinterpret_cast<PWSTR>(&Text), 0);

    if (Length > 0)
    {
        HSTRING_HEADER Header;
        HSTRING Message = nullptr;
        if (SUCCEEDED(WindowsCreateStringReference(Text, (UINT32)Length, &Header, &Message)))
        {
            RoOriginateError(Status, Message);
            return Status;
        }
    }
    RoOriginateError(Status, nullptr);
    return Status;
}

HRESULT
LnOriginateArgumentError(
    _In_ HRESULT Status,
    _In_ PCWSTR Name) noexcept
{
    RoOriginateError(Status, rt::StringReference(Name).Get());
    return Status;
}

extern "C"
BOOL
WINAPI
DllMain(
    _In_ HINSTANCE Module,
    _In_ DWORD Reason,
    _In_opt_ LPVOID Reserved)
{
    UNREFERENCED_PARAMETER(Reserved);

    if (Reason == DLL_PROCESS_ATTACH)
        Instance = Module;
    return TRUE;
}

extern "C"
HRESULT
WINAPI
DllGetActivationFactory(
    _In_ HSTRING ClassId,
    _Outptr_ IActivationFactory **Factory)
{
    return rt::GetActivationFactory(LnClasses, ClassId, Factory);
}

/* The module has no classic COM classes */
extern "C"
HRESULT
WINAPI
DllGetClassObject(
    _In_ REFCLSID ClassId,
    _In_ REFIID Iid,
    _Outptr_ LPVOID *Object)
{
    UNREFERENCED_PARAMETER(ClassId);
    UNREFERENCED_PARAMETER(Iid);

    if (!Object)
        return E_POINTER;
    *Object = nullptr;
    return CLASS_E_CLASSNOTAVAILABLE;
}

extern "C"
HRESULT
WINAPI
DllCanUnloadNow(VOID)
{
    return rt::CanUnloadNow();
}
