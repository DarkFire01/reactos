/*
 * PROJECT:     ReactOS Windows.UI
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.UI.ViewManagement AccessibilitySettings and ApplicationViewScaling
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.ui.hpp"

/* DEVICEFAMILYINFOENUM_XBOX, the only family that lets an app turn layout scaling off */
#define VM_FAMILY_XBOX 5

typedef VOID (NTAPI *PFN_GET_DEVICE_FAMILY)(PULONGLONG, PULONG, PULONG);

namespace
{
    HRESULT
    LastError(VOID)
    {
        const DWORD Error = GetLastError();
        return Error ? HRESULT_FROM_WIN32(Error) : S_OK;
    }

    class AccessibilitySettings;

    /* Forwards the window's theme notices to the settings object while it is alive */
    class ThemeForwarder final : public CW_THEME_HANDLER
    {
    public:
        explicit ThemeForwarder(
            _In_ IWeakReference *Owner) noexcept : m_Owner(Owner)
        {
            rt::ObjectCount.fetch_add(1);
        }

        ~ThemeForwarder()
        {
            rt::ObjectCount.fetch_sub(1);
        }

        STDMETHODIMP
        QueryInterface(
            REFIID Iid,
            void **Object) override
        {
            if (!Object)
                return E_POINTER;
            if (!IsEqualIID(Iid, IID_IUnknown) && !IsEqualIID(Iid, __uuidof(CW_THEME_HANDLER)))
            {
                *Object = nullptr;
                return E_NOINTERFACE;
            }
            *Object = static_cast<CW_THEME_HANDLER *>(this);
            AddRef();
            return S_OK;
        }

        STDMETHODIMP_(ULONG) AddRef() override { return ++m_References; }

        STDMETHODIMP_(ULONG)
        Release() override
        {
            const ULONG Remaining = --m_References;
            if (!Remaining)
                delete this;
            return Remaining;
        }

        STDMETHODIMP
        Invoke(
            wuc::ICoreWindow *Sender,
            wuc::ICoreWindowEventArgs *Args) override;

    private:
        std::atomic<ULONG> m_References{ 1 };
        rt::ComPtr<IWeakReference> m_Owner;
    };

    class AccessibilitySettings final : public rt::Object<AccessibilitySettings, cwabi::IAccessibilitySettings>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.ViewManagement.AccessibilitySettings"; }

