/*
 * PROJECT:     ReactOS Windows.Graphics
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.Graphics.Display.DisplayServices
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "graphics.hpp"

namespace
{
    BOOL
    CALLBACK
    CollectMonitor(
        _In_ HMONITOR Monitor,
        _In_ HDC Context,
        _In_ LPRECT Bounds,
        _In_ LPARAM Data)
    {
        UNREFERENCED_PARAMETER(Context);
        UNREFERENCED_PARAMETER(Bounds);

        try
        {
            reinterpret_cast<std::vector<HMONITOR> *>(Data)->push_back(Monitor);
        }
        catch (...)
        {
            return FALSE;
        }
        return TRUE;
    }

    class DisplayServicesFactory final : public rt::ActivationFactory<DisplayServicesFactory, wgd::IDisplayServicesStatics>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Graphics.Display.DisplayServices"; }

        /* A display id here is the monitor handle, as Windows hands out */
        STDMETHODIMP
        FindAll(
            _Out_ UINT32 *Count,
            _Outptr_result_buffer_(*Count) wg::DisplayId **Result) override
        {
            std::vector<HMONITOR> Monitors;

            if (!Count || !Result)
                return E_POINTER;
            *Count = 0;
            *Result = nullptr;

            EnumDisplayMonitors(nullptr, nullptr, CollectMonitor, reinterpret_cast<LPARAM>(&Monitors));

            wg::DisplayId *Ids = static_cast<wg::DisplayId *>(CoTaskMemAlloc(Monitors.size() * sizeof(*Ids)));
            if (!Ids)
                return E_OUTOFMEMORY;
            for (SIZE_T Index = 0; Index < Monitors.size(); Index++)
                Ids[Index].Value = reinterpret_cast<UINT64>(Monitors[Index]);

            *Result = Ids;
            *Count = static_cast<UINT32>(Monitors.size());
            return S_OK;
        }
    };
}

HRESULT
GxCreateDisplayServicesFactory(
    _Outptr_ IActivationFactory **Factory)
{
    return rt::CreateFactory<DisplayServicesFactory>(Factory);
}
