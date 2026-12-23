/*
 * PROJECT:     ReactOS Windows.UI.Xaml.Phone
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Calendar, formatter and flyout plumbing shared by the date and time pickers
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "phone.hpp"

namespace phone
{
    HRESULT
    GetCalendarLanguages(
        _Out_ rt::ComPtr<wfc::IIterable<HSTRING>> &Languages)
    {
        rt::ComPtr<wg::ICalendar> Default;
        HRESULT Status = Activate(L"Windows.Globalization.Calendar", Default);
        if (FAILED(Status))
            return Status;

        rt::ComPtr<wfc::IVectorView<HSTRING>> View;
        Status = Default->get_Languages(View.Put());
        return FAILED(Status) ? Status : View.As(Languages);
    }

    HRESULT
    CreateClockCalendar(
        _In_opt_ HSTRING CalendarSystem,
        _In_opt_ HSTRING Clock,
        _Out_ rt::ComPtr<wg::ICalendar> &Calendar)
    {
        rt::ComPtr<wfc::IIterable<HSTRING>> Languages;
        HRESULT Status = GetCalendarLanguages(Languages);
        if (FAILED(Status))
            return Status;

        rt::ComPtr<wg::ICalendarFactory> Factory;
        Status = GetStatics(L"Windows.Globalization.Calendar", Factory);
        if (FAILED(Status))
            return Status;
        return Factory->CreateCalendar(Languages.Get(), CalendarSystem, Clock, Calendar.Put());
    }

    HRESULT
    CreateUserCalendar(
        _In_opt_ HSTRING CalendarSystem,
        _Out_ rt::ComPtr<wg::ICalendar> &Calendar)
    {
        rt::ComPtr<wg::ICalendar> Default;
        HRESULT Status = Activate(L"Windows.Globalization.Calendar", Default);
        if (FAILED(Status))
            return Status;

        rt::String Clock;
        Status = Default->GetClock(Clock.Put());
        return FAILED(Status) ? Status : CreateClockCalendar(CalendarSystem, Clock.Get(), Calendar);
    }

    HRESULT
    CreateContextFormatter(
        _In_ HSTRING Template,
        _In_opt_ HSTRING CalendarOverride,
        _In_opt_ HSTRING ClockOverride,
        _Out_ rt::ComPtr<wgd::IDateTimeFormatter> &Formatter)
    {
        rt::ComPtr<wgd::IDateTimeFormatterFactory> Factory;
        HRESULT Status = GetStatics(L"Windows.Globalization.DateTimeFormatting.DateTimeFormatter", Factory);
        if (FAILED(Status))
            return Status;

        rt::ComPtr<wgd::IDateTimeFormatter> Resolved;
        Status = Factory->CreateDateTimeFormatter(Template, Resolved.Put());
        if (FAILED(Status))
            return Status;

        rt::String Region;
        rt::String CalendarName;
        rt::String ClockName;
        rt::ComPtr<wfc::IVectorView<HSTRING>> LanguageView;
        rt::ComPtr<wfc::IIterable<HSTRING>> Languages;
        Status = Resolved->get_GeographicRegion(Region.Put());
        if (SUCCEEDED(Status))
            Status = Resolved->get_Languages(LanguageView.Put());
        if (SUCCEEDED(Status) && !CalendarOverride)
            Status = Resolved->get_Calendar(CalendarName.Put());
        if (SUCCEEDED(Status) && !ClockOverride)
            Status = Resolved->get_Clock(ClockName.Put());
        if (SUCCEEDED(Status))
            Status = LanguageView.As(Languages);
        if (FAILED(Status))
            return Status;

        return Factory->CreateDateTimeFormatterContext(Template,
                                                       Languages.Get(),
                                                       Region.Get(),
                                                       CalendarOverride ? CalendarOverride : CalendarName.Get(),
                                                       ClockOverride ? ClockOverride : ClockName.Get(),
                                                       Formatter.Put());
    }

    HRESULT
    DateTimeFlyoutChrome::FitPresenter(
        _In_ wux::IFrameworkElement *Target,
        _In_ IInspectable *Presenter)
    {
        rt::ComPtr<wux::IFrameworkElement> PresenterElement;
        HRESULT Status = Presenter->QueryInterface(__uuidof(wux::IFrameworkElement), PresenterElement.PutVoid());
        if (FAILED(Status))
            return Status;

        DOUBLE Width = 0.0;
        Status = Target->get_ActualWidth(&Width);
        if (SUCCEEDED(Status))
            Status = PresenterElement->put_Width(Width);
        if (SUCCEEDED(Status))
            Status = PresenterElement->put_MinWidth(Width);
        return Status;
    }

    HRESULT
    DateTimeFlyoutChrome::Open(
        _In_ wuxcp::IFlyoutBase *Flyout,
        _In_opt_ wux::IFrameworkElement *Target,
        _In_ IInspectable *Presenter,
        _In_ ConfirmFunction Confirm)
    {
        m_Flyout = Flyout;
        m_Confirm = std::move(Confirm);

        rt::ComPtr<wux::IUIElement> PresenterElement;
        rt::ComPtr<wuxc::IControl> PresenterControl;
        rt::ComPtr<wuxc::IControlProtected> PresenterProtected;
        HRESULT Status = Presenter->QueryInterface(__uuidof(wux::IUIElement), PresenterElement.PutVoid());
        if (SUCCEEDED(Status))
            Status = Presenter->QueryInterface(__uuidof(wuxc::IControl), PresenterControl.PutVoid());
        if (SUCCEEDED(Status))
            Status = Presenter->QueryInterface(__uuidof(wuxc::IControlProtected), PresenterProtected.PutVoid());
        if (FAILED(Status))
            return Status;

        if (Target)
        {
            rt::ComPtr<wuxcp::IFlyoutBasePrivate> Private;
            wf::Point Position = {};
            Status = Flyout->QueryInterface(__uuidof(wuxcp::IFlyoutBasePrivate), Private.PutVoid());
            if (SUCCEEDED(Status))
                Status = CalculateDateTimePlacement(Target, PresenterControl.Get(), &Position);
            if (SUCCEEDED(Status))
                Status = Private->PlaceFlyoutForDateTimePicker(Position);
            if (FAILED(Status))
                return Status;
        }

        Status = GetTemplatePart(PresenterProtected.Get(), L"DismissButton", m_DismissButton);
        if (SUCCEEDED(Status))
            Status = GetTemplatePart(PresenterProtected.Get(), L"AcceptButton", m_AcceptButton);
        if (FAILED(Status))
            return Status;

        if (m_AcceptButton)
        {
            auto Click = MakeCallback<wux::IRoutedEventHandler>([this](IInspectable *, wux::IRoutedEventArgs *) -> HRESULT {
                return m_Confirm();
            });
            if (!Click)
                return E_OUTOFMEMORY;
            Status = m_AcceptButton->add_Click(Click.Get(), &m_AcceptToken);
            if (SUCCEEDED(Status))
                Status = SetAutomationName(m_AcceptButton.Get(), IDS_PHONE_ACCEPT);
            if (FAILED(Status))
                return Status;
        }

        if (m_DismissButton)
        {
            auto Click = MakeCallback<wux::IRoutedEventHandler>([this](IInspectable *, wux::IRoutedEventArgs *) -> HRESULT {
                return m_Flyout ? m_Flyout->Hide() : S_OK;
            });
            if (!Click)
                return E_OUTOFMEMORY;
            Status = m_DismissButton->add_Click(Click.Get(), &m_DismissToken);
            if (SUCCEEDED(Status))
                Status = SetAutomationName(m_DismissButton.Get(), IDS_PHONE_DISMISS);
            if (FAILED(Status))
                return Status;
        }

        auto KeyDown = MakeCallback<wuxi::IKeyEventHandler>([this](IInspectable *, wuxi::IKeyRoutedEventArgs *Args) -> HRESULT {
            return OnKeyDown(Args);
        });
        if (!KeyDown)
            return E_OUTOFMEMORY;
        m_KeyElement = PresenterElement;
        return m_KeyElement->add_KeyDown(KeyDown.Get(), &m_KeyToken);
    }

    /* Alt with up or down, space or enter confirm the selection */
    HRESULT
    DateTimeFlyoutChrome::OnKeyDown(
        _In_opt_ wuxi::IKeyRoutedEventArgs *Args)
    {
        if (!Args)
            return E_POINTER;

        boolean Handled = FALSE;
        HRESULT Status = Args->get_Handled(&Handled);
        if (FAILED(Status) || Handled)
            return Status;

        ws::VirtualKey Key = ws::VirtualKey_None;
        Status = Args->get_Key(&Key);
        if (FAILED(Status))
            return Status;

        if (Key == ws::VirtualKey_Up || Key == ws::VirtualKey_Down)
        {
            UINT32 Modifiers = 0;
            Status = GetKeyboardModifiers(&Modifiers);
            if (FAILED(Status) || !(Modifiers & ws::VirtualKeyModifiers_Menu))
                return Status;
        }
        else if (Key != ws::VirtualKey_Space && Key != ws::VirtualKey_Enter)
        {
            return S_OK;
        }

        Status = Args->put_Handled(TRUE);
        return FAILED(Status) ? Status : m_Confirm();
    }

    HRESULT
    DateTimeFlyoutChrome::Close()
    {
        HRESULT Status = S_OK;
        if (m_AcceptButton)
        {
            Status = m_AcceptButton->remove_Click(m_AcceptToken);
            m_AcceptButton.Reset();
        }
        if (SUCCEEDED(Status) && m_DismissButton)
        {
            Status = m_DismissButton->remove_Click(m_DismissToken);
            m_DismissButton.Reset();
        }
        if (SUCCEEDED(Status) && m_KeyElement)
        {
            Status = m_KeyElement->remove_KeyDown(m_KeyToken);
            m_KeyElement.Reset();
        }
        return Status;
    }
}
