/*
 * PROJECT:     ReactOS Immersive Shell
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Shell experience dispatcher: finds experience views and reports them to their experiences
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "twinui.hpp"
#include <singleview.hpp>
#include <appmodel.h>
#include <string>

namespace
{
    /* Shell hook codes for a top-level window appearing and going away, ascending */
    constexpr UINT_PTR WindowHookCodes[] = { HSHELL_WINDOWCREATED, HSHELL_WINDOWDESTROYED };

    /* user32 exports these by ordinal only */
    constexpr WORD AcquireIamKeyOrdinal = 2509;
    constexpr WORD EnableIamAccessOrdinal = 2510;

    /* WINDOWCOMPOSITIONATTRIB value for a cloak request */
    constexpr DWORD CompositionCloak = 17;

    struct CompositionAttribute
    {
        DWORD Attribute;
        PVOID Data;
        SIZE_T Size;
    };

    /*
     * The one immersive app manager key the shell process may take on its desktop. Access is granted per
     * thread, so every operation enables it, runs, and revokes it under one lock.
     */
    class IamAccess
    {
    public:
        template <class Operation>
        HRESULT
        Run(
            _In_ Operation &&Work)
        {
            std::call_once(m_Once, [this] { Acquire(); });
            if (!m_Enable)
                return HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED);

            std::lock_guard Lock(m_Lock);
            if (!m_Enable(m_Key, TRUE))
                return HRESULT_FROM_WIN32(GetLastError());
            const HRESULT Status = Work();
            m_Enable(m_Key, FALSE);
            return Status;
        }

    private:
        VOID
        Acquire() noexcept
        {
            const HMODULE User = GetModuleHandleW(L"user32.dll");
            BOOL (WINAPI *Take)(PULONG64);

            if (!User)
                return;
            Take = reinterpret_cast<BOOL (WINAPI *)(PULONG64)>(GetProcAddress(User, MAKEINTRESOURCEA(AcquireIamKeyOrdinal)));
            auto Enable = reinterpret_cast<BOOL (WINAPI *)(ULONG64, BOOL)>(GetProcAddress(User, MAKEINTRESOURCEA(EnableIamAccessOrdinal)));
            if (Take && Enable && Take(&m_Key))
                m_Enable = Enable;
        }

        std::once_flag m_Once;
        std::mutex m_Lock;
        ULONG64 m_Key = 0;
        BOOL (WINAPI *m_Enable)(ULONG64, BOOL) = nullptr;
    };

    IamAccess ShellAccess;

    /* An experience's window as the dispatcher hands it out */
    class ExperienceView final : public ish::Object<ExperienceView, IShellExperienceView>
    {
    public:
        explicit ExperienceView(
            _In_ HWND Window) noexcept : m_Window(Window)
        {
        }

        STDMETHODIMP
        GetWindow(
            HWND *Window) override
        {
            if (!Window)
                return E_POINTER;
            *Window = m_Window;
            return S_OK;
        }

        STDMETHODIMP
        GetProcessId(
            DWORD *ProcessId) override
        {
            if (!ProcessId)
                return E_POINTER;
            *ProcessId = 0;
            GetWindowThreadProcessId(m_Window, ProcessId);
            return *ProcessId ? S_OK : HRESULT_FROM_WIN32(ERROR_INVALID_WINDOW_HANDLE);
        }

    private:
        HWND m_Window;
    };

    class ShellExperienceDispatcher final
        : public ish::Component<ShellExperienceDispatcher, IShellExperienceDispatcher, IShellPresentationOperations, IImmersiveShellHookNotification>
    {
    public:
        HRESULT
        Initialize() noexcept
        {
            return m_Services.Add(CLSID_ShellExperienceDispatcher);
        }

        STDMETHODIMP
        SubscribeToServices(
            IServiceProvider *Shell) override
        {
            rt::ComPtr<IImmersiveShellHookService> Hooks;
            HRESULT Status;

            Status = Shell->QueryService(SID_ShellHookService, __uuidof(IImmersiveShellHookService), Hooks.PutVoid());
            if (FAILED(Status))
                return Status;
            Status = Hooks->Register(WindowHookCodes, ARRAYSIZE(WindowHookCodes), static_cast<IImmersiveShellHookNotification *>(this), &m_HookCookie);
            if (FAILED(Status))
                return Status;

            std::lock_guard Lock(m_Lock);
            m_Ready = true;
            return S_OK;
        }

        STDMETHODIMP
        UnsubscribeFromServices(
            IServiceProvider *Shell) override
        {
            rt::ComPtr<IImmersiveShellHookService> Hooks;

            {
                std::lock_guard Lock(m_Lock);
                m_Ready = false;
                m_Registrations.clear();
                m_Views.clear();
            }
            if (m_HookCookie && SUCCEEDED(Shell->QueryService(SID_ShellHookService, __uuidof(IImmersiveShellHookService), Hooks.PutVoid())))
                Hooks->Unregister(m_HookCookie);
            m_HookCookie = 0;
            m_Queue.Drain();
            return S_OK;
        }

        STDMETHODIMP
        GetIids(
            ULONG *Count,
            IID **Iids) override
        {
            static const IID List[] = { __uuidof(IShellExperienceDispatcher) };

            if (!Count || !Iids)
                return E_POINTER;
            return rt::CopyIids(List, Count, Iids);
        }

        STDMETHODIMP
        GetRuntimeClassName(
            HSTRING *ClassName) override
        {
            return rt::MakeString(L"Windows.Internal.Shell.Experience.ShellExperienceDispatcher", ClassName);
        }

        STDMETHODIMP
        GetTrustLevel(
            TrustLevel *Level) override
        {
            if (!Level)
                return E_POINTER;
            *Level = BaseTrust;
            return S_OK;
        }

        /* One registration per AUMID and experience; every registration of an AUMID shares its flags */
        STDMETHODIMP
        RegisterForShellExperienceViewEvents(
            HSTRING Aumid,
            HSTRING HostId,
            HSTRING ExperienceId,
            UINT Flags,
            IShellExperienceViewHandler *Handler,
            EventRegistrationToken *Token) override
        {
            Registration Entry;
            rt::ComPtr<ExperienceView> Existing;

            if (!Handler || !Token)
                return E_POINTER;
            Token->value = 0;
            if (WindowsIsStringEmpty(Aumid) || WindowsIsStringEmpty(ExperienceId))
                return E_INVALIDARG;

            try
            {
                Entry.Aumid = WindowsGetStringRawBuffer(Aumid, nullptr);
                Entry.ExperienceId = WindowsGetStringRawBuffer(ExperienceId, nullptr);
                Entry.HostId = WindowsIsStringEmpty(HostId) ? DefaultExperienceHostId : WindowsGetStringRawBuffer(HostId, nullptr);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            Entry.Flags = Flags & ExperienceRegisterFullTrust;
            Entry.Handler = Handler;

            {
                std::lock_guard Lock(m_Lock);
                if (!m_Ready)
                    return RO_E_CLOSED;
                for (const Registration &Item : m_Registrations)
                {
                    if (!SameText(Item.Aumid, Entry.Aumid))
                        continue;
                    if (SameText(Item.ExperienceId, Entry.ExperienceId))
                        return HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
                    if (Item.Flags != Entry.Flags)
                        return HRESULT_FROM_WIN32(ERROR_INVALID_FLAGS);
                }
                Entry.Token = ++m_LastToken;
                try
                {
                    m_Registrations.push_back(Entry);
                }
                catch (...)
                {
                    return E_OUTOFMEMORY;
                }
                Existing = FindView(Entry.Aumid);
            }
            Token->value = Entry.Token;

            /* A view that already exists is reported to the new registration at once */
            if (!Existing)
                Existing = DiscoverView(Entry.Aumid);
            if (Existing)
                Deliver(Handler, Existing.Get(), ViewChange::Created);
            return S_OK;
        }

        STDMETHODIMP
        UnregisterForShellExperienceViewEvents(
            EventRegistrationToken Token) override
        {
            std::lock_guard Lock(m_Lock);
            auto Item = std::find_if(m_Registrations.begin(), m_Registrations.end(),
                                     [&Token](const Registration &Each) { return Each.Token == Token.value; });
            if (Item == m_Registrations.end())
                return E_INVALIDARG;
            m_Registrations.erase(Item);
            return S_OK;
        }

        STDMETHODIMP
        IsRegisteredApp(
            HSTRING Aumid,
            boolean *Registered) override
        {
            if (!Registered)
                return E_POINTER;
            const PCWSTR Name = WindowsGetStringRawBuffer(Aumid, nullptr);

            std::lock_guard Lock(m_Lock);
            *Registered = std::any_of(m_Registrations.begin(), m_Registrations.end(),
                                      [Name](const Registration &Each) { return SameText(Each.Aumid, Name); });
            return S_OK;
        }

        /* CPrivilegedPresentationOperations::SetShellCloak: the shell's cloak, under immersive access */
        STDMETHODIMP
        SetShellCloak(
            HWND Window,
            BOOL Cloak) override
        {
            return ShellAccess.Run([Window, Cloak]()
            {
                BOOL Value = Cloak != FALSE;
                HRESULT Status = DwmSetWindowAttribute(Window, DWMWA_CLOAK, &Value, sizeof(Value));
                if (SUCCEEDED(Status))
                    return Status;

                /* A compositor without the attribute still lets win32k record the shell's cloak */
                using SetAttribute = BOOL (WINAPI *)(HWND, CompositionAttribute *);
                const HMODULE User = GetModuleHandleW(L"user32.dll");
                const auto Set = User ? reinterpret_cast<SetAttribute>(GetProcAddress(User, "SetWindowCompositionAttribute")) : nullptr;
                CompositionAttribute Data = { CompositionCloak, &Value, sizeof(Value) };
                if (!Set)
                    return Status;
                return Set(Window, &Data) ? S_OK : HRESULT_FROM_WIN32(GetLastError());
            });
        }

        STDMETHODIMP
        SetWindowBand(
            HWND Window,
            DWORD Band) override
        {
            return ShellAccess.Run([Window, Band]()
            {
                using SetBand = BOOL (WINAPI *)(HWND, HWND, DWORD);
                const HMODULE User = GetModuleHandleW(L"user32.dll");
                const auto Set = User ? reinterpret_cast<SetBand>(GetProcAddress(User, "SetWindowBand")) : nullptr;
                if (!Set)
                    return HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
                return Set(Window, nullptr, Band) ? S_OK : HRESULT_FROM_WIN32(GetLastError());
            });
        }

        STDMETHODIMP
        OnShellHookMessage(
            WPARAM Code,
            LPARAM Param) override
        {
            const HWND Window = reinterpret_cast<HWND>(Param);

            if (Code == HSHELL_WINDOWCREATED)
                OnWindowCreated(Window);
            else if (Code == HSHELL_WINDOWDESTROYED)
                OnWindowDestroyed(Window);
            return S_OK;
        }

    private:
        struct Registration
        {
            std::wstring Aumid;
            std::wstring ExperienceId;
            std::wstring HostId;
            UINT Flags = 0;
            INT64 Token = 0;
            rt::ComPtr<IShellExperienceViewHandler> Handler;
        };

        struct TrackedView
        {
            std::wstring Aumid;
            rt::ComPtr<ExperienceView> View;
            HWND Window;
        };

        static bool
        SameText(
            _In_ const std::wstring &First,
            _In_ PCWSTR Second)
        {
            return CompareStringOrdinal(First.c_str(), -1, Second, -1, TRUE) == CSTR_EQUAL;
        }

        static bool
        SameText(
            _In_ const std::wstring &First,
            _In_ const std::wstring &Second)
        {
            return SameText(First, Second.c_str());
        }

        /* Called with m_Lock held */
        rt::ComPtr<ExperienceView>
        FindView(
            _In_ const std::wstring &Aumid)
        {
            for (const TrackedView &Item : m_Views)
            {
                if (SameText(Item.Aumid, Aumid))
                    return Item.View;
            }
            return {};
        }

        /* Called with m_Lock held */
        std::vector<rt::ComPtr<IShellExperienceViewHandler>>
        HandlersOf(
            _In_ const std::wstring &Aumid)
        {
            std::vector<rt::ComPtr<IShellExperienceViewHandler>> List;
            for (const Registration &Item : m_Registrations)
            {
                if (SameText(Item.Aumid, Aumid))
                    List.push_back(Item.Handler);
            }
            return List;
        }

        VOID
        Deliver(
            _In_ IShellExperienceViewHandler *Handler,
            _In_ ExperienceView *View,
            _In_ ViewChange Change)
        {
            rt::ComPtr<IShellExperienceViewHandler> Target(Handler);
            rt::ComPtr<IShellExperienceView> Subject(static_cast<IShellExperienceView *>(View));

            m_Queue.Post([Target, Subject, Change]() { Target->OnViewChange(Subject.Get(), Change); });
        }

        /* Tracks a window of a registered AUMID; the first one of an AUMID is its experience view */
        rt::ComPtr<ExperienceView>
        Track(
            _In_ HWND Window,
            _In_ PCWSTR Aumid,
            _Out_ std::vector<rt::ComPtr<IShellExperienceViewHandler>> &Handlers)
        {
            rt::ComPtr<ExperienceView> View;

            std::lock_guard Lock(m_Lock);
            try
            {
                Handlers = HandlersOf(Aumid);
                if (Handlers.empty() || FindView(Aumid))
                {
                    Handlers.clear();
                    return {};
                }
                View = rt::Adopt(new (std::nothrow) ExperienceView(Window));
                if (!View)
                    return {};
                m_Views.push_back({ Aumid, View, Window });
            }
            catch (...)
            {
                Handlers.clear();
                return {};
            }
            return View;
        }

        VOID
        OnWindowCreated(
            _In_ HWND Window)
        {
            WCHAR Aumid[APPLICATION_USER_MODEL_ID_MAX_LENGTH];
            std::vector<rt::ComPtr<IShellExperienceViewHandler>> Handlers;

            if (!Window || GetWindow(Window, GW_OWNER) || !ish::AumidOfWindow(Window, Aumid, ARRAYSIZE(Aumid)))
                return;
            rt::ComPtr<ExperienceView> View = Track(Window, Aumid, Handlers);
            if (!View)
                return;
            for (rt::ComPtr<IShellExperienceViewHandler> &Handler : Handlers)
                Deliver(Handler.Get(), View.Get(), ViewChange::Created);
        }

        VOID
        OnWindowDestroyed(
            _In_ HWND Window)
        {
            std::vector<rt::ComPtr<IShellExperienceViewHandler>> Handlers;
            rt::ComPtr<ExperienceView> View;
            {
                std::lock_guard Lock(m_Lock);
                auto Item = std::find_if(m_Views.begin(), m_Views.end(), [Window](const TrackedView &Each) { return Each.Window == Window; });
                if (Item == m_Views.end())
                    return;
                View = Item->View;
                try
                {
                    Handlers = HandlersOf(Item->Aumid);
                }
                catch (...)
                {
                    Handlers.clear();
                }
                m_Views.erase(Item);
            }
            for (rt::ComPtr<IShellExperienceViewHandler> &Handler : Handlers)
                Deliver(Handler.Get(), View.Get(), ViewChange::Destroyed);
        }

        struct DiscoverContext
        {
            PCWSTR Aumid;
            HWND Found;
        };

        static BOOL CALLBACK
        MatchWindow(
            _In_ HWND Window,
            _In_ LPARAM Parameter)
        {
            DiscoverContext *Context = reinterpret_cast<DiscoverContext *>(Parameter);
            WCHAR Aumid[APPLICATION_USER_MODEL_ID_MAX_LENGTH];

            if (GetWindow(Window, GW_OWNER) || !IsWindowVisible(Window))
                return TRUE;
            if (!ish::AumidOfWindow(Window, Aumid, ARRAYSIZE(Aumid)) || CompareStringOrdinal(Aumid, -1, Context->Aumid, -1, TRUE) != CSTR_EQUAL)
                return TRUE;
            Context->Found = Window;
            return FALSE;
        }

        /* Finds a window an app made before its experience registered */
        rt::ComPtr<ExperienceView>
        DiscoverView(
            _In_ const std::wstring &Aumid)
        {
            DiscoverContext Context = { Aumid.c_str(), nullptr };
            std::vector<rt::ComPtr<IShellExperienceViewHandler>> Handlers;

            EnumWindows(MatchWindow, reinterpret_cast<LPARAM>(&Context));
            if (!Context.Found)
                return {};
            return Track(Context.Found, Aumid.c_str(), Handlers);
        }

        std::mutex m_Lock;
        std::vector<Registration> m_Registrations;
        std::vector<TrackedView> m_Views;
        INT64 m_LastToken = 0;
        DWORD m_HookCookie = 0;
        bool m_Ready = false;
        ish::TaskQueue m_Queue;
    };
}

HRESULT
CreateShellExperienceDispatcher(
    _In_ REFIID Iid,
    _Outptr_ void **Result) noexcept
{
    return ish::CreateInstanceOf<ShellExperienceDispatcher>(Iid, Result);
}
