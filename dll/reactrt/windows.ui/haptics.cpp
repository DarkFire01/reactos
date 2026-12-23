/*
 * PROJECT:     ReactOS Windows.UI
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.Devices.Haptics.KnownSimpleHapticsControllerWaveforms
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.ui.hpp"
#include <windows.devices.haptics.h>

namespace wdh = ABI::Windows::Devices::Haptics;

namespace
{
    /* Waveform usages of the HID haptics page */
    enum HAPTIC_WAVEFORM : UINT16
    {
        WaveformClick = 0x1003,
        WaveformBuzzContinuous = 0x1004,
        WaveformRumbleContinuous = 0x1005,
        WaveformPress = 0x1006,
        WaveformRelease = 0x1007,
        WaveformHover = 0x1008,
        WaveformSuccess = 0x1009,
        WaveformError = 0x100a,
        WaveformInkContinuous = 0x100b,
        WaveformPencilContinuous = 0x100c,
        WaveformMarkerContinuous = 0x100d,
        WaveformChiselMarkerContinuous = 0x100e,
        WaveformBrushContinuous = 0x100f,
        WaveformEraserContinuous = 0x1010,
        WaveformGalaxyPenContinuous = 0x1011,
        WaveformCollide = 0x1012,
        WaveformAlign = 0x1013,
        WaveformStep = 0x1014,
        WaveformGrow = 0x1015
    };

    HRESULT
    Give(
        _Out_ UINT16 *Value,
        _In_ HAPTIC_WAVEFORM Waveform)
    {
        if (!Value)
            return E_POINTER;
        *Value = Waveform;
        return S_OK;
    }

    class WaveformStatics final
        : public rt::ActivationFactory<WaveformStatics, wdh::IKnownSimpleHapticsControllerWaveformsStatics,
                                       wdh::IKnownSimpleHapticsControllerWaveformsStatics2,
                                       wdh::IKnownSimpleHapticsControllerWaveformsStatics3>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Devices.Haptics.KnownSimpleHapticsControllerWaveforms"; }

        STDMETHODIMP get_Click(UINT16 *Value) override { return Give(Value, WaveformClick); }
        STDMETHODIMP get_BuzzContinuous(UINT16 *Value) override { return Give(Value, WaveformBuzzContinuous); }
        STDMETHODIMP get_RumbleContinuous(UINT16 *Value) override { return Give(Value, WaveformRumbleContinuous); }
        STDMETHODIMP get_Press(UINT16 *Value) override { return Give(Value, WaveformPress); }
        STDMETHODIMP get_Release(UINT16 *Value) override { return Give(Value, WaveformRelease); }
        STDMETHODIMP get_BrushContinuous(UINT16 *Value) override { return Give(Value, WaveformBrushContinuous); }
        STDMETHODIMP get_ChiselMarkerContinuous(UINT16 *Value) override { return Give(Value, WaveformChiselMarkerContinuous); }
        STDMETHODIMP get_EraserContinuous(UINT16 *Value) override { return Give(Value, WaveformEraserContinuous); }
        STDMETHODIMP get_Error(UINT16 *Value) override { return Give(Value, WaveformError); }
        STDMETHODIMP get_GalaxyPenContinuous(UINT16 *Value) override { return Give(Value, WaveformGalaxyPenContinuous); }
        STDMETHODIMP get_Hover(UINT16 *Value) override { return Give(Value, WaveformHover); }
        STDMETHODIMP get_InkContinuous(UINT16 *Value) override { return Give(Value, WaveformInkContinuous); }
        STDMETHODIMP get_MarkerContinuous(UINT16 *Value) override { return Give(Value, WaveformMarkerContinuous); }
        STDMETHODIMP get_PencilContinuous(UINT16 *Value) override { return Give(Value, WaveformPencilContinuous); }
        STDMETHODIMP get_Success(UINT16 *Value) override { return Give(Value, WaveformSuccess); }
        STDMETHODIMP get_Collide(UINT16 *Value) override { return Give(Value, WaveformCollide); }
        STDMETHODIMP get_Align(UINT16 *Value) override { return Give(Value, WaveformAlign); }
        STDMETHODIMP get_Step(UINT16 *Value) override { return Give(Value, WaveformStep); }
        STDMETHODIMP get_Grow(UINT16 *Value) override { return Give(Value, WaveformGrow); }
    };
}

HRESULT
CwCreateHapticWaveformsFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<WaveformStatics>(Factory);
}
