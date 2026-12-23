/*
 * PROJECT:     ReactOS Windows.UI
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.UI.ViewManagement.UISettings, the user's interface settings for apps
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.ui.hpp"

#ifndef SPI_GETMESSAGEDURATION
#define SPI_GETMESSAGEDURATION 0x2016
#endif

#ifndef SPI_GETCARETBROWSING
#define SPI_GETCARETBROWSING 0x104C
#endif

/* Windows.UI.ViewManagement.UIColorType */
enum
{
    UiColorBackground,
    UiColorForeground,
    UiColorAccentDark3,
    UiColorAccentDark2,
    UiColorAccentDark1,
    UiColorAccent,
    UiColorAccentLight1,
    UiColorAccentLight2,
    UiColorAccentLight3,
    UiColorComplement
};

/* DEVICEFAMILYINFOENUM values that count as a desktop */
#define UI_FAMILY_DESKTOP 3
#define UI_FAMILY_TEAM 6
#define UI_FAMILY_SERVER 9

typedef VOID (NTAPI *PFN_GET_DEVICE_FAMILY)(PULONGLONG, PULONG, PULONG);
typedef BOOLEAN (NTAPI *PFN_IS_MULTI_SESSION_SKU)(VOID);

using cwabi::CW_COLOR;

namespace
{
    const wchar_t AccessibilityKey[] = L"Software\\Microsoft\\Accessibility";
    const wchar_t PersonalizeKey[] = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize";

    HRESULT
    LastError(VOID)
    {
        const DWORD Error = GetLastError();
        return Error ? HRESULT_FROM_WIN32(Error) : S_OK;
    }

    /*
     * Desktop, server and multi-session team editions take their settings from user32;
     * the other families keep them in the accessibility key. Without the family query
     * this is a desktop.
     */
    bool
    IsDesktopFamily(VOID)
    {
        HMODULE Ntdll = GetModuleHandleW(L"ntdll.dll");
        auto GetFamily = Ntdll ? (PFN_GET_DEVICE_FAMILY)GetProcAddress(Ntdll, "RtlGetDeviceFamilyInfoEnum") : nullptr;
        auto IsMultiSession = Ntdll ? (PFN_IS_MULTI_SESSION_SKU)GetProcAddress(Ntdll, "RtlIsMultiSessionSku") : nullptr;
        ULONG Family = 0;

        if (!GetFamily)
            return true;
        GetFamily(nullptr, &Family, nullptr);
        if (Family == UI_FAMILY_DESKTOP || Family == UI_FAMILY_SERVER)
            return true;
        return Family == UI_FAMILY_TEAM && IsMultiSession && IsMultiSession();
    }

    /*
     * Reads a DWORD from a key that may be missing. A missing key or value leaves Value
     * alone and succeeds; other failures are returned.
     */
    HRESULT
    ReadDword(
        _In_ HKEY Root,
        _In_ PCWSTR SubKey,
        _In_ PCWSTR Name,
        _Inout_ DWORD *Value)
    {
        HKEY Key;
        DWORD Data = 0, Size = sizeof(Data);
        LSTATUS Error;

        if (RegOpenKeyExW(Root, SubKey, 0, KEY_READ, &Key) != ERROR_SUCCESS)
            return S_OK;
        Error = RegGetValueW(Key, nullptr, Name, RRF_RT_REG_DWORD, nullptr, &Data, &Size);
        RegCloseKey(Key);
        if (Error == ERROR_SUCCESS)
            *Value = Data;
        else if (Error != ERROR_FILE_NOT_FOUND)
            return HRESULT_FROM_WIN32(Error);
        return S_OK;
    }

    HRESULT
    ReadAnimationsEnabled(
        _Out_ boolean *Value)
    {
        *Value = FALSE;
        if (IsDesktopFamily())
        {
            BOOL Enabled = FALSE;
            if (!SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &Enabled, 0))
                return LastError();
            *Value = Enabled != FALSE;
            return S_OK;
        }

