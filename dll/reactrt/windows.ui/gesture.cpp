/*
 * PROJECT:     ReactOS Windows.UI
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.UI.Input.GestureRecognizer on top of the NInput interaction context
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.ui.hpp"

#include <cfloat>
#include <cmath>
#include <map>
#include <mutex>

/* The recognizer is already handling input on this thread */
#define GR_E_REENTERED ((HRESULT)0x80400001L)

/* The interaction context turned down a pointer it is not tracking */
#define GR_E_POINTER_REFUSED ((HRESULT)0x80400002L)

/* NInput's "no value" for a parameter */
#define GR_UNSET FLT_MAX

#define GR_AUTO_INERTIA_MS 15

/* Interactions and their configuration flags */
#define GR_ID_MANIPULATION 1
#define GR_ID_TAP 2
#define GR_ID_SECONDARY_TAP 3
#define GR_ID_HOLD 4
#define GR_ID_DRAG 5
#define GR_ID_CROSS_SLIDE 6
#define GR_INTERACTIONS 6

#define GR_MANIP_ON 0x1
#define GR_MANIP_TRANSLATE_X 0x2
#define GR_MANIP_TRANSLATE_Y 0x4
#define GR_MANIP_ROTATE 0x8
#define GR_MANIP_SCALE 0x10
#define GR_MANIP_TRANSLATE_INERTIA 0x20
#define GR_MANIP_ROTATE_INERTIA 0x40
#define GR_MANIP_SCALE_INERTIA 0x80
#define GR_MANIP_RAILS_X 0x100
#define GR_MANIP_RAILS_Y 0x200
#define GR_MANIP_EXACT 0x400
#define GR_MANIP_MULTI_FINGER_PAN 0x800

#define GR_TAP_ON 0x1
#define GR_TAP_DOUBLE 0x2
#define GR_TAP_MULTI_FINGER 0x4

#define GR_HOLD_ON 0x1
#define GR_HOLD_MOUSE 0x2
#define GR_HOLD_MULTI_FINGER 0x4

#define GR_CROSS_ON 0x1
#define GR_CROSS_HORIZONTAL 0x2
#define GR_CROSS_SELECT 0x4
#define GR_CROSS_SPEED_BUMP 0x8
#define GR_CROSS_REARRANGE 0x10
#define GR_CROSS_EXACT 0x20

/* Output flags */
#define GR_OUT_BEGIN 0x1
#define GR_OUT_END 0x2
#define GR_OUT_CANCEL 0x4
#define GR_OUT_INERTIA 0x8

#define GR_SLIDE_SELECT 0x1
#define GR_SLIDE_SPEED_BUMP 0x2
#define GR_SLIDE_REARRANGE 0x4

/* Context properties and parameters */
#define GR_PROP_UNITS 1
#define GR_PROP_FEEDBACK 2
#define GR_PROP_FILTER_POINTERS 3
#define GR_UNITS_HIMETRIC 0
#define GR_UNITS_SCREEN 1

#define GR_PARAM_MIN_CONTACTS 0
#define GR_PARAM_MAX_CONTACTS 1
#define GR_PARAM_HOLD_RADIUS 2
#define GR_PARAM_HOLD_DELAY 3

#define GR_INERTIA_TRANSLATE_DECEL 1
#define GR_INERTIA_TRANSLATE_DISPLACEMENT 2
#define GR_INERTIA_ROTATE_DECEL 3
#define GR_INERTIA_ROTATE_ANGLE 4
#define GR_INERTIA_EXPAND_DECEL 5
#define GR_INERTIA_EXPAND_EXPANSION 6

#define GR_WHEEL_CHAR_X 1
#define GR_WHEEL_CHAR_Y 2
#define GR_WHEEL_DELTA_SCALE 3
#define GR_WHEEL_DELTA_ROTATION 4
#define GR_WHEEL_PAGE_X 5
#define GR_WHEEL_PAGE_Y 6

#define GR_STATE_ACTIVE 0x1
#define GR_STATE_DOUBLE_TAP 2

/* Settings set while no gesture runs, applied when the next one starts */
#define GR_DIRTY_PIVOT_CENTER 0x1
#define GR_DIRTY_PIVOT_RADIUS 0x2
#define GR_DIRTY_TRANSLATE_DECEL 0x4
#define GR_DIRTY_ROTATE_DECEL 0x8
#define GR_DIRTY_EXPAND_DECEL 0x10
#define GR_DIRTY_TRANSLATE_DISPLACEMENT 0x20
#define GR_DIRTY_ROTATE_ANGLE 0x40
#define GR_DIRTY_EXPANSION 0x80
#define GR_DIRTY_CROSS_SLIDE 0x100
#define GR_DIRTY_HOLD_RADIUS 0x200

#define GR_WHEEL_DIRTY_CHAR 0x1
#define GR_WHEEL_DIRTY_SCALE 0x2
#define GR_WHEEL_DIRTY_ROTATION 0x4
#define GR_WHEEL_DIRTY_PAGE 0x8

/* Every GestureSettings flag */
#define GR_SETTINGS_ALL 0x1FFFF

#define GR_RADIANS_PER_DEGREE (6.2831855f / 360.0f)

/* Directions a length is measured along when it moves between DIPs and the context */
#define GR_AXIS_CROSS_SLIDE 0
#define GR_AXIS_MOTION 1
#define GR_AXIS_AVERAGE 2

namespace
{
    typedef void *HGR_CONTEXT;

    typedef struct _GR_CONFIGURATION
    {
        ULONG Interaction;
        ULONG Flags;
    } GR_CONFIGURATION;

    typedef struct _GR_CROSS_SLIDE_PARAMETER
    {
        ULONG Threshold;
        FLOAT Distance;
    } GR_CROSS_SLIDE_PARAMETER;

    typedef struct _GR_TRANSFORM
    {
        FLOAT TranslationX;
        FLOAT TranslationY;
        FLOAT Scale;
        FLOAT Expansion;
        FLOAT Rotation;
    } GR_TRANSFORM;

    typedef struct _GR_VELOCITY
    {
        FLOAT X;
        FLOAT Y;
        FLOAT Expansion;
        FLOAT Angular;
    } GR_VELOCITY;

    /* NInput's second output record */
    typedef struct _GR_OUTPUT
    {
        ULONG Interaction;
        ULONG Flags;
        ULONG InputType;
        UINT32 ContactCount;
        UINT32 CurrentContactCount;
        FLOAT X;
        FLOAT Y;
        union
        {
            struct
            {
                GR_TRANSFORM Delta;
                GR_TRANSFORM Cumulative;
                GR_VELOCITY Velocity;
                ULONG Rails;
            } Manipulation;
            struct
            {
                UINT32 Count;
            } Tap;
            struct
            {
                ULONG Flags;
            } CrossSlide;
        };
    } GR_OUTPUT;

    typedef void (CALLBACK *PFN_GR_OUTPUT)(void *Client, const GR_OUTPUT *Output);

    /* The typed packet BufferPointerPacketsInteractionContext2 takes, 0x98 bytes */
    struct GR_TOUCH_INFO
    {
        CW_POINTER_INFO Info;
        DWORD Flags;
        DWORD Mask;
        RECT Contact;
        RECT ContactRaw;
        UINT32 Orientation;
        UINT32 Pressure;
    };

    struct GR_PEN_INFO
    {
        CW_POINTER_INFO Info;
        DWORD Flags;
        DWORD Mask;
        UINT32 Pressure;
        UINT32 Rotation;
        INT32 TiltX;
        INT32 TiltY;
    };

    struct GR_POINTER_TYPE_INFO
    {
        DWORD Type;
        union
        {
            GR_TOUCH_INFO Touch;
            GR_PEN_INFO Pen;
        };
    };

    static_assert(sizeof(GR_POINTER_TYPE_INFO) == 0x98, "NInput reads 0x98 byte typed packets");

#define GR_PEN_BARREL 0x1
#define GR_PEN_INVERTED 0x2
#define GR_PEN_ERASER 0x4
#define GR_PEN_MASK_ALL 0xF
#define GR_TOUCH_MASK_ALL 0x7

    /* The NInput exports the recognizer drives, bound when the first recognizer is made */
    struct NINPUT_EXPORTS
    {
        HRESULT (WINAPI *Create)(HGR_CONTEXT *);
        HRESULT (WINAPI *Destroy)(HGR_CONTEXT);
        HRESULT (WINAPI *RegisterOutput2)(HGR_CONTEXT, PFN_GR_OUTPUT, void *);
        HRESULT (WINAPI *GetConfiguration)(HGR_CONTEXT, UINT32, GR_CONFIGURATION *);
        HRESULT (WINAPI *SetConfiguration)(HGR_CONTEXT, UINT32, const GR_CONFIGURATION *);
        HRESULT (WINAPI *GetProperty)(HGR_CONTEXT, ULONG, UINT32 *);
        HRESULT (WINAPI *SetProperty)(HGR_CONTEXT, ULONG, UINT32);
        HRESULT (WINAPI *SetInertia)(HGR_CONTEXT, ULONG, FLOAT);
        HRESULT (WINAPI *SetCrossSlide)(HGR_CONTEXT, UINT32, const GR_CROSS_SLIDE_PARAMETER *);
        HRESULT (WINAPI *SetPivot)(HGR_CONTEXT, FLOAT, FLOAT, FLOAT);
        HRESULT (WINAPI *SetTranslation)(HGR_CONTEXT, ULONG, FLOAT);
        HRESULT (WINAPI *SetHold)(HGR_CONTEXT, ULONG, FLOAT);
        HRESULT (WINAPI *SetTap)(HGR_CONTEXT, ULONG, FLOAT);
        HRESULT (WINAPI *GetWheel)(HGR_CONTEXT, ULONG, FLOAT *);
        HRESULT (WINAPI *SetWheel)(HGR_CONTEXT, ULONG, FLOAT);
        HRESULT (WINAPI *GetState)(HGR_CONTEXT, const CW_POINTER_INFO *, ULONG *);
        HRESULT (WINAPI *Buffer)(HGR_CONTEXT, UINT32, const CW_POINTER_INFO *);
        HRESULT (WINAPI *ProcessBuffered)(HGR_CONTEXT);
        HRESULT (WINAPI *ProcessInertia)(HGR_CONTEXT);
        HRESULT (WINAPI *Stop)(HGR_CONTEXT);
        HRESULT (WINAPI *Buffer2)(HGR_CONTEXT, UINT32, const GR_POINTER_TYPE_INFO *);
        HRESULT (WINAPI *ProcessInertiaWithTime)(HGR_CONTEXT, UINT64);
        HRESULT (WINAPI *StopWithTime)(HGR_CONTEXT, UINT64);
    };

    NINPUT_EXPORTS NInput;
    HRESULT NInputStatus = E_PENDING;
    std::once_flag NInputOnce;

