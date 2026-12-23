/*
 * PROJECT:     ReactOS Windows.UI.Xaml.Phone
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Flat exports Windows.UI.Xaml.dll calls for picker flyouts and flyout placement
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "phone.hpp"

namespace phone
{
    namespace
    {
        /*
         * Phone placement for portrait windows: the flyout goes under the target when it fits, else above
         * it, falling back to the other side once when allowed. Done reports that a pass placed it.
         */
        void
        PlacePortrait(
            _Inout_ wuxcp::FlyoutPlacementMode *Mode,
            _In_ bool AllowFallback,
            _In_ const wf::Rect &Target,
            _In_ const wf::Size &Size,
            _In_ const wf::Rect &Container,
            _Out_ wf::Rect *Result,
            _Out_ bool *Done)
        {
            *Done = false;

            if (*Mode != wuxcp::FlyoutPlacementMode_Top)
            {
                const FLOAT ContainerBottom = Container.Y + Container.Height;
                const FLOAT TargetBottom = Target.Y + Target.Height;
                const bool Fits = ContainerBottom - TargetBottom >= Size.Height;

                if (!Fits && AllowFallback)
                {
                    *Mode = wuxcp::FlyoutPlacementMode_Top;
                    PlacePortrait(Mode, false, Target, Size, Container, Result, Done);
                }
                if (!*Done)
                {
                    *Mode = wuxcp::FlyoutPlacementMode_Bottom;
                    Result->Y = max(Container.Y, min(TargetBottom, ContainerBottom - Size.Height));
                    Result->X = Container.X;
                    Result->Width = Container.Width;
                    Result->Height = min(Size.Height, Container.Height);
                    *Done = Fits;
                }
                return;
            }

            const bool Fits = Target.Y - Container.Y >= Size.Height;
            if (!Fits && AllowFallback)
            {
                *Mode = wuxcp::FlyoutPlacementMode_Bottom;
                PlacePortrait(Mode, false, Target, Size, Container, Result, Done);
            }
            if (!*Done)
            {
                *Mode = wuxcp::FlyoutPlacementMode_Top;
                Result->Y = max(Target.Y - Size.Height, Container.Y);
                Result->X = Container.X;
                Result->Width = Container.Width;
                Result->Height = min(Size.Height, Container.Height);
                *Done = Fits;
            }
        }

        HRESULT
        ReadRect(
            _In_opt_ IInspectable *Boxed,
            _Out_ wf::Rect *Value)
        {
            *Value = {};
            if (!Boxed)
                return E_POINTER;
            rt::ComPtr<wf::IPropertyValue> Property;
            const HRESULT Status = rt::ComPtr<IInspectable>(Boxed).As(Property);
            return FAILED(Status) ? Status : Property->GetRect(Value);
        }

        HRESULT
        ReadSize(
            _In_opt_ IInspectable *Boxed,
            _Out_ wf::Size *Value)
        {
            *Value = {};
            if (!Boxed)
                return E_POINTER;
            rt::ComPtr<wf::IPropertyValue> Property;
            const HRESULT Status = rt::ComPtr<IInspectable>(Boxed).As(Property);
            return FAILED(Status) ? Status : Property->GetSize(Value);
        }

        HRESULT
        GetTimePickerSelection(
            _In_ IInspectable *Picker,
            _In_ IInspectable *Target,
            _COM_Outptr_ IInspectable **Operation)
        {
            rt::ComPtr<IInspectable> PickerObject(Picker);
            rt::ComPtr<wuxc::ITimePicker> TimePicker;
            HRESULT Status = PickerObject.As(TimePicker);
            if (FAILED(Status))
                return Status;
            if (!TimePicker)
                return E_POINTER;

            rt::ComPtr<wux::IDependencyObject> PickerDependency;
            rt::ComPtr<wuxc::ITimePicker2> TimePicker2;
            rt::ComPtr<wux::IFrameworkElement> TargetElement;
            Status = TimePicker.As(PickerDependency);
            if (SUCCEEDED(Status))
                Status = TimePicker.As(TimePicker2);
            if (SUCCEEDED(Status))
                Status = rt::ComPtr<IInspectable>(Target).As(TargetElement);
            if (FAILED(Status))
                return Status;
            if (!TargetElement)
                return E_POINTER;

            rt::ComPtr<wuxc::ITimePickerFlyout> Flyout;
            Status = CreateTimePickerFlyout(Flyout.Put());
            if (FAILED(Status))
                return Status;

            rt::ComPtr<wux::IDependencyObject> FlyoutDependency;
            rt::ComPtr<wuxcp::IFlyoutBase2> Flyout2;
            Status = Flyout.As(FlyoutDependency);
            if (SUCCEEDED(Status))
                Status = Flyout.As(Flyout2);
            if (FAILED(Status))
                return Status;

            rt::String Clock;
            INT32 Increment = 0;
            wf::TimeSpan Time = {};
            wuxc::LightDismissOverlayMode Overlay = wuxc::LightDismissOverlayMode_Off;
            wux::ElementSoundMode Sound = wux::ElementSoundMode_Default;
            Status = TimePicker->get_ClockIdentifier(Clock.Put());
            if (SUCCEEDED(Status))
                Status = TimePicker->get_MinuteIncrement(&Increment);
            if (SUCCEEDED(Status))
                Status = TimePicker->get_Time(&Time);
            if (SUCCEEDED(Status))
                Status = TimePicker2->get_LightDismissOverlayMode(&Overlay);
            if (SUCCEEDED(Status))
                Status = GetEffectiveSoundMode(PickerDependency.Get(), &Sound);
            if (FAILED(Status))
                return Status;

            /* The picker's own title, or the stock one */
            rt::String Title;
            Status = GetPickerTitle(PickerDependency.Get(), IDS_PHONE_CHOOSE_TIME, Title.Put());
            if (FAILED(Status))
                return Status;

            rt::ComPtr<IInspectable> BoxedTitle;
            Status = BoxString(Title.Get(), BoxedTitle.Put());
            if (SUCCEEDED(Status))
                Status = FlyoutDependency->SetValue(PickerTitleProperty.Get(), BoxedTitle.Get());
            if (SUCCEEDED(Status))
                Status = Flyout->put_ClockIdentifier(Clock.Get());
            if (SUCCEEDED(Status))
                Status = Flyout->put_MinuteIncrement(Increment);
            if (SUCCEEDED(Status))
                Status = Flyout->put_Time(Time);
            if (SUCCEEDED(Status))
                Status = Flyout2->put_LightDismissOverlayMode(Overlay);
            if (SUCCEEDED(Status))
                Status = Flyout2->put_ElementSoundMode(Sound);
            if (FAILED(Status))
                return Status;

            rt::ComPtr<wf::IAsyncOperation<wf::IReference<wf::TimeSpan> *>> Shown;
            Status = Flyout->ShowAtAsync(TargetElement.Get(), Shown.Put());
            if (FAILED(Status))
                return Status;
            return Shown->QueryInterface(__uuidof(IInspectable), reinterpret_cast<void **>(Operation));
        }

        HRESULT
        GetDatePickerSelection(
            _In_ IInspectable *Picker,
            _In_ IInspectable *Target,
            _COM_Outptr_ IInspectable **Operation)
        {
            rt::ComPtr<IInspectable> PickerObject(Picker);
            rt::ComPtr<wuxc::IDatePicker> DatePicker;
            HRESULT Status = PickerObject.As(DatePicker);
            if (FAILED(Status))
                return Status;
            if (!DatePicker)
                return E_POINTER;

            rt::ComPtr<wux::IDependencyObject> PickerDependency;
            rt::ComPtr<wuxc::IDatePicker2> DatePicker2;
            rt::ComPtr<wux::IFrameworkElement> TargetElement;
            Status = DatePicker.As(PickerDependency);
            if (SUCCEEDED(Status))
                Status = DatePicker.As(DatePicker2);
            if (SUCCEEDED(Status))
                Status = rt::ComPtr<IInspectable>(Target).As(TargetElement);
            if (FAILED(Status))
                return Status;
            if (!TargetElement)
                return E_POINTER;

            rt::ComPtr<wuxc::IDatePickerFlyout> Flyout;
            Status = CreateDatePickerFlyout(Flyout.Put());
            if (FAILED(Status))
                return Status;

            rt::ComPtr<wux::IDependencyObject> FlyoutDependency;
            rt::ComPtr<wuxc::IDatePickerFlyout2> Flyout2;
            rt::ComPtr<wuxcp::IFlyoutBase2> FlyoutBase2;
            Status = Flyout.As(FlyoutDependency);
            if (SUCCEEDED(Status))
                Status = Flyout.As(Flyout2);
            if (SUCCEEDED(Status))
                Status = Flyout.As(FlyoutBase2);
            if (FAILED(Status))
                return Status;

            rt::String Calendar;
            rt::String DayFormat;
            rt::String MonthFormat;
            rt::String YearFormat;
            boolean DayVisible = FALSE;
            boolean MonthVisible = FALSE;
            boolean YearVisible = FALSE;
            wf::DateTime MinYear = {};
            wf::DateTime MaxYear = {};
            wf::DateTime Date = {};
            wuxc::LightDismissOverlayMode Overlay = wuxc::LightDismissOverlayMode_Off;
            wux::ElementSoundMode Sound = wux::ElementSoundMode_Default;
            Status = DatePicker->get_CalendarIdentifier(Calendar.Put());
            if (SUCCEEDED(Status))
                Status = DatePicker->get_DayVisible(&DayVisible);
            if (SUCCEEDED(Status))
                Status = DatePicker->get_MonthVisible(&MonthVisible);
            if (SUCCEEDED(Status))
                Status = DatePicker->get_YearVisible(&YearVisible);
            if (SUCCEEDED(Status))
                Status = DatePicker->get_MinYear(&MinYear);
            if (SUCCEEDED(Status))
                Status = DatePicker->get_MaxYear(&MaxYear);
            if (SUCCEEDED(Status))
                Status = DatePicker->get_Date(&Date);
            if (SUCCEEDED(Status))
                Status = DatePicker->get_DayFormat(DayFormat.Put());
            if (SUCCEEDED(Status))
                Status = DatePicker->get_MonthFormat(MonthFormat.Put());
            if (SUCCEEDED(Status))
                Status = DatePicker->get_YearFormat(YearFormat.Put());
            if (SUCCEEDED(Status))
                Status = DatePicker2->get_LightDismissOverlayMode(&Overlay);
            if (SUCCEEDED(Status))
                Status = GetEffectiveSoundMode(PickerDependency.Get(), &Sound);
            if (FAILED(Status))
                return Status;

            rt::String Title;
            rt::ComPtr<IInspectable> BoxedTitle;
            Status = GetPickerTitle(PickerDependency.Get(), IDS_PHONE_CHOOSE_DATE, Title.Put());
            if (SUCCEEDED(Status))
                Status = BoxString(Title.Get(), BoxedTitle.Put());
            if (SUCCEEDED(Status))
                Status = FlyoutDependency->SetValue(PickerTitleProperty.Get(), BoxedTitle.Get());
            if (SUCCEEDED(Status))
                Status = Flyout->put_CalendarIdentifier(Calendar.Get());
            if (SUCCEEDED(Status))
                Status = Flyout->put_MinYear(MinYear);
            if (SUCCEEDED(Status))
                Status = Flyout->put_MaxYear(MaxYear);
            if (SUCCEEDED(Status))
                Status = Flyout->put_DayVisible(DayVisible);
            if (SUCCEEDED(Status))
                Status = Flyout->put_MonthVisible(MonthVisible);
            if (SUCCEEDED(Status))
                Status = Flyout->put_YearVisible(YearVisible);
            if (SUCCEEDED(Status))
                Status = Flyout->put_Date(Date);
            if (SUCCEEDED(Status))
                Status = Flyout2->put_DayFormat(DayFormat.Get());
            if (SUCCEEDED(Status))
                Status = Flyout2->put_MonthFormat(MonthFormat.Get());
            if (SUCCEEDED(Status))
                Status = Flyout2->put_YearFormat(YearFormat.Get());
            if (SUCCEEDED(Status))
                Status = FlyoutBase2->put_LightDismissOverlayMode(Overlay);
            if (SUCCEEDED(Status))
                Status = FlyoutBase2->put_ElementSoundMode(Sound);
            if (FAILED(Status))
                return Status;

            rt::ComPtr<wf::IAsyncOperation<wf::IReference<wf::DateTime> *>> Shown;
            Status = Flyout->ShowAtAsync(TargetElement.Get(), Shown.Put());
            if (FAILED(Status))
                return Status;
            return Shown->QueryInterface(__uuidof(IInspectable), reinterpret_cast<void **>(Operation));
        }
    }

    /* Placement of a flyout on a phone-sized window; only menu flyouts follow their target */
    HRESULT
    CalculateFlyoutPlacement(
        _In_ wuxcp::IFlyoutBase *Flyout,
        _In_ bool AllowFallbacks,
        _In_ const wf::Rect &Target,
        _In_ const wf::Size &Size,
        _In_ const wf::Rect &Container,
        _Inout_ wuxcp::FlyoutPlacementMode *Mode,
        _Out_ wf::Rect *Result)
    {
        static const IID MenuFlyoutIid = { 0xad3210f1, 0x985b, 0x4171, { 0xbb, 0xba, 0x67, 0xbc, 0xc7, 0x29, 0x64, 0x9b } };
        rt::ComPtr<IUnknown> Menu;
        rt::ComPtr<wuxcp::IFlyoutBase>(Flyout)->QueryInterface(MenuFlyoutIid, Menu.PutVoid());

        if (!Menu)
        {
            if (*Mode == wuxcp::FlyoutPlacementMode_Full)
            {
                *Result = Container;
            }
            else
            {
                *Mode = wuxcp::FlyoutPlacementMode_Top;
                *Result = { Container.X, Container.Y, Container.Width, min(Size.Height, Container.Height) };
            }
            return S_OK;
        }

        if (Container.Width <= Container.Height)
        {
            if (*Mode != wuxcp::FlyoutPlacementMode_Top)
                *Mode = wuxcp::FlyoutPlacementMode_Bottom;
            bool Done;
            PlacePortrait(Mode, AllowFallbacks, Target, Size, Container, Result, &Done);
            return S_OK;
        }

        /* Landscape: a square against the left or right edge */
        Result->Y = Container.Y;
        Result->Width = Container.Height;
        Result->Height = Container.Height;
        if (*Mode != wuxcp::FlyoutPlacementMode_Left)
        {
            *Mode = wuxcp::FlyoutPlacementMode_Right;
            Result->X = Container.X + (Container.Width - Container.Height);
        }
        else
        {
            Result->X = Container.X;
        }
        return S_OK;
    }
}

