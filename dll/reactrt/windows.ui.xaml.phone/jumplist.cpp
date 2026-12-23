/*
 * PROJECT:     ReactOS Windows.UI.Xaml.Phone
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Jump list item brush converters
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "phone.hpp"
#include "navabi.hpp"

namespace phone
{
    namespace
    {
        /* Names and default brush keys of one converter class */
        struct ConverterTraits
        {
            PCWSTR ClassName;
            PCWSTR EnabledKey;
            PCWSTR DisabledKey;
        };

        constexpr ConverterTraits BackgroundTraits = {
            L"Windows.UI.Xaml.Controls.Primitives.JumpListItemBackgroundConverter",
            L"JumpListDefaultEnabledBackground",
            L"JumpListDefaultDisabledBackground",
        };

        constexpr ConverterTraits ForegroundTraits = {
            L"Windows.UI.Xaml.Controls.Primitives.JumpListItemForegroundConverter",
            L"JumpListDefaultEnabledForeground",
            L"JumpListDefaultDisabledForeground",
        };

        /* Enabled and Disabled properties of one converter class */
        struct ConverterProperties
        {
            std::mutex Lock;
            rt::ComPtr<wux::IDependencyProperty> Enabled;
            rt::ComPtr<wux::IDependencyProperty> Disabled;
        };

        ConverterProperties BackgroundProperties;
        ConverterProperties ForegroundProperties;

        HRESULT
        EnsureConverterProperties(
            _In_ const ConverterTraits &Traits,
            _Inout_ ConverterProperties &Properties)
        {
            std::scoped_lock Lock(Properties.Lock);

            if (!Properties.Enabled)
            {
                rt::ComPtr<IInspectable> Default;
                HRESULT Status = LookupApplicationResource(Traits.EnabledKey, Default.Put());
                if (FAILED(Status))
                    return Status;
                Status = RegisterProperty(L"Enabled", L"Windows.UI.Xaml.Media.Brush", Traits.ClassName, false, Default.Get(), nullptr, Properties.Enabled);
                if (FAILED(Status))
                    return Status;
            }

            if (!Properties.Disabled)
            {
                rt::ComPtr<IInspectable> Default;
                HRESULT Status = LookupApplicationResource(Traits.DisabledKey, Default.Put());
                if (FAILED(Status))
                    return Status;
                Status = RegisterProperty(L"Disabled", L"Windows.UI.Xaml.Media.Brush", Traits.ClassName, false, Default.Get(), nullptr, Properties.Disabled);
                if (FAILED(Status))
                    return Status;
            }
            return S_OK;
        }

        /* A collection group with at least one item picks the enabled brush */
        HRESULT
        GroupHasItems(
            _In_ IInspectable *Value,
            _Out_ bool *HasItems)
        {
            *HasItems = false;

            rt::ComPtr<navabi::ICollectionViewGroup> Group;
            if (FAILED(Value->QueryInterface(__uuidof(navabi::ICollectionViewGroup), Group.PutVoid())))
                return S_OK;

            rt::ComPtr<IInspectable> Items;
            HRESULT Status = Group->get_GroupItems(Items.Put());
            if (FAILED(Status))
                return Status;

            rt::ComPtr<wfc::IVector<IInspectable *>> List;
            Status = Items.As(List);
            if (FAILED(Status))
                return Status;

            UINT32 Count = 0;
            Status = List->get_Size(&Count);
            if (FAILED(Status))
                return Status;

            *HasItems = Count > 0;
            return S_OK;
        }

        template <class Derived, class ConverterInterface>
        class JumpListItemConverter
            : public Composable<Derived, ConverterInterface, navabi::IValueConverter>
        {
        public:
            HRESULT
            Initialize()
            {
                HRESULT Status = Derived::EnsureProperties();
                if (FAILED(Status))
                    return Status;
                return this->template ComposeBase<wux::IDependencyObjectFactory, wux::IDependencyObject>(L"Windows.UI.Xaml.DependencyObject");
            }

            STDMETHODIMP
            get_Enabled(
                _Outptr_result_maybenull_ wuxm::IBrush **Value) override
            {
                return GetBrush(Derived::Properties().Enabled.Get(), Value);
            }

            STDMETHODIMP
            put_Enabled(
                _In_opt_ wuxm::IBrush *Value) override
            {
                return PutBrush(Derived::Properties().Enabled.Get(), Value);
            }

            STDMETHODIMP
            get_Disabled(
                _Outptr_result_maybenull_ wuxm::IBrush **Value) override
            {
                return GetBrush(Derived::Properties().Disabled.Get(), Value);
            }

            STDMETHODIMP
            put_Disabled(
                _In_opt_ wuxm::IBrush *Value) override
            {
                return PutBrush(Derived::Properties().Disabled.Get(), Value);
            }

            STDMETHODIMP
            Convert(
                _In_opt_ IInspectable *Value,
                _In_ wuxint::TypeName TargetType,
                _In_opt_ IInspectable *Parameter,
                _In_opt_ HSTRING Language,
                _Outptr_result_maybenull_ IInspectable **Result) override
            {
                UNREFERENCED_PARAMETER(TargetType);
                UNREFERENCED_PARAMETER(Parameter);
                UNREFERENCED_PARAMETER(Language);

                if (!Result)
                    return E_POINTER;
                *Result = nullptr;
                if (!Value)
                {
                    RoOriginateError(E_INVALIDARG, rt::StringReference(L"value").Get());
                    return E_INVALIDARG;
                }

                bool HasItems = false;
                HRESULT Status = GroupHasItems(Value, &HasItems);
                if (FAILED(Status))
                    return Status;

                wuxm::IBrush *Brush = nullptr;
                Status = HasItems ? get_Enabled(&Brush) : get_Disabled(&Brush);
                if (FAILED(Status))
                    return Status;

                *Result = reinterpret_cast<IInspectable *>(Brush);
                return S_OK;
            }

            STDMETHODIMP
            ConvertBack(
                _In_opt_ IInspectable *Value,
                _In_ wuxint::TypeName TargetType,
                _In_opt_ IInspectable *Parameter,
                _In_opt_ HSTRING Language,
                _Outptr_result_maybenull_ IInspectable **Result) override
            {
                UNREFERENCED_PARAMETER(TargetType);
                UNREFERENCED_PARAMETER(Parameter);
                UNREFERENCED_PARAMETER(Language);

                if (!Result)
                    return E_POINTER;
                *Result = nullptr;
                if (!Value)
                {
                    RoOriginateError(E_INVALIDARG, rt::StringReference(L"value").Get());
                    return E_INVALIDARG;
                }
                return E_NOTIMPL;
            }

        private:
            HRESULT
            GetBrush(
                _In_ wux::IDependencyProperty *Property,
                _Outptr_result_maybenull_ wuxm::IBrush **Value)
            {
                if (!Value)
                    return E_POINTER;
                *Value = nullptr;

                rt::ComPtr<IInspectable> Stored;
                HRESULT Status = GetPropertyValue(this->Outer(), Property, Stored.Put());
                if (FAILED(Status) || !Stored)
                    return Status;
                return Stored->QueryInterface(navabi::IID_Brush, reinterpret_cast<void **>(Value));
            }

            HRESULT
            PutBrush(
                _In_ wux::IDependencyProperty *Property,
                _In_opt_ wuxm::IBrush *Value)
            {
                return SetPropertyValue(this->Outer(), Property, reinterpret_cast<IInspectable *>(Value));
            }
        };

        class JumpListItemBackgroundConverter final
            : public JumpListItemConverter<JumpListItemBackgroundConverter, navabi::IJumpListItemBackgroundConverter>
        {
        public:
            static const wchar_t *ClassName() { return BackgroundTraits.ClassName; }
            static ConverterProperties &Properties() { return BackgroundProperties; }
            static HRESULT EnsureProperties() { return EnsureConverterProperties(BackgroundTraits, BackgroundProperties); }
        };

        class JumpListItemForegroundConverter final
            : public JumpListItemConverter<JumpListItemForegroundConverter, navabi::IJumpListItemForegroundConverter>
        {
        public:
            static const wchar_t *ClassName() { return ForegroundTraits.ClassName; }
            static ConverterProperties &Properties() { return ForegroundProperties; }
            static HRESULT EnsureProperties() { return EnsureConverterProperties(ForegroundTraits, ForegroundProperties); }
        };

        template <class Derived, class Converter, class ConverterInterface, class StaticsInterface>
        class JumpListItemConverterFactory
            : public rt::ActivationFactory<Derived, StaticsInterface>
        {
        public:
            STDMETHODIMP
            ActivateInstance(
                _COM_Outptr_ IInspectable **Instance) override
            {
                if (!Instance)
                    return E_POINTER;
                *Instance = nullptr;

                rt::ComPtr<ConverterInterface> Created;
                const HRESULT Status = Converter::Create(nullptr, nullptr, Created.Put());
                if (FAILED(Status))
                    return Status;
                *Instance = Created.Detach();
                return S_OK;
            }

            /* The properties exist once the first converter was made */
            STDMETHODIMP
            get_EnabledProperty(
                _Outptr_result_maybenull_ wux::IDependencyProperty **Value) override
            {
                if (!Value)
                    return E_POINTER;
                *Value = nullptr;
                return Converter::Properties().Enabled.CopyTo(Value);
            }

            STDMETHODIMP
            get_DisabledProperty(
                _Outptr_result_maybenull_ wux::IDependencyProperty **Value) override
            {
                if (!Value)
                    return E_POINTER;
                *Value = nullptr;
                return Converter::Properties().Disabled.CopyTo(Value);
            }
        };

        class JumpListItemBackgroundConverterFactory final
            : public JumpListItemConverterFactory<JumpListItemBackgroundConverterFactory,
                                                  JumpListItemBackgroundConverter,
                                                  navabi::IJumpListItemBackgroundConverter,
                                                  navabi::IJumpListItemBackgroundConverterStatics>
        {
        public:
            static const wchar_t *ClassName() { return BackgroundTraits.ClassName; }
        };

        class JumpListItemForegroundConverterFactory final
            : public JumpListItemConverterFactory<JumpListItemForegroundConverterFactory,
                                                  JumpListItemForegroundConverter,
                                                  navabi::IJumpListItemForegroundConverter,
                                                  navabi::IJumpListItemForegroundConverterStatics>
        {
        public:
            static const wchar_t *ClassName() { return ForegroundTraits.ClassName; }
        };
    }

    HRESULT
    CreateJumpListItemBackgroundConverterFactory(
        _COM_Outptr_ IActivationFactory **Factory)
    {
        return rt::CreateFactory<JumpListItemBackgroundConverterFactory>(Factory);
    }

    HRESULT
    CreateJumpListItemForegroundConverterFactory(
        _COM_Outptr_ IActivationFactory **Factory)
    {
        return rt::CreateFactory<JumpListItemForegroundConverterFactory>(Factory);
    }
}
