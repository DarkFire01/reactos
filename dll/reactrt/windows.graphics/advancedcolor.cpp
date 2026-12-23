/*
 * PROJECT:     ReactOS Windows.Graphics
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.Graphics.Display.AdvancedColorInfo
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "graphics.hpp"

namespace
{
    /* A snapshot of a monitor's advanced color state; it never changes after it is made */
    class AdvancedColorInfo final : public rt::Object<AdvancedColorInfo, wgd::IAdvancedColorInfo>
    {
    public:
        explicit AdvancedColorInfo(
            _In_ const GX_COLOR_INFO &Info) noexcept : m_Info(Info)
        {
        }

        static const wchar_t *ClassName() { return RuntimeClass_Windows_Graphics_Display_AdvancedColorInfo; }

        STDMETHODIMP
        get_CurrentAdvancedColorKind(
            _Out_ wgd::AdvancedColorKind *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Info.Current;
            return S_OK;
        }

        STDMETHODIMP
        get_RedPrimary(
            _Out_ wf::Point *Value) override
        {
            return Copy(m_Info.Red, Value);
        }

        STDMETHODIMP
        get_GreenPrimary(
            _Out_ wf::Point *Value) override
        {
            return Copy(m_Info.Green, Value);
        }

        STDMETHODIMP
        get_BluePrimary(
            _Out_ wf::Point *Value) override
        {
            return Copy(m_Info.Blue, Value);
        }

        STDMETHODIMP
        get_WhitePoint(
            _Out_ wf::Point *Value) override
        {
            return Copy(m_Info.White, Value);
        }

        STDMETHODIMP
        get_MaxLuminanceInNits(
            _Out_ FLOAT *Value) override
        {
            return Copy(m_Info.MaxLuminance, Value);
        }

        STDMETHODIMP
        get_MinLuminanceInNits(
            _Out_ FLOAT *Value) override
        {
            return Copy(m_Info.MinLuminance, Value);
        }

        STDMETHODIMP
        get_MaxAverageFullFrameLuminanceInNits(
            _Out_ FLOAT *Value) override
        {
            return Copy(m_Info.MaxFrameAverage, Value);
        }

        STDMETHODIMP
        get_SdrWhiteLevelInNits(
            _Out_ FLOAT *Value) override
        {
            return Copy(m_Info.SdrWhiteLevel, Value);
        }

        /* Formats this does not know are reported as unsupported */
        STDMETHODIMP
        IsHdrMetadataFormatCurrentlySupported(
            _In_ wgd::HdrMetadataFormat Format,
            _Out_ boolean *Result) override
        {
            if (!Result)
                return E_POINTER;
            *Result = HasBit(m_Info.MetadataKinds, static_cast<UINT>(Format), wgd::HdrMetadataFormat_Hdr10Plus);
            return S_OK;
        }

        STDMETHODIMP
        IsAdvancedColorKindAvailable(
            _In_ wgd::AdvancedColorKind Kind,
            _Out_ boolean *Result) override
        {
            if (!Result)
                return E_POINTER;
            *Result = HasBit(m_Info.AvailableKinds, static_cast<UINT>(Kind), wgd::AdvancedColorKind_HighDynamicRange);
            return S_OK;
        }

    private:
        template <class T>
        static HRESULT
        Copy(
            _In_ const T &From,
            _Out_ T *To) noexcept
        {
            if (!To)
                return E_POINTER;
            *To = From;
            return S_OK;
        }

        static boolean
        HasBit(
            _In_ UINT Set,
            _In_ UINT Index,
            _In_ UINT Highest) noexcept
        {
            return Index <= Highest && (Set & (1u << Index)) ? TRUE : FALSE;
        }

        const GX_COLOR_INFO m_Info;
    };
}

HRESULT
GxCreateAdvancedColorInfo(
    _In_ const GX_COLOR_INFO &Info,
    _Outptr_ wgd::IAdvancedColorInfo **Value) noexcept
{
    return rt::MakeAs<wgd::IAdvancedColorInfo>(new (std::nothrow) AdvancedColorInfo(Info), Value);
}