extern "C"
HRESULT
WINAPI
XamlControlsCalculateFlyoutPlacement(
    _In_ IInspectable *Flyout,
    _In_ INT32 Placement,
    _In_ BOOLEAN AllowFallbacks,
    _In_ IInspectable *PlacementTargetRect,
    _In_ IInspectable *ControlSize,
    _In_ IInspectable *ContainerRect,
    _Out_ INT32 *ResultPlacement,
    _COM_Outptr_ IInspectable **ResultRect)
{
    using namespace phone;

    rt::ComPtr<wuxcp::IFlyoutBase> FlyoutBase;
    HRESULT Status = rt::ComPtr<IInspectable>(Flyout).As(FlyoutBase);
    if (FAILED(Status))
        return Status;

    wf::Rect Target;
    wf::Size Size;
    wf::Rect Container;
    Status = ReadRect(PlacementTargetRect, &Target);
    if (SUCCEEDED(Status))
        Status = ReadSize(ControlSize, &Size);
    if (SUCCEEDED(Status))
        Status = ReadRect(ContainerRect, &Container);
    if (FAILED(Status))
        return Status;

    auto Mode = static_cast<wuxcp::FlyoutPlacementMode>(Placement);
    wf::Rect Result = {};
    Status = CalculateFlyoutPlacement(FlyoutBase.Get(), AllowFallbacks != FALSE, Target, Size, Container, &Mode, &Result);
    if (FAILED(Status))
        return Status;

    rt::ComPtr<IInspectable> Boxed;
    Status = BoxRect(Result, Boxed.Put());
    if (FAILED(Status))
        return Status;

    *ResultPlacement = Mode;
    return Boxed->QueryInterface(__uuidof(IInspectable), reinterpret_cast<void **>(ResultRect));
}

