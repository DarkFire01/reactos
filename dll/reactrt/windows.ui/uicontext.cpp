/*
 * PROJECT:     ReactOS Windows.UI
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.UI.UIContext and the window information behind it
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.ui.hpp"
#include "uicontext.hpp"

namespace
{
    class UIContext final : public rt::Object<UIContext, ABI::Windows::UI::IUIContext, rt::Cloaked<IUIContextPartner>,
                                              rt::Cloaked<IUIContextInternal>>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.UIContext"; }

        explicit UIContext(
            _In_ IWeakReference *Window) noexcept : m_Window(Window)
        {
        }

        /* IUIContextPartner */
        STDMETHODIMP
        get_UIContentRoot(
            IInspectable **Root) override
        {
            if (!Root)
                return E_POINTER;
            *Root = nullptr;

            std::lock_guard<std::mutex> Guard(m_Lock);
            if (!m_Root)
                return S_OK;
            return m_Root->Resolve(__uuidof(IInspectable), reinterpret_cast<IInspectable **>(Root));
        }

        /* A content root, while it lives, decides the window context; else it is the window itself */
        STDMETHODIMP
        get_WindowContext(
            IWindowContextPartner **Context) override
        {
            rt::ComPtr<IWeakReference> RootReference;
            rt::ComPtr<IInspectable> Root;

            if (!Context)
                return E_POINTER;
            *Context = nullptr;

            {
                std::lock_guard<std::mutex> Guard(m_Lock);
                RootReference = m_Root;
            }
            if (RootReference)
                RootReference->Resolve(__uuidof(IInspectable), Root.Put());

            if (Root)
            {
                rt::ComPtr<IUIContentRootPartner> Partner;
                HRESULT Status = Root.As(Partner);
                if (FAILED(Status))
                    return Status;
                return Partner->get_WindowContext(Context);
            }

            if (!m_Window)
                return S_OK;
            return m_Window->Resolve(__uuidof(IWindowContextPartner), reinterpret_cast<IInspectable **>(Context));
        }

        /* IUIContextInternal */
        STDMETHODIMP
        SetUIContentRoot(
            IInspectable *Root) override
        {
            rt::ComPtr<IWeakReferenceSource> Source;
            rt::ComPtr<IWeakReference> Reference;

            if (Root)
            {
                HRESULT Status = Root->QueryInterface(__uuidof(IWeakReferenceSource), Source.PutVoid());
                if (SUCCEEDED(Status))
                    Status = Source->GetWeakReference(Reference.Put());
                if (FAILED(Status))
                    return Status;
            }

            std::lock_guard<std::mutex> Guard(m_Lock);
            m_Root = Reference;
            return S_OK;
        }

    private:
        rt::ComPtr<IWeakReference> m_Window;
        rt::ComPtr<IWeakReference> m_Root;
        std::mutex m_Lock;
    };

    class WindowInformation final : public rt::Object<WindowInformation, IWindowInformation>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Core.DesktopWindowInformation"; }

        WindowInformation(
            _In_ INT32 Id,
            _In_ HWND Window) noexcept : m_Id(Id), m_Window(Window)
        {
        }

        STDMETHODIMP
        get_WindowId(
            INT64 *Value) override
        {
            *Value = m_Id;
            return S_OK;
        }

        /* Window handles carry 32 significant bits */
        STDMETHODIMP
        get_Hwnd(
            UINT64 *Value) override
        {
            *Value = static_cast<UINT32>(reinterpret_cast<UINT_PTR>(m_Window));
            return S_OK;
        }

        STDMETHODIMP
        get_Reserved(
            INT32 *Value) override
        {
            *Value = 0;
            return S_OK;
        }

    private:
        INT64 m_Id;
        HWND m_Window;
    };
}

HRESULT
CwCreateUIContext(
    _In_ IWeakReferenceSource *Window,
    _Outptr_ ABI::Windows::UI::IUIContext **Context) noexcept
{
    rt::ComPtr<IWeakReference> Reference;

    *Context = nullptr;
    HRESULT Status = Window->GetWeakReference(Reference.Put());
    if (FAILED(Status))
        return Status;

    UIContext *Created = new (std::nothrow) UIContext(Reference.Get());
    if (!Created)
        return E_OUTOFMEMORY;
    *Context = static_cast<ABI::Windows::UI::IUIContext *>(Created);
    return S_OK;
}

/* The id is the complement of the low half of the handle, as Windows makes it for desktop windows */
HRESULT
CwCreateWindowInformation(
    _In_ HWND Window,
    _Outptr_ IWindowInformation **Information) noexcept
{
    const INT32 Id = static_cast<INT32>(~static_cast<UINT32>(reinterpret_cast<UINT_PTR>(Window)));

    *Information = new (std::nothrow) WindowInformation(Id, Window);
    return *Information ? S_OK : E_OUTOFMEMORY;
}
