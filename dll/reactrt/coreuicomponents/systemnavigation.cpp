/*
 * PROJECT:     ReactOS Core UI Components
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.UI.Core.SystemNavigationManager and its preview companion
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "coreuicomponents.hpp"

namespace
{
    using BackRequestedHandler = wf::IEventHandler<wuc::BackRequestedEventArgs *>;

    /* Reusable adapter delegate that forwards to a member of its owner, which outlives it */
    template <class Owner>
    class CuiMemberHandler final : public ICuiObjectEventHandler
    {
    public:
        using Method = HRESULT (Owner::*)(IInspectable *, IInspectable *);

        CuiMemberHandler(
            _In_ Owner *Target,
            _In_ Method Call) noexcept : m_Target(Target), m_Call(Call)
        {
            rt::ObjectCount.fetch_add(1);
        }

        ~CuiMemberHandler()
        {
            rt::ObjectCount.fetch_sub(1);
        }

        STDMETHODIMP
        QueryInterface(
            _In_ REFIID Iid,
            _Outptr_ void **Object) override
        {
            if (!Object)
                return E_POINTER;
            if (IsEqualIID(Iid, IID_IUnknown) || IsEqualIID(Iid, __uuidof(ICuiObjectEventHandler)) || IsEqualIID(Iid, IID_IAgileObject))
            {
                *Object = static_cast<ICuiObjectEventHandler *>(this);
                AddRef();
                return S_OK;
            }
            *Object = nullptr;
            return E_NOINTERFACE;
        }

        STDMETHODIMP_(ULONG) AddRef() override { return m_References.fetch_add(1) + 1; }

        STDMETHODIMP_(ULONG)
        Release() override
        {
            const ULONG Remaining = m_References.fetch_sub(1) - 1;
            if (Remaining == 0)
                delete this;
            return Remaining;
        }

        STDMETHODIMP
        Invoke(
            _In_opt_ IInspectable *Sender,
            _In_opt_ IInspectable *Args) override
        {
            return (m_Target->*m_Call)(Sender, Args);
        }

    private:
        std::atomic<ULONG> m_References{ 1 };
        Owner *m_Target;
        Method m_Call;
    };

    class CuiBackRequestedArgs final : public rt::Object<CuiBackRequestedArgs, wuc::IBackRequestedEventArgs>
    {
    public:
        static constexpr std::wstring_view ClassName() { return L"Windows.UI.Core.BackRequestedEventArgs"; }

        STDMETHODIMP
        get_Handled(
            _Out_ boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Handled;
            return S_OK;
        }

        STDMETHODIMP
        put_Handled(
            _In_ boolean Value) override
        {
            m_Handled = Value;
            return S_OK;
        }

    private:
        boolean m_Handled = FALSE;
    };

    /* Close request seen by the app, backed by the window adapter's own arguments */
    class CuiCloseArgs final : public rt::Object<CuiCloseArgs, wucp::ISystemNavigationCloseRequestedPreviewEventArgs>
    {
    public:
        static constexpr std::wstring_view ClassName() { return L"Windows.UI.Core.Preview.SystemNavigationCloseRequestedPreviewEventArgs"; }

        explicit CuiCloseArgs(
            _In_ ICuiAdapterCloseArgs *Inner) noexcept : m_Inner(Inner)
        {
        }

        STDMETHODIMP
        get_Handled(
            _Out_ boolean *Value) override
        {
            return m_Inner->get_Handled(Value);
        }

        STDMETHODIMP
        put_Handled(
            _In_ boolean Value) override
        {
            return m_Inner->put_Handled(Value);
        }

        STDMETHODIMP
        GetDeferral(
            _Outptr_ wf::IDeferral **Deferral) override
        {
            return m_Inner->GetDeferral(Deferral);
        }

    private:
        rt::ComPtr<ICuiAdapterCloseArgs> m_Inner;
    };

    class CuiNavigationManager final : public rt::Object<CuiNavigationManager,
                                                         wuc::ISystemNavigationManager,
                                                         wuc::ISystemNavigationManager2,
                                                         rt::Cloaked<wucp::ISystemNavigationManagerPreview>,
                                                         rt::Cloaked<wucp::ISystemNavigationManagerPreviewPrivate>>
    {
    public:
        static constexpr std::wstring_view ClassName() { return L"Windows.UI.Core.SystemNavigationManager"; }
        static constexpr ULONG WeakReferenceSlot = 1;

        bool Agile() const noexcept { return false; }

        explicit CuiNavigationManager(
            _In_opt_ ICuiNavigationAdapter *Adapter) noexcept : m_Adapter(Adapter)
        {
            if (!m_Adapter)
                return;

            rt::ComPtr<ICuiObjectEventHandler> OnBack =
                rt::Adopt<ICuiObjectEventHandler>(new (std::nothrow) CuiMemberHandler<CuiNavigationManager>(this, &CuiNavigationManager::OnBackRequested));
            if (OnBack)
                m_Adapter->add_BackRequested(OnBack.Get(), &m_BackToken);

            rt::ComPtr<ICuiObjectEventHandler> OnClose =
                rt::Adopt<ICuiObjectEventHandler>(new (std::nothrow) CuiMemberHandler<CuiNavigationManager>(this, &CuiNavigationManager::OnCloseRequested));
            if (OnClose)
                m_Adapter->add_CloseRequested(OnClose.Get(), &m_CloseToken);
        }

        /* ISystemNavigationManager */
        STDMETHODIMP
        add_BackRequested(
            _In_ BackRequestedHandler *Handler,
            _Out_ EventRegistrationToken *Token) override
        {
            if (!Handler)
                return E_INVALIDARG;
            return m_BackRequested.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_BackRequested(
            _In_ EventRegistrationToken Token) override
        {
            return m_BackRequested.Remove(Token);
        }

        /* ISystemNavigationManager2 */
        STDMETHODIMP
        get_AppViewBackButtonVisibility(
            _Out_ wuc::AppViewBackButtonVisibility *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = wuc::AppViewBackButtonVisibility_Visible;
            if (!m_Adapter)
                return S_OK;
            return m_Adapter->get_AppViewBackButtonVisibility(Value);
        }

        STDMETHODIMP
        put_AppViewBackButtonVisibility(
            _In_ wuc::AppViewBackButtonVisibility Value) override
        {
            if (!m_Adapter)
                return S_OK;
            return m_Adapter->put_AppViewBackButtonVisibility(Value);
        }

        /* ISystemNavigationManagerPreview, reached through the preview object */
        STDMETHODIMP
        add_CloseRequested(
            _In_ wucp::CloseRequestedHandler *Handler,
            _Out_ EventRegistrationToken *Token) override
        {
            if (!Handler || !Token)
                return E_INVALIDARG;

            const bool First = m_CloseRequested.Empty();
            const HRESULT Status = m_CloseRequested.Add(Handler, Token);
            if (FAILED(Status))
                return Status;

            /* The window only offers to hold its close once someone listens */
            if (First && m_Adapter)
                return m_Adapter->put_CanHandleCloseRequested(TRUE);
            return S_OK;
        }

        STDMETHODIMP
        remove_CloseRequested(
            _In_ EventRegistrationToken Token) override
        {
            const HRESULT Status = m_CloseRequested.Remove(Token);
            if (FAILED(Status))
                return Status;

            if (m_CloseRequested.Empty() && m_Adapter)
                return m_Adapter->put_CanHandleCloseRequested(TRUE);
            return S_OK;
        }

        /* ISystemNavigationManagerPreviewPrivate */
        STDMETHODIMP
        get_SystemNavigationManagerPreview(
            _Outptr_result_maybenull_ wucp::ISystemNavigationManagerPreview **Preview) override
        {
            if (!Preview)
                return E_POINTER;
            std::scoped_lock Lock(m_Lock);
            return m_Preview.CopyTo(Preview);
        }

        STDMETHODIMP
        put_SystemNavigationManagerPreview(
            _In_opt_ wucp::ISystemNavigationManagerPreview *Preview) override
        {
            std::scoped_lock Lock(m_Lock);
            m_Preview = Preview;
            return S_OK;
        }

    private:
        /* Raises BackRequested and reports whether the app took it */
        boolean
        InvokeBackButton()
        {
            rt::ComPtr<CuiBackRequestedArgs> Args = rt::Make<CuiBackRequestedArgs>();
            boolean Handled = FALSE;

            if (!Args)
                return FALSE;
            m_BackRequested.Invoke(Identity(), static_cast<wuc::IBackRequestedEventArgs *>(Args.Get()));
            Args->get_Handled(&Handled);
            return Handled;
        }

        HRESULT
        OnBackRequested(
            _In_opt_ IInspectable *Sender,
            _In_ IInspectable *Args)
        {
            rt::ComPtr<ICuiAdapterBackArgs> Back;

            UNREFERENCED_PARAMETER(Sender);

            HRESULT Status = Args->QueryInterface(__uuidof(ICuiAdapterBackArgs), Back.PutVoid());
            if (FAILED(Status))
                return Status;
            Status = Back->put_Handled(InvokeBackButton());
            return FAILED(Status) ? Status : S_OK;
        }

        HRESULT
        OnCloseRequested(
            _In_opt_ IInspectable *Sender,
            _In_ IInspectable *Args)
        {
            rt::ComPtr<ICuiAdapterCloseArgs> Close;

            UNREFERENCED_PARAMETER(Sender);

            HRESULT Status = Args->QueryInterface(__uuidof(ICuiAdapterCloseArgs), Close.PutVoid());
            if (FAILED(Status))
                return Status;

            rt::ComPtr<CuiCloseArgs> Forwarded = rt::Make<CuiCloseArgs>(Close.Get());
            if (!Forwarded)
                return E_OUTOFMEMORY;
            m_CloseRequested.Invoke(Identity(), static_cast<wucp::ISystemNavigationCloseRequestedPreviewEventArgs *>(Forwarded.Get()));
            return S_OK;
        }

        rt::ComPtr<ICuiNavigationAdapter> m_Adapter;
        EventRegistrationToken m_BackToken{};
        EventRegistrationToken m_CloseToken{};
        rt::EventSource<BackRequestedHandler> m_BackRequested{ rt::EventWrap::Direct };
        rt::EventSource<wucp::CloseRequestedHandler> m_CloseRequested{ rt::EventWrap::Direct };
        std::mutex m_Lock;
        rt::ComPtr<wucp::ISystemNavigationManagerPreview> m_Preview;
    };

    /* One manager per CoreWindow, kept for the life of the process */
    std::mutex CuiNavigationLock;
    std::map<HWND, rt::ComPtr<CuiNavigationManager>> *CuiNavigationMap;

    class CuiNavigationFactory final : public rt::ActivationFactory<CuiNavigationFactory, wuc::ISystemNavigationManagerStatics>
    {
    public:
        static constexpr std::wstring_view ClassName() { return L"Windows.UI.Core.SystemNavigationManager"; }

        STDMETHODIMP
        GetForCurrentView(
            _Outptr_ wuc::ISystemNavigationManager **Manager) override
        {
            rt::ComPtr<wuc::ICoreWindow> Window;
            rt::ComPtr<ICoreWindowAdapterInterop> Adapters;
            rt::ComPtr<IUnknown> Unknown;
            rt::ComPtr<ICuiNavigationAdapter> Adapter;
            HWND WindowHandle;

            if (!Manager)
                return E_INVALIDARG;

            HRESULT Status = CuiGetThreadCoreWindow(Window.Put(), &WindowHandle);
            if (FAILED(Status))
                return Status;

            std::scoped_lock Lock(CuiNavigationLock);
            if (!CuiNavigationMap)
            {
                CuiNavigationMap = new (std::nothrow) std::map<HWND, rt::ComPtr<CuiNavigationManager>>();
                if (!CuiNavigationMap)
                    return E_OUTOFMEMORY;
            }

            auto Where = CuiNavigationMap->find(WindowHandle);
            if (Where != CuiNavigationMap->end())
            {
                *Manager = Where->second.Get();
                (*Manager)->AddRef();
                return S_OK;
            }

            /* A window without the adapter interface navigates on its own, with no system back button */
            Status = Window->QueryInterface(__uuidof(ICoreWindowAdapterInterop), Adapters.PutVoid());
            if (SUCCEEDED(Status))
            {
                Status = Adapters->get_SystemNavigationClientAdapter(Unknown.Put());
                if (FAILED(Status))
                    return Status;
                if (Unknown)
                {
                    Status = Unknown->QueryInterface(__uuidof(ICuiNavigationAdapter), Adapter.PutVoid());
                    if (FAILED(Status))
                        return Status;
                }
            }
            else if (Status != E_NOINTERFACE)
            {
                return Status;
            }

            rt::ComPtr<CuiNavigationManager> Created = rt::Make<CuiNavigationManager>(Adapter.Get());
            if (!Created)
                return E_OUTOFMEMORY;

            try
            {
                CuiNavigationMap->emplace(WindowHandle, Created);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }

            *Manager = Created.Detach();
            return S_OK;
        }
    };

    class CuiNavigationPreview final : public rt::Object<CuiNavigationPreview, wucp::ISystemNavigationManagerPreview>
    {
    public:
        static constexpr std::wstring_view ClassName() { return L"Windows.UI.Core.Preview.SystemNavigationManagerPreview"; }

        static std::span<const IID>
        IidList()
        {
            static const IID List[] = { __uuidof(wucp::ISystemNavigationManagerPreview), IID_IAgileObject };
            return List;
        }

        HRESULT
        Initialize(
            _In_ wuc::ISystemNavigationManager *Manager)
        {
            rt::ComPtr<IWeakReferenceSource> Source;

            HRESULT Status = Manager->QueryInterface(__uuidof(IWeakReferenceSource), Source.PutVoid());
            if (FAILED(Status))
                return Status;
            return Source->GetWeakReference(m_Manager.Put());
        }

        STDMETHODIMP
        add_CloseRequested(
            _In_ wucp::CloseRequestedHandler *Handler,
            _Out_ EventRegistrationToken *Token) override
        {
            rt::ComPtr<wucp::ISystemNavigationManagerPreview> Target;

            const HRESULT Status = Resolve(Target);
            if (FAILED(Status))
                return Status;
            return Target->add_CloseRequested(Handler, Token);
        }

        STDMETHODIMP
        remove_CloseRequested(
            _In_ EventRegistrationToken Token) override
        {
            rt::ComPtr<wucp::ISystemNavigationManagerPreview> Target;

            const HRESULT Status = Resolve(Target);
            if (FAILED(Status))
                return Status;
            return Target->remove_CloseRequested(Token);
        }

    private:
        /* The manager's own preview surface, while the manager is still alive */
        HRESULT
        Resolve(
            _Out_ rt::ComPtr<wucp::ISystemNavigationManagerPreview> &Target)
        {
            rt::ComPtr<wuc::ISystemNavigationManager> Manager;

            HRESULT Status = m_Manager->Resolve(__uuidof(wuc::ISystemNavigationManager), reinterpret_cast<IInspectable **>(Manager.Put()));
            if (FAILED(Status))
                return Status;
            if (!Manager)
                return RPC_E_DISCONNECTED;
            return Manager.As(Target);
        }

        rt::ComPtr<IWeakReference> m_Manager;
    };

    class CuiNavigationPreviewFactory final
        : public rt::ActivationFactory<CuiNavigationPreviewFactory, wucp::ISystemNavigationManagerPreviewStatics>
    {
    public:
        static constexpr std::wstring_view ClassName() { return L"Windows.UI.Core.Preview.SystemNavigationManagerPreview"; }

        STDMETHODIMP
        GetForCurrentView(
            _Outptr_ wucp::ISystemNavigationManagerPreview **Preview) override
        {
            rt::ComPtr<wuc::ISystemNavigationManagerStatics> Statics;
            rt::ComPtr<wuc::ISystemNavigationManager> Manager;
            rt::ComPtr<wucp::ISystemNavigationManagerPreviewPrivate> Private;
            rt::ComPtr<wucp::ISystemNavigationManagerPreview> Existing;
            const rt::StringReference Name(L"Windows.UI.Core.SystemNavigationManager");

            if (!Preview)
                return E_INVALIDARG;
            *Preview = nullptr;

            HRESULT Status = RoGetActivationFactory(Name.Get(), __uuidof(wuc::ISystemNavigationManagerStatics), Statics.PutVoid());
            if (FAILED(Status))
                return Status;
            Status = Statics->GetForCurrentView(Manager.Put());
            if (FAILED(Status))
                return Status;
            Status = Manager.As(Private);
            if (FAILED(Status))
                return Status;
            Status = Private->get_SystemNavigationManagerPreview(Existing.Put());
            if (FAILED(Status))
                return Status;

            if (!Existing)
            {
                rt::ComPtr<CuiNavigationPreview> Created = rt::Make<CuiNavigationPreview>();
                if (!Created)
                    return E_OUTOFMEMORY;
                Status = Created->Initialize(Manager.Get());
                if (FAILED(Status))
                    return Status;
                Existing = static_cast<wucp::ISystemNavigationManagerPreview *>(Created.Get());
                Status = Private->put_SystemNavigationManagerPreview(Existing.Get());
                if (FAILED(Status))
                    return Status;
            }

            *Preview = Existing.Detach();
            return S_OK;
        }
    };
}

HRESULT
CuiCreateNavigationFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<CuiNavigationFactory>(Factory);
}

HRESULT
CuiCreateNavigationPreviewFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<CuiNavigationPreviewFactory>(Factory);
}
