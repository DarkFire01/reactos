/*
 * PROJECT:     ReactOS Windows.UI.Xaml.Phone
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Pivot, its items, header and panels
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "pivotabi.hpp"
#include "overrides.hpp"
#include <cmath>

namespace wdi = ABI::Windows::Devices::Input;
namespace wgdi = ABI::Windows::Graphics::Display;
namespace wuvm = ABI::Windows::UI::ViewManagement;

namespace phone
{
    namespace
    {
        constexpr PCWSTR PivotClassName = L"Windows.UI.Xaml.Controls.Pivot";
        constexpr PCWSTR PivotItemClassName = L"Windows.UI.Xaml.Controls.PivotItem";
        constexpr PCWSTR ItemEventArgsClassName = L"Windows.UI.Xaml.Controls.PivotItemEventArgs";
        constexpr PCWSTR HeaderItemClassName = L"Windows.UI.Xaml.Controls.Primitives.PivotHeaderItem";
        constexpr PCWSTR HeaderPanelClassName = L"Windows.UI.Xaml.Controls.Primitives.PivotHeaderPanel";
        constexpr PCWSTR PanelClassName = L"Windows.UI.Xaml.Controls.Primitives.PivotPanel";

        /**
         * @brief
         * Returns the vector behind an ItemsControl's Items collection.
         */
        HRESULT
        ItemsVector(
            _In_ wuxc::IItemsControl *Control,
            _Out_ rt::ComPtr<wfc::IVector<IInspectable *>> &Items)
        {
            rt::ComPtr<wfc::IObservableVector<IInspectable *>> Observable;
            HRESULT Status;

            Items.Reset();
            Status = Control->get_Items(Observable.Put());
            if (SUCCEEDED(Status) && !Observable)
                Status = E_POINTER;
            if (SUCCEEDED(Status))
                Status = Observable.As(Items);
            return Status;
        }

        /* Sections of a carousel panel; the resting view sits in the middle */
        constexpr DOUBLE CarouselSections = 1000.0;

        /* Part of a section a pan has to cover before the selection moves */
        constexpr DOUBLE SwitchFraction = 0.25;

        constexpr DOUBLE LayoutTolerance = 0.001;

        /* Item fly out and fly in, in milliseconds and pixels */
        constexpr INT64 FlyOutMoveTime = 83;
        constexpr INT64 FlyOutFadeTime = 67;
        constexpr INT64 FlyInMoveTime = 767;
        constexpr INT64 FlyInFadeTime = 333;
        constexpr DOUBLE FlyOutDistance = 7.0;
        constexpr DOUBLE FlyInDistance = 20.0;
        constexpr wf::Point EaseFirst = { 0.1f, 0.9f };
        constexpr wf::Point EaseSecond = { 0.2f, 1.0f };

        /* Virtual keys and modifier bits the Pivot reacts to */
        constexpr INT32 KeyTab = 9;
        constexpr INT32 KeyEnd = 35;
        constexpr INT32 KeyHome = 36;
        constexpr INT32 KeyLeft = 37;
        constexpr INT32 KeyRight = 39;
        constexpr INT32 KeyGamepadRightShoulder = 199;
        constexpr INT32 KeyGamepadLeftShoulder = 200;
        constexpr UINT32 ModifierControl = 1;
        constexpr UINT32 ModifierShift = 4;

        const wuxc::ScrollMode ScrollDisabled = static_cast<wuxc::ScrollMode>(0);
        const wuxc::ScrollMode ScrollEnabled = static_cast<wuxc::ScrollMode>(1);
        const wuxc::Orientation HorizontalOrientation = static_cast<wuxc::Orientation>(1);

        std::mutex PropertyLock;
        rt::ComPtr<wux::IDependencyProperty> TitleProperty;
        rt::ComPtr<wux::IDependencyProperty> TitleTemplateProperty;
        rt::ComPtr<wux::IDependencyProperty> LeftHeaderProperty;
        rt::ComPtr<wux::IDependencyProperty> LeftHeaderTemplateProperty;
        rt::ComPtr<wux::IDependencyProperty> RightHeaderProperty;
        rt::ComPtr<wux::IDependencyProperty> RightHeaderTemplateProperty;
        rt::ComPtr<wux::IDependencyProperty> HeaderTemplateProperty;
        rt::ComPtr<wux::IDependencyProperty> SelectedIndexProperty;
        rt::ComPtr<wux::IDependencyProperty> SelectedItemProperty;
        rt::ComPtr<wux::IDependencyProperty> IsLockedProperty;
        rt::ComPtr<wux::IDependencyProperty> HeaderFocusVisualPlacementProperty;
        rt::ComPtr<wux::IDependencyProperty> IsHeaderItemsCarouselEnabledProperty;
        rt::ComPtr<wux::IDependencyProperty> SlideInAnimationGroupProperty;
        rt::ComPtr<wux::IDependencyProperty> HeaderProperty;

        template <class Enum>
        struct EnumName;

        template <>
        struct EnumName<wuxc::PivotHeaderFocusVisualPlacement>
        {
            static constexpr const wchar_t *Value = L"Windows.Foundation.IReference`1<Windows.UI.Xaml.Controls.PivotHeaderFocusVisualPlacement>";
        };

        template <>
        struct EnumName<wuxc::PivotSlideInAnimationGroup>
        {
            static constexpr const wchar_t *Value = L"Windows.Foundation.IReference`1<Windows.UI.Xaml.Controls.PivotSlideInAnimationGroup>";
        };

        /* Boxed enumeration value, the form XAML stores enum typed properties in */
        template <class Enum>
        class EnumReference final
            : public rt::Object<EnumReference<Enum>, wf::IReference<Enum>, wf::IPropertyValue>
        {
        public:
            explicit EnumReference(
                Enum Value) noexcept : m_Value(Value)
            {
            }

            static const wchar_t *ClassName() { return EnumName<Enum>::Value; }

            STDMETHODIMP
            get_Value(
                _Out_ Enum *Value) override
            {
                if (!Value)
                    return E_POINTER;
                *Value = m_Value;
                return S_OK;
            }

            STDMETHODIMP
            get_Type(
                _Out_ wf::PropertyType *Type) override
            {
                if (!Type)
                    return E_POINTER;
                *Type = wf::PropertyType_OtherType;
                return S_OK;
            }

            STDMETHODIMP
            get_IsNumericScalar(
                _Out_ boolean *Value) override
            {
                if (!Value)
                    return E_POINTER;
                *Value = FALSE;
                return S_OK;
            }

            STDMETHODIMP
            GetInt32(
                _Out_ INT32 *Value) override
            {
                if (!Value)
                    return E_POINTER;
                *Value = m_Value;
                return S_OK;
            }

            STDMETHODIMP
            GetUInt32(
                _Out_ UINT32 *Value) override
            {
                if (!Value)
                    return E_POINTER;
                *Value = static_cast<UINT32>(m_Value);
                return S_OK;
            }

            /* Every other accessor is not implemented, as in Windows */
            STDMETHODIMP
            GetUInt8(
                _Out_ BYTE *) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetInt16(
                _Out_ INT16 *) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetUInt16(
                _Out_ UINT16 *) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetInt64(
                _Out_ INT64 *) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetUInt64(
                _Out_ UINT64 *) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetSingle(
                _Out_ FLOAT *) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetDouble(
                _Out_ DOUBLE *) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetChar16(
                _Out_ WCHAR *) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetBoolean(
                _Out_ boolean *) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetString(
                _Out_ HSTRING *) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetGuid(
                _Out_ GUID *) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetDateTime(
                _Out_ wf::DateTime *) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetTimeSpan(
                _Out_ wf::TimeSpan *) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetPoint(
                _Out_ wf::Point *) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetSize(
                _Out_ wf::Size *) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetRect(
                _Out_ wf::Rect *) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetUInt8Array(
                _Out_ UINT32 *,
                _Out_ BYTE **) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetInt16Array(
                _Out_ UINT32 *,
                _Out_ INT16 **) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetUInt16Array(
                _Out_ UINT32 *,
                _Out_ UINT16 **) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetInt32Array(
                _Out_ UINT32 *,
                _Out_ INT32 **) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetUInt32Array(
                _Out_ UINT32 *,
                _Out_ UINT32 **) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetInt64Array(
                _Out_ UINT32 *,
                _Out_ INT64 **) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetUInt64Array(
                _Out_ UINT32 *,
                _Out_ UINT64 **) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetSingleArray(
                _Out_ UINT32 *,
                _Out_ FLOAT **) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetDoubleArray(
                _Out_ UINT32 *,
                _Out_ DOUBLE **) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetChar16Array(
                _Out_ UINT32 *,
                _Out_ WCHAR **) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetBooleanArray(
                _Out_ UINT32 *,
                _Out_ boolean **) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetStringArray(
                _Out_ UINT32 *,
                _Out_ HSTRING **) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetInspectableArray(
                _Out_ UINT32 *,
                _Out_ IInspectable ***) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetGuidArray(
                _Out_ UINT32 *,
                _Out_ GUID **) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetDateTimeArray(
                _Out_ UINT32 *,
                _Out_ wf::DateTime **) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetTimeSpanArray(
                _Out_ UINT32 *,
                _Out_ wf::TimeSpan **) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetPointArray(
                _Out_ UINT32 *,
                _Out_ wf::Point **) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetSizeArray(
                _Out_ UINT32 *,
                _Out_ wf::Size **) override
            {
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetRectArray(
                _Out_ UINT32 *,
                _Out_ wf::Rect **) override
            {
                return E_NOTIMPL;
            }

        private:
            Enum m_Value;
        };

        template <class Enum>
        HRESULT
        BoxEnum(
            _In_ Enum Value,
            _COM_Outptr_ IInspectable **Boxed)
        {
            *Boxed = nullptr;
            auto Created = rt::Make<EnumReference<Enum>>(Value);
            if (!Created)
                return E_OUTOFMEMORY;
            return Created->QueryInterface(__uuidof(IInspectable), reinterpret_cast<void **>(Boxed));
        }

        template <class Enum>
        HRESULT
        UnboxEnum(
            _In_opt_ IInspectable *Boxed,
            _Out_ Enum *Value)
        {
            *Value = static_cast<Enum>(0);
            if (!Boxed)
                return S_OK;

            rt::ComPtr<IInspectable> Holder(Boxed);
            if (auto Reference = Holder.TryAs<wf::IReference<Enum>>())
                return Reference->get_Value(Value);

            INT32 Raw = 0;
            const HRESULT Status = UnboxInt32(Boxed, &Raw);
            if (SUCCEEDED(Status))
                *Value = static_cast<Enum>(Raw);
            return Status;
        }

        HRESULT
        ReadObject(
            _In_ IInspectable *Object,
            _In_ const rt::ComPtr<wux::IDependencyProperty> &Property,
            _Outptr_result_maybenull_ IInspectable **Value)
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            return GetPropertyValue(Object, Property.Get(), Value);
        }

        template <class Interface>
        HRESULT
        ReadTyped(
            _In_ IInspectable *Object,
            _In_ const rt::ComPtr<wux::IDependencyProperty> &Property,
            _Outptr_result_maybenull_ Interface **Value)
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;

            rt::ComPtr<IInspectable> Boxed;
            const HRESULT Status = GetPropertyValue(Object, Property.Get(), Boxed.Put());
            if (FAILED(Status) || !Boxed)
                return Status;
            return Boxed->QueryInterface(__uuidof(Interface), reinterpret_cast<void **>(Value));
        }

        HRESULT
        ReadBoolean(
            _In_ IInspectable *Object,
            _In_ const rt::ComPtr<wux::IDependencyProperty> &Property,
            _Out_ boolean *Value)
        {
            if (!Value)
                return E_POINTER;
            *Value = FALSE;

            rt::ComPtr<IInspectable> Boxed;
            const HRESULT Status = GetPropertyValue(Object, Property.Get(), Boxed.Put());
            if (FAILED(Status) || !Boxed)
                return Status;
            return UnboxBoolean(Boxed.Get(), Value);
        }

        HRESULT
        WriteBoolean(
            _In_ IInspectable *Object,
            _In_ const rt::ComPtr<wux::IDependencyProperty> &Property,
            _In_ boolean Value)
        {
            rt::ComPtr<IInspectable> Boxed;
            const HRESULT Status = BoxBoolean(Value != FALSE, Boxed.Put());
            return FAILED(Status) ? Status : SetPropertyValue(Object, Property.Get(), Boxed.Get());
        }

        HRESULT
        ReadInt32(
            _In_ IInspectable *Object,
            _In_ const rt::ComPtr<wux::IDependencyProperty> &Property,
            _Out_ INT32 *Value)
        {
            if (!Value)
                return E_POINTER;
            *Value = 0;

            rt::ComPtr<IInspectable> Boxed;
            const HRESULT Status = GetPropertyValue(Object, Property.Get(), Boxed.Put());
            if (FAILED(Status) || !Boxed)
                return Status;
            return UnboxInt32(Boxed.Get(), Value);
        }

        HRESULT
        WriteInt32(
            _In_ IInspectable *Object,
            _In_ const rt::ComPtr<wux::IDependencyProperty> &Property,
            _In_ INT32 Value)
        {
            rt::ComPtr<IInspectable> Boxed;
            const HRESULT Status = BoxInt32(Value, Boxed.Put());
            return FAILED(Status) ? Status : SetPropertyValue(Object, Property.Get(), Boxed.Get());
        }

        HRESULT
        CopyProperty(
            _In_ const rt::ComPtr<wux::IDependencyProperty> &Property,
            _COM_Outptr_result_maybenull_ wux::IDependencyProperty **Value)
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            return Property.CopyTo(Value);
        }

        HRESULT
        GoToVisualState(
            _In_ wuxc::IControl *Control,
            _In_z_ PCWSTR State,
            _In_ bool UseTransitions)
        {
            rt::ComPtr<wux::IVisualStateManagerStatics> Manager;
            HRESULT Status = GetStatics(L"Windows.UI.Xaml.VisualStateManager", Manager);
            if (FAILED(Status))
                return Status;

            boolean Changed = FALSE;
            return Manager->GoToState(Control, rt::StringReference(State).Get(), UseTransitions, &Changed);
        }

        bool
        SameObject(
            _In_opt_ IUnknown *First,
            _In_opt_ IUnknown *Second)
        {
            if (!First || !Second)
                return First == Second;

            rt::ComPtr<IUnknown> FirstIdentity;
            rt::ComPtr<IUnknown> SecondIdentity;
            First->QueryInterface(IID_IUnknown, FirstIdentity.PutVoid());
            Second->QueryInterface(IID_IUnknown, SecondIdentity.PutVoid());
            return FirstIdentity.Get() == SecondIdentity.Get();
        }

        HRESULT
        GetFirstVisualChild(
            _In_ IInspectable *Element,
            _Out_ rt::ComPtr<wux::IUIElement> &Child)
        {
            Child.Reset();

            rt::ComPtr<wuxm::IVisualTreeHelperStatics> Tree;
            HRESULT Status = GetStatics(L"Windows.UI.Xaml.Media.VisualTreeHelper", Tree);
            if (FAILED(Status))
                return Status;

            rt::ComPtr<wux::IDependencyObject> Reference;
            Status = rt::ComPtr<IInspectable>(Element).As(Reference);
            if (FAILED(Status))
                return Status;

            INT32 Count = 0;
            Status = Tree->GetChildrenCount(Reference.Get(), &Count);
            if (FAILED(Status) || Count <= 0)
                return Status;

            rt::ComPtr<wux::IDependencyObject> First;
            Status = Tree->GetChild(Reference.Get(), 0, First.Put());
            if (SUCCEEDED(Status) && First)
                Child = First.TryAs<wux::IUIElement>();
            return Status;
        }

        /* Animation durations collapse to nothing when the user turned animations off */
        wuxma::KeyTime
        MakeKeyTime(
            _In_ INT64 Milliseconds)
        {
            static int Enabled = -1;
            if (Enabled < 0)
            {
                Enabled = 1;
                rt::ComPtr<wuvm::IUISettings> Settings;
                if (SUCCEEDED(Activate(L"Windows.UI.ViewManagement.UISettings", Settings)))
                {
                    boolean Value = TRUE;
                    if (SUCCEEDED(Settings->get_AnimationsEnabled(&Value)))
                        Enabled = Value ? 1 : 0;
                }
            }

            wuxma::KeyTime Time = {};
            Time.TimeSpan.Duration = Enabled ? Milliseconds * 10000 : 0;
            return Time;
        }

        HRESULT
        AddKeyFrame(
            _In_ wfc::IVector<wuxma::DoubleKeyFrame *> *Frames,
            _In_z_ PCWSTR ClassName,
            _In_ DOUBLE Value,
            _In_ wuxma::KeyTime Time)
        {
            rt::ComPtr<wuxma::IDoubleKeyFrame> Frame;
            HRESULT Status = Activate(ClassName, Frame);
            if (SUCCEEDED(Status))
                Status = Frame->put_Value(Value);
            if (SUCCEEDED(Status))
                Status = Frame->put_KeyTime(Time);
            if (FAILED(Status))
                return Status;

            if (auto Spline = Frame.TryAs<wuxma::ISplineDoubleKeyFrame>())
            {
                rt::ComPtr<wuxma::IKeySpline> Curve;
                Status = Activate(L"Windows.UI.Xaml.Media.Animation.KeySpline", Curve);
                if (SUCCEEDED(Status))
                    Status = Curve->put_ControlPoint1(EaseFirst);
                if (SUCCEEDED(Status))
                    Status = Curve->put_ControlPoint2(EaseSecond);
                if (SUCCEEDED(Status))
                    Status = Spline->put_KeySpline(Curve.Get());
                if (FAILED(Status))
                    return Status;
            }
            return Frames->Append(Frame.Get());
        }

        /*
         * Appends to Storyboard an animation of Path on Target that holds From at the start and
         * reaches To after Milliseconds, eased or linear.
         */
        HRESULT
        AddAnimation(
            _In_ wuxma::IStoryboard *Storyboard,
            _In_ IInspectable *Target,
            _In_z_ PCWSTR Path,
            _In_ DOUBLE From,
            _In_ DOUBLE To,
            _In_ INT64 Milliseconds,
            _In_ bool Eased)
        {
            rt::ComPtr<wuxma::IDoubleAnimationUsingKeyFrames> Animation;
            HRESULT Status = Activate(L"Windows.UI.Xaml.Media.Animation.DoubleAnimationUsingKeyFrames", Animation);
            if (FAILED(Status))
                return Status;

            rt::ComPtr<wfc::IVector<wuxma::DoubleKeyFrame *>> Frames;
            Status = Animation->get_KeyFrames(Frames.Put());
            if (FAILED(Status))
                return Status;
            if (!Frames)
                return E_UNEXPECTED;

            Status = AddKeyFrame(Frames.Get(), L"Windows.UI.Xaml.Media.Animation.DiscreteDoubleKeyFrame", From, MakeKeyTime(0));
            if (SUCCEEDED(Status))
            {
                Status = AddKeyFrame(Frames.Get(),
                                     Eased ? L"Windows.UI.Xaml.Media.Animation.SplineDoubleKeyFrame" : L"Windows.UI.Xaml.Media.Animation.LinearDoubleKeyFrame",
                                     To,
                                     MakeKeyTime(Milliseconds));
            }
            if (FAILED(Status))
                return Status;

            rt::ComPtr<wuxma::ITimeline> Timeline;
            rt::ComPtr<wux::IDependencyObject> TargetObject;
            Status = Animation.As(Timeline);
            if (SUCCEEDED(Status))
                Status = rt::ComPtr<IInspectable>(Target).As(TargetObject);
            if (FAILED(Status))
                return Status;

            rt::ComPtr<wuxma::IStoryboardStatics> Statics;
            Status = GetStatics(L"Windows.UI.Xaml.Media.Animation.Storyboard", Statics);
            if (SUCCEEDED(Status))
                Status = Statics->SetTarget(Timeline.Get(), TargetObject.Get());
            if (SUCCEEDED(Status))
                Status = Statics->SetTargetProperty(Timeline.Get(), rt::StringReference(Path).Get());
            if (FAILED(Status))
                return Status;

            rt::ComPtr<wfc::IVector<wuxma::Timeline *>> Children;
            Status = Storyboard->get_Children(Children.Put());
            if (FAILED(Status))
                return Status;
            return Children ? Children->Append(Timeline.Get()) : E_UNEXPECTED;
        }

        HRESULT
        OnPivotPropertyChanged(
            _In_ wux::IDependencyObject *Object,
            _In_ wux::IDependencyPropertyChangedEventArgs *Args);

        HRESULT
        EnsurePivotProperties()
        {
            std::scoped_lock Lock(PropertyLock);
            if (HeaderProperty)
                return S_OK;

            auto Changed = MakeCallback<wux::IPropertyChangedCallback>([](wux::IDependencyObject *Object, wux::IDependencyPropertyChangedEventArgs *Args) -> HRESULT {
                return OnPivotPropertyChanged(Object, Args);
            });
            if (!Changed)
                return E_OUTOFMEMORY;

            rt::ComPtr<IInspectable> FirstIndex;
            rt::ComPtr<IInspectable> NotLocked;
            rt::ComPtr<IInspectable> Carousel;
            rt::ComPtr<IInspectable> Placement;
            rt::ComPtr<IInspectable> SlideGroup;
            HRESULT Status = BoxInt32(0, FirstIndex.Put());
            if (SUCCEEDED(Status))
                Status = BoxBoolean(false, NotLocked.Put());
            if (SUCCEEDED(Status))
                Status = BoxBoolean(true, Carousel.Put());
            if (SUCCEEDED(Status))
            {
                Status = BoxEnum(IsLegacyApp() ? wuxc::PivotHeaderFocusVisualPlacement_ItemHeaders : wuxc::PivotHeaderFocusVisualPlacement_SelectedItemHeader,
                                 Placement.Put());
            }
            if (SUCCEEDED(Status))
                Status = BoxEnum(wuxc::PivotSlideInAnimationGroup_Default, SlideGroup.Put());
            if (FAILED(Status))
                return Status;

            struct Registration
            {
                PCWSTR Name;
                PCWSTR Type;
                PCWSTR Owner;
                bool Attached;
                IInspectable *Default;
                bool Watched;
                rt::ComPtr<wux::IDependencyProperty> *Property;
            };
            const Registration Properties[] = {
                { L"Title", L"Windows.Foundation.Object", PivotClassName, false, nullptr, true, &TitleProperty },
                { L"TitleTemplate", L"Windows.UI.Xaml.DataTemplate", PivotClassName, false, nullptr, false, &TitleTemplateProperty },
                { L"LeftHeader", L"Windows.Foundation.Object", PivotClassName, false, nullptr, false, &LeftHeaderProperty },
                { L"LeftHeaderTemplate", L"Windows.UI.Xaml.DataTemplate", PivotClassName, false, nullptr, false, &LeftHeaderTemplateProperty },
                { L"RightHeader", L"Windows.Foundation.Object", PivotClassName, false, nullptr, false, &RightHeaderProperty },
                { L"RightHeaderTemplate", L"Windows.UI.Xaml.DataTemplate", PivotClassName, false, nullptr, false, &RightHeaderTemplateProperty },
                { L"HeaderTemplate", L"Windows.UI.Xaml.DataTemplate", PivotClassName, false, nullptr, true, &HeaderTemplateProperty },
                { L"SelectedIndex", L"Windows.Foundation.Int32", PivotClassName, false, FirstIndex.Get(), true, &SelectedIndexProperty },
                { L"SelectedItem", L"Windows.Foundation.Object", PivotClassName, false, nullptr, true, &SelectedItemProperty },
                { L"IsLocked", L"Windows.Foundation.Boolean", PivotClassName, false, NotLocked.Get(), true, &IsLockedProperty },
                { L"HeaderFocusVisualPlacement", L"Windows.UI.Xaml.Controls.PivotHeaderFocusVisualPlacement", PivotClassName, false, Placement.Get(), true, &HeaderFocusVisualPlacementProperty },
                { L"IsHeaderItemsCarouselEnabled", L"Windows.Foundation.Boolean", PivotClassName, false, Carousel.Get(), true, &IsHeaderItemsCarouselEnabledProperty },
                { L"SlideInAnimationGroup", L"Windows.UI.Xaml.Controls.PivotSlideInAnimationGroup", PivotClassName, true, SlideGroup.Get(), false, &SlideInAnimationGroupProperty },
                { L"Header", L"Windows.Foundation.Object", PivotItemClassName, false, nullptr, false, &HeaderProperty },
            };

            rt::ComPtr<wux::IDependencyProperty> Registered[ARRAYSIZE(Properties)];
            for (size_t Index = 0; Index < ARRAYSIZE(Properties); Index++)
            {
                Status = RegisterProperty(Properties[Index].Name,
                                          Properties[Index].Type,
                                          Properties[Index].Owner,
                                          Properties[Index].Attached,
                                          Properties[Index].Default,
                                          Properties[Index].Watched ? Changed.Get() : nullptr,
                                          Registered[Index]);
                if (FAILED(Status))
                    return Status;
            }

            /* Header goes last, it marks the set as complete */
            for (size_t Index = 0; Index < ARRAYSIZE(Properties); Index++)
                *Properties[Index].Property = Registered[Index];
            return S_OK;
        }

        class PivotItemEventArgs final
            : public rt::Object<PivotItemEventArgs, wuxc::IPivotItemEventArgs>
        {
        public:
            static const wchar_t *ClassName() { return ItemEventArgsClassName; }

            STDMETHODIMP
            get_Item(
                _COM_Outptr_result_maybenull_ wuxc::IPivotItem **Value) override
            {
                if (!Value)
                    return E_POINTER;
                *Value = nullptr;
                std::scoped_lock Lock(m_Lock);
                return m_Item.CopyTo(Value);
            }

            STDMETHODIMP
            put_Item(
                _In_opt_ wuxc::IPivotItem *Value) override
            {
                std::scoped_lock Lock(m_Lock);
                m_Item = Value;
                return S_OK;
            }

        private:
            std::mutex m_Lock;
            rt::ComPtr<wuxc::IPivotItem> m_Item;
        };

        /* Content control of one page; its template root stays collapsed while another page shows */
        class PivotItem final
            : public Composable<PivotItem, wuxc::IPivotItem, FrameworkElementOverrides<PivotItem>, wux::IUIElementOverrides>
        {
        public:
            static const wchar_t *ClassName() { return PivotItemClassName; }

            HRESULT
            Initialize()
            {
                HRESULT Status = EnsurePivotProperties();
                if (SUCCEEDED(Status))
                    Status = ComposeBase<wuxc::IContentControlFactory, wuxc::IContentControl>(L"Windows.UI.Xaml.Controls.ContentControl");
                if (FAILED(Status))
                    return Status;

                auto Protected = Base<wuxc::IControlProtected>();
                return Protected ? SetDefaultStyleKey(Protected.Get(), PivotItemClassName) : E_NOINTERFACE;
            }

            STDMETHODIMP
            get_Header(
                _Outptr_result_maybenull_ IInspectable **Value) override
            {
                return ReadObject(Outer(), HeaderProperty, Value);
            }

            STDMETHODIMP
            put_Header(
                _In_opt_ IInspectable *Value) override
            {
                return SetPropertyValue(Outer(), HeaderProperty.Get(), Value);
            }

            STDMETHODIMP
            OnApplyTemplate() override
            {
                HRESULT Status = BaseElement() ? BaseElement()->OnApplyTemplate() : S_OK;
                if (FAILED(Status))
                    return Status;

                if (m_VisibilityPending)
                {
                    Status = SetContentVisibility(m_PendingVisibility);
                    if (FAILED(Status))
                        return Status;
                    m_VisibilityPending = false;
                }
                return S_OK;
            }

            STDMETHODIMP OnCreateAutomationPeer(_COM_Outptr_result_maybenull_ wuxap::IAutomationPeer **Result) override;

            STDMETHODIMP
            OnDisconnectVisualChildren() override
            {
                auto Default = Base<wux::IUIElementOverrides>();
                return Default ? Default->OnDisconnectVisualChildren() : S_OK;
            }

            STDMETHODIMP
            FindSubElementsForTouchTargeting(
                _In_ wf::Point Point,
                _In_ wf::Rect BoundingRect,
                _COM_Outptr_result_maybenull_ wfc::IIterable<wfc::IIterable<wf::Point> *> **Result) override
            {
                auto Default = Base<wux::IUIElementOverrides>();
                return Default ? Default->FindSubElementsForTouchTargeting(Point, BoundingRect, Result) : E_NOTIMPL;
            }

            /* Applied to the template root, or kept until the template is there */
            HRESULT
            SetContentVisibility(
                _In_ wux::Visibility Visibility)
            {
                rt::ComPtr<wux::IUIElement> Root;
                const HRESULT Status = GetFirstVisualChild(Outer(), Root);
                if (FAILED(Status))
                    return Status;

                if (Root)
                    return Root->put_Visibility(Visibility);

                m_VisibilityPending = true;
                m_PendingVisibility = Visibility;
                return S_OK;
            }

        private:
            bool m_VisibilityPending = false;
            wux::Visibility m_PendingVisibility = wux::Visibility_Visible;
        };

        PivotItem *
        PivotItemFrom(
            _In_opt_ IInspectable *Object)
        {
            if (!Object)
                return nullptr;
            rt::ComPtr<wuxc::IPivotItem> Item;
            if (FAILED(Object->QueryInterface(__uuidof(wuxc::IPivotItem), Item.PutVoid())))
                return nullptr;
            return static_cast<PivotItem *>(Item.Get());
        }

        /* Canvas that lays the headers out in a row, starting from the current one and wrapping */
        class PivotHeaderPanel final
            : public Composable<PivotHeaderPanel, wuxcp::IPivotHeaderPanel, FrameworkElementOverrides<PivotHeaderPanel>>
        {
        public:
            static const wchar_t *ClassName() { return HeaderPanelClassName; }

            HRESULT
            Initialize()
            {
                return ComposeBase<wuxc::ICanvasFactory, wuxc::ICanvas>(L"Windows.UI.Xaml.Controls.Canvas");
            }

            STDMETHODIMP
            MeasureOverride(
                _In_ wf::Size AvailableSize,
                _Out_ wf::Size *Result) override
            {
                if (!Result)
                    return E_POINTER;
                *Result = {};

                std::vector<rt::ComPtr<wux::IUIElement>> Children;
                HRESULT Status = GetChildren(Children);
                if (FAILED(Status))
                    return Status;

                DOUBLE TotalWidth = 0.0;
                DOUBLE TallestHeight = 0.0;
                for (const auto &Child : Children)
                {
                    Status = Child->Measure(AvailableSize);
                    if (FAILED(Status))
                        return Status;

                    wf::Size Desired = {};
                    Status = Child->get_DesiredSize(&Desired);
                    if (FAILED(Status))
                        return Status;
                    TotalWidth += Desired.Width;
                    TallestHeight = (std::max<DOUBLE>)(TallestHeight, Desired.Height);
                }

                m_ContentWidth = TotalWidth;
                m_AvailableWidth = AvailableSize.Width;
                Result->Width = static_cast<FLOAT>((std::min<DOUBLE>)(AvailableSize.Width, TotalWidth));
                Result->Height = static_cast<FLOAT>((std::min<DOUBLE>)(AvailableSize.Height, TallestHeight));
                return S_OK;
            }

            STDMETHODIMP
            ArrangeOverride(
                _In_ wf::Size FinalSize,
                _Out_ wf::Size *Result) override
            {
                if (!Result)
                    return E_POINTER;
                *Result = FinalSize;

                std::vector<rt::ComPtr<wux::IUIElement>> Children;
                HRESULT Status = GetChildren(Children);
                if (FAILED(Status) || Children.empty())
                    return Status;

                const size_t Count = Children.size();
                const size_t First = static_cast<size_t>((std::max)(m_CurrentIndex, 0)) % Count;
                DOUBLE Left = m_CurrentOffset;
                for (size_t Step = 0; Step < Count; Step++)
                {
                    const auto &Child = Children[(First + Step) % Count];
                    wf::Size Desired = {};
                    Status = Child->get_DesiredSize(&Desired);
                    if (FAILED(Status))
                        return Status;

                    const wf::Rect Slot = { static_cast<FLOAT>(Left), 0.0f, Desired.Width, (std::max)(Desired.Height, FinalSize.Height) };
                    Status = Child->Arrange(Slot);
                    if (FAILED(Status))
                        return Status;
                    Left += Desired.Width;
                }
                return S_OK;
            }

            /* Whether the headers need more room than the panel was offered */
            bool
            IsContentClipped() const noexcept
            {
                return m_ContentWidth > m_AvailableWidth + LayoutTolerance;
            }

            void
            SetCurrentIndex(
                _In_ INT32 Index)
            {
                if (m_CurrentIndex == Index)
                    return;
                m_CurrentIndex = Index;
                if (auto Element = Self<wux::IUIElement>())
                    Element->InvalidateArrange();
            }

            void
            SetCurrentOffset(
                _In_ DOUBLE Offset)
            {
                if (m_CurrentOffset == Offset)
                    return;
                m_CurrentOffset = Offset;
                if (auto Element = Self<wux::IUIElement>())
                    Element->InvalidateArrange();
            }

            HRESULT
            GetChildList(
                _Out_ rt::ComPtr<wfc::IVector<wux::UIElement *>> &Children)
            {
                Children.Reset();
                auto Panel = Base<wuxc::IPanel>();
                if (!Panel)
                    return E_NOINTERFACE;
                const HRESULT Status = Panel->get_Children(Children.Put());
                return SUCCEEDED(Status) && !Children ? E_UNEXPECTED : Status;
            }

        private:
            HRESULT
            GetChildren(
                _Out_ std::vector<rt::ComPtr<wux::IUIElement>> &Children)
            {
                Children.clear();
                rt::ComPtr<wfc::IVector<wux::UIElement *>> List;
                HRESULT Status = GetChildList(List);
                if (FAILED(Status))
                    return Status;

                UINT32 Count = 0;
                Status = List->get_Size(&Count);
                for (UINT32 Index = 0; SUCCEEDED(Status) && Index < Count; Index++)
                {
                    rt::ComPtr<wux::IUIElement> Child;
                    Status = List->GetAt(Index, Child.Put());
                    if (SUCCEEDED(Status) && Child)
                        Children.push_back(Child);
                }
                return Status;
            }

            INT32 m_CurrentIndex = 0;
            DOUBLE m_CurrentOffset = 0.0;
            DOUBLE m_ContentWidth = 0.0;
            DOUBLE m_AvailableWidth = 0.0;
        };

        PivotHeaderPanel *
        HeaderPanelFrom(
            _In_ const rt::ComPtr<wuxcp::IPivotHeaderPanel> &Panel)
        {
            return Panel ? static_cast<PivotHeaderPanel *>(Panel.Get()) : nullptr;
        }

        /*
         * Panel inside the scroll viewer. It is as wide as all its sections; the layout element, or the
         * header and the item presenter, take one section at its left edge.
         */
        class PivotPanel final
            : public Composable<PivotPanel, wuxcp::IPivotPanel, wuxcp::IScrollSnapPointsInfo, FrameworkElementOverrides<PivotPanel>>
        {
            enum class Role
            {
                Other,
                LayoutElement,
                Header,
                Presenter
            };

        public:
            static const wchar_t *ClassName() { return PanelClassName; }

            HRESULT
            Initialize()
            {
                return ComposeBase<wuxc::IPanelFactory, wuxc::IPanel>(L"Windows.UI.Xaml.Controls.Panel");
            }

            STDMETHODIMP
            get_AreHorizontalSnapPointsRegular(
                _Out_ boolean *Value) override
            {
                if (!Value)
                    return E_POINTER;
                *Value = TRUE;
                return S_OK;
            }

            STDMETHODIMP
            get_AreVerticalSnapPointsRegular(
                _Out_ boolean *Value) override
            {
                if (!Value)
                    return E_POINTER;
                *Value = FALSE;
                return S_OK;
            }

            STDMETHODIMP
            add_HorizontalSnapPointsChanged(
                _In_ wf::IEventHandler<IInspectable *> *Handler,
                _Out_ EventRegistrationToken *Token) override
            {
                return m_HorizontalChanged.Add(Handler, Token);
            }

            STDMETHODIMP
            remove_HorizontalSnapPointsChanged(
                _In_ EventRegistrationToken Token) override
            {
                return m_HorizontalChanged.Remove(Token);
            }

            STDMETHODIMP
            add_VerticalSnapPointsChanged(
                _In_ wf::IEventHandler<IInspectable *> *Handler,
                _Out_ EventRegistrationToken *Token) override
            {
                return m_VerticalChanged.Add(Handler, Token);
            }

            STDMETHODIMP
            remove_VerticalSnapPointsChanged(
                _In_ EventRegistrationToken Token) override
            {
                return m_VerticalChanged.Remove(Token);
            }

            STDMETHODIMP
            GetIrregularSnapPoints(
                _In_ wuxc::Orientation Orientation,
                _In_ wuxcp::SnapPointsAlignment Alignment,
                _COM_Outptr_ wfc::IVectorView<float> **Result) override
            {
                UNREFERENCED_PARAMETER(Orientation);
                UNREFERENCED_PARAMETER(Alignment);
                if (Result)
                    *Result = nullptr;
                return E_NOTIMPL;
            }

            STDMETHODIMP
            GetRegularSnapPoints(
                _In_ wuxc::Orientation Orientation,
                _In_ wuxcp::SnapPointsAlignment Alignment,
                _Out_ FLOAT *Offset,
                _Out_ FLOAT *Spacing) override
            {
                UNREFERENCED_PARAMETER(Alignment);
                if (!Offset || !Spacing)
                    return E_POINTER;

                *Offset = 0.0f;
                *Spacing = 0.0f;
                if (Orientation == HorizontalOrientation)
                {
                    *Offset = static_cast<FLOAT>(m_SectionWidth * 0.5);
                    *Spacing = static_cast<FLOAT>(m_SectionWidth);
                }
                return S_OK;
            }

            STDMETHODIMP
            MeasureOverride(
                _In_ wf::Size AvailableSize,
                _Out_ wf::Size *Result) override
            {
                if (!Result)
                    return E_POINTER;
                *Result = {};

                const DOUBLE Section = m_SectionWidth > 0.0 ? m_SectionWidth : AvailableSize.Width;
                bool FoundAnchor = false;
                DOUBLE LayoutWidth = 0.0;
                DOUBLE LayoutHeight = 0.0;
                bool HasLayoutElement = false;
                DOUBLE PresenterWidth = 0.0;
                DOUBLE PresenterHeight = 0.0;
                m_HeaderHeight = 0.0;

                std::vector<std::pair<rt::ComPtr<wux::IUIElement>, Role>> Children;
                HRESULT Status = GetChildren(Children);
                if (FAILED(Status))
                    return Status;

                /* The header is measured first, the presenter gets what is left below it */
                for (const auto &[Child, Kind] : Children)
                {
                    if (Kind != Role::Header)
                        continue;
                    Status = Child->Measure(AvailableSize);
                    wf::Size Desired = {};
                    if (SUCCEEDED(Status))
                        Status = Child->get_DesiredSize(&Desired);
                    if (FAILED(Status))
                        return Status;
                    m_HeaderHeight = Desired.Height;
                    FoundAnchor = true;
                }

                for (const auto &[Child, Kind] : Children)
                {
                    wf::Size Offered = AvailableSize;
                    if (Kind == Role::Header)
                        continue;
                    if (Kind == Role::LayoutElement)
                        Offered.Width = static_cast<FLOAT>(Section);
                    else if (Kind == Role::Presenter)
                        Offered = { static_cast<FLOAT>(Section), static_cast<FLOAT>((std::max<DOUBLE>)(0.0, AvailableSize.Height - m_HeaderHeight)) };

                    Status = Child->Measure(Offered);
                    wf::Size Desired = {};
                    if (SUCCEEDED(Status))
                        Status = Child->get_DesiredSize(&Desired);
                    if (FAILED(Status))
                        return Status;

                    if (Kind == Role::LayoutElement)
                    {
                        HasLayoutElement = true;
                        FoundAnchor = true;
                        LayoutWidth = Desired.Width;
                        LayoutHeight = Desired.Height;
                    }
                    else if (Kind == Role::Presenter)
                    {
                        PresenterWidth = Desired.Width;
                        PresenterHeight = Desired.Height;
                    }
                }

                if (!FoundAnchor)
                    return E_UNEXPECTED;

                if (std::isinf(Section))
                    Result->Width = static_cast<FLOAT>(HasLayoutElement ? LayoutWidth : PresenterWidth);
                else
                    Result->Width = static_cast<FLOAT>(Section * m_Sections);
                Result->Height = static_cast<FLOAT>(HasLayoutElement ? LayoutHeight : PresenterHeight + m_HeaderHeight);
                return S_OK;
            }

            STDMETHODIMP
            ArrangeOverride(
                _In_ wf::Size FinalSize,
                _Out_ wf::Size *Result) override
            {
                if (!Result)
                    return E_POINTER;
                *Result = FinalSize;

                const FLOAT Section = static_cast<FLOAT>(m_SectionWidth > 0.0 ? m_SectionWidth : FinalSize.Width);
                const FLOAT HeaderHeight = static_cast<FLOAT>(m_HeaderHeight);

                std::vector<std::pair<rt::ComPtr<wux::IUIElement>, Role>> Children;
                HRESULT Status = GetChildren(Children);
                if (FAILED(Status))
                    return Status;

                for (const auto &[Child, Kind] : Children)
                {
                    wf::Rect Slot = { 0.0f, 0.0f, FinalSize.Width, FinalSize.Height };
                    if (Kind == Role::LayoutElement)
                        Slot.Width = Section;
                    else if (Kind == Role::Presenter)
                        Slot = { 0.0f, HeaderHeight, Section, (std::max)(0.0f, FinalSize.Height - HeaderHeight) };
                    else if (Kind == Role::Header)
                        Slot.Height = HeaderHeight;

                    Status = Child->Arrange(Slot);
                    if (FAILED(Status))
                        return Status;
                }
                return S_OK;
            }

            /* Width of one section and how many there are; the scroll viewer hears about new snap points */
            void
            SetSections(
                _In_ DOUBLE Width,
                _In_ DOUBLE Count)
            {
                if (m_SectionWidth == Width && m_Sections == Count)
                    return;

                const bool WidthChanged = m_SectionWidth != Width;
                m_SectionWidth = Width;
                m_Sections = Count;
                if (auto Element = Self<wux::IUIElement>())
                    Element->InvalidateMeasure();
                if (WidthChanged)
                    m_HorizontalChanged.Invoke(Outer(), Outer());
            }

        private:
            HRESULT
            GetChildren(
                _Out_ std::vector<std::pair<rt::ComPtr<wux::IUIElement>, Role>> &Children)
            {
                Children.clear();
                auto Panel = Base<wuxc::IPanel>();
                if (!Panel)
                    return E_NOINTERFACE;

                rt::ComPtr<wfc::IVector<wux::UIElement *>> List;
                HRESULT Status = Panel->get_Children(List.Put());
                if (FAILED(Status) || !List)
                    return Status;

                UINT32 Count = 0;
                Status = List->get_Size(&Count);
                for (UINT32 Index = 0; SUCCEEDED(Status) && Index < Count; Index++)
                {
                    rt::ComPtr<wux::IUIElement> Child;
                    Status = List->GetAt(Index, Child.Put());
                    if (FAILED(Status) || !Child)
                        continue;

                    Role Kind = Role::Other;
                    if (auto Element = Child.TryAs<wux::IFrameworkElement>())
                    {
                        rt::String Name;
                        if (SUCCEEDED(Element->get_Name(Name.Put())))
                        {
                            const PCWSTR Text = WindowsGetStringRawBuffer(Name.Get(), nullptr);
                            if (wcscmp(Text, L"PivotLayoutElement") == 0)
                                Kind = Role::LayoutElement;
                            else if (wcscmp(Text, L"Header") == 0)
                                Kind = Role::Header;
                            else if (wcscmp(Text, L"PivotItemPresenter") == 0)
                                Kind = Role::Presenter;
                        }
                    }
                    Children.emplace_back(Child, Kind);
                }
                return Status;
            }

            DOUBLE m_SectionWidth = 0.0;
            DOUBLE m_Sections = 1.0;
            DOUBLE m_HeaderHeight = 0.0;
            rt::EventSource<wf::IEventHandler<IInspectable *>> m_HorizontalChanged{ rt::EventWrap::Direct };
            rt::EventSource<wf::IEventHandler<IInspectable *>> m_VerticalChanged{ rt::EventWrap::Direct };
        };

        class Pivot;

        /* One header of the strip; tapping it selects its page */
        class PivotHeaderItem final
            : public Composable<PivotHeaderItem, wuxcp::IPivotHeaderItem, FrameworkElementOverrides<PivotHeaderItem>, ControlOverrides<PivotHeaderItem>>
        {
        public:
            static const wchar_t *ClassName() { return HeaderItemClassName; }

            HRESULT
            Initialize()
            {
                const HRESULT Status = ComposeBase<wuxc::IContentControlFactory, wuxc::IContentControl>(L"Windows.UI.Xaml.Controls.ContentControl");
                if (FAILED(Status))
                    return Status;

                auto Protected = Base<wuxc::IControlProtected>();
                return Protected ? SetDefaultStyleKey(Protected.Get(), HeaderItemClassName) : E_NOINTERFACE;
            }

            void SetOwner(_In_opt_ Pivot *Owner) noexcept { m_Owner = Owner; }

            void
            SetStates(
                _In_ bool Selected,
                _In_ bool Focused)
            {
                m_Selected = Selected;
                m_Focused = Focused;
                m_PointerOver = false;
            }

            HRESULT UpdateVisualState(_In_ bool UseTransitions);

            STDMETHODIMP
            OnApplyTemplate() override
            {
                const HRESULT Status = BaseElement() ? BaseElement()->OnApplyTemplate() : S_OK;
                return FAILED(Status) ? Status : UpdateVisualState(false);
            }

            STDMETHODIMP
            OnPointerPressed(
                _In_ wuxi::IPointerRoutedEventArgs *E) override
            {
                const HRESULT Status = BaseControl() ? BaseControl()->OnPointerPressed(E) : S_OK;
                m_Pressed = true;
                UpdateVisualState(true);
                return Status;
            }

            STDMETHODIMP
            OnPointerReleased(
                _In_ wuxi::IPointerRoutedEventArgs *E) override
            {
                const HRESULT Status = BaseControl() ? BaseControl()->OnPointerReleased(E) : S_OK;
                m_Pressed = false;
                UpdateVisualState(true);
                return Status;
            }

            STDMETHODIMP
            OnPointerEntered(
                _In_ wuxi::IPointerRoutedEventArgs *E) override
            {
                const HRESULT Status = BaseControl() ? BaseControl()->OnPointerEntered(E) : S_OK;
                m_PointerOver = true;
                UpdateVisualState(true);
                return Status;
            }

            STDMETHODIMP
            OnPointerExited(
                _In_ wuxi::IPointerRoutedEventArgs *E) override
            {
                const HRESULT Status = BaseControl() ? BaseControl()->OnPointerExited(E) : S_OK;
                m_PointerOver = false;
                m_Pressed = false;
                UpdateVisualState(true);
                return Status;
            }

            STDMETHODIMP
            OnPointerCaptureLost(
                _In_ wuxi::IPointerRoutedEventArgs *E) override
            {
                const HRESULT Status = BaseControl() ? BaseControl()->OnPointerCaptureLost(E) : S_OK;
                m_PointerOver = false;
                m_Pressed = false;
                UpdateVisualState(true);
                return Status;
            }

            STDMETHODIMP OnTapped(_In_ wuxi::ITappedRoutedEventArgs *E) override;

        private:
            Pivot *m_Owner = nullptr;
            bool m_Selected = false;
            bool m_Pressed = false;
            bool m_PointerOver = false;
            bool m_Focused = false;
        };

        PivotHeaderItem *
        HeaderItemFrom(
            _In_ const rt::ComPtr<wuxcp::IPivotHeaderItem> &Item)
        {
            return static_cast<PivotHeaderItem *>(Item.Get());
        }

        HRESULT
        GetPointerDeviceType(
            _In_ wuxi::IPointerRoutedEventArgs *Args,
            _Out_ wdi::PointerDeviceType *Type)
        {
            *Type = wdi::PointerDeviceType_Touch;

            rt::ComPtr<wu::Input::IPointerPoint> Point;
            HRESULT Status = Args->GetCurrentPoint(nullptr, Point.Put());
            if (FAILED(Status))
                return Status;
            if (!Point)
                return E_POINTER;

            rt::ComPtr<wdi::IPointerDevice> Device;
            Status = Point->get_PointerDevice(Device.Put());
            if (FAILED(Status))
                return Status;
            if (!Device)
                return E_POINTER;
            return Device->get_PointerDeviceType(Type);
        }

        /* Name of the offset property a translate or composite transform animates */
        PCWSTR
        TranslatePath(
            _In_ wux::IDependencyObject *Transform)
        {
            rt::ComPtr<wux::IDependencyObject> Holder(Transform);
            return Holder.TryAs<wuxm::ICompositeTransform>() ? L"TranslateX" : L"X";
        }

        HRESULT
        SetTranslateX(
            _In_opt_ wux::IDependencyObject *Transform,
            _In_ DOUBLE Offset)
        {
            if (!Transform)
                return S_OK;

            rt::ComPtr<wux::IDependencyObject> Holder(Transform);
            if (auto Composite = Holder.TryAs<wuxm::ICompositeTransform>())
                return Composite->put_TranslateX(Offset);
            if (auto Translate = Holder.TryAs<wuxm::ITranslateTransform>())
                return Translate->put_X(Offset);
            return S_OK;
        }

        INT32
        WrapIndex(
            _In_ INT32 Index,
            _In_ INT32 Count)
        {
            return ((Index % Count) + Count) % Count;
        }

        constexpr GUID BindingBaseIid = { 0x1589a2ab, 0x3d15, 0x49bc, { 0xa4, 0x47, 0x8a, 0x54, 0x48, 0xe5, 0x88, 0x70 } };

        class Pivot final
            : public Composable<Pivot,
                                wuxc::IPivot,
                                wuxc::IPivot2,
                                wuxc::IPivot3,
                                wuxc::IItemsControlOverrides,
                                FrameworkElementOverrides<Pivot>,
                                ControlOverrides<Pivot>,
                                wux::IUIElementOverrides>
        {
            /* What moved the selection; it decides how the content follows */
            enum class Change
            {
                Property,
                Items,
                Pan,
                Navigate
            };

        public:
            static const wchar_t *ClassName() { return PivotClassName; }

            ~Pivot();

            HRESULT Initialize();

            STDMETHODIMP
            get_Title(
                _Outptr_result_maybenull_ IInspectable **Value) override
            {
                return ReadObject(Outer(), TitleProperty, Value);
            }

            STDMETHODIMP
            put_Title(
                _In_opt_ IInspectable *Value) override
            {
                return SetPropertyValue(Outer(), TitleProperty.Get(), Value);
            }

            STDMETHODIMP
            get_TitleTemplate(
                _Outptr_result_maybenull_ wux::IDataTemplate **Value) override
            {
                return ReadTyped(Outer(), TitleTemplateProperty, Value);
            }

            STDMETHODIMP
            put_TitleTemplate(
                _In_opt_ wux::IDataTemplate *Value) override
            {
                return SetPropertyValue(Outer(), TitleTemplateProperty.Get(), Value);
            }

            STDMETHODIMP
            get_HeaderTemplate(
                _Outptr_result_maybenull_ wux::IDataTemplate **Value) override
            {
                return ReadTyped(Outer(), HeaderTemplateProperty, Value);
            }

            STDMETHODIMP
            put_HeaderTemplate(
                _In_opt_ wux::IDataTemplate *Value) override
            {
                return SetPropertyValue(Outer(), HeaderTemplateProperty.Get(), Value);
            }

            STDMETHODIMP
            get_SelectedIndex(
                _Out_ INT32 *Value) override
            {
                return ReadInt32(Outer(), SelectedIndexProperty, Value);
            }

            STDMETHODIMP
            put_SelectedIndex(
                _In_ INT32 Value) override
            {
                return WriteInt32(Outer(), SelectedIndexProperty, Value);
            }

            STDMETHODIMP
            get_SelectedItem(
                _Outptr_result_maybenull_ IInspectable **Value) override
            {
                return ReadObject(Outer(), SelectedItemProperty, Value);
            }

            STDMETHODIMP
            put_SelectedItem(
                _In_opt_ IInspectable *Value) override
            {
                return SetPropertyValue(Outer(), SelectedItemProperty.Get(), Value);
            }

            STDMETHODIMP
            get_IsLocked(
                _Out_ boolean *Value) override
            {
                return ReadBoolean(Outer(), IsLockedProperty, Value);
            }

            STDMETHODIMP
            put_IsLocked(
                _In_ boolean Value) override
            {
                return WriteBoolean(Outer(), IsLockedProperty, Value);
            }

            STDMETHODIMP
            add_SelectionChanged(
                _In_ wuxc::ISelectionChangedEventHandler *Handler,
                _Out_ EventRegistrationToken *Token) override
            {
                return m_SelectionChanged.Add(Handler, Token);
            }

            STDMETHODIMP
            remove_SelectionChanged(
                _In_ EventRegistrationToken Token) override
            {
                return m_SelectionChanged.Remove(Token);
            }

            STDMETHODIMP
            add_PivotItemLoading(
                _In_ wuxc::PivotItemEventHandler *Handler,
                _Out_ EventRegistrationToken *Token) override
            {
                return m_ItemLoading.Add(Handler, Token);
            }

            STDMETHODIMP
            remove_PivotItemLoading(
                _In_ EventRegistrationToken Token) override
            {
                return m_ItemLoading.Remove(Token);
            }

            STDMETHODIMP
            add_PivotItemLoaded(
                _In_ wuxc::PivotItemEventHandler *Handler,
                _Out_ EventRegistrationToken *Token) override
            {
                return m_ItemLoaded.Add(Handler, Token);
            }

            STDMETHODIMP
            remove_PivotItemLoaded(
                _In_ EventRegistrationToken Token) override
            {
                return m_ItemLoaded.Remove(Token);
            }

            STDMETHODIMP
            add_PivotItemUnloading(
                _In_ wuxc::PivotItemEventHandler *Handler,
                _Out_ EventRegistrationToken *Token) override
            {
                return m_ItemUnloading.Add(Handler, Token);
            }

            STDMETHODIMP
            remove_PivotItemUnloading(
                _In_ EventRegistrationToken Token) override
            {
                return m_ItemUnloading.Remove(Token);
            }

            STDMETHODIMP
            add_PivotItemUnloaded(
                _In_ wuxc::PivotItemEventHandler *Handler,
                _Out_ EventRegistrationToken *Token) override
            {
                return m_ItemUnloaded.Add(Handler, Token);
            }

            STDMETHODIMP
            remove_PivotItemUnloaded(
                _In_ EventRegistrationToken Token) override
            {
                return m_ItemUnloaded.Remove(Token);
            }

            STDMETHODIMP
            get_LeftHeader(
                _Outptr_result_maybenull_ IInspectable **Value) override
            {
                return ReadObject(Outer(), LeftHeaderProperty, Value);
            }

            STDMETHODIMP
            put_LeftHeader(
                _In_opt_ IInspectable *Value) override
            {
                return SetPropertyValue(Outer(), LeftHeaderProperty.Get(), Value);
            }

            STDMETHODIMP
            get_LeftHeaderTemplate(
                _Outptr_result_maybenull_ wux::IDataTemplate **Value) override
            {
                return ReadTyped(Outer(), LeftHeaderTemplateProperty, Value);
            }

            STDMETHODIMP
            put_LeftHeaderTemplate(
                _In_opt_ wux::IDataTemplate *Value) override
            {
                return SetPropertyValue(Outer(), LeftHeaderTemplateProperty.Get(), Value);
            }

            STDMETHODIMP
            get_RightHeader(
                _Outptr_result_maybenull_ IInspectable **Value) override
            {
                return ReadObject(Outer(), RightHeaderProperty, Value);
            }

            STDMETHODIMP
            put_RightHeader(
                _In_opt_ IInspectable *Value) override
            {
                return SetPropertyValue(Outer(), RightHeaderProperty.Get(), Value);
            }

            STDMETHODIMP
            get_RightHeaderTemplate(
                _Outptr_result_maybenull_ wux::IDataTemplate **Value) override
            {
                return ReadTyped(Outer(), RightHeaderTemplateProperty, Value);
            }

            STDMETHODIMP
            put_RightHeaderTemplate(
                _In_opt_ wux::IDataTemplate *Value) override
            {
                return SetPropertyValue(Outer(), RightHeaderTemplateProperty.Get(), Value);
            }

            STDMETHODIMP
            get_HeaderFocusVisualPlacement(
                _Out_ wuxc::PivotHeaderFocusVisualPlacement *Value) override
            {
                if (!Value)
                    return E_POINTER;
                *Value = wuxc::PivotHeaderFocusVisualPlacement_ItemHeaders;

                rt::ComPtr<IInspectable> Boxed;
                const HRESULT Status = GetPropertyValue(Outer(), HeaderFocusVisualPlacementProperty.Get(), Boxed.Put());
                return FAILED(Status) ? Status : UnboxEnum(Boxed.Get(), Value);
            }

            STDMETHODIMP
            put_HeaderFocusVisualPlacement(
                _In_ wuxc::PivotHeaderFocusVisualPlacement Value) override
            {
                rt::ComPtr<IInspectable> Boxed;
                const HRESULT Status = BoxEnum(Value, Boxed.Put());
                return FAILED(Status) ? Status : SetPropertyValue(Outer(), HeaderFocusVisualPlacementProperty.Get(), Boxed.Get());
            }

            STDMETHODIMP
            get_IsHeaderItemsCarouselEnabled(
                _Out_ boolean *Value) override
            {
                return ReadBoolean(Outer(), IsHeaderItemsCarouselEnabledProperty, Value);
            }

            STDMETHODIMP
            put_IsHeaderItemsCarouselEnabled(
                _In_ boolean Value) override
            {
                return WriteBoolean(Outer(), IsHeaderItemsCarouselEnabledProperty, Value);
            }

            STDMETHODIMP
            IsItemItsOwnContainerOverride(
                _In_opt_ IInspectable *Item,
                _Out_ boolean *Result) override
            {
                if (!Result)
                    return E_POINTER;
                *Result = PivotItemFrom(Item) != nullptr;
                return S_OK;
            }

            STDMETHODIMP
            GetContainerForItemOverride(
                _COM_Outptr_ wux::IDependencyObject **Result) override
            {
                if (!Result)
                    return E_POINTER;
                *Result = nullptr;

                rt::ComPtr<wuxc::IPivotItem> Item;
                const HRESULT Status = PivotItem::Create(nullptr, nullptr, Item.Put());
                if (FAILED(Status))
                    return Status;
                return Item->QueryInterface(__uuidof(wux::IDependencyObject), reinterpret_cast<void **>(Result));
            }

            STDMETHODIMP
            ClearContainerForItemOverride(
                _In_ wux::IDependencyObject *Element,
                _In_opt_ IInspectable *Item) override
            {
                auto Default = Base<wuxc::IItemsControlOverrides>();
                const HRESULT Status = Default ? Default->ClearContainerForItemOverride(Element, Item) : S_OK;
                if (SameObject(Element, m_VisibleItem.Get()))
                    m_VisibleItem.Reset();
                return Status;
            }

            STDMETHODIMP PrepareContainerForItemOverride(_In_ wux::IDependencyObject *Element, _In_opt_ IInspectable *Item) override;
            STDMETHODIMP OnItemsChanged(_In_ IInspectable *E) override;

            STDMETHODIMP
            OnItemContainerStyleChanged(
                _In_opt_ wux::IStyle *OldStyle,
                _In_opt_ wux::IStyle *NewStyle) override
            {
                auto Default = Base<wuxc::IItemsControlOverrides>();
                return Default ? Default->OnItemContainerStyleChanged(OldStyle, NewStyle) : S_OK;
            }

            STDMETHODIMP
            OnItemContainerStyleSelectorChanged(
                _In_opt_ wuxc::IStyleSelector *OldSelector,
                _In_opt_ wuxc::IStyleSelector *NewSelector) override
            {
                auto Default = Base<wuxc::IItemsControlOverrides>();
                return Default ? Default->OnItemContainerStyleSelectorChanged(OldSelector, NewSelector) : S_OK;
            }

            STDMETHODIMP
            OnItemTemplateChanged(
                _In_opt_ wux::IDataTemplate *OldTemplate,
                _In_opt_ wux::IDataTemplate *NewTemplate) override
            {
                auto Default = Base<wuxc::IItemsControlOverrides>();
                return Default ? Default->OnItemTemplateChanged(OldTemplate, NewTemplate) : S_OK;
            }

            STDMETHODIMP
            OnItemTemplateSelectorChanged(
                _In_opt_ wuxc::IDataTemplateSelector *OldSelector,
                _In_opt_ wuxc::IDataTemplateSelector *NewSelector) override
            {
                auto Default = Base<wuxc::IItemsControlOverrides>();
                return Default ? Default->OnItemTemplateSelectorChanged(OldSelector, NewSelector) : S_OK;
            }

            STDMETHODIMP
            OnGroupStyleSelectorChanged(
                _In_opt_ wuxc::IGroupStyleSelector *OldSelector,
                _In_opt_ wuxc::IGroupStyleSelector *NewSelector) override
            {
                auto Default = Base<wuxc::IItemsControlOverrides>();
                return Default ? Default->OnGroupStyleSelectorChanged(OldSelector, NewSelector) : S_OK;
            }

            STDMETHODIMP OnApplyTemplate() override;
            STDMETHODIMP ArrangeOverride(_In_ wf::Size FinalSize, _Out_ wf::Size *Result) override;
            STDMETHODIMP OnKeyDown(_In_ wuxi::IKeyRoutedEventArgs *E) override;

            STDMETHODIMP OnCreateAutomationPeer(_COM_Outptr_result_maybenull_ wuxap::IAutomationPeer **Result) override;

            STDMETHODIMP
            OnDisconnectVisualChildren() override
            {
                auto Default = Base<wux::IUIElementOverrides>();
                return Default ? Default->OnDisconnectVisualChildren() : S_OK;
            }

            STDMETHODIMP
            FindSubElementsForTouchTargeting(
                _In_ wf::Point Point,
                _In_ wf::Rect BoundingRect,
                _COM_Outptr_result_maybenull_ wfc::IIterable<wfc::IIterable<wf::Point> *> **Result) override
            {
                auto Default = Base<wux::IUIElementOverrides>();
                return Default ? Default->FindSubElementsForTouchTargeting(Point, BoundingRect, Result) : E_NOTIMPL;
            }

            HRESULT OnPropertyChanged(_In_ wux::IDependencyPropertyChangedEventArgs *Args);
            HRESULT OnHeaderItemTapped(_In_ PivotHeaderItem *Header);

            bool
            IsLockedValue()
            {
                boolean Locked = FALSE;
                ReadBoolean(Outer(), IsLockedProperty, &Locked);
                return Locked != FALSE;
            }

        private:
            INT32 ItemCount();
            HRESULT ItemAt(_In_ INT32 Index, _Out_ rt::ComPtr<IInspectable> &Item);
            HRESULT ContainerAt(_In_ INT32 Index, _Out_ rt::ComPtr<wux::IDependencyObject> &Container);
            bool IsCarousel();
            DOUBLE RestOffset();
            HRESULT ApplyRest();
            HRESULT ScrollTo(_In_ DOUBLE Offset);
            HRESULT SyncSections(_In_ DOUBLE FallbackWidth);
            HRESULT SelectIndex(_In_ INT32 Index, _In_ Change Reason, _In_ bool Forward);
            bool Move(_In_ INT32 Delta);
            HRESULT RaiseSelectionChanged(_In_opt_ IInspectable *Removed, _In_opt_ IInspectable *Added);
            HRESULT RaiseItemEvents(_In_ IInspectable *Container, _In_ bool Loaded);
            HRESULT ShowItem(_In_ IInspectable *Container, _In_ bool Show, _Out_ bool *BecameVisible);
            HRESULT UpdateVisibleContent();
            HRESULT StartFly(_In_ bool Out, _In_ bool Forward);
            void StopAnimation();
            HRESULT RebuildHeaders();
            HRESULT SetHeaderContent(_In_ const rt::ComPtr<wuxcp::IPivotHeaderItem> &Header, _In_opt_ IInspectable *Item);
            PivotHeaderPanel *HeaderHost();
            HRESULT PlaceHeaders();
            void UpdateHeaders(_In_ bool UseTransitions);
            void UpdateHeaderMode();
            void PinHeaders(_In_ DOUBLE Delta);
            void SetViewportEnabled();
            void UpdateTitleVisibility();
            void UpdateOrientation();
            void UpdateVisualStates(_In_ bool UseTransitions);
            HRESULT OnViewChanged(_In_ wuxc::IScrollViewerViewChangedEventArgs *Args);
            HRESULT OnHeaderKeyDown(_In_ wuxi::IKeyRoutedEventArgs *Args);
            HRESULT HookParts();
            void UnhookParts();

            rt::EventSource<wuxc::ISelectionChangedEventHandler> m_SelectionChanged{ rt::EventWrap::Direct };
            rt::EventSource<wuxc::PivotItemEventHandler> m_ItemLoading{ rt::EventWrap::Direct };
            rt::EventSource<wuxc::PivotItemEventHandler> m_ItemLoaded{ rt::EventWrap::Direct };
            rt::EventSource<wuxc::PivotItemEventHandler> m_ItemUnloading{ rt::EventWrap::Direct };
            rt::EventSource<wuxc::PivotItemEventHandler> m_ItemUnloaded{ rt::EventWrap::Direct };

            /* Template parts */
            rt::ComPtr<wux::IUIElement> m_Presenter;
            rt::ComPtr<wux::IUIElement> m_TitleControl;
            rt::ComPtr<wuxcp::IPivotHeaderPanel> m_Header;
            rt::ComPtr<wuxcp::IPivotHeaderPanel> m_StaticHeader;
            rt::ComPtr<wuxc::IScrollViewer> m_Viewer;
            rt::ComPtr<wuxc::IScrollViewer2> m_Viewer2;
            rt::ComPtr<wuxcp::IPivotPanel> m_Panel;
            rt::ComPtr<wux::IDependencyObject> m_PresenterTranslate;
            rt::ComPtr<wux::IDependencyObject> m_HeaderTransform;
            rt::ComPtr<wux::IDependencyObject> m_StaticHeaderTransform;
            rt::ComPtr<wux::IDependencyObject> m_LayoutTransform;
            rt::ComPtr<wux::IUIElement> m_HeaderClipper;
            rt::ComPtr<wuxcp::IButtonBase> m_NextButton;
            rt::ComPtr<wuxcp::IButtonBase> m_PreviousButton;

            EventRegistrationToken m_LoadedToken{};
            EventRegistrationToken m_UnloadedToken{};
            EventRegistrationToken m_SizeToken{};
            EventRegistrationToken m_ViewChangedToken{};
            EventRegistrationToken m_HeaderKeyToken{};
            EventRegistrationToken m_HeaderEnteredToken{};
            EventRegistrationToken m_HeaderExitedToken{};
            EventRegistrationToken m_HeaderGotFocusToken{};
            EventRegistrationToken m_HeaderLostFocusToken{};
            EventRegistrationToken m_NextToken{};
            EventRegistrationToken m_PreviousToken{};
            EventRegistrationToken m_StoryboardToken{};

            std::vector<rt::ComPtr<wuxcp::IPivotHeaderItem>> m_Headers;
            rt::ComPtr<wuxma::IStoryboard> m_Storyboard;
            rt::ComPtr<IInspectable> m_CurrentItem;
            rt::ComPtr<IInspectable> m_VisibleItem;

            INT32 m_SelectedIndex = 0;
            DOUBLE m_SectionWidth = 0.0;
            DOUBLE m_Sections = 0.0;
            DOUBLE m_RestOffset = 0.0;
            DOUBLE m_AnimationBase = 0.0;
            DOUBLE m_HeaderBase = 0.0;
            bool m_Syncing = false;
            bool m_Loaded = false;
            bool m_Panning = false;
            bool m_StaticMode = false;
            bool m_Landscape = false;
            bool m_PointerOverHeader = false;
            bool m_HeaderFocused = false;
        };

        Pivot::~Pivot()
        {
            StopAnimation();
            UnhookParts();
            if (auto Element = Base<wux::IFrameworkElement>())
            {
                Element->remove_Loaded(m_LoadedToken);
                Element->remove_Unloaded(m_UnloadedToken);
                Element->remove_SizeChanged(m_SizeToken);
            }
            for (const auto &Header : m_Headers)
                HeaderItemFrom(Header)->SetOwner(nullptr);
        }

        HRESULT
        Pivot::Initialize()
        {
            HRESULT Status = EnsurePivotProperties();
            if (SUCCEEDED(Status))
                Status = ComposeBase<wuxc::IItemsControlFactory, wuxc::IItemsControl>(L"Windows.UI.Xaml.Controls.ItemsControl");
            if (FAILED(Status))
                return Status;

            auto Protected = Base<wuxc::IControlProtected>();
            auto Element = Base<wux::IFrameworkElement>();
            if (!Protected || !Element)
                return E_NOINTERFACE;
            Status = SetDefaultStyleKey(Protected.Get(), PivotClassName);
            if (FAILED(Status))
                return Status;

            auto Loaded = MakeCallback<wux::IRoutedEventHandler>([this](IInspectable *, wux::IRoutedEventArgs *) -> HRESULT {
                m_Loaded = true;
                UpdateOrientation();
                UpdateVisibleContent();
                UpdateVisualStates(false);
                return S_OK;
            });
            auto Unloaded = MakeCallback<wux::IRoutedEventHandler>([this](IInspectable *, wux::IRoutedEventArgs *) -> HRESULT {
                const bool Animating = m_Storyboard != nullptr;
                m_Loaded = false;
                StopAnimation();
                if (Animating)
                {
                    ApplyRest();
                    UpdateVisibleContent();
                }
                return S_OK;
            });
            auto Resized = MakeCallback<wux::ISizeChangedEventHandler>([this](IInspectable *, wux::ISizeChangedEventArgs *) -> HRESULT {
                UpdateOrientation();
                UpdateVisualStates(true);
                return S_OK;
            });
            if (!Loaded || !Unloaded || !Resized)
                return E_OUTOFMEMORY;

            Status = Element->add_Loaded(Loaded.Get(), &m_LoadedToken);
            if (SUCCEEDED(Status))
                Status = Element->add_Unloaded(Unloaded.Get(), &m_UnloadedToken);
            if (SUCCEEDED(Status))
                Status = Element->add_SizeChanged(Resized.Get(), &m_SizeToken);
            return Status;
        }

        INT32
        Pivot::ItemCount()
        {
            auto Control = Base<wuxc::IItemsControl>();
            if (!Control)
                return 0;

            rt::ComPtr<wfc::IVector<IInspectable *>> Items;
            UINT32 Count = 0;
            if (FAILED(ItemsVector(Control.Get(), Items)) || FAILED(Items->get_Size(&Count)))
                return 0;
            return static_cast<INT32>(Count);
        }

        HRESULT
        Pivot::ItemAt(
            _In_ INT32 Index,
            _Out_ rt::ComPtr<IInspectable> &Item)
        {
            Item.Reset();
            auto Control = Base<wuxc::IItemsControl>();
            if (!Control)
                return E_NOINTERFACE;

            rt::ComPtr<wfc::IVector<IInspectable *>> Items;
            HRESULT Status = ItemsVector(Control.Get(), Items);
            if (FAILED(Status))
                return Status;

            UINT32 Count = 0;
            Status = Items->get_Size(&Count);
            if (FAILED(Status) || Index < 0 || static_cast<UINT32>(Index) >= Count)
                return Status;
            return Items->GetAt(static_cast<UINT32>(Index), Item.Put());
        }

        HRESULT
        Pivot::ContainerAt(
            _In_ INT32 Index,
            _Out_ rt::ComPtr<wux::IDependencyObject> &Container)
        {
            Container.Reset();
            auto Mapping = Base<wuxc::IItemContainerMapping>();
            return Mapping ? Mapping->ContainerFromIndex(Index, Container.Put()) : E_NOINTERFACE;
        }

        bool
        Pivot::IsCarousel()
        {
            boolean Enabled = TRUE;
            ReadBoolean(Outer(), IsHeaderItemsCarouselEnabledProperty, &Enabled);
            return Enabled && ItemCount() > 1;
        }

        /* Carousels rest in their middle section, other panels on the section of the selected item */
        DOUBLE
        Pivot::RestOffset()
        {
            if (IsCarousel())
                return m_SectionWidth * CarouselSections * 0.5;
            return m_SectionWidth * (std::max)(m_SelectedIndex, 0);
        }

        HRESULT
        Pivot::ScrollTo(
            _In_ DOUBLE Offset)
        {
            if (!m_Viewer2 || m_SectionWidth <= 0.0)
                return S_OK;

            rt::ComPtr<IInspectable> Boxed;
            HRESULT Status = BoxDouble(Offset, Boxed.Put());
            if (FAILED(Status))
                return Status;

            rt::ComPtr<wf::IReference<DOUBLE>> Horizontal;
            Status = Boxed.As(Horizontal);
            if (FAILED(Status))
                return Status;

            boolean Moved = FALSE;
            return m_Viewer2->ChangeViewWithOptionalAnimation(Horizontal.Get(), nullptr, nullptr, TRUE, &Moved);
        }

        /* Moves the visible section, and what shows inside it, to the resting offset */
        HRESULT
        Pivot::ApplyRest()
        {
            m_RestOffset = RestOffset();
            if (m_LayoutTransform)
            {
                m_AnimationBase = 0.0;
                m_HeaderBase = 0.0;
                SetTranslateX(m_LayoutTransform.Get(), m_RestOffset);
            }
            else
            {
                m_AnimationBase = m_RestOffset;
                m_HeaderBase = m_RestOffset;
                SetTranslateX(m_PresenterTranslate.Get(), m_RestOffset);
            }
            PinHeaders(0.0);
            return ScrollTo(m_RestOffset);
        }

        HRESULT
        Pivot::SyncSections(
            _In_ DOUBLE FallbackWidth)
        {
            DOUBLE Width = 0.0;
            if (m_Viewer)
                m_Viewer->get_ViewportWidth(&Width);
            if (Width <= 0.0)
                Width = FallbackWidth;
            if (Width <= 0.0 || std::isinf(Width))
                return S_OK;

            const INT32 Count = ItemCount();
            const DOUBLE Sections = IsCarousel() ? CarouselSections : static_cast<DOUBLE>((std::max)(Count, 1));
            if (m_Panel)
                static_cast<PivotPanel *>(m_Panel.Get())->SetSections(Width, Sections);

            if (Width != m_SectionWidth || Sections != m_Sections)
            {
                m_SectionWidth = Width;
                m_Sections = Sections;
                return ApplyRest();
            }

            /* The extent may only now be large enough to reach the resting offset */
            if (m_Viewer && !m_Panning)
            {
                DOUBLE Offset = 0.0;
                DOUBLE Extent = 0.0;
                m_Viewer->get_HorizontalOffset(&Offset);
                m_Viewer->get_ExtentWidth(&Extent);
                if (std::fabs(Offset - m_RestOffset) > 0.5 && Extent + LayoutTolerance >= m_RestOffset + m_SectionWidth)
                    return ScrollTo(m_RestOffset);
            }
            return S_OK;
        }

        HRESULT
        Pivot::RaiseSelectionChanged(
            _In_opt_ IInspectable *Removed,
            _In_opt_ IInspectable *Added)
        {
            auto RemovedList = rt::Make<ObjectVector>();
            auto AddedList = rt::Make<ObjectVector>();
            if (!RemovedList || !AddedList)
                return E_OUTOFMEMORY;

            HRESULT Status = S_OK;
            if (Removed)
                Status = RemovedList->Append(Removed);
            if (SUCCEEDED(Status) && Added)
                Status = AddedList->Append(Added);
            if (FAILED(Status))
                return Status;

            rt::ComPtr<wuxc::ISelectionChangedEventArgsFactory> Factory;
            Status = GetStatics(L"Windows.UI.Xaml.Controls.SelectionChangedEventArgs", Factory);
            if (FAILED(Status))
                return Status;

            rt::ComPtr<IInspectable> Inner;
            rt::ComPtr<wuxc::ISelectionChangedEventArgs> Args;
            Status = Factory->CreateInstanceWithRemovedItemsAndAddedItems(static_cast<wfc::IVector<IInspectable *> *>(RemovedList.Get()),
                                                                         static_cast<wfc::IVector<IInspectable *> *>(AddedList.Get()),
                                                                         nullptr,
                                                                         Inner.Put(),
                                                                         Args.Put());
            if (FAILED(Status))
                return Status;

            m_SelectionChanged.Invoke(Outer(), Args.Get());
            return S_OK;
        }

        /* Loading comes before Loaded and Unloading before Unloaded, with one argument object */
        HRESULT
        Pivot::RaiseItemEvents(
            _In_ IInspectable *Container,
            _In_ bool Loaded)
        {
            rt::ComPtr<wuxc::IPivotItem> Item;
            if (FAILED(Container->QueryInterface(__uuidof(wuxc::IPivotItem), Item.PutVoid())))
                return S_OK;

            auto Args = rt::Make<PivotItemEventArgs>();
            if (!Args)
                return E_OUTOFMEMORY;
            Args->put_Item(Item.Get());

            auto Sender = Self<wuxc::IPivot>();
            wuxc::IPivotItemEventArgs *Event = Args.Get();
            if (Loaded)
            {
                m_ItemLoading.Invoke(Sender.Get(), Event);
                m_ItemLoaded.Invoke(Sender.Get(), Event);
            }
            else
            {
                m_ItemUnloading.Invoke(Sender.Get(), Event);
                m_ItemUnloaded.Invoke(Sender.Get(), Event);
            }
            return S_OK;
        }

        HRESULT
        Pivot::ShowItem(
            _In_ IInspectable *Container,
            _In_ bool Show,
            _Out_ bool *BecameVisible)
        {
            *BecameVisible = false;

            rt::ComPtr<wux::IUIElement> Element;
            HRESULT Status = rt::ComPtr<IInspectable>(Container).As(Element);
            if (FAILED(Status))
                return Status;

            DOUBLE Opacity = 0.0;
            Status = Element->put_IsHitTestVisible(Show);
            if (SUCCEEDED(Status))
                Status = Element->get_Opacity(&Opacity);
            if (SUCCEEDED(Status))
                Status = Element->put_Opacity(Show ? 1.0 : 0.0);
            if (FAILED(Status))
                return Status;

            if (auto Item = PivotItemFrom(Container))
            {
                Status = Item->SetContentVisibility(Show ? wux::Visibility_Visible : wux::Visibility_Collapsed);
                if (FAILED(Status))
                    return Status;
            }

            *BecameVisible = Show && Opacity == 0.0;
            return S_OK;
        }

        /* Only the selected page is shown and hit tested; the others stay in place, transparent */
        HRESULT
        Pivot::UpdateVisibleContent()
        {
            const INT32 Count = ItemCount();
            rt::ComPtr<wux::IDependencyObject> Selected;
            if (m_SelectedIndex >= 0 && m_SelectedIndex < Count)
                ContainerAt(m_SelectedIndex, Selected);

            if (m_VisibleItem && !SameObject(m_VisibleItem.Get(), Selected.Get()))
            {
                rt::ComPtr<IInspectable> Previous = m_VisibleItem;
                m_VisibleItem.Reset();
                RaiseItemEvents(Previous.Get(), false);
            }

            bool Appeared = false;
            for (INT32 Index = 0; Index < Count; Index++)
            {
                rt::ComPtr<wux::IDependencyObject> Container;
                if (FAILED(ContainerAt(Index, Container)) || !Container)
                    continue;

                bool Became = false;
                const HRESULT Status = ShowItem(Container.Get(), Index == m_SelectedIndex, &Became);
                if (FAILED(Status))
                    return Status;
                if (Index == m_SelectedIndex)
                    Appeared = Became;
            }

            if (Selected)
            {
                m_VisibleItem = Selected;
                if (Appeared)
                    RaiseItemEvents(Selected.Get(), true);
            }
            return S_OK;
        }

        void
        Pivot::StopAnimation()
        {
            if (!m_Storyboard)
                return;

            rt::ComPtr<wuxma::IStoryboard> Storyboard = m_Storyboard;
            m_Storyboard.Reset();
            if (auto Timeline = Storyboard.TryAs<wuxma::ITimeline>())
                Timeline->remove_Completed(m_StoryboardToken);
            Storyboard->Stop();
        }

        /*
         * The leaving page slides a little against the direction of travel and fades; when that is
         * over the new page is put in and slides in from the other side.
         */
        HRESULT
        Pivot::StartFly(
            _In_ bool Out,
            _In_ bool Forward)
        {
            StopAnimation();
            if (!m_Presenter)
                return S_OK;

            rt::ComPtr<wuxma::IStoryboard> Storyboard;
            HRESULT Status = Activate(L"Windows.UI.Xaml.Media.Animation.Storyboard", Storyboard);
            if (FAILED(Status))
                return Status;

            const DOUBLE Start = m_AnimationBase;
            if (m_PresenterTranslate)
            {
                const PCWSTR Path = TranslatePath(m_PresenterTranslate.Get());
                if (Out)
                    Status = AddAnimation(Storyboard.Get(), m_PresenterTranslate.Get(), Path, Start, Start + (Forward ? -FlyOutDistance : FlyOutDistance), FlyOutMoveTime, false);
                else
                    Status = AddAnimation(Storyboard.Get(), m_PresenterTranslate.Get(), Path, Start + (Forward ? FlyInDistance : -FlyInDistance), Start, FlyInMoveTime, true);
                if (FAILED(Status))
                    return Status;
            }

            if (Out)
                Status = AddAnimation(Storyboard.Get(), m_Presenter.Get(), L"Opacity", 1.0, 0.0, FlyOutFadeTime, false);
            else
                Status = AddAnimation(Storyboard.Get(), m_Presenter.Get(), L"Opacity", 0.0, 1.0, FlyInFadeTime, true);
            if (FAILED(Status))
                return Status;

            rt::ComPtr<wuxma::ITimeline> Timeline;
            Status = Storyboard.As(Timeline);
            if (FAILED(Status))
                return Status;

            /* The fly in lets go of the values it animated once it is done */
            if (!Out)
            {
                Status = Timeline->put_FillBehavior(wuxma::FillBehavior_Stop);
                if (FAILED(Status))
                    return Status;
            }

            auto Completed = MakeCallback<wf::IEventHandler<IInspectable *>>([this, Out, Forward](IInspectable *, IInspectable *) -> HRESULT {
                if (!Out)
                    return S_OK;
                ApplyRest();
                UpdateVisibleContent();
                return StartFly(false, Forward);
            });
            if (!Completed)
                return E_OUTOFMEMORY;

            Status = Timeline->add_Completed(Completed.Get(), &m_StoryboardToken);
            if (FAILED(Status))
                return Status;

            m_Storyboard = Storyboard;
            Status = Storyboard->Begin();
            if (FAILED(Status))
                StopAnimation();
            return Status;
        }

        HRESULT
        Pivot::SelectIndex(
            _In_ INT32 Index,
            _In_ Change Reason,
            _In_ bool Forward)
        {
            const INT32 Previous = m_SelectedIndex;
            m_SelectedIndex = Index;

            rt::ComPtr<IInspectable> Item;
            ItemAt(Index, Item);

            m_Syncing = true;
            HRESULT Status = WriteInt32(Outer(), SelectedIndexProperty, Index);
            if (SUCCEEDED(Status))
                Status = SetPropertyValue(Outer(), SelectedItemProperty.Get(), Item.Get());
            m_Syncing = false;
            if (FAILED(Status))
                return Status;

            if (!SameObject(Item.Get(), m_CurrentItem.Get()))
            {
                rt::ComPtr<IInspectable> Removed = m_CurrentItem;
                m_CurrentItem = Item;
                RaiseSelectionChanged(Removed.Get(), Item.Get());
            }

            UpdateHeaders(true);

            const bool Animate = m_Loaded && Previous != Index && Reason != Change::Items && m_Presenter;
            if (Reason == Change::Pan)
            {
                StopAnimation();
                ApplyRest();
                UpdateVisibleContent();
                if (Animate)
                    StartFly(false, Forward);
            }
            else if (!Animate || FAILED(StartFly(true, Forward)))
            {
                ApplyRest();
                UpdateVisibleContent();
            }

            UpdateVisualStates(true);
            return S_OK;
        }

        /* Wrapping is only allowed while the headers scroll as a carousel */
        bool
        Pivot::Move(
            _In_ INT32 Delta)
        {
            const INT32 Count = ItemCount();
            if (IsLockedValue() || Count <= 1)
                return false;

            INT32 Target = m_SelectedIndex + Delta;
            if (Target < 0 || Target >= Count)
            {
                if (m_StaticMode)
                    return false;
                Target = WrapIndex(Target, Count);
            }
            SelectIndex(Target, Change::Navigate, Delta > 0);
            return true;
        }

        PivotHeaderPanel *
        Pivot::HeaderHost()
        {
            if ((m_StaticMode && m_StaticHeader) || !m_Header)
                return HeaderPanelFrom(m_StaticHeader);
            return HeaderPanelFrom(m_Header);
        }

        HRESULT
        Pivot::SetHeaderContent(
            _In_ const rt::ComPtr<wuxcp::IPivotHeaderItem> &Header,
            _In_opt_ IInspectable *Item)
        {
            auto Content = Header.TryAs<wuxc::IContentControl>();
            auto Element = Header.TryAs<wux::IFrameworkElement>();
            if (!Content || !Element)
                return E_NOINTERFACE;

            rt::ComPtr<wux::IDataTemplate> Template;
            HRESULT Status = ReadTyped(Outer(), HeaderTemplateProperty, Template.Put());
            if (SUCCEEDED(Status))
                Status = Content->put_ContentTemplate(Template.Get());
            if (FAILED(Status))
                return Status;

            rt::ComPtr<wuxd::IBindingFactory> Factory;
            Status = GetStatics(L"Windows.UI.Xaml.Data.Binding", Factory);
            if (FAILED(Status))
                return Status;

            rt::ComPtr<IInspectable> Inner;
            rt::ComPtr<wuxd::IBinding> Binding;
            Status = Factory->CreateInstance(nullptr, Inner.Put(), Binding.Put());
            if (FAILED(Status))
                return Status;

            /* A PivotItem shows its Header; any other item is the header itself */
            if (PivotItemFrom(Item))
            {
                rt::ComPtr<wux::IPropertyPathFactory> Paths;
                rt::ComPtr<wux::IPropertyPath> Path;
                Status = GetStatics(L"Windows.UI.Xaml.PropertyPath", Paths);
                if (SUCCEEDED(Status))
                    Status = Paths->CreateInstance(rt::StringReference(L"Header").Get(), Path.Put());
                if (SUCCEEDED(Status))
                    Status = Binding->put_Path(Path.Get());
                if (FAILED(Status))
                    return Status;
            }

            Status = Binding->put_Source(Item);
            if (SUCCEEDED(Status))
                Status = Binding->put_Mode(wuxd::BindingMode_OneWay);
            if (FAILED(Status))
                return Status;

            rt::ComPtr<wuxc::IContentControlStatics> Statics;
            rt::ComPtr<wux::IDependencyProperty> ContentProperty;
            Status = GetStatics(L"Windows.UI.Xaml.Controls.ContentControl", Statics);
            if (SUCCEEDED(Status))
                Status = Statics->get_ContentProperty(ContentProperty.Put());
            if (FAILED(Status))
                return Status;

            rt::ComPtr<IInspectable> BindingBase;
            Status = Binding->QueryInterface(BindingBaseIid, BindingBase.PutVoid());
            if (FAILED(Status))
                return Status;
            return Element->SetBinding(ContentProperty.Get(), reinterpret_cast<wuxd::IBindingBase *>(BindingBase.Get()));
        }

        HRESULT
        Pivot::RebuildHeaders()
        {
            for (const auto &Header : m_Headers)
                HeaderItemFrom(Header)->SetOwner(nullptr);
            m_Headers.clear();

            if (!m_Header && !m_StaticHeader)
                return S_OK;

            const INT32 Count = ItemCount();
            for (INT32 Index = 0; Index < Count; Index++)
            {
                rt::ComPtr<IInspectable> Item;
                HRESULT Status = ItemAt(Index, Item);
                if (FAILED(Status))
                    return Status;

                rt::ComPtr<wuxcp::IPivotHeaderItem> Header;
                Status = PivotHeaderItem::Create(nullptr, nullptr, Header.Put());
                if (FAILED(Status))
                    return Status;
                HeaderItemFrom(Header)->SetOwner(this);

                Status = SetHeaderContent(Header, Item.Get());
                if (FAILED(Status))
                    return Status;
                m_Headers.push_back(Header);
            }
            return PlaceHeaders();
        }

        HRESULT
        Pivot::PlaceHeaders()
        {
            for (const auto &Panel : { m_Header, m_StaticHeader })
            {
                rt::ComPtr<wfc::IVector<wux::UIElement *>> Children;
                if (Panel && SUCCEEDED(HeaderPanelFrom(Panel)->GetChildList(Children)))
                    Children->Clear();
            }

            PivotHeaderPanel *Host = HeaderHost();
            if (!Host)
                return S_OK;

            rt::ComPtr<wfc::IVector<wux::UIElement *>> Children;
            HRESULT Status = Host->GetChildList(Children);
            if (FAILED(Status))
                return Status;

            for (const auto &Header : m_Headers)
            {
                rt::ComPtr<wux::IUIElement> Element;
                Status = Header.As(Element);
                if (SUCCEEDED(Status))
                    Status = Children->Append(Element.Get());
                if (FAILED(Status))
                    return Status;
            }

            UpdateHeaders(false);
            return S_OK;
        }

        /* A carousel strip starts at the selected header; a static strip keeps the item order */
        void
        Pivot::UpdateHeaders(
            _In_ bool UseTransitions)
        {
            if (PivotHeaderPanel *Host = HeaderHost())
            {
                Host->SetCurrentIndex(m_StaticMode ? 0 : (std::max)(m_SelectedIndex, 0));
                Host->SetCurrentOffset(0.0);
            }

            wuxc::PivotHeaderFocusVisualPlacement Placement = wuxc::PivotHeaderFocusVisualPlacement_ItemHeaders;
            get_HeaderFocusVisualPlacement(&Placement);
            const bool Focused = m_HeaderFocused && Placement == wuxc::PivotHeaderFocusVisualPlacement_SelectedItemHeader;

            for (size_t Index = 0; Index < m_Headers.size(); Index++)
            {
                PivotHeaderItem *Header = HeaderItemFrom(m_Headers[Index]);
                Header->SetStates(static_cast<INT32>(Index) == m_SelectedIndex, Focused);
                Header->UpdateVisualState(UseTransitions);
            }
        }

        /* Headers are static when they all fit, when there is no carousel strip, or the carousel is off */
        void
        Pivot::UpdateHeaderMode()
        {
            boolean Carousel = TRUE;
            ReadBoolean(Outer(), IsHeaderItemsCarouselEnabledProperty, &Carousel);

            bool Static = true;
            if (m_Header && Carousel)
            {
                PivotHeaderPanel *Host = HeaderHost();
                Static = Host ? !Host->IsContentClipped() : true;
            }

            if (Static == m_StaticMode)
                return;
            m_StaticMode = Static;
            PlaceHeaders();
            UpdateVisualStates(true);
        }

        /* Keeps the header strip in place while the content under it is panned */
        void
        Pivot::PinHeaders(
            _In_ DOUBLE Delta)
        {
            SetTranslateX(m_HeaderTransform.Get(), m_HeaderBase + Delta);
            SetTranslateX(m_StaticHeaderTransform.Get(), m_HeaderBase + Delta);
        }

        void
        Pivot::SetViewportEnabled()
        {
            if (m_Viewer)
                m_Viewer->put_HorizontalScrollMode(ItemCount() > 1 && !IsLockedValue() ? ScrollEnabled : ScrollDisabled);
        }

        void
        Pivot::UpdateTitleVisibility()
        {
            if (!m_TitleControl)
                return;

            rt::ComPtr<IInspectable> Title;
            ReadObject(Outer(), TitleProperty, Title.Put());
            m_TitleControl->put_Visibility(Title ? wux::Visibility_Visible : wux::Visibility_Collapsed);
        }

        void
        Pivot::UpdateOrientation()
        {
            rt::ComPtr<wgdi::IDisplayInformationStatics> Statics;
            rt::ComPtr<IInspectable> Current;
            if (FAILED(GetStatics(L"Windows.Graphics.Display.DisplayInformation", Statics)) || FAILED(Statics->GetForCurrentView(Current.Put())) || !Current)
                return;

            UINT32 Orientation = 0;
            auto Display = Current.TryAs<wgdi::IDisplayInformation>();
            if (Display && SUCCEEDED(Display->get_CurrentOrientation(&Orientation)))
            {
                /* DisplayOrientations Landscape and LandscapeFlipped */
                m_Landscape = Orientation == 1 || Orientation == 4;
            }
        }

        void
        Pivot::UpdateVisualStates(
            _In_ bool UseTransitions)
        {
            auto Control = Self<wuxc::IControl>();
            if (!Control)
                return;

            boolean Enabled = TRUE;
            Control->get_IsEnabled(&Enabled);
            wuxc::PivotHeaderFocusVisualPlacement Placement = wuxc::PivotHeaderFocusVisualPlacement_ItemHeaders;
            get_HeaderFocusVisualPlacement(&Placement);

            const bool Buttons = m_PointerOverHeader && !m_StaticMode && ItemCount() > 1 && !IsLockedValue();
            const bool Focused = m_HeaderFocused && Placement == wuxc::PivotHeaderFocusVisualPlacement_ItemHeaders;

            GoToVisualState(Control.Get(), Enabled ? L"Normal" : L"Disabled", UseTransitions);
            GoToVisualState(Control.Get(), m_Landscape ? L"Landscape" : L"Portrait", UseTransitions);
            GoToVisualState(Control.Get(), m_StaticMode ? L"HeaderStatic" : L"HeaderDynamic", UseTransitions);
            GoToVisualState(Control.Get(), Buttons ? L"NavigationButtonsVisible" : L"NavigationButtonsHidden", UseTransitions);
            if (Buttons)
            {
                GoToVisualState(Control.Get(), L"PreviousButtonVisible", UseTransitions);
                GoToVisualState(Control.Get(), L"NextButtonVisible", UseTransitions);
            }
            GoToVisualState(Control.Get(), Focused ? L"Focused" : L"Unfocused", UseTransitions);
        }

        /* A pan that ends more than a quarter section away moves the selection that many sections */
        HRESULT
        Pivot::OnViewChanged(
            _In_ wuxc::IScrollViewerViewChangedEventArgs *Args)
        {
            boolean Intermediate = FALSE;
            DOUBLE Offset = 0.0;
            HRESULT Status = Args->get_IsIntermediate(&Intermediate);
            if (SUCCEEDED(Status))
                Status = m_Viewer->get_HorizontalOffset(&Offset);
            if (FAILED(Status))
                return Status;

            const DOUBLE Delta = Offset - m_RestOffset;
            if (Intermediate)
            {
                m_Panning = true;
                PinHeaders(Delta);
                return S_OK;
            }
            m_Panning = false;

            const INT32 Count = ItemCount();
            if (m_SectionWidth <= 0.0 || Count <= 1 || std::fabs(Delta) < m_SectionWidth * SwitchFraction)
            {
                PinHeaders(Delta);
                return S_OK;
            }

            INT32 Steps = static_cast<INT32>(std::lround(Delta / m_SectionWidth));
            if (Steps == 0)
                Steps = Delta > 0.0 ? 1 : -1;

            INT32 Target = m_SelectedIndex + Steps;
            if (IsCarousel())
                Target = WrapIndex(Target, Count);
            else
                Target = std::clamp(Target, 0, Count - 1);

            if (Target == m_SelectedIndex)
            {
                PinHeaders(Delta);
                return S_OK;
            }
            return SelectIndex(Target, Change::Pan, Steps > 0);
        }

        HRESULT
        Pivot::OnHeaderKeyDown(
            _In_ wuxi::IKeyRoutedEventArgs *Args)
        {
            boolean Handled = FALSE;
            ws::VirtualKey Key{};
            HRESULT Status = Args->get_Handled(&Handled);
            if (SUCCEEDED(Status))
                Status = Args->get_Key(&Key);
            if (FAILED(Status) || Handled)
                return Status;

            wux::FlowDirection Flow = wux::FlowDirection_LeftToRight;
            if (auto Element = Self<wux::IFrameworkElement>())
                Element->get_FlowDirection(&Flow);
            const INT32 Back = Flow == wux::FlowDirection_RightToLeft ? 1 : -1;

            const INT32 Count = ItemCount();
            const INT32 Code = static_cast<INT32>(Key);
            bool Moved = false;
            if (Code == KeyLeft)
                Moved = Move(Back);
            else if (Code == KeyRight)
                Moved = Move(-Back);
            else if (Code == KeyGamepadLeftShoulder)
                Moved = Move(-1);
            else if (Code == KeyGamepadRightShoulder)
                Moved = Move(1);
            else if (Code == KeyHome || Code == KeyEnd)
            {
                const INT32 Target = Code == KeyHome ? 0 : Count - 1;
                if (Count > 0 && !IsLockedValue() && Target != m_SelectedIndex)
                {
                    SelectIndex(Target, Change::Navigate, Target > m_SelectedIndex);
                    Moved = true;
                }
            }
            return Moved ? Args->put_Handled(TRUE) : S_OK;
        }

        STDMETHODIMP
        Pivot::OnKeyDown(
            _In_ wuxi::IKeyRoutedEventArgs *E)
        {
            HRESULT Status = BaseControl() ? BaseControl()->OnKeyDown(E) : S_OK;
            if (FAILED(Status))
                return Status;

            boolean Handled = FALSE;
            ws::VirtualKey Key{};
            Status = E->get_Handled(&Handled);
            if (SUCCEEDED(Status))
                Status = E->get_Key(&Key);
            if (FAILED(Status) || Handled)
                return Status;

            UINT32 Modifiers = 0;
            GetKeyboardModifiers(&Modifiers);

            INT32 Delta = 0;
            const INT32 Code = static_cast<INT32>(Key);
            if (Code == KeyTab && (Modifiers & ModifierControl))
                Delta = (Modifiers & ModifierShift) ? -1 : 1;
            else if (Code == KeyGamepadLeftShoulder)
                Delta = -1;
            else if (Code == KeyGamepadRightShoulder)
                Delta = 1;

            if (Delta != 0 && Move(Delta))
                return E->put_Handled(TRUE);
            return S_OK;
        }

        STDMETHODIMP
        Pivot::PrepareContainerForItemOverride(
            _In_ wux::IDependencyObject *Element,
            _In_opt_ IInspectable *Item)
        {
            auto Default = Base<wuxc::IItemsControlOverrides>();
            HRESULT Status = Default ? Default->PrepareContainerForItemOverride(Element, Item) : S_OK;
            if (FAILED(Status))
                return Status;

            /* Pages start out hidden; the selected one is shown as soon as it exists */
            if (PivotItem *Page = PivotItemFrom(Element))
            {
                Status = Page->SetContentVisibility(wux::Visibility_Collapsed);
                if (FAILED(Status))
                    return Status;
            }
            if (auto Visual = rt::ComPtr<wux::IDependencyObject>(Element).TryAs<wux::IUIElement>())
                Visual->put_Opacity(0.0);

            rt::ComPtr<IInspectable> Selected;
            ItemAt(m_SelectedIndex, Selected);
            const bool Show = Selected && SameObject(Selected.Get(), Item);

            bool Became = false;
            Status = ShowItem(Element, Show, &Became);
            if (FAILED(Status) || !Show)
                return Status;

            if (m_VisibleItem && !SameObject(m_VisibleItem.Get(), Element))
            {
                rt::ComPtr<IInspectable> Previous = m_VisibleItem;
                m_VisibleItem.Reset();
                RaiseItemEvents(Previous.Get(), false);
            }
            m_VisibleItem = Element;
            if (Became)
                RaiseItemEvents(Element, true);
            return S_OK;
        }

        STDMETHODIMP
        Pivot::OnItemsChanged(
            _In_ IInspectable *E)
        {
            auto Default = Base<wuxc::IItemsControlOverrides>();
            HRESULT Status = Default ? Default->OnItemsChanged(E) : S_OK;
            if (FAILED(Status))
                return Status;

            const INT32 Count = ItemCount();
            INT32 Index = m_SelectedIndex;

            wfc::CollectionChange Kind = wfc::CollectionChange_Reset;
            UINT32 Where = 0;
            rt::ComPtr<wfc::IVectorChangedEventArgs> Args;
            if (E && SUCCEEDED(E->QueryInterface(__uuidof(wfc::IVectorChangedEventArgs), Args.PutVoid())))
            {
                Args->get_CollectionChange(&Kind);
                Args->get_Index(&Where);
            }

            const INT32 Position = static_cast<INT32>(Where);
            if (Kind == wfc::CollectionChange_Reset)
                Index = 0;
            else if (Kind == wfc::CollectionChange_ItemInserted && Index < Count - 1 && Position <= Index)
                Index += 1;
            else if (Kind == wfc::CollectionChange_ItemRemoved && Position < Index)
                Index -= 1;
            else if (Kind == wfc::CollectionChange_ItemRemoved && Position == Index && Count > 0)
                Index = Index % Count;
            Index = (std::max)(Index, 0);

            Status = RebuildHeaders();
            if (FAILED(Status))
                return Status;
            SetViewportEnabled();
            m_Sections = 0.0;
            if (auto Element = Self<wux::IUIElement>())
                Element->InvalidateArrange();

            if (Count > 0)
                return SelectIndex(Index, Change::Items, false);

            m_SelectedIndex = Index;
            m_VisibleItem.Reset();
            if (m_CurrentItem)
            {
                rt::ComPtr<IInspectable> Removed = m_CurrentItem;
                m_CurrentItem.Reset();
                m_Syncing = true;
                SetPropertyValue(Outer(), SelectedItemProperty.Get(), nullptr);
                m_Syncing = false;
                RaiseSelectionChanged(Removed.Get(), nullptr);
            }
            return S_OK;
        }

        void
        Pivot::UnhookParts()
        {
            if (m_Viewer)
                m_Viewer->remove_ViewChanged(m_ViewChangedToken);
            if (m_HeaderClipper)
            {
                m_HeaderClipper->remove_KeyDown(m_HeaderKeyToken);
                m_HeaderClipper->remove_PointerEntered(m_HeaderEnteredToken);
                m_HeaderClipper->remove_PointerExited(m_HeaderExitedToken);
                m_HeaderClipper->remove_GotFocus(m_HeaderGotFocusToken);
                m_HeaderClipper->remove_LostFocus(m_HeaderLostFocusToken);
            }
            if (m_NextButton)
                m_NextButton->remove_Click(m_NextToken);
            if (m_PreviousButton)
                m_PreviousButton->remove_Click(m_PreviousToken);
        }

        HRESULT
        Pivot::HookParts()
        {
            HRESULT Status = S_OK;
            if (m_Viewer)
            {
                auto Changed = MakeCallback<wf::IEventHandler<wuxc::ScrollViewerViewChangedEventArgs *>>(
                    [this](IInspectable *, wuxc::IScrollViewerViewChangedEventArgs *Args) -> HRESULT {
                        return OnViewChanged(Args);
                    });
                if (!Changed)
                    return E_OUTOFMEMORY;
                Status = m_Viewer->add_ViewChanged(Changed.Get(), &m_ViewChangedToken);
                if (FAILED(Status))
                    return Status;
            }

            if (m_HeaderClipper)
            {
                auto Key = MakeCallback<wuxi::IKeyEventHandler>([this](IInspectable *, wuxi::IKeyRoutedEventArgs *Args) -> HRESULT {
                    return OnHeaderKeyDown(Args);
                });
                auto Entered = MakeCallback<wuxi::IPointerEventHandler>([this](IInspectable *, wuxi::IPointerRoutedEventArgs *Args) -> HRESULT {
                    wdi::PointerDeviceType Type = wdi::PointerDeviceType_Touch;
                    if (SUCCEEDED(GetPointerDeviceType(Args, &Type)) && Type == wdi::PointerDeviceType_Mouse)
                    {
                        m_PointerOverHeader = true;
                        UpdateVisualStates(true);
                    }
                    return S_OK;
                });
                auto Exited = MakeCallback<wuxi::IPointerEventHandler>([this](IInspectable *, wuxi::IPointerRoutedEventArgs *) -> HRESULT {
                    m_PointerOverHeader = false;
                    UpdateVisualStates(true);
                    return S_OK;
                });
                auto GotFocus = MakeCallback<wux::IRoutedEventHandler>([this](IInspectable *, wux::IRoutedEventArgs *) -> HRESULT {
                    m_HeaderFocused = true;
                    UpdateHeaders(true);
                    UpdateVisualStates(true);
                    return S_OK;
                });
                auto LostFocus = MakeCallback<wux::IRoutedEventHandler>([this](IInspectable *, wux::IRoutedEventArgs *) -> HRESULT {
                    m_HeaderFocused = false;
                    UpdateHeaders(true);
                    UpdateVisualStates(true);
                    return S_OK;
                });
                if (!Key || !Entered || !Exited || !GotFocus || !LostFocus)
                    return E_OUTOFMEMORY;

                Status = m_HeaderClipper->add_KeyDown(Key.Get(), &m_HeaderKeyToken);
                if (SUCCEEDED(Status))
                    Status = m_HeaderClipper->add_PointerEntered(Entered.Get(), &m_HeaderEnteredToken);
                if (SUCCEEDED(Status))
                    Status = m_HeaderClipper->add_PointerExited(Exited.Get(), &m_HeaderExitedToken);
                if (SUCCEEDED(Status))
                    Status = m_HeaderClipper->add_GotFocus(GotFocus.Get(), &m_HeaderGotFocusToken);
                if (SUCCEEDED(Status))
                    Status = m_HeaderClipper->add_LostFocus(LostFocus.Get(), &m_HeaderLostFocusToken);
                if (FAILED(Status))
                    return Status;
            }

            if (m_NextButton)
            {
                auto Clicked = MakeCallback<wux::IRoutedEventHandler>([this](IInspectable *, wux::IRoutedEventArgs *) -> HRESULT {
                    Move(1);
                    return S_OK;
                });
                if (!Clicked)
                    return E_OUTOFMEMORY;
                Status = m_NextButton->add_Click(Clicked.Get(), &m_NextToken);
                if (FAILED(Status))
                    return Status;
            }

            if (m_PreviousButton)
            {
                auto Clicked = MakeCallback<wux::IRoutedEventHandler>([this](IInspectable *, wux::IRoutedEventArgs *) -> HRESULT {
                    Move(-1);
                    return S_OK;
                });
                if (!Clicked)
                    return E_OUTOFMEMORY;
                Status = m_PreviousButton->add_Click(Clicked.Get(), &m_PreviousToken);
            }
            return Status;
        }

        STDMETHODIMP
        Pivot::OnApplyTemplate()
        {
            StopAnimation();
            UnhookParts();

            HRESULT Status = BaseElement() ? BaseElement()->OnApplyTemplate() : S_OK;
            if (FAILED(Status))
                return Status;

            auto Protected = Base<wuxc::IControlProtected>();
            if (!Protected)
                return E_NOINTERFACE;

            GetTemplatePart(Protected.Get(), L"PivotItemPresenter", m_Presenter);
            GetTemplatePart(Protected.Get(), L"TitleContentControl", m_TitleControl);
            GetTemplatePart(Protected.Get(), L"Header", m_Header);
            GetTemplatePart(Protected.Get(), L"StaticHeader", m_StaticHeader);
            GetTemplatePart(Protected.Get(), L"ScrollViewer", m_Viewer);
            GetTemplatePart(Protected.Get(), L"Panel", m_Panel);
            GetTemplatePart(Protected.Get(), L"ItemsPresenterTranslateTransform", m_PresenterTranslate);
            GetTemplatePart(Protected.Get(), L"HeaderTranslateTransform", m_HeaderTransform);
            GetTemplatePart(Protected.Get(), L"StaticHeaderTranslateTransform", m_StaticHeaderTransform);
            GetTemplatePart(Protected.Get(), L"PivotLayoutElementTranslateTransform", m_LayoutTransform);
            GetTemplatePart(Protected.Get(), L"HeaderClipper", m_HeaderClipper);
            GetTemplatePart(Protected.Get(), L"NextButton", m_NextButton);
            GetTemplatePart(Protected.Get(), L"PreviousButton", m_PreviousButton);
            m_Viewer2 = m_Viewer ? m_Viewer.TryAs<wuxc::IScrollViewer2>() : nullptr;

            Status = HookParts();
            if (FAILED(Status))
                return Status;

            m_SectionWidth = 0.0;
            m_Sections = 0.0;
            m_StaticMode = false;
            m_Panning = false;

            Status = RebuildHeaders();
            if (FAILED(Status))
                return Status;
            UpdateTitleVisibility();
            UpdateOrientation();
            SetViewportEnabled();
            UpdateVisibleContent();
            UpdateVisualStates(false);
            return S_OK;
        }

        /* Layout settles the section width first; the resting offset and header mode follow it */
        STDMETHODIMP
        Pivot::ArrangeOverride(
            _In_ wf::Size FinalSize,
            _Out_ wf::Size *Result)
        {
            auto Default = BaseElement();
            if (!Default)
                return E_NOINTERFACE;

            const HRESULT Status = Default->ArrangeOverride(FinalSize, Result);
            if (FAILED(Status))
                return Status;

            SyncSections(FinalSize.Width);
            UpdateHeaderMode();
            return S_OK;
        }

        HRESULT
        Pivot::OnPropertyChanged(
            _In_ wux::IDependencyPropertyChangedEventArgs *Args)
        {
            rt::ComPtr<wux::IDependencyProperty> Property;
            HRESULT Status = Args->get_Property(Property.Put());
            if (FAILED(Status))
                return Status;

            if (Property.Get() == SelectedIndexProperty.Get())
            {
                if (m_Syncing)
                    return S_OK;

                rt::ComPtr<IInspectable> NewValue;
                rt::ComPtr<IInspectable> OldValue;
                INT32 Index = 0;
                Status = Args->get_NewValue(NewValue.Put());
                if (SUCCEEDED(Status))
                    Status = Args->get_OldValue(OldValue.Put());
                if (SUCCEEDED(Status))
                    Status = UnboxInt32(NewValue.Get(), &Index);
                if (FAILED(Status))
                    return Status;

                /* An index outside the items is refused and the old one put back */
                const INT32 Count = ItemCount();
                if (Count > 0 && (Index < 0 || Index >= Count))
                {
                    m_Syncing = true;
                    SetPropertyValue(Outer(), SelectedIndexProperty.Get(), OldValue.Get());
                    m_Syncing = false;
                    return E_FAIL;
                }
                if (Count == 0)
                {
                    m_SelectedIndex = Index;
                    return S_OK;
                }
                return SelectIndex(Index, Change::Property, Index > m_SelectedIndex);
            }

            if (Property.Get() == SelectedItemProperty.Get())
            {
                if (m_Syncing)
                    return S_OK;

                rt::ComPtr<IInspectable> NewValue;
                rt::ComPtr<IInspectable> OldValue;
                Status = Args->get_NewValue(NewValue.Put());
                if (SUCCEEDED(Status))
                    Status = Args->get_OldValue(OldValue.Put());
                if (FAILED(Status))
                    return Status;

                UINT32 Index = 0;
                boolean Found = FALSE;
                rt::ComPtr<wfc::IVector<IInspectable *>> Items;
                auto Control = Base<wuxc::IItemsControl>();
                if (Control && SUCCEEDED(ItemsVector(Control.Get(), Items)))
                    Items->IndexOf(NewValue.Get(), &Index, &Found);

                if (!Found)
                {
                    if (!NewValue && ItemCount() == 0)
                        return S_OK;
                    m_Syncing = true;
                    SetPropertyValue(Outer(), SelectedItemProperty.Get(), OldValue.Get());
                    m_Syncing = false;
                    return E_FAIL;
                }
                return SelectIndex(static_cast<INT32>(Index), Change::Property, static_cast<INT32>(Index) > m_SelectedIndex);
            }

            if (Property.Get() == IsLockedProperty.Get())
            {
                SetViewportEnabled();
                UpdateHeaders(true);
                UpdateVisualStates(true);
                return S_OK;
            }

            if (Property.Get() == HeaderTemplateProperty.Get())
            {
                rt::ComPtr<wux::IDataTemplate> Template;
                ReadTyped(Outer(), HeaderTemplateProperty, Template.Put());
                for (const auto &Header : m_Headers)
                {
                    if (auto Content = Header.TryAs<wuxc::IContentControl>())
                        Content->put_ContentTemplate(Template.Get());
                }
                return S_OK;
            }

            if (Property.Get() == TitleProperty.Get())
            {
                UpdateTitleVisibility();
                return S_OK;
            }

            if (Property.Get() == HeaderFocusVisualPlacementProperty.Get())
            {
                UpdateHeaders(true);
                UpdateVisualStates(true);
                return S_OK;
            }

            if (Property.Get() == IsHeaderItemsCarouselEnabledProperty.Get())
            {
                m_Sections = 0.0;
                if (auto Element = Self<wux::IUIElement>())
                    Element->InvalidateMeasure();
                return S_OK;
            }
            return S_OK;
        }

        /* A carousel strip always shows the selected header first, so a tapped one lies ahead */
        HRESULT
        Pivot::OnHeaderItemTapped(
            _In_ PivotHeaderItem *Header)
        {
            if (IsLockedValue())
                return S_OK;

            for (size_t Index = 0; Index < m_Headers.size(); Index++)
            {
                if (HeaderItemFrom(m_Headers[Index]) != Header)
                    continue;

                const INT32 Target = static_cast<INT32>(Index);
                if (Target == m_SelectedIndex)
                    return S_OK;
                return SelectIndex(Target, Change::Navigate, !m_StaticMode || Target > m_SelectedIndex);
            }
            return S_OK;
        }

        HRESULT
        PivotHeaderItem::UpdateVisualState(
            _In_ bool UseTransitions)
        {
            auto Control = Self<wuxc::IControl>();
            if (!Control)
                return E_NOINTERFACE;

            boolean Enabled = TRUE;
            Control->get_IsEnabled(&Enabled);

            PCWSTR State;
            if (!Enabled)
                State = L"Disabled";
            else if (m_Selected)
                State = m_Pressed ? L"SelectedPressed" : (m_PointerOver ? L"SelectedPointerOver" : L"Selected");
            else if (m_Owner && m_Owner->IsLockedValue())
                State = L"UnselectedLocked";
            else
                State = m_Pressed ? L"UnselectedPressed" : (m_PointerOver ? L"UnselectedPointerOver" : L"Unselected");

            const HRESULT Status = GoToVisualState(Control.Get(), State, UseTransitions);
            if (FAILED(Status))
                return Status;
            return GoToVisualState(Control.Get(), m_Focused && m_Selected ? L"Focused" : L"Unfocused", UseTransitions);
        }

        STDMETHODIMP
        PivotHeaderItem::OnTapped(
            _In_ wuxi::ITappedRoutedEventArgs *E)
        {
            const HRESULT Status = BaseControl() ? BaseControl()->OnTapped(E) : S_OK;
            if (m_Owner)
                m_Owner->OnHeaderItemTapped(this);
            return Status;
        }

        HRESULT
        OnPivotPropertyChanged(
            _In_ wux::IDependencyObject *Object,
            _In_ wux::IDependencyPropertyChangedEventArgs *Args)
        {
            rt::ComPtr<wuxc::IPivot> Control;
            if (FAILED(Object->QueryInterface(__uuidof(wuxc::IPivot), Control.PutVoid())))
                return S_OK;
            return static_cast<Pivot *>(Control.Get())->OnPropertyChanged(Args);
        }


        /* IAutomationPeerOverrides that run the base peer unless a class replaces a handler */
        template <class Derived>
        class PeerOverrides : public wuxap::IAutomationPeerOverrides
        {
        public:
            using RtInterface = wuxap::IAutomationPeerOverrides;

            STDMETHODIMP GetPatternCore(_In_ wuxap::PatternInterface Pattern, _Outptr_result_maybenull_ IInspectable **Result) override { return Forward(&RtInterface::GetPatternCore, Pattern, Result); }
            STDMETHODIMP GetAcceleratorKeyCore(_Out_ HSTRING *Result) override { return Forward(&RtInterface::GetAcceleratorKeyCore, Result); }
            STDMETHODIMP GetAccessKeyCore(_Out_ HSTRING *Result) override { return Forward(&RtInterface::GetAccessKeyCore, Result); }
            STDMETHODIMP GetAutomationControlTypeCore(_Out_ wuxap::AutomationControlType *Result) override { return Forward(&RtInterface::GetAutomationControlTypeCore, Result); }
            STDMETHODIMP GetAutomationIdCore(_Out_ HSTRING *Result) override { return Forward(&RtInterface::GetAutomationIdCore, Result); }
            STDMETHODIMP GetBoundingRectangleCore(_Out_ wf::Rect *Result) override { return Forward(&RtInterface::GetBoundingRectangleCore, Result); }
            STDMETHODIMP GetChildrenCore(_Outptr_result_maybenull_ wuxap::PeerList **Result) override { return Forward(&RtInterface::GetChildrenCore, Result); }
            STDMETHODIMP GetClassNameCore(_Out_ HSTRING *Result) override { return Forward(&RtInterface::GetClassNameCore, Result); }
            STDMETHODIMP GetClickablePointCore(_Out_ wf::Point *Result) override { return Forward(&RtInterface::GetClickablePointCore, Result); }
            STDMETHODIMP GetHelpTextCore(_Out_ HSTRING *Result) override { return Forward(&RtInterface::GetHelpTextCore, Result); }
            STDMETHODIMP GetItemStatusCore(_Out_ HSTRING *Result) override { return Forward(&RtInterface::GetItemStatusCore, Result); }
            STDMETHODIMP GetItemTypeCore(_Out_ HSTRING *Result) override { return Forward(&RtInterface::GetItemTypeCore, Result); }
            STDMETHODIMP GetLabeledByCore(_Outptr_result_maybenull_ wuxap::IAutomationPeer **Result) override { return Forward(&RtInterface::GetLabeledByCore, Result); }
            STDMETHODIMP GetLocalizedControlTypeCore(_Out_ HSTRING *Result) override { return Forward(&RtInterface::GetLocalizedControlTypeCore, Result); }
            STDMETHODIMP GetNameCore(_Out_ HSTRING *Result) override { return Forward(&RtInterface::GetNameCore, Result); }
            STDMETHODIMP GetOrientationCore(_Out_ wuxap::AutomationOrientation *Result) override { return Forward(&RtInterface::GetOrientationCore, Result); }
            STDMETHODIMP HasKeyboardFocusCore(_Out_ boolean *Result) override { return Forward(&RtInterface::HasKeyboardFocusCore, Result); }
            STDMETHODIMP IsContentElementCore(_Out_ boolean *Result) override { return Forward(&RtInterface::IsContentElementCore, Result); }
            STDMETHODIMP IsControlElementCore(_Out_ boolean *Result) override { return Forward(&RtInterface::IsControlElementCore, Result); }
            STDMETHODIMP IsEnabledCore(_Out_ boolean *Result) override { return Forward(&RtInterface::IsEnabledCore, Result); }
            STDMETHODIMP IsKeyboardFocusableCore(_Out_ boolean *Result) override { return Forward(&RtInterface::IsKeyboardFocusableCore, Result); }
            STDMETHODIMP IsOffscreenCore(_Out_ boolean *Result) override { return Forward(&RtInterface::IsOffscreenCore, Result); }
            STDMETHODIMP IsPasswordCore(_Out_ boolean *Result) override { return Forward(&RtInterface::IsPasswordCore, Result); }
            STDMETHODIMP IsRequiredForFormCore(_Out_ boolean *Result) override { return Forward(&RtInterface::IsRequiredForFormCore, Result); }
            STDMETHODIMP SetFocusCore() override { return Forward(&RtInterface::SetFocusCore); }
            STDMETHODIMP GetPeerFromPointCore(_In_ wf::Point Point, _Outptr_result_maybenull_ wuxap::IAutomationPeer **Result) override { return Forward(&RtInterface::GetPeerFromPointCore, Point, Result); }
            STDMETHODIMP GetLiveSettingCore(_Out_ wuxap::AutomationLiveSetting *Result) override { return Forward(&RtInterface::GetLiveSettingCore, Result); }

        protected:
            /* Hands out the peer itself as the provider of a pattern */
            HRESULT
            ReturnSelf(
                _Outptr_result_maybenull_ IInspectable **Result)
            {
                IInspectable *Outer = static_cast<Derived *>(this)->Outer();
                Outer->AddRef();
                *Result = Outer;
                return S_OK;
            }

        private:
            template <class Method, class... Args>
            HRESULT
            Forward(
                _In_ Method Call,
                Args... Arguments)
            {
                auto Default = static_cast<Derived *>(this)->template Base<wuxap::IAutomationPeerOverrides>();
                return Default ? (Default.Get()->*Call)(Arguments...) : E_NOTIMPL;
            }
        };

        /* The control an element peer stands for */
        template <class Interface>
        rt::ComPtr<Interface>
        PeerOwner(
            _In_ const rt::ComPtr<wuxap::IFrameworkElementAutomationPeer> &Peer)
        {
            rt::ComPtr<wux::IUIElement> Owner;
            if (!Peer || FAILED(Peer->get_Owner(Owner.Put())) || !Owner)
                return nullptr;
            return Owner.TryAs<Interface>();
        }

        HRESULT
        ProviderFor(
            _In_ wuxap::IAutomationPeerProtected *Protected,
            _In_ IInspectable *Peer,
            _COM_Outptr_result_maybenull_ wuxapr::IIRawElementProviderSimple **Provider)
        {
            *Provider = nullptr;
            rt::ComPtr<wuxap::IAutomationPeer> Target;
            const HRESULT Status = Peer->QueryInterface(__uuidof(wuxap::IAutomationPeer), Target.PutVoid());
            return FAILED(Status) ? Status : Protected->ProviderFromPeer(Target.Get(), Provider);
        }

        HRESULT
        StringResult(
            _In_z_ PCWSTR Text,
            _Out_ HSTRING *Result)
        {
            if (!Result)
                return E_POINTER;
            return WindowsCreateString(Text, static_cast<UINT32>(wcslen(Text)), Result);
        }

        class PivotItemDataAutomationPeer;

        /* Tab of pages; it selects and scrolls through the Pivot */
        class PivotAutomationPeer final
            : public Composable<PivotAutomationPeer,
                                wuxap::IPivotAutomationPeer,
                                PeerOverrides<PivotAutomationPeer>,
                                wuxapr::ISelectionProvider,
                                wuxapr::IScrollProvider,
                                wuxap::IItemsControlAutomationPeerOverrides2>
        {
        public:
            explicit PivotAutomationPeer(
                _In_ wuxc::IPivot *Owner) noexcept : m_InitialOwner(Owner)
            {
            }

            static const wchar_t *ClassName() { return L"Windows.UI.Xaml.Automation.Peers.PivotAutomationPeer"; }

            HRESULT
            Initialize()
            {
                rt::ComPtr<wuxc::IItemsControl> Control;
                HRESULT Status = m_InitialOwner.As(Control);
                m_InitialOwner.Reset();
                if (FAILED(Status))
                    return Status;

                rt::ComPtr<wuxap::IItemsControlAutomationPeerFactory> Factory;
                Status = GetStatics(L"Windows.UI.Xaml.Automation.Peers.ItemsControlAutomationPeer", Factory);
                if (FAILED(Status))
                    return Status;

                rt::ComPtr<wuxap::IItemsControlAutomationPeer> Created;
                Status = Factory->CreateInstanceWithOwner(Control.Get(), Outer(), m_Base.Put(), Created.Put());
                return FAILED(Status) ? Status : (m_Base ? S_OK : E_UNEXPECTED);
            }

            STDMETHODIMP
            GetPatternCore(
                _In_ wuxap::PatternInterface Pattern,
                _Outptr_result_maybenull_ IInspectable **Result) override
            {
                if (!Result)
                    return E_POINTER;
                *Result = nullptr;
                if (Pattern == wuxap::PatternInterface_Selection || Pattern == wuxap::PatternInterface_Scroll)
                    return ReturnSelf(Result);
                return PeerOverrides::GetPatternCore(Pattern, Result);
            }

            STDMETHODIMP
            GetAutomationControlTypeCore(
                _Out_ wuxap::AutomationControlType *Result) override
            {
                if (!Result)
                    return E_POINTER;
                *Result = static_cast<wuxap::AutomationControlType>(18);
                return S_OK;
            }

            STDMETHODIMP GetClassNameCore(_Out_ HSTRING *Result) override { return StringResult(L"Pivot", Result); }

            STDMETHODIMP
            get_CanSelectMultiple(
                _Out_ boolean *Value) override
            {
                if (!Value)
                    return E_POINTER;
                *Value = FALSE;
                return S_OK;
            }

            STDMETHODIMP
            get_IsSelectionRequired(
                _Out_ boolean *Value) override
            {
                if (!Value)
                    return E_POINTER;
                *Value = TRUE;
                return S_OK;
            }

            STDMETHODIMP GetSelection(_Out_ UINT32 *Count, _Outptr_result_buffer_maybenull_(*Count) wuxapr::IIRawElementProviderSimple ***Result) override;

            STDMETHODIMP
            get_HorizontallyScrollable(
                _Out_ boolean *Value) override
            {
                if (!Value)
                    return E_POINTER;
                INT32 Count = 0;
                INT32 Index = 0;
                Position(&Count, &Index);
                *Value = Count > 1;
                return S_OK;
            }

            STDMETHODIMP
            get_HorizontalScrollPercent(
                _Out_ DOUBLE *Value) override
            {
                if (!Value)
                    return E_POINTER;
                INT32 Count = 0;
                INT32 Index = 0;
                Position(&Count, &Index);
                *Value = Count > 1 ? Index * 100.0 / (Count - 1) : -1.0;
                return S_OK;
            }

            STDMETHODIMP
            get_HorizontalViewSize(
                _Out_ DOUBLE *Value) override
            {
                if (!Value)
                    return E_POINTER;
                INT32 Count = 0;
                INT32 Index = 0;
                Position(&Count, &Index);
                *Value = Count > 0 ? 100.0 / Count : 100.0;
                return S_OK;
            }

            STDMETHODIMP
            get_VerticallyScrollable(
                _Out_ boolean *Value) override
            {
                if (!Value)
                    return E_POINTER;
                *Value = FALSE;
                return S_OK;
            }

            STDMETHODIMP
            get_VerticalScrollPercent(
                _Out_ DOUBLE *Value) override
            {
                if (!Value)
                    return E_POINTER;
                *Value = -1.0;
                return S_OK;
            }

            STDMETHODIMP
            get_VerticalViewSize(
                _Out_ DOUBLE *Value) override
            {
                if (!Value)
                    return E_POINTER;
                *Value = 100.0;
                return S_OK;
            }

            STDMETHODIMP
            Scroll(
                _In_ wuxa::ScrollAmount Horizontal,
                _In_ wuxa::ScrollAmount Vertical) override
            {
                UNREFERENCED_PARAMETER(Vertical);
                INT32 Count = 0;
                INT32 Index = 0;
                Position(&Count, &Index);
                if (Count <= 1)
                    return S_OK;

                if (Horizontal == wuxa::ScrollAmount_LargeIncrement || Horizontal == wuxa::ScrollAmount_SmallIncrement)
                    Index = WrapIndex(Index + 1, Count);
                else if (Horizontal == wuxa::ScrollAmount_LargeDecrement || Horizontal == wuxa::ScrollAmount_SmallDecrement)
                    Index = WrapIndex(Index - 1, Count);
                else
                    return S_OK;

                auto Owner = PeerOwner<wuxc::IPivot>(Base<wuxap::IFrameworkElementAutomationPeer>());
                return Owner ? Owner->put_SelectedIndex(Index) : E_FAIL;
            }

            STDMETHODIMP
            SetScrollPercent(
                _In_ DOUBLE Horizontal,
                _In_ DOUBLE Vertical) override
            {
                UNREFERENCED_PARAMETER(Vertical);
                INT32 Count = 0;
                INT32 Index = 0;
                Position(&Count, &Index);
                if (Count <= 1 || Horizontal < 0.0 || Horizontal > 100.0)
                    return S_OK;

                auto Owner = PeerOwner<wuxc::IPivot>(Base<wuxap::IFrameworkElementAutomationPeer>());
                const INT32 Target = static_cast<INT32>(std::lround(Horizontal * (Count - 1) / 100.0));
                return Owner ? Owner->put_SelectedIndex(Target) : E_FAIL;
            }

            STDMETHODIMP OnCreateItemAutomationPeer(_In_opt_ IInspectable *Item, _COM_Outptr_result_maybenull_ wuxap::IItemAutomationPeer **Result) override;

        private:
            void
            Position(
                _Out_ INT32 *Count,
                _Out_ INT32 *Index)
            {
                *Count = 0;
                *Index = 0;
                auto Owner = PeerOwner<wuxc::IPivot>(Base<wuxap::IFrameworkElementAutomationPeer>());
                auto Control = Owner ? Owner.TryAs<wuxc::IItemsControl>() : nullptr;
                rt::ComPtr<wfc::IVector<IInspectable *>> Items;
                UINT32 Size = 0;
                if (!Control || FAILED(ItemsVector(Control.Get(), Items)) || FAILED(Items->get_Size(&Size)))
                    return;
                *Count = static_cast<INT32>(Size);
                Owner->get_SelectedIndex(Index);
            }

            rt::ComPtr<wuxc::IPivot> m_InitialOwner;
        };

        /* Page of the Pivot as an element */
        class PivotItemAutomationPeer final
            : public Composable<PivotItemAutomationPeer, wuxap::IPivotItemAutomationPeer, PeerOverrides<PivotItemAutomationPeer>>
        {
        public:
            explicit PivotItemAutomationPeer(
                _In_ wuxc::IPivotItem *Owner) noexcept : m_InitialOwner(Owner)
            {
            }

            static const wchar_t *ClassName() { return L"Windows.UI.Xaml.Automation.Peers.PivotItemAutomationPeer"; }

            HRESULT
            Initialize()
            {
                rt::ComPtr<wux::IFrameworkElement> Element;
                HRESULT Status = m_InitialOwner.As(Element);
                m_InitialOwner.Reset();
                if (FAILED(Status))
                    return Status;

                rt::ComPtr<wuxap::IFrameworkElementAutomationPeerFactory> Factory;
                Status = GetStatics(L"Windows.UI.Xaml.Automation.Peers.FrameworkElementAutomationPeer", Factory);
                if (FAILED(Status))
                    return Status;

                rt::ComPtr<wuxap::IFrameworkElementAutomationPeer> Created;
                Status = Factory->CreateInstanceWithOwner(Element.Get(), Outer(), m_Base.Put(), Created.Put());
                return FAILED(Status) ? Status : (m_Base ? S_OK : E_UNEXPECTED);
            }

            STDMETHODIMP
            GetAutomationControlTypeCore(
                _Out_ wuxap::AutomationControlType *Result) override
            {
                if (!Result)
                    return E_POINTER;
                *Result = static_cast<wuxap::AutomationControlType>(19);
                return S_OK;
            }

            STDMETHODIMP GetClassNameCore(_Out_ HSTRING *Result) override { return StringResult(L"PivotItem", Result); }

        private:
            rt::ComPtr<wuxc::IPivotItem> m_InitialOwner;
        };

        /* Item of the Pivot as data; selecting it selects the page */
        class PivotItemDataAutomationPeer final
            : public Composable<PivotItemDataAutomationPeer,
                                wuxap::IPivotItemDataAutomationPeer,
                                PeerOverrides<PivotItemDataAutomationPeer>,
                                wuxapr::ISelectionItemProvider,
                                wuxapr::IScrollItemProvider>
        {
        public:
            PivotItemDataAutomationPeer(
                _In_opt_ IInspectable *Item,
                _In_ wuxap::IItemsControlAutomationPeer *Parent) noexcept : m_InitialItem(Item), m_InitialParent(Parent)
            {
            }

            static const wchar_t *ClassName() { return L"Windows.UI.Xaml.Automation.Peers.PivotItemDataAutomationPeer"; }

            HRESULT
            Initialize()
            {
                rt::ComPtr<wuxap::IItemAutomationPeerFactory> Factory;
                HRESULT Status = GetStatics(L"Windows.UI.Xaml.Automation.Peers.ItemAutomationPeer", Factory);
                if (FAILED(Status))
                    return Status;

                rt::ComPtr<wuxap::IItemAutomationPeer> Created;
                Status = Factory->CreateInstanceWithParentAndItem(m_InitialItem.Get(), m_InitialParent.Get(), Outer(), m_Base.Put(), Created.Put());
                m_InitialItem.Reset();
                m_InitialParent.Reset();
                return FAILED(Status) ? Status : (m_Base ? S_OK : E_UNEXPECTED);
            }

            STDMETHODIMP
            GetPatternCore(
                _In_ wuxap::PatternInterface Pattern,
                _Outptr_result_maybenull_ IInspectable **Result) override
            {
                if (!Result)
                    return E_POINTER;
                *Result = nullptr;
                if (Pattern == wuxap::PatternInterface_SelectionItem || Pattern == wuxap::PatternInterface_ScrollItem)
                    return ReturnSelf(Result);
                return PeerOverrides::GetPatternCore(Pattern, Result);
            }

            STDMETHODIMP
            get_IsSelected(
                _Out_ boolean *Value) override
            {
                if (!Value)
                    return E_POINTER;
                *Value = FALSE;

                rt::ComPtr<wuxc::IPivot> Owner;
                rt::ComPtr<IInspectable> Item;
                rt::ComPtr<IInspectable> Selected;
                HRESULT Status = Context(Owner, Item);
                if (SUCCEEDED(Status))
                    Status = Owner->get_SelectedItem(Selected.Put());
                if (SUCCEEDED(Status))
                    *Value = Selected && SameObject(Selected.Get(), Item.Get());
                return Status;
            }

            STDMETHODIMP
            get_SelectionContainer(
                _COM_Outptr_result_maybenull_ wuxapr::IIRawElementProviderSimple **Value) override
            {
                if (!Value)
                    return E_POINTER;
                *Value = nullptr;

                auto Peer = Base<wuxap::IItemAutomationPeer>();
                auto Protected = Base<wuxap::IAutomationPeerProtected>();
                rt::ComPtr<wuxap::IItemsControlAutomationPeer> Parent;
                if (!Peer || !Protected || FAILED(Peer->get_ItemsControlAutomationPeer(Parent.Put())) || !Parent)
                    return E_FAIL;
                return ProviderFor(Protected.Get(), Parent.Get(), Value);
            }

            STDMETHODIMP AddToSelection() override { return E_FAIL; }
            STDMETHODIMP RemoveFromSelection() override { return E_FAIL; }

            STDMETHODIMP
            Select() override
            {
                rt::ComPtr<wuxc::IPivot> Owner;
                rt::ComPtr<IInspectable> Item;
                HRESULT Status = Context(Owner, Item);
                if (FAILED(Status))
                    return Status;

                rt::ComPtr<wfc::IVector<IInspectable *>> Items;
                auto Control = Owner.TryAs<wuxc::IItemsControl>();
                if (!Control || FAILED(ItemsVector(Control.Get(), Items)))
                    return E_FAIL;

                UINT32 Index = 0;
                boolean Found = FALSE;
                Status = Items->IndexOf(Item.Get(), &Index, &Found);
                if (FAILED(Status) || !Found)
                    return FAILED(Status) ? Status : E_FAIL;
                return Owner->put_SelectedIndex(static_cast<INT32>(Index));
            }

            STDMETHODIMP ScrollIntoView() override { return Select(); }

        private:
            HRESULT
            Context(
                _Out_ rt::ComPtr<wuxc::IPivot> &Owner,
                _Out_ rt::ComPtr<IInspectable> &Item)
            {
                Owner.Reset();
                Item.Reset();
                auto Peer = Base<wuxap::IItemAutomationPeer>();
                rt::ComPtr<wuxap::IItemsControlAutomationPeer> Parent;
                if (!Peer || FAILED(Peer->get_Item(Item.Put())) || FAILED(Peer->get_ItemsControlAutomationPeer(Parent.Put())) || !Parent)
                    return E_FAIL;
                Owner = PeerOwner<wuxc::IPivot>(Parent.TryAs<wuxap::IFrameworkElementAutomationPeer>());
                return Owner ? S_OK : E_FAIL;
            }

            rt::ComPtr<IInspectable> m_InitialItem;
            rt::ComPtr<wuxap::IItemsControlAutomationPeer> m_InitialParent;
        };

        STDMETHODIMP
        PivotAutomationPeer::OnCreateItemAutomationPeer(
            _In_opt_ IInspectable *Item,
            _COM_Outptr_result_maybenull_ wuxap::IItemAutomationPeer **Result)
        {
            if (!Result)
                return E_POINTER;
            *Result = nullptr;

            rt::ComPtr<wuxap::IItemsControlAutomationPeer> Parent;
            HRESULT Status = Outer()->QueryInterface(__uuidof(wuxap::IItemsControlAutomationPeer), Parent.PutVoid());
            if (FAILED(Status))
                return Status;

            rt::ComPtr<wuxap::IPivotItemDataAutomationPeer> Peer;
            Status = PivotItemDataAutomationPeer::Create(nullptr, nullptr, Peer.Put(), Item, Parent.Get());
            if (FAILED(Status))
                return Status;
            return Peer->QueryInterface(__uuidof(wuxap::IItemAutomationPeer), reinterpret_cast<void **>(Result));
        }

        /* The selection is the peer of the selected item, as the items peer reports it */
        STDMETHODIMP
        PivotAutomationPeer::GetSelection(
            _Out_ UINT32 *Count,
            _Outptr_result_buffer_maybenull_(*Count) wuxapr::IIRawElementProviderSimple ***Result)
        {
            if (!Count || !Result)
                return E_POINTER;
            *Count = 0;
            *Result = nullptr;

            auto Owner = PeerOwner<wuxc::IPivot>(Base<wuxap::IFrameworkElementAutomationPeer>());
            auto Protected = Base<wuxap::IAutomationPeerProtected>();
            rt::ComPtr<IInspectable> Selected;
            if (!Owner || !Protected || FAILED(Owner->get_SelectedItem(Selected.Put())) || !Selected)
                return S_OK;

            rt::ComPtr<wuxap::IItemAutomationPeer> Peer;
            HRESULT Status = OnCreateItemAutomationPeer(Selected.Get(), Peer.Put());
            if (FAILED(Status) || !Peer)
                return Status;

            rt::ComPtr<wuxapr::IIRawElementProviderSimple> Provider;
            Status = ProviderFor(Protected.Get(), Peer.Get(), Provider.Put());
            if (FAILED(Status) || !Provider)
                return Status;

            auto List = static_cast<wuxapr::IIRawElementProviderSimple **>(CoTaskMemAlloc(sizeof(wuxapr::IIRawElementProviderSimple *)));
            if (!List)
                return E_OUTOFMEMORY;
            List[0] = Provider.Detach();
            *Count = 1;
            *Result = List;
            return S_OK;
        }

        STDMETHODIMP
        Pivot::OnCreateAutomationPeer(
            _COM_Outptr_result_maybenull_ wuxap::IAutomationPeer **Result)
        {
            if (!Result)
                return E_POINTER;
            *Result = nullptr;

            rt::ComPtr<wuxap::IPivotAutomationPeer> Peer;
            const HRESULT Status = PivotAutomationPeer::Create(nullptr, nullptr, Peer.Put(), Self<wuxc::IPivot>().Get());
            if (FAILED(Status))
                return Status;
            return Peer->QueryInterface(__uuidof(wuxap::IAutomationPeer), reinterpret_cast<void **>(Result));
        }

        STDMETHODIMP
        PivotItem::OnCreateAutomationPeer(
            _COM_Outptr_result_maybenull_ wuxap::IAutomationPeer **Result)
        {
            if (!Result)
                return E_POINTER;
            *Result = nullptr;

            rt::ComPtr<wuxap::IPivotItemAutomationPeer> Peer;
            const HRESULT Status = PivotItemAutomationPeer::Create(nullptr, nullptr, Peer.Put(), Self<wuxc::IPivotItem>().Get());
            if (FAILED(Status))
                return Status;
            return Peer->QueryInterface(__uuidof(wuxap::IAutomationPeer), reinterpret_cast<void **>(Result));
        }

        class PivotAutomationPeerFactory final
            : public rt::ActivationFactory<PivotAutomationPeerFactory, wuxap::IPivotAutomationPeerFactory>
        {
        public:
            static const wchar_t *ClassName() { return L"Windows.UI.Xaml.Automation.Peers.PivotAutomationPeer"; }

            STDMETHODIMP
            CreateInstanceWithOwner(
                _In_ wuxc::IPivot *Owner,
                _COM_Outptr_ wuxap::IPivotAutomationPeer **Value) override
            {
                if (!Owner)
                    return E_INVALIDARG;
                return PivotAutomationPeer::Create(nullptr, nullptr, Value, Owner);
            }
        };

        class PivotItemAutomationPeerFactory final
            : public rt::ActivationFactory<PivotItemAutomationPeerFactory, wuxap::IPivotItemAutomationPeerFactory>
        {
        public:
            static const wchar_t *ClassName() { return L"Windows.UI.Xaml.Automation.Peers.PivotItemAutomationPeer"; }

            STDMETHODIMP
            CreateInstanceWithOwner(
                _In_ wuxc::IPivotItem *Owner,
                _COM_Outptr_ wuxap::IPivotItemAutomationPeer **Value) override
            {
                if (!Owner)
                    return E_INVALIDARG;
                return PivotItemAutomationPeer::Create(nullptr, nullptr, Value, Owner);
            }
        };

        class PivotItemDataAutomationPeerFactory final
            : public rt::ActivationFactory<PivotItemDataAutomationPeerFactory, wuxap::IPivotItemDataAutomationPeerFactory>
        {
        public:
            static const wchar_t *ClassName() { return L"Windows.UI.Xaml.Automation.Peers.PivotItemDataAutomationPeer"; }

            STDMETHODIMP
            CreateInstanceWithParentAndItem(
                _In_opt_ IInspectable *Item,
                _In_ wuxap::IPivotAutomationPeer *Parent,
                _COM_Outptr_ wuxap::IPivotItemDataAutomationPeer **Value) override
            {
                if (!Value)
                    return E_POINTER;
                *Value = nullptr;

                rt::ComPtr<wuxap::IItemsControlAutomationPeer> ItemsPeer;
                const HRESULT Status = Parent ? Parent->QueryInterface(__uuidof(wuxap::IItemsControlAutomationPeer), ItemsPeer.PutVoid()) : E_INVALIDARG;
                if (FAILED(Status))
                    return Status;
                return PivotItemDataAutomationPeer::Create(nullptr, nullptr, Value, Item, ItemsPeer.Get());
            }
        };

        template <class Interface, class Created>
        HRESULT
        ActivateDefault(
            _COM_Outptr_ IInspectable **Instance)
        {
            if (!Instance)
                return E_POINTER;
            *Instance = nullptr;

            rt::ComPtr<Interface> Object;
            const HRESULT Status = Created::Create(nullptr, nullptr, Object.Put());
            if (FAILED(Status))
                return Status;
            return Object->QueryInterface(__uuidof(IInspectable), reinterpret_cast<void **>(Instance));
        }

        class PivotFactory final
            : public rt::ActivationFactory<PivotFactory, wuxc::IPivotFactory, wuxc::IPivotStatics, wuxc::IPivotStatics2, wuxc::IPivotStatics3>
        {
        public:
            static const wchar_t *ClassName() { return PivotClassName; }

            STDMETHODIMP
            ActivateInstance(
                _COM_Outptr_ IInspectable **Instance) override
            {
                return ActivateDefault<wuxc::IPivot, Pivot>(Instance);
            }

            STDMETHODIMP
            CreateInstance(
                _In_opt_ IInspectable *BaseInterface,
                _Outptr_opt_result_maybenull_ IInspectable **InnerInterface,
                _COM_Outptr_ wuxc::IPivot **Value) override
            {
                return Pivot::Create(BaseInterface, InnerInterface, Value);
            }

            STDMETHODIMP get_TitleProperty(_COM_Outptr_result_maybenull_ wux::IDependencyProperty **Value) override { return CopyProperty(TitleProperty, Value); }
            STDMETHODIMP get_TitleTemplateProperty(_COM_Outptr_result_maybenull_ wux::IDependencyProperty **Value) override { return CopyProperty(TitleTemplateProperty, Value); }
            STDMETHODIMP get_HeaderTemplateProperty(_COM_Outptr_result_maybenull_ wux::IDependencyProperty **Value) override { return CopyProperty(HeaderTemplateProperty, Value); }
            STDMETHODIMP get_SelectedIndexProperty(_COM_Outptr_result_maybenull_ wux::IDependencyProperty **Value) override { return CopyProperty(SelectedIndexProperty, Value); }
            STDMETHODIMP get_SelectedItemProperty(_COM_Outptr_result_maybenull_ wux::IDependencyProperty **Value) override { return CopyProperty(SelectedItemProperty, Value); }
            STDMETHODIMP get_IsLockedProperty(_COM_Outptr_result_maybenull_ wux::IDependencyProperty **Value) override { return CopyProperty(IsLockedProperty, Value); }
            STDMETHODIMP get_SlideInAnimationGroupProperty(_COM_Outptr_result_maybenull_ wux::IDependencyProperty **Value) override { return CopyProperty(SlideInAnimationGroupProperty, Value); }
            STDMETHODIMP get_LeftHeaderProperty(_COM_Outptr_result_maybenull_ wux::IDependencyProperty **Value) override { return CopyProperty(LeftHeaderProperty, Value); }
            STDMETHODIMP get_LeftHeaderTemplateProperty(_COM_Outptr_result_maybenull_ wux::IDependencyProperty **Value) override { return CopyProperty(LeftHeaderTemplateProperty, Value); }
            STDMETHODIMP get_RightHeaderProperty(_COM_Outptr_result_maybenull_ wux::IDependencyProperty **Value) override { return CopyProperty(RightHeaderProperty, Value); }
            STDMETHODIMP get_RightHeaderTemplateProperty(_COM_Outptr_result_maybenull_ wux::IDependencyProperty **Value) override { return CopyProperty(RightHeaderTemplateProperty, Value); }
            STDMETHODIMP get_HeaderFocusVisualPlacementProperty(_COM_Outptr_result_maybenull_ wux::IDependencyProperty **Value) override { return CopyProperty(HeaderFocusVisualPlacementProperty, Value); }
            STDMETHODIMP get_IsHeaderItemsCarouselEnabledProperty(_COM_Outptr_result_maybenull_ wux::IDependencyProperty **Value) override { return CopyProperty(IsHeaderItemsCarouselEnabledProperty, Value); }

            STDMETHODIMP
            GetSlideInAnimationGroup(
                _In_ wux::IFrameworkElement *Element,
                _Out_ wuxc::PivotSlideInAnimationGroup *Result) override
            {
                if (!Element || !Result)
                    return E_POINTER;
                *Result = wuxc::PivotSlideInAnimationGroup_Default;

                rt::ComPtr<IInspectable> Boxed;
                const HRESULT Status = GetPropertyValue(Element, SlideInAnimationGroupProperty.Get(), Boxed.Put());
                return FAILED(Status) ? Status : UnboxEnum(Boxed.Get(), Result);
            }

            STDMETHODIMP
            SetSlideInAnimationGroup(
                _In_ wux::IFrameworkElement *Element,
                _In_ wuxc::PivotSlideInAnimationGroup Value) override
            {
                if (!Element)
                    return E_POINTER;

                rt::ComPtr<IInspectable> Boxed;
                const HRESULT Status = BoxEnum(Value, Boxed.Put());
                return FAILED(Status) ? Status : SetPropertyValue(Element, SlideInAnimationGroupProperty.Get(), Boxed.Get());
            }
        };

        class PivotItemFactory final
            : public rt::ActivationFactory<PivotItemFactory, wuxc::IPivotItemFactory, wuxc::IPivotItemStatics>
        {
        public:
            static const wchar_t *ClassName() { return PivotItemClassName; }

            STDMETHODIMP
            ActivateInstance(
                _COM_Outptr_ IInspectable **Instance) override
            {
                return ActivateDefault<wuxc::IPivotItem, PivotItem>(Instance);
            }

            STDMETHODIMP
            CreateInstance(
                _In_opt_ IInspectable *BaseInterface,
                _Outptr_opt_result_maybenull_ IInspectable **InnerInterface,
                _COM_Outptr_ wuxc::IPivotItem **Value) override
            {
                return PivotItem::Create(BaseInterface, InnerInterface, Value);
            }

            STDMETHODIMP
            get_HeaderProperty(
                _COM_Outptr_result_maybenull_ wux::IDependencyProperty **Value) override
            {
                return CopyProperty(HeaderProperty, Value);
            }
        };

        class PivotItemEventArgsFactory final
            : public rt::ActivationFactory<PivotItemEventArgsFactory>
        {
        public:
            static const wchar_t *ClassName() { return ItemEventArgsClassName; }

            STDMETHODIMP
            ActivateInstance(
                _COM_Outptr_ IInspectable **Instance) override
            {
                if (!Instance)
                    return E_POINTER;
                *Instance = nullptr;

                auto Args = rt::Make<PivotItemEventArgs>();
                if (!Args)
                    return E_OUTOFMEMORY;
                return Args->QueryInterface(__uuidof(IInspectable), reinterpret_cast<void **>(Instance));
            }
        };

        class PivotHeaderItemFactory final
            : public rt::ActivationFactory<PivotHeaderItemFactory, wuxcp::IPivotHeaderItemFactory>
        {
        public:
            static const wchar_t *ClassName() { return HeaderItemClassName; }

            STDMETHODIMP
            ActivateInstance(
                _COM_Outptr_ IInspectable **Instance) override
            {
                return ActivateDefault<wuxcp::IPivotHeaderItem, PivotHeaderItem>(Instance);
            }

            STDMETHODIMP
            CreateInstance(
                _In_opt_ IInspectable *BaseInterface,
                _Outptr_opt_result_maybenull_ IInspectable **InnerInterface,
                _COM_Outptr_ wuxcp::IPivotHeaderItem **Value) override
            {
                return PivotHeaderItem::Create(BaseInterface, InnerInterface, Value);
            }
        };

        class PivotHeaderPanelFactory final
            : public rt::ActivationFactory<PivotHeaderPanelFactory>
        {
        public:
            static const wchar_t *ClassName() { return HeaderPanelClassName; }

            STDMETHODIMP
            ActivateInstance(
                _COM_Outptr_ IInspectable **Instance) override
            {
                return ActivateDefault<wuxcp::IPivotHeaderPanel, PivotHeaderPanel>(Instance);
            }
        };

        class PivotPanelFactory final
            : public rt::ActivationFactory<PivotPanelFactory>
        {
        public:
            static const wchar_t *ClassName() { return PanelClassName; }

            STDMETHODIMP
            ActivateInstance(
                _COM_Outptr_ IInspectable **Instance) override
            {
                return ActivateDefault<wuxcp::IPivotPanel, PivotPanel>(Instance);
            }
        };
    }

    /* The factories register the properties up front, so their getters never hand out null */
    HRESULT
    CreatePivotFactory(
        _COM_Outptr_ IActivationFactory **Factory)
    {
        *Factory = nullptr;
        const HRESULT Status = EnsurePivotProperties();
        return FAILED(Status) ? Status : rt::CreateFactory<PivotFactory>(Factory);
    }

    HRESULT
    CreatePivotItemFactory(
        _COM_Outptr_ IActivationFactory **Factory)
    {
        *Factory = nullptr;
        const HRESULT Status = EnsurePivotProperties();
        return FAILED(Status) ? Status : rt::CreateFactory<PivotItemFactory>(Factory);
    }

    HRESULT
    CreatePivotItemEventArgsFactory(
        _COM_Outptr_ IActivationFactory **Factory)
    {
        return rt::CreateFactory<PivotItemEventArgsFactory>(Factory);
    }

    HRESULT
    CreatePivotHeaderItemFactory(
        _COM_Outptr_ IActivationFactory **Factory)
    {
        return rt::CreateFactory<PivotHeaderItemFactory>(Factory);
    }

    HRESULT
    CreatePivotHeaderPanelFactory(
        _COM_Outptr_ IActivationFactory **Factory)
    {
        return rt::CreateFactory<PivotHeaderPanelFactory>(Factory);
    }

    HRESULT
    CreatePivotPanelFactory(
        _COM_Outptr_ IActivationFactory **Factory)
    {
        return rt::CreateFactory<PivotPanelFactory>(Factory);
    }


    HRESULT
    CreatePivotAutomationPeerFactory(
        _COM_Outptr_ IActivationFactory **Factory)
    {
        return rt::CreateFactory<PivotAutomationPeerFactory>(Factory);
    }

    HRESULT
    CreatePivotItemAutomationPeerFactory(
        _COM_Outptr_ IActivationFactory **Factory)
    {
        return rt::CreateFactory<PivotItemAutomationPeerFactory>(Factory);
    }

    HRESULT
    CreatePivotItemDataAutomationPeerFactory(
        _COM_Outptr_ IActivationFactory **Factory)
    {
        return rt::CreateFactory<PivotItemDataAutomationPeerFactory>(Factory);
    }
}
