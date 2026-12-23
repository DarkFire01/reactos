/*
 * PROJECT:     ReactOS Windows.Gaming.Input
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     GameControllerFactoryManager and the Preview statics
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "gaminginput.hpp"

namespace
{
    /* A custom factory and the devices it asked for */
    struct CUSTOM_FACTORY
    {
        rt::ComPtr<wgc::ICustomGameControllerFactory> Factory;
        GUID GipInterface;
        UINT16 VendorId;
        UINT16 ProductId;
        wgc::XusbDeviceType XusbType;
        wgc::XusbDeviceSubtype XusbSubtype;
    };

    /* Registrations last for the life of the process, as on Windows */
    struct FACTORY_LIST
    {
        std::mutex Lock;
        std::vector<CUSTOM_FACTORY> Entries;
    };

    FACTORY_LIST &Factories = *new FACTORY_LIST();

    /*
     * Records a custom factory; the first registration of a factory wins. No device here hands out a
     * provider for a custom factory to wrap, so a registered factory is never asked to make controllers.
     */
    HRESULT
    Register(
        _In_ const CUSTOM_FACTORY &Entry)
    {
        std::scoped_lock Hold(Factories.Lock);
        for (const CUSTOM_FACTORY &Existing : Factories.Entries)
        {
            if (Existing.Factory == Entry.Factory)
                return S_OK;
        }
        try
        {
            Factories.Entries.push_back(Entry);
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
        return S_OK;
    }

    class FactoryManagerStatics final
        : public rt::ActivationFactory<FactoryManagerStatics, wgc::IGameControllerFactoryManagerStatics,
                                       wgc::IGameControllerFactoryManagerStatics2>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Gaming.Input.Custom.GameControllerFactoryManager"; }

        STDMETHODIMP
        RegisterCustomFactoryForGipInterface(
            wgc::ICustomGameControllerFactory *Factory,
            GUID InterfaceId) override
        {
            if (!Factory || IsEqualGUID(InterfaceId, GUID_NULL))
                return E_INVALIDARG;
            return Register({ Factory, InterfaceId, 0, 0, wgc::XusbDeviceType_Unknown, wgc::XusbDeviceSubtype_Unknown });
        }

        STDMETHODIMP
        RegisterCustomFactoryForHardwareId(
            wgc::ICustomGameControllerFactory *Factory,
            UINT16 HardwareVendorId,
            UINT16 HardwareProductId) override
        {
            if (!Factory || !HardwareVendorId)
                return E_INVALIDARG;
            return Register({ Factory, GUID_NULL, HardwareVendorId, HardwareProductId, wgc::XusbDeviceType_Unknown,
                              wgc::XusbDeviceSubtype_Unknown });
        }

        STDMETHODIMP
        RegisterCustomFactoryForXusbType(
            wgc::ICustomGameControllerFactory *Factory,
            wgc::XusbDeviceType XusbType,
            wgc::XusbDeviceSubtype XusbSubtype) override
        {
            if (!Factory || XusbType == wgc::XusbDeviceType_Unknown)
                return E_INVALIDARG;
            return Register({ Factory, GUID_NULL, 0, 0, XusbType, XusbSubtype });
        }

        /* Only a controller of this module can be looked up; none of them was made by a custom factory */
        STDMETHODIMP
        TryGetFactoryControllerFromGameController(
            wgc::ICustomGameControllerFactory *Factory,
            wgi::IGameController *GameController,
            wgi::IGameController **FactoryController) override
        {
            if (!FactoryController)
                return E_POINTER;
            *FactoryController = nullptr;
            if (!Factory || !GameController)
                return E_INVALIDARG;

            rt::ComPtr<IGiControllerSource> Source;
            return GameController->QueryInterface(__uuidof(IGiControllerSource), Source.PutVoid());
        }
    };

    /* Providers only come from Windows' own device stacks, so anything passed in is foreign */
    class ProviderInfoStatics final : public rt::ActivationFactory<ProviderInfoStatics, wgp::IGameControllerProviderInfoStatics>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Gaming.Input.Preview.GameControllerProviderInfo"; }

        STDMETHODIMP
        GetParentProviderId(
            wgc::IGameControllerProvider *Provider,
            HSTRING *Value) override
        {
            return Lookup(Provider, Value);
        }

        STDMETHODIMP
        GetProviderId(
            wgc::IGameControllerProvider *Provider,
            HSTRING *Value) override
        {
            return Lookup(Provider, Value);
        }

    private:
        static HRESULT
        Lookup(
            _In_opt_ wgc::IGameControllerProvider *Provider,
            _Out_ HSTRING *Value)
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            if (!Provider)
                return E_INVALIDARG;
            return E_NOINTERFACE;
        }
    };

    /*
     * Pairing and the legacy GIP provider belong to the Xbox accessory app, which needs a capability
     * an ordinary process does not have; Windows answers those callers with access denied.
     */
    class LegacyGipStatics final : public rt::ActivationFactory<LegacyGipStatics, wgp::ILegacyGipGameControllerProviderStatics>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Gaming.Input.Preview.LegacyGipGameControllerProvider"; }

        STDMETHODIMP
        FromGameController(
            wgi::IGameController *Controller,
            wgp::ILegacyGipGameControllerProvider **Value) override
        {
            if (!Controller || !Value)
                return E_POINTER;
            return E_ACCESSDENIED;
        }

        STDMETHODIMP
        FromGameControllerProvider(
            wgc::IGameControllerProvider *Provider,
            wgp::ILegacyGipGameControllerProvider **Value) override
        {
            if (!Provider || !Value)
                return E_POINTER;
            return E_ACCESSDENIED;
        }

        STDMETHODIMP
        PairPilotToCopilot(
            ws::IUser *User,
            HSTRING PilotId,
            HSTRING CopilotId) override
        {
            UNREFERENCED_PARAMETER(PilotId);
            UNREFERENCED_PARAMETER(CopilotId);
            if (!User)
                return E_POINTER;
            return E_ACCESSDENIED;
        }

        STDMETHODIMP
        ClearPairing(
            ws::IUser *User,
            HSTRING ControllerId) override
        {
            UNREFERENCED_PARAMETER(ControllerId);
            if (!User)
                return E_POINTER;
            return E_ACCESSDENIED;
        }

        STDMETHODIMP
        IsPilot(
            ws::IUser *User,
            HSTRING ControllerId,
            HSTRING *CopilotId) override
        {
            return Check(User, ControllerId, CopilotId);
        }

        STDMETHODIMP
        IsCopilot(
            ws::IUser *User,
            HSTRING ControllerId,
            HSTRING *PilotId) override
        {
            return Check(User, ControllerId, PilotId);
        }

    private:
        static HRESULT
        Check(
            _In_opt_ ws::IUser *User,
            _In_opt_ HSTRING ControllerId,
            _In_opt_ HSTRING *Value)
        {
            if (!User || !ControllerId)
                return E_POINTER;
            UNREFERENCED_PARAMETER(Value);
            return E_ACCESSDENIED;
        }
    };
}

HRESULT
GiCreateFactoryManagerFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<FactoryManagerStatics>(Factory);
}

HRESULT
GiCreateProviderInfoFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<ProviderInfoStatics>(Factory);
}

HRESULT
GiCreateLegacyGipFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<LegacyGipStatics>(Factory);
}
