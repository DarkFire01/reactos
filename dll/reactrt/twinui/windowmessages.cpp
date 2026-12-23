/*
 * PROJECT:     ReactOS Immersive Shell
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Window message service: a worker window whose messages shell components subscribe to
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "twinui.hpp"
#include <shlobj.h>
#include <reactos/shlwapi_undoc.h>

namespace
{
    /* Message numbers the requests subscribe their sinks to */
    constexpr UINT HotkeyMessage = 0x0312;
    constexpr UINT SessionChangeMessage = 0x02B1;
    constexpr UINT PowerBroadcastMessage = 0x0218;
    constexpr UINT PointerDeviceChangeMessage = 0x0238;
    constexpr UINT PointerDeviceInRangeMessage = 0x0239;
    constexpr UINT PointerDeviceOutOfRangeMessage = 0x023A;

    /* IMMERSIVE_POINTER_DEVICE_NOTIFICATION_TYPE asking for device changes only */
    constexpr INT PointerDeviceChanges = 1;

    /* HPOWERNOTIFY, and DEVICE_NOTIFY_WINDOW_HANDLE for a window recipient */
    using PowerNotifyHandle = PVOID;
    constexpr DWORD NotifyByWindow = 0;

    /* BlockHotKeyRegistrationFlags */
    constexpr DWORD HotkeyNeverRegister = 0x1;
    constexpr DWORD HotkeyBlockedForAssignedAccess = 0x4;
    constexpr DWORD HotkeyBlockedForShellLauncher = 0x8;

    template <class Function>
    Function
    LookupExport(
        _In_ PCWSTR Module,
        _In_ PCSTR Name)
    {
        HMODULE Handle = GetModuleHandleW(Module);

        if (!Handle)
            Handle = LoadLibraryW(Module);
        if (!Handle)
            return nullptr;
        return reinterpret_cast<Function>(GetProcAddress(Handle, Name));
    }

    class WindowMessageService final : public ish::Component<WindowMessageService, IImmersiveWindowMessageService>
    {
    public:
        HRESULT
        Initialize() noexcept
        {
            /* ReactOS has neither multi-app assigned access nor Shell Launcher, so no policy withholds a hotkey */
            m_HotkeyBlockMask = 0;
            return m_Services.Add(SID_WindowMessageService);
        }

        STDMETHODIMP
        Register(
            UINT Message,
            IImmersiveWindowMessageNotification *Sink,
            DWORD *Cookie) override
        {
            return AddSink(&Message, 1, Sink, Cookie);
        }

        STDMETHODIMP
        Unregister(
            DWORD Cookie) override
        {
            std::lock_guard Lock(m_Lock);
            if (!Cookie || Cookie > m_Sinks.size() || !m_Sinks[Cookie - 1].Target)
                return E_INVALIDARG;
            m_Sinks[Cookie - 1].Target.Reset();
            m_Sinks[Cookie - 1].Messages.clear();
            return S_OK;
        }

        STDMETHODIMP
        SendMessageW(
            UINT Message,
            WPARAM WParam,
            LPARAM LParam) override
        {
            ::SendMessageW(m_Window, Message, WParam, LParam);
            return S_OK;
        }

        STDMETHODIMP
        PostMessageW(
            UINT Message,
            WPARAM WParam,
            LPARAM LParam) override
        {
            ::PostMessageW(m_Window, Message, WParam, LParam);
            return S_OK;
        }

        /* The sink hears WM_HOTKEY; each hotkey the policy allows is registered on the worker window */
        STDMETHODIMP
        RequestHotkeys(
            UINT Count,
            const ImmersiveHotkeyRegistration *Hotkeys,
            IImmersiveWindowMessageNotification *Sink,
            DWORD *Cookie) override
        {
            std::lock_guard Lock(m_Lock);
            const HRESULT Status = Register(HotkeyMessage, Sink, Cookie);

            if (FAILED(Status))
                return Status;
            for (UINT Index = 0; Index < Count; Index++)
            {
                const ImmersiveHotkeyRegistration &Hotkey = Hotkeys[Index];

                if (!HotkeyAllowed(Hotkey.BlockFlags))
                    continue;
                RegisterHotKey(m_Window, Hotkey.Id, Hotkey.Modifiers, Hotkey.VirtualKey);
                try
                {
                    m_Hotkeys.push_back({ *Cookie, Hotkey.Id });
                }
                catch (...)
                {
                }
            }
            return Status;
        }

        /* A hotkey stays registered while another request still holds its id */
        STDMETHODIMP
        UnrequestHotkeys(
            DWORD Cookie) override
        {
            std::lock_guard Lock(m_Lock);

            if (m_Window)
            {
                for (size_t Remaining = m_Hotkeys.size(); Remaining; Remaining--)
                {
                    const HotkeyOwner Entry = m_Hotkeys[Remaining - 1];

                    if (Entry.Cookie != Cookie)
                        continue;
                    m_Hotkeys.erase(m_Hotkeys.begin() + (Remaining - 1));
                    const bool Shared = std::any_of(m_Hotkeys.begin(), m_Hotkeys.end(),
                                                    [&Entry](const HotkeyOwner &Each) { return Each.Id == Entry.Id; });
                    if (!Shared)
                        UnregisterHotKey(m_Window, Entry.Id);
                }
            }
            return Unregister(Cookie);
        }

        /* Session notifications are asked for once, by the first request */
        STDMETHODIMP
        RequestWTSSessionNotification(
            IImmersiveWindowMessageNotification *Sink,
            DWORD *Cookie) override
        {
            using RegisterSession = BOOL (WINAPI *)(HWND, DWORD);
            std::lock_guard Lock(m_Lock);
            const auto Subscribe = LookupExport<RegisterSession>(L"wtsapi32.dll", "WTSRegisterSessionNotification");
            HRESULT Status;

            if (!Subscribe)
                return S_OK;
            if (m_SessionCookies.empty() && !Subscribe(m_Window, 0))
            {
                const DWORD Error = GetLastError();
                if (Error)
                    return HRESULT_FROM_WIN32(Error);
            }
            Status = Register(SessionChangeMessage, Sink, Cookie);
            if (FAILED(Status))
                return Status;
            try
            {
                m_SessionCookies.push_back(*Cookie);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return S_OK;
        }

        STDMETHODIMP
        UnrequestWTSSessionNotification(
            DWORD Cookie) override
        {
            using UnregisterSession = BOOL (WINAPI *)(HWND);
            std::lock_guard Lock(m_Lock);

            if (m_Window)
            {
                auto Item = std::find(m_SessionCookies.rbegin(), m_SessionCookies.rend(), Cookie);
                if (Item != m_SessionCookies.rend())
                    m_SessionCookies.erase(std::next(Item).base());
                if (m_SessionCookies.empty())
                {
                    const auto Unsubscribe = LookupExport<UnregisterSession>(L"wtsapi32.dll", "WTSUnRegisterSessionNotification");
                    if (Unsubscribe)
                        Unsubscribe(m_Window);
                }
            }
            return Unregister(Cookie);
        }

        /* The sink hears WM_POWERBROADCAST; a setting the system will not report keeps the sink anyway */
        STDMETHODIMP
        RequestPowerSettingNotification(
            const GUID *Setting,
            IImmersiveWindowMessageNotification *Sink,
            DWORD *Cookie) override
        {
            using RegisterSetting = PowerNotifyHandle (WINAPI *)(HANDLE, LPCGUID, DWORD);
            std::lock_guard Lock(m_Lock);
            const HRESULT Status = Register(PowerBroadcastMessage, Sink, Cookie);

            if (FAILED(Status))
                return Status;
            const auto Subscribe = LookupExport<RegisterSetting>(L"user32.dll", "RegisterPowerSettingNotification");
            const PowerNotifyHandle Notify = Subscribe ? Subscribe(m_Window, Setting, NotifyByWindow) : nullptr;
            if (!Notify)
                return Status;
            try
            {
                m_PowerSettings.push_back({ *Cookie, *Setting, Notify });
            }
            catch (...)
            {
            }
            return Status;
        }

        STDMETHODIMP
        UnrequestPowerSettingNotification(
            DWORD Cookie) override
        {
            using UnregisterSetting = BOOL (WINAPI *)(PowerNotifyHandle);
            std::lock_guard Lock(m_Lock);

            if (m_Window)
            {
                auto Item = std::find_if(m_PowerSettings.rbegin(), m_PowerSettings.rend(),
                                         [Cookie](const PowerSetting &Each) { return Each.Cookie == Cookie; });
                if (Item != m_PowerSettings.rend())
                {
                    const auto Unsubscribe = LookupExport<UnregisterSetting>(L"user32.dll", "UnregisterPowerSettingNotification");
                    if (Unsubscribe)
                        Unsubscribe(Item->Notify);
                    m_PowerSettings.erase(std::next(Item).base());
                }
            }
            return Unregister(Cookie);
        }

        /* Device changes alone, or range changes; the window asks for pointer device messages once */
        STDMETHODIMP
        RequestPointerDeviceNotification(
            IImmersiveWindowMessageNotification *Sink,
            INT Type,
            DWORD *Cookie) override
        {
            using RegisterDevices = BOOL (WINAPI *)(HWND, BOOL);
            static constexpr UINT RangeMessages[] = { PointerDeviceOutOfRangeMessage, PointerDeviceInRangeMessage };
            std::lock_guard Lock(m_Lock);
            HRESULT Status;

            if (Type == PointerDeviceChanges)
                Status = Register(PointerDeviceChangeMessage, Sink, Cookie);
            else
                Status = AddSink(RangeMessages, ARRAYSIZE(RangeMessages), Sink, Cookie);
            if (SUCCEEDED(Status) && !m_PointerDevicesRegistered)
            {
                const auto Subscribe = LookupExport<RegisterDevices>(L"user32.dll", "RegisterPointerDeviceNotifications");
                m_PointerDevicesRegistered = Subscribe && Subscribe(m_Window, TRUE);
            }
            return Status;
        }

        STDMETHODIMP
        UnrequestPointerDeviceNotification(
            DWORD Cookie) override
        {
            return Unregister(Cookie);
        }

        /* Windows hands the worker window to DWM for iconic thumbnails; ReactOS DWM has no such notification */
        STDMETHODIMP
        RegisterDwmIconicThumbnailWindow() override
        {
            return S_OK;
        }

        /* Device posture events only exist on foldable hardware builds */
        STDMETHODIMP
        RegisterDevicePosture() override
        {
            return S_OK;
        }

        STDMETHODIMP
        UnregisterDevicePosture() override
        {
            return S_OK;
        }

    protected:
        HRESULT
        OnPublish(
            _In_ IServiceProvider *Shell,
            _In_ IProfferService *Proffer) noexcept override
        {
            UNREFERENCED_PARAMETER(Shell);
            UNREFERENCED_PARAMETER(Proffer);

            m_Window = SHCreateWorkerWindowW(WindowProc, nullptr, 0, 0, nullptr, reinterpret_cast<LONG_PTR>(this));
            if (!m_Window)
            {
                const DWORD Error = GetLastError();
                return Error ? HRESULT_FROM_WIN32(Error) : E_FAIL;
            }
            return S_OK;
        }

        HRESULT
        OnShutdown(
            _In_ IProfferService *Proffer) noexcept override
        {
            UNREFERENCED_PARAMETER(Proffer);

            if (m_Window)
            {
                DestroyWindow(m_Window);
                m_Window = nullptr;
            }
            return S_OK;
        }

    private:
        struct Sink
        {
            std::vector<UINT> Messages;
            rt::ComPtr<IImmersiveWindowMessageNotification> Target;
        };

        struct HotkeyOwner
        {
            DWORD Cookie;
            INT Id;
        };

        struct PowerSetting
        {
            DWORD Cookie;
            GUID Setting;
            PowerNotifyHandle Notify;
        };

        /* HotKeyRegistrationFilter::IsHotKeyAllowed */
        bool
        HotkeyAllowed(
            _In_ DWORD BlockFlags) const noexcept
        {
            if (!BlockFlags)
                return true;
            return !(BlockFlags & HotkeyNeverRegister) && !(BlockFlags & m_HotkeyBlockMask);
        }

        /* The first free slot takes the sink; its cookie is the slot plus one */
        HRESULT
        AddSink(
            _In_reads_(Count) const UINT *Messages,
            _In_ size_t Count,
            _In_ IImmersiveWindowMessageNotification *Target,
            _Out_ DWORD *Cookie)
        {
            if (!Cookie)
                return E_POINTER;
            *Cookie = 0;
            if (!Target)
                return E_INVALIDARG;

            std::lock_guard Lock(m_Lock);
            size_t Slot = 0;
            while (Slot < m_Sinks.size() && m_Sinks[Slot].Target)
                Slot++;
            try
            {
                if (Slot == m_Sinks.size())
                    m_Sinks.emplace_back();
                m_Sinks[Slot].Messages.assign(Messages, Messages + Count);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            m_Sinks[Slot].Target = Target;
            *Cookie = static_cast<DWORD>(Slot + 1);
            return S_OK;
        }

        /* Hands a message to every sink registered for it */
        VOID
        Deliver(
            _In_ UINT Message,
            _In_ WPARAM WParam,
            _In_ LPARAM LParam)
        {
            std::vector<rt::ComPtr<IImmersiveWindowMessageNotification>> Targets;

            {
                std::lock_guard Lock(m_Lock);
                for (const Sink &Item : m_Sinks)
                {
                    if (!Item.Target || std::find(Item.Messages.begin(), Item.Messages.end(), Message) == Item.Messages.end())
                        continue;
                    try
                    {
                        Targets.push_back(Item.Target);
                    }
                    catch (...)
                    {
                        break;
                    }
                }
            }
            for (const rt::ComPtr<IImmersiveWindowMessageNotification> &Target : Targets)
                Target->OnMessage(Message, WParam, LParam);
        }

        static LRESULT CALLBACK
        WindowProc(
            _In_ HWND Window,
            _In_ UINT Message,
            _In_ WPARAM WParam,
            _In_ LPARAM LParam)
        {
            WindowMessageService *Self = reinterpret_cast<WindowMessageService *>(GetWindowLongPtrW(Window, 0));

            if (Self)
                Self->Deliver(Message, WParam, LParam);
            return DefWindowProcW(Window, Message, WParam, LParam);
        }

        std::recursive_mutex m_Lock;
        std::vector<Sink> m_Sinks;
        std::vector<HotkeyOwner> m_Hotkeys;
        std::vector<DWORD> m_SessionCookies;
        std::vector<PowerSetting> m_PowerSettings;
        DWORD m_HotkeyBlockMask = 0;
        bool m_PointerDevicesRegistered = false;
        HWND m_Window = nullptr;
    };
}

HRESULT
CreateWindowMessageService(
    _In_ REFIID Iid,
    _Outptr_ void **Result) noexcept
{
    return ish::CreateInstanceOf<WindowMessageService>(Iid, Result);
}
