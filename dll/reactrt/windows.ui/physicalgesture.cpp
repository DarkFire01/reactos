/*
 * PROJECT:     ReactOS Windows.UI
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.UI.Input.PhysicalGestureRecognizer, a GestureRecognizer that measures in physical units
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.ui.hpp"

#include <type_traits>

/* The GestureSettings flags a physical recognizer accepts */
#define PG_SETTING_TAP 0x1
#define PG_SETTING_HOLD 0x4
#define PG_SETTING_TRANSLATE_X 0x40
#define PG_SETTING_TRANSLATE_Y 0x80
#define PG_SETTING_RAILS_X 0x100
#define PG_SETTING_RAILS_Y 0x200
#define PG_SETTING_ROTATE 0x400
#define PG_SETTING_SCALE 0x800
#define PG_SETTING_MULTI_FINGER_PAN 0x10000

#define PG_SETTINGS_ACCEPTED (PG_SETTING_TAP | PG_SETTING_HOLD | PG_SETTING_TRANSLATE_X | PG_SETTING_TRANSLATE_Y | \
                              PG_SETTING_RAILS_X | PG_SETTING_RAILS_Y | PG_SETTING_ROTATE | PG_SETTING_SCALE |     \
                              PG_SETTING_MULTI_FINGER_PAN)

namespace
{
    struct __declspec(uuid("79a29f4d-32a6-5aa5-a999-42b0b420c66d")) __declspec(novtable) IPhysicalGestureRecognizer;

    struct __declspec(uuid("80fefaa0-0335-5b09-8fe1-33854fe7e8c0")) __declspec(novtable) IPhysicalStartedHandler
        : cwabi::TypedHandler<IPhysicalGestureRecognizer, cwabi::IManipulationStartedEventArgs>
    {
    };

    struct __declspec(uuid("fd08d645-0934-5c84-a498-fe313030966d")) __declspec(novtable) IPhysicalUpdatedHandler
        : cwabi::TypedHandler<IPhysicalGestureRecognizer, cwabi::IManipulationUpdatedEventArgs>
    {
    };

    struct __declspec(uuid("7577ec2c-6f2b-5de1-8dbb-205f02dc46e4")) __declspec(novtable) IPhysicalCompletedHandler
        : cwabi::TypedHandler<IPhysicalGestureRecognizer, cwabi::IManipulationCompletedEventArgs>
    {
    };

    struct __declspec(uuid("dde6ff59-be05-528a-947c-da5db69f8e6a")) __declspec(novtable) IPhysicalTappedHandler
        : cwabi::TypedHandler<IPhysicalGestureRecognizer, cwabi::ITappedEventArgs>
    {
    };

    struct __declspec(uuid("adaa5f37-ba59-5c13-83e1-811a8c1c26ee")) __declspec(novtable) IPhysicalHoldingHandler
        : cwabi::TypedHandler<IPhysicalGestureRecognizer, cwabi::IHoldingEventArgs>
    {
    };

