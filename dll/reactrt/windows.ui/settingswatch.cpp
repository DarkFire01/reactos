/*
 * PROJECT:     ReactOS Windows.UI
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Process wide watch on the user settings and theme colors behind UISettings
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.ui.hpp"

#ifndef WM_DWMCOLORIZATIONCOLORCHANGED
#define WM_DWMCOLORIZATIONCOLORCHANGED 0x0320
#endif

#ifndef REG_NOTIFY_THREAD_AGNOSTIC
#define REG_NOTIFY_THREAD_AGNOSTIC 0x10000000L
#endif

#define SW_CLASS_NAME L"CwSettingsWatch"

namespace
{
    /* Keys whose values feed one group; Windows watches the same ones for the theme */
    struct WATCHED_KEY
    {
        PCWSTR Path;
        ULONG Group;
    };

    const WATCHED_KEY WatchedKeys[] = {
        { L"Control Panel\\Accessibility", CwSettingsUser },
        { L"Control Panel\\Desktop", CwSettingsUser },
        { L"Software\\Microsoft\\Accessibility", CwSettingsUser },
        { L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", CwSettingsTheme },
        { L"Control Panel\\Colors", CwSettingsTheme },
        { L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Accent", CwSettingsTheme },
    };

    struct REGISTRATION
    {
        ULONG_PTR Cookie;
        ULONG Group;
        rt::ComPtr<IWeakReference> Owner;
        CwSettingsListener *Listener;
    };

    /* One watcher thread at a time; it owns this block and frees it when it leaves */
    struct WATCH_THREAD
    {
        HANDLE Stop;
        HKEY Keys[ARRAYSIZE(WatchedKeys)];
        HANDLE Events[ARRAYSIZE(WatchedKeys)];
        ULONG RegistryGroups;
    };

    std::mutex WatchLock;
    std::vector<REGISTRATION> Registrations;
    WATCH_THREAD *Current;
    ULONG_PTR NextCookie;

    void
    Dispatch(
        _In_ ULONG Groups)
    {
        std::vector<REGISTRATION> Snapshot;

        {
            std::scoped_lock Lock(WatchLock);
            for (const REGISTRATION &Item : Registrations)
            {
                if (Item.Group & Groups)
                    Snapshot.push_back(Item);
            }
        }

        /* A listener whose owner is already gone resolves to nothing and is skipped */
        for (REGISTRATION &Item : Snapshot)
        {
            rt::ComPtr<IInspectable> Alive;

            if (FAILED(Item.Owner->Resolve(__uuidof(IInspectable), Alive.Put())) || !Alive)
                continue;
            Item.Listener->OnSettingsChanged(Item.Group & Groups);
        }
    }

    BOOL
    ArmKey(
        _Inout_ WATCH_THREAD *Watch,
        _In_ ULONG Index)
    {
        return RegNotifyChangeKeyValue(Watch->Keys[Index], FALSE,
                                       REG_NOTIFY_CHANGE_NAME | REG_NOTIFY_CHANGE_LAST_SET | REG_NOTIFY_THREAD_AGNOSTIC,
                                       Watch->Events[Index], TRUE) == ERROR_SUCCESS;
    }

    /* A group is watched through the registry only when every one of its keys can be */
    void
    OpenKeys(
        _Inout_ WATCH_THREAD *Watch)
    {
        ULONG Failed = 0;

        for (ULONG Index = 0; Index < ARRAYSIZE(WatchedKeys); Index++)
        {
            Watch->Events[Index] = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            if (!Watch->Events[Index] ||
                RegCreateKeyExW(HKEY_CURRENT_USER, WatchedKeys[Index].Path, 0, nullptr, 0, KEY_NOTIFY, nullptr,
                                &Watch->Keys[Index], nullptr) != ERROR_SUCCESS ||
                !ArmKey(Watch, Index))
            {
                Failed |= WatchedKeys[Index].Group;
            }
        }
        Watch->RegistryGroups = (CwSettingsUser | CwSettingsTheme) & ~Failed;
    }

    void
    CloseKeys(
        _Inout_ WATCH_THREAD *Watch)
    {
        for (ULONG Index = 0; Index < ARRAYSIZE(WatchedKeys); Index++)
        {
            if (Watch->Keys[Index])
                RegCloseKey(Watch->Keys[Index]);
            if (Watch->Events[Index])
                CloseHandle(Watch->Events[Index]);
        }
    }

    /*
     * Broadcasts stand in for a group the registry cannot watch. Setting changes are
     * compared against cached values by the listener, so they are always passed on.
     */
    LRESULT
    CALLBACK
    WatchWindowProc(
        _In_ HWND Window,
        _In_ UINT Message,
        _In_ WPARAM WParam,
        _In_ LPARAM LParam)
    {
        WATCH_THREAD *Watch = (WATCH_THREAD *)GetWindowLongPtrW(Window, GWLP_USERDATA);

        if (Message == WM_NCCREATE)
        {
            Watch = (WATCH_THREAD *)((CREATESTRUCTW *)LParam)->lpCreateParams;
            SetWindowLongPtrW(Window, GWLP_USERDATA, (LONG_PTR)Watch);
        }
        else if (Watch)
        {
            const ULONG Fallback = (CwSettingsUser | CwSettingsTheme) & ~Watch->RegistryGroups;

            switch (Message)
            {
                case WM_SETTINGCHANGE:
                    Dispatch(CwSettingsUser | (Fallback & CwSettingsTheme));
                    return 0;
                case WM_SYSCOLORCHANGE:
                case WM_THEMECHANGED:
                case WM_DWMCOLORIZATIONCOLORCHANGED:
                    if (Fallback & CwSettingsTheme)
                        Dispatch(CwSettingsTheme);
                    return 0;
                default:
                    break;
            }
        }
        return DefWindowProcW(Window, Message, WParam, LParam);
    }

    HWND
    CreateWatchWindow(
        _In_ HINSTANCE Instance,
        _In_ WATCH_THREAD *Watch)
    {
        WNDCLASSW Class = {};

        Class.lpfnWndProc = WatchWindowProc;
        Class.hInstance = Instance;
        Class.lpszClassName = SW_CLASS_NAME;
        RegisterClassW(&Class);

        /* A message-only window gets no broadcasts, so this is a hidden top level window */
        return CreateWindowExW(WS_EX_TOOLWINDOW, SW_CLASS_NAME, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, Instance, Watch);
    }

    /* Leaves only when nobody is registered any more, checked under the lock */
    bool
    ShouldLeave(
        _In_ WATCH_THREAD *Watch)
    {
        std::scoped_lock Lock(WatchLock);

        if (!Registrations.empty())
            return false;
        if (Current == Watch)
            Current = nullptr;
        return true;
    }

    DWORD
    WINAPI
    WatchThread(
        _In_ LPVOID Parameter)
    {
        WATCH_THREAD *Watch = (WATCH_THREAD *)Parameter;
        HANDLE Waits[ARRAYSIZE(WatchedKeys) + 1];
        HMODULE Module = nullptr;
        DWORD Count = 0;
        ULONG Owners[ARRAYSIZE(WatchedKeys)];
        HWND Window;
        MSG Message;

        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCWSTR)&WatchThread, &Module);

        /* Handlers are called through agile references, which need an apartment */
        const HRESULT Apartment = CoInitializeEx(nullptr, COINIT_MULTITHREADED);

        OpenKeys(Watch);
        Window = CreateWatchWindow(Module, Watch);

        Waits[Count++] = Watch->Stop;
        for (ULONG Index = 0; Index < ARRAYSIZE(WatchedKeys); Index++)
        {
            if (Watch->RegistryGroups & WatchedKeys[Index].Group)
            {
                Owners[Count - 1] = Index;
                Waits[Count++] = Watch->Events[Index];
            }
        }

        for (;;)
        {
            const DWORD Signaled = MsgWaitForMultipleObjects(Count, Waits, FALSE, INFINITE, QS_ALLINPUT);

            if (Signaled == WAIT_OBJECT_0)
            {
                if (ShouldLeave(Watch))
                    break;
            }
            else if (Signaled > WAIT_OBJECT_0 && Signaled < WAIT_OBJECT_0 + Count)
            {
                const ULONG Index = Owners[Signaled - WAIT_OBJECT_0 - 1];

                ArmKey(Watch, Index);
                Dispatch(WatchedKeys[Index].Group);
            }
            else if (Signaled == WAIT_OBJECT_0 + Count)
            {
                while (PeekMessageW(&Message, nullptr, 0, 0, PM_REMOVE))
                {
                    TranslateMessage(&Message);
                    DispatchMessageW(&Message);
                }
            }
            else
            {
                /* The waits are broken; a later registration starts over with a new thread */
                std::scoped_lock Lock(WatchLock);
                if (Current == Watch)
                    Current = nullptr;
                break;
            }
        }

        if (Window)
            DestroyWindow(Window);
        CloseKeys(Watch);
        CloseHandle(Watch->Stop);
        delete Watch;
        if (SUCCEEDED(Apartment))
            CoUninitialize();
        FreeLibraryAndExitThread(Module, 0);
    }

    /* Called with the lock held; the thread keeps the module loaded until it ends */
    HRESULT
    StartThread(VOID)
    {
        HMODULE Module;
        HANDLE Thread;

        WATCH_THREAD *Watch = new (std::nothrow) WATCH_THREAD{};
        if (!Watch)
            return E_OUTOFMEMORY;

        Watch->Stop = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!Watch->Stop ||
            !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (LPCWSTR)&WatchThread, &Module))
        {
            const HRESULT Status = HRESULT_FROM_WIN32(GetLastError());
            if (Watch->Stop)
                CloseHandle(Watch->Stop);
            delete Watch;
            return Status;
        }

        Thread = CreateThread(nullptr, 0, WatchThread, Watch, 0, nullptr);
        if (!Thread)
        {
            const HRESULT Status = HRESULT_FROM_WIN32(GetLastError());
            FreeLibrary(Module);
            CloseHandle(Watch->Stop);
            delete Watch;
            return Status;
        }
        CloseHandle(Thread);
        Current = Watch;
        return S_OK;
    }
}

