/*
 * PROJECT:     ReactOS Windows.UI.Xaml.Phone
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     PickerFlyout, its presenter and confirmation arguments
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "phone.hpp"

namespace phone
{
    namespace
    {
        constexpr PCWSTR FlyoutClassName = L"Windows.UI.Xaml.Controls.PickerFlyout";
        constexpr PCWSTR PresenterClassName = L"Windows.UI.Xaml.Controls.PickerFlyoutPresenter";
        constexpr PCWSTR ConfirmedClassName = L"Windows.UI.Xaml.Controls.PickerConfirmedEventArgs";

        using ShowOperation = wf::IAsyncOperation<bool>;
        using ConfirmedHandler = wf::ITypedEventHandler<wuxc::PickerFlyout *, wuxc::PickerConfirmedEventArgs *>;

        std::mutex PropertyLock;
        rt::ComPtr<wux::IDependencyProperty> ContentProperty;
        rt::ComPtr<wux::IDependencyProperty> ConfirmationButtonsVisibleProperty;

        HRESULT
        EnsureFlyoutProperties()
        {
            std::scoped_lock Lock(PropertyLock);
            HRESULT Status = S_OK;
            if (!ContentProperty)
                Status = RegisterProperty(L"Content", L"Windows.UI.Xaml.UIElement", FlyoutClassName, false, nullptr, nullptr, ContentProperty);
            if (SUCCEEDED(Status) && !ConfirmationButtonsVisibleProperty)
                Status = RegisterProperty(L"ConfirmationButtonsVisible", L"Windows.Foundation.Boolean", FlyoutClassName, false, nullptr, nullptr, ConfirmationButtonsVisibleProperty);
            return Status;
        }

        boolean
        NotConfirmed()
        {
            return FALSE;
        }

        /* Carries no data; a DependencyObject so XAML can track it */
        class PickerConfirmedEventArgs final : public Composable<PickerConfirmedEventArgs, wuxc::IPickerConfirmedEventArgs>
        {
        public:
            static const wchar_t *ClassName() { return ConfirmedClassName; }

            HRESULT
            Initialize()
            {
                return ComposeBase<wux::IDependencyObjectFactory, wux::IDependencyObject>(L"Windows.UI.Xaml.DependencyObject");
            }
        };

        /* Content control that shows the flyout title over the content the flyout hands it */
        class PickerFlyoutPresenter final
            : public Composable<PickerFlyoutPresenter,
                                wuxc::IPickerFlyoutPresenter,
                                FrameworkElementOverrides<PickerFlyoutPresenter>>
        {
        public:
            static const wchar_t *ClassName() { return PresenterClassName; }

            HRESULT
            Initialize()
            {
                const HRESULT Status = ComposeBase<wuxc::IContentControlFactory, wuxc::IContentControl>(L"Windows.UI.Xaml.Controls.ContentControl");
                if (FAILED(Status))
                    return Status;

                auto Protected = Base<wuxc::IControlProtected>();
                return Protected ? SetDefaultStyleKey(Protected.Get(), PresenterClassName) : E_NOINTERFACE;
            }

            STDMETHODIMP
            OnApplyTemplate() override
            {
                m_Background.Reset();
                m_TitlePresenter.Reset();

                HRESULT Status = FrameworkElementOverrides<PickerFlyoutPresenter>::OnApplyTemplate();
                if (FAILED(Status))
                    return Status;

                auto Protected = Base<wuxc::IControlProtected>();
                if (!Protected)
                    return E_NOINTERFACE;

                Status = GetTemplatePart(Protected.Get(), L"Background", m_Background);
                if (FAILED(Status))
                    return Status;

                rt::ComPtr<wuxc::ITextBlock> Title;
                Status = GetTemplatePart(Protected.Get(), L"TitlePresenter", Title);
                if (FAILED(Status) || !Title)
                    return Status;

                Status = ShowTitle(Title.Get());
                if (SUCCEEDED(Status))
                    m_TitlePresenter = Title;
                return Status;
            }

            HRESULT
            SetTitle(
                _In_opt_ HSTRING Title)
            {
                const HRESULT Status = m_Title.Duplicate(Title);
                if (FAILED(Status) || !m_TitlePresenter)
                    return Status;
                return ShowTitle(m_TitlePresenter.Get());
            }

            /* Keeps the background padded out of any area the flyout reports as covered */
            HRESULT
            SetOwnerFlyout(
                _In_ IInspectable *Flyout)
            {
                rt::ComPtr<IInspectable> Self(Identity());
                return WatchOccludedContentArea(Flyout, [Self, this]() -> rt::ComPtr<wuxc::IBorder> {
                    return m_Background;
                });
            }

        private:
            HRESULT
            ShowTitle(
                _In_ wuxc::ITextBlock *Title)
            {
                rt::ComPtr<wux::IUIElement> Element;
                HRESULT Status = Title->QueryInterface(__uuidof(wux::IUIElement), Element.PutVoid());
                if (SUCCEEDED(Status))
                    Status = Element->put_Visibility(m_Title.Empty() ? wux::Visibility_Collapsed : wux::Visibility_Visible);
                if (SUCCEEDED(Status))
                    Status = Title->put_Text(m_Title.Get());
                return Status;
            }

            rt::ComPtr<wuxc::IBorder> m_Background;
            rt::ComPtr<wuxc::ITextBlock> m_TitlePresenter;
            rt::String m_Title;
        };

        /* Flyout around arbitrary content with optional accept and dismiss buttons */
        class PickerFlyout final
            : public Composable<PickerFlyout,
                                wuxc::IPickerFlyout,
                                wuxcp::IPickerFlyoutBaseOverrides,
                                wuxcp::IFlyoutBaseOverrides>
        {
        public:
            static const wchar_t *ClassName() { return FlyoutClassName; }

            PickerFlyout() noexcept : m_Confirmed(rt::EventWrap::Direct)
            {
            }

            ~PickerFlyout()
            {
                m_Operation.Detach();
            }

            HRESULT
            Initialize()
            {
                HRESULT Status = EnsureFlyoutProperties();
                if (SUCCEEDED(Status))
                    Status = EnsurePickerFlyoutBaseProperties();
                if (SUCCEEDED(Status))
                    Status = ComposeBase<wuxcp::IPickerFlyoutBaseFactory, wuxcp::IPickerFlyoutBase>(L"Windows.UI.Xaml.Controls.Primitives.PickerFlyoutBase");
                if (FAILED(Status))
                    return Status;

                auto Flyout = Base<wuxcp::IFlyoutBase>();
                if (!Flyout)
                    return E_NOINTERFACE;

                auto Opening = MakeCallback<wf::IEventHandler<IInspectable *>>([this](IInspectable *, IInspectable *) -> HRESULT {
                    return OnOpening();
                });
                if (!Opening)
                    return E_OUTOFMEMORY;

                EventRegistrationToken Token;
                Status = Flyout->add_Opening(Opening.Get(), &Token);
                if (SUCCEEDED(Status))
                    Status = m_Operation.Initialize(Flyout.Get(), NotConfirmed);
                if (FAILED(Status))
                    return Status;

                /* Unlike the other pickers this flyout stays inside the root bounds */
                rt::ComPtr<wuxcp::IFlyoutBase6> Flyout6;
                Status = Flyout.As(Flyout6);
                return FAILED(Status) ? Status : Flyout6->put_ShouldConstrainToRootBounds(TRUE);
            }

            STDMETHODIMP
            get_Content(
                _COM_Outptr_result_maybenull_ wux::IUIElement **Value) override
            {
                if (!Value)
                    return E_POINTER;
                *Value = nullptr;

                rt::ComPtr<IInspectable> Boxed;
                const HRESULT Status = GetPropertyValue(Outer(), ContentProperty.Get(), Boxed.Put());
                if (FAILED(Status) || !Boxed)
                    return Status;
                return Boxed->QueryInterface(__uuidof(wux::IUIElement), reinterpret_cast<void **>(Value));
            }

            STDMETHODIMP
            put_Content(
                _In_opt_ wux::IUIElement *Value) override
            {
                return SetPropertyValue(Outer(), ContentProperty.Get(), Value);
            }

            STDMETHODIMP
            get_ConfirmationButtonsVisible(
                _Out_ boolean *Value) override
            {
                if (!Value)
                    return E_POINTER;
                *Value = FALSE;

                rt::ComPtr<IInspectable> Boxed;
                const HRESULT Status = GetPropertyValue(Outer(), ConfirmationButtonsVisibleProperty.Get(), Boxed.Put());
                return FAILED(Status) ? Status : UnboxBoolean(Boxed.Get(), Value);
            }

            STDMETHODIMP
            put_ConfirmationButtonsVisible(
                _In_ boolean Value) override
            {
                rt::ComPtr<IInspectable> Boxed;
                const HRESULT Status = BoxBoolean(Value != FALSE, Boxed.Put());
                return FAILED(Status) ? Status : SetPropertyValue(Outer(), ConfirmationButtonsVisibleProperty.Get(), Boxed.Get());
            }

            STDMETHODIMP
            add_Confirmed(
                _In_ ConfirmedHandler *Handler,
                _Out_ EventRegistrationToken *Token) override
            {
                return m_Confirmed.Add(Handler, Token);
            }

            STDMETHODIMP
            remove_Confirmed(
                _In_ EventRegistrationToken Token) override
            {
                return m_Confirmed.Remove(Token);
            }

            STDMETHODIMP
            ShowAtAsync(
                _In_opt_ wux::IFrameworkElement *Target,
                _COM_Outptr_ ShowOperation **Operation) override
            {
                if (!Target)
                {
                    RoOriginateError(E_INVALIDARG, rt::StringReference(L"target").Get());
                    return E_INVALIDARG;
                }
                if (!Operation)
                    return E_POINTER;
                return m_Operation.Start(Target, Operation);
            }

            /* Completes ShowAtAsync with true, tells listeners and closes through the base */
            STDMETHODIMP
            OnConfirmed() override
            {
                m_Operation.Complete(TRUE);

                rt::ComPtr<wuxc::IPickerConfirmedEventArgs> Args;
                HRESULT Status = PickerConfirmedEventArgs::Create(nullptr, nullptr, Args.Put());
                if (FAILED(Status))
                    return Status;
                m_Confirmed.Invoke(static_cast<wuxc::IPickerFlyout *>(this), Args.Get());

                auto Overrides = Base<wuxcp::IPickerFlyoutBaseOverrides>();
                return Overrides ? Overrides->OnConfirmed() : E_NOINTERFACE;
            }

            STDMETHODIMP
            ShouldShowConfirmationButtons(
                _Out_ boolean *Result) override
            {
                return get_ConfirmationButtonsVisible(Result);
            }

            /* One presenter for the life of the flyout */
            STDMETHODIMP
            CreatePresenter(
                _COM_Outptr_ wuxc::IControl **Result) override
            {
                if (!Result)
                    return E_POINTER;
                *Result = nullptr;

                if (!m_PresenterReference)
                {
                    rt::ComPtr<wuxc::IPickerFlyoutPresenter> Created;
                    HRESULT Status = PickerFlyoutPresenter::Create(nullptr, nullptr, Created.Put());
                    if (SUCCEEDED(Status))
                        Status = static_cast<PickerFlyoutPresenter *>(Created.Get())->SetOwnerFlyout(Outer());
                    if (FAILED(Status))
                        return Status;

                    m_PresenterReference = Created;
                    m_Presenter = static_cast<PickerFlyoutPresenter *>(Created.Get());
                }
                return m_PresenterReference->QueryInterface(__uuidof(wuxc::IControl), reinterpret_cast<void **>(Result));
            }

        private:
            /* Hands the title and the content to the presenter */
            HRESULT
            OnOpening()
            {
                rt::String Title;
                rt::ComPtr<IInspectable> BoxedTitle;
                HRESULT Status = GetPropertyValue(Outer(), PickerTitleProperty.Get(), BoxedTitle.Put());
                if (SUCCEEDED(Status))
                    Status = UnboxString(BoxedTitle.Get(), Title.Put());
                if (FAILED(Status))
                    return Status;

                rt::ComPtr<wux::IUIElement> Content;
                Status = get_Content(Content.Put());
                if (FAILED(Status))
                    return Status;

                rt::ComPtr<wuxc::IContentControl> Host;
                if (m_PresenterReference)
                {
                    Status = m_PresenterReference.As(Host);
                    if (FAILED(Status))
                        return Status;
                }
                if (!m_Presenter)
                    return E_POINTER;

                Status = m_Presenter->SetTitle(Title.Get());
                return FAILED(Status) ? Status : Host->put_Content(Content.Get());
            }

            FlyoutOperation<ShowOperation> m_Operation;
            rt::EventSource<ConfirmedHandler> m_Confirmed;
            rt::ComPtr<wuxc::IPickerFlyoutPresenter> m_PresenterReference;
            PickerFlyoutPresenter *m_Presenter = nullptr;
        };

        class PickerFlyoutFactory final
            : public rt::ActivationFactory<PickerFlyoutFactory, wuxc::IPickerFlyoutStatics>
        {
        public:
            static const wchar_t *ClassName() { return FlyoutClassName; }

            STDMETHODIMP
            ActivateInstance(
                _COM_Outptr_ IInspectable **Instance) override
            {
                if (!Instance)
                    return E_POINTER;
                *Instance = nullptr;

                rt::ComPtr<wuxc::IPickerFlyout> Flyout;
                const HRESULT Status = PickerFlyout::Create(nullptr, nullptr, Flyout.Put());
                return FAILED(Status) ? Status : Flyout->QueryInterface(__uuidof(IInspectable), reinterpret_cast<void **>(Instance));
            }

            STDMETHODIMP
            get_ContentProperty(
                _COM_Outptr_ wux::IDependencyProperty **Value) override
            {
                if (!Value)
                    return E_POINTER;
                *Value = nullptr;
                const HRESULT Status = EnsureFlyoutProperties();
                return FAILED(Status) ? Status : ContentProperty.CopyTo(Value);
            }

            STDMETHODIMP
            get_ConfirmationButtonsVisibleProperty(
                _COM_Outptr_ wux::IDependencyProperty **Value) override
            {
                if (!Value)
                    return E_POINTER;
                *Value = nullptr;
                const HRESULT Status = EnsureFlyoutProperties();
                return FAILED(Status) ? Status : ConfirmationButtonsVisibleProperty.CopyTo(Value);
            }
        };

        class PickerFlyoutPresenterFactory final : public rt::ActivationFactory<PickerFlyoutPresenterFactory>
        {
        public:
            static const wchar_t *ClassName() { return PresenterClassName; }

            STDMETHODIMP
            ActivateInstance(
                _COM_Outptr_ IInspectable **Instance) override
            {
                if (!Instance)
                    return E_POINTER;
                *Instance = nullptr;

                rt::ComPtr<wuxc::IPickerFlyoutPresenter> Presenter;
                const HRESULT Status = PickerFlyoutPresenter::Create(nullptr, nullptr, Presenter.Put());
                return FAILED(Status) ? Status : Presenter->QueryInterface(__uuidof(IInspectable), reinterpret_cast<void **>(Instance));
            }
        };

        class PickerConfirmedEventArgsFactory final : public rt::ActivationFactory<PickerConfirmedEventArgsFactory>
        {
        public:
            static const wchar_t *ClassName() { return ConfirmedClassName; }

            STDMETHODIMP
            ActivateInstance(
                _COM_Outptr_ IInspectable **Instance) override
            {
                if (!Instance)
                    return E_POINTER;
                *Instance = nullptr;

                rt::ComPtr<wuxc::IPickerConfirmedEventArgs> Args;
                const HRESULT Status = PickerConfirmedEventArgs::Create(nullptr, nullptr, Args.Put());
                return FAILED(Status) ? Status : Args->QueryInterface(__uuidof(IInspectable), reinterpret_cast<void **>(Instance));
            }
        };
    }

    HRESULT
    CreatePickerFlyoutFactory(
        _COM_Outptr_ IActivationFactory **Factory)
    {
        return rt::CreateFactory<PickerFlyoutFactory>(Factory);
    }

    HRESULT
    CreatePickerFlyoutPresenterFactory(
        _COM_Outptr_ IActivationFactory **Factory)
    {
        return rt::CreateFactory<PickerFlyoutPresenterFactory>(Factory);
    }

    HRESULT
    CreatePickerConfirmedEventArgsFactory(
        _COM_Outptr_ IActivationFactory **Factory)
    {
        return rt::CreateFactory<PickerConfirmedEventArgsFactory>(Factory);
    }
}
