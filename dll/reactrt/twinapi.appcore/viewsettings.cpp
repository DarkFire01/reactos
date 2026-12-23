/*
 * PROJECT:     ReactOS Application Model Core
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.UI.ViewManagement.UIViewSettings and ViewModePreferences
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "viewabi.hpp"

namespace
{
    /*
     * Windows asks an interaction mode helper, then the shell's view adapter, then the tablet mode state.
     * ReactOS has none of them and no tablet mode, which reads as mouse.
     */
    class UIViewSettings final : public rt::Object<UIViewSettings, vm::IUIViewSettings, vm::IUIViewSettingsPreferredInteractionMode>
    {
    public:
        static constexpr ULONG WeakReferenceSlot = 1;
        static const wchar_t *ClassName() { return L"Windows.UI.ViewManagement.UIViewSettings"; }

        STDMETHODIMP
        get_UserInteractionMode(
            vm::UserInteractionMode *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = vm::InteractionMouse;
            return S_OK;
        }

        /*
         * Supported has to offer mouse. A single mode is the answer; otherwise the remote session's choice
         * wins when it is offered, and without a remote session that is mouse.
         */
        STDMETHODIMP
        GetPreferredInteractionMode(
            UINT32 Count,
            vm::UserInteractionMode *Supported,
            vm::UserInteractionMode *Result) override
        {
            if (!Count || !Supported || !Result)
                return E_INVALIDARG;
            if (std::find(Supported, Supported + Count, vm::InteractionMouse) == Supported + Count)
                return E_INVALIDARG;
            if (Count == 1)
            {
                *Result = Supported[0];
                return S_OK;
            }

            const vm::UserInteractionMode Remote = vm::InteractionMouse;
            const bool Offered = std::find(Supported, Supported + Count, Remote) != Supported + Count;
            *Result = Offered ? Remote : vm::InteractionMouse;
            return S_OK;
        }

        STDMETHODIMP
        add_PreferredInteractionModeChanged(
            vm::IViewSettingsObjectHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_PreferredModeChanged.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_PreferredInteractionModeChanged(
            EventRegistrationToken Token) override
        {
            return m_PreferredModeChanged.Remove(Token);
        }

    private:
        rt::EventSource<vm::IViewSettingsObjectHandler> m_PreferredModeChanged;
    };

    /* One settings object per window, kept as a service of the window */
    HRESULT
    AcEnsureViewSettings(
        _In_ HWND Window,
        _In_ REFIID Iid,
        _Outptr_ void **Object) noexcept
    {
        *Object = nullptr;
        HRESULT Status = CoreQueryWindowService(Window, __uuidof(vm::IUIViewSettings), Iid, Object);
        if (Status != REGDB_E_IIDNOTREG)
            return Status;

        rt::ComPtr<UIViewSettings> Settings = rt::Make<UIViewSettings>();
        if (!Settings)
            return E_OUTOFMEMORY;
        Status = CoreRegisterWindowService(Window, __uuidof(vm::IUIViewSettings), static_cast<vm::IUIViewSettings *>(Settings.Get()));
        if (Status == HRESULT_FROM_WIN32(ERROR_ALREADY_REGISTERED))
            return CoreQueryWindowService(Window, __uuidof(vm::IUIViewSettings), Iid, Object);
        if (FAILED(Status))
            return Status;
        return Settings->QueryInterface(Iid, Object);
    }

    class UIViewSettingsStatics final
        : public rt::ActivationFactory<UIViewSettingsStatics, vm::IUIViewSettingsStatics, rt::Cloaked<vm::IUIViewSettingsInterop>>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.ViewManagement.UIViewSettings"; }

        STDMETHODIMP
        GetForCurrentView(
            vm::IUIViewSettings **Current) override
        {
            rt::ComPtr<wuc::ICoreWindow> CoreWindow;
            HWND Window = nullptr;

            if (!Current)
                return E_POINTER;
            *Current = nullptr;
            HRESULT Status = AcCurrentCoreWindow(CoreWindow, &Window);
            if (FAILED(Status))
                return Status;
            if (AcIsHostedWindow(Window))
            {
                RoOriginateError(HRESULT_FROM_WIN32(ERROR_INVALID_STATE),
                                 rt::StringReference(L"Not supported when called from a hosted window.").Get());
                return HRESULT_FROM_WIN32(ERROR_INVALID_STATE);
            }
            return AcEnsureViewSettings(Window, __uuidof(vm::IUIViewSettings), reinterpret_cast<void **>(Current));
        }

        /* IUIViewSettingsInterop, for desktop windows that are not CoreWindows */
        STDMETHODIMP
        GetForWindow(
            HWND Window,
            REFIID Iid,
            void **Object) override
        {
            if (!Object)
                return E_POINTER;
            return AcEnsureViewSettings(Window, Iid, Object);
        }
    };

    class ViewModePreferences final : public rt::Object<ViewModePreferences, vm::IViewModePreferences>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.ViewManagement.ViewModePreferences"; }

        ViewModePreferences(
            _In_ vm::ViewSizePreference Preference,
            _In_ wf::Size Size) noexcept : m_Preference(Preference), m_Size(Size)
        {
        }

        STDMETHODIMP
        get_ViewSizePreference(
            vm::ViewSizePreference *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Preference;
            return S_OK;
        }

        STDMETHODIMP
        put_ViewSizePreference(
            vm::ViewSizePreference Value) override
        {
            m_Preference = Value;
            return S_OK;
        }

        STDMETHODIMP
        get_CustomSize(
            wf::Size *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Size;
            return S_OK;
        }

        STDMETHODIMP
        put_CustomSize(
            wf::Size Value) override
        {
            m_Size = Value;
            return S_OK;
        }

    private:
        vm::ViewSizePreference m_Preference;
        wf::Size m_Size;
    };

    class ViewModePreferencesStatics final : public rt::ActivationFactory<ViewModePreferencesStatics, vm::IViewModePreferencesStatics>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.ViewManagement.ViewModePreferences"; }

        /* Windows hands out another statics object here, not a preferences object */
        STDMETHODIMP
        ActivateInstance(
            IInspectable **Instance) override
        {
            if (!Instance)
                return E_POINTER;
            return rt::MakeAs<IInspectable>(new (std::nothrow) ViewModePreferencesStatics(), Instance);
        }

        /* Compact overlay starts out with a custom size the caller fills in */
        STDMETHODIMP
        CreateDefault(
            vm::ApplicationViewMode Mode,
            vm::IViewModePreferences **Result) override
        {
            if (!Result)
                return E_POINTER;
            *Result = nullptr;
            const vm::ViewSizePreference Preference = (Mode == vm::ViewModeCompactOverlay) ? vm::SizeCustom : vm::SizeDefault;
            return rt::MakeAs<vm::IViewModePreferences>(new (std::nothrow) ViewModePreferences(Preference, wf::Size{}), Result);
        }
    };
}

HRESULT
AcCreateUIViewSettingsFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::MakeAs<IActivationFactory>(new (std::nothrow) UIViewSettingsStatics(), Factory);
}

HRESULT
AcCreateViewModePreferencesFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::MakeAs<IActivationFactory>(new (std::nothrow) ViewModePreferencesStatics(), Factory);
}
