/*
 * PROJECT:     ReactOS Windows.Graphics.Capture
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.Graphics.Capture.GraphicsCaptureItem for windows and monitors
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "graphicscapture.hpp"

#include <string>

STDMETHODIMP
GcItem::get_DisplayName(
    _Out_ HSTRING *Value)
{
    if (!Value)
        return E_POINTER;
    *Value = nullptr;

    /* A window is named by its title, a monitor by its device */
    if (Window)
    {
        const int Length = GetWindowTextLengthW(Window);
        if (Length <= 0)
            return S_OK;
        std::wstring Title(static_cast<size_t>(Length) + 1, L'\0');
        const int Copied = GetWindowTextW(Window, Title.data(), Length + 1);
        return rt::MakeString(std::wstring_view(Title.data(), static_cast<size_t>(Copied > 0 ? Copied : 0)), Value);
    }

    MONITORINFOEXW Info = {};
    Info.cbSize = sizeof(Info);
    if (!GetMonitorInfoW(Monitor, reinterpret_cast<MONITORINFO *>(&Info)))
        return S_OK;
    return rt::MakeString(Info.szDevice, Value);
}

STDMETHODIMP
GcItem::get_Size(
    _Out_ wg::SizeInt32 *Value)
{
    if (!Value)
        return E_POINTER;
    *Value = m_Size;
    return S_OK;
}

STDMETHODIMP
GcItem::add_Closed(
    _In_ GcItemClosedHandler *Handler,
    _Out_ EventRegistrationToken *Token)
{
    return m_ClosedEvent.Add(Handler, Token);
}

STDMETHODIMP
GcItem::remove_Closed(
    _In_ EventRegistrationToken Token)
{
    return m_ClosedEvent.Remove(Token);
}

void
GcItem::RaiseClosed()
{
    if (m_Closed.exchange(true))
        return;
    m_ClosedEvent.Invoke(static_cast<wgc::IGraphicsCaptureItem *>(this), static_cast<IInspectable *>(nullptr));
}

namespace
{
    HRESULT
    MakeItem(
        _In_opt_ HWND Window,
        _In_opt_ HMONITOR Monitor,
        _In_ const RECT &Bounds,
        _In_ REFIID Iid,
        _COM_Outptr_ void **Result)
    {
        const wg::SizeInt32 Size = { Bounds.right - Bounds.left, Bounds.bottom - Bounds.top };
        rt::ComPtr<GcItem> Item = rt::Make<GcItem>(Window, Monitor, Size);
        if (!Item)
            return E_OUTOFMEMORY;
        return Item->QueryInterface(Iid, Result);
    }

    class ItemFactory final : public rt::ActivationFactory<ItemFactory, rt::Cloaked<IGraphicsCaptureItemInterop>>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Graphics.Capture.GraphicsCaptureItem"; }

        /* Only top level windows can be captured */
        STDMETHODIMP
        CreateForWindow(
            _In_ HWND Window,
            _In_ REFIID Iid,
            _COM_Outptr_ void **Result) override
        {
            if (!Result)
                return E_POINTER;
            *Result = nullptr;

            RECT Bounds;
            if (!Window || !IsWindow(Window) || GetAncestor(Window, GA_ROOT) != Window || !GetWindowRect(Window, &Bounds))
                return E_INVALIDARG;
            return MakeItem(Window, nullptr, Bounds, Iid, Result);
        }

        STDMETHODIMP
        CreateForMonitor(
            _In_ HMONITOR Monitor,
            _In_ REFIID Iid,
            _COM_Outptr_ void **Result) override
        {
            if (!Result)
                return E_POINTER;
            *Result = nullptr;

            MONITORINFO Info = {};
            Info.cbSize = sizeof(Info);
            if (!Monitor || !GetMonitorInfoW(Monitor, &Info))
                return E_INVALIDARG;
            return MakeItem(nullptr, Monitor, Info.rcMonitor, Iid, Result);
        }
    };
}

HRESULT
GcCreateItemFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<ItemFactory>(Factory);
}
