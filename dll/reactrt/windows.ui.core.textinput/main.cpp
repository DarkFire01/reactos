/*
 * PROJECT:     ReactOS Text Input Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Activation entry points of Windows.UI.Core.TextInput.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "textinput.hpp"

namespace
{
    const rt::ClassEntry CtiClasses[] = {
        { L"Windows.UI.Text.Core.CoreTextServicesConstants", CtiCreateServicesConstantsFactory },
        { L"Windows.UI.Text.Core.CoreTextServicesManager", CtiCreateServicesManagerFactory },
        { L"Windows.UI.Text.Core.CoreTextTextFormat", CtiCreateTextFormatFactory },
        { L"Windows.UI.Input.Preview.Text.TextInputService", CtiCreateTextInputServiceFactory },
        { L"Windows.UI.ViewManagement.Core.CoreFrameworkInputView", CtiCreateFrameworkInputViewFactory },
        { L"Windows.UI.ViewManagement.Core.CoreInputView", CtiCreateInputViewFactory },
    };
}

extern "C"
BOOL
WINAPI
DllMain(
    _In_ HINSTANCE Instance,
    _In_ DWORD Reason,
    _In_opt_ LPVOID Reserved)
{
    UNREFERENCED_PARAMETER(Instance);
    UNREFERENCED_PARAMETER(Reason);
    UNREFERENCED_PARAMETER(Reserved);

    return TRUE;
}

extern "C"
HRESULT
WINAPI
DllGetActivationFactory(
    _In_ HSTRING ClassId,
    _Outptr_ IActivationFactory **Factory)
{
    return rt::GetActivationFactory(CtiClasses, ClassId, Factory);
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

/* Ordinal 1500, called by CoreWindow and component input sources for the producer of their consumer */
extern "C"
HRESULT
WINAPI
PrivateCreateTextInputProducer(
    _In_ IUnknown *Consumer,
    _Outptr_result_maybenull_ IUnknown **Producer)
{
    if (!Consumer || !Producer)
        return E_INVALIDARG;

    /* A consumer the text input stack declines gets no producer, which is not an error */
    const HRESULT Status = CtiCreateTextInputProducer(Consumer, Producer);
    if (Status == static_cast<HRESULT>(0x80400007))
    {
        *Producer = nullptr;
        return S_OK;
    }
    return Status;
}

/* Ordinal 1501, called by CoreWindowSite for the site its consumer site connects to */
extern "C"
HRESULT
WINAPI
PrivateCreateTextInputProducerSite(
    _In_ BOOLEAN ForComponent,
    _Outptr_ IUnknown **Site)
{
    if (!Site)
        return E_INVALIDARG;
    return CtiCreateTextInputProducerSite(ForComponent, Site);
}

/* Ordinal 1502, called by the input processor for the context of a keyboard language */
extern "C"
HRESULT
WINAPI
PrivateCreateInputMethodContext(
    _Outptr_result_maybenull_ IUnknown **Context,
    _In_ ULONG Id,
    _In_opt_ VOID *KeyboardControl)
{
    return CtiCreateInputMethodContext(Id, KeyboardControl, Context);
}

/* Ordinal 1503; the IME client joins the text input IME server, which this system does not run */
extern "C"
HRESULT
WINAPI
PrivateCreateImeClient(
    _Outptr_ IUnknown **Client)
{
    *Client = nullptr;
    return E_NOTIMPL;
}