    HRESULT
    BindNInput(VOID)
    {
        std::call_once(NInputOnce, []() {
            struct
            {
                void **Slot;
                const char *Name;
            } const Imports[] = {
                { reinterpret_cast<void **>(&NInput.Create), "CreateInteractionContext" },
                { reinterpret_cast<void **>(&NInput.Destroy), "DestroyInteractionContext" },
                { reinterpret_cast<void **>(&NInput.RegisterOutput2), "RegisterOutputCallbackInteractionContext2" },
                { reinterpret_cast<void **>(&NInput.GetConfiguration), "GetInteractionConfigurationInteractionContext" },
                { reinterpret_cast<void **>(&NInput.SetConfiguration), "SetInteractionConfigurationInteractionContext" },
                { reinterpret_cast<void **>(&NInput.GetProperty), "GetPropertyInteractionContext" },
                { reinterpret_cast<void **>(&NInput.SetProperty), "SetPropertyInteractionContext" },
                { reinterpret_cast<void **>(&NInput.SetInertia), "SetInertiaParameterInteractionContext" },
                { reinterpret_cast<void **>(&NInput.SetCrossSlide), "SetCrossSlideParametersInteractionContext" },
                { reinterpret_cast<void **>(&NInput.SetPivot), "SetPivotInteractionContext" },
                { reinterpret_cast<void **>(&NInput.SetTranslation), "SetTranslationParameterInteractionContext" },
                { reinterpret_cast<void **>(&NInput.SetHold), "SetHoldParameterInteractionContext" },
                { reinterpret_cast<void **>(&NInput.SetTap), "SetTapParameterInteractionContext" },
                { reinterpret_cast<void **>(&NInput.GetWheel), "GetMouseWheelParameterInteractionContext" },
                { reinterpret_cast<void **>(&NInput.SetWheel), "SetMouseWheelParameterInteractionContext" },
                { reinterpret_cast<void **>(&NInput.GetState), "GetStateInteractionContext" },
                { reinterpret_cast<void **>(&NInput.Buffer), "BufferPointerPacketsInteractionContext" },
                { reinterpret_cast<void **>(&NInput.ProcessBuffered), "ProcessBufferedPacketsInteractionContext" },
                { reinterpret_cast<void **>(&NInput.ProcessInertia), "ProcessInertiaInteractionContext" },
                { reinterpret_cast<void **>(&NInput.Stop), "StopInteractionContext" },
                { reinterpret_cast<void **>(&NInput.Buffer2), MAKEINTRESOURCEA(2508) },
                { reinterpret_cast<void **>(&NInput.ProcessInertiaWithTime), MAKEINTRESOURCEA(2501) },
                { reinterpret_cast<void **>(&NInput.StopWithTime), MAKEINTRESOURCEA(2502) },
            };

            HMODULE Module = LoadLibraryW(L"ninput.dll");
            if (!Module)
            {
                NInputStatus = HRESULT_FROM_WIN32(GetLastError());
                return;
            }
            for (const auto &Import : Imports)
            {
                *Import.Slot = reinterpret_cast<void *>(GetProcAddress(Module, Import.Name));
                if (!*Import.Slot)
                {
                    NInputStatus = HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
                    return;
                }
            }
            NInputStatus = S_OK;
        });
        return NInputStatus;
    }

    HRESULT
    Originate(
        _In_ HRESULT Status)
    {
        if (FAILED(Status))
            RoOriginateError(Status, nullptr);
        return Status;
    }

    const IID IID_GrNoMarshal = { 0xecc8691b, 0xc1db, 0x4dc0, { 0x85, 0x5e, 0x65, 0xf6, 0xc5, 0x51, 0xaf, 0x49 } };

    /* What every gesture event carries; each event class reads the part it reports */
    struct GESTURE_EVENT
    {
        wdi::PointerDeviceType DeviceType;
        wf::Point Position;
        UINT32 ContactCount;
        UINT32 CurrentContactCount;
        INT32 State;
        cwabi::CW_MANIPULATION_DELTA Delta;
        cwabi::CW_MANIPULATION_DELTA Cumulative;
        cwabi::CW_MANIPULATION_VELOCITIES Velocities;
    };

    constexpr wchar_t TappedName[] = L"Windows.UI.Input.TappedEventArgs";
    constexpr wchar_t RightTappedName[] = L"Windows.UI.Input.RightTappedEventArgs";
    constexpr wchar_t HoldingName[] = L"Windows.UI.Input.HoldingEventArgs";
    constexpr wchar_t DraggingName[] = L"Windows.UI.Input.DraggingEventArgs";
    constexpr wchar_t CrossSlidingName[] = L"Windows.UI.Input.CrossSlidingEventArgs";
    constexpr wchar_t StartedName[] = L"Windows.UI.Input.ManipulationStartedEventArgs";
    constexpr wchar_t UpdatedName[] = L"Windows.UI.Input.ManipulationUpdatedEventArgs";
    constexpr wchar_t InertiaName[] = L"Windows.UI.Input.ManipulationInertiaStartingEventArgs";
    constexpr wchar_t CompletedName[] = L"Windows.UI.Input.ManipulationCompletedEventArgs";

    /*
     * One event argument class per pair of interfaces. The getters cover every gesture event;
     * those an interface pair does not declare are simply never reached.
     */
    template <class Primary, class Secondary, const wchar_t *Name>
    class GestureArgs final : public rt::Object<GestureArgs<Primary, Secondary, Name>, Primary, Secondary>
    {
    public:
        static const wchar_t *ClassName() { return Name; }
        static bool Agile() noexcept { return false; }
        static constexpr ULONG WeakReferenceSlot = 1;

        explicit GestureArgs(
            _In_ const GESTURE_EVENT &Event) noexcept : m_Event(Event)
        {
        }

        HRESULT
        QueryExtra(
            REFIID Iid,
            void **Result)
        {
            if (!IsEqualIID(Iid, IID_GrNoMarshal))
                return E_NOINTERFACE;
            *Result = static_cast<Primary *>(this);
            this->AddRef();
            return S_OK;
        }

        STDMETHODIMP get_PointerDeviceType(wdi::PointerDeviceType *Value) { return Read(Value, m_Event.DeviceType); }
        STDMETHODIMP get_Position(wf::Point *Value) { return Read(Value, m_Event.Position); }
        STDMETHODIMP get_ContactCount(UINT32 *Value) { return Read(Value, m_Event.ContactCount); }
        STDMETHODIMP get_CurrentContactCount(UINT32 *Value) { return Read(Value, m_Event.CurrentContactCount); }
        STDMETHODIMP get_TapCount(UINT32 *Value) { return Read(Value, (UINT32)m_Event.State); }
        STDMETHODIMP get_HoldingState(INT32 *Value) { return Read(Value, m_Event.State); }
        STDMETHODIMP get_DraggingState(INT32 *Value) { return Read(Value, m_Event.State); }
        STDMETHODIMP get_CrossSlidingState(INT32 *Value) { return Read(Value, m_Event.State); }
        STDMETHODIMP get_Delta(cwabi::CW_MANIPULATION_DELTA *Value) { return Read(Value, m_Event.Delta); }
        STDMETHODIMP get_Cumulative(cwabi::CW_MANIPULATION_DELTA *Value) { return Read(Value, m_Event.Cumulative); }
        STDMETHODIMP get_Velocities(cwabi::CW_MANIPULATION_VELOCITIES *Value) { return Read(Value, m_Event.Velocities); }

    private:
        template <class T>
        static HRESULT
        Read(
            _Out_ T *Value,
            _In_ const T &Field)
        {
            if (!Value)
                return E_POINTER;
            *Value = Field;
            return S_OK;
        }

        const GESTURE_EVENT m_Event;
    };

    using TappedArgs = GestureArgs<cwabi::ITappedEventArgs, cwabi::ITappedEventArgs2, TappedName>;
    using RightTappedArgs = GestureArgs<cwabi::IRightTappedEventArgs, cwabi::IRightTappedEventArgs2, RightTappedName>;
    using HoldingArgs = GestureArgs<cwabi::IHoldingEventArgs, cwabi::IHoldingEventArgs2, HoldingName>;
    using DraggingArgs = GestureArgs<cwabi::IDraggingEventArgs, cwabi::IDraggingEventArgs2, DraggingName>;
    using CrossSlidingArgs = GestureArgs<cwabi::ICrossSlidingEventArgs, cwabi::ICrossSlidingEventArgs2, CrossSlidingName>;
    using StartedArgs = GestureArgs<cwabi::IManipulationStartedEventArgs, cwabi::IManipulationStartedEventArgs2, StartedName>;
    using UpdatedArgs = GestureArgs<cwabi::IManipulationUpdatedEventArgs, cwabi::IManipulationUpdatedEventArgs2, UpdatedName>;
    using InertiaArgs = GestureArgs<cwabi::IManipulationInertiaStartingEventArgs, cwabi::IManipulationInertiaStartingEventArgs2, InertiaName>;
    using CompletedArgs = GestureArgs<cwabi::IManipulationCompletedEventArgs, cwabi::IManipulationCompletedEventArgs2, CompletedName>;

    /* Wheel steps in DIPs and degrees; a changed value reaches NInput with the next wheel event */
    class MouseWheelParameters final : public rt::Object<MouseWheelParameters, cwabi::IMouseWheelParameters>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Input.MouseWheelParameters"; }
        static bool Agile() noexcept { return false; }

        MouseWheelParameters(
            _In_ wf::Point Char,
            _In_ FLOAT Scale,
            _In_ FLOAT Rotation,
            _In_ wf::Point Page) noexcept : m_Char(Char), m_Scale(Scale), m_Rotation(Rotation), m_Page(Page)
        {
        }

        HRESULT
        QueryExtra(
            REFIID Iid,
            void **Result)
        {
            if (!IsEqualIID(Iid, IID_GrNoMarshal))
                return E_NOINTERFACE;
            *Result = static_cast<cwabi::IMouseWheelParameters *>(this);
            AddRef();
            return S_OK;
        }

        STDMETHODIMP
        get_CharTranslation(
            wf::Point *Value) override
        {
            return Read(Value, m_Char);
        }

        STDMETHODIMP
        put_CharTranslation(
            wf::Point Value) override
        {
            return WriteStep(Value, m_Char, GR_WHEEL_DIRTY_CHAR);
        }

        STDMETHODIMP
        get_DeltaScale(
            FLOAT *Value) override
        {
            return Read(Value, m_Scale);
        }

        /* A wheel step has to grow the content, so the factor is above 1 */
        STDMETHODIMP
        put_DeltaScale(
            FLOAT Value) override
        {
            std::scoped_lock Lock(m_Lock);
            if (!(Value > 1.0f))
                return Originate(E_INVALIDARG);
            m_Scale = Value;
            m_Dirty |= GR_WHEEL_DIRTY_SCALE;
            return S_OK;
        }

        STDMETHODIMP
        get_DeltaRotationAngle(
            FLOAT *Value) override
        {
            return Read(Value, m_Rotation);
        }

        STDMETHODIMP
        put_DeltaRotationAngle(
            FLOAT Value) override
        {
            std::scoped_lock Lock(m_Lock);
            if (!(Value > 0.0f))
                return Originate(E_INVALIDARG);
            m_Rotation = Value;
            m_Dirty |= GR_WHEEL_DIRTY_ROTATION;
            return S_OK;
        }

        STDMETHODIMP
        get_PageTranslation(
            wf::Point *Value) override
        {
            return Read(Value, m_Page);
        }

        STDMETHODIMP
        put_PageTranslation(
            wf::Point Value) override
        {
            return WriteStep(Value, m_Page, GR_WHEEL_DIRTY_PAGE);
        }

        /* Hands out the changed values and forgets that they changed */
        ULONG
        TakeChanges(
            _Out_ wf::Point *Char,
            _Out_ FLOAT *Scale,
            _Out_ FLOAT *Rotation,
            _Out_ wf::Point *Page) noexcept
        {
            std::scoped_lock Lock(m_Lock);
            const ULONG Dirty = m_Dirty;

            *Char = m_Char;
            *Scale = m_Scale;
            *Rotation = m_Rotation;
            *Page = m_Page;
            m_Dirty = 0;
            return Dirty;
        }

    private:
        template <class T>
        HRESULT
        Read(
            _Out_ T *Value,
            _In_ const T &Field)
        {
            std::scoped_lock Lock(m_Lock);
            if (!Value)
                return E_POINTER;
            *Value = Field;
            return S_OK;
        }

