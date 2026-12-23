/*
 * PROJECT:     ReactOS Windows.UI
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Event arguments of CoreWindow and CoreDispatcher
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.ui.hpp"
#include <rt/keyargs.hpp>

namespace
{
    using rt::input::HandledArgs;
    using rt::input::WindowArgs;

    class CoreWindowEventArgs final : public rt::Object<CoreWindowEventArgs, HandledArgs>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Core.CoreWindowEventArgs"; }
        static bool Agile() noexcept { return false; }
    };

    class WindowActivatedEventArgs final : public WindowArgs<WindowActivatedEventArgs, wuc::IWindowActivatedEventArgs>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Core.WindowActivatedEventArgs"; }

        explicit WindowActivatedEventArgs(
            wuc::CoreWindowActivationState State) noexcept : m_State(State)
        {
            m_Handled = true;
        }

        STDMETHODIMP
        get_WindowActivationState(
            wuc::CoreWindowActivationState *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_State;
            return S_OK;
        }

    private:
        const wuc::CoreWindowActivationState m_State;
    };

    class WindowSizeChangedEventArgs final : public WindowArgs<WindowSizeChangedEventArgs, wuc::IWindowSizeChangedEventArgs>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Core.WindowSizeChangedEventArgs"; }

        explicit WindowSizeChangedEventArgs(
            wf::Size Size) noexcept : m_Size(Size)
        {
            m_Handled = true;
        }

        STDMETHODIMP
        get_Size(
            wf::Size *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Size;
            return S_OK;
        }

    private:
        const wf::Size m_Size;
    };

    class VisibilityChangedEventArgs final : public WindowArgs<VisibilityChangedEventArgs, wuc::IVisibilityChangedEventArgs>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Core.VisibilityChangedEventArgs"; }

        explicit VisibilityChangedEventArgs(
            BOOL Visible) noexcept : m_Visible(Visible != FALSE)
        {
        }

        STDMETHODIMP
        get_Visible(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Visible;
            return S_OK;
        }

    private:
        const bool m_Visible;
    };

    class InputEnabledEventArgs final : public WindowArgs<InputEnabledEventArgs, wuc::IInputEnabledEventArgs>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Core.InputEnabledEventArgs"; }

        explicit InputEnabledEventArgs(
            BOOL Enabled) noexcept : m_Enabled(Enabled != FALSE)
        {
            m_Handled = true;
        }

        STDMETHODIMP
        get_InputEnabled(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Enabled;
            return S_OK;
        }

    private:
        const bool m_Enabled;
    };

    class AutomationProviderRequestedEventArgs final
        : public WindowArgs<AutomationProviderRequestedEventArgs, wuc::IAutomationProviderRequestedEventArgs>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Core.AutomationProviderRequestedEventArgs"; }

        STDMETHODIMP
        get_AutomationProvider(
            IInspectable **Value) override
        {
            return m_Provider.CopyTo(Value);
        }

        STDMETHODIMP
        put_AutomationProvider(
            IInspectable *Value) override
        {
            m_Provider = Value;
            return S_OK;
        }

    private:
        rt::ComPtr<IInspectable> m_Provider;
    };

    class PointerEventArgs final : public WindowArgs<PointerEventArgs, wuc::IPointerEventArgs>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Core.PointerEventArgs"; }

        PointerEventArgs(
            wui::IPointerPoint *Point,
            ws::VirtualKeyModifiers Modifiers) noexcept : m_Point(Point), m_Modifiers(Modifiers)
        {
            m_Handled = true;
        }

        STDMETHODIMP
        get_CurrentPoint(
            wui::IPointerPoint **Value) override
        {
            return m_Point.CopyTo(Value);
        }

        STDMETHODIMP
        get_KeyModifiers(
            ws::VirtualKeyModifiers *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Modifiers;
            return S_OK;
        }

        /* The frames merged into this event, ending with the current one */
        STDMETHODIMP
        GetIntermediatePoints(
            wfc::IVector<wui::PointerPoint *> **Value) override
        {
            if (!Value)
                return E_POINTER;
            wui::IPointerPoint *const Points[] = { m_Point.Get() };
            return CwCreatePointerVector(Points, Value);
        }

    private:
        const rt::ComPtr<wui::IPointerPoint> m_Point;
        const ws::VirtualKeyModifiers m_Modifiers;
    };

    class TouchHitTestingEventArgs final : public WindowArgs<TouchHitTestingEventArgs, wuc::ITouchHitTestingEventArgs>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Core.TouchHitTestingEventArgs"; }

        TouchHitTestingEventArgs(
            wf::Point Point,
            wf::Rect BoundingBox) noexcept : m_Point(Point), m_Box(BoundingBox)
        {
            m_Evaluation.Score = wuc::CoreProximityEvaluationScore_Farthest;
            m_Evaluation.AdjustedPoint = Point;
        }

        STDMETHODIMP
        get_ProximityEvaluation(
            wuc::CoreProximityEvaluation *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Evaluation;
            return S_OK;
        }

        STDMETHODIMP
        put_ProximityEvaluation(
            wuc::CoreProximityEvaluation Value) override
        {
            m_Evaluation = Value;
            return S_OK;
        }

        STDMETHODIMP
        get_Point(
            wf::Point *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Point;
            return S_OK;
        }

        STDMETHODIMP
        get_BoundingBox(
            wf::Rect *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Box;
            return S_OK;
        }

        /* Scores by the distance from the touch point to the nearest point of the rectangle */
        STDMETHODIMP
        EvaluateProximityToRect(
            wf::Rect Box,
            wuc::CoreProximityEvaluation *Result) override
        {
            if (!Result)
                return E_POINTER;
            const FLOAT X = std::clamp(m_Point.X, Box.X, Box.X + Box.Width);
            const FLOAT Y = std::clamp(m_Point.Y, Box.Y, Box.Y + Box.Height);
            Result->AdjustedPoint = { X, Y };
            Result->Score = Score(X, Y);
            return S_OK;
        }

        STDMETHODIMP
        EvaluateProximityToPolygon(
            UINT32 Count,
            wf::Point *Vertices,
            wuc::CoreProximityEvaluation *Result) override
        {
            if (!Result || (Count && !Vertices))
                return E_POINTER;
            Result->Score = wuc::CoreProximityEvaluationScore_Farthest;
            Result->AdjustedPoint = m_Point;
            for (UINT32 Index = 0; Index < Count; Index++)
            {
                const INT32 Candidate = Score(Vertices[Index].X, Vertices[Index].Y);
                if (Candidate < Result->Score)
                {
                    Result->Score = Candidate;
                    Result->AdjustedPoint = Vertices[Index];
                }
            }
            return S_OK;
        }

    private:
        INT32
        Score(
            FLOAT X,
            FLOAT Y) const noexcept
        {
            const FLOAT DeltaX = X - m_Point.X;
            const FLOAT DeltaY = Y - m_Point.Y;
            return (INT32)(DeltaX * DeltaX + DeltaY * DeltaY);
        }

        const wf::Point m_Point;
        const wf::Rect m_Box;
        wuc::CoreProximityEvaluation m_Evaluation;
    };

    /* Answers only while its handler runs, from the queue state at the time of the call */
    class IdleDispatchedHandlerArgs final : public rt::Object<IdleDispatchedHandlerArgs, wuc::IIdleDispatchedHandlerArgs>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Core.IdleDispatchedHandlerArgs"; }
        static bool Agile() noexcept { return false; }

        void Expire() noexcept { m_Valid = false; }

        STDMETHODIMP
        get_IsDispatcherIdle(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = FALSE;
            if (!m_Valid)
            {
                RoOriginateError(E_UNEXPECTED, nullptr);
                return E_UNEXPECTED;
            }
            *Value = GetQueueStatus(QS_ALLINPUT) == 0;
            return S_OK;
        }

    private:
        bool m_Valid = true;
    };
}

