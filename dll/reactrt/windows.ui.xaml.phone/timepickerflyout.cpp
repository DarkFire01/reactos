/*
 * PROJECT:     ReactOS Windows.UI.Xaml.Phone
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     TimePickerFlyout, its presenter and TimePickedEventArgs
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "phone.hpp"

namespace phone
{
    namespace
    {
        constexpr PCWSTR FlyoutClassName = L"Windows.UI.Xaml.Controls.TimePickerFlyout";
        constexpr PCWSTR PresenterClassName = L"Windows.UI.Xaml.Controls.TimePickerFlyoutPresenter";
        constexpr PCWSTR TwelveHourClock = L"12HourClock";
        constexpr PCWSTR HourTemplate = L"{hour.integer(1)}";
        constexpr PCWSTR MinuteTemplate = L"{minute.integer(2)}";
        constexpr PCWSTR PeriodTemplate = L"{period.abbreviated(2)}";
        constexpr INT64 TicksPerHour = 60 * TicksPerMinute;

        using TimeOperation = wf::IAsyncOperation<wf::IReference<wf::TimeSpan> *>;
        using TimePickedHandler = wf::ITypedEventHandler<wuxc::TimePickerFlyout *, wuxc::TimePickedEventArgs *>;

        std::mutex PropertyLock;
        rt::ComPtr<wux::IDependencyProperty> ClockIdentifierProperty;
        rt::ComPtr<wux::IDependencyProperty> TimeProperty;
        rt::ComPtr<wux::IDependencyProperty> MinuteIncrementProperty;
        rt::ComPtr<wux::IDependencyProperty> PresenterShadowProperty;

        bool
        IsTwelveHourClock(
            _In_opt_ HSTRING Clock)
        {
            return rt::View(Clock) == TwelveHourClock;
        }

        /* Gregorian calendar of the user languages with the given clock */
        HRESULT
        CreateTimeCalendar(
            _In_opt_ HSTRING Clock,
            _Out_ rt::ComPtr<wg::ICalendar> &Calendar)
        {
            return CreateClockCalendar(rt::StringReference(L"GregorianCalendar").Get(), Clock, Calendar);
        }

        HRESULT
        CreateClockFormatter(
            _In_z_ PCWSTR Template,
            _In_opt_ HSTRING Clock,
            _Out_ rt::ComPtr<wgd::IDateTimeFormatter> &Formatter)
        {
            return CreateContextFormatter(rt::StringReference(Template).Get(), nullptr, Clock, Formatter);
        }

        /* Hours of the second period count from noon, and 12 in the first period is midnight */
        HRESULT
        ReadTimeOfDay(
            _In_ wg::ICalendar *Calendar,
            _In_ bool TwelveHour,
            _Out_ INT64 *Ticks)
        {
            INT32 Minute = 0;
            INT32 Hour = 0;
            HRESULT Status = Calendar->get_Minute(&Minute);
            if (SUCCEEDED(Status))
                Status = Calendar->get_Hour(&Hour);
            if (FAILED(Status))
                return Status;

            if (TwelveHour)
            {
                INT32 Period = 0;
                INT32 FirstPeriod = 0;
                Status = Calendar->get_Period(&Period);
                if (SUCCEEDED(Status))
                    Status = Calendar->get_FirstPeriodInThisDay(&FirstPeriod);
                if (FAILED(Status))
                    return Status;

                if (Period == FirstPeriod)
                {
                    if (Hour == 12)
                        Hour = 0;
                }
                else if (Hour != 12)
                {
                    Hour += 12;
                }
            }

            *Ticks = Minute * TicksPerMinute + Hour * TicksPerHour;
            return S_OK;
        }

        HRESULT
        GetDefaultClockIdentifier(
            _COM_Outptr_ IInspectable **Boxed)
        {
            *Boxed = nullptr;

            rt::ComPtr<wgd::IDateTimeFormatterFactory> Factory;
            HRESULT Status = GetStatics(L"Windows.Globalization.DateTimeFormatting.DateTimeFormatter", Factory);
            if (FAILED(Status))
                return Status;

            rt::ComPtr<wgd::IDateTimeFormatter> Formatter;
            Status = Factory->CreateDateTimeFormatter(rt::StringReference(HourTemplate).Get(), Formatter.Put());
            if (FAILED(Status))
                return Status;

            rt::String Clock;
            Status = Formatter->get_Clock(Clock.Put());
            return FAILED(Status) ? Status : BoxString(Clock.Get(), Boxed);
        }

        /* The current time of day on the user's clock, to the minute */
        HRESULT
        GetDefaultTime(
            _COM_Outptr_ IInspectable **Boxed)
        {
            *Boxed = nullptr;

            rt::ComPtr<wg::ICalendar> Default;
            HRESULT Status = Activate(L"Windows.Globalization.Calendar", Default);
            if (FAILED(Status))
                return Status;

            rt::String Clock;
            Status = Default->GetClock(Clock.Put());
            if (FAILED(Status))
                return Status;

            rt::ComPtr<wg::ICalendar> Calendar;
            Status = CreateTimeCalendar(Clock.Get(), Calendar);
            if (SUCCEEDED(Status))
                Status = Calendar->SetToNow();
            if (FAILED(Status))
                return Status;

            INT64 Ticks = 0;
            Status = ReadTimeOfDay(Calendar.Get(), IsTwelveHourClock(Clock.Get()), &Ticks);
            return FAILED(Status) ? Status : BoxTimeSpan(wf::TimeSpan{ Ticks }, Boxed);
        }

        HRESULT
        EnsureTimeProperties()
        {
            std::scoped_lock Lock(PropertyLock);
            if (MinuteIncrementProperty)
                return S_OK;

            HRESULT Status = EnsurePickerFlyoutBaseProperties();
            if (FAILED(Status))
                return Status;

            rt::ComPtr<IInspectable> DefaultClock;
            rt::ComPtr<IInspectable> DefaultTime;
            rt::ComPtr<IInspectable> DefaultIncrement;
            Status = GetDefaultClockIdentifier(DefaultClock.Put());
            if (SUCCEEDED(Status))
                Status = GetDefaultTime(DefaultTime.Put());
            if (SUCCEEDED(Status))
                Status = BoxInt32(1, DefaultIncrement.Put());
            if (FAILED(Status))
                return Status;

            rt::ComPtr<wux::IDependencyProperty> Clock;
            rt::ComPtr<wux::IDependencyProperty> Time;
            rt::ComPtr<wux::IDependencyProperty> Increment;
            Status = RegisterProperty(L"ClockIdentifier", L"Windows.Foundation.String", FlyoutClassName, false, DefaultClock.Get(), nullptr, Clock);
            if (SUCCEEDED(Status))
                Status = RegisterProperty(L"Time", L"Windows.Foundation.TimeSpan", FlyoutClassName, false, DefaultTime.Get(), nullptr, Time);
            if (SUCCEEDED(Status))
                Status = RegisterProperty(L"MinuteIncrement", L"Windows.Foundation.Int32", FlyoutClassName, false, DefaultIncrement.Get(), nullptr, Increment);
            if (FAILED(Status))
                return Status;

            ClockIdentifierProperty = Clock;
            TimeProperty = Time;
            MinuteIncrementProperty = Increment;
            return S_OK;
        }

        HRESULT
        EnsurePresenterProperties()
        {
            std::scoped_lock Lock(PropertyLock);
            if (PresenterShadowProperty)
                return S_OK;

            rt::ComPtr<IInspectable> Enabled;
            const HRESULT Status = BoxBoolean(true, Enabled.Put());
            if (FAILED(Status))
                return Status;
            return RegisterProperty(L"IsDefaultShadowEnabled", L"Windows.Foundation.Boolean", PresenterClassName, false, Enabled.Get(), nullptr, PresenterShadowProperty);
        }

        class TimePickedEventArgs final : public Plain<TimePickedEventArgs, wuxc::ITimePickedEventArgs>
        {
        public:
            TimePickedEventArgs() noexcept = default;

            TimePickedEventArgs(
                _In_ wf::TimeSpan OldTime,
                _In_ wf::TimeSpan NewTime) noexcept : m_OldTime(OldTime), m_NewTime(NewTime)
            {
            }

            static const wchar_t *ClassName() { return L"Windows.UI.Xaml.Controls.TimePickedEventArgs"; }

            STDMETHODIMP
            get_OldTime(
                _Out_ wf::TimeSpan *Value) override
            {
                if (!Value)
                    return E_POINTER;
                *Value = m_OldTime;
                return S_OK;
            }

            STDMETHODIMP
            get_NewTime(
                _Out_ wf::TimeSpan *Value) override
            {
                if (!Value)
                    return E_POINTER;
                *Value = m_NewTime;
                return S_OK;
            }

        private:
            wf::TimeSpan m_OldTime = {};
            wf::TimeSpan m_NewTime = {};
        };

        /*
         * Hour, minute and, on a 12 hour clock, period columns, each a LoopingSelector placed in one
         * of the three hosts of the template in the order the user's locale writes a time.
         */
        class TimePickerFlyoutPresenter final
            : public Composable<TimePickerFlyoutPresenter,
                                wuxc::ITimePickerFlyoutPresenter,
                                wuxc::ITimePickerFlyoutPresenter2,
                                FrameworkElementOverrides<TimePickerFlyoutPresenter>,
                                ControlOverrides<TimePickerFlyoutPresenter>,
                                UIElementOverrides<TimePickerFlyoutPresenter>>
        {
        public:
            static const wchar_t *ClassName() { return PresenterClassName; }

            STDMETHODIMP
            OnCreateAutomationPeer(
                _COM_Outptr_result_maybenull_ wuxap::IAutomationPeer **Result) override
            {
                return CreatePresenterAutomationPeer(PresenterPeerKind::TimePicker, Outer(), Result);
            }

            HRESULT
            Initialize()
            {
                HRESULT Status = EnsurePresenterProperties();
                if (FAILED(Status))
                    return Status;

                Status = ComposeBase<wuxc::IControlFactory, wuxc::IControl>(L"Windows.UI.Xaml.Controls.Control");
                if (FAILED(Status))
                    return Status;

                auto Protected = Base<wuxc::IControlProtected>();
                return Protected ? SetDefaultStyleKey(Protected.Get(), PresenterClassName) : E_NOINTERFACE;
            }

            STDMETHODIMP
            get_IsDefaultShadowEnabled(
                _Out_ boolean *Value) override
            {
                if (!Value)
                    return E_POINTER;
                *Value = FALSE;

                rt::ComPtr<IInspectable> Boxed;
                const HRESULT Status = GetPropertyValue(Outer(), PresenterShadowProperty.Get(), Boxed.Put());
                return FAILED(Status) ? Status : UnboxBoolean(Boxed.Get(), Value);
            }

            STDMETHODIMP
            put_IsDefaultShadowEnabled(
                _In_ boolean Value) override
            {
                rt::ComPtr<IInspectable> Boxed;
                const HRESULT Status = BoxBoolean(Value != FALSE, Boxed.Put());
                return FAILED(Status) ? Status : SetPropertyValue(Outer(), PresenterShadowProperty.Get(), Boxed.Get());
            }

            STDMETHODIMP OnApplyTemplate() override;

            STDMETHODIMP
            OnKeyDown(
                _In_ wuxi::IKeyRoutedEventArgs *Args) override
            {
                return MoveColumnFocus(Args, m_ColumnControls[0].Get(), m_ColumnControls[1].Get(), m_ColumnControls[2].Get(), m_ContentPanel.Get());
            }

            HRESULT PullPropertiesFromOwner(_In_ wuxc::ITimePickerFlyout *Owner);
            HRESULT SetAcceptDismissButtonsVisibility(_In_ bool Visible);

            /* Keeps the background padded out of any area the flyout reports as covered */
            HRESULT
            SetOwnerFlyout(
                _In_ IInspectable *Flyout)
            {
                rt::ComPtr<IInspectable> Self(Identity());
                return WatchOccludedContentArea(Flyout, [Self, this]() -> rt::ComPtr<wuxc::IBorder> {
                    return m_Background;
                });
            }

            INT64 Time() const noexcept { return m_Time; }

        private:
            /* Minute steps, where no step counts as a whole hour */
            INT32 Increment() const noexcept { return m_MinuteIncrement ? m_MinuteIncrement : 60; }

            HRESULT SetSentinelDate(_In_ wg::ICalendar *Calendar);
            HRESULT RefreshSetup();
            HRESULT ClearSelectors();
            HRESULT UpdateOrderAndLayout();
            HRESULT GetOrder(_Out_ INT32 *Hour, _Out_ INT32 *Minute, _Out_ INT32 *Period, _Out_ bool *RightToLeft);
            HRESULT GenerateHours();
            HRESULT GenerateMinutes();
            HRESULT GeneratePeriods();
            HRESULT AppendItem(_In_ wgd::IDateTimeFormatter *Formatter, _In_ wfc::IVector<IInspectable *> *Items);
            HRESULT UpdateDisplay();
            HRESULT UpdateTime();
            HRESULT SetTime(_In_ INT64 Ticks);
            HRESULT CoerceTime(_In_ INT64 Ticks, _Out_ INT64 *Coerced);
            HRESULT ToDateTime(_In_ INT64 Ticks, _Out_ wf::DateTime *Date);
            HRESULT ToTicks(_In_ wf::DateTime Date, _Out_ INT64 *Ticks);
            HRESULT CreateSelector(_In_ wuxc::IBorder *Host, _In_ INT32 ItemHeight, _In_ const wux::Thickness &Padding, _In_ bool Loop, _Out_ rt::ComPtr<wuxcp::ILoopingSelector> &Selector);
            HRESULT WatchSelector(_In_ wuxcp::ILoopingSelector *Selector, _In_ UINT NameId, _In_z_ PCWSTR AutomationId, _Out_ EventRegistrationToken *Token);
            void ReleaseTemplateParts();

            rt::ComPtr<wg::ICalendar> m_Calendar;
            rt::String m_Clock;
            rt::String m_Title;
            INT32 m_MinuteIncrement = 0;
            INT64 m_Time = 0;
            bool m_TwelveHour = false;
            bool m_Updating = false;
            bool m_AcceptDismissVisible = true;

            rt::ComPtr<wfc::IVector<IInspectable *>> m_Hours;
            rt::ComPtr<wfc::IVector<IInspectable *>> m_Minutes;
            rt::ComPtr<wfc::IVector<IInspectable *>> m_Periods;

            rt::ComPtr<wuxcp::ILoopingSelector> m_HourSelector;
            rt::ComPtr<wuxcp::ILoopingSelector> m_MinuteSelector;
            rt::ComPtr<wuxcp::ILoopingSelector> m_PeriodSelector;
            EventRegistrationToken m_HourToken{};
            EventRegistrationToken m_MinuteToken{};
            EventRegistrationToken m_PeriodToken{};

            rt::ComPtr<wuxc::IBorder> m_Background;
            rt::ComPtr<wuxc::ITextBlock> m_TitlePresenter;
            rt::ComPtr<wuxc::IBorder> m_Hosts[3];
            rt::ComPtr<wuxc::IColumnDefinition> m_Columns[3];
            rt::ComPtr<wuxc::IControl> m_ColumnControls[3];
            rt::ComPtr<wux::IFrameworkElement> m_ContentPanel;
            rt::ComPtr<wux::IUIElement> m_FirstSpacing;
            rt::ComPtr<wux::IUIElement> m_SecondSpacing;
            rt::ComPtr<wux::IUIElement> m_AcceptDismissHost;
            rt::ComPtr<wux::IUIElement> m_AcceptButton;
            rt::ComPtr<wux::IUIElement> m_DismissButton;
        };

        HRESULT
        TimePickerFlyoutPresenter::SetSentinelDate(
            _In_ wg::ICalendar *Calendar)
        {
            HRESULT Status = Calendar->put_Year(2011);
            if (SUCCEEDED(Status))
                Status = Calendar->put_Month(7);
            if (SUCCEEDED(Status))
                Status = Calendar->put_Day(15);
            if (FAILED(Status))
                return Status;

            if (m_TwelveHour)
            {
                INT32 FirstPeriod = 0;
                Status = Calendar->get_FirstPeriodInThisDay(&FirstPeriod);
                if (SUCCEEDED(Status))
                    Status = Calendar->put_Period(FirstPeriod);
                if (SUCCEEDED(Status))
                    Status = Calendar->put_Hour(12);
            }
            else
            {
                Status = Calendar->put_Hour(0);
            }

            if (SUCCEEDED(Status))
                Status = Calendar->put_Minute(0);
            if (SUCCEEDED(Status))
                Status = Calendar->put_Second(0);
            if (SUCCEEDED(Status))
                Status = Calendar->put_Nanosecond(0);
            return Status;
        }

        HRESULT
        TimePickerFlyoutPresenter::ToDateTime(
            _In_ INT64 Ticks,
            _Out_ wf::DateTime *Date)
        {
            HRESULT Status = SetSentinelDate(m_Calendar.Get());
            if (FAILED(Status))
                return Status;

            wf::DateTime Midnight = {};
            Status = m_Calendar->GetDateTime(&Midnight);
            if (FAILED(Status))
                return Status;
            Date->UniversalTime = Midnight.UniversalTime + Ticks;
            return S_OK;
        }

        HRESULT
        TimePickerFlyoutPresenter::ToTicks(
            _In_ wf::DateTime Date,
            _Out_ INT64 *Ticks)
        {
            const HRESULT Status = m_Calendar->SetDateTime(Date);
            return FAILED(Status) ? Status : ReadTimeOfDay(m_Calendar.Get(), m_TwelveHour, Ticks);
        }

        /* Negative times are rejected and the minutes round down to the increment */
        HRESULT
        TimePickerFlyoutPresenter::CoerceTime(
            _In_ INT64 Ticks,
            _Out_ INT64 *Coerced)
        {
            if (Ticks < 0)
                return E_INVALIDARG;

            wf::DateTime Date = {};
            HRESULT Status = ToDateTime(Ticks, &Date);
            if (SUCCEEDED(Status))
                Status = m_Calendar->SetDateTime(Date);
            if (FAILED(Status))
                return Status;

            INT32 Minute = 0;
            Status = m_Calendar->get_Minute(&Minute);
            if (SUCCEEDED(Status))
                Status = m_Calendar->put_Minute(Minute - Minute % Increment());
            if (SUCCEEDED(Status))
                Status = m_Calendar->GetDateTime(&Date);
            return FAILED(Status) ? Status : ToTicks(Date, Coerced);
        }

        /* A time of -1 stands for the current time */
        HRESULT
        TimePickerFlyoutPresenter::SetTime(
            _In_ INT64 Ticks)
        {
            if (Ticks == -1)
            {
                rt::ComPtr<wg::ICalendar> Now;
                wf::DateTime Date = {};
                if (SUCCEEDED(CreateTimeCalendar(m_Clock.Get(), Now)) && SUCCEEDED(Now->SetToNow()) && SUCCEEDED(Now->GetDateTime(&Date)))
                    ToTicks(Date, &Ticks);
            }

            if (m_Time == Ticks)
                return S_OK;
            m_Time = Ticks;

            INT64 Coerced = 0;
            const HRESULT Status = CoerceTime(Ticks, &Coerced);
            if (FAILED(Status))
                return Status;
            if (Coerced == m_Time)
                return UpdateDisplay();
            return SetTime(Coerced);
        }

        HRESULT
        TimePickerFlyoutPresenter::AppendItem(
            _In_ wgd::IDateTimeFormatter *Formatter,
            _In_ wfc::IVector<IInspectable *> *Items)
        {
            wf::DateTime Date = {};
            HRESULT Status = m_Calendar->GetDateTime(&Date);
            if (FAILED(Status))
                return Status;

            rt::String Text;
            Status = Formatter->Format(Date, Text.Put());
            if (FAILED(Status))
                return Status;

            rt::ComPtr<wuxc::IDatePickerFlyoutItem> Item;
            Status = CreateDatePickerFlyoutItem(Item.Put());
            if (SUCCEEDED(Status))
                Status = Item->put_PrimaryText(Text.Get());
            if (FAILED(Status))
                return Status;
            return Items->Append(static_cast<IInspectable *>(Item.Get()));
        }

        HRESULT
        TimePickerFlyoutPresenter::GenerateHours()
        {
            rt::ComPtr<wgd::IDateTimeFormatter> Formatter;
            HRESULT Status = CreateClockFormatter(HourTemplate, m_Clock.Get(), Formatter);
            if (SUCCEEDED(Status))
                Status = SetSentinelDate(m_Calendar.Get());
            if (FAILED(Status))
                return Status;

            INT32 Count = 0;
            INT32 FirstHour = 0;
            Status = m_Calendar->get_NumberOfHoursInThisPeriod(&Count);
            if (SUCCEEDED(Status))
                Status = m_Calendar->get_FirstHourInThisPeriod(&FirstHour);
            if (SUCCEEDED(Status))
                Status = m_Calendar->put_Hour(FirstHour);
            if (SUCCEEDED(Status))
                Status = m_Hours->Clear();

            for (INT32 Index = 0; SUCCEEDED(Status) && Index < Count; Index++)
            {
                Status = AppendItem(Formatter.Get(), m_Hours.Get());
                if (SUCCEEDED(Status))
                    Status = m_Calendar->AddHours(1);
            }
            return Status;
        }

        HRESULT
        TimePickerFlyoutPresenter::GenerateMinutes()
        {
            rt::ComPtr<wgd::IDateTimeFormatter> Formatter;
            HRESULT Status = CreateClockFormatter(MinuteTemplate, m_Clock.Get(), Formatter);
            if (SUCCEEDED(Status))
                Status = SetSentinelDate(m_Calendar.Get());
            if (FAILED(Status))
                return Status;

            const INT32 Step = Increment();
            INT32 LastMinute = 0;
            INT32 FirstMinute = 0;
            Status = m_Calendar->get_LastMinuteInThisHour(&LastMinute);
            if (SUCCEEDED(Status))
                Status = m_Calendar->get_FirstMinuteInThisHour(&FirstMinute);
            if (SUCCEEDED(Status))
                Status = m_Minutes->Clear();

            INT32 Minute = Step * FirstMinute;
            for (INT32 Index = 0; SUCCEEDED(Status) && Index <= LastMinute / Step; Index++, Minute += Step)
            {
                Status = m_Calendar->put_Minute(Minute);
                if (SUCCEEDED(Status))
                    Status = AppendItem(Formatter.Get(), m_Minutes.Get());
            }
            return Status;
        }

        HRESULT
        TimePickerFlyoutPresenter::GeneratePeriods()
        {
            rt::ComPtr<wgd::IDateTimeFormatter> Formatter;
            HRESULT Status = CreateClockFormatter(PeriodTemplate, m_Clock.Get(), Formatter);
            if (SUCCEEDED(Status))
                Status = SetSentinelDate(m_Calendar.Get());
            if (SUCCEEDED(Status))
                Status = m_Periods->Clear();
            if (FAILED(Status))
                return Status;

            INT32 FirstPeriod = 0;
            Status = m_Calendar->get_FirstPeriodInThisDay(&FirstPeriod);
            if (SUCCEEDED(Status))
                Status = m_Calendar->put_Period(FirstPeriod);
            if (SUCCEEDED(Status))
                Status = AppendItem(Formatter.Get(), m_Periods.Get());
            if (SUCCEEDED(Status))
                Status = m_Calendar->AddPeriods(1);
            if (SUCCEEDED(Status))
                Status = AppendItem(Formatter.Get(), m_Periods.Get());
            return Status;
        }

        HRESULT
        TimePickerFlyoutPresenter::ClearSelectors()
        {
            HRESULT Status = S_OK;
            if (m_HourSelector)
                Status = m_HourSelector->put_Items(nullptr);
            if (SUCCEEDED(Status) && m_MinuteSelector)
                Status = m_MinuteSelector->put_Items(nullptr);
            if (SUCCEEDED(Status) && m_PeriodSelector)
                Status = m_PeriodSelector->put_Items(nullptr);
            return Status;
        }

        /*
         * Column of each part in the locale's "hour minute" pattern. A part the pattern lacks sorts
         * first, which leaves the period column unused on a 24 hour clock. Locales that write dates
         * right to left swap the hour and minute columns.
         */
        HRESULT
        TimePickerFlyoutPresenter::GetOrder(
            _Out_ INT32 *Hour,
            _Out_ INT32 *Minute,
            _Out_ INT32 *Period,
            _Out_ bool *RightToLeft)
        {
            *Hour = 0;
            *Minute = 1;
            *Period = 2;
            *RightToLeft = false;

            rt::ComPtr<wgd::IDateTimeFormatter> MonthFormatter;
            rt::ComPtr<wfc::IVectorView<HSTRING>> Patterns;
            rt::String Pattern;
            HRESULT Status = CreateContextFormatter(rt::StringReference(L"month.full").Get(), rt::StringReference(L"GregorianCalendar").Get(), nullptr, MonthFormatter);
            if (SUCCEEDED(Status))
                Status = MonthFormatter->get_Patterns(Patterns.Put());
            if (SUCCEEDED(Status))
                Status = Patterns->GetAt(0, Pattern.Put());
            if (FAILED(Status))
                return Status;

            const std::wstring_view MonthText = Pattern.View();
            *RightToLeft = !MonthText.empty() && MonthText[0] == L'\x200f';

            rt::ComPtr<wgd::IDateTimeFormatter> TimeFormatter;
            Status = CreateClockFormatter(L"hour minute", m_Clock.Get(), TimeFormatter);
            if (SUCCEEDED(Status))
                Status = TimeFormatter->get_Patterns(Patterns.Put());
            if (SUCCEEDED(Status))
                Status = Patterns->GetAt(0, Pattern.Put());
            if (FAILED(Status) || !Pattern.Get())
                return Status;

            const std::wstring_view TimeText = Pattern.View();
            auto Locate = [&TimeText](PCWSTR Part) -> ptrdiff_t {
                const size_t Where = TimeText.find(Part);
                return Where == std::wstring_view::npos ? -1 : static_cast<ptrdiff_t>(Where);
            };
            const ptrdiff_t HourAt = Locate(L"{hour");
            const ptrdiff_t MinuteAt = Locate(L"{minute");
            const ptrdiff_t PeriodAt = Locate(L"{period");

            /* On a tie the minute sorts before the hour and the period before both */
            *Hour = (MinuteAt <= HourAt) + (PeriodAt <= HourAt);
            *Minute = (HourAt < MinuteAt) + (PeriodAt <= MinuteAt);
            *Period = (HourAt < PeriodAt) + (MinuteAt < PeriodAt);

            if (*RightToLeft)
                std::swap(*Hour, *Minute);
            return S_OK;
        }

        HRESULT
        TimePickerFlyoutPresenter::UpdateOrderAndLayout()
        {
            for (auto &Control : m_ColumnControls)
                Control.Reset();

            INT32 HourColumn = 0;
            INT32 MinuteColumn = 0;
            INT32 PeriodColumn = 0;
            bool RightToLeft = false;
            HRESULT Status = GetOrder(&HourColumn, &MinuteColumn, &PeriodColumn, &RightToLeft);
            if (FAILED(Status))
                return Status;

            if (m_ContentPanel)
            {
                Status = m_ContentPanel->put_FlowDirection(RightToLeft ? wux::FlowDirection_RightToLeft : wux::FlowDirection_LeftToRight);
                if (FAILED(Status))
                    return Status;
            }

            for (auto &Host : m_Hosts)
            {
                if (!Host)
                    continue;
                Status = Host->put_Child(nullptr);
                if (FAILED(Status))
                    return Status;
            }

            bool Used[3] = { false, false, false };
            auto Place = [this, &Used](wuxcp::ILoopingSelector *Selector, INT32 Column) -> HRESULT {
                if (Column < 0 || Column > 2 || !Selector || !m_Hosts[Column])
                    return S_OK;

                rt::ComPtr<wuxcp::ILoopingSelector> Holder(Selector);
                rt::ComPtr<wux::IUIElement> Element;
                HRESULT Result = Holder.As(Element);
                if (SUCCEEDED(Result))
                    Result = m_Hosts[Column]->put_Child(Element.Get());
                if (SUCCEEDED(Result))
                    Result = Holder.As(m_ColumnControls[Column]);
                if (SUCCEEDED(Result))
                    Used[Column] = true;
                return Result;
            };

            Status = Place(m_HourSelector.Get(), HourColumn);
            if (SUCCEEDED(Status))
                Status = Place(m_MinuteSelector.Get(), MinuteColumn);
            if (SUCCEEDED(Status) && m_TwelveHour)
                Status = Place(m_PeriodSelector.Get(), PeriodColumn);
            if (FAILED(Status))
                return Status;

            for (int Column = 0; Column < 3; Column++)
            {
                if (!m_Hosts[Column])
                    continue;

                rt::ComPtr<wux::IUIElement> HostElement;
                Status = m_Hosts[Column].As(HostElement);
                if (SUCCEEDED(Status))
                    Status = HostElement->put_Visibility(Used[Column] ? wux::Visibility_Visible : wux::Visibility_Collapsed);
                if (SUCCEEDED(Status) && m_Columns[Column])
                {
                    const wux::GridLength Width = Used[Column] ? wux::GridLength{ 1.0, wux::GridUnitType_Star }
                                                               : wux::GridLength{ 0.0, wux::GridUnitType_Pixel };
                    Status = m_Columns[Column]->put_Width(Width);
                }
                if (FAILED(Status))
                    return Status;
            }

            auto SetTabIndex = [](wuxcp::ILoopingSelector *Selector, INT32 Index) -> HRESULT {
                if (!Selector)
                    return S_OK;
                rt::ComPtr<wuxc::IControl> Control;
                const HRESULT Result = rt::ComPtr<wuxcp::ILoopingSelector>(Selector).As(Control);
                return FAILED(Result) ? Result : Control->put_TabIndex(Index);
            };
            Status = SetTabIndex(m_HourSelector.Get(), HourColumn);
            if (SUCCEEDED(Status))
                Status = SetTabIndex(m_MinuteSelector.Get(), MinuteColumn);
            if (SUCCEEDED(Status))
                Status = SetTabIndex(m_PeriodSelector.Get(), PeriodColumn);
            if (FAILED(Status))
                return Status;

            if (m_FirstSpacing)
            {
                const bool Hide = !Used[0] || (!Used[1] && !Used[2]);
                Status = m_FirstSpacing->put_Visibility(Hide ? wux::Visibility_Collapsed : wux::Visibility_Visible);
                if (FAILED(Status))
                    return Status;
            }
            if (m_SecondSpacing)
            {
                const bool Show = Used[1] && Used[2];
                Status = m_SecondSpacing->put_Visibility(Show ? wux::Visibility_Visible : wux::Visibility_Collapsed);
            }
            return Status;
        }

        HRESULT
        TimePickerFlyoutPresenter::RefreshSetup()
        {
            m_Updating = false;
            m_TwelveHour = IsTwelveHourClock(m_Clock.Get());

            rt::ComPtr<wg::ICalendar> Calendar;
            HRESULT Status = CreateTimeCalendar(m_Clock.Get(), Calendar);
            if (FAILED(Status))
                return Status;
            m_Calendar = Calendar;

            Status = ClearSelectors();
            if (SUCCEEDED(Status))
                Status = UpdateOrderAndLayout();
            if (FAILED(Status))
                return Status;

            if (m_HourSelector)
            {
                Status = GenerateHours();
                if (SUCCEEDED(Status))
                    Status = m_HourSelector->put_Items(m_Hours.Get());
                if (FAILED(Status))
                    return Status;
            }
            if (m_MinuteSelector)
            {
                Status = GenerateMinutes();
                if (SUCCEEDED(Status))
                    Status = m_MinuteSelector->put_Items(m_Minutes.Get());
                if (SUCCEEDED(Status))
                    Status = m_MinuteSelector->put_ShouldLoop(m_MinuteIncrement != 0);
                if (FAILED(Status))
                    return Status;
            }
            if (m_PeriodSelector)
            {
                Status = GeneratePeriods();
                if (SUCCEEDED(Status))
                    Status = m_PeriodSelector->put_Items(m_Periods.Get());
                if (FAILED(Status))
                    return Status;
            }

            Status = UpdateDisplay();
            if (SUCCEEDED(Status))
                Status = UpdateTime();
            if (SUCCEEDED(Status))
                m_Updating = true;
            return Status;
        }

        /* Selects the rows that show the current time, without feeding the change back */
        HRESULT
        TimePickerFlyoutPresenter::UpdateDisplay()
        {
            m_Updating = false;

            wf::DateTime Date = {};
            HRESULT Status = ToDateTime(m_Time, &Date);
            if (SUCCEEDED(Status))
                Status = m_Calendar->SetDateTime(Date);
            if (FAILED(Status))
                return Status;

            if (m_TwelveHour)
            {
                INT32 Period = 0;
                INT32 FirstPeriod = 0;
                Status = m_Calendar->get_Period(&Period);
                if (SUCCEEDED(Status))
                    Status = m_Calendar->get_FirstPeriodInThisDay(&FirstPeriod);
                if (SUCCEEDED(Status) && m_PeriodSelector)
                    Status = m_PeriodSelector->put_SelectedIndex(Period - FirstPeriod);
                if (FAILED(Status))
                    return Status;
            }

            INT32 Hour = 0;
            Status = m_Calendar->get_Hour(&Hour);
            if (SUCCEEDED(Status) && m_HourSelector)
                Status = m_HourSelector->put_SelectedIndex(m_TwelveHour ? Hour % 12 : Hour);
            if (FAILED(Status))
                return Status;

            INT32 Minute = 0;
            INT32 FirstMinute = 0;
            Status = m_Calendar->get_Minute(&Minute);
            if (SUCCEEDED(Status))
                Status = m_Calendar->get_FirstMinuteInThisHour(&FirstMinute);
            if (SUCCEEDED(Status) && m_MinuteSelector)
                Status = m_MinuteSelector->put_SelectedIndex(Minute / Increment() - FirstMinute);
            if (SUCCEEDED(Status))
                m_Updating = true;
            return Status;
        }

        /* Reads the selected rows back into a time */
        HRESULT
        TimePickerFlyoutPresenter::UpdateTime()
        {
            INT32 HourIndex = 0;
            INT32 MinuteIndex = 0;
            INT32 PeriodIndex = 0;
            HRESULT Status = S_OK;
            if (m_HourSelector)
                Status = m_HourSelector->get_SelectedIndex(&HourIndex);
            if (SUCCEEDED(Status) && m_MinuteSelector)
                Status = m_MinuteSelector->get_SelectedIndex(&MinuteIndex);
            if (SUCCEEDED(Status) && m_PeriodSelector)
                Status = m_PeriodSelector->get_SelectedIndex(&PeriodIndex);
            if (SUCCEEDED(Status))
                Status = SetSentinelDate(m_Calendar.Get());
            if (FAILED(Status))
                return Status;

            if (m_TwelveHour)
            {
                INT32 FirstPeriod = 0;
                Status = m_Calendar->get_FirstPeriodInThisDay(&FirstPeriod);
                if (SUCCEEDED(Status))
                    Status = m_Calendar->put_Period(PeriodIndex + FirstPeriod);
                if (SUCCEEDED(Status))
                    Status = m_Calendar->put_Hour(HourIndex ? HourIndex : 12);
            }
            else
            {
                Status = m_Calendar->put_Hour(HourIndex);
            }
            if (SUCCEEDED(Status))
                Status = m_Calendar->put_Minute(MinuteIndex * Increment());
            if (FAILED(Status))
                return Status;

            wf::DateTime Date = {};
            INT64 Ticks = 0;
            Status = m_Calendar->GetDateTime(&Date);
            if (SUCCEEDED(Status))
                Status = ToTicks(Date, &Ticks);
            if (FAILED(Status))
                return Status;

            if ((m_HourSelector || m_MinuteSelector || m_PeriodSelector) && m_Time != Ticks)
                return SetTime(Ticks);
            return S_OK;
        }

        HRESULT
        TimePickerFlyoutPresenter::SetAcceptDismissButtonsVisibility(
            _In_ bool Visible)
        {
            const wux::Visibility Shown = Visible ? wux::Visibility_Visible : wux::Visibility_Collapsed;
            HRESULT Status = S_OK;
            if (m_AcceptDismissHost)
            {
                Status = m_AcceptDismissHost->put_Visibility(Shown);
            }
            else if (m_AcceptButton && m_DismissButton)
            {
                Status = m_AcceptButton->put_Visibility(Shown);
                if (SUCCEEDED(Status))
                    Status = m_DismissButton->put_Visibility(Shown);
            }
            if (FAILED(Status))
                return Status;

            m_AcceptDismissVisible = Visible;
            return S_OK;
        }

        /*
         * Copies the owner's clock, title, increment and time. A clock or increment the presenter
         * cannot show leaves the previous one in place.
         */
        HRESULT
        TimePickerFlyoutPresenter::PullPropertiesFromOwner(
            _In_ wuxc::ITimePickerFlyout *Owner)
        {
            const INT32 OldIncrement = m_MinuteIncrement;
            rt::String OldClock;
            HRESULT Status = OldClock.Duplicate(m_Clock.Get());
            if (FAILED(Status))
                return Status;

            rt::ComPtr<wux::IDependencyObject> OwnerObject;
            Status = rt::ComPtr<wuxc::ITimePickerFlyout>(Owner).As(OwnerObject);
            if (FAILED(Status))
                return Status;

            rt::ComPtr<wuxcp::IPickerFlyoutBaseStatics> PickerStatics;
            Status = GetStatics(L"Windows.UI.Xaml.Controls.Primitives.PickerFlyoutBase", PickerStatics);
            if (FAILED(Status))
                return Status;

            rt::String Clock;
            rt::String Title;
            INT32 NewIncrement = 0;
            wf::TimeSpan NewTime = {};
            Status = Owner->get_ClockIdentifier(Clock.Put());
            if (SUCCEEDED(Status))
                Status = PickerStatics->GetTitle(OwnerObject.Get(), Title.Put());
            if (SUCCEEDED(Status))
                Status = Owner->get_MinuteIncrement(&NewIncrement);
            if (SUCCEEDED(Status))
                Status = Owner->get_Time(&NewTime);
            if (FAILED(Status))
                return Status;

            const bool ClockChanged = rt::View(OldClock.Get()) != rt::View(Clock.Get());
            Status = m_Clock.Duplicate(Clock.Get());
            if (SUCCEEDED(Status))
                Status = m_Title.Duplicate(Title.Get());
            if (FAILED(Status))
                return Status;

            if (m_TitlePresenter)
            {
                rt::ComPtr<wux::IUIElement> TitleElement;
                Status = m_TitlePresenter.As(TitleElement);
                if (SUCCEEDED(Status))
                    Status = TitleElement->put_Visibility(m_Title.Empty() ? wux::Visibility_Collapsed : wux::Visibility_Visible);
                if (SUCCEEDED(Status))
                    Status = m_TitlePresenter->put_Text(m_Title.Get());
                if (FAILED(Status))
                    return Status;
            }

            m_MinuteIncrement = NewIncrement;
            if (ClockChanged && FAILED(RefreshSetup()))
            {
                m_Clock = std::move(OldClock);
                RefreshSetup();
            }

            HRESULT Result = S_OK;
            if (m_MinuteIncrement != OldIncrement)
            {
                if (m_MinuteIncrement > 59)
                {
                    m_MinuteIncrement = OldIncrement;
                    Result = E_INVALIDARG;
                }
                Status = RefreshSetup();
                if (FAILED(Status))
                    return Status;
            }

            Status = SetTime(NewTime.Duration);
            return FAILED(Status) ? Status : Result;
        }

        HRESULT
        TimePickerFlyoutPresenter::CreateSelector(
            _In_ wuxc::IBorder *Host,
            _In_ INT32 ItemHeight,
            _In_ const wux::Thickness &Padding,
            _In_ bool Loop,
            _Out_ rt::ComPtr<wuxcp::ILoopingSelector> &Selector)
        {
            HRESULT Status = CreateLoopingSelector(Selector.Put());
            if (FAILED(Status))
                return Status;

            rt::ComPtr<wux::IUIElement> Element;
            rt::ComPtr<wuxc::IControl> Control;
            Status = Selector.As(Element);
            if (SUCCEEDED(Status))
                Status = Selector.As(Control);
            if (SUCCEEDED(Status) && !Loop)
                Status = Selector->put_ShouldLoop(FALSE);
            if (SUCCEEDED(Status))
                Status = Selector->put_ItemHeight(ItemHeight);
            if (SUCCEEDED(Status))
                Status = Control->put_Padding(Padding);
            if (SUCCEEDED(Status))
                Status = Control->put_HorizontalContentAlignment(wux::HorizontalAlignment_Center);
            if (SUCCEEDED(Status))
                Status = Host->put_Child(Element.Get());
            return Status;
        }

        HRESULT
        TimePickerFlyoutPresenter::WatchSelector(
            _In_ wuxcp::ILoopingSelector *Selector,
            _In_ UINT NameId,
            _In_z_ PCWSTR AutomationId,
            _Out_ EventRegistrationToken *Token)
        {
            auto Changed = MakeCallback<wuxc::ISelectionChangedEventHandler>([this](IInspectable *, wuxc::ISelectionChangedEventArgs *) -> HRESULT {
                return m_Updating ? UpdateTime() : S_OK;
            });
            if (!Changed)
                return E_OUTOFMEMORY;

            HRESULT Status = Selector->add_SelectionChanged(Changed.Get(), Token);
            if (SUCCEEDED(Status))
                Status = SetAutomationName(Selector, NameId);
            if (SUCCEEDED(Status))
                Status = SetAutomationId(Selector, AutomationId);
            return Status;
        }

        void
        TimePickerFlyoutPresenter::ReleaseTemplateParts()
        {
            if (m_HourSelector)
                m_HourSelector->remove_SelectionChanged(m_HourToken);
            if (m_MinuteSelector)
                m_MinuteSelector->remove_SelectionChanged(m_MinuteToken);
            if (m_PeriodSelector)
                m_PeriodSelector->remove_SelectionChanged(m_PeriodToken);

            m_HourSelector.Reset();
            m_MinuteSelector.Reset();
            m_PeriodSelector.Reset();
            m_Background.Reset();
            m_TitlePresenter.Reset();
            for (int Column = 0; Column < 3; Column++)
            {
                m_Hosts[Column].Reset();
                m_Columns[Column].Reset();
                m_ColumnControls[Column].Reset();
            }
            m_ContentPanel.Reset();
            m_FirstSpacing.Reset();
            m_SecondSpacing.Reset();
            m_AcceptDismissHost.Reset();
            m_AcceptButton.Reset();
            m_DismissButton.Reset();
        }

        STDMETHODIMP
        TimePickerFlyoutPresenter::OnApplyTemplate()
        {
            ReleaseTemplateParts();

            HRESULT Status = FrameworkElementOverrides::OnApplyTemplate();
            if (FAILED(Status))
                return Status;

            auto Protected = Base<wuxc::IControlProtected>();
            if (!Protected)
                return E_NOINTERFACE;

            Status = GetTemplatePart(Protected.Get(), L"Background", m_Background);
            if (SUCCEEDED(Status))
                Status = GetTemplatePart(Protected.Get(), L"TitlePresenter", m_TitlePresenter);
            if (FAILED(Status))
                return Status;

            if (m_TitlePresenter)
            {
                rt::ComPtr<wux::IUIElement> TitleElement;
                Status = m_TitlePresenter.As(TitleElement);
                if (SUCCEEDED(Status))
                    Status = TitleElement->put_Visibility(m_Title.Empty() ? wux::Visibility_Collapsed : wux::Visibility_Visible);
                if (SUCCEEDED(Status))
                    Status = m_TitlePresenter->put_Text(m_Title.Get());
                if (FAILED(Status))
                    return Status;
            }

            static const PCWSTR HostNames[3] = { L"FirstPickerHost", L"SecondPickerHost", L"ThirdPickerHost" };
            static const PCWSTR ColumnNames[3] = { L"FirstPickerHostColumn", L"SecondPickerHostColumn", L"ThirdPickerHostColumn" };
            for (int Column = 0; SUCCEEDED(Status) && Column < 3; Column++)
                Status = GetTemplatePart(Protected.Get(), HostNames[Column], m_Hosts[Column]);
            if (SUCCEEDED(Status))
                Status = GetTemplatePart(Protected.Get(), L"ContentPanel", m_ContentPanel);
            for (int Column = 0; SUCCEEDED(Status) && Column < 3; Column++)
                Status = GetTemplatePart(Protected.Get(), ColumnNames[Column], m_Columns[Column]);
            if (SUCCEEDED(Status))
                Status = GetTemplatePart(Protected.Get(), L"FirstPickerSpacing", m_FirstSpacing);
            if (SUCCEEDED(Status))
                Status = GetTemplatePart(Protected.Get(), L"SecondPickerSpacing", m_SecondSpacing);
            if (SUCCEEDED(Status))
                Status = GetTemplatePart(Protected.Get(), L"AcceptDismissHostGrid", m_AcceptDismissHost);
            if (SUCCEEDED(Status))
                Status = GetTemplatePart(Protected.Get(), L"AcceptButton", m_AcceptButton);
            if (SUCCEEDED(Status))
                Status = GetTemplatePart(Protected.Get(), L"DismissButton", m_DismissButton);
            if (FAILED(Status))
                return Status;

            /* Row height and padding come from the theme, with fallbacks when an app removed them */
            INT32 ItemHeight = 44;
            rt::ComPtr<IInspectable> Resource;
            if (SUCCEEDED(LookupApplicationResource(L"TimePickerFlyoutPresenterItemHeight", Resource.Put())))
            {
                DOUBLE Height = 0.0;
                if (SUCCEEDED(UnboxDouble(Resource.Get(), &Height)))
                    ItemHeight = static_cast<INT32>(Height);
            }

            wux::Thickness Padding = {};
            if (SUCCEEDED(LookupApplicationResource(L"TimePickerFlyoutPresenterItemPadding", Resource.Put())))
            {
                auto Boxed = Resource.TryAs<wf::IReference<wux::Thickness>>();
                if (!Boxed || FAILED(Boxed->get_Value(&Padding)))
                    Padding = {};
            }

            if (m_Hosts[0])
                Status = CreateSelector(m_Hosts[0].Get(), ItemHeight, Padding, true, m_HourSelector);
            if (SUCCEEDED(Status) && m_Hosts[1])
                Status = CreateSelector(m_Hosts[1].Get(), ItemHeight, Padding, true, m_MinuteSelector);
            if (SUCCEEDED(Status) && m_Hosts[2])
                Status = CreateSelector(m_Hosts[2].Get(), ItemHeight, Padding, false, m_PeriodSelector);
            if (FAILED(Status))
                return Status;

            if (m_HourSelector)
                Status = WatchSelector(m_HourSelector.Get(), IDS_PHONE_HOUR, L"HourLoopingSelector", &m_HourToken);
            if (SUCCEEDED(Status) && m_MinuteSelector)
                Status = WatchSelector(m_MinuteSelector.Get(), IDS_PHONE_MINUTE, L"MinuteLoopingSelector", &m_MinuteToken);
            if (SUCCEEDED(Status) && m_PeriodSelector)
                Status = WatchSelector(m_PeriodSelector.Get(), IDS_PHONE_PERIOD, L"PeriodLoopingSelector", &m_PeriodToken);
            if (FAILED(Status))
                return Status;

            auto MakeItems = [](rt::ComPtr<wfc::IVector<IInspectable *>> &Items) -> HRESULT {
                if (Items)
                    return S_OK;
                auto Created = rt::Make<ObjectVector>();
                if (!Created)
                    return E_OUTOFMEMORY;
                Items = static_cast<wfc::IVector<IInspectable *> *>(Created.Get());
                return S_OK;
            };
            Status = MakeItems(m_Minutes);
            if (SUCCEEDED(Status))
                Status = MakeItems(m_Hours);
            if (SUCCEEDED(Status))
                Status = MakeItems(m_Periods);
            if (SUCCEEDED(Status))
                Status = RefreshSetup();
            if (SUCCEEDED(Status))
                Status = SetAcceptDismissButtonsVisibility(m_AcceptDismissVisible);
            if (FAILED(Status))
                return Status;

            boolean ShadowEnabled = FALSE;
            Status = get_IsDefaultShadowEnabled(&ShadowEnabled);
            if (FAILED(Status) || !ShadowEnabled)
                return Status;
            return ApplyPresenterElevation(Outer(), m_Background.Get());
        }

        wf::IReference<wf::TimeSpan> *
        NoTime()
        {
            return nullptr;
        }

        class TimePickerFlyout final
            : public Composable<TimePickerFlyout,
                                wuxc::ITimePickerFlyout,
                                wuxcp::IPickerFlyoutBase,
                                wuxcp::IPickerFlyoutBaseOverrides,
                                wuxcp::IFlyoutBaseOverrides>
        {
        public:
            static const wchar_t *ClassName() { return FlyoutClassName; }

            TimePickerFlyout() noexcept : m_TimePicked(rt::EventWrap::Direct)
            {
            }

            ~TimePickerFlyout()
            {
                m_Operation.Detach();
            }

            HRESULT
            Initialize()
            {
                HRESULT Status = EnsureTimeProperties();
                if (FAILED(Status))
                    return Status;

                Status = ComposeBase<wuxcp::IFlyoutBaseFactory, wuxcp::IFlyoutBase>(L"Windows.UI.Xaml.Controls.Primitives.FlyoutBase");
                if (FAILED(Status))
                    return Status;

                auto Flyout = Base<wuxcp::IFlyoutBase>();
                if (!Flyout)
                    return E_NOINTERFACE;
                Status = InitializePickerFlyoutBase(Flyout.Get());
                if (FAILED(Status))
                    return Status;

                auto Opening = MakeCallback<wf::IEventHandler<IInspectable *>>([this](IInspectable *, IInspectable *) -> HRESULT {
                    return OnOpening();
                });
                auto Opened = MakeCallback<wf::IEventHandler<IInspectable *>>([this](IInspectable *, IInspectable *) -> HRESULT {
                    return OnOpened();
                });
                auto Closed = MakeCallback<wf::IEventHandler<IInspectable *>>([this](IInspectable *, IInspectable *) -> HRESULT {
                    return OnClosed();
                });
                if (!Opening || !Opened || !Closed)
                    return E_OUTOFMEMORY;

                EventRegistrationToken Token;
                Status = Flyout->add_Opening(Opening.Get(), &Token);
                if (SUCCEEDED(Status))
                    Status = Flyout->add_Opened(Opened.Get(), &Token);
                if (SUCCEEDED(Status))
                    Status = Flyout->add_Closed(Closed.Get(), &Token);
                if (SUCCEEDED(Status))
                    Status = m_Operation.Initialize(Flyout.Get(), NoTime);
                if (FAILED(Status))
                    return Status;

                if (!IsLegacyApp())
                {
                    auto Private = Base<wuxcp::IFlyoutBasePrivate>();
                    if (!Private)
                        return E_NOINTERFACE;
                    Status = Private->put_UsePickerFlyoutTheme(TRUE);
                    if (FAILED(Status))
                        return Status;
                }

                if (!IsPhoneBlueApp())
                    Status = Flyout->put_Placement(wuxcp::FlyoutPlacementMode_Right);
                return Status;
            }

            STDMETHODIMP
            get_ClockIdentifier(
                _Out_ HSTRING *Value) override
            {
                if (!Value)
                    return E_POINTER;
                *Value = nullptr;

                rt::ComPtr<IInspectable> Boxed;
                const HRESULT Status = GetPropertyValue(Outer(), ClockIdentifierProperty.Get(), Boxed.Put());
                return FAILED(Status) ? Status : UnboxString(Boxed.Get(), Value);
            }

            STDMETHODIMP
            put_ClockIdentifier(
                _In_opt_ HSTRING Value) override
            {
                rt::ComPtr<IInspectable> Boxed;
                const HRESULT Status = BoxString(Value, Boxed.Put());
                return FAILED(Status) ? Status : SetPropertyValue(Outer(), ClockIdentifierProperty.Get(), Boxed.Get());
            }

            STDMETHODIMP
            get_Time(
                _Out_ wf::TimeSpan *Value) override
            {
                if (!Value)
                    return E_POINTER;
                *Value = {};

                rt::ComPtr<IInspectable> Boxed;
                const HRESULT Status = GetPropertyValue(Outer(), TimeProperty.Get(), Boxed.Put());
                return FAILED(Status) ? Status : UnboxTimeSpan(Boxed.Get(), Value);
            }

            STDMETHODIMP
            put_Time(
                _In_ wf::TimeSpan Value) override
            {
                rt::ComPtr<IInspectable> Boxed;
                const HRESULT Status = BoxTimeSpan(Value, Boxed.Put());
                return FAILED(Status) ? Status : SetPropertyValue(Outer(), TimeProperty.Get(), Boxed.Get());
            }

            STDMETHODIMP
            get_MinuteIncrement(
                _Out_ INT32 *Value) override
            {
                if (!Value)
                    return E_POINTER;
                *Value = 0;

                rt::ComPtr<IInspectable> Boxed;
                const HRESULT Status = GetPropertyValue(Outer(), MinuteIncrementProperty.Get(), Boxed.Put());
                return FAILED(Status) ? Status : UnboxInt32(Boxed.Get(), Value);
            }

            STDMETHODIMP
            put_MinuteIncrement(
                _In_ INT32 Value) override
            {
                rt::ComPtr<IInspectable> Boxed;
                const HRESULT Status = BoxInt32(Value, Boxed.Put());
                return FAILED(Status) ? Status : SetPropertyValue(Outer(), MinuteIncrementProperty.Get(), Boxed.Get());
            }

            STDMETHODIMP
            add_TimePicked(
                _In_ TimePickedHandler *Handler,
                _Out_ EventRegistrationToken *Token) override
            {
                return m_TimePicked.Add(Handler, Token);
            }

            STDMETHODIMP
            remove_TimePicked(
                _In_ EventRegistrationToken Token) override
            {
                return m_TimePicked.Remove(Token);
            }

            STDMETHODIMP
            ShowAtAsync(
                _In_opt_ wux::IFrameworkElement *Target,
                _COM_Outptr_ TimeOperation **Operation) override
            {
                if (!Operation)
                    return E_POINTER;
                *Operation = nullptr;
                if (!Target)
                {
                    RoOriginateError(E_INVALIDARG, rt::StringReference(L"target").Get());
                    return E_INVALIDARG;
                }

                m_Target = Target;
                return m_Operation.Start(Target, Operation);
            }

            /* Takes the presenter's time, completes ShowAtAsync, raises TimePicked and closes */
            STDMETHODIMP
            OnConfirmed() override
            {
                wf::TimeSpan OldTime = {};
                HRESULT Status = get_Time(&OldTime);
                if (FAILED(Status))
                    return Status;

                const wf::TimeSpan NewTime = { m_Presenter ? m_Presenter->Time() : OldTime.Duration };
                Status = put_Time(NewTime);
                if (FAILED(Status))
                    return Status;

                rt::ComPtr<IInspectable> Boxed;
                rt::ComPtr<wf::IReference<wf::TimeSpan>> Result;
                Status = BoxTimeSpan(NewTime, Boxed.Put());
                if (SUCCEEDED(Status))
                    Status = Boxed.As(Result);
                if (FAILED(Status))
                    return Status;
                m_Operation.Complete(Result.Get());

                auto Args = rt::Make<TimePickedEventArgs>(OldTime, NewTime);
                if (!Args)
                    return E_OUTOFMEMORY;
                m_TimePicked.Invoke(static_cast<wuxc::ITimePickerFlyout *>(this), static_cast<wuxc::ITimePickedEventArgs *>(Args.Get()));

                auto Flyout = Base<wuxcp::IFlyoutBase>();
                return Flyout ? Flyout->Hide() : E_NOINTERFACE;
            }

            STDMETHODIMP
            ShouldShowConfirmationButtons(
                _Out_ boolean *Result) override
            {
                if (!Result)
                    return E_POINTER;
                *Result = IsPhoneBlueApp();
                return S_OK;
            }

            STDMETHODIMP
            CreatePresenter(
                _COM_Outptr_ wuxc::IControl **Result) override
            {
                if (!Result)
                    return E_POINTER;
                *Result = nullptr;

                rt::ComPtr<wuxc::ITimePickerFlyoutPresenter> Created;
                HRESULT Status = TimePickerFlyoutPresenter::Create(nullptr, nullptr, Created.Put());
                if (SUCCEEDED(Status))
                    Status = static_cast<TimePickerFlyoutPresenter *>(Created.Get())->SetOwnerFlyout(Outer());
                if (FAILED(Status))
                    return Status;

                m_PresenterReference = Created;
                m_Presenter = static_cast<TimePickerFlyoutPresenter *>(Created.Get());
                return Created->QueryInterface(__uuidof(wuxc::IControl), reinterpret_cast<void **>(Result));
            }

        private:
            HRESULT
            OnOpening()
            {
                if (!m_Presenter)
                    return S_OK;

                wuxi::LastInputDeviceType Device = wuxi::LastInputDeviceType_None;
                HRESULT Status = GetLastInputDevice(&Device);
                if (SUCCEEDED(Status))
                    Status = m_Presenter->PullPropertiesFromOwner(this);
                if (SUCCEEDED(Status))
                    Status = m_Presenter->SetAcceptDismissButtonsVisibility(Device != wuxi::LastInputDeviceType_GamepadOrRemote);
                if (FAILED(Status) || IsPhoneBlueApp() || !m_Target)
                    return Status;
                return DateTimeFlyoutChrome::FitPresenter(m_Target.Get(), m_PresenterReference.Get());
            }

            HRESULT
            OnOpened()
            {
                if (IsPhoneBlueApp() || !m_PresenterReference)
                    return S_OK;

                auto Flyout = Base<wuxcp::IFlyoutBase>();
                if (!Flyout)
                    return E_NOINTERFACE;
                return m_Chrome.Open(Flyout.Get(), m_Target.Get(), m_PresenterReference.Get(), [this]() -> HRESULT {
                    return OnConfirmed();
                });
            }

            HRESULT
            OnClosed()
            {
                return m_Chrome.Close();
            }

            FlyoutOperation<TimeOperation> m_Operation;
            rt::EventSource<TimePickedHandler> m_TimePicked;
            rt::ComPtr<wuxc::ITimePickerFlyoutPresenter> m_PresenterReference;
            TimePickerFlyoutPresenter *m_Presenter = nullptr;
            rt::ComPtr<wux::IFrameworkElement> m_Target;
            DateTimeFlyoutChrome m_Chrome;
        };

        class TimePickerFlyoutFactory final
            : public rt::ActivationFactory<TimePickerFlyoutFactory, wuxc::ITimePickerFlyoutStatics>
        {
        public:
            static const wchar_t *ClassName() { return FlyoutClassName; }

            STDMETHODIMP
            ActivateInstance(
                _COM_Outptr_ IInspectable **Instance) override
            {
                if (!Instance)
                    return E_POINTER;
                *Instance = nullptr;

                wuxc::ITimePickerFlyout *Created = nullptr;
                const HRESULT Status = TimePickerFlyout::Create(nullptr, nullptr, &Created);
                if (SUCCEEDED(Status))
                    *Instance = Created;
                return Status;
            }

            STDMETHODIMP
            get_ClockIdentifierProperty(
                _COM_Outptr_ wux::IDependencyProperty **Value) override
            {
                return CopyProperty(ClockIdentifierProperty, Value);
            }

            STDMETHODIMP
            get_TimeProperty(
                _COM_Outptr_ wux::IDependencyProperty **Value) override
            {
                return CopyProperty(TimeProperty, Value);
            }

            STDMETHODIMP
            get_MinuteIncrementProperty(
                _COM_Outptr_ wux::IDependencyProperty **Value) override
            {
                return CopyProperty(MinuteIncrementProperty, Value);
            }

        private:
            static HRESULT
            CopyProperty(
                _In_ const rt::ComPtr<wux::IDependencyProperty> &Property,
                _COM_Outptr_ wux::IDependencyProperty **Value)
            {
                if (!Value)
                    return E_POINTER;
                *Value = nullptr;
                const HRESULT Status = EnsureTimeProperties();
                return FAILED(Status) ? Status : Property.CopyTo(Value);
            }
        };

        class TimePickerFlyoutPresenterFactory final
            : public rt::ActivationFactory<TimePickerFlyoutPresenterFactory, wuxc::ITimePickerFlyoutPresenterStatics2>
        {
        public:
            static const wchar_t *ClassName() { return PresenterClassName; }

            STDMETHODIMP
            get_IsDefaultShadowEnabledProperty(
                _COM_Outptr_ wux::IDependencyProperty **Value) override
            {
                if (!Value)
                    return E_POINTER;
                *Value = nullptr;
                const HRESULT Status = EnsurePresenterProperties();
                return FAILED(Status) ? Status : PresenterShadowProperty.CopyTo(Value);
            }
        };

        class TimePickedEventArgsFactory final : public rt::ActivationFactory<TimePickedEventArgsFactory>
        {
        public:
            static const wchar_t *ClassName() { return L"Windows.UI.Xaml.Controls.TimePickedEventArgs"; }

            STDMETHODIMP
            ActivateInstance(
                _COM_Outptr_ IInspectable **Instance) override
            {
                return rt::MakeAs<IInspectable>(new (std::nothrow) TimePickedEventArgs(), Instance);
            }
        };
    }

    HRESULT
    CreateTimePickerFlyout(
        _COM_Outptr_ wuxc::ITimePickerFlyout **Flyout)
    {
        return TimePickerFlyout::Create(nullptr, nullptr, Flyout);
    }

    HRESULT
    CreateTimePickerFlyoutFactory(
        _COM_Outptr_ IActivationFactory **Factory)
    {
        return rt::CreateFactory<TimePickerFlyoutFactory>(Factory);
    }

    HRESULT
    CreateTimePickerFlyoutPresenterFactory(
        _COM_Outptr_ IActivationFactory **Factory)
    {
        return rt::CreateFactory<TimePickerFlyoutPresenterFactory>(Factory);
    }

    HRESULT
    CreateTimePickedEventArgsFactory(
        _COM_Outptr_ IActivationFactory **Factory)
    {
        return rt::CreateFactory<TimePickedEventArgsFactory>(Factory);
    }
}
