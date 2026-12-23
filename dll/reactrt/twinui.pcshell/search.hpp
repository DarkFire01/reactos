/*
 * PROJECT:     ReactOS Immersive Shell
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Search experience interfaces of twinui.pcshell.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include "pcshell.hpp"
#include <windows.foundation.h>

/*
 * The Search experience manager contract, as the launcher and SearchHost see it on Windows 11 26100.
 * Names, IIDs and slot order follow the host's vtables.
 */

namespace SearchAbi = ABI::Windows::Foundation;

/* Windows.Internal.Shell.Experience.ICortanaShownEventArgs */
struct __declspec(uuid("9697311c-768a-4cd5-9b37-049855339820")) __declspec(novtable) ICortanaShownEventArgs : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE get_RectInCortanaVisibleMonitor(SearchAbi::Rect *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_ShouldPostSearchVisibility(boolean *Value) = 0;
};

struct ICortanaExperienceManager;

/* ITypedEventHandler<CortanaExperienceManager, IInspectable> */
struct __declspec(uuid("d388679f-7445-5bf2-bfd4-92804cd3399e")) __declspec(novtable) ICortanaEventHandler : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE Invoke(ICortanaExperienceManager *Sender, IInspectable *Args) = 0;
};

/* ITypedEventHandler<CortanaExperienceManager, ICortanaShownEventArgs> */
struct __declspec(uuid("083a4bb3-f424-53b4-a0d7-a8c3fc9924b9")) __declspec(novtable) ICortanaShownHandler : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE Invoke(ICortanaExperienceManager *Sender, ICortanaShownEventArgs *Args) = 0;
};

/* ITypedEventHandler<CortanaExperienceManager, Int32> */
struct __declspec(uuid("5a17985f-9315-5ee8-8bad-67d8ed4bcfd2")) __declspec(novtable) ICortanaResultHandler : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE Invoke(ICortanaExperienceManager *Sender, INT Result) = 0;
};

/* ITypedEventHandler<CortanaExperienceManager, Windows.Foundation.Rect> */
struct __declspec(uuid("b8110bbc-ba67-5f7d-a9e7-8322aa3a51b0")) __declspec(novtable) ICortanaRectHandler : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE Invoke(ICortanaExperienceManager *Sender, SearchAbi::Rect Rect) = 0;
};

/* ITypedEventHandler<CortanaExperienceManager, Windows.UI.WindowId> */
struct __declspec(uuid("09d4ff17-cf52-5ae6-ba9a-7f3818a77e71")) __declspec(novtable) ICortanaWindowHandler : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE Invoke(ICortanaExperienceManager *Sender, UINT64 Window) = 0;
};

/* CortanaAppTransitionType values the manager tests */
inline constexpr UINT CortanaTransitionNone = 1;
inline constexpr UINT CortanaTransitionFromFindInStart = 7;

/* ShellExperienceViewFocusOptions */
inline constexpr UINT SearchFocusTake = 0;
inline constexpr UINT SearchFocusStart = 1;
inline constexpr UINT SearchFocusNone = 2;