extern "C"
HRESULT
WINAPI
XamlControlsGetTimePickerSelection(
    _In_ IInspectable *Picker,
    _In_ IInspectable *Target,
    _COM_Outptr_ IInspectable **Operation)
{
    return phone::GetTimePickerSelection(Picker, Target, Operation);
}

extern "C"
HRESULT
WINAPI
XamlControlsGetDatePickerSelection(
    _In_ IInspectable *Picker,
    _In_ IInspectable *Target,
    _COM_Outptr_ IInspectable **Operation)
{
    return phone::GetDatePickerSelection(Picker, Target, Operation);
}

/* A combo box on a small screen picks through a ListPickerFlyout; the operation yields the new index */
extern "C"
HRESULT
WINAPI
XamlControlsGetListPickerSelection(
    _In_ IInspectable *ComboBox,
    _COM_Outptr_ IInspectable **Operation)
{
    using namespace phone;

    rt::ComPtr<wuxc::IComboBox> Combo;
    HRESULT Status = rt::ComPtr<IInspectable>(ComboBox).As(Combo);
    if (FAILED(Status))
        return Status;

    rt::ComPtr<wux::IFrameworkElement> Target;
    Status = Combo.As(Target);
    if (FAILED(Status))
        return Status;

    rt::ComPtr<wuxc::IListPickerFlyout> Flyout;
    Status = CreateListPickerFlyout(Flyout.Put());
    if (FAILED(Status))
        return Status;

    return StartListPickerSelection(Flyout.Get(), Target.Get(), Operation);
}