        STDMETHODIMP
        get_HighContrast(
            boolean *Value) override
        {
            HIGHCONTRASTW Contrast = { sizeof(Contrast) };

            *Value = FALSE;
            if (!SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(Contrast), &Contrast, 0))
                return LastError();
            *Value = (Contrast.dwFlags & HCF_HIGHCONTRASTON) != 0;
            return S_OK;
        }

        /* NULL when no scheme is chosen */
        STDMETHODIMP
        get_HighContrastScheme(
            HSTRING *Value) override
        {
            HIGHCONTRASTW Contrast = { sizeof(Contrast) };

            *Value = nullptr;
            if (!SystemParametersInfoW(SPI_GETHIGHCONTRAST, 0, &Contrast, 0))
                return LastError();
            if (Contrast.lpszDefaultScheme)
                return WindowsCreateString(Contrast.lpszDefaultScheme, (UINT32)wcslen(Contrast.lpszDefaultScheme), Value);
            return S_OK;
        }

        /* Changes are only seen on a thread with a CoreWindow, whose theme notices drive the event */
        STDMETHODIMP
        add_HighContrastChanged(
            cwabi::IAccessibilitySettingsHandler *Handler,
            EventRegistrationToken *Cookie) override
        {
            std::scoped_lock Lock(m_Lock);

            if (m_Changed.Empty())
            {
                ReadState(m_On, m_Scheme);
                if (!m_Window)
                {
                    const HRESULT Status = HookWindow();
                    if (FAILED(Status))
                        return Status;
                }
            }
            return m_Changed.Add(Handler, Cookie);
        }

        STDMETHODIMP
        remove_HighContrastChanged(
            EventRegistrationToken Cookie) override
        {
            std::scoped_lock Lock(m_Lock);

            const HRESULT Status = m_Changed.Remove(Cookie);
            if (SUCCEEDED(Status) && m_Changed.Empty() && m_Window)
            {
                CwRemoveThemeChanged(m_Window.Get(), m_ThemeToken);
                m_ThemeToken = {};
                m_Window.Reset();
            }
            return Status;
        }

        /* Raises the event when high contrast was switched or its scheme changed */
        void
        OnThemeChanged(VOID)
        {
            bool On;
            rt::String Scheme;
            INT32 Order = 0;

            {
                std::scoped_lock Lock(m_Lock);

                if (m_Changed.Empty() || !ReadState(On, Scheme))
                    return;
                WindowsCompareStringOrdinal(Scheme.Get(), m_Scheme.Get(), &Order);
                if (On == m_On && !Order)
                    return;
                m_On = On;
                m_Scheme = std::move(Scheme);
            }
            m_Changed.Invoke(static_cast<cwabi::IAccessibilitySettings *>(this), nullptr);
        }

    private:
        static
        bool
        ReadState(
            _Out_ bool &On,
            _Out_ rt::String &Scheme)
        {
            HIGHCONTRASTW Contrast = { sizeof(Contrast) };

            On = false;
            if (!SystemParametersInfoW(SPI_GETHIGHCONTRAST, 0, &Contrast, 0))
                return false;
            On = (Contrast.dwFlags & HCF_HIGHCONTRASTON) != 0;
            if (Contrast.lpszDefaultScheme)
                WindowsCreateString(Contrast.lpszDefaultScheme, (UINT32)wcslen(Contrast.lpszDefaultScheme), Scheme.Put());
            return true;
        }

        HRESULT
        HookWindow(VOID)
        {
            rt::ComPtr<wuc::ICoreWindow> Window;
            rt::ComPtr<IWeakReference> Weak;
            HRESULT Status;

            CwGetWindowForThread(Window.Put());
            if (!Window)
                return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);

            Status = GetWeakReference(Weak.Put());
            if (FAILED(Status))
                return Status;

            auto Forwarder = rt::Adopt<CW_THEME_HANDLER>(new (std::nothrow) ThemeForwarder(Weak.Get()));
            if (!Forwarder)
                return E_OUTOFMEMORY;

            Status = CwAddThemeChanged(Window.Get(), Forwarder.Get(), &m_ThemeToken);
            if (SUCCEEDED(Status))
                m_Window = std::move(Window);
            return Status;
        }

        std::mutex m_Lock;
        rt::EventSource<cwabi::IAccessibilitySettingsHandler> m_Changed;
        rt::ComPtr<wuc::ICoreWindow> m_Window;
        EventRegistrationToken m_ThemeToken = {};
        bool m_On = false;
        rt::String m_Scheme;
    };

    STDMETHODIMP
    ThemeForwarder::Invoke(
        wuc::ICoreWindow *Sender,
        wuc::ICoreWindowEventArgs *Args)
    {
        rt::ComPtr<cwabi::IAccessibilitySettings> Settings;

        UNREFERENCED_PARAMETER(Sender);
        UNREFERENCED_PARAMETER(Args);

        if (SUCCEEDED(m_Owner->Resolve(__uuidof(cwabi::IAccessibilitySettings), reinterpret_cast<IInspectable **>(Settings.Put()))) &&
            Settings)
        {
            static_cast<AccessibilitySettings *>(Settings.Get())->OnThemeChanged();
        }
        return S_OK;
    }

    class AccessibilitySettingsFactory final : public rt::ActivationFactory<AccessibilitySettingsFactory>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.ViewManagement.AccessibilitySettings"; }

        STDMETHODIMP
        ActivateInstance(
            IInspectable **Instance) override
        {
            return rt::MakeAs<IInspectable>(new (std::nothrow) AccessibilitySettings(), Instance);
        }
    };

    /* The class has statics only; the setting lives as long as the factory the module keeps */
    class ApplicationViewScalingFactory final
        : public rt::ActivationFactory<ApplicationViewScalingFactory, cwabi::IApplicationViewScalingStatics>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.ViewManagement.ApplicationViewScaling"; }

        STDMETHODIMP
        get_DisableLayoutScaling(
            boolean *Value) override
        {
            *Value = m_Disabled;
            return S_OK;
        }

        STDMETHODIMP
        TrySetDisableLayoutScaling(
            boolean Disable,
            boolean *Success) override
        {
            HMODULE Ntdll = GetModuleHandleW(L"ntdll.dll");
            auto GetFamily = Ntdll ? (PFN_GET_DEVICE_FAMILY)GetProcAddress(Ntdll, "RtlGetDeviceFamilyInfoEnum") : nullptr;
            ULONG Family = 0;

            *Success = FALSE;
            if (GetFamily)
                GetFamily(nullptr, &Family, nullptr);
            if (Family == VM_FAMILY_XBOX)
            {
                *Success = TRUE;
                m_Disabled = Disable;
            }
            return S_OK;
        }

    private:
        boolean m_Disabled = FALSE;
    };
}

HRESULT
CwCreateAccessibilitySettingsFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<AccessibilitySettingsFactory>(Factory);
}

HRESULT
CwCreateApplicationViewScalingFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<ApplicationViewScalingFactory>(Factory);
}