/**
 * @brief
 * Calls Listener whenever a setting of Group may have changed, for as long as Owner lives.
 *
 * @param[in] Owner
 * The object Listener belongs to, held weakly; changes are not passed on once it is gone.
 *
 * @return
 * S_OK with a cookie for CwUnwatchSettings, or the error that kept the watch from starting.
 */
HRESULT
CwWatchSettings(
    _In_ IWeakReference *Owner,
    _In_ CwSettingsListener *Listener,
    _In_ ULONG Group,
    _Out_ ULONG_PTR *Cookie) noexcept
{
    std::scoped_lock Lock(WatchLock);

    *Cookie = 0;
    if (!Current)
    {
        const HRESULT Status = StartThread();
        if (FAILED(Status))
            return Status;
    }

    try
    {
        Registrations.push_back(REGISTRATION{ ++NextCookie, Group, Owner, Listener });
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
    *Cookie = NextCookie;
    return S_OK;
}

void
CwUnwatchSettings(
    _In_ ULONG_PTR Cookie) noexcept
{
    rt::ComPtr<IWeakReference> Released;
    std::scoped_lock Lock(WatchLock);

    for (auto Where = Registrations.begin(); Where != Registrations.end(); ++Where)
    {
        if (Where->Cookie == Cookie)
        {
            Released = std::move(Where->Owner);
            Registrations.erase(Where);
            break;
        }
    }

    /* The thread checks again under the lock before it leaves */
    if (Registrations.empty() && Current)
        SetEvent(Current->Stop);
}
