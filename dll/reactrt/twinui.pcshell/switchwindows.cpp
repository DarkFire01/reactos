/*
 * PROJECT:     ReactOS Immersive Shell
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Which windows the switchers list, in what order, and how they are switched to and closed
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "multitaskingview.hpp"
#include <dwmapi.h>

extern "C" BOOL WINAPI IsWindowInDestroy(HWND Window);

namespace
{
    /* CLASSIC_WINDOW_STATE */
    constexpr ULONG StateTray = 0x01;
    constexpr ULONG StatePseudoTray = 0x02;
    constexpr ULONG StateOwned = 0x04;
    constexpr ULONG StateDeleted = 0x08;
    constexpr ULONG StateEnsured = 0x10;

    /* Activation order, newest at the back */
    std::mutex HistoryLock;
    std::vector<HWND> History;
    constexpr size_t HistoryLimit = 256;

    LONG_PTR
    ExStyleOf(
        _In_ HWND Window)
    {
        return GetWindowLongPtrW(Window, GWL_EXSTYLE);
    }

    /* CApplicationManagerUtility::IsForcedAppWindow */
    bool
    IsForcedApp(
        _In_ HWND Window)
    {
        return (ExStyleOf(Window) & WS_EX_APPWINDOW) != 0;
    }

    /* CApplicationManagerUtility::IsTrayWindowStyleCheck */
    bool
    HasTrayStyle(
        _In_ HWND Window)
    {
        const LONG_PTR ExStyle = ExStyleOf(Window);

        if (ExStyle & WS_EX_APPWINDOW)
            return true;
        return (ExStyle & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)) == 0;
    }

    /* CApplicationManagerUtility::IsValidWindow */
    bool
    IsLiveWindow(
        _In_ HWND Window)
    {
        SetLastError(ERROR_SUCCESS);
        if (IsWindowInDestroy(Window))
            return false;
        return GetLastError() != ERROR_INVALID_WINDOW_HANDLE;
    }

    HWND
    GhostOf(
        _In_ HWND Window)
    {
        using GhostFromHung = HWND(WINAPI *)(HWND);
        static GhostFromHung Lookup = reinterpret_cast<GhostFromHung>(
            GetProcAddress(GetModuleHandleW(L"user32.dll"), "GhostWindowFromHungWindow"));

        return Lookup ? Lookup(Window) : nullptr;
    }

    /*
     * An owned window stands in for a hidden or disabled owner when nothing up its owner chain is
     * itself a taskbar window (CClassicWindowManager::_CheckPseudoTrayAndChangeWindowType).
     */
    bool
    IsPseudoTray(
        _In_ HWND Window)
    {
        if (!IsWindowVisible(Window) || !HasTrayStyle(Window) || IsForcedApp(Window))
            return false;

        HWND Owner = GetWindow(Window, GW_OWNER);
        if (!Owner || !IsWindowEnabled(Window))
            return false;
        if (IsWindowVisible(Owner) && IsWindowEnabled(Owner))
            return false;

        HWND Below = Window;
        bool ToolOwnersMatter = true;
        for (HWND Current = Owner; Current; Current = GetWindow(Current, GW_OWNER))
        {
            const HWND Next = GetWindow(Current, GW_OWNER);
            const bool Forced = IsForcedApp(Current);

            if (IsWindowVisible(Current) && HasTrayStyle(Current) && (!Next || Forced))
                return false;
            if (Forced)
            {
                ToolOwnersMatter = false;
            }
            else if (ToolOwnersMatter && (ExStyleOf(Current) & WS_EX_TOOLWINDOW))
            {
                if (!(ExStyleOf(Below) & WS_EX_CONTROLPARENT) || Next)
                    return false;
            }
            Below = Current;
        }
        return true;
    }

    /*
     * The state the classic window manager keeps for a window. Taskbar windows are the ones the shell
     * hook announces as created: visible, taskbar styled, and unowned unless forced onto the taskbar.
     */
    ULONG
    ClassifyWindow(
        _In_ HWND Window)
    {
        const bool Owned = GetWindow(Window, GW_OWNER) != nullptr;
        ULONG State = 0;

        if (IsWindowVisible(Window) && HasTrayStyle(Window) && (!Owned || IsForcedApp(Window)))
            State |= StateTray;
        if (Owned)
            State |= StateOwned;
        if (GetPropW(Window, L"ITaskList_Deleted"))
            State |= StateDeleted;
        if (!(State & StateTray) && Owned && IsPseudoTray(Window))
            State |= StatePseudoTray;
        return State;
    }

    /* CClassicWindow::s_ShouldShowInSwitchers */
    bool
    StateShowsInSwitchers(
        _In_ ULONG State)
    {
        if (!(State & (StateTray | StatePseudoTray | StateEnsured)))
            return false;
        return (State & StateDeleted) == 0;
    }

    /*
     * The window a switch lands on: the last active popup of the root owner when it is visible, enabled
     * and owned by this window, otherwise the window itself (CWin32ApplicationView::GetSwitchWindow).
     */
    HWND
    SwitchWindowOf(
        _In_ HWND Window)
    {
        HWND Root = Window;
        for (HWND Owner = GetWindow(Root, GW_OWNER); Owner; Owner = GetWindow(Owner, GW_OWNER))
            Root = Owner;

        const HWND Popup = GetLastActivePopup(Root);
        if (!Popup)
            return nullptr;

        HWND Target = Window;
        if (Popup != Window && IsWindowVisible(Popup) && IsWindowEnabled(Popup))
        {
            for (HWND Owner = GetWindow(Popup, GW_OWNER); Owner; Owner = GetWindow(Owner, GW_OWNER))
            {
                if (Owner == Window)
                {
                    Target = Popup;
                    break;
                }
            }
        }
        if (!Target)
            return nullptr;
        if (const HWND Ghost = GhostOf(Target))
            return Ghost;
        return Target;
    }

    /* CWin32ApplicationView::GetVisibility: a cloaked window is not on screen */
    bool
    IsCloaked(
        _In_ HWND Window)
    {
        DWORD Cloaked = 0;

        if (FAILED(DwmGetWindowAttribute(Window, DWMWA_CLOAKED, &Cloaked, sizeof(Cloaked))))
            return false;
        return Cloaked != 0;
    }

    BOOL
    CALLBACK
    CollectTopLevel(
        _In_ HWND Window,
        _In_ LPARAM Param)
    {
        auto *Windows = reinterpret_cast<std::vector<HWND> *>(Param);

        try
        {
            Windows->push_back(Window);
        }
        catch (...)
        {
            return FALSE;
        }
        return TRUE;
    }
}