HRESULT
CwCreateCoreWindowEventArgs(
    _Outptr_ wuc::ICoreWindowEventArgs **Args) noexcept
{
    return rt::MakeAs<wuc::ICoreWindowEventArgs>(new (std::nothrow) CoreWindowEventArgs(), Args);
}

HRESULT
CwCreateWindowActivatedEventArgs(
    _In_ wuc::CoreWindowActivationState State,
    _Outptr_ wuc::IWindowActivatedEventArgs **Args) noexcept
{
    return rt::MakeAs<wuc::IWindowActivatedEventArgs>(new (std::nothrow) WindowActivatedEventArgs(State), Args);
}

HRESULT
CwCreateWindowSizeChangedEventArgs(
    _In_ wf::Size Size,
    _Outptr_ wuc::IWindowSizeChangedEventArgs **Args) noexcept
{
    return rt::MakeAs<wuc::IWindowSizeChangedEventArgs>(new (std::nothrow) WindowSizeChangedEventArgs(Size), Args);
}

HRESULT
CwCreateVisibilityChangedEventArgs(
    _In_ BOOL Visible,
    _Outptr_ wuc::IVisibilityChangedEventArgs **Args) noexcept
{
    return rt::MakeAs<wuc::IVisibilityChangedEventArgs>(new (std::nothrow) VisibilityChangedEventArgs(Visible), Args);
}

