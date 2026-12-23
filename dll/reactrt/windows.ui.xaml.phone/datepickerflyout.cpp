/*
 * PROJECT:     ReactOS Windows.UI.Xaml.Phone
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     DatePickerFlyout, its presenter and items, and DatePickedEventArgs
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "phone.hpp"

namespace phone
{
    namespace
    {
        constexpr PCWSTR FlyoutClassName = L"Windows.UI.Xaml.Controls.DatePickerFlyout";
        constexpr PCWSTR PresenterClassName = L"Windows.UI.Xaml.Controls.DatePickerFlyoutPresenter";
        constexpr PCWSTR ItemClassName = L"Windows.UI.Xaml.Controls.DatePickerFlyoutItem";
        constexpr PCWSTR GregorianCalendar = L"GregorianCalendar";

        using DateOperation = wf::IAsyncOperation<wf::IReference<wf::DateTime> *>;
        using DatePickedHandler = wf::ITypedEventHandler<wuxc::DatePickerFlyout *, wuxc::DatePickedEventArgs *>;

        std::mutex PropertyLock;
        rt::ComPtr<wux::IDependencyProperty> CalendarIdentifierProperty;
        rt::ComPtr<wux::IDependencyProperty> DateProperty;
        rt::ComPtr<wux::IDependencyProperty> DayVisibleProperty;
        rt::ComPtr<wux::IDependencyProperty> MonthVisibleProperty;
        rt::ComPtr<wux::IDependencyProperty> YearVisibleProperty;
        rt::ComPtr<wux::IDependencyProperty> MinYearProperty;
        rt::ComPtr<wux::IDependencyProperty> MaxYearProperty;
        rt::ComPtr<wux::IDependencyProperty> DayFormatProperty;
        rt::ComPtr<wux::IDependencyProperty> MonthFormatProperty;
        rt::ComPtr<wux::IDependencyProperty> YearFormatProperty;
        rt::ComPtr<wux::IDependencyProperty> PresenterShadowProperty;
        rt::ComPtr<wux::IDependencyProperty> PrimaryTextProperty;
        rt::ComPtr<wux::IDependencyProperty> SecondaryTextProperty;

        /* Gregorian calendar of the user, shared by the default values */
        std::mutex DefaultCalendarLock;
        rt::ComPtr<wg::ICalendar> DefaultCalendar;

        /* Today moved by a number of years, boxed */
        HRESULT
        GetDefaultDate(
            _In_ INT32 YearOffset,
            _COM_Outptr_ IInspectable **Boxed)
        {
            *Boxed = nullptr;

            std::scoped_lock Lock(DefaultCalendarLock);
            HRESULT Status = S_OK;
            if (!DefaultCalendar)
            {
                Status = CreateUserCalendar(rt::StringReference(GregorianCalendar).Get(), DefaultCalendar);
                if (FAILED(Status))
                    return Status;
            }

            wf::DateTime Date = {};
            Status = DefaultCalendar->SetToNow();
            if (SUCCEEDED(Status) && YearOffset)
                Status = DefaultCalendar->AddYears(YearOffset);
            if (SUCCEEDED(Status))
                Status = DefaultCalendar->GetDateTime(&Date);
            return FAILED(Status) ? Status : BoxDateTime(Date, Boxed);
        }

        HRESULT
        EnsureDateProperties()
        {
            std::scoped_lock Lock(PropertyLock);
            if (YearFormatProperty)
                return S_OK;

            HRESULT Status = EnsurePickerFlyoutBaseProperties();
            if (FAILED(Status))
                return Status;

            rt::ComPtr<IInspectable> DefaultCalendarName;
            rt::ComPtr<IInspectable> DefaultDate;
            rt::ComPtr<IInspectable> DefaultVisible;
            rt::ComPtr<IInspectable> DefaultMinYear;
            rt::ComPtr<IInspectable> DefaultMaxYear;
            rt::ComPtr<IInspectable> DefaultDayFormat;
            rt::ComPtr<IInspectable> DefaultMonthFormat;
            rt::ComPtr<IInspectable> DefaultYearFormat;
            Status = BoxString(rt::StringReference(GregorianCalendar).Get(), DefaultCalendarName.Put());
            if (SUCCEEDED(Status))
                Status = GetDefaultDate(0, DefaultDate.Put());
            if (SUCCEEDED(Status))
                Status = BoxBoolean(true, DefaultVisible.Put());
            if (SUCCEEDED(Status))
                Status = GetDefaultDate(-50, DefaultMinYear.Put());
            if (SUCCEEDED(Status))
                Status = GetDefaultDate(50, DefaultMaxYear.Put());
            if (SUCCEEDED(Status))
                Status = BoxString(rt::StringReference(L"day").Get(), DefaultDayFormat.Put());
            if (SUCCEEDED(Status))
                Status = BoxString(rt::StringReference(L"{month.full}").Get(), DefaultMonthFormat.Put());
            if (SUCCEEDED(Status))
                Status = BoxString(rt::StringReference(L"year.full").Get(), DefaultYearFormat.Put());
            if (FAILED(Status))
                return Status;

            struct Registration
            {
                PCWSTR Name;
                PCWSTR Type;
                IInspectable *Default;
                rt::ComPtr<wux::IDependencyProperty> *Property;
            };
            const Registration Properties[] = {
                { L"CalendarIdentifier", L"Windows.Foundation.String", DefaultCalendarName.Get(), &CalendarIdentifierProperty },
                { L"Date", L"Windows.Foundation.DateTime", DefaultDate.Get(), &DateProperty },
                { L"DayVisible", L"Windows.Foundation.Boolean", DefaultVisible.Get(), &DayVisibleProperty },
                { L"MonthVisible", L"Windows.Foundation.Boolean", DefaultVisible.Get(), &MonthVisibleProperty },
                { L"YearVisible", L"Windows.Foundation.Boolean", DefaultVisible.Get(), &YearVisibleProperty },
                { L"MinYear", L"Windows.Foundation.DateTime", DefaultMinYear.Get(), &MinYearProperty },
                { L"MaxYear", L"Windows.Foundation.DateTime", DefaultMaxYear.Get(), &MaxYearProperty },
                { L"DayFormat", L"Windows.Foundation.String", DefaultDayFormat.Get(), &DayFormatProperty },
                { L"MonthFormat", L"Windows.Foundation.String", DefaultMonthFormat.Get(), &MonthFormatProperty },
                { L"YearFormat", L"Windows.Foundation.String", DefaultYearFormat.Get(), &YearFormatProperty },
            };

            rt::ComPtr<wux::IDependencyProperty> Registered[ARRAYSIZE(Properties)];
            for (size_t Index = 0; Index < ARRAYSIZE(Properties); Index++)
            {
                Status = RegisterProperty(Properties[Index].Name, Properties[Index].Type, FlyoutClassName, false, Properties[Index].Default, nullptr, Registered[Index]);
                if (FAILED(Status))
                    return Status;
            }

            /* The year format goes last, it marks the set as complete */
            for (size_t Index = 0; Index < ARRAYSIZE(Properties); Index++)
                *Properties[Index].Property = Registered[Index];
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

        HRESULT
        EnsureItemProperties()
        {
            std::scoped_lock Lock(PropertyLock);
            if (SecondaryTextProperty)
                return S_OK;

            rt::ComPtr<wux::IDependencyProperty> Primary;
            rt::ComPtr<wux::IDependencyProperty> Secondary;
            HRESULT Status = RegisterProperty(L"PrimaryText", L"Windows.Foundation.String", ItemClassName, false, nullptr, nullptr, Primary);
            if (SUCCEEDED(Status))
                Status = RegisterProperty(L"SecondaryText", L"Windows.Foundation.String", ItemClassName, false, nullptr, nullptr, Secondary);
            if (FAILED(Status))
                return Status;

            PrimaryTextProperty = Primary;
            SecondaryTextProperty = Secondary;
            return S_OK;
        }

        HRESULT
        GetStringProperty(
            _In_ IInspectable *Object,
            _In_ wux::IDependencyProperty *Property,
            _Out_ HSTRING *Value)
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;

            rt::ComPtr<IInspectable> Boxed;
            const HRESULT Status = GetPropertyValue(Object, Property, Boxed.Put());
            return FAILED(Status) ? Status : UnboxString(Boxed.Get(), Value);
        }

        HRESULT
        SetStringProperty(
            _In_ IInspectable *Object,
            _In_ wux::IDependencyProperty *Property,
            _In_opt_ HSTRING Value)
        {
            rt::ComPtr<IInspectable> Boxed;
            const HRESULT Status = BoxString(Value, Boxed.Put());
            return FAILED(Status) ? Status : SetPropertyValue(Object, Property, Boxed.Get());
        }

        HRESULT
        GetBooleanProperty(
            _In_ IInspectable *Object,
            _In_ wux::IDependencyProperty *Property,
            _Out_ boolean *Value)
        {
            if (!Value)
                return E_POINTER;
            *Value = FALSE;

            rt::ComPtr<IInspectable> Boxed;
            const HRESULT Status = GetPropertyValue(Object, Property, Boxed.Put());
            return FAILED(Status) ? Status : UnboxBoolean(Boxed.Get(), Value);
        }

        HRESULT
        SetBooleanProperty(
            _In_ IInspectable *Object,
            _In_ wux::IDependencyProperty *Property,
            _In_ boolean Value)
        {
            rt::ComPtr<IInspectable> Boxed;
            const HRESULT Status = BoxBoolean(Value != FALSE, Boxed.Put());
            return FAILED(Status) ? Status : SetPropertyValue(Object, Property, Boxed.Get());
        }

        HRESULT
        GetDateProperty(
            _In_ IInspectable *Object,
            _In_ wux::IDependencyProperty *Property,
            _Out_ wf::DateTime *Value)
        {
            if (!Value)
                return E_POINTER;
            *Value = {};

            rt::ComPtr<IInspectable> Boxed;
            const HRESULT Status = GetPropertyValue(Object, Property, Boxed.Put());
            return FAILED(Status) ? Status : UnboxDateTime(Boxed.Get(), Value);
        }

        HRESULT
        SetDateProperty(
            _In_ IInspectable *Object,
            _In_ wux::IDependencyProperty *Property,
            _In_ wf::DateTime Value)
        {
            rt::ComPtr<IInspectable> Boxed;
            const HRESULT Status = BoxDateTime(Value, Boxed.Put());
            return FAILED(Status) ? Status : SetPropertyValue(Object, Property, Boxed.Get());
        }

        INT64
        ClampTicks(
            _In_ INT64 Value,
            _In_ INT64 Low,
            _In_ INT64 High)
        {
            if (Value < Low)
                return Low;
            return Value > High ? High : Value;
        }

        rt::ComPtr<wux::IDependencyProperty> OldDateProperty;
        rt::ComPtr<wux::IDependencyProperty> NewDateProperty;

        HRESULT
        EnsurePickedProperties()
        {
            std::scoped_lock Lock(PropertyLock);
            HRESULT Status = S_OK;
            if (!OldDateProperty)
                Status = RegisterProperty(L"OldDate", L"Windows.Foundation.DateTime", L"Windows.UI.Xaml.Controls.DatePickedEventArgs", false, nullptr, nullptr, OldDateProperty);
            if (SUCCEEDED(Status) && !NewDateProperty)
                Status = RegisterProperty(L"NewDate", L"Windows.Foundation.DateTime", L"Windows.UI.Xaml.Controls.DatePickedEventArgs", false, nullptr, nullptr, NewDateProperty);
            return Status;
        }

        /* Both dates live in dependency properties of a composed DependencyObject */
        class DatePickedEventArgs final : public Composable<DatePickedEventArgs, wuxc::IDatePickedEventArgs>
        {
        public:
            static const wchar_t *ClassName() { return L"Windows.UI.Xaml.Controls.DatePickedEventArgs"; }

            HRESULT
            Initialize()
            {
                const HRESULT Status = EnsurePickedProperties();
                if (FAILED(Status))
                    return Status;
                return ComposeBase<wux::IDependencyObjectFactory, wux::IDependencyObject>(L"Windows.UI.Xaml.DependencyObject");
            }

            STDMETHODIMP
            get_OldDate(
                _Out_ wf::DateTime *Value) override
            {
                return ReadDate(OldDateProperty.Get(), Value);
            }

            STDMETHODIMP
            get_NewDate(
                _Out_ wf::DateTime *Value) override
            {
                return ReadDate(NewDateProperty.Get(), Value);
            }

            HRESULT
            SetDates(
                _In_ wf::DateTime OldDate,
                _In_ wf::DateTime NewDate)
            {
                auto Object = Base<wux::IDependencyObject>();
                if (!Object)
                    return E_NOINTERFACE;
                const HRESULT Status = SetDateProperty(Object.Get(), OldDateProperty.Get(), OldDate);
                return FAILED(Status) ? Status : SetDateProperty(Object.Get(), NewDateProperty.Get(), NewDate);
            }

        private:
            HRESULT
            ReadDate(
                _In_ wux::IDependencyProperty *Property,
                _Out_ wf::DateTime *Value)
            {
                if (!Value)
                    return E_POINTER;
                auto Object = Base<wux::IDependencyObject>();
                if (!Object)
                    return E_NOINTERFACE;

                rt::ComPtr<IInspectable> Boxed;
                rt::ComPtr<wf::IReference<wf::DateTime>> Date;
                HRESULT Status = Object->GetValue(Property, Boxed.Put());
                if (SUCCEEDED(Status))
                    Status = Boxed ? Boxed.As(Date) : E_POINTER;
                return FAILED(Status) ? Status : Date->get_Value(Value);
            }
        };

        /* Row of a date or time column; data bound by the looping selector's item template */
        class DatePickerFlyoutItem final
            : public Composable<DatePickerFlyoutItem, wuxc::IDatePickerFlyoutItem, wuxd::ICustomPropertyProvider>
        {
        public:
            static const wchar_t *ClassName() { return ItemClassName; }

            HRESULT
            Initialize()
            {
                const HRESULT Status = EnsureItemProperties();
                if (FAILED(Status))
                    return Status;
                return ComposeBase<wux::IDependencyObjectFactory, wux::IDependencyObject>(L"Windows.UI.Xaml.DependencyObject");
            }

            STDMETHODIMP
            get_PrimaryText(
                _Out_ HSTRING *Value) override
            {
                return GetStringProperty(Outer(), PrimaryTextProperty.Get(), Value);
            }

            STDMETHODIMP
            put_PrimaryText(
                _In_opt_ HSTRING Value) override
            {
                return SetStringProperty(Outer(), PrimaryTextProperty.Get(), Value);
            }

            STDMETHODIMP
            get_SecondaryText(
                _Out_ HSTRING *Value) override
            {
                return GetStringProperty(Outer(), SecondaryTextProperty.Get(), Value);
            }

            STDMETHODIMP
            put_SecondaryText(
                _In_opt_ HSTRING Value) override
            {
                return SetStringProperty(Outer(), SecondaryTextProperty.Get(), Value);
            }

            /* The item exposes no custom properties, only its text */
            STDMETHODIMP
            GetCustomProperty(
                _In_opt_ HSTRING Name,
                _Outptr_result_maybenull_ wuxd::ICustomProperty **Result) override
            {
                if (!Name)
                {
                    RoOriginateError(E_INVALIDARG, rt::StringReference(L"name").Get());
                    return E_INVALIDARG;
                }
                *Result = nullptr;
                return S_OK;
            }

            STDMETHODIMP
            GetIndexedProperty(
                _In_opt_ HSTRING Name,
                _In_ wuxint::TypeName Type,
                _Outptr_result_maybenull_ wuxd::ICustomProperty **Result) override
            {
                UNREFERENCED_PARAMETER(Type);
                return GetCustomProperty(Name, Result);
            }

            /* Both texts separated by a space, or whichever one is set */
            STDMETHODIMP
            GetStringRepresentation(
                _Out_ HSTRING *Result) override
            {
                if (!Result)
                    return E_POINTER;
                *Result = nullptr;

                rt::String Primary;
                rt::String Secondary;
                HRESULT Status = get_PrimaryText(Primary.Put());
                if (SUCCEEDED(Status))
                    Status = get_SecondaryText(Secondary.Put());
                if (FAILED(Status))
                    return Status;

                if (Secondary.Empty())
                    return Primary.CopyTo(Result);
                if (Primary.Empty())
                    return Secondary.CopyTo(Result);

                try
                {
                    std::wstring Joined(Primary.View());
                    Joined += L' ';
                    Joined += Secondary.View();
                    return rt::MakeString(Joined, Result);
                }
                catch (...)
                {
                    return E_OUTOFMEMORY;
                }
            }

            STDMETHODIMP
            get_Type(
                _Out_ wuxint::TypeName *Value) override
            {
                if (!Value)
                    return E_POINTER;
                Value->Kind = wuxint::TypeKind_Primitive;
                return rt::MakeString(ItemClassName, &Value->Name);
            }
        };

        /*
         * Day, month and year columns, each a LoopingSelector placed in the picker grid in the order
         * the user's locale writes a date. The years run from MinYear to MaxYear of the owner.
         */
        class DatePickerFlyoutPresenter final
            : public Composable<DatePickerFlyoutPresenter,
                                wuxc::IDatePickerFlyoutPresenter,
                                wuxc::IDatePickerFlyoutPresenter2,
                                FrameworkElementOverrides<DatePickerFlyoutPresenter>,
                                ControlOverrides<DatePickerFlyoutPresenter>,
                                UIElementOverrides<DatePickerFlyoutPresenter>>
        {
        public:
            static const wchar_t *ClassName() { return PresenterClassName; }

            STDMETHODIMP
            OnCreateAutomationPeer(
                _COM_Outptr_result_maybenull_ wuxap::IAutomationPeer **Result) override
            {
                return CreatePresenterAutomationPeer(PresenterPeerKind::DatePicker, Outer(), Result);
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
                return GetBooleanProperty(Outer(), PresenterShadowProperty.Get(), Value);
            }

            STDMETHODIMP
            put_IsDefaultShadowEnabled(
                _In_ boolean Value) override
            {
                return SetBooleanProperty(Outer(), PresenterShadowProperty.Get(), Value);
            }

            STDMETHODIMP OnApplyTemplate() override;

            STDMETHODIMP
            OnKeyDown(
                _In_ wuxi::IKeyRoutedEventArgs *Args) override
            {
                return MoveColumnFocus(Args, m_ColumnControls[0].Get(), m_ColumnControls[1].Get(), m_ColumnControls[2].Get(), m_ContentPanel.Get());
            }

            HRESULT PullPropertiesFromOwner(_In_ wuxc::IDatePickerFlyout *Owner);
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

            wf::DateTime Date() const noexcept { return m_Date; }

        private:
            HRESULT UpdateState();
            HRESULT RefreshSetup();
            HRESULT RefreshSources(_In_ bool Days, _In_ bool Months, _In_ bool Years);
            HRESULT ClearSelectors(_In_ bool Days, _In_ bool Months, _In_ bool Years);
            HRESULT UpdateOrderAndLayout();
            HRESULT GetOrder(_Out_ INT32 *Year, _Out_ INT32 *Month, _Out_ INT32 *Day, _Out_ bool *RightToLeft);
            HRESULT GetYearDifference(_In_ wg::ICalendar *From, _In_ wg::ICalendar *To, _Out_ INT32 *Difference);
            HRESULT GetIndices(_Out_ INT32 *Year, _Out_ INT32 *Month, _Out_ INT32 *Day);
            HRESULT GetDateFromIndices(_In_ INT32 Year, _In_ INT32 Month, _In_ INT32 Day, _Out_ wf::DateTime *Date);
            HRESULT SetDate(_In_ wf::DateTime Date);
            HRESULT OnDateChanged(_In_ wf::DateTime OldDate, _In_ wf::DateTime NewDate);
            HRESULT OnSelectionChanged();
            HRESULT CreateFormatter(_In_ HSTRING Template, _Out_ rt::ComPtr<wgd::IDateTimeFormatter> &Formatter);
            HRESULT GetDayFormatters(_Out_ rt::ComPtr<wgd::IDateTimeFormatter> &Primary, _Out_ rt::ComPtr<wgd::IDateTimeFormatter> &Secondary);
            HRESULT GetMonthFormatters(_Out_ rt::ComPtr<wgd::IDateTimeFormatter> &Primary, _Out_ rt::ComPtr<wgd::IDateTimeFormatter> &Secondary);
            HRESULT GetYearFormatter(_Out_ rt::ComPtr<wgd::IDateTimeFormatter> &Formatter);
            void ClearFormatters();
            HRESULT AppendItem(_In_ wgd::IDateTimeFormatter *Primary, _In_opt_ wgd::IDateTimeFormatter *Secondary, _In_ wfc::IVector<IInspectable *> *Items);
            HRESULT GenerateDays(_In_ INT32 YearOffset, _In_ INT32 MonthOffset);
            HRESULT GenerateMonths(_In_ INT32 YearOffset);
            HRESULT GenerateYears();
            HRESULT UpdateTitle();
            HRESULT CreateSelector(_In_ const wux::Thickness &Padding, _In_ wux::HorizontalAlignment Alignment, _In_z_ PCWSTR Name, _In_ bool Loop, _In_ INT32 ItemHeight, _In_opt_ wuxc::IBorder *Host, _In_opt_ wfc::IVector<wux::UIElement *> *Children, _Out_ rt::ComPtr<wuxcp::ILoopingSelector> &Selector);
            HRESULT WatchSelector(_In_ wuxcp::ILoopingSelector *Selector, _In_ UINT NameId, _In_z_ PCWSTR AutomationId, _Out_ EventRegistrationToken *Token);
            void ReleaseTemplateParts();

            rt::ComPtr<wg::ICalendar> m_Calendar;
            rt::ComPtr<wg::ICalendar> m_ScratchCalendar;
            rt::String m_CalendarId;
            rt::String m_Title;
            rt::String m_DayFormat;
            rt::String m_MonthFormat;
            rt::String m_YearFormat;
            bool m_DayVisible = true;
            bool m_MonthVisible = true;
            bool m_YearVisible = true;
            bool m_Updating = false;
            bool m_HasYearRange = false;
            bool m_AcceptDismissVisible = true;
            INT64 m_MinYear = 0;
            INT64 m_MaxYear = 0;
            INT64 m_StartDate = 0;
            INT64 m_EndDate = 0;
            INT32 m_YearCount = 0;
            wf::DateTime m_Date = {};

            rt::ComPtr<wgd::IDateTimeFormatter> m_YearFormatter;
            rt::String m_YearFormatterCalendar;
            rt::ComPtr<wgd::IDateTimeFormatter> m_MonthFormatter;
            rt::ComPtr<wgd::IDateTimeFormatter> m_MonthSecondaryFormatter;
            rt::String m_MonthFormatterCalendar;
            rt::ComPtr<wgd::IDateTimeFormatter> m_DayFormatter;
            rt::ComPtr<wgd::IDateTimeFormatter> m_DaySecondaryFormatter;
            rt::String m_DayFormatterCalendar;

            rt::ComPtr<wfc::IVector<IInspectable *>> m_Days;
            rt::ComPtr<wfc::IVector<IInspectable *>> m_Months;
            rt::ComPtr<wfc::IVector<IInspectable *>> m_Years;

            rt::ComPtr<wuxcp::ILoopingSelector> m_DaySelector;
            rt::ComPtr<wuxcp::ILoopingSelector> m_MonthSelector;
            rt::ComPtr<wuxcp::ILoopingSelector> m_YearSelector;
            EventRegistrationToken m_DayToken{};
            EventRegistrationToken m_MonthToken{};
            EventRegistrationToken m_YearToken{};

            rt::ComPtr<wuxc::IBorder> m_Background;
            rt::ComPtr<wuxc::ITextBlock> m_TitlePresenter;
            rt::ComPtr<wuxc::IBorder> m_Hosts[3];
            rt::ComPtr<wux::IFrameworkElement> m_ContentPanel;
            rt::ComPtr<wuxc::IGrid> m_PickerHostGrid;
            rt::ComPtr<wuxc::IColumnDefinition> m_DayColumn;
            rt::ComPtr<wuxc::IColumnDefinition> m_MonthColumn;
            rt::ComPtr<wuxc::IColumnDefinition> m_YearColumn;
            rt::ComPtr<wuxc::IColumnDefinition> m_FirstSpacerColumn;
            rt::ComPtr<wuxc::IColumnDefinition> m_SecondSpacerColumn;
            rt::ComPtr<wux::IUIElement> m_FirstSpacing;
            rt::ComPtr<wux::IUIElement> m_SecondSpacing;
            rt::ComPtr<wux::IUIElement> m_AcceptDismissHost;
            rt::ComPtr<wux::IUIElement> m_AcceptButton;
            rt::ComPtr<wux::IUIElement> m_DismissButton;
            rt::ComPtr<wuxc::IControl> m_ColumnControls[3];
        };

        /* Formatter for a template in the presenter's calendar */
        HRESULT
        DatePickerFlyoutPresenter::CreateFormatter(
            _In_ HSTRING Template,
            _Out_ rt::ComPtr<wgd::IDateTimeFormatter> &Formatter)
        {
            return CreateContextFormatter(Template, m_CalendarId.Get(), nullptr, Formatter);
        }

        void
        DatePickerFlyoutPresenter::ClearFormatters()
        {
            m_DayFormatter.Reset();
            m_DaySecondaryFormatter.Reset();
            m_MonthFormatter.Reset();
            m_MonthSecondaryFormatter.Reset();
            m_YearFormatter.Reset();
        }

        /*
         * Phone 8.1 apps show the number with the weekday below it. Elsewhere the owner's format is
         * used, and apps from before Windows 10 repeat it as the second line.
         */
        HRESULT
        DatePickerFlyoutPresenter::GetDayFormatters(
            _Out_ rt::ComPtr<wgd::IDateTimeFormatter> &Primary,
            _Out_ rt::ComPtr<wgd::IDateTimeFormatter> &Secondary)
        {
            if (!m_DayFormatter || rt::View(m_DayFormatterCalendar.Get()) != m_CalendarId.View())
            {
                m_DayFormatter.Reset();
                m_DaySecondaryFormatter.Reset();

                HRESULT Status;
                if (IsPhoneBlueApp())
                {
                    Status = CreateFormatter(rt::StringReference(L"{day.integer(2)}").Get(), m_DayFormatter);
                    if (SUCCEEDED(Status))
                        Status = CreateFormatter(rt::StringReference(L"{dayofweek.full}").Get(), m_DaySecondaryFormatter);
                }
                else
                {
                    Status = CreateFormatter(m_DayFormat.Get(), m_DayFormatter);
                    if (SUCCEEDED(Status) && IsLegacyApp())
                        m_DaySecondaryFormatter = m_DayFormatter;
                }
                if (SUCCEEDED(Status))
                    Status = m_DayFormatterCalendar.Duplicate(m_CalendarId.Get());
                if (FAILED(Status))
                    return Status;
            }

            Primary = m_DayFormatter;
            Secondary = m_DaySecondaryFormatter;
            return S_OK;
        }

        HRESULT
        DatePickerFlyoutPresenter::GetMonthFormatters(
            _Out_ rt::ComPtr<wgd::IDateTimeFormatter> &Primary,
            _Out_ rt::ComPtr<wgd::IDateTimeFormatter> &Secondary)
        {
            if (!m_MonthFormatter || rt::View(m_MonthFormatterCalendar.Get()) != m_CalendarId.View())
            {
                m_MonthFormatter.Reset();
                m_MonthSecondaryFormatter.Reset();

                HRESULT Status;
                if (IsPhoneBlueApp())
                {
                    Status = CreateFormatter(rt::StringReference(L"{month.integer(2)}").Get(), m_MonthFormatter);
                    if (SUCCEEDED(Status))
                        Status = CreateFormatter(rt::StringReference(L"{month.full}").Get(), m_MonthSecondaryFormatter);
                }
                else
                {
                    Status = CreateFormatter(m_MonthFormat.Get(), m_MonthFormatter);
                    if (SUCCEEDED(Status) && IsLegacyApp())
                        m_MonthSecondaryFormatter = m_MonthFormatter;
                }
                if (SUCCEEDED(Status))
                    Status = m_MonthFormatterCalendar.Duplicate(m_CalendarId.Get());
                if (FAILED(Status))
                    return Status;
            }

            Primary = m_MonthFormatter;
            Secondary = m_MonthSecondaryFormatter;
            return S_OK;
        }

        HRESULT
        DatePickerFlyoutPresenter::GetYearFormatter(
            _Out_ rt::ComPtr<wgd::IDateTimeFormatter> &Formatter)
        {
            if (!m_YearFormatter || rt::View(m_YearFormatterCalendar.Get()) != m_CalendarId.View())
            {
                m_YearFormatter.Reset();

                HRESULT Status;
                if (IsPhoneBlueApp())
                    Status = CreateFormatter(rt::StringReference(L"{year.full}").Get(), m_YearFormatter);
                else
                    Status = CreateFormatter(m_YearFormat.Get(), m_YearFormatter);
                if (SUCCEEDED(Status))
                    Status = m_YearFormatterCalendar.Duplicate(m_CalendarId.Get());
                if (FAILED(Status))
                    return Status;
            }

            Formatter = m_YearFormatter;
            return S_OK;
        }

        /* Formats the calendar's current date into a new row */
        HRESULT
        DatePickerFlyoutPresenter::AppendItem(
            _In_ wgd::IDateTimeFormatter *Primary,
            _In_opt_ wgd::IDateTimeFormatter *Secondary,
            _In_ wfc::IVector<IInspectable *> *Items)
        {
            wf::DateTime Date = {};
            HRESULT Status = m_Calendar->GetDateTime(&Date);
            if (FAILED(Status))
                return Status;

            rt::ComPtr<wuxc::IDatePickerFlyoutItem> Item;
            rt::String Text;
            Status = CreateDatePickerFlyoutItem(Item.Put());
            if (SUCCEEDED(Status))
                Status = Primary->Format(Date, Text.Put());
            if (SUCCEEDED(Status))
                Status = Item->put_PrimaryText(Text.Get());
            if (SUCCEEDED(Status) && Secondary)
            {
                Status = Secondary->Format(Date, Text.Put());
                if (SUCCEEDED(Status))
                    Status = Item->put_SecondaryText(Text.Get());
            }
            if (FAILED(Status))
                return Status;
            return Items->Append(static_cast<IInspectable *>(Item.Get()));
        }

        HRESULT
        DatePickerFlyoutPresenter::GenerateDays(
            _In_ INT32 YearOffset,
            _In_ INT32 MonthOffset)
        {
            rt::ComPtr<wgd::IDateTimeFormatter> Primary;
            rt::ComPtr<wgd::IDateTimeFormatter> Secondary;
            HRESULT Status = GetDayFormatters(Primary, Secondary);
            if (SUCCEEDED(Status))
                Status = m_Calendar->SetDateTime(wf::DateTime{ m_StartDate });
            if (SUCCEEDED(Status))
                Status = m_Calendar->AddYears(YearOffset);
            if (FAILED(Status))
                return Status;

            INT32 FirstMonth = 0;
            INT32 Count = 0;
            INT32 FirstDay = 0;
            Status = m_Calendar->get_FirstMonthInThisYear(&FirstMonth);
            if (SUCCEEDED(Status))
                Status = m_Calendar->put_Month(FirstMonth);
            if (SUCCEEDED(Status))
                Status = m_Calendar->AddMonths(MonthOffset);
            if (SUCCEEDED(Status))
                Status = m_Calendar->get_NumberOfDaysInThisMonth(&Count);
            if (SUCCEEDED(Status))
                Status = m_Calendar->get_FirstDayInThisMonth(&FirstDay);
            if (SUCCEEDED(Status))
                Status = m_Days->Clear();

            for (INT32 Index = 0; SUCCEEDED(Status) && Index < Count; Index++)
            {
                Status = m_Calendar->put_Day(FirstDay + Index);
                if (SUCCEEDED(Status))
                    Status = AppendItem(Primary.Get(), Secondary.Get(), m_Days.Get());
            }
            return Status;
        }

        HRESULT
        DatePickerFlyoutPresenter::GenerateMonths(
            _In_ INT32 YearOffset)
        {
            rt::ComPtr<wgd::IDateTimeFormatter> Primary;
            rt::ComPtr<wgd::IDateTimeFormatter> Secondary;
            HRESULT Status = GetMonthFormatters(Primary, Secondary);
            if (SUCCEEDED(Status))
                Status = m_Calendar->SetDateTime(wf::DateTime{ m_StartDate });
            if (SUCCEEDED(Status))
                Status = m_Calendar->AddYears(YearOffset);
            if (FAILED(Status))
                return Status;

            INT32 Count = 0;
            INT32 FirstMonth = 0;
            Status = m_Calendar->get_NumberOfMonthsInThisYear(&Count);
            if (SUCCEEDED(Status))
                Status = m_Calendar->get_FirstMonthInThisYear(&FirstMonth);
            if (SUCCEEDED(Status))
                Status = m_Months->Clear();

            /* Counted from the first month each time, as some calendars wrap their months */
            for (INT32 Index = 0; SUCCEEDED(Status) && Index < Count; Index++)
            {
                Status = m_Calendar->put_Month(FirstMonth);
                if (SUCCEEDED(Status))
                    Status = m_Calendar->AddMonths(Index);
                if (SUCCEEDED(Status))
                    Status = AppendItem(Primary.Get(), Secondary.Get(), m_Months.Get());
            }
            return Status;
        }

        HRESULT
        DatePickerFlyoutPresenter::GenerateYears()
        {
            rt::ComPtr<wgd::IDateTimeFormatter> Formatter;
            HRESULT Status = GetYearFormatter(Formatter);
            if (SUCCEEDED(Status))
                Status = m_Years->Clear();

            for (INT32 Index = 0; SUCCEEDED(Status) && Index < m_YearCount; Index++)
            {
                Status = m_Calendar->SetDateTime(wf::DateTime{ m_StartDate });
                if (SUCCEEDED(Status))
                    Status = m_Calendar->AddYears(Index);
                if (SUCCEEDED(Status))
                    Status = AppendItem(Formatter.Get(), nullptr, m_Years.Get());
            }
            return Status;
        }

        HRESULT
        DatePickerFlyoutPresenter::ClearSelectors(
            _In_ bool Days,
            _In_ bool Months,
            _In_ bool Years)
        {
            HRESULT Status = S_OK;
            if (m_DaySelector && Days)
                Status = m_DaySelector->put_Items(nullptr);
            if (SUCCEEDED(Status) && m_MonthSelector && Months)
                Status = m_MonthSelector->put_Items(nullptr);
            if (SUCCEEDED(Status) && m_YearSelector && Years)
                Status = m_YearSelector->put_Items(nullptr);
            return Status;
        }

        /* Counts the years from one calendar's date to the other's, moving the first one along */
        HRESULT
        DatePickerFlyoutPresenter::GetYearDifference(
            _In_ wg::ICalendar *From,
            _In_ wg::ICalendar *To,
            _Out_ INT32 *Difference)
        {
            *Difference = 0;

            rt::String FromSystem;
            rt::String ToSystem;
            HRESULT Status = From->GetCalendarSystem(FromSystem.Put());
            if (SUCCEEDED(Status))
                Status = To->GetCalendarSystem(ToSystem.Put());
            if (FAILED(Status))
                return Status;
            if (FromSystem.View() != ToSystem.View())
                return E_FAIL;

            INT32 FromEra = 0;
            INT32 ToEra = 0;
            INT32 FromYear = 0;
            INT32 ToYear = 0;
            Status = From->get_Era(&FromEra);
            if (SUCCEEDED(Status))
                Status = To->get_Era(&ToEra);
            if (SUCCEEDED(Status))
                Status = From->get_Year(&FromYear);
            if (SUCCEEDED(Status))
                Status = To->get_Year(&ToYear);

            while (SUCCEEDED(Status) && (FromEra != ToEra || FromYear != ToYear))
            {
                Status = From->AddYears(1);
                if (FAILED(Status))
                    break;
                ++*Difference;
                Status = From->get_Era(&FromEra);
                if (SUCCEEDED(Status))
                    Status = From->get_Year(&FromYear);
            }
            return Status;
        }

        /* Rows that show the current date, which is first brought into the year range */
        HRESULT
        DatePickerFlyoutPresenter::GetIndices(
            _Out_ INT32 *Year,
            _Out_ INT32 *Month,
            _Out_ INT32 *Day)
        {
            *Year = 0;
            *Month = 0;
            *Day = 0;
            if (!m_Calendar || !m_ScratchCalendar)
                return E_UNEXPECTED;

            HRESULT Status = m_ScratchCalendar->SetDateTime(wf::DateTime{ ClampTicks(m_Date.UniversalTime, m_StartDate, m_EndDate) });
            if (SUCCEEDED(Status))
                Status = m_Calendar->SetDateTime(wf::DateTime{ m_StartDate });
            if (SUCCEEDED(Status))
                Status = GetYearDifference(m_Calendar.Get(), m_ScratchCalendar.Get(), Year);
            if (FAILED(Status))
                return Status;

            INT32 FirstMonth = 0;
            INT32 CurrentMonth = 0;
            INT32 MonthCount = 0;
            Status = m_ScratchCalendar->get_FirstMonthInThisYear(&FirstMonth);
            if (SUCCEEDED(Status))
                Status = m_ScratchCalendar->get_Month(&CurrentMonth);
            if (SUCCEEDED(Status))
                Status = m_ScratchCalendar->get_NumberOfMonthsInThisYear(&MonthCount);
            if (FAILED(Status))
                return Status;
            *Month = CurrentMonth >= FirstMonth ? CurrentMonth - FirstMonth : CurrentMonth - FirstMonth + MonthCount;

            INT32 FirstDay = 0;
            INT32 CurrentDay = 0;
            Status = m_ScratchCalendar->get_FirstDayInThisMonth(&FirstDay);
            if (SUCCEEDED(Status))
                Status = m_ScratchCalendar->get_Day(&CurrentDay);
            if (SUCCEEDED(Status))
                *Day = CurrentDay - FirstDay;
            return Status;
        }

        /*
         * Date of the selected rows, keeping the time of day of the current date. Changing the year
         * keeps the month, and changing the year or month keeps the day, each pulled into range.
         */
        HRESULT
        DatePickerFlyoutPresenter::GetDateFromIndices(
            _In_ INT32 YearIndex,
            _In_ INT32 MonthIndex,
            _In_ INT32 DayIndex,
            _Out_ wf::DateTime *Date)
        {
            HRESULT Status = m_Calendar->SetDateTime(wf::DateTime{ ClampTicks(m_Date.UniversalTime, m_StartDate, m_EndDate) });
            if (FAILED(Status))
                return Status;

            INT32 Period = 0, Hour = 0, Minute = 0, Second = 0, Nanosecond = 0;
            INT32 OldYear = 0, OldMonth = 0, OldDay = 0;
            Status = m_Calendar->get_Period(&Period);
            if (SUCCEEDED(Status))
                Status = m_Calendar->get_Hour(&Hour);
            if (SUCCEEDED(Status))
                Status = m_Calendar->get_Minute(&Minute);
            if (SUCCEEDED(Status))
                Status = m_Calendar->get_Second(&Second);
            if (SUCCEEDED(Status))
                Status = m_Calendar->get_Nanosecond(&Nanosecond);
            if (SUCCEEDED(Status))
                Status = m_Calendar->get_Year(&OldYear);
            if (SUCCEEDED(Status))
                Status = m_Calendar->get_Month(&OldMonth);
            if (SUCCEEDED(Status))
                Status = m_Calendar->get_Day(&OldDay);
            if (FAILED(Status))
                return Status;

            Status = m_Calendar->SetDateTime(wf::DateTime{ m_StartDate });
            if (SUCCEEDED(Status))
                Status = m_Calendar->put_Period(Period);
            if (SUCCEEDED(Status))
                Status = m_Calendar->put_Hour(Hour);
            if (SUCCEEDED(Status))
                Status = m_Calendar->put_Minute(Minute);
            if (SUCCEEDED(Status))
                Status = m_Calendar->put_Second(Second);
            if (SUCCEEDED(Status))
                Status = m_Calendar->put_Nanosecond(Nanosecond);
            if (SUCCEEDED(Status))
                Status = m_Calendar->AddYears(YearIndex);
            if (FAILED(Status))
                return Status;

            INT32 NewYear = 0;
            INT32 FirstMonth = 0;
            INT32 MonthCount = 0;
            INT32 LastMonth = 0;
            Status = m_Calendar->get_Year(&NewYear);
            if (SUCCEEDED(Status))
                Status = m_Calendar->get_FirstMonthInThisYear(&FirstMonth);
            if (SUCCEEDED(Status))
                Status = m_Calendar->get_NumberOfMonthsInThisYear(&MonthCount);
            if (SUCCEEDED(Status))
                Status = m_Calendar->get_LastMonthInThisYear(&LastMonth);
            if (FAILED(Status))
                return Status;

            const bool YearChanged = OldYear != NewYear;
            INT32 TargetMonth;
            if (FirstMonth > LastMonth)
            {
                /* Months of this calendar wrap around within the year */
                if (YearChanged)
                    TargetMonth = (std::max)(1, (std::min)(MonthCount, OldMonth));
                else
                    TargetMonth = FirstMonth + MonthIndex <= MonthCount ? FirstMonth + MonthIndex : FirstMonth + MonthIndex - MonthCount;
            }
            else
            {
                const INT32 Last = FirstMonth + MonthCount - 1;
                TargetMonth = (std::max)(FirstMonth, (std::min)(YearChanged ? OldMonth : FirstMonth + MonthIndex, Last));
            }

            INT32 NewMonth = 0;
            INT32 FirstDay = 0;
            INT32 DayCount = 0;
            Status = m_Calendar->put_Month(TargetMonth);
            if (SUCCEEDED(Status))
                Status = m_Calendar->get_Month(&NewMonth);
            if (SUCCEEDED(Status))
                Status = m_Calendar->get_FirstDayInThisMonth(&FirstDay);
            if (SUCCEEDED(Status))
                Status = m_Calendar->get_NumberOfDaysInThisMonth(&DayCount);
            if (FAILED(Status))
                return Status;

            const INT32 LastDay = FirstDay + DayCount - 1;
            const bool KeepDay = YearChanged || OldMonth != NewMonth;
            const INT32 TargetDay = (std::max)(FirstDay, (std::min)(KeepDay ? OldDay : FirstDay + DayIndex, LastDay));

            Status = m_Calendar->put_Day(TargetDay);
            return FAILED(Status) ? Status : m_Calendar->GetDateTime(Date);
        }

        /* A zero date stands for today */
        HRESULT
        DatePickerFlyoutPresenter::SetDate(
            _In_ wf::DateTime Date)
        {
            if (!Date.UniversalTime)
            {
                rt::ComPtr<wg::ICalendar> Today;
                HRESULT Status = CreateUserCalendar(m_CalendarId.Get(), Today);
                if (SUCCEEDED(Status))
                    Status = Today->SetToNow();
                if (SUCCEEDED(Status))
                    Status = Today->GetDateTime(&Date);
                if (FAILED(Status))
                    return Status;
            }

            if (Date.UniversalTime == m_Date.UniversalTime)
                return S_OK;

            const wf::DateTime Previous = m_Date;
            m_Date = Date;
            return OnDateChanged(Previous, Date);
        }

        /* Rebuilds the columns the new date makes stale and selects its rows */
        HRESULT
        DatePickerFlyoutPresenter::OnDateChanged(
            _In_ wf::DateTime OldDate,
            _In_ wf::DateTime NewDate)
        {
            if (!m_HasYearRange)
                return S_OK;

            const INT64 Clamped = ClampTicks(NewDate.UniversalTime, m_StartDate, m_EndDate);
            if (Clamped != NewDate.UniversalTime)
                return SetDate(wf::DateTime{ Clamped });

            const INT64 OldClamped = ClampTicks(OldDate.UniversalTime, m_StartDate, m_EndDate);
            bool Days = true;
            bool Months = true;
            if (Clamped != OldClamped)
            {
                INT32 OldYear = 0, OldMonth = 0, NewYear = 0, NewMonth = 0;
                HRESULT Status = m_Calendar->SetDateTime(wf::DateTime{ OldClamped });
                if (SUCCEEDED(Status))
                    Status = m_Calendar->get_Year(&OldYear);
                if (SUCCEEDED(Status))
                    Status = m_Calendar->get_Month(&OldMonth);
                if (SUCCEEDED(Status))
                    Status = m_Calendar->SetDateTime(wf::DateTime{ Clamped });
                if (SUCCEEDED(Status))
                    Status = m_Calendar->get_Year(&NewYear);
                if (SUCCEEDED(Status))
                    Status = m_Calendar->get_Month(&NewMonth);
                if (FAILED(Status))
                    return Status;

                if (OldYear == NewYear)
                {
                    Days = OldMonth != NewMonth;
                    Months = false;
                }
            }
            return RefreshSources(Days, Months, false);
        }

        HRESULT
        DatePickerFlyoutPresenter::RefreshSources(
            _In_ bool Days,
            _In_ bool Months,
            _In_ bool Years)
        {
            m_Updating = false;

            INT32 YearIndex = 0;
            INT32 MonthIndex = 0;
            INT32 DayIndex = 0;
            HRESULT Status = GetIndices(&YearIndex, &MonthIndex, &DayIndex);
            if (SUCCEEDED(Status))
                Status = ClearSelectors(Days, Months, Years);

            if (SUCCEEDED(Status) && m_YearSelector)
            {
                if (Years)
                {
                    Status = GenerateYears();
                    if (SUCCEEDED(Status))
                        Status = m_YearSelector->put_Items(m_Years.Get());
                }
                if (SUCCEEDED(Status))
                    Status = m_YearSelector->put_SelectedIndex(YearIndex);
            }
            if (SUCCEEDED(Status) && m_MonthSelector)
            {
                if (Months)
                {
                    Status = GenerateMonths(YearIndex);
                    if (SUCCEEDED(Status))
                        Status = m_MonthSelector->put_Items(m_Months.Get());
                }
                if (SUCCEEDED(Status))
                    Status = m_MonthSelector->put_SelectedIndex(MonthIndex);
            }
            if (SUCCEEDED(Status) && m_DaySelector)
            {
                if (Days)
                {
                    Status = GenerateDays(YearIndex, MonthIndex);
                    if (SUCCEEDED(Status))
                        Status = m_DaySelector->put_Items(m_Days.Get());
                }
                if (SUCCEEDED(Status))
                    Status = m_DaySelector->put_SelectedIndex(DayIndex);
            }

            m_Updating = true;
            return Status;
        }

        /*
         * New calendars for the calendar system, and the first and last day of the year range. Days
         * of the range start at noon so a time zone change cannot move them across a day.
         */
        HRESULT
        DatePickerFlyoutPresenter::UpdateState()
        {
            rt::ComPtr<wg::ICalendar> Calendar;
            rt::ComPtr<wg::ICalendar> Scratch;
            HRESULT Status = CreateUserCalendar(m_CalendarId.Get(), Calendar);
            if (SUCCEEDED(Status))
                Status = CreateUserCalendar(m_CalendarId.Get(), Scratch);
            if (FAILED(Status))
                return Status;
            m_Calendar = Calendar;
            m_ScratchCalendar = Scratch;

            m_HasYearRange = m_MinYear <= m_MaxYear;
            if (!m_HasYearRange)
            {
                Status = ClearSelectors(true, true, true);
                return FAILED(Status) ? Status : UpdateOrderAndLayout();
            }

            wf::DateTime Lowest = {};
            wf::DateTime Highest = {};
            Status = m_Calendar->SetToMin();
            if (SUCCEEDED(Status))
                Status = m_Calendar->GetDateTime(&Lowest);
            if (SUCCEEDED(Status))
                Status = m_Calendar->SetToMax();
            if (SUCCEEDED(Status))
                Status = m_Calendar->GetDateTime(&Highest);
            if (FAILED(Status))
                return Status;

            wf::DateTime First = { ClampTicks(m_MinYear, Lowest.UniversalTime, Highest.UniversalTime) };
            wf::DateTime Last = { ClampTicks(m_MaxYear, Lowest.UniversalTime, Highest.UniversalTime) };
            INT32 Value = 0;

            Status = m_Calendar->SetDateTime(First);
            if (SUCCEEDED(Status))
                Status = m_Calendar->get_FirstMonthInThisYear(&Value);
            if (SUCCEEDED(Status))
                Status = m_Calendar->put_Month(Value);
            if (SUCCEEDED(Status))
                Status = m_Calendar->get_FirstDayInThisMonth(&Value);
            if (SUCCEEDED(Status))
                Status = m_Calendar->put_Day(Value);
            if (SUCCEEDED(Status))
                Status = m_Calendar->GetDateTime(&First);
            if (FAILED(Status))
                return Status;

            Status = m_Calendar->SetDateTime(Last);
            if (SUCCEEDED(Status))
                Status = m_Calendar->get_LastMonthInThisYear(&Value);
            if (SUCCEEDED(Status))
                Status = m_Calendar->put_Month(Value);
            if (SUCCEEDED(Status))
                Status = m_Calendar->get_LastDayInThisMonth(&Value);
            if (SUCCEEDED(Status))
                Status = m_Calendar->put_Day(Value);
            if (SUCCEEDED(Status))
                Status = m_Calendar->GetDateTime(&Last);
            if (FAILED(Status))
                return Status;

            wf::DateTime Start = {};
            Status = m_Calendar->SetDateTime(First);
            if (SUCCEEDED(Status))
                Status = m_Calendar->put_Hour(12);
            if (SUCCEEDED(Status))
                Status = m_Calendar->put_Minute(0);
            if (SUCCEEDED(Status))
                Status = m_Calendar->put_Second(0);
            if (SUCCEEDED(Status))
                Status = m_Calendar->GetDateTime(&Start);
            if (FAILED(Status))
                return Status;
            m_StartDate = Start.UniversalTime;
            m_EndDate = Last.UniversalTime;

            Status = m_Calendar->SetDateTime(Start);
            if (SUCCEEDED(Status))
                Status = m_ScratchCalendar->SetDateTime(Last);
            if (SUCCEEDED(Status))
                Status = GetYearDifference(m_Calendar.Get(), m_ScratchCalendar.Get(), &m_YearCount);
            if (FAILED(Status))
                return Status;
            m_YearCount++;
            return UpdateOrderAndLayout();
        }

        HRESULT
        DatePickerFlyoutPresenter::RefreshSetup()
        {
            m_Updating = false;

            HRESULT Status = UpdateState();
            if (SUCCEEDED(Status) && m_HasYearRange)
            {
                INT32 YearIndex = 0;
                INT32 MonthIndex = 0;
                INT32 DayIndex = 0;
                wf::DateTime Date = {};
                Status = RefreshSources(true, true, true);
                if (SUCCEEDED(Status))
                    Status = GetIndices(&YearIndex, &MonthIndex, &DayIndex);
                if (SUCCEEDED(Status))
                    Status = GetDateFromIndices(YearIndex, MonthIndex, DayIndex, &Date);
                if (SUCCEEDED(Status))
                    Status = SetDate(Date);
            }

            m_Updating = true;
            return Status;
        }

        HRESULT
        DatePickerFlyoutPresenter::OnSelectionChanged()
        {
            if (!m_Updating)
                return S_OK;

            INT32 YearIndex = 0;
            INT32 MonthIndex = 0;
            INT32 DayIndex = 0;
            HRESULT Status = S_OK;
            if (m_YearSelector)
                Status = m_YearSelector->get_SelectedIndex(&YearIndex);
            if (SUCCEEDED(Status) && m_MonthSelector)
                Status = m_MonthSelector->get_SelectedIndex(&MonthIndex);
            if (SUCCEEDED(Status) && m_DaySelector)
                Status = m_DaySelector->get_SelectedIndex(&DayIndex);
            if (FAILED(Status))
                return Status;

            wf::DateTime Date = {};
            Status = GetDateFromIndices(YearIndex, MonthIndex, DayIndex, &Date);
            return FAILED(Status) ? Status : SetDate(Date);
        }

        /*
         * Column of each part in the locale's long date pattern. A part the pattern lacks sorts
         * first.
         */
        HRESULT
        DatePickerFlyoutPresenter::GetOrder(
            _Out_ INT32 *Year,
            _Out_ INT32 *Month,
            _Out_ INT32 *Day,
            _Out_ bool *RightToLeft)
        {
            *Year = 2;
            *Month = 0;
            *Day = 1;
            *RightToLeft = false;

            rt::ComPtr<wgd::IDateTimeFormatter> Formatter;
            rt::ComPtr<wfc::IVectorView<HSTRING>> Patterns;
            rt::String Pattern;
            HRESULT Status = CreateFormatter(rt::StringReference(L"day month.full year").Get(), Formatter);
            if (SUCCEEDED(Status))
                Status = Formatter->get_Patterns(Patterns.Put());
            if (SUCCEEDED(Status))
                Status = Patterns->GetAt(0, Pattern.Put());
            if (FAILED(Status) || !Pattern.Get())
                return Status;

            const std::wstring_view Text = Pattern.View();
            *RightToLeft = Text[0] == L'\x200f';

            auto Locate = [&Text](PCWSTR Part) -> ptrdiff_t {
                const size_t Where = Text.find(Part);
                return Where == std::wstring_view::npos ? -1 : static_cast<ptrdiff_t>(Where);
            };
            const ptrdiff_t DayAt = Locate(L"{day");
            const ptrdiff_t MonthAt = Locate(L"{month");
            const ptrdiff_t YearAt = Locate(L"{year");

            *Day = (DayAt >= MonthAt) + (DayAt >= YearAt);
            *Month = (MonthAt > DayAt) + (MonthAt >= YearAt);
            *Year = (YearAt > DayAt) + (YearAt > MonthAt);
            return S_OK;
        }

        /*
         * Puts each visible column in the slot its order gives it. The current template has one grid
         * whose column definitions are rebuilt in that order; older templates have three hosts.
         */
        HRESULT
        DatePickerFlyoutPresenter::UpdateOrderAndLayout()
        {
            for (auto &Control : m_ColumnControls)
                Control.Reset();

            rt::ComPtr<wuxc::IGridStatics> GridStatics;
            HRESULT Status = GetStatics(L"Windows.UI.Xaml.Controls.Grid", GridStatics);
            if (FAILED(Status))
                return Status;

            INT32 YearSlot = 0;
            INT32 MonthSlot = 0;
            INT32 DaySlot = 0;
            bool RightToLeft = false;
            Status = GetOrder(&YearSlot, &MonthSlot, &DaySlot, &RightToLeft);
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

            rt::ComPtr<wfc::IVector<wuxc::ColumnDefinition *>> Columns;
            if (m_PickerHostGrid)
            {
                Status = m_PickerHostGrid->get_ColumnDefinitions(Columns.Put());
                if (SUCCEEDED(Status))
                    Status = Columns->Clear();
                if (FAILED(Status))
                    return Status;
            }

            bool Used[3] = { false, false, false };
            rt::ComPtr<wuxc::IColumnDefinition> SlotColumns[3];
            auto Place = [&](wuxcp::ILoopingSelector *Selector, wuxc::IColumnDefinition *Column, bool Visible, INT32 Slot) -> HRESULT {
                if (Slot < 0 || Slot > 2 || !Selector || !Visible)
                    return S_OK;

                rt::ComPtr<wuxcp::ILoopingSelector> Holder(Selector);
                HRESULT Result = S_OK;
                if (m_Hosts[Slot])
                {
                    rt::ComPtr<wux::IUIElement> Element;
                    Result = Holder.As(Element);
                    if (SUCCEEDED(Result))
                        Result = m_Hosts[Slot]->put_Child(Element.Get());
                }
                else if (Column)
                {
                    SlotColumns[Slot] = Column;
                }
                else
                {
                    return S_OK;
                }

                if (SUCCEEDED(Result))
                    Result = Holder.As(m_ColumnControls[Slot]);
                if (SUCCEEDED(Result))
                    Used[Slot] = true;
                return Result;
            };

            Status = Place(m_YearSelector.Get(), m_YearColumn.Get(), m_YearVisible, YearSlot);
            if (SUCCEEDED(Status))
                Status = Place(m_MonthSelector.Get(), m_MonthColumn.Get(), m_MonthVisible, MonthSlot);
            if (SUCCEEDED(Status))
                Status = Place(m_DaySelector.Get(), m_DayColumn.Get(), m_DayVisible, DaySlot);
            if (FAILED(Status))
                return Status;

            if (Columns)
            {
                wuxc::IColumnDefinition *const Order[5] = {
                    SlotColumns[0].Get(), m_FirstSpacerColumn.Get(), SlotColumns[1].Get(), m_SecondSpacerColumn.Get(), SlotColumns[2].Get()
                };
                for (auto Column : Order)
                {
                    if (!Column)
                        continue;
                    Status = Columns->Append(Column);
                    if (FAILED(Status))
                        return Status;
                }
            }

            /* Grid column of an element, at the place its column definition took */
            auto SetColumn = [&](IInspectable *Element, wuxc::IColumnDefinition *Column) -> HRESULT {
                UINT32 Index = 0;
                boolean Found = FALSE;
                rt::ComPtr<wux::IFrameworkElement> FrameworkElement;
                HRESULT Result = Columns->IndexOf(Column, &Index, &Found);
                if (SUCCEEDED(Result))
                    Result = Element->QueryInterface(__uuidof(wux::IFrameworkElement), FrameworkElement.PutVoid());
                return FAILED(Result) ? Result : GridStatics->SetColumn(FrameworkElement.Get(), static_cast<INT32>(Index));
            };

            struct ColumnState
            {
                wuxcp::ILoopingSelector *Selector;
                wuxc::IColumnDefinition *Column;
                bool Visible;
                INT32 Slot;
            };
            const ColumnState States[3] = {
                { m_YearSelector.Get(), m_YearColumn.Get(), m_YearVisible, YearSlot },
                { m_MonthSelector.Get(), m_MonthColumn.Get(), m_MonthVisible, MonthSlot },
                { m_DaySelector.Get(), m_DayColumn.Get(), m_DayVisible, DaySlot },
            };
            for (const auto &State : States)
            {
                if (State.Selector && State.Column && State.Visible && Columns)
                {
                    Status = SetColumn(State.Selector, State.Column);
                    if (FAILED(Status))
                        return Status;
                }
            }

            /* Day, month and year order for the tab order and visibility updates */
            for (int Index = 2; Index >= 0; Index--)
            {
                const ColumnState &State = States[Index];
                if (!State.Selector)
                    continue;

                rt::ComPtr<wuxcp::ILoopingSelector> Holder(State.Selector);
                rt::ComPtr<wux::IUIElement> Element;
                rt::ComPtr<wuxc::IControl> Control;
                Status = Holder.As(Element);
                if (SUCCEEDED(Status))
                    Status = Element->put_Visibility(State.Visible ? wux::Visibility_Visible : wux::Visibility_Collapsed);
                if (SUCCEEDED(Status))
                    Status = Holder.As(Control);
                if (SUCCEEDED(Status))
                    Status = Control->put_TabIndex(State.Slot);
                if (FAILED(Status))
                    return Status;
            }

            if (m_FirstSpacing)
            {
                const bool Hide = !Used[0] || (!Used[1] && !Used[2]);
                Status = m_FirstSpacing->put_Visibility(Hide ? wux::Visibility_Collapsed : wux::Visibility_Visible);
                if (SUCCEEDED(Status) && m_FirstSpacerColumn && Columns)
                    Status = SetColumn(m_FirstSpacing.Get(), m_FirstSpacerColumn.Get());
                if (FAILED(Status))
                    return Status;
            }
            if (m_SecondSpacing)
            {
                const bool Show = Used[1] && Used[2];
                Status = m_SecondSpacing->put_Visibility(Show ? wux::Visibility_Visible : wux::Visibility_Collapsed);
                if (SUCCEEDED(Status) && m_SecondSpacerColumn && Columns)
                    Status = SetColumn(m_SecondSpacing.Get(), m_SecondSpacerColumn.Get());
            }
            return Status;
        }

        HRESULT
        DatePickerFlyoutPresenter::SetAcceptDismissButtonsVisibility(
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

        HRESULT
        DatePickerFlyoutPresenter::UpdateTitle()
        {
            if (!m_TitlePresenter)
                return S_OK;

            rt::ComPtr<wux::IUIElement> TitleElement;
            HRESULT Status = m_TitlePresenter.As(TitleElement);
            if (SUCCEEDED(Status))
                Status = TitleElement->put_Visibility(m_Title.Empty() ? wux::Visibility_Collapsed : wux::Visibility_Visible);
            if (SUCCEEDED(Status))
                Status = m_TitlePresenter->put_Text(m_Title.Get());
            return Status;
        }

        /*
         * Copies the owner's settings and date. A calendar the presenter cannot use leaves the
         * previous one in place; other changes rebuild only what they affect.
         */
        HRESULT
        DatePickerFlyoutPresenter::PullPropertiesFromOwner(
            _In_ wuxc::IDatePickerFlyout *Owner)
        {
            rt::ComPtr<wuxc::IDatePickerFlyout> OwnerFlyout(Owner);
            rt::ComPtr<wux::IDependencyObject> OwnerObject;
            rt::ComPtr<wuxc::IDatePickerFlyout2> OwnerFormats;
            rt::ComPtr<wuxcp::IPickerFlyoutBaseStatics> PickerStatics;
            HRESULT Status = OwnerFlyout.As(OwnerObject);
            if (SUCCEEDED(Status))
                Status = OwnerFlyout.As(OwnerFormats);
            if (SUCCEEDED(Status))
                Status = GetStatics(L"Windows.UI.Xaml.Controls.Primitives.PickerFlyoutBase", PickerStatics);
            if (FAILED(Status))
                return Status;

            rt::String CalendarId;
            rt::String Title;
            rt::String DayFormat;
            rt::String MonthFormat;
            rt::String YearFormat;
            boolean DayVisible = FALSE;
            boolean MonthVisible = FALSE;
            boolean YearVisible = FALSE;
            wf::DateTime MinYear = {};
            wf::DateTime MaxYear = {};
            wf::DateTime Date = {};
            Status = Owner->get_CalendarIdentifier(CalendarId.Put());
            if (SUCCEEDED(Status))
                Status = PickerStatics->GetTitle(OwnerObject.Get(), Title.Put());
            if (SUCCEEDED(Status))
                Status = Owner->get_MonthVisible(&MonthVisible);
            if (SUCCEEDED(Status))
                Status = Owner->get_YearVisible(&YearVisible);
            if (SUCCEEDED(Status))
                Status = Owner->get_DayVisible(&DayVisible);
            if (SUCCEEDED(Status))
                Status = Owner->get_MinYear(&MinYear);
            if (SUCCEEDED(Status))
                Status = Owner->get_MaxYear(&MaxYear);
            if (SUCCEEDED(Status))
                Status = Owner->get_Date(&Date);
            if (SUCCEEDED(Status))
                Status = OwnerFormats->get_DayFormat(DayFormat.Put());
            if (SUCCEEDED(Status))
                Status = OwnerFormats->get_MonthFormat(MonthFormat.Put());
            if (SUCCEEDED(Status))
                Status = OwnerFormats->get_YearFormat(YearFormat.Put());
            if (FAILED(Status))
                return Status;

            const bool CalendarChanged = m_CalendarId.View() != CalendarId.View();
            const bool FormatsChanged = m_DayFormat.View() != DayFormat.View() ||
                                        m_MonthFormat.View() != MonthFormat.View() ||
                                        m_YearFormat.View() != YearFormat.View();
            const bool VisibilityChanged = (DayVisible != FALSE) != m_DayVisible ||
                                           (MonthVisible != FALSE) != m_MonthVisible ||
                                           (YearVisible != FALSE) != m_YearVisible;
            const bool RangeChanged = MinYear.UniversalTime != m_MinYear || MaxYear.UniversalTime != m_MaxYear;

            rt::String PreviousCalendar = std::move(m_CalendarId);
            Status = m_CalendarId.Duplicate(CalendarId.Get());
            if (SUCCEEDED(Status))
                Status = m_Title.Duplicate(Title.Get());
            if (SUCCEEDED(Status))
                Status = UpdateTitle();
            if (FAILED(Status))
                return Status;

            m_DayVisible = DayVisible != FALSE;
            m_MonthVisible = MonthVisible != FALSE;
            m_YearVisible = YearVisible != FALSE;
            m_MinYear = MinYear.UniversalTime;
            m_MaxYear = MaxYear.UniversalTime;
            Status = m_DayFormat.Duplicate(DayFormat.Get());
            if (SUCCEEDED(Status))
                Status = m_MonthFormat.Duplicate(MonthFormat.Get());
            if (SUCCEEDED(Status))
                Status = m_YearFormat.Duplicate(YearFormat.Get());
            if (FAILED(Status))
                return Status;

            if (CalendarChanged && FAILED(RefreshSetup()))
            {
                m_CalendarId = std::move(PreviousCalendar);
                RefreshSetup();
            }

            if (FormatsChanged)
                ClearFormatters();

            if (RangeChanged || FormatsChanged)
            {
                Status = RefreshSetup();
                if (FAILED(Status))
                    return Status;
            }
            if (VisibilityChanged)
            {
                Status = UpdateOrderAndLayout();
                if (FAILED(Status))
                    return Status;
            }
            return SetDate(Date);
        }

        HRESULT
        DatePickerFlyoutPresenter::CreateSelector(
            _In_ const wux::Thickness &Padding,
            _In_ wux::HorizontalAlignment Alignment,
            _In_z_ PCWSTR Name,
            _In_ bool Loop,
            _In_ INT32 ItemHeight,
            _In_opt_ wuxc::IBorder *Host,
            _In_opt_ wfc::IVector<wux::UIElement *> *Children,
            _Out_ rt::ComPtr<wuxcp::ILoopingSelector> &Selector)
        {
            HRESULT Status = CreateLoopingSelector(Selector.Put());
            if (FAILED(Status))
                return Status;

            rt::ComPtr<wux::IUIElement> Element;
            rt::ComPtr<wux::IFrameworkElement> FrameworkElement;
            rt::ComPtr<wuxc::IControl> Control;
            Status = Selector.As(Element);
            if (SUCCEEDED(Status))
                Status = Selector.As(FrameworkElement);
            if (SUCCEEDED(Status))
                Status = Selector.As(Control);
            if (SUCCEEDED(Status) && !Loop)
                Status = Selector->put_ShouldLoop(FALSE);
            if (FAILED(Status))
                return Status;

            if (IsPhoneBlueApp())
            {
                Status = Selector->put_ItemWidth(123);
                if (SUCCEEDED(Status))
                    Status = Selector->put_ItemHeight(123);
            }
            else
            {
                Status = Selector->put_ItemHeight(ItemHeight);
                if (SUCCEEDED(Status))
                    Status = Control->put_HorizontalContentAlignment(Alignment);
                if (SUCCEEDED(Status))
                    Status = Control->put_Padding(Padding);
                if (SUCCEEDED(Status))
                    Status = FrameworkElement->put_Name(rt::StringReference(Name).Get());
            }
            if (FAILED(Status))
                return Status;

            if (Host)
                return Host->put_Child(Element.Get());
            return Children ? Children->Append(Element.Get()) : S_OK;
        }

        HRESULT
        DatePickerFlyoutPresenter::WatchSelector(
            _In_ wuxcp::ILoopingSelector *Selector,
            _In_ UINT NameId,
            _In_z_ PCWSTR AutomationId,
            _Out_ EventRegistrationToken *Token)
        {
            auto Changed = MakeCallback<wuxc::ISelectionChangedEventHandler>([this](IInspectable *, wuxc::ISelectionChangedEventArgs *) -> HRESULT {
                return OnSelectionChanged();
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
        DatePickerFlyoutPresenter::ReleaseTemplateParts()
        {
            if (m_DaySelector)
                m_DaySelector->remove_SelectionChanged(m_DayToken);
            if (m_MonthSelector)
                m_MonthSelector->remove_SelectionChanged(m_MonthToken);
            if (m_YearSelector)
                m_YearSelector->remove_SelectionChanged(m_YearToken);

            m_DaySelector.Reset();
            m_MonthSelector.Reset();
            m_YearSelector.Reset();
            m_Background.Reset();
            m_TitlePresenter.Reset();
            for (int Slot = 0; Slot < 3; Slot++)
            {
                m_Hosts[Slot].Reset();
                m_ColumnControls[Slot].Reset();
            }
            m_ContentPanel.Reset();
            m_PickerHostGrid.Reset();
            m_DayColumn.Reset();
            m_MonthColumn.Reset();
            m_YearColumn.Reset();
            m_FirstSpacerColumn.Reset();
            m_SecondSpacerColumn.Reset();
            m_FirstSpacing.Reset();
            m_SecondSpacing.Reset();
            m_AcceptDismissHost.Reset();
            m_AcceptButton.Reset();
            m_DismissButton.Reset();
        }

        HRESULT
        ReadThicknessResource(
            _In_z_ PCWSTR Key,
            _Out_ wux::Thickness *Value)
        {
            *Value = {};

            rt::ComPtr<IInspectable> Resource;
            if (FAILED(LookupApplicationResource(Key, Resource.Put())))
                return S_OK;

            auto Boxed = Resource.TryAs<wf::IReference<wux::Thickness>>();
            if (!Boxed || FAILED(Boxed->get_Value(Value)))
                *Value = {};
            return S_OK;
        }

        STDMETHODIMP
        DatePickerFlyoutPresenter::OnApplyTemplate()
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
            if (SUCCEEDED(Status))
                Status = UpdateTitle();
            if (FAILED(Status))
                return Status;

            static const PCWSTR HostNames[3] = { L"FirstPickerHost", L"SecondPickerHost", L"ThirdPickerHost" };
            for (int Slot = 0; SUCCEEDED(Status) && Slot < 3; Slot++)
                Status = GetTemplatePart(Protected.Get(), HostNames[Slot], m_Hosts[Slot]);
            if (SUCCEEDED(Status))
                Status = GetTemplatePart(Protected.Get(), L"ContentPanel", m_ContentPanel);
            if (SUCCEEDED(Status))
                Status = GetTemplatePart(Protected.Get(), L"DayColumn", m_DayColumn);
            if (SUCCEEDED(Status))
                Status = GetTemplatePart(Protected.Get(), L"MonthColumn", m_MonthColumn);
            if (SUCCEEDED(Status))
                Status = GetTemplatePart(Protected.Get(), L"YearColumn", m_YearColumn);
            if (SUCCEEDED(Status))
                Status = GetTemplatePart(Protected.Get(), L"FirstSpacerColumn", m_FirstSpacerColumn);
            if (SUCCEEDED(Status))
                Status = GetTemplatePart(Protected.Get(), L"SecondSpacerColumn", m_SecondSpacerColumn);
            if (SUCCEEDED(Status))
                Status = GetTemplatePart(Protected.Get(), L"FirstPickerSpacing", m_FirstSpacing);
            if (SUCCEEDED(Status))
                Status = GetTemplatePart(Protected.Get(), L"SecondPickerSpacing", m_SecondSpacing);
            if (SUCCEEDED(Status))
                Status = GetTemplatePart(Protected.Get(), L"PickerHostGrid", m_PickerHostGrid);
            if (SUCCEEDED(Status))
                Status = GetTemplatePart(Protected.Get(), L"AcceptDismissHostGrid", m_AcceptDismissHost);
            if (SUCCEEDED(Status))
                Status = GetTemplatePart(Protected.Get(), L"AcceptButton", m_AcceptButton);
            if (SUCCEEDED(Status))
                Status = GetTemplatePart(Protected.Get(), L"DismissButton", m_DismissButton);
            if (FAILED(Status))
                return Status;

            rt::ComPtr<wfc::IVector<wux::UIElement *>> Children;
            if (m_PickerHostGrid)
            {
                rt::ComPtr<wuxc::IPanel> Panel;
                Status = m_PickerHostGrid.As(Panel);
                if (SUCCEEDED(Status))
                    Status = Panel->get_Children(Children.Put());
                if (FAILED(Status))
                    return Status;
            }

            /* Row height and padding come from the theme, with fallbacks when an app removed them */
            INT32 ItemHeight = 44;
            rt::ComPtr<IInspectable> Resource;
            if (SUCCEEDED(LookupApplicationResource(L"DatePickerFlyoutPresenterItemHeight", Resource.Put())))
            {
                DOUBLE Height = 0.0;
                if (SUCCEEDED(UnboxDouble(Resource.Get(), &Height)))
                    ItemHeight = static_cast<INT32>(Height);
            }
            wux::Thickness ItemPadding = {};
            wux::Thickness MonthPadding = {};
            ReadThicknessResource(L"DatePickerFlyoutPresenterItemPadding", &ItemPadding);
            ReadThicknessResource(L"DatePickerFlyoutPresenterMonthPadding", &MonthPadding);

            if (m_Hosts[0] || m_PickerHostGrid)
                Status = CreateSelector(MonthPadding, wux::HorizontalAlignment_Left, L"MonthLoopingSelector", true, ItemHeight, m_Hosts[0].Get(), Children.Get(), m_MonthSelector);
            if (SUCCEEDED(Status) && (m_Hosts[1] || m_PickerHostGrid))
                Status = CreateSelector(ItemPadding, wux::HorizontalAlignment_Center, L"DayLoopingSelector", true, ItemHeight, m_Hosts[1].Get(), Children.Get(), m_DaySelector);
            if (SUCCEEDED(Status) && (m_Hosts[2] || m_PickerHostGrid))
                Status = CreateSelector(ItemPadding, wux::HorizontalAlignment_Center, L"YearLoopingSelector", false, ItemHeight, m_Hosts[2].Get(), Children.Get(), m_YearSelector);
            if (FAILED(Status))
                return Status;

            if (m_DaySelector)
                Status = WatchSelector(m_DaySelector.Get(), IDS_PHONE_DAY, L"DayLoopingSelector", &m_DayToken);
            if (SUCCEEDED(Status) && m_MonthSelector)
                Status = WatchSelector(m_MonthSelector.Get(), IDS_PHONE_MONTH, L"MonthLoopingSelector", &m_MonthToken);
            if (SUCCEEDED(Status) && m_YearSelector)
                Status = WatchSelector(m_YearSelector.Get(), IDS_PHONE_YEAR, L"YearLoopingSelector", &m_YearToken);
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
            Status = MakeItems(m_Days);
            if (SUCCEEDED(Status))
                Status = MakeItems(m_Months);
            if (SUCCEEDED(Status))
                Status = MakeItems(m_Years);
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

        wf::IReference<wf::DateTime> *
        NoDate()
        {
            return nullptr;
        }

        class DatePickerFlyout final
            : public Composable<DatePickerFlyout,
                                wuxc::IDatePickerFlyout,
                                wuxc::IDatePickerFlyout2,
                                wuxcp::IPickerFlyoutBase,
                                wuxcp::IPickerFlyoutBaseOverrides,
                                wuxcp::IFlyoutBaseOverrides>
        {
        public:
            static const wchar_t *ClassName() { return FlyoutClassName; }

            DatePickerFlyout() noexcept : m_DatePicked(rt::EventWrap::Direct)
            {
            }

            ~DatePickerFlyout()
            {
                m_Operation.Detach();
            }

            HRESULT
            Initialize()
            {
                HRESULT Status = EnsureDateProperties();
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
                    return m_Chrome.Close();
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
                    Status = m_Operation.Initialize(Flyout.Get(), NoDate);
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
            get_CalendarIdentifier(
                _Out_ HSTRING *Value) override
            {
                return GetStringProperty(Outer(), CalendarIdentifierProperty.Get(), Value);
            }

            STDMETHODIMP
            put_CalendarIdentifier(
                _In_opt_ HSTRING Value) override
            {
                return SetStringProperty(Outer(), CalendarIdentifierProperty.Get(), Value);
            }

            STDMETHODIMP
            get_Date(
                _Out_ wf::DateTime *Value) override
            {
                return GetDateProperty(Outer(), DateProperty.Get(), Value);
            }

            STDMETHODIMP
            put_Date(
                _In_ wf::DateTime Value) override
            {
                return SetDateProperty(Outer(), DateProperty.Get(), Value);
            }

            STDMETHODIMP
            get_DayVisible(
                _Out_ boolean *Value) override
            {
                return GetBooleanProperty(Outer(), DayVisibleProperty.Get(), Value);
            }

            STDMETHODIMP
            put_DayVisible(
                _In_ boolean Value) override
            {
                return SetBooleanProperty(Outer(), DayVisibleProperty.Get(), Value);
            }

            STDMETHODIMP
            get_MonthVisible(
                _Out_ boolean *Value) override
            {
                return GetBooleanProperty(Outer(), MonthVisibleProperty.Get(), Value);
            }

            STDMETHODIMP
            put_MonthVisible(
                _In_ boolean Value) override
            {
                return SetBooleanProperty(Outer(), MonthVisibleProperty.Get(), Value);
            }

            STDMETHODIMP
            get_YearVisible(
                _Out_ boolean *Value) override
            {
                return GetBooleanProperty(Outer(), YearVisibleProperty.Get(), Value);
            }

            STDMETHODIMP
            put_YearVisible(
                _In_ boolean Value) override
            {
                return SetBooleanProperty(Outer(), YearVisibleProperty.Get(), Value);
            }

            STDMETHODIMP
            get_MinYear(
                _Out_ wf::DateTime *Value) override
            {
                return GetDateProperty(Outer(), MinYearProperty.Get(), Value);
            }

            STDMETHODIMP
            put_MinYear(
                _In_ wf::DateTime Value) override
            {
                return SetDateProperty(Outer(), MinYearProperty.Get(), Value);
            }

            STDMETHODIMP
            get_MaxYear(
                _Out_ wf::DateTime *Value) override
            {
                return GetDateProperty(Outer(), MaxYearProperty.Get(), Value);
            }

            STDMETHODIMP
            put_MaxYear(
                _In_ wf::DateTime Value) override
            {
                return SetDateProperty(Outer(), MaxYearProperty.Get(), Value);
            }

            STDMETHODIMP
            get_DayFormat(
                _Out_ HSTRING *Value) override
            {
                return GetStringProperty(Outer(), DayFormatProperty.Get(), Value);
            }

            STDMETHODIMP
            put_DayFormat(
                _In_opt_ HSTRING Value) override
            {
                return SetStringProperty(Outer(), DayFormatProperty.Get(), Value);
            }

            STDMETHODIMP
            get_MonthFormat(
                _Out_ HSTRING *Value) override
            {
                return GetStringProperty(Outer(), MonthFormatProperty.Get(), Value);
            }

            STDMETHODIMP
            put_MonthFormat(
                _In_opt_ HSTRING Value) override
            {
                return SetStringProperty(Outer(), MonthFormatProperty.Get(), Value);
            }

            STDMETHODIMP
            get_YearFormat(
                _Out_ HSTRING *Value) override
            {
                return GetStringProperty(Outer(), YearFormatProperty.Get(), Value);
            }

            STDMETHODIMP
            put_YearFormat(
                _In_opt_ HSTRING Value) override
            {
                return SetStringProperty(Outer(), YearFormatProperty.Get(), Value);
            }

            STDMETHODIMP
            add_DatePicked(
                _In_ DatePickedHandler *Handler,
                _Out_ EventRegistrationToken *Token) override
            {
                return m_DatePicked.Add(Handler, Token);
            }

            STDMETHODIMP
            remove_DatePicked(
                _In_ EventRegistrationToken Token) override
            {
                return m_DatePicked.Remove(Token);
            }

            STDMETHODIMP
            ShowAtAsync(
                _In_opt_ wux::IFrameworkElement *Target,
                _COM_Outptr_ DateOperation **Operation) override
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

            /* Takes the presenter's date, completes ShowAtAsync, raises DatePicked and closes */
            STDMETHODIMP
            OnConfirmed() override
            {
                wf::DateTime OldDate = {};
                HRESULT Status = get_Date(&OldDate);
                if (FAILED(Status))
                    return Status;

                const wf::DateTime NewDate = m_Presenter ? m_Presenter->Date() : OldDate;
                Status = put_Date(NewDate);
                if (FAILED(Status))
                    return Status;

                rt::ComPtr<IInspectable> Boxed;
                rt::ComPtr<wf::IReference<wf::DateTime>> Result;
                Status = BoxDateTime(NewDate, Boxed.Put());
                if (SUCCEEDED(Status))
                    Status = Boxed.As(Result);
                if (FAILED(Status))
                    return Status;
                m_Operation.Complete(Result.Get());

                rt::ComPtr<wuxc::IDatePickedEventArgs> Args;
                Status = DatePickedEventArgs::Create(nullptr, nullptr, Args.Put());
                if (SUCCEEDED(Status))
                    Status = static_cast<DatePickedEventArgs *>(Args.Get())->SetDates(OldDate, NewDate);
                if (FAILED(Status))
                    return Status;
                m_DatePicked.Invoke(static_cast<wuxc::IDatePickerFlyout *>(this), Args.Get());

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

                rt::ComPtr<wuxc::IDatePickerFlyoutPresenter> Created;
                HRESULT Status = DatePickerFlyoutPresenter::Create(nullptr, nullptr, Created.Put());
                if (SUCCEEDED(Status))
                    Status = static_cast<DatePickerFlyoutPresenter *>(Created.Get())->SetOwnerFlyout(Outer());
                if (FAILED(Status))
                    return Status;

                m_PresenterReference = Created;
                m_Presenter = static_cast<DatePickerFlyoutPresenter *>(Created.Get());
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

            FlyoutOperation<DateOperation> m_Operation;
            rt::EventSource<DatePickedHandler> m_DatePicked;
            rt::ComPtr<wuxc::IDatePickerFlyoutPresenter> m_PresenterReference;
            DatePickerFlyoutPresenter *m_Presenter = nullptr;
            rt::ComPtr<wux::IFrameworkElement> m_Target;
            DateTimeFlyoutChrome m_Chrome;
        };

        HRESULT
        CopyDateProperty(
            _In_ const rt::ComPtr<wux::IDependencyProperty> &Property,
            _COM_Outptr_ wux::IDependencyProperty **Value)
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            const HRESULT Status = EnsureDateProperties();
            return FAILED(Status) ? Status : Property.CopyTo(Value);
        }

        class DatePickerFlyoutFactory final
            : public rt::ActivationFactory<DatePickerFlyoutFactory, wuxc::IDatePickerFlyoutStatics, wuxc::IDatePickerFlyoutStatics2>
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

                wuxc::IDatePickerFlyout *Created = nullptr;
                const HRESULT Status = DatePickerFlyout::Create(nullptr, nullptr, &Created);
                if (SUCCEEDED(Status))
                    *Instance = Created;
                return Status;
            }

            STDMETHODIMP
            get_CalendarIdentifierProperty(
                _COM_Outptr_ wux::IDependencyProperty **Value) override
            {
                return CopyDateProperty(CalendarIdentifierProperty, Value);
            }

            STDMETHODIMP
            get_DateProperty(
                _COM_Outptr_ wux::IDependencyProperty **Value) override
            {
                return CopyDateProperty(DateProperty, Value);
            }

            STDMETHODIMP
            get_DayVisibleProperty(
                _COM_Outptr_ wux::IDependencyProperty **Value) override
            {
                return CopyDateProperty(DayVisibleProperty, Value);
            }

            STDMETHODIMP
            get_MonthVisibleProperty(
                _COM_Outptr_ wux::IDependencyProperty **Value) override
            {
                return CopyDateProperty(MonthVisibleProperty, Value);
            }

            STDMETHODIMP
            get_YearVisibleProperty(
                _COM_Outptr_ wux::IDependencyProperty **Value) override
            {
                return CopyDateProperty(YearVisibleProperty, Value);
            }

            STDMETHODIMP
            get_MinYearProperty(
                _COM_Outptr_ wux::IDependencyProperty **Value) override
            {
                return CopyDateProperty(MinYearProperty, Value);
            }

            STDMETHODIMP
            get_MaxYearProperty(
                _COM_Outptr_ wux::IDependencyProperty **Value) override
            {
                return CopyDateProperty(MaxYearProperty, Value);
            }

            STDMETHODIMP
            get_DayFormatProperty(
                _COM_Outptr_ wux::IDependencyProperty **Value) override
            {
                return CopyDateProperty(DayFormatProperty, Value);
            }

            STDMETHODIMP
            get_MonthFormatProperty(
                _COM_Outptr_ wux::IDependencyProperty **Value) override
            {
                return CopyDateProperty(MonthFormatProperty, Value);
            }

            STDMETHODIMP
            get_YearFormatProperty(
                _COM_Outptr_ wux::IDependencyProperty **Value) override
            {
                return CopyDateProperty(YearFormatProperty, Value);
            }
        };

        class DatePickerFlyoutPresenterFactory final
            : public rt::ActivationFactory<DatePickerFlyoutPresenterFactory, wuxc::IDatePickerFlyoutPresenterStatics2>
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

        class DatePickerFlyoutItemFactory final
            : public rt::ActivationFactory<DatePickerFlyoutItemFactory, wuxc::IDatePickerFlyoutItemStatics>
        {
        public:
            static const wchar_t *ClassName() { return ItemClassName; }

            STDMETHODIMP
            get_PrimaryTextProperty(
                _COM_Outptr_ wux::IDependencyProperty **Value) override
            {
                return CopyItemProperty(PrimaryTextProperty, Value);
            }

            STDMETHODIMP
            get_SecondaryTextProperty(
                _COM_Outptr_ wux::IDependencyProperty **Value) override
            {
                return CopyItemProperty(SecondaryTextProperty, Value);
            }

        private:
            static HRESULT
            CopyItemProperty(
                _In_ const rt::ComPtr<wux::IDependencyProperty> &Property,
                _COM_Outptr_ wux::IDependencyProperty **Value)
            {
                if (!Value)
                    return E_POINTER;
                *Value = nullptr;
                const HRESULT Status = EnsureItemProperties();
                return FAILED(Status) ? Status : Property.CopyTo(Value);
            }
        };

        class DatePickedEventArgsFactory final : public rt::ActivationFactory<DatePickedEventArgsFactory>
        {
        public:
            static const wchar_t *ClassName() { return L"Windows.UI.Xaml.Controls.DatePickedEventArgs"; }

            STDMETHODIMP
            ActivateInstance(
                _COM_Outptr_ IInspectable **Instance) override
            {
                if (!Instance)
                    return E_POINTER;
                *Instance = nullptr;

                rt::ComPtr<wuxc::IDatePickedEventArgs> Args;
                const HRESULT Status = DatePickedEventArgs::Create(nullptr, nullptr, Args.Put());
                return FAILED(Status) ? Status : Args->QueryInterface(__uuidof(IInspectable), reinterpret_cast<void **>(Instance));
            }
        };
    }

    HRESULT
    CreateDatePickerFlyout(
        _COM_Outptr_ wuxc::IDatePickerFlyout **Flyout)
    {
        return DatePickerFlyout::Create(nullptr, nullptr, Flyout);
    }

    HRESULT
    CreateDatePickerFlyoutItem(
        _COM_Outptr_ wuxc::IDatePickerFlyoutItem **Item)
    {
        return DatePickerFlyoutItem::Create(nullptr, nullptr, Item);
    }

    HRESULT
    CreateDatePickerFlyoutFactory(
        _COM_Outptr_ IActivationFactory **Factory)
    {
        return rt::CreateFactory<DatePickerFlyoutFactory>(Factory);
    }

    HRESULT
    CreateDatePickerFlyoutPresenterFactory(
        _COM_Outptr_ IActivationFactory **Factory)
    {
        return rt::CreateFactory<DatePickerFlyoutPresenterFactory>(Factory);
    }

    HRESULT
    CreateDatePickerFlyoutItemFactory(
        _COM_Outptr_ IActivationFactory **Factory)
    {
        return rt::CreateFactory<DatePickerFlyoutItemFactory>(Factory);
    }

    HRESULT
    CreateDatePickedEventArgsFactory(
        _COM_Outptr_ IActivationFactory **Factory)
    {
        return rt::CreateFactory<DatePickedEventArgsFactory>(Factory);
    }
}
