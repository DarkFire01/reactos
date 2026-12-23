/*
 * PROJECT:     ReactOS Windows.UI.Xaml.Phone
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Activation entry points of Windows.UI.Xaml.Phone.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "phone.hpp"

namespace
{
    const rt::ClassEntry PhoneClasses[] = {
        { L"Windows.UI.Xaml.Automation.Peers.PivotAutomationPeer", phone::CreatePivotAutomationPeerFactory },
        { L"Windows.UI.Xaml.Automation.Peers.PivotItemAutomationPeer", phone::CreatePivotItemAutomationPeerFactory },
        { L"Windows.UI.Xaml.Automation.Peers.PivotItemDataAutomationPeer", phone::CreatePivotItemDataAutomationPeerFactory },
        { L"Windows.UI.Xaml.Controls.DatePickedEventArgs", phone::CreateDatePickedEventArgsFactory },
        { L"Windows.UI.Xaml.Controls.DatePickerFlyout", phone::CreateDatePickerFlyoutFactory },
        { L"Windows.UI.Xaml.Controls.DatePickerFlyoutItem", phone::CreateDatePickerFlyoutItemFactory },
        { L"Windows.UI.Xaml.Controls.DatePickerFlyoutPresenter", phone::CreateDatePickerFlyoutPresenterFactory },
        { L"Windows.UI.Xaml.Controls.ItemsPickedEventArgs", phone::CreateItemsPickedEventArgsFactory },
        { L"Windows.UI.Xaml.Controls.ListPickerFlyout", phone::CreateListPickerFlyoutFactory },
        { L"Windows.UI.Xaml.Controls.ListPickerFlyoutPresenter", phone::CreateListPickerFlyoutPresenterFactory },
        { L"Windows.UI.Xaml.Controls.PickerConfirmedEventArgs", phone::CreatePickerConfirmedEventArgsFactory },
        { L"Windows.UI.Xaml.Controls.PickerFlyout", phone::CreatePickerFlyoutFactory },
        { L"Windows.UI.Xaml.Controls.PickerFlyoutPresenter", phone::CreatePickerFlyoutPresenterFactory },
        { L"Windows.UI.Xaml.Controls.Pivot", phone::CreatePivotFactory },
        { L"Windows.UI.Xaml.Controls.PivotItem", phone::CreatePivotItemFactory },
        { L"Windows.UI.Xaml.Controls.PivotItemEventArgs", phone::CreatePivotItemEventArgsFactory },
        { L"Windows.UI.Xaml.Controls.TimePickedEventArgs", phone::CreateTimePickedEventArgsFactory },
        { L"Windows.UI.Xaml.Controls.TimePickerFlyout", phone::CreateTimePickerFlyoutFactory },
        { L"Windows.UI.Xaml.Controls.TimePickerFlyoutPresenter", phone::CreateTimePickerFlyoutPresenterFactory },
        { L"Windows.UI.Xaml.Controls.Primitives.JumpListItemBackgroundConverter", phone::CreateJumpListItemBackgroundConverterFactory },
        { L"Windows.UI.Xaml.Controls.Primitives.JumpListItemForegroundConverter", phone::CreateJumpListItemForegroundConverterFactory },
        { L"Windows.UI.Xaml.Controls.Primitives.LoopingSelector", phone::CreateLoopingSelectorFactory },
        { L"Windows.UI.Xaml.Controls.Primitives.PickerFlyoutBase", phone::CreatePickerFlyoutBaseFactory },
        { L"Windows.UI.Xaml.Controls.Primitives.PivotHeaderItem", phone::CreatePivotHeaderItemFactory },
        { L"Windows.UI.Xaml.Controls.Primitives.PivotHeaderPanel", phone::CreatePivotHeaderPanelFactory },
        { L"Windows.UI.Xaml.Controls.Primitives.PivotPanel", phone::CreatePivotPanelFactory },
        { L"Windows.UI.Xaml.Media.Animation.CommonNavigationTransitionInfo", phone::CreateCommonNavigationTransitionInfoFactory },
        { L"Windows.UI.Xaml.Media.Animation.ContinuumNavigationTransitionInfo", phone::CreateContinuumNavigationTransitionInfoFactory },
        { L"Windows.UI.Xaml.Media.Animation.DrillInNavigationTransitionInfo", phone::CreateDrillInNavigationTransitionInfoFactory },
        { L"Windows.UI.Xaml.Media.Animation.EntranceNavigationTransitionInfo", phone::CreateEntranceNavigationTransitionInfoFactory },
        { L"Windows.UI.Xaml.Media.Animation.NavigationThemeTransition", phone::CreateNavigationThemeTransitionFactory },
        { L"Windows.UI.Xaml.Media.Animation.SlideNavigationTransitionInfo", phone::CreateSlideNavigationTransitionInfoFactory },
        { L"Windows.UI.Xaml.Media.Animation.SuppressNavigationTransitionInfo", phone::CreateSuppressNavigationTransitionInfoFactory },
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
    UNREFERENCED_PARAMETER(Reserved);

    if (Reason == DLL_PROCESS_ATTACH)
    {
        phone::Instance = Instance;
        return TRUE;
    }
    return TRUE;
}

/* A bad class name is reported with the parameter name Windows uses */
extern "C"
HRESULT
WINAPI
DllGetActivationFactory(
    _In_ HSTRING ClassId,
    _Outptr_ IActivationFactory **Factory)
{
    if (!Factory)
        return E_POINTER;
    *Factory = nullptr;

    if (WindowsIsStringEmpty(ClassId) || rt::HasEmbeddedNull(ClassId))
    {
        RoOriginateError(E_INVALIDARG, rt::StringReference(L"activatibleClassId").Get());
        return E_INVALIDARG;
    }

    const HRESULT Status = rt::GetActivationFactory(PhoneClasses, ClassId, Factory);
    if (Status == CLASS_E_CLASSNOTAVAILABLE)
        RoOriginateError(Status, ClassId);
    return Status;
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