/* Windows.Internal.Shell.Experience.ICortanaExperienceManager */
struct __declspec(uuid("cc9f58c7-f178-47ce-b78c-6c5f88e13931")) __declspec(novtable) ICortanaExperienceManager : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE Prelaunch(boolean Enable) = 0;
    virtual HRESULT STDMETHODCALLTYPE Show(HSTRING Arguments, UINT Transition) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetPositioningAnchorRect(SearchAbi::Rect Anchor, SearchAbi::Rect Secondary) = 0;
    virtual HRESULT STDMETHODCALLTYPE ShowWithStart(boolean TakeFocus) = 0;
    virtual HRESULT STDMETHODCALLTYPE ShowWithStartWithFocusOption(UINT FocusOptions) = 0;
    virtual HRESULT STDMETHODCALLTYPE WorkAreaMayHaveChanged() = 0;
    virtual HRESULT STDMETHODCALLTYPE Hide() = 0;
    virtual HRESULT STDMETHODCALLTYPE HideWithArgs(HSTRING Arguments) = 0;
    virtual HRESULT STDMETHODCALLTYPE MinimizeToBoxMode() = 0;
    virtual HRESULT STDMETHODCALLTYPE TakeKeyboardFocus() = 0;
    virtual HRESULT STDMETHODCALLTYPE PrepareForAppTransition(UINT Transition) = 0;
    virtual HRESULT STDMETHODCALLTYPE CanTransitionFromStart(boolean *Allowed) = 0;
    /* Slot 18: a stub returning S_OK in both 26100 Search managers; its name is not known */
    virtual HRESULT STDMETHODCALLTYPE ReservedSlot() = 0;
    virtual HRESULT STDMETHODCALLTYPE PearlRectMayHaveChanged() = 0;
    virtual HRESULT STDMETHODCALLTYPE Uncloak() = 0;
    virtual HRESULT STDMETHODCALLTYPE get_SuggestionsShowing(boolean *Showing) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_IsExplicitDismissEnabled(boolean *Enabled) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_Shown(ICortanaShownHandler *Handler, EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_Shown(EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_Hidden(ICortanaEventHandler *Handler, EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_Hidden(EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_Destroyed(ICortanaEventHandler *Handler, EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_Destroyed(EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_SuggestionsShown(ICortanaEventHandler *Handler, EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_SuggestionsShown(EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_SuggestionsHidden(ICortanaEventHandler *Handler, EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_SuggestionsHidden(EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_SetForegroundFailed(ICortanaEventHandler *Handler, EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_SetForegroundFailed(EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_FocusNavigate(ICortanaEventHandler *Handler, EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_FocusNavigate(EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_StartAndCortanaDismissRequested(ICortanaEventHandler *Handler, EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_StartAndCortanaDismissRequested(EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_AppRequestedDismiss(ICortanaEventHandler *Handler, EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_AppRequestedDismiss(EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_AppRequestedTransition(ICortanaEventHandler *Handler, EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_AppRequestedTransition(EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_AppTransitionCompleted(ICortanaEventHandler *Handler, EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_AppTransitionCompleted(EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_LaunchResult(ICortanaResultHandler *Handler, EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_LaunchResult(EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_DeviceLocked(ICortanaEventHandler *Handler, EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_DeviceLocked(EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_DeviceUnlocked(ICortanaEventHandler *Handler, EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_DeviceUnlocked(EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_NotifyRelaunch(ICortanaRectHandler *Handler, EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_NotifyRelaunch(EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_WindowChanged(ICortanaWindowHandler *Handler, EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_WindowChanged(EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_ActivationCompleted(ICortanaEventHandler *Handler, EventRegistrationToken *Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_ActivationCompleted(EventRegistrationToken Token) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetWindowHandle(UINT64 *Window) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_LockCurtainShowing(boolean *Showing) = 0;
    virtual HRESULT STDMETHODCALLTYPE NotifyUIATreesUnlinked() = 0;
    virtual HRESULT STDMETHODCALLTYPE get_IsFindInStartView(boolean *FindInStart) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_LaunchSource(HSTRING *Source) = 0;
};

/* Windows.Internal.Shell.Experience.IInitializeTrustedComponentForegroundControl */
struct __declspec(uuid("5fefbb8e-82c3-4ec4-93a0-05c4b9fcd4cd")) __declspec(novtable) IInitializeTrustedComponentForegroundControl : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE InitializeTrustedComponentForegroundControl(IUnknown *Control) = 0;
    virtual HRESULT STDMETHODCALLTYPE ShutdownTrustedComponentForegroundControl() = 0;
};

/* IDeferralMessage: lets a deferral completed on any thread reach the manager's thread */
struct __declspec(uuid("d4211406-e345-4633-bd48-e4e2b0cec865")) __declspec(novtable) IDeferralMessage : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE PostDeferralMessage() = 0;
};

/* IImmersiveLauncherCortana: the launcher's Search entry points, called by Taskbar and Win+S */
struct __declspec(uuid("5ef7890f-319b-4259-8d0f-36e5ff0916ce")) __declspec(novtable) IImmersiveLauncherCortana : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE SetPositioningAnchorRect(RECT Anchor, RECT Secondary) = 0;
    virtual HRESULT STDMETHODCALLTYPE Show(HSTRING Arguments) = 0;
    virtual HRESULT STDMETHODCALLTYPE Hide() = 0;
    virtual HRESULT STDMETHODCALLTYPE Toggle(HSTRING Arguments) = 0;
    virtual HRESULT STDMETHODCALLTYPE IsCortanaShowing(BOOL *Showing) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetCortanaVisibleMonitor(HMONITOR *Monitor) = 0;
    virtual HRESULT STDMETHODCALLTYPE ResetCortanaRelaunchCount() = 0;
};

/* SID_ImmersiveLauncher, under which the launcher also answers IImmersiveLauncherCortana */
inline constexpr GUID SID_ImmersiveLauncherCortana = SID_LauncherService;

/*
 * The Search half of XamlLauncherState. The launcher owns one and forwards IImmersiveLauncherCortana
 * to it; it gets the Search manager from the shell's experience manager factory.
 */
HRESULT
CreateSearchLauncherState(
    _In_ IServiceProvider *Shell,
    _Outptr_ IImmersiveLauncherCortana **State) noexcept;

/* Drops the state's manager and event registrations */
VOID
CloseSearchLauncherState(
    _In_ IImmersiveLauncherCortana *State) noexcept;
