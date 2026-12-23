/*
 * PROJECT:     ReactOS Windows.UI
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.Devices.Haptics.InputHapticsManager and the private SimpleHapticsController factories
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.ui.hpp"
#include <windows.devices.haptics.h>

#include <deque>
#include <unordered_map>

namespace wdh = ABI::Windows::Devices::Haptics;

namespace cwabi
{
    enum HapticDeviceType : INT32
    {
        HapticDeviceType_None = 0,
        HapticDeviceType_Generic = 1,
        HapticDeviceType_Pen = 2,
        HapticDeviceType_Touchpad = 3,
        HapticDeviceType_Mouse = 4
    };

    typedef struct _CW_HAPTICS_OVERRIDE_TOKEN
    {
        INT64 Value;
    } CW_HAPTICS_OVERRIDE_TOKEN;

    /* Windows.Devices.Haptics.InputHapticsManager */
    struct __declspec(uuid("040e91df-bb3a-507c-9e25-a2d2c685b2e5")) __declspec(novtable) IInputHapticsManager : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_ThreadId(UINT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_CurrentHapticsControllerDeviceType(HapticDeviceType *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_CurrentHapticsController(wdh::ISimpleHapticsController **Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE TrySendHapticWaveform(UINT16 Waveform, UINT16 Fallback, boolean *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE TrySendHapticWaveformWithIntensity(UINT16 Waveform, UINT16 Fallback, DOUBLE Intensity, boolean *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE TrySendHapticWaveformForDuration(UINT16 Waveform, UINT16 Fallback, DOUBLE Intensity, wf::TimeSpan Duration,
                                                                           boolean *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE TrySendHapticWaveformForPlayCount(UINT16 Waveform, UINT16 Fallback, DOUBLE Intensity, INT32 PlayCount,
                                                                            wf::TimeSpan ReplayPause, boolean *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE TryStopFeedback(boolean *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetOverrideHapticsController(HapticDeviceType Type, wdh::ISimpleHapticsController *Controller,
                                                                       CW_HAPTICS_OVERRIDE_TOKEN *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE ClearOverrideHapticsController(CW_HAPTICS_OVERRIDE_TOKEN Token) = 0;
    };

    struct __declspec(uuid("7bb40f77-e187-5322-844e-aa58223c281a")) __declspec(novtable) IInputHapticsManagerStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE IsSupported(boolean *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE IsHapticDevicePresent(boolean *Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetForCurrentThread(IInputHapticsManager **Result) = 0;
        virtual HRESULT STDMETHODCALLTYPE TryGetForThread(UINT32 ThreadId, IInputHapticsManager **Result) = 0;
    };

    /* Windows.Devices.Input.PenDevice */
    struct __declspec(uuid("9dfbbe01-0966-5180-bcb4-b85060e39479")) __declspec(novtable) IPenDeviceStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetFromPointerId(UINT32 PointerId, IInspectable **Device) = 0;
    };

    struct __declspec(uuid("0207d327-7fb8-5566-8c34-f8342037b7f9")) __declspec(novtable) IPenDevice2 : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_SimpleHapticsController(wdh::ISimpleHapticsController **Value) = 0;
    };

    /* Per device kind haptics switches from the input settings */
    struct __declspec(novtable) IHapticFeedbackSettings : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_IsPenHapticsPresent(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE Reserved7() = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsPenHapticsEnabled(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE Reserved9() = 0;
        virtual HRESULT STDMETHODCALLTYPE Reserved10() = 0;
        virtual HRESULT STDMETHODCALLTYPE Reserved11() = 0;
        virtual HRESULT STDMETHODCALLTYPE Reserved12() = 0;
        virtual HRESULT STDMETHODCALLTYPE Reserved13() = 0;
        virtual HRESULT STDMETHODCALLTYPE Reserved14() = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsTouchpadHapticsPresent(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE Reserved16() = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsTouchpadHapticsEnabled(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE Reserved18() = 0;
        virtual HRESULT STDMETHODCALLTYPE Reserved19() = 0;
        virtual HRESULT STDMETHODCALLTYPE Reserved20() = 0;
        virtual HRESULT STDMETHODCALLTYPE Reserved21() = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsMouseHapticsPresent(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE Reserved23() = 0;
        virtual HRESULT STDMETHODCALLTYPE get_IsMouseHapticsEnabled(boolean *Value) = 0;
    };

    struct __declspec(uuid("20fd5f90-5d34-5d55-a565-41ae615bbacd")) __declspec(novtable) IDeviceSettingsStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetHapticFeedbackSettings(IHapticFeedbackSettings **Settings) = 0;
    };

    struct __declspec(uuid("0e929425-9118-5f26-a73d-73b879f9de3d")) __declspec(novtable) IHapticDeviceStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE GetHapticsController(HANDLE Device, wdh::ISimpleHapticsController **Controller) = 0;
    };

    /* Haptics drivers hand their controllers to the system through these */
    struct __declspec(uuid("36aefd67-73ff-11e6-a60e-2c27d7404e85")) __declspec(novtable) ISimpleHapticsControllerPrivate : wdh::ISimpleHapticsController
    {
    };

    struct __declspec(uuid("36aefd68-73ff-11e6-a60e-2c27d7404e85")) __declspec(novtable) ISimpleHapticsControllerPrivateStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreateHapticsController(ISimpleHapticsControllerPrivate *Source, wdh::ISimpleHapticsController **Controller) = 0;
    };

    struct __declspec(uuid("36aefd69-73ff-11e6-a60e-2c27d7404e85")) __declspec(novtable) ISimpleHapticsControllerFeedbackPrivateStatics : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE CreateFeedbackInstance(UINT16 Ordinal, UINT16 Waveform, wf::TimeSpan Duration,
                                                                 wdh::ISimpleHapticsControllerFeedback **Feedback) = 0;
    };

    struct __declspec(uuid("c21768be-3673-4921-abd3-11f006413e50")) __declspec(novtable) ISimpleHapticsControllerFeedbackPrivate : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_Ordinal(UINT16 *Value) = 0;
    };
}

namespace
{
    typedef wfc::IVectorView<wdh::SimpleHapticsControllerFeedback *> FEEDBACK_LIST;

    const UINT16 ClickWaveform = 0x1003;
    const UINT16 HoverWaveform = 0x1008;
    const UINT16 InkWaveform = 0x100b;

    /* How long an override or the last input keeps choosing the controller */
    const DWORD RecentInputMs = 1000;

    /* What GetLatestInputMessageData fills in */
    typedef struct _CW_LATEST_INPUT
    {
        UINT64 Size;
        UINT64 Reserved0;
        UINT Message;
        UINT Reserved1;
        WPARAM WParam;
        LPARAM LParam;
        DWORD Time;
        DWORD Reserved2;
        UINT64 Reserved3;
        DWORD Source;
        DWORD Reserved4;
        HANDLE Device;
        BYTE Reserved5[24];
    } CW_LATEST_INPUT;

    static_assert(sizeof(CW_LATEST_INPUT) == 96, "latest input data is 96 bytes");

    const DWORD SourcePen = 0x8;
    const DWORD SourceMouse = 0x2;
    const DWORD SourceTouchpad = 0x10;

    typedef BOOL (WINAPI *PFN_LATEST_INPUT)(CW_LATEST_INPUT *Data);
    typedef UINT (WINAPI *PFN_PROMOTED_POINTER)(UINT Message);

    FARPROC
    UserExport(
        _In_ LPCSTR Name)
    {
        HMODULE User32 = GetModuleHandleW(L"user32.dll");
        return User32 ? GetProcAddress(User32, Name) : nullptr;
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

    /* The input settings object, looked up once and kept for the process */
    std::atomic<cwabi::IHapticFeedbackSettings *> CachedSettings{ nullptr };

    HRESULT
    FeedbackSettings(
        _Out_ rt::ComPtr<cwabi::IHapticFeedbackSettings> &Settings)
    {
        cwabi::IHapticFeedbackSettings *Known = CachedSettings.load();
        if (!Known)
        {
            rt::ComPtr<cwabi::IDeviceSettingsStatics> Statics;
            cwabi::IHapticFeedbackSettings *Created = nullptr;

            HRESULT Status = SystemFactory(L"Windows.Internal.Devices.Input.DeviceSettings", Statics);
            if (SUCCEEDED(Status))
                Status = Statics->GetHapticFeedbackSettings(&Created);
            if (FAILED(Status))
                return Status;

            if (CachedSettings.compare_exchange_strong(Known, Created))
                Known = Created;
            else if (Created)
                Created->Release();
        }
        Settings = Known;
        return S_OK;
    }

    bool
    IsSet(
        _In_ HRESULT Status,
        _In_ boolean Value)
    {
        return SUCCEEDED(Status) && Value;
    }

    /* Waveforms that tap once, waveforms that keep playing, and the rest */
    enum WAVEFORM_KIND
    {
        WaveformDiscrete,
        WaveformContinuous,
        WaveformUnknown
    };

    WAVEFORM_KIND
    KindOf(
        _In_ UINT16 Waveform)
    {
        if (Waveform == 0x1003 || (Waveform >= 0x1006 && Waveform <= 0x100a) || (Waveform >= 0x1012 && Waveform <= 0x1015))
            return WaveformDiscrete;
        if (Waveform == 0x1004 || Waveform == 0x1005 || (Waveform >= 0x100b && Waveform <= 0x1011))
            return WaveformContinuous;
        return WaveformUnknown;
    }

    struct HAPTICS_TARGET
    {
        cwabi::HapticDeviceType Type = cwabi::HapticDeviceType_None;
        rt::ComPtr<wdh::ISimpleHapticsController> Controller;
    };

    struct HAPTICS_OVERRIDE
    {
        cwabi::HapticDeviceType Type;
        rt::ComPtr<wdh::ISimpleHapticsController> Controller;
        INT64 Token;
        DWORD Created;
    };

    std::atomic<INT64> NextOverrideToken{ 0 };

    enum SEND_KIND
    {
        SendOnce,
        SendWithIntensity,
        SendForDuration,
        SendForPlayCount
    };

    struct SEND_REQUEST
    {
        SEND_KIND Kind;
        DOUBLE Intensity;
        wf::TimeSpan Duration;
        INT32 PlayCount;
        wf::TimeSpan Pause;
    };

    class InputHapticsManager final : public rt::Object<InputHapticsManager, cwabi::IInputHapticsManager>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Devices.Haptics.InputHapticsManager"; }

        InputHapticsManager() noexcept : m_ThreadId(GetCurrentThreadId())
        {
        }

        DWORD
        ThreadId() const noexcept
        {
            return m_ThreadId;
        }

        STDMETHODIMP
        get_ThreadId(
            UINT32 *Value) override
        {
            *Value = m_ThreadId;
            return S_OK;
        }

        STDMETHODIMP
        get_CurrentHapticsControllerDeviceType(
            cwabi::HapticDeviceType *Value) override
        {
            HAPTICS_TARGET Target;

            *Value = cwabi::HapticDeviceType_None;
            HRESULT Status = CurrentTarget(Target);
            if (SUCCEEDED(Status))
                *Value = Target.Type;
            return Status;
        }

        STDMETHODIMP
        get_CurrentHapticsController(
            wdh::ISimpleHapticsController **Value) override
        {
            HAPTICS_TARGET Target;

            *Value = nullptr;
            HRESULT Status = CurrentTarget(Target);
            if (SUCCEEDED(Status))
                *Value = Target.Controller.Detach();
            return Status;
        }

        STDMETHODIMP
        TrySendHapticWaveform(
            UINT16 Waveform,
            UINT16 Fallback,
            boolean *Result) override
        {
            const SEND_REQUEST Request = { SendOnce, 1.0, {}, 1, {} };
            return Send(Waveform, Fallback, Request, Result);
        }

        STDMETHODIMP
        TrySendHapticWaveformWithIntensity(
            UINT16 Waveform,
            UINT16 Fallback,
            DOUBLE Intensity,
            boolean *Result) override
        {
            const SEND_REQUEST Request = { SendWithIntensity, Intensity, {}, 1, {} };
            return Send(Waveform, Fallback, Request, Result);
        }

        STDMETHODIMP
        TrySendHapticWaveformForDuration(
            UINT16 Waveform,
            UINT16 Fallback,
            DOUBLE Intensity,
            wf::TimeSpan Duration,
            boolean *Result) override
        {
            const SEND_REQUEST Request = { SendForDuration, Intensity, Duration, 1, {} };
            return Send(Waveform, Fallback, Request, Result);
        }

        STDMETHODIMP
        TrySendHapticWaveformForPlayCount(
            UINT16 Waveform,
            UINT16 Fallback,
            DOUBLE Intensity,
            INT32 PlayCount,
            wf::TimeSpan ReplayPause,
            boolean *Result) override
        {
            const SEND_REQUEST Request = { SendForPlayCount, Intensity, {}, PlayCount, ReplayPause };
            return Send(Waveform, Fallback, Request, Result);
        }

        /* Stops whatever controller played last */
        STDMETHODIMP
        TryStopFeedback(
            boolean *Result) override
        {
            *Result = FALSE;
            HRESULT Status = CheckThread();
            if (FAILED(Status))
                return Status;

            if (m_LastPlayed && SUCCEEDED(m_LastPlayed->StopFeedback()))
            {
                m_LastPlayed = nullptr;
                *Result = TRUE;
            }
            return S_OK;
        }

        /* Overrides older than the input window are dropped as new ones come in */
        STDMETHODIMP
        SetOverrideHapticsController(
            cwabi::HapticDeviceType Type,
            wdh::ISimpleHapticsController *Controller,
            cwabi::CW_HAPTICS_OVERRIDE_TOKEN *Token) override
        {
            HRESULT Status = CheckThread();
            if (FAILED(Status))
                return Status;
            if (Type == cwabi::HapticDeviceType_None || !Controller)
                return E_INVALIDARG;

            const DWORD Now = GetTickCount();
            while (!m_Overrides.empty() && Now - m_Overrides.front().Created >= RecentInputMs)
                m_Overrides.pop_front();

            Token->Value = ++NextOverrideToken;
            try
            {
                m_Overrides.push_back({ Type, rt::ComPtr<wdh::ISimpleHapticsController>(Controller), Token->Value, GetTickCount() });
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return S_OK;
        }

        STDMETHODIMP
        ClearOverrideHapticsController(
            cwabi::CW_HAPTICS_OVERRIDE_TOKEN Token) override
        {
            HRESULT Status = CheckThread();
            if (FAILED(Status))
                return Status;
            if (!Token.Value)
                return S_OK;

            for (auto Where = m_Overrides.begin(); Where != m_Overrides.end(); ++Where)
            {
                if (Where->Token == Token.Value)
                {
                    m_Overrides.erase(Where);
                    break;
                }
            }
            return S_OK;
        }

    private:
        HRESULT
        CheckThread() const
        {
            return GetCurrentThreadId() == m_ThreadId ? S_OK : RPC_E_WRONG_THREAD;
        }

        /* The pen behind a pointer id, remembered for the last pen used */
        HRESULT
        PenController(
            _In_ UINT16 PointerId,
            _Out_ rt::ComPtr<wdh::ISimpleHapticsController> &Controller)
        {
            rt::ComPtr<IInspectable> Pen;
            rt::ComPtr<cwabi::IPenDevice2> PenHaptics;

            if (!m_PenStatics)
            {
                HRESULT Status = SystemFactory(L"Windows.Devices.Input.PenDevice", m_PenStatics);
                if (FAILED(Status))
                    return Status;
            }
            if (PointerId == m_PenPointer)
            {
                Controller = m_PenController;
                return S_OK;
            }

            HRESULT Status = m_PenStatics->GetFromPointerId(PointerId, Pen.Put());
            if (FAILED(Status))
                return Status;
            if (!Pen)
                return E_POINTER;

            Status = Pen->QueryInterface(__uuidof(cwabi::IPenDevice2), PenHaptics.PutVoid());
            if (SUCCEEDED(Status))
                Status = PenHaptics->get_SimpleHapticsController(Controller.Put());
            if (FAILED(Status))
                return Status;

            if (Controller)
            {
                m_PenPointer = PointerId;
                m_PenController = Controller;
            }
            return S_OK;
        }

        /* The touchpad or mouse behind a raw input device, remembered for the last one used */
        HRESULT
        DeviceController(
            _In_ HANDLE Device,
            _Out_ rt::ComPtr<wdh::ISimpleHapticsController> &Controller)
        {
            if (!m_DeviceStatics)
            {
                HRESULT Status = SystemFactory(L"Windows.Internal.Devices.Input.HapticDevice", m_DeviceStatics);
                if (FAILED(Status))
                    return Status;
            }
            if (Device == m_Device)
            {
                Controller = m_DeviceController;
                return S_OK;
            }

            HRESULT Status = m_DeviceStatics->GetHapticsController(Device, Controller.Put());
            if (FAILED(Status))
                return Status;
            m_Device = Device;
            m_DeviceController = Controller;
            return S_OK;
        }

        /* The device the user touched last, when that was recent or a button is still held */
        void
        TargetFromInput(
            _Inout_ HAPTICS_TARGET &Target)
        {
            CW_LATEST_INPUT Input = {};
            auto LatestInput = (PFN_LATEST_INPUT)UserExport("GetLatestInputMessageData");

            Input.Size = sizeof(Input);
            if (!LatestInput || !LatestInput(&Input))
                return;

            const bool ButtonHeld = GetKeyState(VK_LBUTTON) < 0 || GetKeyState(VK_RBUTTON) < 0 || GetKeyState(VK_MBUTTON) < 0 ||
                                    GetKeyState(VK_XBUTTON1) < 0 || GetKeyState(VK_XBUTTON2) < 0;
            if (!ButtonHeld && GetTickCount() - Input.Time >= RecentInputMs)
                return;

            if (Input.Source == SourcePen)
            {
                const UINT Message = Input.Message;
                UINT16 PointerId;

                if ((Message >= 0x245 && Message <= 0x257) || (Message >= 0x241 && Message <= 0x244))
                {
                    PointerId = LOWORD(Input.WParam);
                }
                else if ((Message >= WM_MOUSEFIRST && Message <= WM_MOUSEHWHEEL) || (Message >= WM_NCMOUSEMOVE && Message <= 0xad))
                {
                    auto Promoted = (PFN_PROMOTED_POINTER)UserExport("GetPointerIdForPromotion");
                    PointerId = Promoted ? (UINT16)Promoted(Message) : 0;
                }
                else
                {
                    return;
                }

                if (PointerId && SUCCEEDED(PenController(PointerId, Target.Controller)) && Target.Controller)
                    Target.Type = cwabi::HapticDeviceType_Pen;
                return;
            }

            cwabi::HapticDeviceType Type;
            if (Input.Source & SourceTouchpad)
                Type = cwabi::HapticDeviceType_Touchpad;
            else if (Input.Source == SourceMouse)
                Type = cwabi::HapticDeviceType_Mouse;
            else
                return;

            if (Input.Device && SUCCEEDED(DeviceController(Input.Device, Target.Controller)) && Target.Controller)
                Target.Type = Type;
        }

        /* A recent override wins, then the last input device; either is dropped if the user turned its haptics off */
        HRESULT
        CurrentTarget(
            _Out_ HAPTICS_TARGET &Target)
        {
            rt::ComPtr<cwabi::IHapticFeedbackSettings> Settings;
            boolean Enabled = TRUE;
            HRESULT Status;

            Target.Type = cwabi::HapticDeviceType_None;
            Target.Controller = nullptr;
            Status = CheckThread();
            if (FAILED(Status))
                return Status;

            if (!m_Overrides.empty() && GetTickCount() - m_Overrides.back().Created < RecentInputMs)
            {
                Target.Type = m_Overrides.back().Type;
                Target.Controller = m_Overrides.back().Controller;
            }
            else
            {
                TargetFromInput(Target);
            }

            if (!Target.Controller || FAILED(FeedbackSettings(Settings)))
                return S_OK;

            switch (Target.Type)
            {
                case cwabi::HapticDeviceType_Pen:
                    Status = Settings->get_IsPenHapticsEnabled(&Enabled);
                    break;
                case cwabi::HapticDeviceType_Touchpad:
                    Status = Settings->get_IsTouchpadHapticsEnabled(&Enabled);
                    break;
                case cwabi::HapticDeviceType_Mouse:
                    Status = Settings->get_IsMouseHapticsEnabled(&Enabled);
                    break;
                default:
                    return S_OK;
            }

            if (!IsSet(Status, Enabled))
            {
                Target.Type = cwabi::HapticDeviceType_None;
                Target.Controller = nullptr;
            }
            return S_OK;
        }

        /* A missing waveform becomes the device's usual tap or stroke */
        void
        FillWaveform(
            _In_ const HAPTICS_TARGET &Target,
            _In_ bool Continuous,
            _Inout_ UINT16 &Waveform) const
        {
            if (Waveform)
                return;
            if (Target.Type == cwabi::HapticDeviceType_Pen)
                Waveform = Continuous ? InkWaveform : ClickWaveform;
            else if ((Target.Type == cwabi::HapticDeviceType_Touchpad || Target.Type == cwabi::HapticDeviceType_Mouse) && !Continuous)
                Waveform = HoverWaveform;
        }

        HRESULT
        FeedbackFor(
            _In_ const HAPTICS_TARGET &Target,
            _In_ UINT16 Waveform,
            _Out_ rt::ComPtr<wdh::ISimpleHapticsControllerFeedback> &Feedback) const
        {
            rt::ComPtr<FEEDBACK_LIST> Supported;
            UINT32 Count = 0;

            if (!Waveform)
                return E_INVALIDARG;

            HRESULT Status = Target.Controller->get_SupportedFeedback(Supported.Put());
            if (SUCCEEDED(Status))
                Status = Supported->get_Size(&Count);
            if (FAILED(Status))
                return Status;

            for (UINT32 Index = 0; Index < Count; Index++)
            {
                rt::ComPtr<wdh::ISimpleHapticsControllerFeedback> Candidate;
                UINT16 Played = 0;

                Status = Supported->GetAt(Index, Candidate.Put());
                if (SUCCEEDED(Status))
                    Status = Candidate->get_Waveform(&Played);
                if (FAILED(Status))
                    return Status;
                if (Played == Waveform)
                {
                    Feedback = Candidate;
                    return S_OK;
                }
            }
            return E_INVALIDARG;
        }

        bool
        Supports(
            _In_ wdh::ISimpleHapticsController *Controller,
            _In_ HRESULT (STDMETHODCALLTYPE wdh::ISimpleHapticsController::*Query)(boolean *))
        {
            boolean Value = FALSE;
            return IsSet((Controller->*Query)(&Value), Value);
        }

        /* Plays the waveform, or its fallback, on the current controller when it can play it as asked */
        HRESULT
        Send(
            _In_ UINT16 Waveform,
            _In_ UINT16 Fallback,
            _In_ const SEND_REQUEST &Request,
            _Out_ boolean *Result)
        {
            HAPTICS_TARGET Target;
            rt::ComPtr<wdh::ISimpleHapticsControllerFeedback> Feedback;

            *Result = FALSE;
            HRESULT Status = CheckThread();
            if (FAILED(Status))
                return Status;

            if (Request.Kind != SendOnce && (Request.Intensity < 0.0 || Request.Intensity > 1.0))
                return E_INVALIDARG;
            if (Request.Kind == SendForDuration && Request.Duration.Duration < 0)
                return E_INVALIDARG;
            if (Request.Kind == SendForPlayCount && (Request.PlayCount <= 0 || Request.Pause.Duration < 0))
                return E_INVALIDARG;
            if (!Waveform && Fallback)
                return E_INVALIDARG;

            if (FAILED(CurrentTarget(Target)) || !Target.Controller)
                return S_OK;

            WAVEFORM_KIND Kind = KindOf(Waveform);
            if (Kind == WaveformUnknown)
                Kind = KindOf(Fallback);
            FillWaveform(Target, Kind == WaveformContinuous, Waveform);
            FillWaveform(Target, Kind == WaveformContinuous, Fallback);

            if (FAILED(FeedbackFor(Target, Waveform, Feedback)) && FAILED(FeedbackFor(Target, Fallback, Feedback)))
                return S_OK;

            wdh::ISimpleHapticsController *Controller = Target.Controller.Get();
            if (Request.Kind != SendOnce && Request.Intensity != 1.0 && !Supports(Controller, &wdh::ISimpleHapticsController::get_IsIntensitySupported))
                return S_OK;

            switch (Request.Kind)
            {
                case SendOnce:
                    Status = Controller->SendHapticFeedback(Feedback.Get());
                    break;
                case SendWithIntensity:
                    Status = Controller->SendHapticFeedbackWithIntensity(Feedback.Get(), Request.Intensity);
                    break;
                case SendForDuration:
                    if (!Supports(Controller, &wdh::ISimpleHapticsController::get_IsPlayDurationSupported))
                        return S_OK;
                    Status = Controller->SendHapticFeedbackForDuration(Feedback.Get(), Request.Intensity, Request.Duration);
                    break;
                case SendForPlayCount:
                default:
                    if (Request.PlayCount != 1 && !Supports(Controller, &wdh::ISimpleHapticsController::get_IsPlayCountSupported))
                        return S_OK;
                    if (Request.Pause.Duration && !Supports(Controller, &wdh::ISimpleHapticsController::get_IsReplayPauseIntervalSupported))
                        return S_OK;
                    Status = Controller->SendHapticFeedbackForPlayCount(Feedback.Get(), Request.Intensity, Request.PlayCount, Request.Pause);
                    break;
            }

            if (SUCCEEDED(Status))
            {
                m_LastPlayed = Target.Controller;
                *Result = TRUE;
            }
            return S_OK;
        }

        const DWORD m_ThreadId;
        std::deque<HAPTICS_OVERRIDE> m_Overrides;
        rt::ComPtr<wdh::ISimpleHapticsController> m_LastPlayed;
        rt::ComPtr<cwabi::IPenDeviceStatics> m_PenStatics;
        UINT16 m_PenPointer = 0;
        rt::ComPtr<wdh::ISimpleHapticsController> m_PenController;
        rt::ComPtr<cwabi::IHapticDeviceStatics> m_DeviceStatics;
        HANDLE m_Device = nullptr;
        rt::ComPtr<wdh::ISimpleHapticsController> m_DeviceController;
    };

    /* One manager per thread, kept until the thread is seen to have ended */
    class ManagerTable
    {
    public:
        void
        Add(
            _In_ InputHapticsManager *Manager)
        {
            AcquireSRWLockExclusive(&m_Lock);
            for (auto Where = m_Entries.begin(); Where != m_Entries.end();)
            {
                if (Ended(Where->second))
                    Where = Forget(Where);
                else
                    ++Where;
            }

            const DWORD ThreadId = Manager->ThreadId();
            if (m_Entries.find(ThreadId) == m_Entries.end())
            {
                HANDLE Thread = OpenThread(SYNCHRONIZE, FALSE, ThreadId);
                try
                {
                    m_Entries.emplace(ThreadId, ENTRY{ rt::ComPtr<cwabi::IInputHapticsManager>(Manager), Thread });
                }
                catch (...)
                {
                    if (Thread)
                        CloseHandle(Thread);
                }
            }
            ReleaseSRWLockExclusive(&m_Lock);
        }

        void
        Find(
            _In_ DWORD ThreadId,
            _Out_ rt::ComPtr<cwabi::IInputHapticsManager> &Manager)
        {
            AcquireSRWLockExclusive(&m_Lock);
            auto Where = m_Entries.find(ThreadId);
            if (Where != m_Entries.end())
            {
                if (Ended(Where->second))
                    Forget(Where);
                else
                    Manager = Where->second.Manager;
            }
            ReleaseSRWLockExclusive(&m_Lock);
        }

    private:
        struct ENTRY
        {
            rt::ComPtr<cwabi::IInputHapticsManager> Manager;
            HANDLE Thread;
        };

        typedef std::unordered_map<DWORD, ENTRY> ENTRY_MAP;

        /* A handle that could not be opened never reads as ended */
        static bool
        Ended(
            _In_ const ENTRY &Entry)
        {
            return WaitForSingleObject(Entry.Thread, 0) == WAIT_OBJECT_0;
        }

        ENTRY_MAP::iterator
        Forget(
            _In_ ENTRY_MAP::iterator Where)
        {
            if (Where->second.Thread)
                CloseHandle(Where->second.Thread);
            return m_Entries.erase(Where);
        }

        SRWLOCK m_Lock = SRWLOCK_INIT;
        ENTRY_MAP m_Entries;
    };

    /* Left alive at process exit, so no manager is released after its dependencies unload */
    ManagerTable *
    Managers()
    {
        static ManagerTable *Table = new (std::nothrow) ManagerTable();
        return Table;
    }

    class InputHapticsManagerStatics final
        : public rt::ActivationFactory<InputHapticsManagerStatics, cwabi::IInputHapticsManagerStatics>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Devices.Haptics.InputHapticsManager"; }

        STDMETHODIMP
        IsSupported(
            boolean *Result) override
        {
            *Result = TRUE;
            return S_OK;
        }

        /* A device with haptics switched on, or a controller the thread's manager already sees */
        STDMETHODIMP
        IsHapticDevicePresent(
            boolean *Result) override
        {
            rt::ComPtr<cwabi::IHapticFeedbackSettings> Settings;
            boolean Present = FALSE;
            boolean Enabled = FALSE;

            *Result = FALSE;
            if (FAILED(FeedbackSettings(Settings)))
                return S_OK;

            if (FAILED(Settings->get_IsTouchpadHapticsPresent(&Present)) || FAILED(Settings->get_IsTouchpadHapticsEnabled(&Enabled)))
                return S_OK;
            if (Present && Enabled)
            {
                *Result = TRUE;
                return S_OK;
            }

            if (FAILED(Settings->get_IsPenHapticsPresent(&Present)) || FAILED(Settings->get_IsPenHapticsEnabled(&Enabled)))
                return S_OK;
            if (Present && Enabled)
            {
                *Result = TRUE;
                return S_OK;
            }

            if (FAILED(Settings->get_IsMouseHapticsPresent(&Present)) || FAILED(Settings->get_IsMouseHapticsEnabled(&Enabled)))
                return S_OK;
            if (Present && Enabled)
            {
                *Result = TRUE;
                return S_OK;
            }

            rt::ComPtr<cwabi::IInputHapticsManager> Manager;
            rt::ComPtr<wdh::ISimpleHapticsController> Controller;
            if (SUCCEEDED(TryGetForThread(GetCurrentThreadId(), Manager.Put())) && Manager &&
                SUCCEEDED(Manager->get_CurrentHapticsController(Controller.Put())) && Controller)
            {
                *Result = TRUE;
            }
            return S_OK;
        }

        STDMETHODIMP
        GetForCurrentThread(
            cwabi::IInputHapticsManager **Result) override
        {
            HRESULT Status = TryGetForThread(GetCurrentThreadId(), Result);
            if (FAILED(Status) || *Result)
                return Status;

            rt::ComPtr<InputHapticsManager> Created = rt::Make<InputHapticsManager>();
            if (!Created)
                return E_OUTOFMEMORY;
            if (Managers())
                Managers()->Add(Created.Get());
            *Result = Created.Detach();
            return S_OK;
        }

        STDMETHODIMP
        TryGetForThread(
            UINT32 ThreadId,
            cwabi::IInputHapticsManager **Result) override
        {
            rt::ComPtr<cwabi::IInputHapticsManager> Found;

            *Result = nullptr;
            if (Managers())
                Managers()->Find(ThreadId, Found);
            *Result = Found.Detach();
            return S_OK;
        }
    };

    /* A system controller wrapped around one a haptics driver provides */
    class SimpleHapticsController final : public rt::Object<SimpleHapticsController, wdh::ISimpleHapticsController>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Devices.Haptics.SimpleHapticsController"; }

        explicit SimpleHapticsController(
            _In_opt_ cwabi::ISimpleHapticsControllerPrivate *Source) noexcept : m_Source(Source)
        {
        }

        STDMETHODIMP
        get_Id(
            HSTRING *Value) override
        {
            return m_Source->get_Id(Value);
        }

        STDMETHODIMP
        get_SupportedFeedback(
            FEEDBACK_LIST **Value) override
        {
            return m_Source->get_SupportedFeedback(Value);
        }

        STDMETHODIMP
        get_IsIntensitySupported(
            boolean *Value) override
        {
            return m_Source->get_IsIntensitySupported(Value);
        }

        STDMETHODIMP
        get_IsPlayCountSupported(
            boolean *Value) override
        {
            return m_Source->get_IsPlayCountSupported(Value);
        }

        STDMETHODIMP
        get_IsPlayDurationSupported(
            boolean *Value) override
        {
            return m_Source->get_IsPlayDurationSupported(Value);
        }

        STDMETHODIMP
        get_IsReplayPauseIntervalSupported(
            boolean *Value) override
        {
            return m_Source->get_IsReplayPauseIntervalSupported(Value);
        }

        STDMETHODIMP
        StopFeedback() override
        {
            return m_Source->StopFeedback();
        }

        STDMETHODIMP
        SendHapticFeedback(
            wdh::ISimpleHapticsControllerFeedback *Feedback) override
        {
            return m_Source->SendHapticFeedback(Feedback);
        }

        STDMETHODIMP
        SendHapticFeedbackWithIntensity(
            wdh::ISimpleHapticsControllerFeedback *Feedback,
            DOUBLE Intensity) override
        {
            return m_Source->SendHapticFeedbackWithIntensity(Feedback, Intensity);
        }

        STDMETHODIMP
        SendHapticFeedbackForDuration(
            wdh::ISimpleHapticsControllerFeedback *Feedback,
            DOUBLE Intensity,
            wf::TimeSpan Duration) override
        {
            return m_Source->SendHapticFeedbackForDuration(Feedback, Intensity, Duration);
        }

        STDMETHODIMP
        SendHapticFeedbackForPlayCount(
            wdh::ISimpleHapticsControllerFeedback *Feedback,
            DOUBLE Intensity,
            INT32 PlayCount,
            wf::TimeSpan ReplayPause) override
        {
            return m_Source->SendHapticFeedbackForPlayCount(Feedback, Intensity, PlayCount, ReplayPause);
        }

    private:
        const rt::ComPtr<cwabi::ISimpleHapticsControllerPrivate> m_Source;
    };

    class SimpleHapticsControllerFeedback final
        : public rt::Object<SimpleHapticsControllerFeedback, wdh::ISimpleHapticsControllerFeedback, rt::Cloaked<cwabi::ISimpleHapticsControllerFeedbackPrivate>>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Devices.Haptics.SimpleHapticsControllerFeedback"; }

        SimpleHapticsControllerFeedback(
            _In_ UINT16 Ordinal,
            _In_ UINT16 Waveform,
            _In_ wf::TimeSpan Duration) noexcept : m_Ordinal(Ordinal), m_Waveform(Waveform), m_Duration(Duration)
        {
        }

        STDMETHODIMP
        get_Waveform(
            UINT16 *Value) override
        {
            *Value = m_Waveform;
            return S_OK;
        }

        STDMETHODIMP
        get_Duration(
            wf::TimeSpan *Value) override
        {
            *Value = m_Duration;
            return S_OK;
        }

        STDMETHODIMP
        get_Ordinal(
            UINT16 *Value) override
        {
            *Value = m_Ordinal;
            return S_OK;
        }

    private:
        const UINT16 m_Ordinal;
        const UINT16 m_Waveform;
        const wf::TimeSpan m_Duration;
    };

    class SimpleHapticsControllerStatics final
        : public rt::ActivationFactory<SimpleHapticsControllerStatics, cwabi::ISimpleHapticsControllerPrivateStatics>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Devices.Haptics.SimpleHapticsController"; }

        STDMETHODIMP
        CreateHapticsController(
            cwabi::ISimpleHapticsControllerPrivate *Source,
            wdh::ISimpleHapticsController **Controller) override
        {
            *Controller = nullptr;
            return rt::MakeAs<wdh::ISimpleHapticsController>(new (std::nothrow) SimpleHapticsController(Source), Controller);
        }
    };

    class SimpleHapticsControllerFeedbackStatics final
        : public rt::ActivationFactory<SimpleHapticsControllerFeedbackStatics, cwabi::ISimpleHapticsControllerFeedbackPrivateStatics>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Devices.Haptics.SimpleHapticsControllerFeedback"; }

        STDMETHODIMP
        CreateFeedbackInstance(
            UINT16 Ordinal,
            UINT16 Waveform,
            wf::TimeSpan Duration,
            wdh::ISimpleHapticsControllerFeedback **Feedback) override
        {
            *Feedback = nullptr;
            return rt::MakeAs<wdh::ISimpleHapticsControllerFeedback>(new (std::nothrow) SimpleHapticsControllerFeedback(Ordinal, Waveform, Duration),
                                                                    Feedback);
        }
    };
}

HRESULT
CwCreateInputHapticsManagerFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<InputHapticsManagerStatics>(Factory);
}

HRESULT
CwCreateSimpleHapticsControllerFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<SimpleHapticsControllerStatics>(Factory);
}

HRESULT
CwCreateSimpleHapticsControllerFeedbackFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<SimpleHapticsControllerFeedbackStatics>(Factory);
}