        DWORD Enabled = TRUE;
        const HRESULT Status = ReadDword(HKEY_CURRENT_USER, AccessibilityKey, L"EnableAnimations", &Enabled);
        if (SUCCEEDED(Status))
            *Value = Enabled != 0;
        return Status;
    }

    HRESULT
    ReadMessageDuration(
        _Out_ UINT32 *Value)
    {
        *Value = 0;
        if (IsDesktopFamily())
        {
            ULONG Seconds = 0;
            if (!SystemParametersInfoW(SPI_GETMESSAGEDURATION, 0, &Seconds, 0))
                return LastError();
            *Value = Seconds;
            return S_OK;
        }

        DWORD Seconds = 5;
        const HRESULT Status = ReadDword(HKEY_CURRENT_USER, AccessibilityKey, L"MessageDuration", &Seconds);
        if (SUCCEEDED(Status))
            *Value = Seconds;
        return Status;
    }

    /* Scroll bars hide themselves unless the user asked to always show them */
    HRESULT
    ReadAutoHideScrollBars(
        _Out_ boolean *Value)
    {
        DWORD Dynamic = TRUE;
        HRESULT Status;

        *Value = FALSE;
        if (IsDesktopFamily())
            Status = ReadDword(HKEY_CURRENT_USER, L"Control Panel\\Accessibility", L"DynamicScrollbars", &Dynamic);
        else
            Status = ReadDword(HKEY_CURRENT_USER, AccessibilityKey, L"DynamicScrollbars", &Dynamic);
        if (SUCCEEDED(Status))
            *Value = Dynamic != 0;
        return Status;
    }

    /* The percentage is held between 100 and 225 */
    HRESULT
    ReadTextScaleFactor(
        _Out_ DOUBLE *Value)
    {
        DWORD Percent = 100;
        HRESULT Status;

        *Value = 0.0;
        Status = ReadDword(HKEY_CURRENT_USER, AccessibilityKey, L"TextScaleFactor", &Percent);
        if (FAILED(Status))
            return Status;
        Percent = std::clamp<DWORD>(Percent, 100, 225);
        *Value = Percent / 100.0;
        return S_OK;
    }

    /* Transparency is what the personalization page calls advanced effects */
    void
    ReadAdvancedEffects(
        _Out_ boolean *Value)
    {
        HKEY Key;
        DWORD Data = 0, Size = sizeof(Data);

        *Value = FALSE;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, PersonalizeKey, 0, KEY_QUERY_VALUE, &Key) != ERROR_SUCCESS)
            return;
        if (RegQueryValueExW(Key, L"EnableTransparency", nullptr, nullptr, (LPBYTE)&Data, &Size) == ERROR_SUCCESS)
            *Value = Data != 0;
        RegCloseKey(Key);
    }

    CW_COLOR
    ColorFromColorref(
        _In_ COLORREF Color)
    {
        return CW_COLOR{ 0xFF, GetRValue(Color), GetGValue(Color), GetBValue(Color) };
    }

    /* Moves a color toward another; Amount is out of 256 */
    CW_COLOR
    Blend(
        _In_ CW_COLOR From,
        _In_ CW_COLOR To,
        _In_ LONG Amount)
    {
        CW_COLOR Result;

        Result.A = 0xFF;
        Result.R = (BYTE)(From.R + ((To.R - From.R) * Amount) / 256);
        Result.G = (BYTE)(From.G + ((To.G - From.G) * Amount) / 256);
        Result.B = (BYTE)(From.B + ((To.B - From.B) * Amount) / 256);
        return Result;
    }

    bool
    AppsUseDarkTheme(VOID)
    {
        DWORD Light = TRUE;

        ReadDword(HKEY_CURRENT_USER, PersonalizeKey, L"AppsUseLightTheme", &Light);
        return !Light;
    }

    /*
     * The accent and its shades. Explorer keeps them in AccentPalette, lightest first, as red,
     * green, blue and a spare byte; without it the shades are made from the DWM accent or the
     * selection color.
     */
    CW_COLOR
    AccentColor(
        _In_ INT32 Type)
    {
        static const CW_COLOR White = { 0xFF, 0xFF, 0xFF, 0xFF }, Black = { 0xFF, 0, 0, 0 };
        BYTE Palette[32];
        DWORD Size = sizeof(Palette), Accent = 0;
        CW_COLOR Base;

        if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Accent",
                         L"AccentPalette", RRF_RT_REG_BINARY, nullptr, Palette, &Size) == ERROR_SUCCESS &&
            Size == sizeof(Palette))
        {
            const ULONG Index = (ULONG)(UiColorAccentLight3 - Type) * 4;
            return CW_COLOR{ 0xFF, Palette[Index], Palette[Index + 1], Palette[Index + 2] };
        }

        /* AccentColor is ABGR */
        Size = sizeof(Accent);
        if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\DWM", L"AccentColor", RRF_RT_REG_DWORD,
                         nullptr, &Accent, &Size) == ERROR_SUCCESS)
            Base = ColorFromColorref(Accent & 0x00FFFFFF);
        else
            Base = ColorFromColorref(GetSysColor(COLOR_HIGHLIGHT));

        switch (Type)
        {
            case UiColorAccentDark3:
                return Blend(Base, Black, 192);
            case UiColorAccentDark2:
                return Blend(Base, Black, 128);
            case UiColorAccentDark1:
                return Blend(Base, Black, 64);
            case UiColorAccentLight1:
                return Blend(Base, White, 64);
            case UiColorAccentLight2:
                return Blend(Base, White, 128);
            case UiColorAccentLight3:
                return Blend(Base, White, 192);
            default:
                return Base;
        }
    }

    /* The event arguments carry nothing but their type */
    template <class Interface>
    class ChangedEventArgs final : public rt::Object<ChangedEventArgs<Interface>, Interface>
    {
    public:
        explicit ChangedEventArgs(
            _In_ const wchar_t *Name) noexcept : m_Name(Name)
        {
        }

        STDMETHODIMP
        GetRuntimeClassName(
            HSTRING *ClassName) override
        {
            return rt::MakeString(m_Name, ClassName);
        }

        static const wchar_t *ClassName() { return L""; }

    private:
        const wchar_t *const m_Name;
    };

    template <class Interface>
    HRESULT
    MakeChangedArgs(
        _In_ const wchar_t *Name,
        _Outptr_ Interface **Args) noexcept
    {
        return rt::MakeAs<Interface>(new (std::nothrow) ChangedEventArgs<Interface>(Name), Args);
    }

    /* The values the setting events compare against, taken when the first such handler arrives */
    struct SETTINGS_CACHE
    {
        bool Valid;
        DOUBLE TextScaleFactor;
        boolean AutoHideScrollBars;
        boolean AnimationsEnabled;
        UINT32 MessageDuration;
    };

    class UISettings final
        : public rt::Object<UISettings, cwabi::IUISettings, cwabi::IUISettings2, cwabi::IUISettings3, cwabi::IUISettings4,
                            cwabi::IUISettings5, cwabi::IUISettings6>,
          public CwSettingsListener
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.ViewManagement.UISettings"; }
        static constexpr ULONG WeakReferenceSlot = 1;

        ~UISettings()
        {
            if (m_UserCookie)
                CwUnwatchSettings(m_UserCookie);
            if (m_ThemeCookie)
                CwUnwatchSettings(m_ThemeCookie);
        }

        /* IUISettings */
        STDMETHODIMP
        get_HandPreference(
            INT32 *Value) override
        {
            BOOL RightAligned = FALSE;

            if (!SystemParametersInfoW(SPI_GETMENUDROPALIGNMENT, 0, &RightAligned, 0))
                return LastError();
            *Value = RightAligned != FALSE;
            return S_OK;
        }

        STDMETHODIMP
        get_CursorSize(
            wf::Size *Value) override
        {
            return MetricSize(SM_CXCURSOR, SM_CYCURSOR, Value);
        }

        STDMETHODIMP
        get_ScrollBarSize(
            wf::Size *Value) override
        {
            return MetricSize(SM_CYHSCROLL, SM_CXVSCROLL, Value);
        }

        STDMETHODIMP
        get_ScrollBarArrowSize(
            wf::Size *Value) override
        {
            return MetricSize(SM_CXHSCROLL, SM_CYVSCROLL, Value);
        }

        STDMETHODIMP
        get_ScrollBarThumbBoxSize(
            wf::Size *Value) override
        {
            return MetricSize(SM_CXHTHUMB, SM_CYVTHUMB, Value);
        }

        STDMETHODIMP
        get_MessageDuration(
            UINT32 *Value) override
        {
            return ReadMessageDuration(Value);
        }

        STDMETHODIMP
        get_AnimationsEnabled(
            boolean *Value) override
        {
            return ReadAnimationsEnabled(Value);
        }

        STDMETHODIMP
        get_CaretBrowsingEnabled(
            boolean *Value) override
        {
            BOOL Enabled = FALSE;

            if (!SystemParametersInfoW(SPI_GETCARETBROWSING, 0, &Enabled, 0))
            {
                *Value = FALSE;
                return LastError();
            }
            *Value = Enabled != FALSE;
            return S_OK;
        }

        STDMETHODIMP
        get_CaretBlinkRate(
            UINT32 *Value) override
        {
            *Value = GetCaretBlinkTime();
            return S_OK;
        }

        STDMETHODIMP
        get_CaretWidth(
            UINT32 *Value) override
        {
            return ReadParameter(SPI_GETCARETWIDTH, Value);
        }

        STDMETHODIMP
        get_DoubleClickTime(
            UINT32 *Value) override
        {
            *Value = GetDoubleClickTime();
            return S_OK;
        }

        STDMETHODIMP
        get_MouseHoverTime(
            UINT32 *Value) override
        {
            return ReadParameter(SPI_GETMOUSEHOVERTIME, Value);
        }

        /* The element types are system colors in the order of the enumeration; others are all zero */
        STDMETHODIMP
        UIElementColor(
            INT32 Element,
            CW_COLOR *Value) override
        {
            static const INT SystemColors[] = {
                COLOR_ACTIVECAPTION, COLOR_BACKGROUND, COLOR_BTNFACE, COLOR_BTNTEXT, COLOR_CAPTIONTEXT,
                COLOR_GRAYTEXT, COLOR_HIGHLIGHT, COLOR_HIGHLIGHTTEXT, COLOR_HOTLIGHT, COLOR_INACTIVECAPTION,
                COLOR_INACTIVECAPTIONTEXT, COLOR_WINDOW, COLOR_WINDOWTEXT
            };

            if (Element >= 0 && Element < (INT32)ARRAYSIZE(SystemColors))
                *Value = ColorFromColorref(GetSysColor(SystemColors[Element]));
            else
                ZeroMemory(Value, sizeof(*Value));
            return S_OK;
        }

        /* IUISettings2 */
        STDMETHODIMP
        get_TextScaleFactor(
            DOUBLE *Value) override
        {
            return ReadTextScaleFactor(Value);
        }

        STDMETHODIMP
        add_TextScaleFactorChanged(
            cwabi::IUISettingsHandler *Handler,
            EventRegistrationToken *Cookie) override
        {
            *Cookie = {};
            WatchUserSettings();
            return m_TextScaleFactorChanged.Add(Handler, Cookie);
        }

        STDMETHODIMP
        remove_TextScaleFactorChanged(
            EventRegistrationToken Cookie) override
        {
            return m_TextScaleFactorChanged.Remove(Cookie);
        }

        /* IUISettings3 */
        STDMETHODIMP
        GetColorValue(
            INT32 Type,
            CW_COLOR *Value) override
        {
            static const CW_COLOR White = { 0xFF, 0xFF, 0xFF, 0xFF }, Black = { 0xFF, 0, 0, 0 };

            ZeroMemory(Value, sizeof(*Value));
            switch (Type)
            {
                case UiColorBackground:
                    *Value = AppsUseDarkTheme() ? Black : White;
                    return S_OK;
                case UiColorForeground:
                    *Value = AppsUseDarkTheme() ? White : Black;
                    return S_OK;
                case UiColorAccentDark3:
                case UiColorAccentDark2:
                case UiColorAccentDark1:
                case UiColorAccent:
                case UiColorAccentLight1:
                case UiColorAccentLight2:
                case UiColorAccentLight3:
                    *Value = AccentColor(Type);
                    return S_OK;
                case UiColorComplement:
                    /* Windows gives no complement, all four bytes stay zero */
                    return S_OK;
                default:
                    return E_INVALIDARG;
            }
        }

        STDMETHODIMP
        add_ColorValuesChanged(
            cwabi::IUISettingsHandler *Handler,
            EventRegistrationToken *Cookie) override
        {
            return AddThemeHandler(m_ColorValuesChanged, Handler, Cookie);
        }

        STDMETHODIMP
        remove_ColorValuesChanged(
            EventRegistrationToken Cookie) override
        {
            return RemoveThemeHandler(m_ColorValuesChanged, Cookie);
        }

        /* IUISettings4 */
        STDMETHODIMP
        get_AdvancedEffectsEnabled(
            boolean *Value) override
        {
            ReadAdvancedEffects(Value);
            return S_OK;
        }

        STDMETHODIMP
        add_AdvancedEffectsEnabledChanged(
            cwabi::IUISettingsHandler *Handler,
            EventRegistrationToken *Cookie) override
        {
            return AddThemeHandler(m_AdvancedEffectsChanged, Handler, Cookie);
        }

        STDMETHODIMP
        remove_AdvancedEffectsEnabledChanged(
            EventRegistrationToken Cookie) override
        {
            return RemoveThemeHandler(m_AdvancedEffectsChanged, Cookie);
        }

        /* IUISettings5 */
        STDMETHODIMP
        get_AutoHideScrollBars(
            boolean *Value) override
        {
            return ReadAutoHideScrollBars(Value);
        }

        STDMETHODIMP
        add_AutoHideScrollBarsChanged(
            cwabi::IAutoHideScrollBarsHandler *Handler,
            EventRegistrationToken *Token) override
        {
            *Token = {};
            WatchUserSettings();
            return m_AutoHideScrollBarsChanged.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_AutoHideScrollBarsChanged(
            EventRegistrationToken Token) override
        {
            return m_AutoHideScrollBarsChanged.Remove(Token);
        }

        /* IUISettings6 */
        STDMETHODIMP
        add_AnimationsEnabledChanged(
            cwabi::IAnimationsEnabledHandler *Handler,
            EventRegistrationToken *Token) override
        {
            *Token = {};
            WatchUserSettings();
            return m_AnimationsEnabledChanged.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_AnimationsEnabledChanged(
            EventRegistrationToken Token) override
        {
            return m_AnimationsEnabledChanged.Remove(Token);
        }

        STDMETHODIMP
        add_MessageDurationChanged(
            cwabi::IMessageDurationHandler *Handler,
            EventRegistrationToken *Token) override
        {
            *Token = {};
            WatchUserSettings();
            return m_MessageDurationChanged.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_MessageDurationChanged(
            EventRegistrationToken Token) override
        {
            return m_MessageDurationChanged.Remove(Token);
        }

        /* CwSettingsListener, on the watcher thread */
        void
        OnSettingsChanged(
            ULONG Groups) noexcept override
        {
            if (Groups & CwSettingsUser)
                CompareUserSettings();
            if (Groups & CwSettingsTheme)
            {
                m_ColorValuesChanged.Invoke(static_cast<cwabi::IUISettings *>(this), nullptr);
                m_AdvancedEffectsChanged.Invoke(static_cast<cwabi::IUISettings *>(this), nullptr);
            }
        }

    private:
        static
        HRESULT
        MetricSize(
            _In_ INT XMetric,
            _In_ INT YMetric,
            _Out_ wf::Size *Value)
        {
            Value->Width = 0;
            Value->Height = 0;

            const INT Width = GetSystemMetrics(XMetric);
            const INT Height = Width ? GetSystemMetrics(YMetric) : 0;
            if (!Width || !Height)
                return LastError();
            Value->Width = (FLOAT)Width;
            Value->Height = (FLOAT)Height;
            return S_OK;
        }

        static
        HRESULT
        ReadParameter(
            _In_ UINT Action,
            _Out_ UINT32 *Value)
        {
            if (!SystemParametersInfoW(Action, 0, Value, 0))
            {
                *Value = 0;
                return LastError();
            }
            return S_OK;
        }

        HRESULT
        Register(
            _In_ ULONG Group,
            _Out_ ULONG_PTR *Cookie)
        {
            rt::ComPtr<IWeakReference> Weak;

            HRESULT Status = GetWeakReference(Weak.Put());
            if (SUCCEEDED(Status))
                Status = CwWatchSettings(Weak.Get(), this, Group, Cookie);
            return Status;
        }

        /* The setting events share one watch, kept for the life of the object; failing to start it is not fatal */
        void
        WatchUserSettings(VOID)
        {
            std::scoped_lock Lock(m_WatchLock);

            if (m_UserCookie || FAILED(Register(CwSettingsUser, &m_UserCookie)))
                return;
            TakeSnapshot(m_Cache);
        }

        void
        TakeSnapshot(
            _Out_ SETTINGS_CACHE &Cache)
        {
            Cache = {};
            ReadTextScaleFactor(&Cache.TextScaleFactor);
            ReadAutoHideScrollBars(&Cache.AutoHideScrollBars);
            ReadAnimationsEnabled(&Cache.AnimationsEnabled);
            ReadMessageDuration(&Cache.MessageDuration);
            Cache.Valid = true;
        }

        /* Raises the event of every value that moved since the last look */
        void
        CompareUserSettings(VOID)
        {
            SETTINGS_CACHE Old, Now;

            TakeSnapshot(Now);
            {
                std::scoped_lock Lock(m_WatchLock);
                Old = m_Cache;
                m_Cache = Now;
            }

            cwabi::IUISettings *Sender = static_cast<cwabi::IUISettings *>(this);

            if (!Old.Valid || Old.TextScaleFactor != Now.TextScaleFactor)
                m_TextScaleFactorChanged.Invoke(Sender, nullptr);

            if (!Old.Valid || Old.AutoHideScrollBars != Now.AutoHideScrollBars)
            {
                rt::ComPtr<cwabi::IUISettingsAutoHideScrollBarsChangedEventArgs> Args;
                if (SUCCEEDED(MakeChangedArgs(L"Windows.UI.ViewManagement.UISettingsAutoHideScrollBarsChangedEventArgs", Args.Put())))
                    m_AutoHideScrollBarsChanged.Invoke(Sender, Args.Get());
            }

            if (!Old.Valid || Old.AnimationsEnabled != Now.AnimationsEnabled)
            {
                rt::ComPtr<cwabi::IUISettingsAnimationsEnabledChangedEventArgs> Args;
                if (SUCCEEDED(MakeChangedArgs(L"Windows.UI.ViewManagement.UISettingsAnimationsEnabledChangedEventArgs", Args.Put())))
                    m_AnimationsEnabledChanged.Invoke(Sender, Args.Get());
            }

            if (!Old.Valid || Old.MessageDuration != Now.MessageDuration)
            {
                rt::ComPtr<cwabi::IUISettingsMessageDurationChangedEventArgs> Args;
                if (SUCCEEDED(MakeChangedArgs(L"Windows.UI.ViewManagement.UISettingsMessageDurationChangedEventArgs", Args.Put())))
                    m_MessageDurationChanged.Invoke(Sender, Args.Get());
            }
        }

        /* Color and effects handlers share a theme watch that lasts while either has a handler */
        HRESULT
        AddThemeHandler(
            _Inout_ rt::EventSource<cwabi::IUISettingsHandler> &Event,
            _In_ cwabi::IUISettingsHandler *Handler,
            _Out_ EventRegistrationToken *Cookie)
        {
            std::scoped_lock Lock(m_WatchLock);

            *Cookie = {};
            if (!m_ThemeCookie)
            {
                const HRESULT Status = Register(CwSettingsTheme, &m_ThemeCookie);
                if (FAILED(Status))
                    return Status;
            }

            const HRESULT Status = Event.Add(Handler, Cookie);
            if (FAILED(Status))
                DropThemeWatch();
            return Status;
        }

        HRESULT
        RemoveThemeHandler(
            _Inout_ rt::EventSource<cwabi::IUISettingsHandler> &Event,
            _In_ EventRegistrationToken Cookie)
        {
            std::scoped_lock Lock(m_WatchLock);

            const HRESULT Status = Event.Remove(Cookie);
            DropThemeWatch();
            return Status;
        }

        void
        DropThemeWatch(VOID)
        {
            if (m_ThemeCookie && m_ColorValuesChanged.Empty() && m_AdvancedEffectsChanged.Empty())
            {
                CwUnwatchSettings(m_ThemeCookie);
                m_ThemeCookie = 0;
            }
        }

        std::mutex m_WatchLock;
        ULONG_PTR m_UserCookie = 0;
        ULONG_PTR m_ThemeCookie = 0;
        SETTINGS_CACHE m_Cache = {};

        rt::EventSource<cwabi::IUISettingsHandler> m_TextScaleFactorChanged;
        rt::EventSource<cwabi::IUISettingsHandler> m_ColorValuesChanged;
        rt::EventSource<cwabi::IUISettingsHandler> m_AdvancedEffectsChanged;
        rt::EventSource<cwabi::IAutoHideScrollBarsHandler> m_AutoHideScrollBarsChanged;
        rt::EventSource<cwabi::IAnimationsEnabledHandler> m_AnimationsEnabledChanged;
        rt::EventSource<cwabi::IMessageDurationHandler> m_MessageDurationChanged;
    };

    class UISettingsFactory final : public rt::ActivationFactory<UISettingsFactory>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.ViewManagement.UISettings"; }

        STDMETHODIMP
        ActivateInstance(
            IInspectable **Instance) override
        {
            return rt::MakeAs<IInspectable>(new (std::nothrow) UISettings(), Instance);
        }
    };
}

HRESULT
CwCreateUISettingsFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<UISettingsFactory>(Factory);
}
