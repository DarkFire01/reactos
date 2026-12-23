/*
 * PROJECT:     ReactOS Shell Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Ordinal exports of twinapi.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "twinapi.hpp"

/* user32 exports these from Windows 8 on, with no header declaring them */
extern "C"
HWND
WINAPI
CreateWindowInBandEx(
    _In_ DWORD ExStyle,
    _In_opt_ PCWSTR ClassName,
    _In_opt_ PCWSTR WindowName,
    _In_ DWORD Style,
    _In_ int X,
    _In_ int Y,
    _In_ int Width,
    _In_ int Height,
    _In_opt_ HWND Parent,
    _In_opt_ HMENU Menu,
    _In_opt_ HINSTANCE Instance,
    _In_opt_ LPVOID Param,
    _In_ DWORD Band,
    _In_ DWORD TypeFlags);

namespace
{
    template <class Function>
    Function
    AppCore(
        _In_ UINT Ordinal) noexcept
    {
        return reinterpret_cast<Function>(TwAppCoreEntry(Ordinal));
    }

    HRESULT
    NoAppCore() noexcept
    {
        return HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
    }

    /* What the taskbar notification window receives; only the size and the icon are looked at here */
    struct TdbnIconData
    {
        DWORD Size;
        DWORD Reserved;
        HICON Icon;
        BYTE Rest[272];
    };
    static_assert(sizeof(TdbnIconData) == 288, "notify icon data layout");

    constexpr UINT TdbnNotifyMessage = WM_USER + 100;
    constexpr UINT TdbnTimeout = 7000;

    struct TdbnBroadcast
    {
        const TdbnIconData *Data;
        INT32 Code;
        HRESULT Result;
    };

    /* Hands one notification window its own copy of the data and icon */
    BOOL
    CALLBACK
    TdbnNotifyWindow(
        _In_ HWND Window,
        _In_ LPARAM Param)
    {
        TdbnBroadcast *Broadcast = reinterpret_cast<TdbnBroadcast *>(Param);
        WCHAR ClassName[MAX_PATH];
        TdbnIconData Copy;
        DWORD_PTR Reply = 0;
        HRESULT Status;

        if (!Broadcast || !GetClassNameW(Window, ClassName, ARRAYSIZE(ClassName)))
            return TRUE;
        if (CompareStringOrdinal(ClassName, -1, L"ImmersiveShell_TDBNNotification", -1, TRUE) != CSTR_EQUAL)
            return TRUE;

        Copy = *Broadcast->Data;
        if (Broadcast->Data->Icon)
        {
            Copy.Icon = CopyIcon(Broadcast->Data->Icon);
            if (!Copy.Icon)
            {
                Broadcast->Result = E_OUTOFMEMORY;
                return FALSE;
            }
        }

        if (SendMessageTimeoutW(Window, TdbnNotifyMessage, static_cast<WPARAM>(static_cast<INT_PTR>(Broadcast->Code)),
                                reinterpret_cast<LPARAM>(&Copy), SMTO_BLOCK | SMTO_ABORTIFHUNG | SMTO_NOTIMEOUTIFNOTHUNG,
                                TdbnTimeout, &Reply))
        {
            Status = static_cast<HRESULT>(Reply);
        }
        else
        {
            Status = (GetLastError() == ERROR_TIMEOUT) ? HRESULT_FROM_WIN32(ERROR_TIMEOUT) : E_FAIL;
            if (Copy.Icon)
                DestroyIcon(Copy.Icon);
        }

        if (SUCCEEDED(Status))
            return TRUE;
        Broadcast->Result = Status;
        return FALSE;
    }

    /* Monitor mode records published through WNF: a count, then one entry per monitor */
    struct MonitorModeEntry
    {
        DWORD Monitor;
        DWORD Index;
        DWORD Immersive;
    };

    struct MonitorModeQuery
    {
        BOOLEAN AnyImmersive;
        BOOLEAN HaveData;
    };

    /* WNF_IMSN_MONITORMODECHANGED */
    const WNF_STATE_NAME MonitorModeChanged = { { 0xa3bc0835, 0x0f950324 } };

