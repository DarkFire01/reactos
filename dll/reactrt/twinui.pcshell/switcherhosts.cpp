/*
 * PROJECT:     ReactOS Immersive Shell
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Alt+Tab and Task View hosts: selection, activation and dismissal over a switcher view
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "multitaskingview.hpp"

namespace
{
    constexpr size_t NoSelection = static_cast<size_t>(-1);

    /* APPCRUSHER_CLOSE_OPTIONS the switchers close with; the low bit turns transitions off */
    constexpr UINT SwitcherCloseOptions = 3;

    class SwitchTarget final : public ish::Object<SwitchTarget, ISwitchTargetWindow>
    {
    public:
        explicit SwitchTarget(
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

    private:
        HWND m_Window;
    };

    /*
     * CMultitaskingViewHostBase: what both hosts share. The host keeps the items and the selection; the
     * view only draws them and reports input.
     */
    template <class Derived, class HostInterface, class... Extra>
    class HostBase : public ish::Object<Derived, HostInterface, Extra...>, public mtv::ISwitcherViewSink
    {
    public:
        HRESULT
        QueryExtra(
            REFIID Iid,
            void **Result) noexcept
        {
            if (IsEqualIID(Iid, __uuidof(IMultitaskingViewHost)))
            {
                *Result = static_cast<IMultitaskingViewHost *>(static_cast<HostInterface *>(this));
                return S_OK;
            }
            return E_NOINTERFACE;
        }

        HRESULT
        Initialize(
            _In_ UINT Type,
            _In_ mtv::SwitcherLayout Layout,
            _In_ IMultitaskingViewManager *Manager,
            _In_ IMultitaskingViewVisibilityServiceInternal *Visibility,
            _In_ HWND TaskWindow) noexcept
        {
            m_Type = Type;
            m_Manager = Manager;
            m_Visibility = Visibility;
            m_TaskWindow = TaskWindow;
            return mtv::CreateWin32SwitcherView(Layout, this, &m_View);
        }

        STDMETHODIMP
        GetViewType(
            UINT *Type) override
        {
            *Type = m_Type;
            return S_OK;
        }

        STDMETHODIMP
        IsViewVisible(
            BOOL *Visible) override
        {
            *Visible = m_Visible;
            return S_OK;
        }

        /* Hides the view, tells the manager later and the visibility service now */
        STDMETHODIMP
        DismissView() override
        {
            rt::ComPtr<IMultitaskingViewDismissCallback> Callback;
            HRESULT Status;

            m_Visible = false;
            m_Monitor.Reset();
            OnDismiss();

            Status = m_Manager->QueryInterface(__uuidof(IMultitaskingViewDismissCallback), Callback.PutVoid());
            if (FAILED(Status))
                return Status;

            rt::ComPtr<IMultitaskingViewHost> Self(static_cast<IMultitaskingViewHost *>(static_cast<HostInterface *>(this)));
            mtv::PostWork(m_TaskWindow, [Callback, Self] {
                Callback->ViewDismissed(Self.Get());
            });
            m_Visibility->ViewDismissed(m_Type);
            return S_OK;
        }

        VOID
        OnSelect(
            _In_ size_t Index) override
        {
            SelectIndex(Index);
        }

        VOID
        OnInvoke(
            _In_ size_t Index) override
        {
            if (!m_Visible || Index >= m_Items.size())
                return;
            SelectIndex(Index);
            InvokeItem(m_Items[Index]);
        }

        /* CMultitaskingViewControllerBase::CloseSwitchItem */
        VOID
        OnClose(
            _In_ size_t Index) override
        {
            if (!m_Visible || Index >= m_Items.size())
                return;
            mtv::windows::Close(m_Items[Index], (SwitcherCloseOptions & 1) != 0);
        }

        VOID
        OnNavigate(
            _In_ UINT Direction) override
        {
            if (!m_Visible)
                return;
            SelectIndex(m_View->NeighborOf(m_Selected, Direction));
        }

        VOID
        OnDismissRequested() override
        {
            if (m_Visible)
                static_cast<Derived *>(this)->DismissView();
        }

        VOID OnAltReleased() override {}

        VOID
        OnAltEscape() override
        {
            if (m_Visible)
                static_cast<Derived *>(this)->DismissView();
        }

        /* Drops entries whose windows went away or stopped showing in the switchers */
        VOID
        OnRefresh() override
        {
            if (!m_Visible)
                return;

            const HWND Selected = m_Selected < m_Items.size() ? m_Items[m_Selected] : nullptr;
            const size_t Before = m_Items.size();
            m_Items.erase(std::remove_if(m_Items.begin(), m_Items.end(), [](HWND Window) {
                              return !IsWindow(Window) || !mtv::windows::ShowsInSwitchers(Window);
                          }),
                          m_Items.end());
            if (m_Items.size() == Before)
                return;

            auto Found = std::find(m_Items.begin(), m_Items.end(), Selected);
            if (Found != m_Items.end())
                m_Selected = static_cast<size_t>(Found - m_Items.begin());
            else if (m_Items.empty())
                m_Selected = NoSelection;
            else
                m_Selected = std::min(m_Selected, m_Items.size() - 1);
            m_View->SetItems(m_Items, m_Selected);
        }

    protected:
        virtual ~HostBase() = default;

        /* v_DismissView */
        virtual VOID
        OnDismiss()
        {
            m_View->Hide();
            m_Items.clear();
            m_Selected = NoSelection;
        }

        /* _ViewShown */
        VOID
        ViewShown()
        {
            m_Visibility->ViewShown(m_Type);
        }

        VOID
        SelectIndex(
            _In_ size_t Index)
        {
            if (Index >= m_Items.size())
                return;
            m_Selected = Index;
            m_View->Select(Index);
        }

        /* The 5 to 8 navigations: next and previous wrap, first and last jump */
        VOID
        NavigateBy(
            _In_ UINT Direction)
        {
            const size_t Count = m_Items.size();

            if (!Count)
                return;
            switch (Direction)
            {
                case MtvNavigateNext:
                    SelectIndex(m_Selected < Count ? (m_Selected + 1) % Count : 0);
                    break;
                case MtvNavigatePrevious:
                    SelectIndex(m_Selected < Count && m_Selected ? m_Selected - 1 : Count - 1);
                    break;
                case MtvNavigateFirst:
                    SelectIndex(0);
                    break;
                case MtvNavigateLast:
                    SelectIndex(Count - 1);
                    break;
            }
        }

        /* CMultitaskingViewControllerBase::InvokeSwitchItem: the view goes away, then the window comes up */
        VOID
        InvokeItem(
            _In_ HWND Window)
        {
            static_cast<Derived *>(this)->DismissView();
            mtv::PostWork(m_TaskWindow, [Window] {
                mtv::windows::SwitchTo(Window);
            });
        }

        /* Fills the item list and picks the entry the foreground window belongs to */
        HRESULT
        CollectItems(
            _Out_ size_t *Foreground)
        {
            HRESULT Status = mtv::windows::CollectSwitchWindows(&m_Items);

            *Foreground = NoSelection;
            if (FAILED(Status))
                return Status;
            const HWND Entry = mtv::windows::FindEntryFor(m_Items, GetForegroundWindow());
            if (Entry)
                *Foreground = static_cast<size_t>(std::find(m_Items.begin(), m_Items.end(), Entry) - m_Items.begin());
            return S_OK;
        }

        UINT m_Type = 0;
        rt::ComPtr<IMultitaskingViewManager> m_Manager;
        rt::ComPtr<IMultitaskingViewVisibilityServiceInternal> m_Visibility;
        rt::ComPtr<IImmersiveMonitor> m_Monitor;
        HWND m_TaskWindow = nullptr;
        std::unique_ptr<mtv::ISwitcherView> m_View;
        std::vector<HWND> m_Items;
        size_t m_Selected = NoSelection;
        bool m_Visible = false;
    };

    /* CAltTabViewHost */
    class AltTabHost final : public HostBase<AltTabHost, IAltTabViewHost, IAltTabViewHostInternal>
    {
    public:
        STDMETHODIMP
        Show(
            IImmersiveMonitor *Monitor,
            UINT Flags,
            IUnknown *ForegroundView) override
        {
            RECT WorkArea;
            size_t Foreground;
            HRESULT Status;

            if (!Monitor)
                return E_INVALIDARG;
            m_Monitor = Monitor;
            Status = Monitor->GetWorkArea(&WorkArea);
            if (FAILED(Status))
            {
                DismissView();
                return Status;
            }
            Status = CollectItems(&Foreground);
            if (FAILED(Status))
            {
                DismissView();
                return Status;
            }

            /* The foreground view, when it has an entry, is where navigation starts from */
            size_t Start = NoSelection;
            rt::ComPtr<ISwitchTargetWindow> Target;
            HWND ForegroundWindow = nullptr;
            if (ForegroundView &&
                SUCCEEDED(ForegroundView->QueryInterface(__uuidof(ISwitchTargetWindow), Target.PutVoid())) &&
                SUCCEEDED(Target->GetWindow(&ForegroundWindow)))
            {
                const HWND Entry = mtv::windows::FindEntryFor(m_Items, ForegroundWindow);
                if (Entry)
                    Start = static_cast<size_t>(std::find(m_Items.begin(), m_Items.end(), Entry) - m_Items.begin());
            }
            UNREFERENCED_PARAMETER(Foreground);

            const bool Reverse = (Flags & AltTabFlagReverse) != 0;
            m_Selected = NoSelection;
            if (Start != NoSelection)
            {
                m_Selected = Start;
                NavigateBy(Reverse ? MtvNavigatePrevious : MtvNavigateNext);
            }
            else
            {
                NavigateBy(Reverse ? MtvNavigateLast : MtvNavigateFirst);
            }

            Status = m_View->Show(WorkArea, m_Items, m_Selected);
            if (FAILED(Status))
            {
                DismissView();
                return Status;
            }
            m_Visible = true;
            Status = m_View->TakeFocus();
            if (FAILED(Status))
            {
                DismissView();
                return Status;
            }
            m_Sticky = (Flags & AltTabFlagSticky) != 0;

            /* No gesture tracking here, so a gesture show commits at once */
            if (!(Flags & AltTabFlagGesture) && (m_Sticky || GetAsyncKeyState(VK_MENU) < 0))
            {
                ViewShown();
                return S_OK;
            }
            SwitchToSelectedItemAndDismiss();
            return S_OK;
        }

        STDMETHODIMP
        Navigate(
            UINT Direction) override
        {
            if (!m_View)
                return IshNotFound;
            NavigateBy(Direction);
            return S_OK;
        }

        STDMETHODIMP
        SwitchToSelectedItemAndDismiss() override
        {
            if (!m_View)
                return IshNotFound;
            if (m_Selected < m_Items.size())
                InvokeItem(m_Items[m_Selected]);
            else if (m_Visible)
                DismissView();
            return S_OK;
        }

        STDMETHODIMP
        MoveVirtualCursor(
            POINT *Point) override
        {
            UNREFERENCED_PARAMETER(Point);
            return S_OK;
        }

        bool STDMETHODCALLTYPE
        IsSticky() override
        {
            return m_Sticky;
        }

        void STDMETHODCALLTYPE
        AltEscPressed() override
        {
            DismissView();
        }

        /* CAltTabViewController::OnKeyUp: letting go of Alt commits unless the view is sticky */
        VOID
        OnAltReleased() override
        {
            if (m_Visible && !IsSticky())
                SwitchToSelectedItemAndDismiss();
        }

        VOID
        OnAltEscape() override
        {
            if (m_Visible)
                AltEscPressed();
        }

    private:
        bool m_Sticky = false;
    };

    /* TaskViewHost */
    class AllUpHost final : public HostBase<AllUpHost, IAllUpViewHost>
    {
    public:
        STDMETHODIMP
        DismissView() override
        {
            m_State = StateHidden;
            return HostBase::DismissView();
        }

        STDMETHODIMP
        Show(
            IImmersiveMonitorManager *Monitors,
            IImmersiveMonitor *Monitor,
            UINT Flags) override
        {
            RECT WorkArea;
            size_t Foreground;
            HRESULT Status;

            if (!Monitor)
                return E_INVALIDARG;
            m_Flags = Flags;
            m_Monitors = Monitors;
            m_Monitor = Monitor;
            m_LastMonitor = Monitor;

            Status = Monitor->GetWorkArea(&WorkArea);
            if (SUCCEEDED(Status))
                Status = CollectItems(&Foreground);
            if (SUCCEEDED(Status))
            {
                m_Selected = NoSelection;
                SelectIndex(Foreground != NoSelection ? Foreground : 0);
                Status = m_View->Show(WorkArea, m_Items, m_Selected);
            }
            if (FAILED(Status))
            {
                m_Monitors.Reset();
                DismissView();
                return Status;
            }

            ViewShown();
            m_Visible = true;
            m_State = StateShown;
            m_View->TakeFocus();
            return S_OK;
        }

        /* A shown view goes away; one caught mid dismissal comes straight back */
        STDMETHODIMP
        ToggleAllUpView() override
        {
            if (m_State == StateDismissing)
            {
                HRESULT Status = DismissView();
                if (FAILED(Status))
                    return Status;
                rt::ComPtr<IImmersiveMonitorManager> Monitors = m_Monitors;
                rt::ComPtr<IImmersiveMonitor> Monitor = m_LastMonitor;
                return Show(Monitors.Get(), Monitor.Get(), m_Flags);
            }
            return DismissViewAnimated();
        }

    private:
        enum : UINT
        {
            StateHidden,
            StateShown,
            StateDismissing,
        };

        /* No animation in the Win32 view, so the dismissal finishes at once */
        HRESULT
        DismissViewAnimated()
        {
            if (m_State == StateShown)
                m_State = StateDismissing;
            return DismissView();
        }

        UINT m_State = StateHidden;
        UINT m_Flags = 0;
        rt::ComPtr<IImmersiveMonitorManager> m_Monitors;
        rt::ComPtr<IImmersiveMonitor> m_LastMonitor;
    };

    template <class Host>
    HRESULT
    MakeHost(
        _In_ UINT Type,
        _In_ mtv::SwitcherLayout Layout,
        _In_ IMultitaskingViewManager *Manager,
        _In_ IMultitaskingViewVisibilityServiceInternal *Visibility,
        _In_ HWND TaskWindow,
        _Outptr_ IMultitaskingViewHost **Result) noexcept
    {
        Host *Created = new (std::nothrow) Host();

        *Result = nullptr;
        if (!Created)
            return E_OUTOFMEMORY;
        HRESULT Status = Created->Initialize(Type, Layout, Manager, Visibility, TaskWindow);
        if (SUCCEEDED(Status))
            Status = Created->QueryInterface(__uuidof(IMultitaskingViewHost), reinterpret_cast<void **>(Result));
        Created->Release();
        return Status;
    }
}

HRESULT
mtv::CreateAltTabHost(
    _In_ IMultitaskingViewManager *Manager,
    _In_ IMultitaskingViewVisibilityServiceInternal *Visibility,
    _In_ HWND TaskWindow,
    _Outptr_ IMultitaskingViewHost **Host) noexcept
{
    return MakeHost<AltTabHost>(MtvTypeAltTab, SwitcherLayout::Strip, Manager, Visibility, TaskWindow, Host);
}

HRESULT
mtv::CreateAllUpHost(
    _In_ IMultitaskingViewManager *Manager,
    _In_ IMultitaskingViewVisibilityServiceInternal *Visibility,
    _In_ HWND TaskWindow,
    _Outptr_ IMultitaskingViewHost **Host) noexcept
{
    return MakeHost<AllUpHost>(MtvTypeAllUp, SwitcherLayout::Grid, Manager, Visibility, TaskWindow, Host);
}

HRESULT
mtv::CreateSwitchTarget(
    _In_ HWND Window,
    _Outptr_ ISwitchTargetWindow **Target) noexcept
{
    return ish::MakeAs(new (std::nothrow) SwitchTarget(Window), Target);
}