        /* Steps move content forward, so both parts are positive */
        HRESULT
        WriteStep(
            _In_ wf::Point Value,
            _Out_ wf::Point &Field,
            _In_ ULONG Flag)
        {
            std::scoped_lock Lock(m_Lock);
            if (!(Value.X > 0.0f) || !(Value.Y > 0.0f))
                return Originate(E_INVALIDARG);
            Field = Value;
            m_Dirty |= Flag;
            return S_OK;
        }

        std::mutex m_Lock;
        wf::Point m_Char;
        FLOAT m_Scale;
        FLOAT m_Rotation;
        wf::Point m_Page;
        ULONG m_Dirty = 0;
    };

    class GestureRecognizer;

    /* Auto inertia timers of the process, each pointing back at its recognizer */
    std::mutex TimerLock;
    std::map<UINT_PTR, rt::ComPtr<IWeakReference>> Timers;

    struct ACTIVE_POINTER
    {
        UINT32 FrameId;
        bool Updated;
    };

    class GestureRecognizer final : public rt::Object<GestureRecognizer, cwabi::IGestureRecognizer, cwabi::IGestureRecognizer2>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Input.GestureRecognizer"; }
        static bool Agile() noexcept { return false; }
        static constexpr ULONG WeakReferenceSlot = 1;

        ~GestureRecognizer()
        {
            StopTimer();
            if (m_Context)
                NInput.Destroy(m_Context);
        }

        HRESULT
        Initialize(VOID)
        {
            HRESULT Status = Originate(NInput.Create(&m_Context));
            if (SUCCEEDED(Status))
                Status = Originate(NInput.RegisterOutput2(m_Context, OutputCallback, this));
            if (SUCCEEDED(Status))
                Status = Originate(NInput.SetProperty(m_Context, GR_PROP_FILTER_POINTERS, 0));
            if (SUCCEEDED(Status))
                Status = Originate(NInput.SetProperty(m_Context, GR_PROP_UNITS, GR_UNITS_SCREEN));
            return Status;
        }

        /* Switches the context between screen pixels and HIMETRIC; DIP values follow the choice */
        HRESULT
        SetMeasurementUnits(
            _In_ BOOL Himetric)
        {
            std::scoped_lock Lock(m_Lock);
            const HRESULT Status = NInput.SetProperty(m_Context, GR_PROP_UNITS, Himetric ? GR_UNITS_HIMETRIC : GR_UNITS_SCREEN);

            if (SUCCEEDED(Status))
                m_Himetric = Himetric != FALSE;
            return Status;
        }

        HRESULT
        QueryExtra(
            REFIID Iid,
            void **Result)
        {
            if (!IsEqualIID(Iid, IID_GrNoMarshal))
                return E_NOINTERFACE;
            *Result = static_cast<cwabi::IGestureRecognizer *>(this);
            AddRef();
            return S_OK;
        }

        /* IGestureRecognizer */
        STDMETHODIMP
        get_GestureSettings(
            UINT32 *Value) override
        {
            std::scoped_lock Lock(m_Lock);
            if (!Value)
                return E_POINTER;
            *Value = m_Settings;
            return S_OK;
        }

        STDMETHODIMP
        put_GestureSettings(
            UINT32 Value) override;

        STDMETHODIMP
        get_IsInertial(
            boolean *Value) override
        {
            std::scoped_lock Lock(m_Lock);
            if (!Value)
                return E_POINTER;
            *Value = m_Inertial;
            return S_OK;
        }

        STDMETHODIMP
        get_IsActive(
            boolean *Value) override
        {
            std::scoped_lock Lock(m_Lock);
            ULONG State = 0;

            if (!Value)
                return E_POINTER;
            const HRESULT Status = Originate(NInput.GetState(m_Context, nullptr, &State));
            if (SUCCEEDED(Status))
                *Value = (State & GR_STATE_ACTIVE) != 0;
            return Status;
        }

        STDMETHODIMP
        get_ShowGestureFeedback(
            boolean *Value) override
        {
            std::scoped_lock Lock(m_Lock);
            UINT32 Feedback = 0;

            if (!Value)
                return E_POINTER;
            const HRESULT Status = Originate(NInput.GetProperty(m_Context, GR_PROP_FEEDBACK, &Feedback));
            if (SUCCEEDED(Status))
                *Value = Feedback != 0;
            return Status;
        }

        STDMETHODIMP
        put_ShowGestureFeedback(
            boolean Value) override
        {
            std::scoped_lock Lock(m_Lock);
            return Originate(NInput.SetProperty(m_Context, GR_PROP_FEEDBACK, Value != FALSE));
        }

        STDMETHODIMP
        get_PivotCenter(
            wf::Point *Value) override
        {
            return Read(Value, m_PivotCenter);
        }

        STDMETHODIMP
        put_PivotCenter(
            wf::Point Value) override
        {
            std::scoped_lock Lock(m_Lock);
            m_Dirty &= ~GR_DIRTY_PIVOT_CENTER;
            if (MustCache())
            {
                m_PivotCenter = Value;
                m_Dirty |= GR_DIRTY_PIVOT_CENTER;
                return S_OK;
            }
            const HRESULT Status = ApplyPivot(Value, m_PivotRadius);
            if (SUCCEEDED(Status))
                m_PivotCenter = Value;
            return Status;
        }

        STDMETHODIMP
        get_PivotRadius(
            FLOAT *Value) override
        {
            return Read(Value, m_PivotRadius);
        }

        STDMETHODIMP
        put_PivotRadius(
            FLOAT Value) override
        {
            std::scoped_lock Lock(m_Lock);
            m_Dirty &= ~GR_DIRTY_PIVOT_RADIUS;
            if (MustCache())
            {
                m_PivotRadius = Value;
                m_Dirty |= GR_DIRTY_PIVOT_RADIUS;
                return S_OK;
            }
            const HRESULT Status = ApplyPivot(m_PivotCenter, Value);
            if (SUCCEEDED(Status))
                m_PivotRadius = Value;
            return Status;
        }

        STDMETHODIMP get_InertiaTranslationDeceleration(FLOAT *Value) override { return Read(Value, m_Inertia[0].Deceleration); }
        STDMETHODIMP get_InertiaRotationDeceleration(FLOAT *Value) override { return Read(Value, m_Inertia[1].Deceleration); }
        STDMETHODIMP get_InertiaExpansionDeceleration(FLOAT *Value) override { return Read(Value, m_Inertia[2].Deceleration); }
        STDMETHODIMP get_InertiaTranslationDisplacement(FLOAT *Value) override { return Read(Value, m_Inertia[0].Distance); }
        STDMETHODIMP get_InertiaRotationAngle(FLOAT *Value) override { return Read(Value, m_Inertia[1].Distance); }
        STDMETHODIMP get_InertiaExpansion(FLOAT *Value) override { return Read(Value, m_Inertia[2].Distance); }

        STDMETHODIMP put_InertiaTranslationDeceleration(FLOAT Value) override { return PutDeceleration(0, Value); }
        STDMETHODIMP put_InertiaRotationDeceleration(FLOAT Value) override { return PutDeceleration(1, Value); }
        STDMETHODIMP put_InertiaExpansionDeceleration(FLOAT Value) override { return PutDeceleration(2, Value); }
        STDMETHODIMP put_InertiaTranslationDisplacement(FLOAT Value) override { return PutDistance(0, Value); }
        STDMETHODIMP put_InertiaRotationAngle(FLOAT Value) override { return PutDistance(1, Value); }
        STDMETHODIMP put_InertiaExpansion(FLOAT Value) override { return PutDistance(2, Value); }

        STDMETHODIMP get_ManipulationExact(boolean *Value) override { return GetFlag(GR_ID_MANIPULATION, GR_MANIP_EXACT, Value); }
        STDMETHODIMP put_ManipulationExact(boolean Value) override { return PutFlag(GR_ID_MANIPULATION, GR_MANIP_EXACT, Value); }
        STDMETHODIMP get_CrossSlideHorizontally(boolean *Value) override { return GetFlag(GR_ID_CROSS_SLIDE, GR_CROSS_HORIZONTAL, Value); }
        STDMETHODIMP put_CrossSlideHorizontally(boolean Value) override { return PutFlag(GR_ID_CROSS_SLIDE, GR_CROSS_HORIZONTAL, Value); }
        STDMETHODIMP get_CrossSlideExact(boolean *Value) override { return GetFlag(GR_ID_CROSS_SLIDE, GR_CROSS_EXACT, Value); }
        STDMETHODIMP put_CrossSlideExact(boolean Value) override { return PutFlag(GR_ID_CROSS_SLIDE, GR_CROSS_EXACT, Value); }

        STDMETHODIMP
        get_CrossSlideThresholds(
            cwabi::CW_CROSS_SLIDE_THRESHOLDS *Value) override
        {
            return Read(Value, m_CrossSlide);
        }

        STDMETHODIMP
        put_CrossSlideThresholds(
            cwabi::CW_CROSS_SLIDE_THRESHOLDS Value) override;

        STDMETHODIMP
        get_AutoProcessInertia(
            boolean *Value) override
        {
            std::scoped_lock Lock(m_Lock);
            if (!Value)
                return E_POINTER;
            *Value = m_AutoInertia;
            return S_OK;
        }

        STDMETHODIMP
        put_AutoProcessInertia(
            boolean Value) override
        {
            std::scoped_lock Lock(m_Lock);
            m_AutoInertia = Value != FALSE;
            return S_OK;
        }

        STDMETHODIMP
        get_MouseWheelParameters(
            cwabi::IMouseWheelParameters **Value) override;

        STDMETHODIMP
        CanBeDoubleTap(
            wui::IPointerPoint *Value,
            boolean *Result) override;

        STDMETHODIMP ProcessDownEvent(wui::IPointerPoint *Value) override;
        STDMETHODIMP ProcessMoveEvents(wfc::IVector<wui::PointerPoint *> *Value) override;
        STDMETHODIMP ProcessUpEvent(wui::IPointerPoint *Value) override;

        STDMETHODIMP
        ProcessMouseWheelEvent(
            wui::IPointerPoint *Value,
            boolean IsShiftKeyDown,
            boolean IsControlKeyDown) override;

        STDMETHODIMP
        ProcessInertia() override
        {
            std::scoped_lock Lock(m_Lock);
            LARGE_INTEGER Now;

            QueryPerformanceCounter(&Now);
            m_LastTime = CwMicroseconds(Now.QuadPart);
            HRESULT Status = Originate(NInput.ProcessInertiaWithTime(m_Context, m_LastTime));
            FinishCallbacks(&Status);
            return Status;
        }

        STDMETHODIMP
        CompleteGesture() override
        {
            std::scoped_lock Lock(m_Lock);
            HRESULT Status = Stop();
            if (Status == GR_E_REENTERED)
            {
                m_CompletePending = true;
                Status = S_OK;
            }
            return Status;
        }

        STDMETHODIMP add_Tapped(cwabi::ITappedHandler *Handler, EventRegistrationToken *Token) override { return m_Tapped.Add(Handler, Token); }
        STDMETHODIMP remove_Tapped(EventRegistrationToken Token) override { return m_Tapped.Remove(Token); }
        STDMETHODIMP add_RightTapped(cwabi::IRightTappedHandler *Handler, EventRegistrationToken *Token) override { return m_RightTapped.Add(Handler, Token); }
        STDMETHODIMP remove_RightTapped(EventRegistrationToken Token) override { return m_RightTapped.Remove(Token); }
        STDMETHODIMP add_Holding(cwabi::IHoldingHandler *Handler, EventRegistrationToken *Token) override { return m_Holding.Add(Handler, Token); }
        STDMETHODIMP remove_Holding(EventRegistrationToken Token) override { return m_Holding.Remove(Token); }
        STDMETHODIMP add_Dragging(cwabi::IDraggingHandler *Handler, EventRegistrationToken *Token) override { return m_Dragging.Add(Handler, Token); }
        STDMETHODIMP remove_Dragging(EventRegistrationToken Token) override { return m_Dragging.Remove(Token); }
        STDMETHODIMP add_ManipulationStarted(cwabi::IManipulationStartedHandler *Handler, EventRegistrationToken *Token) override { return m_Started.Add(Handler, Token); }
        STDMETHODIMP remove_ManipulationStarted(EventRegistrationToken Token) override { return m_Started.Remove(Token); }
        STDMETHODIMP add_ManipulationUpdated(cwabi::IManipulationUpdatedHandler *Handler, EventRegistrationToken *Token) override { return m_Updated.Add(Handler, Token); }
        STDMETHODIMP remove_ManipulationUpdated(EventRegistrationToken Token) override { return m_Updated.Remove(Token); }
        STDMETHODIMP add_ManipulationInertiaStarting(cwabi::IManipulationInertiaStartingHandler *Handler, EventRegistrationToken *Token) override { return m_InertiaStarting.Add(Handler, Token); }
        STDMETHODIMP remove_ManipulationInertiaStarting(EventRegistrationToken Token) override { return m_InertiaStarting.Remove(Token); }
        STDMETHODIMP add_ManipulationCompleted(cwabi::IManipulationCompletedHandler *Handler, EventRegistrationToken *Token) override { return m_Completed.Add(Handler, Token); }
        STDMETHODIMP remove_ManipulationCompleted(EventRegistrationToken Token) override { return m_Completed.Remove(Token); }
        STDMETHODIMP add_CrossSliding(cwabi::ICrossSlidingHandler *Handler, EventRegistrationToken *Token) override { return m_CrossSliding.Add(Handler, Token); }
        STDMETHODIMP remove_CrossSliding(EventRegistrationToken Token) override { return m_CrossSliding.Remove(Token); }

        /* IGestureRecognizer2 */
        STDMETHODIMP get_TapMinContactCount(UINT32 *Value) override { return Read(Value, m_TapContacts[0]); }
        STDMETHODIMP get_TapMaxContactCount(UINT32 *Value) override { return Read(Value, m_TapContacts[1]); }
        STDMETHODIMP get_HoldMinContactCount(UINT32 *Value) override { return Read(Value, m_HoldContacts[0]); }
        STDMETHODIMP get_HoldMaxContactCount(UINT32 *Value) override { return Read(Value, m_HoldContacts[1]); }
        STDMETHODIMP get_TranslationMinContactCount(UINT32 *Value) override { return Read(Value, m_TranslationContacts[0]); }
        STDMETHODIMP get_TranslationMaxContactCount(UINT32 *Value) override { return Read(Value, m_TranslationContacts[1]); }
        STDMETHODIMP get_HoldRadius(FLOAT *Value) override { return Read(Value, m_HoldRadius); }
        STDMETHODIMP get_HoldStartDelay(wf::TimeSpan *Value) override { return Read(Value, m_HoldDelay); }

        STDMETHODIMP put_TapMinContactCount(UINT32 Value) override { return PutContacts(m_TapContacts, false, Value, NInput.SetTap); }
        STDMETHODIMP put_TapMaxContactCount(UINT32 Value) override { return PutContacts(m_TapContacts, true, Value, NInput.SetTap); }
        STDMETHODIMP put_HoldMinContactCount(UINT32 Value) override { return PutContacts(m_HoldContacts, false, Value, NInput.SetHold); }
        STDMETHODIMP put_HoldMaxContactCount(UINT32 Value) override { return PutContacts(m_HoldContacts, true, Value, NInput.SetHold); }
        STDMETHODIMP put_TranslationMinContactCount(UINT32 Value) override { return PutContacts(m_TranslationContacts, false, Value, NInput.SetTranslation); }
        STDMETHODIMP put_TranslationMaxContactCount(UINT32 Value) override { return PutContacts(m_TranslationContacts, true, Value, NInput.SetTranslation); }

        /* The radius is in DIPs and stays within 20 of them */
        STDMETHODIMP
        put_HoldRadius(
            FLOAT Value) override
        {
            std::scoped_lock Lock(m_Lock);
            if (Value < 0.0f || Value > 20.0f)
                return Originate(E_INVALIDARG);
            m_Dirty &= ~GR_DIRTY_HOLD_RADIUS;
            if (MustCache())
            {
                m_HoldRadius = Value;
                m_Dirty |= GR_DIRTY_HOLD_RADIUS;
                return S_OK;
            }
            FLOAT Radius = 0.0f;
            HRESULT Status = MapLength(true, Value, GR_AXIS_AVERAGE, &Radius);
            if (SUCCEEDED(Status))
                Status = Originate(NInput.SetHold(m_Context, GR_PARAM_HOLD_RADIUS, Radius));
            if (SUCCEEDED(Status))
                m_HoldRadius = Value;
            return Status;
        }

        /* Up to ten seconds, handed to NInput in milliseconds */
        STDMETHODIMP
        put_HoldStartDelay(
            wf::TimeSpan Value) override
        {
            std::scoped_lock Lock(m_Lock);
            const UINT64 Milliseconds = (UINT64)Value.Duration / 10000;

            if (Milliseconds > 10000)
                return Originate(E_INVALIDARG);
            const HRESULT Status = Originate(NInput.SetHold(m_Context, GR_PARAM_HOLD_DELAY, (FLOAT)Milliseconds));
            if (SUCCEEDED(Status))
                m_HoldDelay = Value;
            return Status;
        }

        /* Auto inertia tick, on the thread that started the timer */
        static void CALLBACK
        InertiaTimer(
            _In_ HWND Window,
            _In_ UINT Message,
            _In_ UINT_PTR Id,
            _In_ DWORD Time)
        {
            rt::ComPtr<IWeakReference> Weak;
            rt::ComPtr<cwabi::IGestureRecognizer> Strong;

            UNREFERENCED_PARAMETER(Window);
            UNREFERENCED_PARAMETER(Message);
            UNREFERENCED_PARAMETER(Time);

            {
                std::scoped_lock Lock(TimerLock);
                auto Where = Timers.find(Id);
                if (Where != Timers.end())
                    Weak = Where->second;
            }
            if (Weak && SUCCEEDED(Weak->Resolve(__uuidof(cwabi::IGestureRecognizer), reinterpret_cast<IInspectable **>(Strong.Put()))) && Strong)
                Strong->ProcessInertia();
        }

    private:
        struct INERTIA_SETTING
        {
            FLOAT Deceleration;
            FLOAT Distance;
        };

        static void CALLBACK
        OutputCallback(
            _In_opt_ void *Client,
            _In_ const GR_OUTPUT *Output)
        {
            if (Client)
                static_cast<GestureRecognizer *>(Client)->OnOutput(*Output);
        }

        template <class T>
        HRESULT
        Read(
            _Out_ T *Value,
            _In_ const T &Field)
        {
            std::scoped_lock Lock(m_Lock);
            if (!Value)
                return E_POINTER;
            *Value = Field;
            return S_OK;
        }

        /* Settings wait for a gesture when nothing tells how DIPs map to the context */
        bool MustCache() const noexcept { return !m_InGesture && !m_Current; }

        /* HIMETRIC ignores every transform: 2540 of them make an inch of 96 DIPs */
        static FLOAT
        HimetricToDips(
            _In_ FLOAT Value) noexcept
        {
            return Value * 96.0f / 2540.0f;
        }

        static FLOAT
        DipsToHimetric(
            _In_ FLOAT Value) noexcept
        {
            return Value / 96.0f * 2540.0f;
        }

        static FLOAT
        Degrees(
            _In_ FLOAT Radians) noexcept
        {
            return Radians / GR_RADIANS_PER_DEGREE;
        }

        /* Context pixels to DIPs, then through the gesture's transform */
        HRESULT
        PointToDips(
            _In_ wf::Point Point,
            _Out_ wf::Point *Result) const noexcept
        {
            if (m_Himetric)
            {
                *Result = { HimetricToDips(Point.X), HimetricToDips(Point.Y) };
                return S_OK;
            }
            *Result = { Point.X / m_Scale, Point.Y / m_Scale };
            if (!m_Transform)
                return S_OK;
            return CwTransformPoint(m_Transform.Get(), *Result, Result);
        }

        /* Back through the inverse transform, then into context pixels; an unmapped point goes on as is */
        HRESULT
        PointToContext(
            _In_ wf::Point Point,
            _Out_ wf::Point *Result) const noexcept
        {
            rt::ComPtr<wui::IPointerPointTransform> Inverse;
            HRESULT Status = S_OK;

            if (m_Himetric)
            {
                *Result = { DipsToHimetric(Point.X), DipsToHimetric(Point.Y) };
                return S_OK;
            }
            if (m_Transform)
            {
                Status = m_Transform.Get()->get_Inverse(Inverse.Put());
                if (SUCCEEDED(Status))
                    Status = Inverse ? CwTransformPoint(Inverse.Get(), Point, &Point) : CW_E_TRANSFORM_FAILED;
            }
            *Result = { Point.X * m_Scale, Point.Y * m_Scale };
            return Status;
        }

        HRESULT
        MapPoint(
            _In_ bool ToContext,
            _In_ wf::Point Point,
            _Out_ wf::Point *Result) const noexcept
        {
            return ToContext ? PointToContext(Point, Result) : PointToDips(Point, Result);
        }

        /* A vector maps as its tip less the mapped origin */
        HRESULT
        MapVector(
            _In_ bool ToContext,
            _In_ wf::Point Vector,
            _Out_ wf::Point *Result) const noexcept
        {
            wf::Point Origin = {}, Tip = {};

            HRESULT Status = MapPoint(ToContext, { 0.0f, 0.0f }, &Origin);
            const HRESULT TipStatus = MapPoint(ToContext, Vector, &Tip);
            if (SUCCEEDED(Status))
                Status = TipStatus;
            *Result = { Tip.X - Origin.X, Tip.Y - Origin.Y };
            return Status;
        }

        /* A signed length laid along a unit direction and measured again after mapping */
        HRESULT
        MapLengthAlong(
            _In_ bool ToContext,
            _In_ FLOAT Length,
            _In_ wf::Point Direction,
            _Out_ FLOAT *Result) const noexcept
        {
            wf::Point Mapped = {};

            const HRESULT Status = MapVector(ToContext, { Direction.X * Length, Direction.Y * Length }, &Mapped);
            *Result = sqrtf(Mapped.X * Mapped.X + Mapped.Y * Mapped.Y) * (Length < 0.0f ? -1.0f : 1.0f);
            return Status;
        }

        /*
         * Cross slide lengths run along the slide axis and inertia distances along the motion
         * that started inertia. Anything else, or no motion, takes the mean of both axes.
         */
        HRESULT
        MapLength(
            _In_ bool ToContext,
            _In_ FLOAT Length,
            _In_ ULONG Axis,
            _Out_ FLOAT *Result)
        {
            FLOAT Vertical = 0.0f;

            if (m_Himetric)
            {
                *Result = ToContext ? DipsToHimetric(Length) : HimetricToDips(Length);
                return S_OK;
            }
            if (Axis == GR_AXIS_CROSS_SLIDE)
            {
                boolean Horizontal = FALSE;
                if (SUCCEEDED(get_CrossSlideHorizontally(&Horizontal)) && Horizontal)
                    return MapLengthAlong(ToContext, Length, { 1.0f, 0.0f }, Result);
                return MapLengthAlong(ToContext, Length, { 0.0f, 1.0f }, Result);
            }
            if (Axis == GR_AXIS_MOTION)
            {
                const FLOAT Speed = sqrtf(m_Motion.X * m_Motion.X + m_Motion.Y * m_Motion.Y);
                if (Speed > 0.0f)
                    return MapLengthAlong(ToContext, Length, { m_Motion.X / Speed, m_Motion.Y / Speed }, Result);
            }
            HRESULT Status = MapLengthAlong(ToContext, Length, { 1.0f, 0.0f }, Result);
            const HRESULT VerticalStatus = MapLengthAlong(ToContext, Length, { 0.0f, 1.0f }, &Vertical);
            if (SUCCEEDED(Status))
                Status = VerticalStatus;
            *Result = (*Result + Vertical) * 0.5f;
            return Status;
        }

        /* Keeps the first failure a callback ran into */
        void
        RecordStatus(
            _In_ HRESULT Status) noexcept
        {
            if (SUCCEEDED(m_CallbackStatus))
                m_CallbackStatus = Status;
        }

        /*
         * Mapping follows the point being processed. The IPointerPointTransform is only taken
         * when asked, so a gesture keeps the one its first output came with.
         */
        void
        RefreshTransform(
            _In_ bool WithTransform) noexcept
        {
            CW_POINTER_SAMPLE Sample;
            rt::ComPtr<wui::IPointerPointTransform> Transform;

            if (!m_Current || FAILED(CwPointerPointSample(m_Current.Get(), &Sample)))
                return;
            if (WithTransform)
            {
                if (FAILED(CwPointerPointTransform(m_Current.Get(), Transform.Put())))
                    return;
                m_Transform = std::move(Transform);
            }
            if (Sample.Scale > 0.0f)
                m_Scale = Sample.Scale;
        }

        void
        ClearTransform() noexcept
        {
            m_Transform.Reset();
            m_Scale = 1.0f;
        }

        HRESULT
        ApplyPivot(
            _In_ wf::Point Center,
            _In_ FLOAT Radius)
        {
            wf::Point Pivot = {};
            FLOAT Size = 0.0f;

            HRESULT Status = PointToContext(Center, &Pivot);
            if (SUCCEEDED(Status))
                Status = MapLength(true, Radius, GR_AXIS_AVERAGE, &Size);
            if (FAILED(Status))
                return Status;
            return Originate(NInput.SetPivot(m_Context, Pivot.X, Pivot.Y, Size));
        }

        HRESULT
        GetFlag(
            _In_ ULONG Interaction,
            _In_ ULONG Flag,
            _Out_ boolean *Value)
        {
            std::scoped_lock Lock(m_Lock);
            GR_CONFIGURATION Configuration = { Interaction, 0 };

            if (!Value)
                return E_POINTER;
            const HRESULT Status = Originate(NInput.GetConfiguration(m_Context, 1, &Configuration));
            if (SUCCEEDED(Status))
                *Value = (Configuration.Flags & Flag) != 0;
            return Status;
        }

        HRESULT
        PutFlag(
            _In_ ULONG Interaction,
            _In_ ULONG Flag,
            _In_ boolean Value)
        {
            std::scoped_lock Lock(m_Lock);
            GR_CONFIGURATION Configuration = { Interaction, 0 };

            HRESULT Status = Originate(NInput.GetConfiguration(m_Context, 1, &Configuration));
            if (FAILED(Status))
                return Status;
            Configuration.Flags = Value ? (Configuration.Flags | Flag) : (Configuration.Flags & ~Flag);
            return Originate(NInput.SetConfiguration(m_Context, 1, &Configuration));
        }

        /* The minimum is at least 1 and neither bound may cross the other once both are set */
        HRESULT
        PutContacts(
            _Inout_ UINT32 *Bounds,
            _In_ bool Maximum,
            _In_ UINT32 Value,
            _In_ HRESULT (WINAPI *Set)(HGR_CONTEXT, ULONG, FLOAT))
        {
            std::scoped_lock Lock(m_Lock);
            const UINT32 Other = Bounds[Maximum ? 0 : 1];

            if (Maximum ? (Other && Value < Other) : (!Value || (Other && Value > Other)))
                return Originate(E_INVALIDARG);
            const HRESULT Status = Originate(Set(m_Context, Maximum ? GR_PARAM_MAX_CONTACTS : GR_PARAM_MIN_CONTACTS, (FLOAT)Value));
            if (SUCCEEDED(Status))
                Bounds[Maximum ? 1 : 0] = Value;
            return Status;
        }

        /* Rotation is set in degrees and given to NInput in radians; the rest map like DIP lengths */
        HRESULT
        InertiaValue(
            _In_ ULONG Kind,
            _In_ FLOAT Value,
            _Out_ FLOAT *Result)
        {
            *Result = GR_UNSET;
            if (Value == 0.0f)
                return S_OK;
            if (Kind == 1)
            {
                *Result = Value * GR_RADIANS_PER_DEGREE;
                return S_OK;
            }
            return MapLength(true, Value, Kind == 0 ? GR_AXIS_MOTION : GR_AXIS_AVERAGE, Result);
        }

        HRESULT
        ApplyDeceleration(
            _In_ ULONG Kind,
            _In_ FLOAT Value)
        {
            FLOAT Converted;

            /* A set distance wins over the deceleration */
            if (m_Inertia[Kind].Distance != 0.0f)
                return S_OK;
            const HRESULT Status = InertiaValue(Kind, Value, &Converted);
            if (FAILED(Status))
                return Status;
            return Originate(NInput.SetInertia(m_Context, GR_INERTIA_TRANSLATE_DECEL + Kind * 2, Converted));
        }

        HRESULT
        ApplyDistance(
            _In_ ULONG Kind,
            _In_ FLOAT Value)
        {
            const ULONG Deceleration = GR_INERTIA_TRANSLATE_DECEL + Kind * 2;
            const FLOAT Current = m_Inertia[Kind].Deceleration;
            FLOAT Converted;
            HRESULT Status;

            if (Current != 0.0f && Value != 0.0f)
            {
                Status = Originate(NInput.SetInertia(m_Context, Deceleration, GR_UNSET));
                if (FAILED(Status))
                    return Status;
            }
            Status = InertiaValue(Kind, Value, &Converted);
            if (SUCCEEDED(Status))
                Status = Originate(NInput.SetInertia(m_Context, Deceleration + 1, Converted));
            if (SUCCEEDED(Status) && Current != 0.0f && Value == 0.0f)
            {
                Status = InertiaValue(Kind, Current, &Converted);
                if (SUCCEEDED(Status))
                    Status = Originate(NInput.SetInertia(m_Context, Deceleration, Converted));
            }
            return Status;
        }

        HRESULT
        PutDeceleration(
            _In_ ULONG Kind,
            _In_ FLOAT Value)
        {
            std::scoped_lock Lock(m_Lock);
            const ULONG Flag = GR_DIRTY_TRANSLATE_DECEL << Kind;

            m_Dirty &= ~Flag;
            if (!m_Inertial)
            {
                m_Inertia[Kind].Deceleration = Value;
                m_Dirty |= Flag;
                return S_OK;
            }
            const HRESULT Status = ApplyDeceleration(Kind, Value);
            if (SUCCEEDED(Status))
                m_Inertia[Kind].Deceleration = Value;
            return Status;
        }

        HRESULT
        PutDistance(
            _In_ ULONG Kind,
            _In_ FLOAT Value)
        {
            std::scoped_lock Lock(m_Lock);
            const ULONG Flag = GR_DIRTY_TRANSLATE_DISPLACEMENT << Kind;

            m_Dirty &= ~Flag;
            if (!m_Inertial)
            {
                m_Inertia[Kind].Distance = Value;
                m_Dirty |= Flag;
                return S_OK;
            }
            const HRESULT Status = ApplyDistance(Kind, Value);
            if (SUCCEEDED(Status))
                m_Inertia[Kind].Distance = Value;
            return Status;
        }

        HRESULT
        ApplyCrossSlide(
            _In_ const cwabi::CW_CROSS_SLIDE_THRESHOLDS &Thresholds)
        {
            const FLOAT Values[] = { Thresholds.SelectionStart, Thresholds.SpeedBumpStart, Thresholds.SpeedBumpEnd, Thresholds.RearrangeStart };
            GR_CROSS_SLIDE_PARAMETER Parameters[4];
            UINT32 Count = 0;

            for (ULONG Index = 0; Index < 4; Index++)
            {
                if (Values[Index] == 0.0f)
                    continue;
                Parameters[Count].Threshold = Index;
                const HRESULT Status = MapLength(true, Values[Index], GR_AXIS_CROSS_SLIDE, &Parameters[Count].Distance);
                if (FAILED(Status))
                    return Status;
                Count++;
            }
            return Originate(NInput.SetCrossSlide(m_Context, Count, Parameters));
        }

        /* Settings made outside a gesture reach NInput as the first pointer goes down */
        void
        CommitDirtySettings() noexcept
        {
            if (m_Dirty & GR_DIRTY_PIVOT_CENTER)
                put_PivotCenter(m_PivotCenter);
            if (m_Dirty & GR_DIRTY_PIVOT_RADIUS)
                put_PivotRadius(m_PivotRadius);
            if (m_Dirty & GR_DIRTY_CROSS_SLIDE)
                put_CrossSlideThresholds(m_CrossSlide);
            if (m_Dirty & GR_DIRTY_HOLD_RADIUS)
                put_HoldRadius(m_HoldRadius);
        }

        void
        CommitDirtyInertia() noexcept
        {
            for (ULONG Kind = 0; Kind < 3; Kind++)
            {
                if (m_Dirty & (GR_DIRTY_TRANSLATE_DECEL << Kind))
                    PutDeceleration(Kind, m_Inertia[Kind].Deceleration);
            }
            for (ULONG Kind = 0; Kind < 3; Kind++)
            {
                if (m_Dirty & (GR_DIRTY_TRANSLATE_DISPLACEMENT << Kind))
                    PutDistance(Kind, m_Inertia[Kind].Distance);
            }
        }

        void
        CommitWheelSettings() noexcept
        {
            wf::Point Char, Page;
            FLOAT Scale, Rotation;

            if (!m_Wheel)
                return;
            const ULONG Dirty = m_Wheel->TakeChanges(&Char, &Scale, &Rotation, &Page);
            if ((Dirty & GR_WHEEL_DIRTY_CHAR) && SUCCEEDED(MapVector(true, Char, &Char)))
            {
                NInput.SetWheel(m_Context, GR_WHEEL_CHAR_X, Char.X);
                NInput.SetWheel(m_Context, GR_WHEEL_CHAR_Y, Char.Y);
            }
            if (Dirty & GR_WHEEL_DIRTY_SCALE)
                NInput.SetWheel(m_Context, GR_WHEEL_DELTA_SCALE, Scale);
            if (Dirty & GR_WHEEL_DIRTY_ROTATION)
                NInput.SetWheel(m_Context, GR_WHEEL_DELTA_ROTATION, Rotation * GR_RADIANS_PER_DEGREE);
            if ((Dirty & GR_WHEEL_DIRTY_PAGE) && SUCCEEDED(MapVector(true, Page, &Page)))
            {
                NInput.SetWheel(m_Context, GR_WHEEL_PAGE_X, Page.X);
                NInput.SetWheel(m_Context, GR_WHEEL_PAGE_Y, Page.Y);
            }
        }

        /* Packs a point the way NInput reads pointer input, in client pixels */
        HRESULT
        PointerInfo(
            _In_ wui::IPointerPoint *Point,
            _In_ DWORD ChangeFlag,
            _Out_ CW_POINTER_INFO *Info,
            _Out_opt_ CW_POINTER_SAMPLE *Out = nullptr)
        {
            static LARGE_INTEGER Frequency;
            CW_POINTER_SAMPLE Sample;

            ZeroMemory(Info, sizeof(*Info));
            HRESULT Status = CwPointerPointSample(Point, &Sample);
            if (FAILED(Status))
                return Status;
            if (!Frequency.QuadPart)
                QueryPerformanceFrequency(&Frequency);

            const FLOAT Scale = Sample.Scale > 0.0f ? Sample.Scale : 1.0f;
            Info->Type = Sample.DeviceType == wdi::PointerDeviceType_Touch ? CW_PT_TOUCH
                         : Sample.DeviceType == wdi::PointerDeviceType_Pen ? CW_PT_PEN
                                                                           : CW_PT_MOUSE;
            Info->PointerId = Sample.PointerId;
            Info->FrameId = Sample.FrameId;
            Info->Device = Sample.Device;
            Info->PixelLocation = { (LONG)lroundf(Sample.Position.X * Scale), (LONG)lroundf(Sample.Position.Y * Scale) };
            Info->PixelLocationRaw = { (LONG)lroundf(Sample.RawPosition.X * Scale), (LONG)lroundf(Sample.RawPosition.Y * Scale) };
            Info->HimetricLocation = Sample.Himetric;
            Info->HimetricLocationRaw = Sample.Himetric;
            Info->Time = (DWORD)(Sample.Timestamp / 1000);
            Info->PerformanceCount = Sample.Timestamp / 1000000 * (UINT64)Frequency.QuadPart +
                                     Sample.Timestamp % 1000000 * (UINT64)Frequency.QuadPart / 1000000;
            Info->InputData = Sample.WheelDelta;
            Info->Flags = ChangeFlag;
            if (Sample.InRange)
                Info->Flags |= POINTER_FLAG_INRANGE;
            if (Sample.InContact)
                Info->Flags |= POINTER_FLAG_INCONTACT;
            if (Sample.Primary)
                Info->Flags |= POINTER_FLAG_PRIMARY;
            if (Sample.Canceled)
                Info->Flags |= POINTER_FLAG_CANCELED;
            if (Sample.Left)
                Info->Flags |= POINTER_FLAG_FIRSTBUTTON;
            if (Sample.Right)
                Info->Flags |= POINTER_FLAG_SECONDBUTTON;
            if (Sample.Middle)
                Info->Flags |= POINTER_FLAG_THIRDBUTTON;
            if (Sample.X1)
                Info->Flags |= POINTER_FLAG_FOURTHBUTTON;
            if (Sample.X2)
                Info->Flags |= POINTER_FLAG_FIFTHBUTTON;
            if (Out)
                *Out = Sample;
            return S_OK;
        }

        /* Packs a point with its touch or pen data and records its time as the last input time */
        HRESULT
        PointerTypeInfo(
            _In_ wui::IPointerPoint *Point,
            _In_ DWORD ChangeFlag,
            _Out_ GR_POINTER_TYPE_INFO *Info)
        {
            CW_POINTER_SAMPLE Sample;

            ZeroMemory(Info, sizeof(*Info));
            HRESULT Status = PointerInfo(Point, ChangeFlag, &Info->Touch.Info, &Sample);
            if (FAILED(Status))
                return Status;

            const FLOAT Scale = Sample.Scale > 0.0f ? Sample.Scale : 1.0f;
            const auto ToPixels = [Scale](const wf::Rect &Rect) -> RECT {
                return { (LONG)lroundf(Rect.X * Scale), (LONG)lroundf(Rect.Y * Scale),
                         (LONG)lroundf((Rect.X + Rect.Width) * Scale), (LONG)lroundf((Rect.Y + Rect.Height) * Scale) };
            };
            const UINT32 Pressure = (UINT32)lroundf(fminf(fmaxf(Sample.Pressure, 0.0f), 1.0f) * 1024.0f);

            m_LastTime = Sample.Timestamp;
            Info->Type = Info->Touch.Info.Type;
            if (Info->Type == CW_PT_TOUCH)
            {
                Info->Touch.Mask = GR_TOUCH_MASK_ALL;
                Info->Touch.Contact = ToPixels(Sample.ContactRect);
                Info->Touch.ContactRaw = ToPixels(Sample.ContactRectRaw);
                Info->Touch.Orientation = (UINT32)Sample.Orientation;
                Info->Touch.Pressure = Pressure;
            }
            else if (Info->Type == CW_PT_PEN)
            {
                if (Sample.Barrel)
                    Info->Pen.Flags |= GR_PEN_BARREL;
                if (Sample.Inverted)
                    Info->Pen.Flags |= GR_PEN_INVERTED;
                if (Sample.Eraser)
                    Info->Pen.Flags |= GR_PEN_ERASER;
                Info->Pen.Mask = GR_PEN_MASK_ALL;
                Info->Pen.Pressure = Pressure;
                Info->Pen.Rotation = (UINT32)Sample.Twist;
                Info->Pen.TiltX = (INT32)Sample.XTilt;
                Info->Pen.TiltY = (INT32)Sample.YTilt;
            }
            return S_OK;
        }

        HRESULT
        AddActivePointer(
            _In_ UINT32 PointerId,
            _In_ UINT32 FrameId)
        {
            if (m_Active.count(PointerId))
                return Originate(E_INVALIDARG);
            try
            {
                m_Active[PointerId] = { FrameId, true };
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return S_OK;
        }

        HRESULT
        RemoveActivePointer(
            _In_ UINT32 PointerId)
        {
            if (!m_Active.erase(PointerId))
                return Originate(E_INVALIDARG);
            return S_OK;
        }

        /*
         * Decides whether buffered input makes a full frame. A frame is complete once every other
         * active pointer has reported, or when no other pointer is still on this pointer's frame.
         */
        bool
        CommitBufferedPointers(
            _In_ UINT32 PointerId,
            _In_ UINT32 FrameId,
            _In_ bool Force)
        {
            auto Where = m_Active.find(PointerId);
            bool Process = Force || Where == m_Active.end();

            if (!Process)
            {
                bool AllUpdated = true;
                bool SharesFrame = false;
                for (const auto &Entry : m_Active)
                {
                    if (Entry.first == PointerId)
                        continue;
                    if (Entry.second.FrameId == Where->second.FrameId)
                        SharesFrame = true;
                    if (!Entry.second.Updated)
                        AllUpdated = false;
                }
                Process = AllUpdated || !SharesFrame;
                Where->second = { FrameId, true };
            }
            if (Process)
            {
                for (auto &Entry : m_Active)
                    Entry.second.Updated = false;
            }
            return Process;
        }

        /* Takes the first failure the callbacks saw and runs a completion they asked for */
        void
        FinishCallbacks(
            _Inout_ HRESULT *Status) noexcept
        {
            if (SUCCEEDED(*Status))
                *Status = m_CallbackStatus;
            m_CallbackStatus = S_OK;
            if (m_CompletePending)
            {
                m_CompletePending = false;
                const HRESULT Stopped = Stop();
                if (SUCCEEDED(*Status))
                    *Status = Stopped;
            }
        }

        HRESULT
        Stop() noexcept
        {
            m_Active.clear();
            HRESULT Status = NInput.StopWithTime(m_Context, m_LastTime);
            if (SUCCEEDED(Status))
                Status = m_CallbackStatus;
            m_CallbackStatus = S_OK;
            return Status;
        }

        /* Buffers one packet and runs it through the context with the point as the current one */
        HRESULT
        RunPacket(
            _In_ wui::IPointerPoint *Point,
            _In_ const GR_POINTER_TYPE_INFO &Info,
            _In_ bool Commit)
        {
            m_Current = Point;
            HRESULT Status = Originate(NInput.Buffer2(m_Context, 1, &Info));
            if (SUCCEEDED(Status) && (!Commit || CommitBufferedPointers(Info.Touch.Info.PointerId, Info.Touch.Info.FrameId, true)))
                Status = Originate(NInput.ProcessBuffered(m_Context));
            FinishCallbacks(&Status);
            m_Current.Reset();
            return Status;
        }

        void
        StartTimer() noexcept
        {
            rt::ComPtr<IWeakReference> Weak;
            if (FAILED(GetWeakReference(Weak.Put())))
                return;
            m_Timer = SetTimer(nullptr, 0, GR_AUTO_INERTIA_MS, InertiaTimer);
            if (!m_Timer)
                return;
            try
            {
                std::scoped_lock Lock(TimerLock);
                Timers[m_Timer] = std::move(Weak);
            }
            catch (...)
            {
                KillTimer(nullptr, m_Timer);
                m_Timer = 0;
            }
        }

        void
        StopTimer() noexcept
        {
            rt::ComPtr<IWeakReference> Weak;
            if (!m_Timer)
                return;
            KillTimer(nullptr, m_Timer);
            {
                std::scoped_lock Lock(TimerLock);
                auto Where = Timers.find(m_Timer);
                if (Where != Timers.end())
                {
                    Weak = std::move(Where->second);
                    Timers.erase(Where);
                }
            }
            m_Timer = 0;
        }

        /*
         * A cumulative value that fails to map repeats the last one that did; a delta that
         * fails reports no change.
         */
        void
        ConvertTransform(
            _In_ const GR_TRANSFORM &Transform,
            _In_ bool Cumulative,
            _Out_ cwabi::CW_MANIPULATION_DELTA *Delta)
        {
            *Delta = {};
            HRESULT Status = MapVector(false, { Transform.TranslationX, Transform.TranslationY }, &Delta->Translation);
            if (SUCCEEDED(Status))
            {
                Delta->Scale = Transform.Scale;
                Delta->Rotation = Degrees(Transform.Rotation);
                Status = MapLength(false, Transform.Expansion, GR_AXIS_AVERAGE, &Delta->Expansion);
            }
            if (Cumulative)
            {
                if (SUCCEEDED(Status))
                    m_LastCumulative = *Delta;
                else
                    *Delta = m_LastCumulative;
            }
            else if (FAILED(Status))
            {
                *Delta = {};
                Delta->Scale = 1.0f;
            }
            RecordStatus(Status);
        }

        void
        ConvertVelocity(
            _In_ const GR_VELOCITY &Velocity,
            _Out_ cwabi::CW_MANIPULATION_VELOCITIES *Velocities)
        {
            *Velocities = {};
            HRESULT Status = MapVector(false, { Velocity.X, Velocity.Y }, &Velocities->Linear);
            if (SUCCEEDED(Status))
            {
                Velocities->Angular = Degrees(Velocity.Angular);
                Status = MapLength(false, Velocity.Expansion, GR_AXIS_AVERAGE, &Velocities->Expansion);
            }
            if (FAILED(Status))
                *Velocities = {};
            RecordStatus(Status);
        }

        template <class Args, class Source>
        void
        Raise(
            _In_ Source &Event,
            _In_ const GESTURE_EVENT &Data)
        {
            if (Event.Empty())
                return;
            auto Arguments = rt::Make<Args>(Data);
            if (Arguments)
                Event.Invoke(static_cast<cwabi::IGestureRecognizer *>(this), Arguments.Get());
        }

        static bool
        IsIdentity(
            _In_ const GR_TRANSFORM &Transform) noexcept
        {
            return Transform.TranslationX == 0.0f && Transform.TranslationY == 0.0f && Transform.Scale == 1.0f &&
                   Transform.Expansion == 0.0f && Transform.Rotation == 0.0f;
        }

        static wdi::PointerDeviceType
        DeviceType(
            _In_ ULONG InputType) noexcept
        {
            switch (InputType)
            {
                case CW_PT_TOUCH:
                    return wdi::PointerDeviceType_Touch;
                case CW_PT_PEN:
                    return wdi::PointerDeviceType_Pen;
                case CW_PT_TOUCHPAD:
                    return (wdi::PointerDeviceType)3;
                default:
                    return wdi::PointerDeviceType_Mouse;
            }
        }

        void OnOutput(_In_ const GR_OUTPUT &Output);
        void OnManipulation(_In_ const GR_OUTPUT &Output, _Inout_ GESTURE_EVENT &Event);

        std::recursive_mutex m_Lock;
        HGR_CONTEXT m_Context = nullptr;
        rt::ComPtr<wui::IPointerPoint> m_Current;
        rt::ComPtr<MouseWheelParameters> m_Wheel;
        std::map<UINT32, ACTIVE_POINTER> m_Active;
        UINT_PTR m_Timer = 0;
        FLOAT m_Scale = 1.0f;
        rt::ComPtr<wui::IPointerPointTransform> m_Transform;
        wf::Point m_Motion = {};
        wf::Point m_LastPosition = {};
        bool m_HaveLastPosition = false;
        cwabi::CW_MANIPULATION_DELTA m_LastCumulative = {};
        bool m_Himetric = false;
        HRESULT m_CallbackStatus = S_OK;
        bool m_InGesture = false;
        bool m_Inertial = false;
        bool m_AutoInertia = true;
        bool m_CompletePending = false;
        UINT64 m_LastTime = 0;

        UINT32 m_Settings = 0;
        ULONG m_Dirty = 0;
        wf::Point m_PivotCenter = {};
        FLOAT m_PivotRadius = 0.0f;
        INERTIA_SETTING m_Inertia[3] = {};
        cwabi::CW_CROSS_SLIDE_THRESHOLDS m_CrossSlide = {};
        UINT32 m_TapContacts[2] = {};
        UINT32 m_HoldContacts[2] = {};
        UINT32 m_TranslationContacts[2] = {};
        FLOAT m_HoldRadius = 0.0f;
        wf::TimeSpan m_HoldDelay = {};

        rt::EventSource<cwabi::ITappedHandler> m_Tapped{ rt::EventWrap::Direct };
        rt::EventSource<cwabi::IRightTappedHandler> m_RightTapped{ rt::EventWrap::Direct };
        rt::EventSource<cwabi::IHoldingHandler> m_Holding{ rt::EventWrap::Direct };
        rt::EventSource<cwabi::IDraggingHandler> m_Dragging{ rt::EventWrap::Direct };
        rt::EventSource<cwabi::IManipulationStartedHandler> m_Started{ rt::EventWrap::Direct };
        rt::EventSource<cwabi::IManipulationUpdatedHandler> m_Updated{ rt::EventWrap::Direct };
        rt::EventSource<cwabi::IManipulationInertiaStartingHandler> m_InertiaStarting{ rt::EventWrap::Direct };
        rt::EventSource<cwabi::IManipulationCompletedHandler> m_Completed{ rt::EventWrap::Direct };
        rt::EventSource<cwabi::ICrossSlidingHandler> m_CrossSliding{ rt::EventWrap::Direct };
    };

    /* GestureSettings flags turned into NInput's per interaction configuration */
    STDMETHODIMP
    GestureRecognizer::put_GestureSettings(
        UINT32 Value)
    {
        std::scoped_lock Lock(m_Lock);
        GR_CONFIGURATION Configuration[GR_INTERACTIONS];

        if (Value & ~GR_SETTINGS_ALL)
            return Originate(E_INVALIDARG);

        for (ULONG Index = 0; Index < GR_INTERACTIONS; Index++)
            Configuration[Index] = { Index + 1, 0 };

        ULONG &Manipulation = Configuration[GR_ID_MANIPULATION - 1].Flags;
        if (Value & 0x17FC0)
            Manipulation = GR_MANIP_ON;
        if (Value & 0x40)
            Manipulation |= GR_MANIP_TRANSLATE_X;
        if (Value & 0x80)
            Manipulation |= GR_MANIP_TRANSLATE_Y;
        if (Value & 0x100)
            Manipulation |= GR_MANIP_RAILS_X | GR_MANIP_TRANSLATE_X;
        if (Value & 0x200)
            Manipulation |= GR_MANIP_RAILS_Y | GR_MANIP_TRANSLATE_Y;
        if (Value & 0x400)
            Manipulation |= GR_MANIP_ROTATE;
        if (Value & 0x800)
            Manipulation |= GR_MANIP_SCALE;
        if (Value & 0x1000)
            Manipulation |= GR_MANIP_TRANSLATE_INERTIA;
        if (Value & 0x2000)
            Manipulation |= GR_MANIP_ROTATE_INERTIA;
        if (Value & 0x4000)
            Manipulation |= GR_MANIP_SCALE_INERTIA;
        if (Value & 0x10000)
            Manipulation |= GR_MANIP_MULTI_FINGER_PAN;

        if (Value & 0x3)
        {
            ULONG &Tap = Configuration[GR_ID_TAP - 1].Flags;
            Tap = GR_TAP_ON;
            if (Value & 0x2)
                Tap |= GR_TAP_DOUBLE;
            if (Value & 0x1)
                Tap |= GR_TAP_MULTI_FINGER;
        }
        if (Value & 0x10)
            Configuration[GR_ID_SECONDARY_TAP - 1].Flags = 1;
        if (Value & 0xC)
        {
            ULONG &Hold = Configuration[GR_ID_HOLD - 1].Flags;
            Hold = GR_HOLD_ON;
            if (Value & 0x8)
                Hold |= GR_HOLD_MOUSE;
            if (Value & 0x4)
                Hold |= GR_HOLD_MULTI_FINGER;
        }
        if (Value & 0x20)
            Configuration[GR_ID_DRAG - 1].Flags = 1;

        /* Cross slide keeps its other flags and only turns on or off */
        HRESULT Status = Originate(NInput.GetConfiguration(m_Context, 1, &Configuration[GR_ID_CROSS_SLIDE - 1]));
        if (FAILED(Status))
            return Status;
        if (Value & 0x8000)
            Configuration[GR_ID_CROSS_SLIDE - 1].Flags |= GR_CROSS_ON;
        else
            Configuration[GR_ID_CROSS_SLIDE - 1].Flags &= ~GR_CROSS_ON;

        Status = Originate(NInput.SetConfiguration(m_Context, GR_INTERACTIONS, Configuration));
        if (SUCCEEDED(Status))
            m_Settings = Value;
        return Status;
    }

    /* Thresholds left at 0 are not sent; the ones given turn on their part of cross slide */
    STDMETHODIMP
    GestureRecognizer::put_CrossSlideThresholds(
        cwabi::CW_CROSS_SLIDE_THRESHOLDS Value)
    {
        std::scoped_lock Lock(m_Lock);
        GR_CONFIGURATION Configuration = { GR_ID_CROSS_SLIDE, 0 };

        m_Dirty &= ~GR_DIRTY_CROSS_SLIDE;
        if (MustCache())
        {
            m_CrossSlide = Value;
            m_Dirty |= GR_DIRTY_CROSS_SLIDE;
            return S_OK;
        }

        HRESULT Status = ApplyCrossSlide(Value);
        if (SUCCEEDED(Status))
            Status = Originate(NInput.GetConfiguration(m_Context, 1, &Configuration));
        if (SUCCEEDED(Status))
        {
            ULONG &Flags = Configuration.Flags;
            Flags = Value.SelectionStart != 0.0f ? (Flags | GR_CROSS_SELECT) : (Flags & ~GR_CROSS_SELECT);
            Flags = (Value.SpeedBumpStart != 0.0f && Value.SpeedBumpEnd != 0.0f) ? (Flags | GR_CROSS_SPEED_BUMP) : (Flags & ~GR_CROSS_SPEED_BUMP);
            Flags = Value.RearrangeStart != 0.0f ? (Flags | GR_CROSS_REARRANGE) : (Flags & ~GR_CROSS_REARRANGE);
            Status = Originate(NInput.SetConfiguration(m_Context, 1, &Configuration));
        }
        if (FAILED(Status))
        {
            ApplyCrossSlide(m_CrossSlide);
            return Status;
        }
        m_CrossSlide = Value;
        return S_OK;
    }

    STDMETHODIMP
    GestureRecognizer::get_MouseWheelParameters(
        cwabi::IMouseWheelParameters **Value)
    {
        std::scoped_lock Lock(m_Lock);

        if (!m_Wheel)
        {
            wf::Point Char = {}, Page = {};
            FLOAT Scale = 1.0f, Rotation = 0.0f;

            HRESULT Status = Originate(NInput.GetWheel(m_Context, GR_WHEEL_CHAR_X, &Char.X));
            if (SUCCEEDED(Status))
                Status = Originate(NInput.GetWheel(m_Context, GR_WHEEL_CHAR_Y, &Char.Y));
            if (SUCCEEDED(Status))
                Status = MapVector(false, Char, &Char);
            if (SUCCEEDED(Status))
                Status = Originate(NInput.GetWheel(m_Context, GR_WHEEL_DELTA_SCALE, &Scale));
            if (SUCCEEDED(Status))
                Status = Originate(NInput.GetWheel(m_Context, GR_WHEEL_DELTA_ROTATION, &Rotation));
            if (SUCCEEDED(Status))
                Status = Originate(NInput.GetWheel(m_Context, GR_WHEEL_PAGE_X, &Page.X));
            if (SUCCEEDED(Status))
                Status = Originate(NInput.GetWheel(m_Context, GR_WHEEL_PAGE_Y, &Page.Y));
            if (SUCCEEDED(Status))
                Status = MapVector(false, Page, &Page);
            if (FAILED(Status))
                return Status;

            m_Wheel = rt::Make<MouseWheelParameters>(Char, Scale, Degrees(Rotation), Page);
            if (!m_Wheel)
                return E_OUTOFMEMORY;
        }
        return m_Wheel->QueryInterface(__uuidof(cwabi::IMouseWheelParameters), reinterpret_cast<void **>(Value));
    }

    /* Only a recognizer that recognizes double taps can be waiting for the second one */
    STDMETHODIMP
    GestureRecognizer::CanBeDoubleTap(
        wui::IPointerPoint *Value,
        boolean *Result)
    {
        std::scoped_lock Lock(m_Lock);
        CW_POINTER_INFO Info;
        HRESULT Status = S_OK;

        if (!Result)
            return E_POINTER;
        *Result = FALSE;
        if (m_Settings & 0x2)
        {
            Status = PointerInfo(Value, 0, &Info);
            if (SUCCEEDED(Status))
            {
                ULONG State = 0;
                Status = Originate(NInput.GetState(m_Context, &Info, &State));
                if (SUCCEEDED(Status) && State == GR_STATE_DOUBLE_TAP)
                    *Result = TRUE;
            }
        }
        return Status;
    }

    STDMETHODIMP
    GestureRecognizer::ProcessDownEvent(
        wui::IPointerPoint *Value)
    {
        std::scoped_lock Lock(m_Lock);
        GR_POINTER_TYPE_INFO Info;

        if (m_Current)
            return Originate(GR_E_REENTERED);

        const bool First = m_Active.empty();
        HRESULT Status = PointerTypeInfo(Value, POINTER_FLAG_DOWN, &Info);
        if (FAILED(Status))
            return Status;
        if (!(Info.Touch.Info.Flags & POINTER_FLAG_INCONTACT))
            return Originate(E_INVALIDARG);

        Status = AddActivePointer(Info.Touch.Info.PointerId, Info.Touch.Info.FrameId);
        if (FAILED(Status))
            return Status;

        /* The first contact brings the cached settings in, measured against its own transform */
        if (First)
        {
            m_Current = Value;
            RefreshTransform(true);
            CommitDirtySettings();
            m_Current.Reset();
            ClearTransform();
        }

        Status = RunPacket(Value, Info, true);
        if (Status == GR_E_POINTER_REFUSED)
        {
            RemoveActivePointer(Info.Touch.Info.PointerId);
            Status = S_OK;
        }
        return Status;
    }

    STDMETHODIMP
    GestureRecognizer::ProcessUpEvent(
        wui::IPointerPoint *Value)
    {
        std::scoped_lock Lock(m_Lock);
        GR_POINTER_TYPE_INFO Info;

        if (m_Current)
            return Originate(GR_E_REENTERED);

        HRESULT Status = PointerTypeInfo(Value, POINTER_FLAG_UP, &Info);
        if (FAILED(Status))
            return Status;
        if (Info.Touch.Info.Flags & POINTER_FLAG_INCONTACT)
            return Originate(E_INVALIDARG);
        if (FAILED(RemoveActivePointer(Info.Touch.Info.PointerId)))
            return Status;
        return RunPacket(Value, Info, true);
    }

    STDMETHODIMP
    GestureRecognizer::ProcessMoveEvents(
        wfc::IVector<wui::PointerPoint *> *Value)
    {
        std::scoped_lock Lock(m_Lock);
        std::vector<GR_POINTER_TYPE_INFO> Packets;
        rt::ComPtr<wui::IPointerPoint> Point;
        UINT32 Count = 0;

        if (m_Current)
            return Originate(GR_E_REENTERED);
        if (!Value)
            return Originate(E_INVALIDARG);

        HRESULT Status = Value->get_Size(&Count);
        if (FAILED(Status))
            return Status;
        try
        {
            Packets.resize(Count);
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
        for (UINT32 Index = 0; Index < Count && SUCCEEDED(Status); Index++)
        {
            Status = Value->GetAt(Index, Point.Put());
            if (SUCCEEDED(Status))
                Status = PointerTypeInfo(Point.Get(), POINTER_FLAG_UPDATE, &Packets[Index]);
        }
        if (FAILED(Status) || !Count)
            return Status;

        /* Moves of pointers that never went down are dropped */
        if (!m_Active.count(Packets[0].Touch.Info.PointerId))
            return S_OK;

        Status = Value->GetAt(0, Point.Put());
        if (FAILED(Status))
            return Status;

        m_Current = Point;
        Status = Originate(NInput.Buffer2(m_Context, Count, Packets.data()));
        if (SUCCEEDED(Status) && CommitBufferedPointers(Packets[0].Touch.Info.PointerId, Packets[0].Touch.Info.FrameId, false))
        {
            Status = Originate(NInput.ProcessBuffered(m_Context));
            FinishCallbacks(&Status);
        }
        m_Current.Reset();
        return Status;
    }

    STDMETHODIMP
    GestureRecognizer::ProcessMouseWheelEvent(
        wui::IPointerPoint *Value,
        boolean IsShiftKeyDown,
        boolean IsControlKeyDown)
    {
        std::scoped_lock Lock(m_Lock);
        CW_POINTER_SAMPLE Sample;
        CW_POINTER_INFO Info;

        if (m_Current)
            return Originate(GR_E_REENTERED);

        HRESULT Status = PointerInfo(Value, 0, &Info, &Sample);
        if (FAILED(Status))
            return Status;
        m_LastTime = Sample.Timestamp;
        Info.Flags |= Sample.HorizontalWheel ? POINTER_FLAG_HWHEEL : POINTER_FLAG_WHEEL;
        if (IsShiftKeyDown)
            Info.KeyStates |= MK_SHIFT;
        if (IsControlKeyDown)
            Info.KeyStates |= MK_CONTROL;

        /* A wheel turn on a pointer that is down is part of that gesture and is not run again */
        if (m_Active.count(Info.PointerId))
            return S_OK;

        m_Current = Value;
        const bool Idle = !m_InGesture && !m_Inertial;
        if (Idle)
            RefreshTransform(true);
        CommitWheelSettings();
        if (Idle)
            ClearTransform();

        Status = Originate(NInput.Buffer(m_Context, 1, &Info));
        if (SUCCEEDED(Status))
            Status = Originate(NInput.ProcessBuffered(m_Context));
        FinishCallbacks(&Status);
        m_Current.Reset();
        return Status;
    }

    void
    GestureRecognizer::OnManipulation(
        _In_ const GR_OUTPUT &Output,
        _Inout_ GESTURE_EVENT &Event)
    {
        const auto &Manipulation = Output.Manipulation;
        const ULONG Flags = Output.Flags;

        if (Flags & GR_OUT_BEGIN)
        {
            const GR_TRANSFORM Identity = { 0.0f, 0.0f, 1.0f, 0.0f, 0.0f };
            ConvertTransform(Identity, true, &Event.Cumulative);
            Raise<StartedArgs>(m_Started, Event);
        }

        /* An update goes out unless it would repeat the start, the end, or a pending inertia start */
        const bool Moved = !IsIdentity(Manipulation.Delta);
        if ((!(Flags & GR_OUT_BEGIN) || Moved) && (!(Flags & GR_OUT_END) || Moved) && (!(Flags & GR_OUT_INERTIA) || m_Inertial))
        {
            ConvertVelocity(Manipulation.Velocity, &Event.Velocities);
            ConvertTransform(Manipulation.Cumulative, true, &Event.Cumulative);
            ConvertTransform(Manipulation.Delta, false, &Event.Delta);
            Raise<UpdatedArgs>(m_Updated, Event);
        }

        if (Flags & GR_OUT_END)
        {
            m_Inertial = false;
            m_Motion = {};
            StopTimer();
            ConvertVelocity(Manipulation.Velocity, &Event.Velocities);
            ConvertTransform(Manipulation.Cumulative, true, &Event.Cumulative);
            Raise<CompletedArgs>(m_Completed, Event);
        }
        else if ((Flags & GR_OUT_INERTIA) && !m_Inertial)
        {
            m_InGesture = false;
            m_Inertial = true;

            /* Inertia distances are measured along the motion that started it */
            m_Motion = { Manipulation.Velocity.X, Manipulation.Velocity.Y };
            CommitDirtyInertia();
            ConvertVelocity(Manipulation.Velocity, &Event.Velocities);
            ConvertTransform(Manipulation.Cumulative, true, &Event.Cumulative);
            ConvertTransform(Manipulation.Delta, false, &Event.Delta);
            Raise<InertiaArgs>(m_InertiaStarting, Event);
            if (m_AutoInertia)
            {
                StartTimer();
                if (!m_Timer)
                    m_CompletePending = true;
            }
        }
    }

    void
    GestureRecognizer::OnOutput(
        _In_ const GR_OUTPUT &Output)
    {
        GESTURE_EVENT Event = {};
        const ULONG Flags = Output.Flags;

        /* A new gesture forgets the last good values and takes the transform of its point */
        if (Flags & GR_OUT_BEGIN)
        {
            m_HaveLastPosition = false;
            m_LastPosition = {};
            m_LastCumulative = {};
            m_LastCumulative.Scale = 1.0f;
        }
        RefreshTransform((Flags & GR_OUT_BEGIN) != 0);
        if (Flags & GR_OUT_BEGIN)
            m_InGesture = true;

        /* A position the transform cannot map repeats the last one that it could */
        const HRESULT Status = PointToDips({ Output.X, Output.Y }, &Event.Position);
        if (SUCCEEDED(Status))
        {
            m_LastPosition = Event.Position;
            m_HaveLastPosition = true;
        }
        else if (m_HaveLastPosition)
        {
            Event.Position = m_LastPosition;
        }
        RecordStatus(Status);

        Event.DeviceType = DeviceType(Output.InputType);
        Event.ContactCount = Output.ContactCount;
        Event.CurrentContactCount = Output.CurrentContactCount;

        switch (Output.Interaction)
        {
            case GR_ID_MANIPULATION:
                OnManipulation(Output, Event);
                break;

            case GR_ID_TAP:
                Event.State = (INT32)Output.Tap.Count;
                Raise<TappedArgs>(m_Tapped, Event);
                break;

            case GR_ID_SECONDARY_TAP:
                Raise<RightTappedArgs>(m_RightTapped, Event);
                break;

            /* Holding states: started 0, completed 1, canceled 2 */
            case GR_ID_HOLD:
                if (Flags & GR_OUT_BEGIN)
                {
                    Event.State = 0;
                    Raise<HoldingArgs>(m_Holding, Event);
                }
                if (!(Flags & GR_OUT_END))
                    return;
                Event.State = (Flags & GR_OUT_CANCEL) ? 2 : 1;
                Raise<HoldingArgs>(m_Holding, Event);
                break;

            /* Dragging states: started 0, continuing 1, completed 2 */
            case GR_ID_DRAG:
                if (Flags & GR_OUT_BEGIN)
                {
                    Event.State = 0;
                    Raise<DraggingArgs>(m_Dragging, Event);
                }
                if (!(Flags & (GR_OUT_BEGIN | GR_OUT_END)))
                {
                    Event.State = 1;
                    Raise<DraggingArgs>(m_Dragging, Event);
                }
                if (!(Flags & GR_OUT_END))
                    return;
                Event.State = 2;
                Raise<DraggingArgs>(m_Dragging, Event);
                break;

            /* Cross sliding states: started 0, dragging 1, selecting 2, select speed bumping 3,
               speed bumping 4, rearranging 5, completed 6 */
            case GR_ID_CROSS_SLIDE:
            {
                const ULONG Slide = Output.CrossSlide.Flags;
                if (Flags & GR_OUT_BEGIN)
                {
                    Event.State = 0;
                    Raise<CrossSlidingArgs>(m_CrossSliding, Event);
                }
                Event.State = -1;
                if (Slide & GR_SLIDE_SELECT)
                    Event.State = (Slide & GR_SLIDE_SPEED_BUMP) ? 3 : 2;
                else if (Slide & GR_SLIDE_SPEED_BUMP)
                    Event.State = 4;
                else if (Slide & GR_SLIDE_REARRANGE)
                    Event.State = 5;
                else if (!(Flags & (GR_OUT_BEGIN | GR_OUT_END)))
                    Event.State = 1;
                if (Event.State >= 0)
                    Raise<CrossSlidingArgs>(m_CrossSliding, Event);
                if (!(Flags & GR_OUT_END))
                    return;
                Event.State = 6;
                Raise<CrossSlidingArgs>(m_CrossSliding, Event);
                break;
            }

            default:
                break;
        }

        if (Flags & GR_OUT_END)
        {
            ClearTransform();
            m_InGesture = false;
        }
    }

    class GestureRecognizerFactory final : public rt::ActivationFactory<GestureRecognizerFactory>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Input.GestureRecognizer"; }

        STDMETHODIMP
        ActivateInstance(
            IInspectable **Instance) override
        {
            if (!Instance)
                return E_POINTER;
            *Instance = nullptr;

            HRESULT Status = BindNInput();
            if (FAILED(Status))
                return Status;

            auto Recognizer = rt::Make<GestureRecognizer>();
            if (!Recognizer)
                return E_OUTOFMEMORY;
            Status = Recognizer->Initialize();
            if (FAILED(Status))
                return Status;
            *Instance = static_cast<IInspectable *>(static_cast<cwabi::IGestureRecognizer *>(Recognizer.Detach()));
            return S_OK;
        }
    };
}

HRESULT
CwCreateGestureRecognizerFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<GestureRecognizerFactory>(Factory);
}

HRESULT
CwCreateGestureRecognizer(
    _In_ BOOL Himetric,
    _Outptr_ cwabi::IGestureRecognizer **Recognizer) noexcept
{
    *Recognizer = nullptr;

    HRESULT Status = BindNInput();
    if (FAILED(Status))
        return Status;

    auto Created = rt::Make<GestureRecognizer>();
    if (!Created)
        return E_OUTOFMEMORY;
    Status = Created->Initialize();
    if (SUCCEEDED(Status) && Himetric)
        Status = Created->SetMeasurementUnits(TRUE);
    if (FAILED(Status))
        return Status;
    *Recognizer = Created.Detach();
    return S_OK;
}