    struct __declspec(uuid("79a29f4d-32a6-5aa5-a999-42b0b420c66d")) __declspec(novtable) IPhysicalGestureRecognizer : IInspectable
    {
        virtual HRESULT STDMETHODCALLTYPE get_IsActive(boolean *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_GestureSettings(UINT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_GestureSettings(UINT32 Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_TapMinContactCount(UINT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_TapMinContactCount(UINT32 Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_TapMaxContactCount(UINT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_TapMaxContactCount(UINT32 Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_HoldMinContactCount(UINT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_HoldMinContactCount(UINT32 Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_HoldMaxContactCount(UINT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_HoldMaxContactCount(UINT32 Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_HoldRadius(FLOAT *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_HoldRadius(FLOAT Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_HoldStartDelay(wf::TimeSpan *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_HoldStartDelay(wf::TimeSpan Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_TranslationMinContactCount(UINT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_TranslationMinContactCount(UINT32 Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE get_TranslationMaxContactCount(UINT32 *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE put_TranslationMaxContactCount(UINT32 Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE ProcessDownEvent(wui::IPointerPoint *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE ProcessMoveEvents(wfc::IVector<wui::PointerPoint *> *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE ProcessUpEvent(wui::IPointerPoint *Value) = 0;
        virtual HRESULT STDMETHODCALLTYPE CompleteGesture() = 0;
        virtual HRESULT STDMETHODCALLTYPE add_ManipulationStarted(IPhysicalStartedHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_ManipulationStarted(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_ManipulationUpdated(IPhysicalUpdatedHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_ManipulationUpdated(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_ManipulationCompleted(IPhysicalCompletedHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_ManipulationCompleted(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_Tapped(IPhysicalTappedHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_Tapped(EventRegistrationToken Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE add_Holding(IPhysicalHoldingHandler *Handler, EventRegistrationToken *Token) = 0;
        virtual HRESULT STDMETHODCALLTYPE remove_Holding(EventRegistrationToken Token) = 0;
    };

    const IID IID_PgNoMarshal = { 0xecc8691b, 0xc1db, 0x4dc0, { 0x85, 0x5e, 0x65, 0xf6, 0xc5, 0x51, 0xaf, 0x49 } };

    HRESULT
    Originate(
        _In_ HRESULT Status)
    {
        if (FAILED(Status))
            RoOriginateError(Status, nullptr);
        return Status;
    }

    /* The argument interface a typed handler is invoked with */
    template <class Sender, class Args>
    Args *ArgumentsOf(cwabi::TypedHandler<Sender, Args> *);

    /* Raises an event of the inner recognizer again from the physical one, with the same arguments */
    template <class Inner, class Outer>
    class EventRelay final : public Inner
    {
        using Args = std::remove_pointer_t<decltype(ArgumentsOf(static_cast<Inner *>(nullptr)))>;

    public:
        EventRelay(
            _In_ IPhysicalGestureRecognizer *Sender,
            _In_ rt::EventSource<Outer> *Target) noexcept : m_Sender(Sender), m_Target(Target)
        {
            rt::ObjectCount.fetch_add(1);
        }

        ~EventRelay()
        {
            rt::ObjectCount.fetch_sub(1);
        }

        STDMETHODIMP
        QueryInterface(
            REFIID Iid,
            void **Object) override
        {
            if (!Object)
                return E_POINTER;
            if (IsEqualIID(Iid, IID_IUnknown) || IsEqualIID(Iid, __uuidof(Inner)) || IsEqualIID(Iid, IID_IAgileObject))
            {
                *Object = static_cast<Inner *>(this);
                AddRef();
                return S_OK;
            }
            *Object = nullptr;
            return E_NOINTERFACE;
        }

        STDMETHODIMP_(ULONG) AddRef() override { return m_References.fetch_add(1) + 1; }

        STDMETHODIMP_(ULONG)
        Release() override
        {
            const ULONG Remaining = m_References.fetch_sub(1) - 1;
            if (Remaining == 0)
                delete this;
            return Remaining;
        }

        STDMETHODIMP
        Invoke(
            cwabi::IGestureRecognizer *Source,
            Args *Arguments) override
        {
            UNREFERENCED_PARAMETER(Source);

            if (m_Target->Empty())
                return S_OK;

            /* A handler may let go of the recognizer, which has to outlive the dispatch */
            rt::ComPtr<IPhysicalGestureRecognizer> Keep(m_Sender);
            m_Target->Invoke(m_Sender, Arguments);
            return S_OK;
        }

    private:
        std::atomic<ULONG> m_References{ 1 };
        IPhysicalGestureRecognizer *const m_Sender;
        rt::EventSource<Outer> *const m_Target;
    };

    enum PG_RELAY
    {
        PgRelayStarted,
        PgRelayUpdated,
        PgRelayCompleted,
        PgRelayHolding,
        PgRelayTapped,
        PgRelayCount
    };

    class PhysicalGestureRecognizer final : public rt::Object<PhysicalGestureRecognizer, IPhysicalGestureRecognizer>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Input.PhysicalGestureRecognizer"; }
        static bool Agile() noexcept { return false; }

        /* The relays point into this object, so they are taken off the inner recognizer first */
        ~PhysicalGestureRecognizer()
        {
            if (!m_Inner)
                return;
            m_Inner->remove_ManipulationStarted(m_Relays[PgRelayStarted]);
            m_Inner->remove_ManipulationUpdated(m_Relays[PgRelayUpdated]);
            m_Inner->remove_ManipulationCompleted(m_Relays[PgRelayCompleted]);
            m_Inner->remove_Holding(m_Relays[PgRelayHolding]);
            m_Inner->remove_Tapped(m_Relays[PgRelayTapped]);
        }

        /* A HIMETRIC recognizer without visual feedback, whose events this object raises again */
        HRESULT
        Initialize(VOID)
        {
            HRESULT Status = CwCreateGestureRecognizer(TRUE, m_Inner.Put());
            if (SUCCEEDED(Status))
                Status = m_Inner.As(m_Inner2);
            if (SUCCEEDED(Status))
                Status = m_Inner->put_ShowGestureFeedback(FALSE);
            if (SUCCEEDED(Status))
                Status = Relay(&cwabi::IGestureRecognizer::add_ManipulationStarted, m_Started, PgRelayStarted);
            if (SUCCEEDED(Status))
                Status = Relay(&cwabi::IGestureRecognizer::add_ManipulationUpdated, m_Updated, PgRelayUpdated);
            if (SUCCEEDED(Status))
                Status = Relay(&cwabi::IGestureRecognizer::add_ManipulationCompleted, m_Completed, PgRelayCompleted);
            if (SUCCEEDED(Status))
                Status = Relay(&cwabi::IGestureRecognizer::add_Holding, m_Holding, PgRelayHolding);
            if (SUCCEEDED(Status))
                Status = Relay(&cwabi::IGestureRecognizer::add_Tapped, m_Tapped, PgRelayTapped);
            return Status;
        }

        HRESULT
        QueryExtra(
            REFIID Iid,
            void **Result)
        {
            if (!IsEqualIID(Iid, IID_PgNoMarshal))
                return E_NOINTERFACE;
            *Result = static_cast<IPhysicalGestureRecognizer *>(this);
            AddRef();
            return S_OK;
        }

        STDMETHODIMP
        get_IsActive(
            boolean *Value) override
        {
            return m_Inner->get_IsActive(Value);
        }

        STDMETHODIMP
        get_GestureSettings(
            UINT32 *Value) override
        {
            return m_Inner->get_GestureSettings(Value);
        }

        /* Double taps, right taps, drags, cross slides and inertia have no physical form */
        STDMETHODIMP
        put_GestureSettings(
            UINT32 Value) override
        {
            if (Value & ~PG_SETTINGS_ACCEPTED)
                return Originate(E_INVALIDARG);
            return m_Inner->put_GestureSettings(Value);
        }

        STDMETHODIMP get_TapMinContactCount(UINT32 *Value) override { return m_Inner2->get_TapMinContactCount(Value); }
        STDMETHODIMP put_TapMinContactCount(UINT32 Value) override { return m_Inner2->put_TapMinContactCount(Value); }
        STDMETHODIMP get_TapMaxContactCount(UINT32 *Value) override { return m_Inner2->get_TapMaxContactCount(Value); }
        STDMETHODIMP put_TapMaxContactCount(UINT32 Value) override { return m_Inner2->put_TapMaxContactCount(Value); }
        STDMETHODIMP get_HoldMinContactCount(UINT32 *Value) override { return m_Inner2->get_HoldMinContactCount(Value); }
        STDMETHODIMP put_HoldMinContactCount(UINT32 Value) override { return m_Inner2->put_HoldMinContactCount(Value); }
        STDMETHODIMP get_HoldMaxContactCount(UINT32 *Value) override { return m_Inner2->get_HoldMaxContactCount(Value); }
        STDMETHODIMP put_HoldMaxContactCount(UINT32 Value) override { return m_Inner2->put_HoldMaxContactCount(Value); }
        STDMETHODIMP get_HoldRadius(FLOAT *Value) override { return m_Inner2->get_HoldRadius(Value); }
        STDMETHODIMP put_HoldRadius(FLOAT Value) override { return m_Inner2->put_HoldRadius(Value); }
        STDMETHODIMP get_HoldStartDelay(wf::TimeSpan *Value) override { return m_Inner2->get_HoldStartDelay(Value); }
        STDMETHODIMP put_HoldStartDelay(wf::TimeSpan Value) override { return m_Inner2->put_HoldStartDelay(Value); }
        STDMETHODIMP get_TranslationMinContactCount(UINT32 *Value) override { return m_Inner2->get_TranslationMinContactCount(Value); }
        STDMETHODIMP put_TranslationMinContactCount(UINT32 Value) override { return m_Inner2->put_TranslationMinContactCount(Value); }
        STDMETHODIMP get_TranslationMaxContactCount(UINT32 *Value) override { return m_Inner2->get_TranslationMaxContactCount(Value); }
        STDMETHODIMP put_TranslationMaxContactCount(UINT32 Value) override { return m_Inner2->put_TranslationMaxContactCount(Value); }

        STDMETHODIMP
        ProcessDownEvent(
            wui::IPointerPoint *Value) override
        {
            return m_Inner->ProcessDownEvent(Value);
        }

        STDMETHODIMP
        ProcessMoveEvents(
            wfc::IVector<wui::PointerPoint *> *Value) override
        {
            return m_Inner->ProcessMoveEvents(Value);
        }

        STDMETHODIMP
        ProcessUpEvent(
            wui::IPointerPoint *Value) override
        {
            return m_Inner->ProcessUpEvent(Value);
        }

        STDMETHODIMP
        CompleteGesture() override
        {
            return m_Inner->CompleteGesture();
        }

        STDMETHODIMP add_ManipulationStarted(IPhysicalStartedHandler *Handler, EventRegistrationToken *Token) override { return m_Started.Add(Handler, Token); }
        STDMETHODIMP remove_ManipulationStarted(EventRegistrationToken Token) override { return m_Started.Remove(Token); }
        STDMETHODIMP add_ManipulationUpdated(IPhysicalUpdatedHandler *Handler, EventRegistrationToken *Token) override { return m_Updated.Add(Handler, Token); }
        STDMETHODIMP remove_ManipulationUpdated(EventRegistrationToken Token) override { return m_Updated.Remove(Token); }
        STDMETHODIMP add_ManipulationCompleted(IPhysicalCompletedHandler *Handler, EventRegistrationToken *Token) override { return m_Completed.Add(Handler, Token); }
        STDMETHODIMP remove_ManipulationCompleted(EventRegistrationToken Token) override { return m_Completed.Remove(Token); }
        STDMETHODIMP add_Tapped(IPhysicalTappedHandler *Handler, EventRegistrationToken *Token) override { return m_Tapped.Add(Handler, Token); }
        STDMETHODIMP remove_Tapped(EventRegistrationToken Token) override { return m_Tapped.Remove(Token); }
        STDMETHODIMP add_Holding(IPhysicalHoldingHandler *Handler, EventRegistrationToken *Token) override { return m_Holding.Add(Handler, Token); }
        STDMETHODIMP remove_Holding(EventRegistrationToken Token) override { return m_Holding.Remove(Token); }

    private:
        /* Hooks one event of the inner recognizer up to the matching event of this object */
        template <class Inner, class Outer>
        HRESULT
        Relay(
            _In_ HRESULT (STDMETHODCALLTYPE cwabi::IGestureRecognizer::*Add)(Inner *, EventRegistrationToken *),
            _In_ rt::EventSource<Outer> &Target,
            _In_ PG_RELAY Slot)
        {
            auto Forward = rt::Adopt(new (std::nothrow) EventRelay<Inner, Outer>(this, &Target));
            if (!Forward)
                return E_OUTOFMEMORY;
            return (m_Inner.Get()->*Add)(Forward.Get(), &m_Relays[Slot]);
        }

        rt::ComPtr<cwabi::IGestureRecognizer> m_Inner;
        rt::ComPtr<cwabi::IGestureRecognizer2> m_Inner2;
        EventRegistrationToken m_Relays[PgRelayCount] = {};

        rt::EventSource<IPhysicalStartedHandler> m_Started{ rt::EventWrap::Direct };
        rt::EventSource<IPhysicalUpdatedHandler> m_Updated{ rt::EventWrap::Direct };
        rt::EventSource<IPhysicalCompletedHandler> m_Completed{ rt::EventWrap::Direct };
        rt::EventSource<IPhysicalTappedHandler> m_Tapped{ rt::EventWrap::Direct };
        rt::EventSource<IPhysicalHoldingHandler> m_Holding{ rt::EventWrap::Direct };
    };

    class PhysicalGestureRecognizerFactory final : public rt::ActivationFactory<PhysicalGestureRecognizerFactory>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Input.PhysicalGestureRecognizer"; }

        STDMETHODIMP
        ActivateInstance(
            IInspectable **Instance) override
        {
            if (!Instance)
                return Originate(E_INVALIDARG);
            *Instance = nullptr;

            auto Recognizer = rt::Make<PhysicalGestureRecognizer>();
            if (!Recognizer)
                return E_OUTOFMEMORY;
            const HRESULT Status = Recognizer->Initialize();
            if (FAILED(Status))
                return Status;
            *Instance = Recognizer.Detach()->Identity();
            return S_OK;
        }
    };
}

HRESULT
CwCreatePhysicalGestureRecognizerFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<PhysicalGestureRecognizerFactory>(Factory);
}