    NTSTATUS
    NTAPI
    MonitorModeReceived(
        _In_ WNF_STATE_NAME StateName,
        _In_ WNF_CHANGE_STAMP ChangeStamp,
        _In_opt_ PWNF_TYPE_ID TypeId,
        _In_opt_ PVOID Context,
        _In_reads_bytes_opt_(Length) const VOID *Buffer,
        _In_ ULONG Length)
    {
        MonitorModeQuery *Query = static_cast<MonitorModeQuery *>(Context);

        UNREFERENCED_PARAMETER(StateName);
        UNREFERENCED_PARAMETER(ChangeStamp);
        UNREFERENCED_PARAMETER(TypeId);

        if (!Buffer || Length < sizeof(ULONG))
            return STATUS_SUCCESS;

        const ULONG Count = *static_cast<const ULONG *>(Buffer);
        if (static_cast<ULONGLONG>(Count) * sizeof(MonitorModeEntry) != Length - sizeof(ULONG))
            return STATUS_SUCCESS;

        const MonitorModeEntry *Entries = reinterpret_cast<const MonitorModeEntry *>(static_cast<const ULONG *>(Buffer) + 1);
        Query->HaveData = TRUE;
        for (ULONG Index = 0; Index < Count && !Query->AnyImmersive; Index++)
        {
            if (Entries[Index].Immersive)
                Query->AnyImmersive = TRUE;
        }
        return STATUS_SUCCESS;
    }
}

/* Ordinal 1: passes a notify icon change to every taskbar notification window */
extern "C"
HRESULT
WINAPI
ImmersiveTDBN_NotifyIcon(
    _In_ INT32 Code,
    _In_ const VOID *Data)
{
    TdbnBroadcast Broadcast;

    if (!Data || static_cast<const TdbnIconData *>(Data)->Size != sizeof(TdbnIconData))
        return E_INVALIDARG;

    Broadcast.Data = static_cast<const TdbnIconData *>(Data);
    Broadcast.Code = Code;
    Broadcast.Result = S_OK;
    EnumWindows(TdbnNotifyWindow, reinterpret_cast<LPARAM>(&Broadcast));
    return Broadcast.Result;
}

/* Ordinals 2 to 6 and 10 to 15 hand straight over to twinapi.appcore.dll */
extern "C"
HRESULT
WINAPI
RegisterApplicationService(
    _In_ REFGUID Service,
    _In_ IUnknown *Object)
{
    const auto Function = AppCore<HRESULT(WINAPI *)(REFGUID, IUnknown *)>(1);
    return Function ? Function(Service, Object) : NoAppCore();
}

extern "C"
HRESULT
WINAPI
QueryApplicationService(
    _In_ DWORD ProcessId,
    _In_ REFGUID Service,
    _In_ REFIID Iid,
    _Outptr_ void **Object)
{
    const auto Function = AppCore<HRESULT(WINAPI *)(DWORD, REFGUID, REFIID, void **)>(2);
    return Function ? Function(ProcessId, Service, Iid, Object) : NoAppCore();
}

extern "C"
HRESULT
WINAPI
IsApplicationServiceSupported(
    _In_ DWORD ProcessId,
    _In_ REFGUID Service)
{
    const auto Function = AppCore<HRESULT(WINAPI *)(DWORD, REFGUID)>(3);
    return Function ? Function(ProcessId, Service) : NoAppCore();
}

extern "C"
HRESULT
WINAPI
UnregisterApplicationService(
    _In_ REFGUID Service)
{
    const auto Function = AppCore<HRESULT(WINAPI *)(REFGUID)>(4);
    return Function ? Function(Service) : NoAppCore();
}

extern "C"
HRESULT
WINAPI
UnregisterAllApplicationServices(VOID)
{
    const auto Function = AppCore<HRESULT(WINAPI *)()>(5);
    return Function ? Function() : NoAppCore();
}

/* Ordinal 9 */
extern "C"
BOOL
WINAPI
IsImmersiveWindowImpl(
    _In_ HWND Window)
{
    const auto Function = AppCore<BOOL(WINAPI *)(HWND)>(12);
    return Function ? Function(Window) : FALSE;
}

/* Ordinal 7: a popup in the immersive band, or one covering an immersive parent */
extern "C"
HWND
WINAPI
CreateImmersiveWindow(
    _In_ DWORD ExStyle,
    _In_ PCWSTR ClassName,
    _In_opt_ PCWSTR WindowName,
    _In_ DWORD Style,
    _In_opt_ HWND Parent,
    _In_opt_ HINSTANCE Instance,
    _In_opt_ LPVOID Param)
{
    const DWORD StyleAllowed = WS_VISIBLE | WS_DISABLED | WS_CLIPSIBLINGS | WS_CLIPCHILDREN | 0xFFFF;
    const DWORD ExStyleRefused = WS_EX_DLGMODALFRAME | WS_EX_NOPARENTNOTIFY | WS_EX_TOPMOST | WS_EX_TRANSPARENT |
                                 WS_EX_MDICHILD | WS_EX_TOOLWINDOW | WS_EX_WINDOWEDGE | WS_EX_CLIENTEDGE |
                                 WS_EX_CONTEXTHELP | WS_EX_STATICEDGE | WS_EX_APPWINDOW | WS_EX_NOACTIVATE;
    WNDCLASSEXW Class = { sizeof(Class) };
    RECT Bounds;
    int X = CW_USEDEFAULT;
    int Y = CW_USEDEFAULT;
    int Width = 640;
    int Height = 480;
    DWORD Band = 1;

    if (Parent && !IsImmersiveWindowImpl(Parent))
    {
        SetLastError(ERROR_INVALID_WINDOW_HANDLE);
        return nullptr;
    }

    if ((Style & ~StyleAllowed) != WS_POPUP || (ExStyle & ExStyleRefused) ||
        !GetClassInfoExW(Instance, ClassName, &Class) || Class.lpszMenuName)
    {
        SetLastError(ERROR_INVALID_PARAMETER);
        return nullptr;
    }

    if (Parent)
    {
        Band = 0;
        if (GetWindowRect(Parent, &Bounds))
        {
            X = Bounds.left;
            Y = Bounds.top;
            Width = Bounds.right - Bounds.left;
            Height = Bounds.bottom - Bounds.top;
        }
    }
    return CreateWindowInBandEx(ExStyle, ClassName, WindowName, Style, X, Y, Width, Height, Parent, nullptr, Instance,
                                Param, Band, 1);
}

