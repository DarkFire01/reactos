/*
 * PROJECT:     ReactOS Windows.Gaming.Input
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Device list, the watcher thread and the Added and Removed events
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "gaminginput.hpp"
#include <dbt.h>
#include <initguid.h>

/* The interface XInput devices register; arrivals of it mean a slot may have changed */
DEFINE_GUID(GI_XUSB_INTERFACE, 0xec87f1e3, 0xc13b, 0x4100, 0xb5, 0xf7, 0x8b, 0x84, 0xd5, 0x42, 0x60, 0xcb);

namespace
{
    /* Timers of the watcher window */
    enum WATCH_TIMER
    {
        WatchPollXInput = 1,
        WatchRescanHid,
        WatchPollHid
    };

    /* XInput has no arrival notification for wireless pads, so its slots are polled */
    constexpr UINT XInputPollMs = 1000;
    /* Lets a burst of arrivals settle into one rescan */
    constexpr UINT HidSettleMs = 250;
    /* Only used when device notifications cannot be registered */
    constexpr UINT HidPollMs = 3000;

    /* The objects of a device, one slot per class */
    using OBJECTS = std::vector<rt::ComPtr<IInspectable>>;

    struct ENTRY
    {
        std::shared_ptr<GiDevice> Device;
        OBJECTS Objects;
    };

    struct CHANGE
    {
        std::shared_ptr<GiDevice> Device;
        OBJECTS Objects;
        BOOL Added;
    };

    /* Never freed: at process exit the controllers must not call back into other modules */
    struct DEVICE_LIST
    {
        std::mutex Lock;
        std::vector<ENTRY> Entries;
        OBJECTS Views = OBJECTS(GiKindCount);
    };

    DEVICE_LIST &List = *new DEVICE_LIST();
    std::atomic<BOOL> Started{ FALSE };

    BOOL
    IsSourceKey(
        _In_ const std::wstring &Key,
        _In_ const wchar_t *Prefix)
    {
        return Key.rfind(Prefix, 0) == 0;
    }

    /* Rebuilds the list of every class from the entries; called with the lock held */
    void
    RebuildViews()
    {
        for (INT Kind = 0; Kind < GiKindCount; Kind++)
        {
            std::vector<rt::ComPtr<IInspectable>> Items;
            for (const ENTRY &Entry : List.Entries)
            {
                if (Entry.Objects[Kind])
                    Items.push_back(Entry.Objects[Kind]);
            }

            rt::ComPtr<IInspectable> View;
            if (SUCCEEDED(GiCreateView(static_cast<GI_KIND>(Kind), Items, View.Put())))
                List.Views[Kind] = View;
        }
    }

    /*
     * Brings the list in line with what the sources see. Only the sources that were scanned can drop
     * devices. Events go out after the lists changed and without the lock, in the order Windows uses.
     */
    void
    Rescan(
        _In_ BOOL ScanXInput,
        _In_ BOOL ScanHid)
    {
        std::vector<std::wstring> Known;
        std::vector<std::wstring> Present;
        std::vector<std::shared_ptr<GiDevice>> Found;
        std::vector<CHANGE> Changes;

        try
        {
            {
                std::scoped_lock Hold(List.Lock);
                for (const ENTRY &Entry : List.Entries)
                    Known.push_back(Entry.Device->Key);
            }

            if (ScanXInput)
                GiScanXInput(Known, Present, Found);
            if (ScanHid)
                GiScanHid(Known, Present, Found);

            std::scoped_lock Hold(List.Lock);
            for (auto Where = List.Entries.begin(); Where != List.Entries.end();)
            {
                const std::wstring &Key = Where->Device->Key;
                const BOOL Scanned = (ScanXInput && IsSourceKey(Key, GI_XINPUT_PREFIX)) || (ScanHid && IsSourceKey(Key, GI_HID_PREFIX));
                if (!Scanned || std::find(Present.begin(), Present.end(), Key) != Present.end())
                {
                    ++Where;
                    continue;
                }

                Changes.push_back({ Where->Device, Where->Objects, FALSE });
                Where = List.Entries.erase(Where);
            }

            for (std::shared_ptr<GiDevice> &Device : Found)
            {
                ENTRY Entry{ Device, OBJECTS(GiKindCount) };
                if (FAILED(GiCreateController(GiKindRaw, Device, Entry.Objects[GiKindRaw].Put())))
                    continue;
                if (Device->IsGamepad())
                {
                    GiCreateController(GiKindGamepad, Device, Entry.Objects[GiKindGamepad].Put());
                    GiCreateController(GiKindNavigation, Device, Entry.Objects[GiKindNavigation].Put());
                }

                Changes.push_back({ Device, Entry.Objects, TRUE });
                List.Entries.push_back(std::move(Entry));
            }

            if (!Changes.empty())
                RebuildViews();
        }
        catch (...)
        {
            return;
        }

        for (CHANGE &Change : Changes)
        {
            for (INT Kind = 0; Kind < GiKindCount; Kind++)
            {
                if (Change.Objects[Kind])
                    GiRaiseChange(static_cast<GI_KIND>(Kind), Change.Added, Change.Objects[Kind].Get());
            }
            if (!Change.Added)
                Change.Device->Close();
        }
    }

