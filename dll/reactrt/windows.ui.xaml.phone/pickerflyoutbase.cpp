/*
 * PROJECT:     ReactOS Windows.UI.Xaml.Phone
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     PickerFlyoutBase, the composable base of the picker flyouts
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "phone.hpp"

namespace phone
{
    rt::ComPtr<wux::IDependencyProperty> PickerTitleProperty;

    namespace
    {
        std::mutex PropertyLock;

        class PickerFlyoutBase final
            : public Composable<PickerFlyoutBase, wuxcp::IPickerFlyoutBase, wuxcp::IPickerFlyoutBaseOverrides, wuxcp::IFlyoutBaseOverrides>
        {
        public:
            static const wchar_t *ClassName() { return L"Windows.UI.Xaml.Controls.Primitives.PickerFlyoutBase"; }

            HRESULT
            Initialize()
            {
                HRESULT Status = EnsurePickerFlyoutBaseProperties();
                if (FAILED(Status))
                    return Status;

                Status = ComposeBase<wuxcp::IFlyoutBaseFactory, wuxcp::IFlyoutBase>(L"Windows.UI.Xaml.Controls.Primitives.FlyoutBase");
                if (FAILED(Status))
                    return Status;

                auto Flyout = Base<wuxcp::IFlyoutBase>();
                return Flyout ? InitializePickerFlyoutBase(Flyout.Get()) : E_NOINTERFACE;
            }

            /* Confirming only closes the flyout unless a derived class does more */
            STDMETHODIMP
            OnConfirmed() override
            {
                auto Flyout = Self<wuxcp::IFlyoutBase>();
                return Flyout ? Flyout->Hide() : E_NOINTERFACE;
            }

            STDMETHODIMP
            ShouldShowConfirmationButtons(
                _Out_ boolean *Result) override
            {
                if (!Result)
                    return E_POINTER;
                *Result = FALSE;
                return E_NOTIMPL;
            }

            /* A derived class supplies the presenter */
            STDMETHODIMP
            CreatePresenter(
                _COM_Outptr_ wuxc::IControl **Result) override
            {
                if (!Result)
                    return E_POINTER;
                *Result = nullptr;
                return E_NOTIMPL;
            }
        };

        class PickerFlyoutBaseFactory final
            : public rt::ActivationFactory<PickerFlyoutBaseFactory, wuxcp::IPickerFlyoutBaseFactory, wuxcp::IPickerFlyoutBaseStatics>
        {
        public:
            static const wchar_t *ClassName() { return L"Windows.UI.Xaml.Controls.Primitives.PickerFlyoutBase"; }

            STDMETHODIMP
            CreateInstance(
                _In_opt_ IInspectable *BaseInterface,
                _Outptr_opt_result_maybenull_ IInspectable **InnerInterface,
                _COM_Outptr_ wuxcp::IPickerFlyoutBase **Value) override
            {
                return PickerFlyoutBase::Create(BaseInterface, InnerInterface, Value);
            }

            STDMETHODIMP
            get_TitleProperty(
                _COM_Outptr_ wux::IDependencyProperty **Value) override
            {
                if (!Value)
                    return E_POINTER;
                *Value = nullptr;
                const HRESULT Status = EnsurePickerFlyoutBaseProperties();
                return FAILED(Status) ? Status : PickerTitleProperty.CopyTo(Value);
            }

            STDMETHODIMP
            GetTitle(
                _In_opt_ wux::IDependencyObject *Element,
                _Out_ HSTRING *Result) override
            {
                if (!Result)
                    return E_POINTER;
                *Result = nullptr;
                if (!Element)
                {
                    RoOriginateError(E_INVALIDARG, rt::StringReference(L"pElement").Get());
                    return E_INVALIDARG;
                }

                HRESULT Status = EnsurePickerFlyoutBaseProperties();
                if (FAILED(Status))
                    return Status;

                rt::ComPtr<IInspectable> Boxed;
                Status = Element->GetValue(PickerTitleProperty.Get(), Boxed.Put());
                return FAILED(Status) ? Status : UnboxString(Boxed.Get(), Result);
            }

            STDMETHODIMP
            SetTitle(
                _In_opt_ wux::IDependencyObject *Element,
                _In_opt_ HSTRING Value) override
            {
                if (!Element)
                {
                    RoOriginateError(E_INVALIDARG, rt::StringReference(L"pElement").Get());
                    return E_INVALIDARG;
                }

                HRESULT Status = EnsurePickerFlyoutBaseProperties();
                if (FAILED(Status))
                    return Status;

                rt::ComPtr<IInspectable> Boxed;
                Status = BoxString(Value, Boxed.Put());
                return FAILED(Status) ? Status : Element->SetValue(PickerTitleProperty.Get(), Boxed.Get());
            }
        };
    }

    HRESULT
    EnsurePickerFlyoutBaseProperties()
    {
        std::scoped_lock Lock(PropertyLock);
        if (PickerTitleProperty)
            return S_OK;
        return RegisterProperty(L"Title",
                                L"Windows.Foundation.String",
                                L"Windows.UI.Xaml.Controls.Primitives.PickerFlyoutBase",
                                true,
                                nullptr,
                                nullptr,
                                PickerTitleProperty);
    }

    /*
     * Every picker flyout fills the window by default and may leave the root bounds. The phone-only
     * app bar handling of the Opening and Closed events never applies on desktop.
     */
    HRESULT
    InitializePickerFlyoutBase(
        _In_ wuxcp::IFlyoutBase *Flyout)
    {
        HRESULT Status = Flyout->put_Placement(wuxcp::FlyoutPlacementMode_Full);
        if (FAILED(Status))
            return Status;

        rt::ComPtr<wuxcp::IFlyoutBase6> Flyout6;
        Status = rt::ComPtr<wuxcp::IFlyoutBase>(Flyout).As(Flyout6);
        return FAILED(Status) ? Status : Flyout6->put_ShouldConstrainToRootBounds(FALSE);
    }

    HRESULT
    CreatePickerFlyoutBaseFactory(
        _COM_Outptr_ IActivationFactory **Factory)
    {
        return rt::CreateFactory<PickerFlyoutBaseFactory>(Factory);
    }
}