/* Ordinal 8: 2 when any monitor is in immersive mode, else 1; S_FALSE when nothing was published */
extern "C"
HRESULT
WINAPI
GetMetroMode(
    _Out_ DWORD *Mode)
{
    MonitorModeQuery Query = { FALSE, FALSE };
    WNF_CHANGE_STAMP Stamp = 0;

    if (!Mode)
        return E_INVALIDARG;

    *Mode = 1;
    const NTSTATUS Status = RtlQueryWnfStateData(&Stamp, MonitorModeChanged, MonitorModeReceived, &Query, nullptr);
    if (Status != STATUS_SUCCESS)
        return HRESULT_FROM_WIN32(Status);

    *Mode = Query.AnyImmersive ? 2 : 1;
    return Query.HaveData ? S_OK : S_FALSE;
}

extern "C"
HRESULT
WINAPI
RegisterWindowService(
    _In_ HWND Window,
    _In_ REFGUID Service,
    _In_ IUnknown *Object)
{
    return TwRegisterWindowService(Window, Service, Object);
}

extern "C"
HRESULT
WINAPI
QueryWindowService(
    _In_ HWND Window,
    _In_ REFGUID Service,
    _In_ REFIID Iid,
    _Outptr_ void **Object)
{
    return TwQueryWindowService(Window, Service, Iid, Object);
}

extern "C"
HRESULT
WINAPI
IsWindowServiceSupported(
    _In_ HWND Window,
    _In_ REFGUID Service)
{
    const auto Function = AppCore<HRESULT(WINAPI *)(HWND, REFGUID)>(8);
    return Function ? Function(Window, Service) : NoAppCore();
}

extern "C"
HRESULT
WINAPI
UnregisterWindowService(
    _In_ HWND Window,
    _In_ REFGUID Service)
{
    return TwUnregisterWindowService(Window, Service);
}

extern "C"
HRESULT
WINAPI
UnregisterAllWindowServices(
    _In_ HWND Window)
{
    const auto Function = AppCore<HRESULT(WINAPI *)(HWND)>(10);
    return Function ? Function(Window) : NoAppCore();
}

extern "C"
HRESULT
WINAPI
EnumWindowServices(
    _In_ HWND Window,
    _Out_ UINT *Count,
    _Outptr_result_buffer_maybenull_(*Count) GUID **Services)
{
    const auto Function = AppCore<HRESULT(WINAPI *)(HWND, UINT *, GUID **)>(11);
    return Function ? Function(Window, Count, Services) : NoAppCore();
}

/* Ordinals 500 and 501: Meet Now is gone, both refuse */
extern "C"
HRESULT
WINAPI
RegisterMeetNowWindow(
    _In_opt_ PVOID Window,
    _In_opt_ PVOID Handler,
    _Out_ PVOID *Registration,
    _In_opt_ PVOID Reserved)
{
    UNREFERENCED_PARAMETER(Window);
    UNREFERENCED_PARAMETER(Handler);
    UNREFERENCED_PARAMETER(Reserved);

    *Registration = nullptr;
    return E_NOTIMPL;
}

extern "C"
HRESULT
WINAPI
SetMeetNowIconBadge(
    _In_opt_ PVOID Window,
    _In_opt_ PVOID Badge,
    _In_opt_ PVOID Reserved1,
    _In_opt_ PVOID Reserved2)
{
    UNREFERENCED_PARAMETER(Window);
    UNREFERENCED_PARAMETER(Badge);
    UNREFERENCED_PARAMETER(Reserved1);
    UNREFERENCED_PARAMETER(Reserved2);
    return E_NOTIMPL;
}