HRESULT
CwCreateInputEnabledEventArgs(
    _In_ BOOL Enabled,
    _Outptr_ wuc::IInputEnabledEventArgs **Args) noexcept
{
    return rt::MakeAs<wuc::IInputEnabledEventArgs>(new (std::nothrow) InputEnabledEventArgs(Enabled), Args);
}

HRESULT
CwCreateAutomationProviderRequestedEventArgs(
    _Outptr_ wuc::IAutomationProviderRequestedEventArgs **Args) noexcept
{
    return rt::MakeAs<wuc::IAutomationProviderRequestedEventArgs>(new (std::nothrow) AutomationProviderRequestedEventArgs(), Args);
}

/* KeyUp always reports one repeat and a released key that was down */
HRESULT
CwCreateKeyEventArgs(
    _In_ UINT32 VirtualKey,
    _In_ LPARAM KeyData,
    _In_ BOOL System,
    _Outptr_ wuc::IKeyEventArgs **Args) noexcept
{
    return rt::MakeAs<wuc::IKeyEventArgs>(new (std::nothrow) rt::input::KeyEventArgs(VirtualKey, KeyData, System), Args);
}

HRESULT
CwCreateCharacterReceivedEventArgs(
    _In_ UINT32 KeyCode,
    _In_ LPARAM KeyData,
    _Outptr_ wuc::ICharacterReceivedEventArgs **Args) noexcept
{
    return rt::MakeAs<wuc::ICharacterReceivedEventArgs>(new (std::nothrow) rt::input::CharacterReceivedEventArgs(KeyCode, KeyData), Args);
}

HRESULT
CwCreateAcceleratorKeyEventArgs(
    _In_ const MSG &Message,
    _Outptr_ wuc::IAcceleratorKeyEventArgs **Args) noexcept
{
    return rt::MakeAs<wuc::IAcceleratorKeyEventArgs>(new (std::nothrow) rt::input::AcceleratorKeyEventArgs(Message), Args);
}

HRESULT
CwCreatePointerEventArgs(
    _In_ wui::IPointerPoint *Point,
    _In_ ws::VirtualKeyModifiers Modifiers,
    _Outptr_ wuc::IPointerEventArgs **Args) noexcept
{
    return rt::MakeAs<wuc::IPointerEventArgs>(new (std::nothrow) PointerEventArgs(Point, Modifiers), Args);
}

HRESULT
CwCreateTouchHitTestingEventArgs(
    _In_ wf::Point Point,
    _In_ wf::Rect BoundingBox,
    _Outptr_ wuc::ITouchHitTestingEventArgs **Args) noexcept
{
    return rt::MakeAs<wuc::ITouchHitTestingEventArgs>(new (std::nothrow) TouchHitTestingEventArgs(Point, BoundingBox), Args);
}

HRESULT
CwCreateIdleDispatchedHandlerArgs(
    _Outptr_ wuc::IIdleDispatchedHandlerArgs **Args) noexcept
{
    return rt::MakeAs<wuc::IIdleDispatchedHandlerArgs>(new (std::nothrow) IdleDispatchedHandlerArgs(), Args);
}

void
CwExpireIdleArgs(
    _In_ wuc::IIdleDispatchedHandlerArgs *Args) noexcept
{
    static_cast<IdleDispatchedHandlerArgs *>(Args)->Expire();
}

BOOL
CwArgsHandled(
    _In_ IUnknown *Args) noexcept
{
    rt::ComPtr<wuc::ICoreWindowEventArgs> Common;
    boolean Handled = FALSE;

    if (SUCCEEDED(Args->QueryInterface(__uuidof(wuc::ICoreWindowEventArgs), Common.PutVoid())))
        Common->get_Handled(&Handled);
    return Handled != FALSE;
}

ws::VirtualKeyModifiers
CwKeyModifiers(VOID) noexcept
{
    UINT32 Modifiers = ws::VirtualKeyModifiers_None;

    if (GetKeyState(VK_CONTROL) < 0)
        Modifiers |= ws::VirtualKeyModifiers_Control;
    if (GetKeyState(VK_MENU) < 0)
        Modifiers |= ws::VirtualKeyModifiers_Menu;
    if (GetKeyState(VK_SHIFT) < 0)
        Modifiers |= ws::VirtualKeyModifiers_Shift;
    if (GetKeyState(VK_LWIN) < 0 || GetKeyState(VK_RWIN) < 0)
        Modifiers |= ws::VirtualKeyModifiers_Windows;
    return (ws::VirtualKeyModifiers)Modifiers;
}
