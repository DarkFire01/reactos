/*
 * PROJECT:     ReactOS Windows.UI.Popups
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Activation entry points of Windows.UI.Immersive.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "popups.hpp"

HINSTANCE PopInstance;

namespace
{
    const rt::ClassEntry PopClasses[] = {
        { L"Windows.UI.Popups.MessageDialog", PopCreateMessageDialogFactory },
        { L"Windows.UI.Popups.PopupMenu", PopCreatePopupMenuFactory },
        { L"Windows.UI.Popups.UICommand", PopCreateCommandFactory },
        { L"Windows.UI.Popups.UICommandSeparator", PopCreateSeparatorFactory },
    };
}

HRESULT
PopLoadString(
    _In_ UINT Id,
    _Out_ rt::String &Text)
{
    PCWSTR Buffer = nullptr;
    const int Length = LoadStringW(PopInstance, Id, reinterpret_cast<LPWSTR>(&Buffer), 0);

    if (Length <= 0)
        return Text.Set(std::wstring_view());
    return Text.Set(std::wstring_view(Buffer, Length));
}

/* Attaches the message the host gives for this failure and hands the error back */
HRESULT
PopOriginate(
    _In_ HRESULT Status,
    _In_ UINT MessageId)
{
    rt::String Message;

    if (SUCCEEDED(PopLoadString(MessageId, Message)))
        RoOriginateError(Status, Message.Get());
    return Status;
}

HWND
PopCoreWindowForThread(VOID)
{
    rt::ComPtr<wuc::ICoreWindowStatic> Statics;
    rt::ComPtr<wuc::ICoreWindow> Window;
    rt::ComPtr<ICoreWindowInterop> Interop;
    const rt::StringReference Name(L"Windows.UI.Core.CoreWindow");
    HWND Handle = nullptr;

    if (FAILED(RoGetActivationFactory(Name.Get(), __uuidof(wuc::ICoreWindowStatic), Statics.PutVoid())))
        return nullptr;
    if (FAILED(Statics->GetForCurrentThread(Window.Put())) || !Window)
        return nullptr;
    if (FAILED(Window.As(Interop)) || FAILED(Interop->get_WindowHandle(&Handle)))
        return nullptr;
    return Handle;
}

extern "C"
BOOL
WINAPI
DllMain(
    _In_ HINSTANCE Instance,
    _In_ DWORD Reason,
    _In_opt_ LPVOID Reserved)
{
    UNREFERENCED_PARAMETER(Reserved);

    if (Reason == DLL_PROCESS_ATTACH)
    {
        PopInstance = Instance;
        return TRUE;
    }
    return TRUE;
}

extern "C"
HRESULT
WINAPI
DllGetActivationFactory(
    _In_ HSTRING ClassId,
    _Outptr_ IActivationFactory **Factory)
{
    return rt::GetActivationFactory(PopClasses, ClassId, Factory);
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
