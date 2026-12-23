/*
 * PROJECT:     ReactOS Windows.UI
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.UI.Core.CoreWindowResizeManager, layout and resize synchronization of a CoreWindow
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.ui.hpp"
#include "uiabi.hpp"

namespace
{
    /* Window property the shell reads to learn it should wait for layout */
    const WCHAR WaitForLayoutProperty[] = L"CoreWindowResizeManager_ShouldWaitForLayoutCompletion";

    typedef BOOL (WINAPI *PFN_ENABLE_RESIZE_SYNC)(HWND Window, BOOL Enable);
    typedef BOOL (WINAPI *PFN_IS_RESIZE_SYNC)(HWND Window);
    typedef BOOL (WINAPI *PFN_GET_RESIZE_SYNC_OBJECT)(HWND Window, HANDLE *Object);
    typedef BOOL (WINAPI *PFN_LAYOUT_COMPLETED)(HWND Window);

    FARPROC
    UserExport(
        _In_ LPCSTR Name)
    {
        HMODULE User32 = GetModuleHandleW(L"user32.dll");
        return User32 ? GetProcAddress(User32, Name) : nullptr;
    }

    class CoreWindowResizeManager final
        : public rt::Object<CoreWindowResizeManager, wuc::ICoreWindowResizeManager, wuc::ICoreWindowResizeManagerLayoutCapability,
                            rt::Cloaked<cwabi::ISynchronizedResize>>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Core.CoreWindowResizeManager"; }
        static constexpr ULONG WeakReferenceSlot = 1;

        explicit CoreWindowResizeManager(
            _In_ HWND Window) noexcept : m_Window(Window)
        {
        }

        /* ICoreWindowResizeManager */
        STDMETHODIMP
        NotifyLayoutCompleted() override
        {
            auto Completed = (PFN_LAYOUT_COMPLETED)UserExport("LayoutCompleted");
            if (Completed)
                Completed(m_Window);
            return S_OK;
        }

        /* ICoreWindowResizeManagerLayoutCapability */
        STDMETHODIMP
        put_ShouldWaitForLayoutCompletion(
            boolean Value) override
        {
            if (Value)
                SetPropW(m_Window, WaitForLayoutProperty, (HANDLE)1);
            else
                RemovePropW(m_Window, WaitForLayoutProperty);
            return S_OK;
        }

        STDMETHODIMP
        get_ShouldWaitForLayoutCompletion(
            boolean *Value) override
        {
            *Value = GetPropW(m_Window, WaitForLayoutProperty) == (HANDLE)1;
            return S_OK;
        }

        /* ISynchronizedResize */
        STDMETHODIMP
        put_SynchronizedResize(
            boolean Value) override
        {
            auto Enable = (PFN_ENABLE_RESIZE_SYNC)UserExport("EnableResizeLayoutSynchronization");
            if (Enable)
                Enable(m_Window, Value != FALSE);
            return S_OK;
        }

        STDMETHODIMP
        get_SynchronizedResize(
            boolean *Value) override
        {
            auto Query = (PFN_IS_RESIZE_SYNC)UserExport("IsResizeLayoutSynchronizationEnabled");
            *Value = Query && Query(m_Window);
            return S_OK;
        }

        STDMETHODIMP
        GetResizeDCompSynchronizationObject(
            HANDLE *Object) override
        {
            auto Fetch = (PFN_GET_RESIZE_SYNC_OBJECT)UserExport("GetResizeDCompositionSynchronizationObject");

            *Object = nullptr;
            if (Fetch)
                Fetch(m_Window, Object);
            return S_OK;
        }

    private:
        const HWND m_Window;
    };

    HRESULT
    MakeResizeManager(
        _In_ HWND Window,
        _Outptr_ IInspectable **Result)
    {
        return rt::MakeAs<IInspectable>(new (std::nothrow) CoreWindowResizeManager(Window), Result);
    }

    class CoreWindowResizeManagerStatics final
        : public rt::ActivationFactory<CoreWindowResizeManagerStatics, wuc::ICoreWindowResizeManagerStatics>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Core.CoreWindowResizeManager"; }

        /* The manager the calling thread's CoreWindow keeps */
        STDMETHODIMP
        GetForCurrentView(
            wuc::ICoreWindowResizeManager **Manager) override
        {
            rt::ComPtr<wuc::ICoreWindow> Window;
            rt::ComPtr<IInspectable> Attached;

            *Manager = nullptr;
            CwGetWindowForThread(Window.Put());
            if (!Window)
            {
                RoOriginateError(HRESULT_FROM_WIN32(ERROR_NOT_FOUND), nullptr);
                return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
            }

            const HRESULT Status = CwWindowAttachment(Window.Get(), CwAttachResizeManager, MakeResizeManager, Attached.Put());
            if (FAILED(Status))
                return Status;
            return Attached->QueryInterface(__uuidof(wuc::ICoreWindowResizeManager), reinterpret_cast<void **>(Manager));
        }
    };
}

HRESULT
CwCreateCoreWindowResizeManagerFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<CoreWindowResizeManagerStatics>(Factory);
}
