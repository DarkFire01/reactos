/*
 * PROJECT:     ReactOS Shell Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Activation entry points of twinapi.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "twinapi.hpp"

namespace
{
    const rt::ClassEntry TwClasses[] = {
        { L"Windows.UI.ApplicationSettings.SettingsPane", TwCreateSettingsPaneFactory },
        { L"Windows.UI.ViewManagement.InputPane", TwCreateInputPaneFactory },
        { L"Windows.ApplicationModel.Search.Core.SearchSuggestionManager", TwCreateSearchSuggestionManagerFactory },
        { L"Windows.ApplicationModel.Search.SearchQueryLinguisticDetails", TwCreateSearchQueryLinguisticDetailsFactory },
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
    return rt::GetActivationFactory(TwClasses, ClassId, Factory);
}

extern "C"
HRESULT
WINAPI
DllGetClassObject(
    _In_ REFCLSID ClassId,
    _In_ REFIID Iid,
    _Outptr_ LPVOID *Object)
{
    if (!Object)
        return E_POINTER;
    *Object = nullptr;

    if (IsEqualCLSID(ClassId, TwFrameworkInputPaneClass))
        return TwCreateFrameworkInputPaneClassFactory(Iid, Object);
    return TwGetClassObject(ClassId, Iid, Object);
}

extern "C"
HRESULT
WINAPI
DllCanUnloadNow(VOID)
{
    return rt::CanUnloadNow();
}