namespace mtv::windows
{
    bool
    ShowsInSwitchers(
        _In_ HWND Window) noexcept
    {
        if (!Window || !IsLiveWindow(Window) || Window == GetShellWindow())
            return false;
        if (!StateShowsInSwitchers(ClassifyWindow(Window)))
            return false;
        if (!SwitchWindowOf(Window))
            return false;
        return !IsCloaked(Window);
    }

    HRESULT
    CollectSwitchWindows(
        _Out_ std::vector<HWND> *Windows) noexcept
    {
        std::vector<HWND> ZOrder;
        std::vector<HWND> Recent;

        Windows->clear();
        try
        {
            if (!EnumWindows(CollectTopLevel, reinterpret_cast<LPARAM>(&ZOrder)))
                return E_OUTOFMEMORY;
            {
                std::lock_guard Lock(HistoryLock);
                Recent.assign(History.rbegin(), History.rend());
            }

            /* Windows with an activation on record come first, newest first, then the rest by z-order */
            for (HWND Window : Recent)
            {
                if (std::find(ZOrder.begin(), ZOrder.end(), Window) == ZOrder.end())
                    continue;
                if (ShowsInSwitchers(Window))
                    Windows->push_back(Window);
            }
            for (HWND Window : ZOrder)
            {
                if (std::find(Recent.begin(), Recent.end(), Window) != Recent.end())
                    continue;
                if (ShowsInSwitchers(Window))
                    Windows->push_back(Window);
            }
        }
        catch (...)
        {
            Windows->clear();
            return E_OUTOFMEMORY;
        }
        return S_OK;
    }

    HWND
    FindEntryFor(
        _In_ const std::vector<HWND> &Windows,
        _In_opt_ HWND Window) noexcept
    {
        for (; Window; Window = GetWindow(Window, GW_OWNER))
        {
            if (std::find(Windows.begin(), Windows.end(), Window) != Windows.end())
                return Window;
        }
        return nullptr;
    }

    /* CWin32ApplicationView::SwitchTo */
    HRESULT
    SwitchTo(
        _In_ HWND Window) noexcept
    {
        const HWND Target = SwitchWindowOf(Window);

        if (!Target)
            return HRESULT_FROM_WIN32(ERROR_INVALID_WINDOW_HANDLE);
        SwitchToThisWindow(Target, TRUE);
        return S_OK;
    }

    /* ApplicationViewHelpers::CloseView for a desktop window */
    HRESULT
    Close(
        _In_ HWND Window,
        _In_ bool DisableTransitions) noexcept
    {
        if (DisableTransitions)
        {
            const BOOL Disable = TRUE;
            DwmSetWindowAttribute(Window, DWMWA_TRANSITIONS_FORCEDISABLED, &Disable, sizeof(Disable));
        }
        PostMessageW(Window, WM_SYSCOMMAND, SC_CLOSE, 0);
        return S_OK;
    }

    VOID
    NoteActivated(
        _In_ HWND Window) noexcept
    {
        if (!Window)
            return;

        std::lock_guard Lock(HistoryLock);
        auto Found = std::find(History.begin(), History.end(), Window);
        if (Found != History.end())
            History.erase(Found);
        else if (History.size() >= HistoryLimit)
            History.erase(History.begin());
        try
        {
            History.push_back(Window);
        }
        catch (...)
        {
        }
    }

    VOID
    NoteDestroyed(
        _In_ HWND Window) noexcept
    {
        std::lock_guard Lock(HistoryLock);
        auto Found = std::find(History.begin(), History.end(), Window);
        if (Found != History.end())
            History.erase(Found);
    }
}
