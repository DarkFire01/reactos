/*
 * PROJECT:     ReactOS Xml Dom Runtime
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     XmlLoadSettings and how loads read them
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "xmldom.hpp"

#include <atomic>

namespace
{
    class XmlLoadSettings final : public rt::Object<XmlLoadSettings, wdxd::IXmlLoadSettings>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Data.Xml.Dom.XmlLoadSettings"; }

        STDMETHODIMP
        get_MaxElementDepth(
            UINT32 *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_MaxDepth.load();
            return S_OK;
        }

        STDMETHODIMP
        put_MaxElementDepth(
            UINT32 Value) override
        {
            m_MaxDepth.store(Value);
            return S_OK;
        }

        STDMETHODIMP
        get_ProhibitDtd(
            boolean *Value) override
        {
            return Read(m_ProhibitDtd, Value);
        }

        STDMETHODIMP
        put_ProhibitDtd(
            boolean Value) override
        {
            m_ProhibitDtd.store(Value);
            return S_OK;
        }

        STDMETHODIMP
        get_ResolveExternals(
            boolean *Value) override
        {
            return Read(m_ResolveExternals, Value);
        }

        STDMETHODIMP
        put_ResolveExternals(
            boolean Value) override
        {
            m_ResolveExternals.store(Value);
            return S_OK;
        }

        STDMETHODIMP
        get_ValidateOnParse(
            boolean *Value) override
        {
            return Read(m_ValidateOnParse, Value);
        }

        STDMETHODIMP
        put_ValidateOnParse(
            boolean Value) override
        {
            m_ValidateOnParse.store(Value);
            return S_OK;
        }

        STDMETHODIMP
        get_ElementContentWhiteSpace(
            boolean *Value) override
        {
            return Read(m_WhiteSpace, Value);
        }

        STDMETHODIMP
        put_ElementContentWhiteSpace(
            boolean Value) override
        {
            m_WhiteSpace.store(Value);
            return S_OK;
        }

    private:
        static HRESULT
        Read(
            _In_ const std::atomic<boolean> &Field,
            _Out_ boolean *Value)
        {
            if (!Value)
                return E_POINTER;
            *Value = Field.load();
            return S_OK;
        }

        std::atomic<UINT32> m_MaxDepth{ 256 };
        std::atomic<boolean> m_ProhibitDtd{ TRUE };
        std::atomic<boolean> m_ResolveExternals{ FALSE };
        std::atomic<boolean> m_ValidateOnParse{ FALSE };
        std::atomic<boolean> m_WhiteSpace{ TRUE };
    };

    class XmlLoadSettingsFactory final : public rt::ActivationFactory<XmlLoadSettingsFactory>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Data.Xml.Dom.XmlLoadSettings"; }

        STDMETHODIMP
        ActivateInstance(
            IInspectable **Instance) override
        {
            return rt::MakeAs<IInspectable>(new (std::nothrow) XmlLoadSettings(), Instance);
        }
    };
}

HRESULT
XmlCreateLoadSettingsFactory(
    _Outptr_ IActivationFactory **Factory)
{
    return rt::CreateFactory<XmlLoadSettingsFactory>(Factory);
}

/*
 * Reads settings the way a load applies them: a getter that fails leaves the default, and instance
 * loads never resolve externals whatever the settings say.
 */
HRESULT
XmlReadLoadSettings(
    _In_opt_ wdxd::IXmlLoadSettings *Settings,
    _In_ bool AllowExternals,
    _Out_ XmlParseOptions *Options)
{
    boolean Flag;
    UINT32 Depth;

    *Options = XmlParseOptions();
    if (!Settings)
        return S_OK;

    if (AllowExternals && SUCCEEDED(Settings->get_ResolveExternals(&Flag)))
        Options->ResolveExternals = Flag != FALSE;
    if (SUCCEEDED(Settings->get_ValidateOnParse(&Flag)))
        Options->Validate = Flag != FALSE;
    if (SUCCEEDED(Settings->get_ProhibitDtd(&Flag)))
        Options->ProhibitDtd = Flag != FALSE;
    if (SUCCEEDED(Settings->get_ElementContentWhiteSpace(&Flag)))
        Options->KeepSpace = Flag != FALSE;
    if (SUCCEEDED(Settings->get_MaxElementDepth(&Depth)))
        Options->MaxDepth = Depth;
    return S_OK;
}