    LRESULT
    CALLBACK
    WatchProc(
        _In_ HWND Window,
        _In_ UINT Message,
        _In_ WPARAM WParam,
        _In_ LPARAM LParam)
    {
        switch (Message)
        {
            case WM_DEVICECHANGE:
            {
                const DEV_BROADCAST_HDR *Header = reinterpret_cast<const DEV_BROADCAST_HDR *>(LParam);
                if ((WParam == DBT_DEVICEARRIVAL || WParam == DBT_DEVICEREMOVECOMPLETE) && Header &&
                    Header->dbch_devicetype == DBT_DEVTYP_DEVICEINTERFACE)
                {
                    SetTimer(Window, WatchRescanHid, HidSettleMs, nullptr);
                }
                return TRUE;
            }

            case WM_TIMER:
                if (WParam == WatchRescanHid)
                {
                    KillTimer(Window, WatchRescanHid);
                    Rescan(GiXInputAvailable(), TRUE);
                }
                else if (WParam == WatchPollXInput)
                {
                    Rescan(TRUE, FALSE);
                }
                else if (WParam == WatchPollHid)
                {
                    Rescan(FALSE, TRUE);
                }
                return 0;
        }
        return DefWindowProcW(Window, Message, WParam, LParam);
    }

    HDEVNOTIFY
    WatchInterface(
        _In_ HWND Window,
        _In_ const GUID &Interface)
    {
        DEV_BROADCAST_DEVICEINTERFACE_W Filter = {};

        Filter.dbcc_size = sizeof(Filter);
        Filter.dbcc_devicetype = DBT_DEVTYP_DEVICEINTERFACE;
        Filter.dbcc_classguid = Interface;
        return RegisterDeviceNotificationW(Window, &Filter, DEVICE_NOTIFY_WINDOW_HANDLE);
    }

    /* Owns the device notifications and runs Added and Removed in the multithreaded apartment */
    DWORD
    WINAPI
    WatchThread(
        _In_ LPVOID Parameter)
    {
        UNREFERENCED_PARAMETER(Parameter);

        const HRESULT Apartment = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        GiLoadXInput();
        const HINSTANCE Instance = GiInstance();

        WNDCLASSEXW Class = {};
        Class.cbSize = sizeof(Class);
        Class.lpfnWndProc = WatchProc;
        Class.hInstance = Instance;
        Class.lpszClassName = L"ReactOS.Gaming.Input.Watcher";
        RegisterClassExW(&Class);

        HWND Window = CreateWindowExW(0, Class.lpszClassName, nullptr, 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, Instance, nullptr);
        if (Window)
        {
            const HDEVNOTIFY Hid = WatchInterface(Window, GiHidInterface());
            WatchInterface(Window, GI_XUSB_INTERFACE);
            if (!Hid)
                SetTimer(Window, WatchPollHid, HidPollMs, nullptr);
        }

        /* The first scan reports what is already plugged in through Added, as Windows does */
        Rescan(TRUE, TRUE);
        if (Window && GiXInputAvailable())
            SetTimer(Window, WatchPollXInput, XInputPollMs, nullptr);

        MSG Message;
        while (Window && GetMessageW(&Message, nullptr, 0, 0) > 0)
            DispatchMessageW(&Message);

        if (SUCCEEDED(Apartment))
            CoUninitialize();
        return 0;
    }
}