extern "C"
HRESULT
WINAPI
XamlControlsTestHookCreateLoopingSelector(
    _COM_Outptr_ IInspectable **Selector)
{
    if (!Selector)
        return E_POINTER;
    *Selector = nullptr;

    rt::ComPtr<wuxcp::ILoopingSelector> Created;
    const HRESULT Status = phone::CreateLoopingSelector(Created.Put());
    if (FAILED(Status))
        return Status;
    return Created->QueryInterface(__uuidof(IInspectable), reinterpret_cast<void **>(Selector));
}

/* Platform resources ship inside Windows.UI.Xaml.dll's own resource packages */
extern "C"
HRESULT
WINAPI
XamlControlsGetPlatformResourcesModuleHandle(
    _Out_ HMODULE *Module)
{
    *Module = nullptr;
    return E_NOTIMPL;
}

extern "C"
HRESULT
WINAPI
XamlControlsGetPlatformMetadataProvider(
    _Out_ IInspectable **Provider)
{
    UNREFERENCED_PARAMETER(Provider);
    return E_NOTIMPL;
}

/* The strings live in this module, so there is no separate library to free */
extern "C"
VOID
WINAPI
XamlTestHookFreePhoneResourceLibrary(VOID)
{
}

/* Suspend telemetry is not collected */
extern "C"
VOID
WINAPI
SendTelemetryOnSuspend(
    _In_ BOOLEAN Suspending)
{
    UNREFERENCED_PARAMETER(Suspending);
}

