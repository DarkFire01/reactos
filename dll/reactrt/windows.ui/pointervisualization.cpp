/*
 * PROJECT:     ReactOS Windows.UI
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.UI.Input.PointerVisualizationSettings, the input feedback of a view's window
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.ui.hpp"

/* FEEDBACK_TYPE values of user32's window feedback settings */
#define PV_FEEDBACK_TOUCH_CONTACT 1
#define PV_FEEDBACK_PEN_BARREL 2

typedef BOOL (WINAPI *PFN_GET_WINDOW_FEEDBACK)(HWND, DWORD, DWORD, UINT32 *, VOID *);
typedef BOOL (WINAPI *PFN_SET_WINDOW_FEEDBACK)(HWND, DWORD, DWORD, UINT32, const VOID *);

namespace
{
    FARPROC
    UserExport(
        _In_ LPCSTR Name)
    {
        HMODULE User32 = GetModuleHandleW(L"user32.dll");
        return User32 ? GetProcAddress(User32, Name) : nullptr;
    }

    /* A failed call that left no error code still fails */
    HRESULT
    KnownLastError(VOID)
    {
        const DWORD Error = GetLastError();
        return Error ? HRESULT_FROM_WIN32(Error) : E_FAIL;
    }

    class PointerVisualizationSettings final
        : public rt::Object<PointerVisualizationSettings, cwabi::IPointerVisualizationSettings>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Input.PointerVisualizationSettings"; }
        static bool Agile() noexcept { return false; }

        explicit PointerVisualizationSettings(
            _In_ HWND Window) noexcept : m_Window(Window)
        {
        }

        STDMETHODIMP
        put_IsContactFeedbackEnabled(
            boolean Value) override
        {
            return SetFeedback(PV_FEEDBACK_TOUCH_CONTACT, Value);
        }

        STDMETHODIMP
        get_IsContactFeedbackEnabled(
            boolean *Value) override
        {
            return GetFeedback(PV_FEEDBACK_TOUCH_CONTACT, Value);
        }

        STDMETHODIMP
        put_IsBarrelButtonFeedbackEnabled(
            boolean Value) override
        {
            return SetFeedback(PV_FEEDBACK_PEN_BARREL, Value);
        }

        STDMETHODIMP
        get_IsBarrelButtonFeedbackEnabled(
            boolean *Value) override
        {
            return GetFeedback(PV_FEEDBACK_PEN_BARREL, Value);
        }

    private:
        HRESULT
        SetFeedback(
            _In_ DWORD Type,
            _In_ boolean Value)
        {
            auto Set = (PFN_SET_WINDOW_FEEDBACK)UserExport("SetWindowFeedbackSetting");
            const BOOL Enabled = Value != FALSE;

            if (!Set)
                return HRESULT_FROM_WIN32(ERROR_CALL_NOT_IMPLEMENTED);
            if (!Set(m_Window, Type, 0, sizeof(Enabled), &Enabled))
                return KnownLastError();
            return S_OK;
        }

        HRESULT
        GetFeedback(
            _In_ DWORD Type,
            _Out_ boolean *Value)
        {
            auto Get = (PFN_GET_WINDOW_FEEDBACK)UserExport("GetWindowFeedbackSetting");
            UINT32 Size = sizeof(BOOL);
            BOOL Enabled = FALSE;

            *Value = FALSE;
            if (!Get)
                return HRESULT_FROM_WIN32(ERROR_CALL_NOT_IMPLEMENTED);
            if (!Get(m_Window, Type, 0, &Size, &Enabled))
                return KnownLastError();
            *Value = Enabled == TRUE;
            return S_OK;
        }

        const HWND m_Window;
    };

    HRESULT
    MakeSettings(
        _In_ HWND Window,
        _Outptr_ IInspectable **Result)
    {
        return rt::MakeAs<IInspectable>(new (std::nothrow) PointerVisualizationSettings(Window), Result);
    }

    class PointerVisualizationSettingsStatics final
        : public rt::ActivationFactory<PointerVisualizationSettingsStatics, cwabi::IPointerVisualizationSettingsStatics>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Input.PointerVisualizationSettings"; }

        /* The settings object the calling thread's CoreWindow keeps */
        STDMETHODIMP
        GetForCurrentView(
            cwabi::IPointerVisualizationSettings **Settings) override
        {
            rt::ComPtr<wuc::ICoreWindow> Window;
            rt::ComPtr<IInspectable> Attached;

            *Settings = nullptr;
            CwGetWindowForThread(Window.Put());
            if (!Window)
            {
                RoOriginateError(HRESULT_FROM_WIN32(ERROR_NOT_FOUND), nullptr);
                return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
            }

            const HRESULT Status = CwWindowAttachment(Window.Get(), CwAttachPointerVisualization, MakeSettings, Attached.Put());
            if (FAILED(Status))
                return Status;
            return Attached->QueryInterface(__uuidof(cwabi::IPointerVisualizationSettings), reinterpret_cast<void **>(Settings));
        }
    };
}

HRESULT
CwCreatePointerVisualizationSettingsFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<PointerVisualizationSettingsStatics>(Factory);
}
