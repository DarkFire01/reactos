/*
 * PROJECT:     ReactOS Windows.UI
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.UI.Internal.Input.InteractiveObjectDeviceManager and the dial device stack under it
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.ui.hpp"
#include "radialabi.hpp"

#include <cmath>
#include <strsafe.h>

template <>
struct rt::InterfaceName<wfc::IVectorView<wdh::SimpleHapticsControllerFeedback *>>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.Collections.IVectorView`1<Windows.Devices.Haptics.SimpleHapticsControllerFeedback>";
};

template <>
struct rt::InterfaceName<wfc::IIterator<wdh::SimpleHapticsControllerFeedback *>>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.Collections.IIterator`1<Windows.Devices.Haptics.SimpleHapticsControllerFeedback>";
};

namespace
{
    typedef wfc::IVectorView<wdh::SimpleHapticsControllerFeedback *> FEEDBACK_VIEW;
    typedef wfc::IIterator<wdh::SimpleHapticsControllerFeedback *> FEEDBACK_CURSOR;

    /* Messages win32k sends the input sink window about the dial that has focus */
    enum RD_MESSAGE : UINT
    {
        RdMsgEngaged = 744,
        RdMsgDisengaged = 745,
        RdMsgReserved = 746,
        RdMsgFocusGained = 747,
        RdMsgFocusLost = 748,
        RdMsgIgnoredFirst = 749,
        RdMsgIgnoredLast = 750,
        RdMsgRotated = 751,
        RdMsgButtonUp = 752,
        RdMsgButtonDown = 753,
        RdMsgContactDown = 754,
        RdMsgContactUp = 755,
        RdMsgContactMoved = 756,
        RdMsgButtonHeld = 757
    };

    /* What each message reports as the update kind of the object info it builds */
    enum RD_UPDATE_KIND : INT32
    {
        RdKindButtonDown = 1,
        RdKindButtonUp = 2,
        RdKindEngaged = 5,
        RdKindDisengaged = 6,
        RdKindFocusGained = 7,
        RdKindFocusLost = 8,
        RdKindMoved = 9,
        RdKindContactDown = 12,
        RdKindContactUp = 13,
        RdKindRotated = 14,
        RdKindButtonHeld = 15
    };

    /* How a dial's rotation steps are felt */
    enum RD_HAPTICS_MODE : INT32
    {
        RdHapticsOff = 0,
        RdHapticsOn = 1
    };

    const DOUBLE DefaultResolution = 10.0;
    const UINT32 MaxButtons = 5;
    const UINT32 FlagEngaged = 0x1;
    const UINT32 FlagInContact = 0x2;
    const UINT32 FirstButtonFlag = 0x4;

    /* Sample of the object a dial message is about */
    typedef struct _RD_CONTROL_INFO
    {
        UINT32 Reserved0;
        INT32 X;
        INT32 Y;
        UINT32 Reserved1[2];
        UINT32 Flags;
        UINT32 Reserved2;
    } RD_CONTROL_INFO;

    typedef struct _RD_HAPTICS_INFO
    {
        UINT32 Capabilities;
        UINT32 WaveformCount;
    } RD_HAPTICS_INFO;

    /* Static description of a dial device */
    typedef struct _RD_DEVICE_INFO
    {
        UINT32 Reserved0;
        RECT Bounds;
        UINT32 ButtonCount;
        UINT32 Reserved1[2];
        RD_HAPTICS_INFO Haptics;
    } RD_DEVICE_INFO;

    typedef struct _RD_HAPTICS_REPORT
    {
        UINT16 Ordinal;
        UINT16 Reserved;
        INT32 Intensity;
        INT32 PlayCount;
        INT32 PauseMs;
    } RD_HAPTICS_REPORT;

    typedef struct _RD_WAVEFORM
    {
        UINT16 Ordinal;
        UINT16 Waveform;
        UINT32 DurationMs;
    } RD_WAVEFORM;

    static_assert(sizeof(RD_CONTROL_INFO) == 28, "control info is 28 bytes");
    static_assert(sizeof(RD_DEVICE_INFO) == 40, "device info is 40 bytes");
    static_assert(sizeof(RD_HAPTICS_REPORT) == 16, "haptics report is 16 bytes");
    static_assert(sizeof(RD_WAVEFORM) == 8, "waveform entry is 8 bytes");

    const UINT32 HapticsIntensity = 0x2;
    const UINT32 HapticsPlayCount = 0x4;
    const UINT32 HapticsReplayPause = 0x8;

    /* Private user32 exports of the dial, found by name so the module loads without them */
    typedef struct _RD_PLATFORM
    {
        BOOL (WINAPI *GetControlInfo)(UINT Id, RD_CONTROL_INFO *Info);
        BOOL (WINAPI *GetDeviceInfo)(UINT DeviceId, RD_DEVICE_INFO *Info);
        BOOL (WINAPI *SendHapticsReport)(UINT Id, UINT Size, RD_HAPTICS_REPORT *Report);
        BOOL (WINAPI *SetFocus)(ULONG_PTR Reserved, UINT Mode, UINT64 InputSink);
        BOOL (WINAPI *QueryUsage)(UINT Id, UINT Reserved, USHORT Page, USHORT Usage, INT32 *Value);
        BOOL (WINAPI *SetRotationAngle)(ULONG_PTR Reserved0, ULONG_PTR Reserved1, BOOL Silent, UINT Angle, UINT Reserved2);
        BOOL (WINAPI *GetWaveforms)(UINT Id, RD_WAVEFORM *Waveforms, UINT *Bytes);
    } RD_PLATFORM;

    RD_PLATFORM PlatformTable;
    INIT_ONCE PlatformOnce = INIT_ONCE_STATIC_INIT;

    BOOL
    CALLBACK
    ResolvePlatform(
        _Inout_ PINIT_ONCE Once,
        _Inout_opt_ PVOID Parameter,
        _Outptr_opt_result_maybenull_ PVOID *Context)
    {
        UNREFERENCED_PARAMETER(Once);
        UNREFERENCED_PARAMETER(Parameter);
        UNREFERENCED_PARAMETER(Context);

        HMODULE User32 = GetModuleHandleW(L"user32.dll");
        if (!User32)
            return TRUE;

        auto Bind = [User32](auto &Slot, LPCSTR Name) { Slot = reinterpret_cast<std::remove_reference_t<decltype(Slot)>>(GetProcAddress(User32, Name)); };
        Bind(PlatformTable.GetControlInfo, "GetInteractiveControlInfo");
        Bind(PlatformTable.GetDeviceInfo, "GetInteractiveControlDeviceInfo");
        Bind(PlatformTable.SendHapticsReport, "SendInteractiveControlHapticsReport");
        Bind(PlatformTable.SetFocus, "SetInteractiveControlFocus");
        Bind(PlatformTable.QueryUsage, "InteractiveControlQueryUsage");
        Bind(PlatformTable.SetRotationAngle, "SetInteractiveCtrlRotationAngle");
        Bind(PlatformTable.GetWaveforms, "GetInteractiveCtrlSupportedWaveforms");
        return TRUE;
    }

    const RD_PLATFORM &
    Platform() noexcept
    {
        InitOnceExecuteOnce(&PlatformOnce, ResolvePlatform, nullptr, nullptr);
        return PlatformTable;
    }

    /* The dial can work only when user32 has every export but the optional waveform query */
    bool
    PlatformPresent() noexcept
    {
        const RD_PLATFORM &Calls = Platform();
        return Calls.GetControlInfo && Calls.GetDeviceInfo && Calls.SendHapticsReport && Calls.SetFocus && Calls.QueryUsage &&
               Calls.SetRotationAngle;
    }

    HRESULT
    LastErrorResult() noexcept
    {
        const DWORD Error = GetLastError();
        return HRESULT_FROM_WIN32(Error ? Error : ERROR_ASSERTION_FAILURE);
    }

    template <class I>
    HRESULT
    SystemFactory(
        _In_ PCWSTR Class,
        _Out_ rt::ComPtr<I> &Factory)
    {
        const rt::StringReference Name(Class);
        return RoGetActivationFactory(Name.Get(), __uuidof(I), Factory.PutVoid());
    }

    template <class T>
    HRESULT
    Hand(
        _In_opt_ T *Source,
        _Outptr_result_maybenull_ T **Out) noexcept
    {
        if (!Out)
            return E_POINTER;
        if (Source)
            Source->AddRef();
        *Out = Source;
        return S_OK;
    }

    /* Whether win32k routes the dial to this process right now; shared by the device and what it hands out */
    struct DeviceFocus
    {
        std::mutex Lock;
        bool Focused = false;

        bool
        Get()
        {
            std::scoped_lock Guard(Lock);
            return Focused;
        }
    };

    typedef std::shared_ptr<DeviceFocus> FOCUS_REF;

    class ButtonState final : public rt::Object<ButtonState, rdabi::IButtonState>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Internal.Input.InteractiveObjectButtonInfo"; }

        ButtonState(
            _In_ UINT32 Id,
            _In_ bool Pressed) noexcept : m_Id(Id), m_Pressed(Pressed)
        {
        }

        STDMETHODIMP
        get_ButtonId(
            UINT32 *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Id;
            return S_OK;
        }

        STDMETHODIMP
        get_IsPressed(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Pressed;
            return S_OK;
        }

    private:
        const UINT32 m_Id;
        const bool m_Pressed;
    };

    class ButtonStateList final : public rt::Object<ButtonStateList, rdabi::IButtonStateList>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Foundation.Collections.IVectorView`1<Windows.UI.Internal.Input.InteractiveObjectButtonInfo>"; }

        explicit ButtonStateList(
            _In_ std::vector<rt::ComPtr<rdabi::IButtonState>> &&Items) noexcept : m_Items(std::move(Items))
        {
        }

        STDMETHODIMP
        GetAt(
            UINT32 Index,
            rdabi::IButtonState **Item) override
        {
            if (!Item)
                return E_POINTER;
            *Item = nullptr;
            if (Index >= m_Items.size())
                return E_BOUNDS;
            return Hand(m_Items[Index].Get(), Item);
        }

        STDMETHODIMP
        get_Size(
            UINT32 *Size) override
        {
            if (!Size)
                return E_POINTER;
            *Size = (UINT32)m_Items.size();
            return S_OK;
        }

        STDMETHODIMP
        IndexOf(
            rdabi::IButtonState *Item,
            UINT32 *Index,
            boolean *Found) override
        {
            if (!Index || !Found)
                return E_POINTER;
            *Index = 0;
            *Found = FALSE;
            for (size_t Position = 0; Position < m_Items.size(); Position++)
            {
                if (m_Items[Position].Get() == Item)
                {
                    *Index = (UINT32)Position;
                    *Found = TRUE;
                    break;
                }
            }
            return S_OK;
        }

        STDMETHODIMP
        GetMany(
            UINT32 Start,
            UINT32 Capacity,
            rdabi::IButtonState **Items,
            UINT32 *Actual) override
        {
            if (!Actual || (Capacity && !Items))
                return E_POINTER;
            *Actual = 0;
            if (Start > m_Items.size())
                return E_BOUNDS;
            for (size_t Position = Start; Position < m_Items.size() && *Actual < Capacity; Position++)
                Hand(m_Items[Position].Get(), &Items[(*Actual)++]);
            return S_OK;
        }

    private:
        const std::vector<rt::ComPtr<rdabi::IButtonState>> m_Items;
    };

    typedef std::shared_ptr<const std::vector<rt::ComPtr<wdh::ISimpleHapticsControllerFeedback>>> FEEDBACK_ITEMS;

    class FeedbackCursor final : public rt::Object<FeedbackCursor, FEEDBACK_CURSOR>
    {
    public:
        static const wchar_t *ClassName() { return rt::InterfaceName<FEEDBACK_CURSOR>::Value; }

        explicit FeedbackCursor(
            _In_ FEEDBACK_ITEMS Items) noexcept : m_Items(std::move(Items))
        {
        }

        STDMETHODIMP
        get_Current(
            wdh::ISimpleHapticsControllerFeedback **Current) override
        {
            if (!Current)
                return E_POINTER;
            *Current = nullptr;
            if (m_Next >= m_Items->size())
                return E_BOUNDS;
            return Hand((*m_Items)[m_Next].Get(), Current);
        }

        STDMETHODIMP
        get_HasCurrent(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Next < m_Items->size();
            return S_OK;
        }

        STDMETHODIMP
        MoveNext(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            if (m_Next < m_Items->size())
                m_Next++;
            *Value = m_Next < m_Items->size();
            return S_OK;
        }

        STDMETHODIMP
        GetMany(
            UINT32 Capacity,
            wdh::ISimpleHapticsControllerFeedback **Items,
            UINT32 *Actual) override
        {
            if (!Actual || (Capacity && !Items))
                return E_POINTER;
            *Actual = 0;
            while (*Actual < Capacity && m_Next < m_Items->size())
                Hand((*m_Items)[m_Next++].Get(), &Items[(*Actual)++]);
            return S_OK;
        }

    private:
        const FEEDBACK_ITEMS m_Items;
        size_t m_Next = 0;
    };

    class FeedbackList final : public rt::Object<FeedbackList, FEEDBACK_VIEW, wfc::IIterable<wdh::SimpleHapticsControllerFeedback *>>
    {
    public:
        static const wchar_t *ClassName() { return rt::InterfaceName<FEEDBACK_VIEW>::Value; }
        static constexpr ULONG WeakReferenceSlot = 1;

        explicit FeedbackList(
            _In_ FEEDBACK_ITEMS Items) noexcept : m_Items(std::move(Items))
        {
        }

        STDMETHODIMP
        GetAt(
            UINT32 Index,
            wdh::ISimpleHapticsControllerFeedback **Item) override
        {
            if (!Item)
                return E_POINTER;
            *Item = nullptr;
            if (Index >= m_Items->size())
                return E_BOUNDS;
            return Hand((*m_Items)[Index].Get(), Item);
        }

        STDMETHODIMP
        get_Size(
            UINT32 *Size) override
        {
            if (!Size)
                return E_POINTER;
            *Size = (UINT32)m_Items->size();
            return S_OK;
        }

        STDMETHODIMP
        IndexOf(
            wdh::ISimpleHapticsControllerFeedback *Item,
            UINT32 *Index,
            boolean *Found) override
        {
            if (!Index || !Found)
                return E_POINTER;
            *Index = 0;
            *Found = FALSE;
            for (size_t Position = 0; Position < m_Items->size(); Position++)
            {
                if ((*m_Items)[Position].Get() == Item)
                {
                    *Index = (UINT32)Position;
                    *Found = TRUE;
                    break;
                }
            }
            return S_OK;
        }

        STDMETHODIMP
        GetMany(
            UINT32 Start,
            UINT32 Capacity,
            wdh::ISimpleHapticsControllerFeedback **Items,
            UINT32 *Actual) override
        {
            if (!Actual || (Capacity && !Items))
                return E_POINTER;
            *Actual = 0;
            if (Start > m_Items->size())
                return E_BOUNDS;
            for (size_t Position = Start; Position < m_Items->size() && *Actual < Capacity; Position++)
                Hand((*m_Items)[Position].Get(), &Items[(*Actual)++]);
            return S_OK;
        }

        STDMETHODIMP
        First(
            FEEDBACK_CURSOR **Cursor) override
        {
            return rt::MakeAs<FEEDBACK_CURSOR>(new (std::nothrow) FeedbackCursor(m_Items), Cursor);
        }

    private:
        const FEEDBACK_ITEMS m_Items;
    };

    /* The haptics engine of one dial, wrapped by the system SimpleHapticsController */
    class DialHaptics final : public rt::Object<DialHaptics, rdabi::IHapticsSource>
    {
    public:
        static const wchar_t *ClassName() { return L""; }

        DialHaptics(
            _In_ UINT32 Id,
            _In_ FOCUS_REF Focus,
            _In_ const RD_HAPTICS_INFO &Info) noexcept : m_Id(Id), m_Focus(std::move(Focus)), m_Info(Info)
        {
        }

        ~DialHaptics()
        {
            WindowsDeleteString(m_Name);
        }

        HRESULT
        Initialize() noexcept
        {
            WCHAR Text[11];
            HRESULT Status = StringCchPrintfW(Text, ARRAYSIZE(Text), L"%d", (INT)LOWORD(m_Id));
            if (SUCCEEDED(Status))
                Status = WindowsCreateString(Text, (UINT32)wcslen(Text), &m_Name);
            return Status;
        }

        /* WRL classes without a class name answer this */
        STDMETHODIMP
        GetRuntimeClassName(
            HSTRING *Name) override
        {
            if (!Name)
                return E_POINTER;
            *Name = nullptr;
            return E_ILLEGAL_METHOD_CALL;
        }

        STDMETHODIMP
        get_Id(
            HSTRING *Value) override
        {
            return WindowsDuplicateString(m_Name, Value);
        }

        STDMETHODIMP
        get_SupportedFeedback(
            FEEDBACK_VIEW **Value) override
        {
            std::scoped_lock Guard(m_Lock);

            if (!m_Queried)
                LoadWaveforms();
            if (!m_View)
            {
                try
                {
                    m_View = rt::Make<FeedbackList>(std::make_shared<const std::vector<rt::ComPtr<wdh::ISimpleHapticsControllerFeedback>>>(m_Feedback));
                }
                catch (...)
                {
                    return E_OUTOFMEMORY;
                }
                if (!m_View)
                    return E_OUTOFMEMORY;
            }
            return m_View->QueryInterface(__uuidof(FEEDBACK_VIEW), reinterpret_cast<void **>(Value));
        }

        STDMETHODIMP
        get_IsIntensitySupported(
            boolean *Value) override
        {
            *Value = (m_Info.Capabilities & HapticsIntensity) != 0;
            return S_OK;
        }

        STDMETHODIMP
        get_IsPlayCountSupported(
            boolean *Value) override
        {
            *Value = (m_Info.Capabilities & HapticsPlayCount) != 0;
            return S_OK;
        }

        STDMETHODIMP
        get_IsPlayDurationSupported(
            boolean *Value) override
        {
            *Value = FALSE;
            return S_OK;
        }

        STDMETHODIMP
        get_IsReplayPauseIntervalSupported(
            boolean *Value) override
        {
            *Value = (m_Info.Capabilities & HapticsReplayPause) != 0;
            return S_OK;
        }

        STDMETHODIMP
        StopFeedback() override
        {
            if (m_Focus->Get())
            {
                RD_HAPTICS_REPORT Report = {};
                Report.Ordinal = 1;
                Platform().SendHapticsReport(m_Id, sizeof(Report), &Report);
            }
            return S_OK;
        }

        STDMETHODIMP
        SendHapticFeedback(
            wdh::ISimpleHapticsControllerFeedback *Feedback) override
        {
            return Play(Feedback, 1.0, 1, 0);
        }

        STDMETHODIMP
        SendHapticFeedbackWithIntensity(
            wdh::ISimpleHapticsControllerFeedback *Feedback,
            DOUBLE Intensity) override
        {
            return Play(Feedback, Intensity, 1, 0);
        }

        /* The dial cannot time a waveform, so the duration only plays it once */
        STDMETHODIMP
        SendHapticFeedbackForDuration(
            wdh::ISimpleHapticsControllerFeedback *Feedback,
            DOUBLE Intensity,
            wf::TimeSpan Duration) override
        {
            UNREFERENCED_PARAMETER(Duration);
            return Play(Feedback, Intensity, 1, 0);
        }

        STDMETHODIMP
        SendHapticFeedbackForPlayCount(
            wdh::ISimpleHapticsControllerFeedback *Feedback,
            DOUBLE Intensity,
            INT32 PlayCount,
            wf::TimeSpan ReplayPause) override
        {
            return Play(Feedback, Intensity, PlayCount, ReplayPause.Duration);
        }

    private:
        HRESULT
        Play(
            _In_ wdh::ISimpleHapticsControllerFeedback *Feedback,
            _In_ DOUBLE Intensity,
            _In_ INT32 PlayCount,
            _In_ INT64 Pause) noexcept
        {
            rt::ComPtr<rdabi::IHapticsFeedbackOrdinal> Ordered;
            RD_HAPTICS_REPORT Report = {};

            if (Intensity < 0.0 || Intensity > 1.0 || PlayCount < 1)
                return E_INVALIDARG;

            /* Without focus win32k would drop the report anyway */
            if (!m_Focus->Get())
                return S_OK;

            HRESULT Status = Feedback ? Feedback->QueryInterface(__uuidof(rdabi::IHapticsFeedbackOrdinal), Ordered.PutVoid()) : E_POINTER;
            if (SUCCEEDED(Status))
                Status = Ordered->get_Ordinal(&Report.Ordinal);
            if (FAILED(Status))
                return Status;

            Report.Intensity = (INT32)(Intensity * 100.0);
            Report.PlayCount = PlayCount;
            Report.PauseMs = (INT32)(Pause / 10000);
            Platform().SendHapticsReport(m_Id, sizeof(Report), &Report);
            return S_OK;
        }

        /* Asks win32k once for the waveforms the dial can play */
        void
        LoadWaveforms() noexcept
        {
            rt::ComPtr<rdabi::IHapticsFeedbackStatics> Statics;
            const UINT32 Count = m_Info.WaveformCount;

            if (!Count)
                return;
            m_Queried = true;

            auto Query = Platform().GetWaveforms;
            if (!Query)
                return;

            std::unique_ptr<RD_WAVEFORM[]> Entries(new (std::nothrow) RD_WAVEFORM[Count]);
            UINT Bytes = Count * sizeof(RD_WAVEFORM);
            if (!Entries || !Query(m_Id, Entries.get(), &Bytes))
                return;
            if (FAILED(SystemFactory(L"Windows.Devices.Haptics.SimpleHapticsControllerFeedback", Statics)))
                return;

            const UINT32 Returned = std::min<UINT32>(Bytes / sizeof(RD_WAVEFORM), Count);
            for (UINT32 Index = 0; Index < Returned; Index++)
            {
                rt::ComPtr<wdh::ISimpleHapticsControllerFeedback> Feedback;
                wf::TimeSpan Duration;

                Duration.Duration = (INT64)Entries[Index].DurationMs * 10000;
                if (FAILED(Statics->CreateFeedbackInstance(Entries[Index].Ordinal, Entries[Index].Waveform, Duration, Feedback.Put())))
                    return;
                try
                {
                    m_Feedback.push_back(std::move(Feedback));
                }
                catch (...)
                {
                    return;
                }
            }
        }

        const UINT32 m_Id;
        const FOCUS_REF m_Focus;
        const RD_HAPTICS_INFO m_Info;
        HSTRING m_Name = nullptr;
        std::mutex m_Lock;
        bool m_Queried = false;
        std::vector<rt::ComPtr<wdh::ISimpleHapticsControllerFeedback>> m_Feedback;
        rt::ComPtr<FeedbackList> m_View;
    };

    class ObjectProperties final : public rt::Object<ObjectProperties, rdabi::IObjectProperties, rdabi::IObjectProperties2>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Internal.Input.InteractiveObjectProperties"; }
        static constexpr ULONG WeakReferenceSlot = 1;

        ObjectProperties(
            _In_ UINT32 Id,
            _In_ const wf::Rect &Contact,
            _In_ rt::ComPtr<ButtonStateList> Buttons,
            _In_ INT32 Kind,
            _In_ rt::ComPtr<DialHaptics> Haptics) noexcept
            : m_Id(Id), m_Contact(Contact), m_Buttons(std::move(Buttons)), m_Kind(Kind), m_Haptics(std::move(Haptics))
        {
        }

        STDMETHODIMP
        get_ContactRect(
            wf::Rect *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Contact;
            return S_OK;
        }

        STDMETHODIMP
        Reserved7() override
        {
            return E_NOTIMPL;
        }

        STDMETHODIMP
        get_ButtonsState(
            rdabi::IButtonStateList **Value) override
        {
            return m_Buttons->QueryInterface(__uuidof(rdabi::IButtonStateList), reinterpret_cast<void **>(Value));
        }

        STDMETHODIMP
        get_IsCanceled(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = FALSE;
            return S_OK;
        }

        STDMETHODIMP
        get_InteractiveObjectUpdateKind(
            INT32 *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Kind;
            return S_OK;
        }

        STDMETHODIMP
        HasUsage(
            UINT32 Page,
            UINT32 Usage,
            boolean *Value) override
        {
            INT32 Ignored = 0;

            if (!Value)
                return E_POINTER;
            *Value = Platform().QueryUsage(m_Id, 0, (USHORT)Page, (USHORT)Usage, &Ignored) != FALSE;
            return S_OK;
        }

        STDMETHODIMP
        GetUsageValue(
            UINT32 Page,
            UINT32 Usage,
            INT32 *Value) override
        {
            INT32 Read = 0;

            if (!Value)
                return E_POINTER;
            if (!Platform().QueryUsage(m_Id, 0, (USHORT)Page, (USHORT)Usage, &Read))
                return LastErrorResult();
            *Value = Read;
            return S_OK;
        }

        STDMETHODIMP
        get_SimpleHapticsController(
            wdh::ISimpleHapticsController **Value) override
        {
            std::scoped_lock Guard(m_Lock);

            if (!m_Controller)
            {
                rt::ComPtr<rdabi::IHapticsSourceStatics> Statics;
                HRESULT Status = SystemFactory(L"Windows.Devices.Haptics.SimpleHapticsController", Statics);
                if (SUCCEEDED(Status))
                    Status = Statics->CreateHapticsController(m_Haptics.Get(), m_Controller.Put());
                if (FAILED(Status))
                    return Status;
            }
            return Hand(m_Controller.Get(), Value);
        }

    private:
        const UINT32 m_Id;
        const wf::Rect m_Contact;
        const rt::ComPtr<ButtonStateList> m_Buttons;
        const INT32 m_Kind;
        const rt::ComPtr<DialHaptics> m_Haptics;
        std::mutex m_Lock;
        rt::ComPtr<wdh::ISimpleHapticsController> m_Controller;
    };

    /* One sample of the dial, as a message reported it */
    typedef struct _RD_OBJECT_SAMPLE
    {
        UINT32 Id;
        UINT32 InfoId;
        wf::Point Position;
        UINT64 Timestamp;
        bool InContact;
        bool Connected;
        bool Engaged;
    } RD_OBJECT_SAMPLE;

    class ObjectInfo final : public rt::Object<ObjectInfo, rdabi::IObjectInfo>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Internal.Input.InteractiveObjectInfo"; }

        ObjectInfo(
            _In_ const RD_OBJECT_SAMPLE &Sample,
            _In_ rt::ComPtr<ObjectProperties> Properties) noexcept : m_Sample(Sample), m_Properties(std::move(Properties))
        {
        }

        STDMETHODIMP
        get_InteractiveObjectId(
            UINT32 *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Sample.Id;
            return S_OK;
        }

        STDMETHODIMP
        get_Position(
            wf::Point *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Sample.Position;
            return S_OK;
        }

        STDMETHODIMP
        get_ObjectInfoId(
            UINT32 *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Sample.InfoId;
            return S_OK;
        }

        STDMETHODIMP
        get_Timestamp(
            UINT64 *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Sample.Timestamp;
            return S_OK;
        }

        STDMETHODIMP
        get_IsInContact(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Sample.InContact;
            return S_OK;
        }

        STDMETHODIMP
        get_IsConnected(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Sample.Connected;
            return S_OK;
        }

        STDMETHODIMP
        get_IsEngaged(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Sample.Engaged;
            return S_OK;
        }

        STDMETHODIMP
        get_Properties(
            rdabi::IObjectProperties **Value) override
        {
            return m_Properties->QueryInterface(__uuidof(rdabi::IObjectProperties), reinterpret_cast<void **>(Value));
        }

    private:
        const RD_OBJECT_SAMPLE m_Sample;
        const rt::ComPtr<ObjectProperties> m_Properties;
    };

    /* The part every device event argument shares */
    class CommonArgsPart : public rdabi::ICommonArgs
    {
    public:
        using RtInterface = rdabi::ICommonArgs;

        STDMETHODIMP
        get_InteractiveObjectId(
            UINT32 *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Id;
            return S_OK;
        }

        STDMETHODIMP
        get_CurrentInteractiveObjectInfo(
            rdabi::IObjectInfo **Value) override
        {
            return m_Info->QueryInterface(__uuidof(rdabi::IObjectInfo), reinterpret_cast<void **>(Value));
        }

    protected:
        /* The arguments class sits under rt::Object, so it fills this in from its constructor */
        void
        SetCommon(
            _In_ UINT32 Id,
            _In_ rt::ComPtr<ObjectInfo> Info) noexcept
        {
            m_Id = Id;
            m_Info = std::move(Info);
        }

    private:
        UINT32 m_Id = 0;
        rt::ComPtr<ObjectInfo> m_Info;
    };

    class ObjectArgs final : public rt::Object<ObjectArgs, rdabi::IObjectArgs, CommonArgsPart>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Internal.Input.InteractiveObjectEventArgs"; }
        static constexpr ULONG WeakReferenceSlot = 1;

        ObjectArgs(
            _In_ UINT32 Id,
            _In_ rt::ComPtr<ObjectInfo> Info) noexcept
        {
            SetCommon(Id, std::move(Info));
        }
    };

    class ButtonArgs final : public rt::Object<ButtonArgs, rdabi::IButtonArgs, CommonArgsPart>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Internal.Input.InteractiveObjectButtonEventArgs"; }
        static constexpr ULONG WeakReferenceSlot = 1;

        ButtonArgs(
            _In_ UINT32 Id,
            _In_ UINT32 Button,
            _In_ bool Pressed,
            _In_ rt::ComPtr<ObjectInfo> Info) noexcept : m_Button(Button), m_Pressed(Pressed)
        {
            SetCommon(Id, std::move(Info));
        }

        STDMETHODIMP
        get_ButtonId(
            UINT32 *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Button;
            return S_OK;
        }

        STDMETHODIMP
        get_IsPressed(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Pressed;
            return S_OK;
        }

    private:
        const UINT32 m_Button;
        const bool m_Pressed;
    };

    class DeltaArgs final : public rt::Object<DeltaArgs, rdabi::IDeltaArgs, CommonArgsPart>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Internal.Input.InteractiveObjectDeltaEventArgs"; }
        static constexpr ULONG WeakReferenceSlot = 1;

        DeltaArgs(
            _In_ UINT32 Id,
            _In_ UINT32 Component,
            _In_ DOUBLE Delta,
            _In_ rt::ComPtr<ObjectInfo> Info) noexcept : m_Component(Component), m_Delta(Delta)
        {
            SetCommon(Id, std::move(Info));
        }

        STDMETHODIMP
        get_ComponentId(
            UINT32 *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Component;
            return S_OK;
        }

        STDMETHODIMP
        get_Delta(
            DOUBLE *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Delta;
            return S_OK;
        }

    private:
        const UINT32 m_Component;
        const DOUBLE m_Delta;
    };

    /* Raises an event only when someone listens, so no arguments are built for nobody */
    template <class Delegate, class Sender, class Args>
    void
    RaiseIfHeard(
        _In_ rt::EventSource<Delegate> &Event,
        _In_ Sender *Source,
        _In_ Args *Arguments)
    {
        if (!Event.Empty())
            Event.Invoke(Source, Arguments);
    }

    class WheelCaps final : public rt::Object<WheelCaps, rdabi::IWheelCaps>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Internal.Input.InteractiveObjectWheelCapabilities"; }

        STDMETHODIMP
        get_WheelsCount(
            UINT32 *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = 0;
            return S_OK;
        }

        STDMETHODIMP
        add_WheelRotated(
            rdabi::IWheelHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_Rotated.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_WheelRotated(
            EventRegistrationToken Token) override
        {
            return m_Rotated.Remove(Token);
        }

    private:
        rt::EventSource<rdabi::IWheelHandler> m_Rotated;
    };

    class SliderCaps final : public rt::Object<SliderCaps, rdabi::ISliderCaps>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Internal.Input.InteractiveObjectSliderCapabilities"; }

        STDMETHODIMP
        get_SlidersCount(
            UINT32 *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = 0;
            return S_OK;
        }

        STDMETHODIMP
        add_SliderMoved(
            rdabi::ISliderHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_Moved.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_SliderMoved(
            EventRegistrationToken Token) override
        {
            return m_Moved.Remove(Token);
        }

    private:
        rt::EventSource<rdabi::ISliderHandler> m_Moved;
    };

    class DialCaps final : public rt::Object<DialCaps, rdabi::IDialCaps>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Internal.Input.InteractiveObjectDialCapabilities"; }

        explicit DialCaps(
            _In_ FOCUS_REF Focus) noexcept : m_Focus(std::move(Focus))
        {
        }

        STDMETHODIMP
        get_DialsCount(
            UINT32 *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = 1;
            return S_OK;
        }

        STDMETHODIMP
        get_RotationResolution(
            DOUBLE *Value) override
        {
            std::scoped_lock Guard(m_Lock);

            if (!Value)
                return E_POINTER;
            *Value = m_Resolution;
            return S_OK;
        }

        STDMETHODIMP
        put_RotationResolution(
            DOUBLE Value) override
        {
            std::scoped_lock Guard(m_Lock);

            m_Resolution = Value;
            return m_Focus->Get() ? PushSettings() : S_OK;
        }

        STDMETHODIMP
        get_HapticsMode(
            INT32 *Value) override
        {
            std::scoped_lock Guard(m_Lock);

            if (!Value)
                return E_POINTER;
            *Value = m_Mode;
            return S_OK;
        }

        STDMETHODIMP
        put_HapticsMode(
            INT32 Value) override
        {
            std::scoped_lock Guard(m_Lock);

            m_Mode = Value;
            return m_Focus->Get() ? PushSettings() : S_OK;
        }

        STDMETHODIMP
        add_DialRotated(
            rdabi::IDialHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_Rotated.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_DialRotated(
            EventRegistrationToken Token) override
        {
            return m_Rotated.Remove(Token);
        }

        /* Tells win32k the step and feel the app asked for, once the dial is ours */
        HRESULT
        Apply()
        {
            std::scoped_lock Guard(m_Lock);
            return PushSettings();
        }

        DOUBLE
        Resolution()
        {
            std::scoped_lock Guard(m_Lock);
            return m_Resolution;
        }

        void
        Rotated(
            _In_ rdabi::IDeltaArgs *Arguments)
        {
            RaiseIfHeard(m_Rotated, static_cast<rdabi::IDialCaps *>(this), Arguments);
        }

    private:
        /* Caller holds m_Lock; modes other than on and off leave win32k alone */
        HRESULT
        PushSettings() noexcept
        {
            const UINT Angle = (UINT)(INT)(m_Resolution * 100.0);

            if (m_Mode != RdHapticsOff && m_Mode != RdHapticsOn)
                return S_OK;
            if (!Platform().SetRotationAngle(0, 0, m_Mode == RdHapticsOff, Angle, 0))
                return LastErrorResult();
            return S_OK;
        }

        const FOCUS_REF m_Focus;
        std::mutex m_Lock;
        DOUBLE m_Resolution = DefaultResolution;
        INT32 m_Mode = RdHapticsOn;
        rt::EventSource<rdabi::IDialHandler> m_Rotated;
    };

    class ButtonCaps final : public rt::Object<ButtonCaps, rdabi::IButtonCaps, rdabi::IButtonCaps2>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Internal.Input.InteractiveObjectButtonCapabilities"; }
        static constexpr ULONG WeakReferenceSlot = 1;

        STDMETHODIMP
        get_ButtonsCount(
            UINT32 *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = 1;
            return S_OK;
        }

        STDMETHODIMP
        add_ButtonPressed(
            rdabi::IButtonHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_Pressed.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_ButtonPressed(
            EventRegistrationToken Token) override
        {
            return m_Pressed.Remove(Token);
        }

        STDMETHODIMP
        add_ButtonReleased(
            rdabi::IButtonHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_Released.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_ButtonReleased(
            EventRegistrationToken Token) override
        {
            return m_Released.Remove(Token);
        }

        STDMETHODIMP
        add_ButtonHolding(
            rdabi::IButtonHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_Holding.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_ButtonHolding(
            EventRegistrationToken Token) override
        {
            return m_Holding.Remove(Token);
        }

        void
        Pressed(
            _In_ rdabi::IButtonArgs *Arguments)
        {
            RaiseIfHeard(m_Pressed, static_cast<rdabi::IButtonCaps *>(this), Arguments);
        }

        void
        Released(
            _In_ rdabi::IButtonArgs *Arguments)
        {
            RaiseIfHeard(m_Released, static_cast<rdabi::IButtonCaps *>(this), Arguments);
        }

        void
        Holding(
            _In_ rdabi::IButtonArgs *Arguments)
        {
            RaiseIfHeard(m_Holding, static_cast<rdabi::IButtonCaps *>(this), Arguments);
        }

    private:
        rt::EventSource<rdabi::IButtonHandler> m_Pressed;
        rt::EventSource<rdabi::IButtonHandler> m_Released;
        rt::EventSource<rdabi::IButtonHandler> m_Holding;
    };

    class PointerCaps final : public rt::Object<PointerCaps, rdabi::IPointerCaps>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Internal.Input.InteractiveObjectPointerCapabilities"; }

        STDMETHODIMP
        get_IsOnScreenSupported(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = FALSE;
            return S_OK;
        }

        STDMETHODIMP
        add_ContactStarted(
            rdabi::IPointerHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_Started.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_ContactStarted(
            EventRegistrationToken Token) override
        {
            return m_Started.Remove(Token);
        }

        STDMETHODIMP
        add_ContactRemoved(
            rdabi::IPointerHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_Removed.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_ContactRemoved(
            EventRegistrationToken Token) override
        {
            return m_Removed.Remove(Token);
        }

        STDMETHODIMP
        add_ObjectMoved(
            rdabi::IPointerHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_Moved.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_ObjectMoved(
            EventRegistrationToken Token) override
        {
            return m_Moved.Remove(Token);
        }

        STDMETHODIMP
        add_ObjectEntered(
            rdabi::IPointerHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_Entered.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_ObjectEntered(
            EventRegistrationToken Token) override
        {
            return m_Entered.Remove(Token);
        }

        STDMETHODIMP
        add_ObjectExited(
            rdabi::IPointerHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_Exited.Add(Handler, Token);
        }

        /* Windows takes the token out of the moved list here, so an exited handler stays registered */
        STDMETHODIMP
        remove_ObjectExited(
            EventRegistrationToken Token) override
        {
            return m_Moved.Remove(Token);
        }

        void
        ContactStarted(
            _In_ rdabi::IObjectArgs *Arguments)
        {
            RaiseIfHeard(m_Started, static_cast<rdabi::IPointerCaps *>(this), Arguments);
        }

        void
        ContactRemoved(
            _In_ rdabi::IObjectArgs *Arguments)
        {
            RaiseIfHeard(m_Removed, static_cast<rdabi::IPointerCaps *>(this), Arguments);
        }

        void
        ObjectMoved(
            _In_ rdabi::IObjectArgs *Arguments)
        {
            RaiseIfHeard(m_Moved, static_cast<rdabi::IPointerCaps *>(this), Arguments);
        }

    private:
        rt::EventSource<rdabi::IPointerHandler> m_Started;
        rt::EventSource<rdabi::IPointerHandler> m_Removed;
        rt::EventSource<rdabi::IPointerHandler> m_Moved;
        rt::EventSource<rdabi::IPointerHandler> m_Entered;
        rt::EventSource<rdabi::IPointerHandler> m_Exited;
    };

    class InteractiveDevice final : public rt::Object<InteractiveDevice, rdabi::IDevice>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Internal.Input.InteractiveObjectDevice"; }

        explicit InteractiveDevice(
            _In_ UINT32 Id) noexcept : m_Id(Id)
        {
        }

        HRESULT
        Initialize() noexcept
        {
            m_Focus = std::shared_ptr<DeviceFocus>(new (std::nothrow) DeviceFocus());
            if (!m_Focus)
                return E_OUTOFMEMORY;

            m_Wheel = rt::Make<WheelCaps>();
            m_Slider = rt::Make<SliderCaps>();
            m_Dial = rt::Make<DialCaps>(m_Focus);
            m_Buttons = rt::Make<ButtonCaps>();
            m_Pointer = rt::Make<PointerCaps>();
            return (m_Wheel && m_Slider && m_Dial && m_Buttons && m_Pointer) ? S_OK : E_OUTOFMEMORY;
        }

        STDMETHODIMP
        get_InteractiveObjectId(
            UINT32 *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Id;
            return S_OK;
        }

        STDMETHODIMP
        add_Engaged(
            rdabi::IDeviceHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_Engaged.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_Engaged(
            EventRegistrationToken Token) override
        {
            return m_Engaged.Remove(Token);
        }

        STDMETHODIMP
        add_Disengaged(
            rdabi::IDeviceHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_Disengaged.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_Disengaged(
            EventRegistrationToken Token) override
        {
            return m_Disengaged.Remove(Token);
        }

        STDMETHODIMP
        add_CaptureLost(
            rdabi::IDeviceHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_FocusLost.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_CaptureLost(
            EventRegistrationToken Token) override
        {
            return m_FocusLost.Remove(Token);
        }

        STDMETHODIMP
        add_CaptureAcquired(
            rdabi::IDeviceHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_FocusGained.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_CaptureAcquired(
            EventRegistrationToken Token) override
        {
            return m_FocusGained.Remove(Token);
        }

        STDMETHODIMP
        GetWheelCapabilities(
            rdabi::IWheelCaps **Caps) override
        {
            return m_Wheel->QueryInterface(__uuidof(rdabi::IWheelCaps), reinterpret_cast<void **>(Caps));
        }

        STDMETHODIMP
        GetSliderCapabilities(
            rdabi::ISliderCaps **Caps) override
        {
            return m_Slider->QueryInterface(__uuidof(rdabi::ISliderCaps), reinterpret_cast<void **>(Caps));
        }

        STDMETHODIMP
        GetDialCapabilities(
            rdabi::IDialCaps **Caps) override
        {
            return m_Dial->QueryInterface(__uuidof(rdabi::IDialCaps), reinterpret_cast<void **>(Caps));
        }

        STDMETHODIMP
        GetButtonCapabilities(
            rdabi::IButtonCaps **Caps) override
        {
            return m_Buttons->QueryInterface(__uuidof(rdabi::IButtonCaps), reinterpret_cast<void **>(Caps));
        }

        STDMETHODIMP
        GetPointerCapabilities(
            rdabi::IPointerCaps **Caps) override
        {
            return m_Pointer->QueryInterface(__uuidof(rdabi::IPointerCaps), reinterpret_cast<void **>(Caps));
        }

        /* Promotion 1 and 2 pass through as focus modes; anything else asks for mode 0 */
        STDMETHODIMP
        SetInteractiveObjectFocus(
            UINT64 InputSink,
            INT32 Promotion) override
        {
            const UINT Mode = (Promotion == 1 || Promotion == 2) ? (UINT)Promotion : 0;

            if (!Platform().SetFocus(0, Mode, InputSink))
                return LastErrorResult();
            return S_OK;
        }

        /* Handles one message of the input sink window; failure lets DefWindowProc have it */
        HRESULT
        OnMessage(
            _In_ UINT Message,
            _In_ WPARAM WParam,
            _In_ LPARAM LParam)
        {
            const UINT Source = (UINT)WParam;
            RD_CONTROL_INFO Control = {};

            {
                std::scoped_lock Guard(m_Focus->Lock);
                if (Message == RdMsgFocusGained)
                    m_Focus->Focused = true;
                else if (Message == RdMsgFocusLost)
                    m_Focus->Focused = false;
            }

            if (Message != RdMsgFocusLost && !m_Focus->Get())
                return E_FAIL;
            if (!Platform().GetControlInfo(Source, &Control))
                return LastErrorResult();

            switch (Message)
            {
                case RdMsgEngaged:
                    return RaiseDevice(m_Engaged, Source, Control, RdKindEngaged);
                case RdMsgDisengaged:
                    return RaiseDevice(m_Disengaged, Source, Control, RdKindDisengaged);
                case RdMsgFocusGained:
                {
                    const HRESULT Status = m_Dial->Apply();
                    return FAILED(Status) ? Status : RaiseDevice(m_FocusGained, Source, Control, RdKindFocusGained);
                }
                case RdMsgFocusLost:
                    return RaiseDevice(m_FocusLost, Source, Control, RdKindFocusLost);
                case RdMsgIgnoredFirst:
                case RdMsgIgnoredLast:
                    return S_OK;
                case RdMsgRotated:
                    return OnRotated(Source, Control, (INT)LParam);
                case RdMsgButtonUp:
                case RdMsgButtonDown:
                case RdMsgButtonHeld:
                    return OnButton(Message, Source, Control, LOWORD(LParam));
                case RdMsgContactDown:
                case RdMsgContactUp:
                case RdMsgContactMoved:
                    return OnContact(Message, Source, Control);
                default:
                    return E_FAIL;
            }
        }

    private:
        /* Builds the object info of one message from what win32k reports about the sample and the device */
        HRESULT
        Describe(
            _In_ UINT Source,
            _In_ const RD_CONTROL_INFO &Control,
            _In_ INT32 Kind,
            _Out_ rt::ComPtr<ObjectInfo> &Info)
        {
            RD_DEVICE_INFO Device = {};
            RD_OBJECT_SAMPLE Sample = {};
            std::vector<rt::ComPtr<rdabi::IButtonState>> States;

            Sample.Timestamp = GetTickCount();
            Sample.Id = LOWORD(Source);
            Sample.InfoId = HIWORD(Source);
            Sample.Position.X = (FLOAT)Control.X;
            Sample.Position.Y = (FLOAT)Control.Y;
            Sample.InContact = (Control.Flags & FlagInContact) != 0;
            Sample.Connected = true;
            Sample.Engaged = (Control.Flags & FlagEngaged) != 0;

            if (!Platform().GetDeviceInfo(LOWORD(Source), &Device))
                return LastErrorResult();

            /* The contact is the device's size centered on the sample */
            const FLOAT Width = (FLOAT)(UINT)(Device.Bounds.right - Device.Bounds.left);
            const FLOAT Height = (FLOAT)(UINT)(Device.Bounds.bottom - Device.Bounds.top);
            const wf::Rect Contact = { Sample.Position.X - Width * 0.5f, Sample.Position.Y - Height * 0.5f, Width, Height };

            const UINT32 Count = std::min(Device.ButtonCount, MaxButtons);
            try
            {
                for (UINT32 Index = 0; Index < Count; Index++)
                {
                    const UINT32 Mask = FirstButtonFlag << Index;
                    rt::ComPtr<ButtonState> State = rt::Make<ButtonState>(Index + 1, (Control.Flags & Mask) == Mask);
                    if (!State)
                        return E_OUTOFMEMORY;
                    States.emplace_back(State.Get());
                }
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }

            rt::ComPtr<DialHaptics> Haptics = rt::Make<DialHaptics>(Source, m_Focus, Device.Haptics);
            if (!Haptics)
                return E_OUTOFMEMORY;
            const HRESULT Status = Haptics->Initialize();
            if (FAILED(Status))
                return Status;

            rt::ComPtr<ButtonStateList> Buttons = rt::Make<ButtonStateList>(std::move(States));
            if (!Buttons)
                return E_OUTOFMEMORY;
            rt::ComPtr<ObjectProperties> Properties = rt::Make<ObjectProperties>(Source, Contact, Buttons, Kind, Haptics);
            if (!Properties)
                return E_OUTOFMEMORY;
            Info = rt::Make<ObjectInfo>(Sample, Properties);
            return Info ? S_OK : E_OUTOFMEMORY;
        }

        HRESULT
        RaiseDevice(
            _In_ rt::EventSource<rdabi::IDeviceHandler> &Event,
            _In_ UINT Source,
            _In_ const RD_CONTROL_INFO &Control,
            _In_ INT32 Kind)
        {
            rt::ComPtr<ObjectInfo> Info;
            HRESULT Status = Describe(Source, Control, Kind, Info);
            if (FAILED(Status))
                return Status;

            rt::ComPtr<ObjectArgs> Arguments = rt::Make<ObjectArgs>(LOWORD(Source), Info);
            if (!Arguments)
                return E_OUTOFMEMORY;
            Event.Invoke(static_cast<rdabi::IDevice *>(this), static_cast<rdabi::IObjectArgs *>(Arguments.Get()));
            return S_OK;
        }

        /* Rounds the reported angle to whole steps of the resolution; turns smaller than a step are dropped */
        HRESULT
        OnRotated(
            _In_ UINT Source,
            _In_ const RD_CONTROL_INFO &Control,
            _In_ INT Hundredths)
        {
            const DOUBLE Reported = Hundredths / 100.0;
            const DOUBLE Magnitude = fabs(Reported);
            const DOUBLE Step = m_Dial->Resolution();

            if (Magnitude < Step)
                return S_OK;

            const DOUBLE Biased = Magnitude + Step / 2.0;
            DOUBLE Snapped = Biased - fmod(Biased, Step);
            if (Reported < 0.0)
                Snapped = -Snapped;

            rt::ComPtr<ObjectInfo> Info;
            HRESULT Status = Describe(Source, Control, RdKindRotated, Info);
            if (FAILED(Status))
                return Status;

            rt::ComPtr<DeltaArgs> Arguments = rt::Make<DeltaArgs>(LOWORD(Source), 0u, Snapped, Info);
            if (!Arguments)
                return E_OUTOFMEMORY;
            m_Dial->Rotated(Arguments.Get());
            return S_OK;
        }

        HRESULT
        OnButton(
            _In_ UINT Message,
            _In_ UINT Source,
            _In_ const RD_CONTROL_INFO &Control,
            _In_ UINT32 Button)
        {
            const INT32 Kind = Message == RdMsgButtonUp ? RdKindButtonUp : (Message == RdMsgButtonDown ? RdKindButtonDown : RdKindButtonHeld);
            rt::ComPtr<ObjectInfo> Info;

            HRESULT Status = Describe(Source, Control, Kind, Info);
            if (FAILED(Status))
                return Status;

            rt::ComPtr<ButtonArgs> Arguments = rt::Make<ButtonArgs>(LOWORD(Source), Button, Message != RdMsgButtonUp, Info);
            if (!Arguments)
                return E_OUTOFMEMORY;
            if (Message == RdMsgButtonUp)
                m_Buttons->Released(Arguments.Get());
            else if (Message == RdMsgButtonDown)
                m_Buttons->Pressed(Arguments.Get());
            else
                m_Buttons->Holding(Arguments.Get());
            return S_OK;
        }

        HRESULT
        OnContact(
            _In_ UINT Message,
            _In_ UINT Source,
            _In_ const RD_CONTROL_INFO &Control)
        {
            const INT32 Kind = Message == RdMsgContactDown ? RdKindContactDown : (Message == RdMsgContactUp ? RdKindContactUp : RdKindMoved);
            rt::ComPtr<ObjectInfo> Info;

            HRESULT Status = Describe(Source, Control, Kind, Info);
            if (FAILED(Status))
                return Status;

            rt::ComPtr<ObjectArgs> Arguments = rt::Make<ObjectArgs>(LOWORD(Source), Info);
            if (!Arguments)
                return E_OUTOFMEMORY;
            if (Message == RdMsgContactDown)
                m_Pointer->ContactStarted(Arguments.Get());
            else if (Message == RdMsgContactUp)
                m_Pointer->ContactRemoved(Arguments.Get());
            else
                m_Pointer->ObjectMoved(Arguments.Get());
            return S_OK;
        }

        const UINT32 m_Id;
        FOCUS_REF m_Focus;
        rt::ComPtr<WheelCaps> m_Wheel;
        rt::ComPtr<SliderCaps> m_Slider;
        rt::ComPtr<DialCaps> m_Dial;
        rt::ComPtr<ButtonCaps> m_Buttons;
        rt::ComPtr<PointerCaps> m_Pointer;
        rt::EventSource<rdabi::IDeviceHandler> m_Engaged;
        rt::EventSource<rdabi::IDeviceHandler> m_Disengaged;
        rt::EventSource<rdabi::IDeviceHandler> m_FocusLost;
        rt::EventSource<rdabi::IDeviceHandler> m_FocusGained;
    };

    const WCHAR SinkClassName[] = L"InteractiveObjectDeviceManagerServer";
    std::atomic<ATOM> SinkClass{ 0 };

    HINSTANCE
    ThisModule() noexcept
    {
        HMODULE Module = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(&ThisModule), &Module);
        return Module;
    }

    /* Owns the message only window whose handle is the input sink token win32k sends dial messages to */
    class DeviceManager final : public rt::Object<DeviceManager, rdabi::IDeviceManager>
    {
    public:
        static const wchar_t *ClassName() { return rdabi::DeviceManagerClass; }

        ~DeviceManager()
        {
            if (m_Window)
                SendMessageW(m_Window, WM_CLOSE, 0, 0);
        }

        STDMETHODIMP
        get_InputSinkToken(
            UINT64 *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = (UINT64)(ULONG_PTR)m_Window;
            return S_OK;
        }

        STDMETHODIMP
        GetInteractiveObjectDevice(
            UINT32 Id,
            rdabi::IDevice **Device) override
        {
            if (!Device)
                return E_POINTER;
            *Device = nullptr;

            rt::ComPtr<InteractiveDevice> Created = rt::Make<InteractiveDevice>(Id);
            HRESULT Status = Created ? Created->Initialize() : E_OUTOFMEMORY;
            if (FAILED(Status))
                return Status;

            {
                std::scoped_lock Guard(m_Lock);
                m_Device = Created;
            }
            *Device = Created.Detach();
            return S_OK;
        }

        /* Exclusive access is not a separate mode; every device is handed out the same way */
        STDMETHODIMP
        GetInteractiveObjectDeviceExclusive(
            UINT32 Id,
            boolean Exclusive,
            rdabi::IDevice **Device) override
        {
            UNREFERENCED_PARAMETER(Exclusive);
            return GetInteractiveObjectDevice(Id, Device);
        }

        STDMETHODIMP
        ProcessEvents() override
        {
            return m_Window ? S_OK : CreateSink();
        }

    private:
        HRESULT
        CreateSink() noexcept
        {
            const HINSTANCE Module = ThisModule();

            if (!SinkClass.load())
            {
                WNDCLASSEXW Class = {};
                Class.cbSize = sizeof(Class);
                Class.lpfnWndProc = SinkProc;
                Class.cbWndExtra = sizeof(LONG_PTR);
                Class.hInstance = Module;
                Class.lpszClassName = SinkClassName;
                SinkClass.store(RegisterClassExW(&Class));
            }

            /* WM_CREATE stores the window and its thread in this object */
            if (!CreateWindowExW(WS_EX_NOACTIVATE, SinkClassName, L"WndProcListner", WS_POPUP, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
                                 CW_USEDEFAULT, HWND_MESSAGE, nullptr, Module, this))
            {
                return LastErrorResult();
            }
            return S_OK;
        }

        HRESULT
        Route(
            _In_ UINT Message,
            _In_ WPARAM WParam,
            _In_ LPARAM LParam)
        {
            rt::ComPtr<InteractiveDevice> Target;
            {
                std::scoped_lock Guard(m_Lock);
                Target = m_Device;
            }
            return Target ? Target->OnMessage(Message, WParam, LParam) : E_FAIL;
        }

        static LRESULT CALLBACK
        SinkProc(
            _In_ HWND Window,
            _In_ UINT Message,
            _In_ WPARAM WParam,
            _In_ LPARAM LParam)
        {
            DeviceManager *Owner;

            if (Message == WM_CREATE)
            {
                Owner = static_cast<DeviceManager *>(reinterpret_cast<CREATESTRUCTW *>(LParam)->lpCreateParams);
                SetWindowLongPtrW(Window, 0, (LONG_PTR)Owner);
                Owner->m_Window = Window;
                Owner->m_Thread = GetCurrentThreadId();
            }
            else
            {
                Owner = reinterpret_cast<DeviceManager *>(GetWindowLongPtrW(Window, 0));
                if (Message == WM_ACTIVATE)
                    return 0;
                if (Message == WM_DESTROY && Owner)
                {
                    SetWindowLongPtrW(Window, 0, 0);
                    Owner->m_Window = nullptr;
                    Owner->m_Thread = 0;
                }
            }

            if (Owner && SUCCEEDED(Owner->Route(Message, WParam, LParam)))
                return 0;
            return DefWindowProcW(Window, Message, WParam, LParam);
        }

        std::mutex m_Lock;
        rt::ComPtr<InteractiveDevice> m_Device;
        HWND m_Window = nullptr;
        DWORD m_Thread = 0;
    };

    class DeviceManagerStatics final : public rt::ActivationFactory<DeviceManagerStatics, rdabi::IDeviceManagerStatics>
    {
    public:
        static const wchar_t *ClassName() { return rdabi::DeviceManagerClass; }

        STDMETHODIMP
        GetInteractiveObjectDeviceManager(
            rdabi::IDeviceManager **Manager) override
        {
            return rt::MakeAs<rdabi::IDeviceManager>(new (std::nothrow) DeviceManager(), Manager);
        }
    };
}

/* Without the dial exports in user32 the class is not there, which is what RadialController.IsSupported reports */
HRESULT
CwCreateInteractiveObjectDeviceManagerFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    *Factory = nullptr;
    if (!PlatformPresent())
        return CLASS_E_CLASSNOTAVAILABLE;
    return rt::CreateFactory<DeviceManagerStatics>(Factory);
}