namespace
{
    /*
     * Laid out like the shared pointer callers expect back: the object, then its reference block.
     * The destructor makes it come back through a hidden pointer as that type does.
     */
    struct ServiceReference
    {
        PVOID Object = nullptr;
        PVOID Control = nullptr;

        ~ServiceReference()
        {
        }
    };

    /*
     * Process wide store of shared services keyed by GUID. Other modules reach it through
     * GetDependencyLocatorStorage, so the virtual slot order is fixed: Get, then SetDestroyedCallback.
     */
    class DependencyStorage
    {
    public:
        /* Nothing in this module registers a service, so every lookup comes back empty */
        virtual ServiceReference
        Get(
            _In_ const GUID &Id,
            _In_ bool Create)
        {
            UNREFERENCED_PARAMETER(Id);
            UNREFERENCED_PARAMETER(Create);
            return ServiceReference();
        }

        virtual void
        SetDestroyedCallback(
            _In_opt_ PVOID Callback)
        {
            m_DestroyedCallback = Callback;
        }

    private:
        PVOID m_DestroyedCallback = nullptr;
    };

    std::mutex StorageLock;
}

/* Hands out the module's storage, building it on first use */
extern "C"
PVOID
WINAPI
GetDependencyLocatorStorage(VOID)
{
    static DependencyStorage *Storage = nullptr;

    std::scoped_lock Lock(StorageLock);
    if (!Storage)
        Storage = new (std::nothrow) DependencyStorage();
    return Storage;
}