UINT64
GiMicroseconds(VOID) noexcept
{
    LARGE_INTEGER Frequency;
    LARGE_INTEGER Now;

    QueryPerformanceFrequency(&Frequency);
    QueryPerformanceCounter(&Now);
    return static_cast<UINT64>(Now.QuadPart / Frequency.QuadPart) * 1000000 +
           static_cast<UINT64>(Now.QuadPart % Frequency.QuadPart) * 1000000 / Frequency.QuadPart;
}

/* Starts the watcher once; the lists stay empty if it cannot run */
void
GiStartDevices(VOID) noexcept
{
    BOOL Expected = FALSE;
    if (!Started.compare_exchange_strong(Expected, TRUE))
        return;

    HMODULE Pinned;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                       reinterpret_cast<LPCWSTR>(&GiStartDevices), &Pinned);

    const HANDLE Thread = CreateThread(nullptr, 0, WatchThread, nullptr, 0, nullptr);
    if (Thread)
        CloseHandle(Thread);
}

BOOL
GiDevicesStarted(VOID) noexcept
{
    return Started.load();
}

HRESULT
GiGetControllers(
    _In_ GI_KIND Kind,
    _Outptr_ IInspectable **View) noexcept
{
    std::scoped_lock Hold(List.Lock);
    if (!List.Views[Kind])
    {
        const HRESULT Status = GiCreateView(Kind, {}, List.Views[Kind].Put());
        if (FAILED(Status))
            return Status;
    }
    return List.Views[Kind].CopyTo(View);
}

/* Finds what a controller of this module is as another class, if the device is still present */
HRESULT
GiFromGameController(
    _In_ GI_KIND Kind,
    _In_opt_ wgi::IGameController *Controller,
    _In_ REFIID Iid,
    _Outptr_result_maybenull_ void **Result) noexcept
{
    if (!Result)
        return E_POINTER;
    *Result = nullptr;
    if (!Controller)
        return E_INVALIDARG;

    rt::ComPtr<IGiControllerSource> Source;
    HRESULT Status = Controller->QueryInterface(__uuidof(IGiControllerSource), Source.PutVoid());
    if (FAILED(Status))
        return Status;

    const GiDevice *Device = Source->Device();
    std::scoped_lock Hold(List.Lock);
    for (const ENTRY &Entry : List.Entries)
    {
        if (Entry.Device.get() == Device && Entry.Objects[Kind])
            return Entry.Objects[Kind]->QueryInterface(Iid, Result);
    }
    return S_OK;
}

void
GiRaiseChange(
    _In_ GI_KIND Kind,
    _In_ BOOL Added,
    _In_ IInspectable *Controller)
{
    switch (Kind)
    {
        case GiKindRaw:
        {
            rt::ComPtr<wgi::IRawGameController> Typed;
            if (SUCCEEDED(Controller->QueryInterface(__uuidof(wgi::IRawGameController), Typed.PutVoid())))
                (Added ? GiEvents<wgi::RawGameController>::Added : GiEvents<wgi::RawGameController>::Removed).Invoke(nullptr, Typed.Get());
            break;
        }

        case GiKindGamepad:
        {
            rt::ComPtr<wgi::IGamepad> Typed;
            if (SUCCEEDED(Controller->QueryInterface(__uuidof(wgi::IGamepad), Typed.PutVoid())))
                (Added ? GiEvents<wgi::Gamepad>::Added : GiEvents<wgi::Gamepad>::Removed).Invoke(nullptr, Typed.Get());
            break;
        }

        case GiKindNavigation:
        {
            rt::ComPtr<wgi::IUINavigationController> Typed;
            if (SUCCEEDED(Controller->QueryInterface(__uuidof(wgi::IUINavigationController), Typed.PutVoid())))
            {
                (Added ? GiEvents<wgi::UINavigationController>::Added : GiEvents<wgi::UINavigationController>::Removed)
                    .Invoke(nullptr, Typed.Get());
            }
            break;
        }

        default:
            break;
    }
}
