/*
 * PROJECT:     ReactOS Windows.Graphics
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Per thread window message hooks that report display changes
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "graphics.hpp"

namespace
{
    struct WATCH
    {
        ULONG Cookie;
        DWORD ThreadId;
        rt::ComPtr<IWeakReference> Owner;
        GX_WATCH_ROUTINE Routine;
        PVOID Context;
    };

    struct THREAD_HOOK
    {
        DWORD ThreadId;
        HHOOK Hook;
        ULONG Users;
    };

    std::mutex WatchLock;
    std::vector<WATCH> Watches;
    std::vector<THREAD_HOOK> Hooks;
    ULONG NextCookie = 1;

    bool
    IsDisplayMessage(
        _In_ UINT Message) noexcept
    {
        switch (Message)
        {
            case WM_WINDOWPOSCHANGED:
            case WM_DPICHANGED:
            case WM_DISPLAYCHANGE:
            case WM_SETTINGCHANGE:
            case WM_NCDESTROY:
                return true;
            default:
                return false;
        }
    }

    /* Runs after the window procedure, on the thread that owns the window */
    LRESULT
    CALLBACK
    WatchHook(
        _In_ int Code,
        _In_ WPARAM WParam,
        _In_ LPARAM LParam)
    {
        const CWPRETSTRUCT *Sent = reinterpret_cast<const CWPRETSTRUCT *>(LParam);

        if (Code == HC_ACTION && Sent && IsDisplayMessage(Sent->message))
        {
            const DWORD Thread = GetCurrentThreadId();
            std::vector<WATCH> Snapshot;

            try
            {
                std::scoped_lock Lock(WatchLock);
                for (const WATCH &Entry : Watches)
                {
                    if (Entry.ThreadId == Thread)
                        Snapshot.push_back(Entry);
                }
            }
            catch (...)
            {
                Snapshot.clear();
            }

            for (const WATCH &Entry : Snapshot)
            {
                /* An owner that is going away is skipped; a live one stays alive during the call */
                rt::ComPtr<IInspectable> Alive;
                if (Entry.Owner)
                {
                    Entry.Owner->Resolve(__uuidof(IInspectable), Alive.Put());
                    if (!Alive)
                        continue;
                }
                Entry.Routine(Entry.Context, Sent->hwnd, Sent->message);
            }
        }
        return CallNextHookEx(nullptr, Code, WParam, LParam);
    }
}

HRESULT
GxWatchThread(
    _In_ DWORD ThreadId,
    _In_opt_ IWeakReference *Owner,
    _In_ GX_WATCH_ROUTINE Routine,
    _In_opt_ PVOID Context,
    _Out_ ULONG *Cookie) noexcept
{
    *Cookie = 0;
    try
    {
        std::scoped_lock Lock(WatchLock);
        THREAD_HOOK *Found = nullptr;

        for (THREAD_HOOK &Hook : Hooks)
        {
            if (Hook.ThreadId == ThreadId)
                Found = &Hook;
        }
        if (!Found)
        {
            HHOOK Hook = SetWindowsHookExW(WH_CALLWNDPROCRET, WatchHook, GxInstance(), ThreadId);
            if (!Hook)
                return HRESULT_FROM_WIN32(GetLastError());
            try
            {
                Hooks.push_back(THREAD_HOOK{ ThreadId, Hook, 0 });
            }
            catch (...)
            {
                UnhookWindowsHookEx(Hook);
                throw;
            }
            Found = &Hooks.back();
        }

        Watches.push_back(WATCH{ NextCookie, ThreadId, Owner, Routine, Context });
        Found->Users++;
        *Cookie = NextCookie++;

        /* The hook procedure lives in this module, so it stays loaded while a watch exists */
        rt::ObjectCount.fetch_add(1);
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }
    return S_OK;
}

VOID
GxUnwatchThread(
    _In_ ULONG Cookie) noexcept
{
    rt::ComPtr<IWeakReference> Owner;
    HHOOK Unhook = nullptr;

    if (!Cookie)
        return;
    {
        std::scoped_lock Lock(WatchLock);
        for (auto Entry = Watches.begin(); Entry != Watches.end(); ++Entry)
        {
            if (Entry->Cookie != Cookie)
                continue;

            for (auto Hook = Hooks.begin(); Hook != Hooks.end(); ++Hook)
            {
                if (Hook->ThreadId != Entry->ThreadId)
                    continue;
                Hook->Users -= 1;
                if (Hook->Users == 0)
                {
                    Unhook = Hook->Hook;
                    Hooks.erase(Hook);
                }
                break;
            }
            Owner = std::move(Entry->Owner);
            Watches.erase(Entry);
            rt::ObjectCount.fetch_sub(1);
            break;
        }
    }

    if (Unhook)
        UnhookWindowsHookEx(Unhook);
}
