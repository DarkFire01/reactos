/*
 * PROJECT:     ReactOS Windows.UI
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Internal Windows.UI.Core classes: coordinate conversion ids, drop targets and component display state
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.ui.hpp"
#include "uiabi.hpp"

#include <unordered_map>

namespace
{
    /* Coordinate conversion ids and visual references, one of each per view */
    class CoordinateConversionStatics final
        : public rt::ActivationFactory<CoordinateConversionStatics, cwabi::ICoordinateConversionStatics>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Core.InternalCoordinateConversionStatics"; }
        static bool Agile() noexcept { return false; }

        STDMETHODIMP
        GetCoordinateConversionIdForView(
            UINT32 ViewId,
            cwabi::CW_COORDINATE_CONVERSION_ID *Id) override
        {
            std::scoped_lock Lock(m_Lock);
            return Find(m_Conversions, ViewId, &Id->Value);
        }

        STDMETHODIMP
        SetCoordinateConversionIdForView(
            UINT32 ViewId,
            cwabi::CW_COORDINATE_CONVERSION_ID Id) override
        {
            std::scoped_lock Lock(m_Lock);
            return Store(m_Conversions, ViewId, Id.Value);
        }

        STDMETHODIMP
        ClearCoordinateConversionIdForView(
            UINT32 ViewId) override
        {
            std::scoped_lock Lock(m_Lock);
            return Forget(m_Conversions, ViewId);
        }

        STDMETHODIMP
        GetVisualReferenceIdForView(
            UINT32 ViewId,
            UINT64 *Id) override
        {
            std::scoped_lock Lock(m_Lock);
            return Find(m_References, ViewId, Id);
        }

        STDMETHODIMP
        SetVisualReferenceIdForView(
            UINT32 ViewId,
            UINT64 Id) override
        {
            std::scoped_lock Lock(m_Lock);
            return Store(m_References, ViewId, Id);
        }

        STDMETHODIMP
        ClearVisualReferenceIdForView(
            UINT32 ViewId) override
        {
            std::scoped_lock Lock(m_Lock);
            return Forget(m_References, ViewId);
        }

    private:
        typedef std::unordered_map<UINT32, UINT64> VIEW_MAP;

        /* A table that was never written to has nothing to look up */
        static HRESULT
        Find(
            _In_ const std::unique_ptr<VIEW_MAP> &Map,
            _In_ UINT32 ViewId,
            _Out_ UINT64 *Value)
        {
            if (!Map)
                return E_BOUNDS;

            auto Where = Map->find(ViewId);
            if (Where == Map->end())
                return E_BOUNDS;
            *Value = Where->second;
            return S_OK;
        }

        static HRESULT
        Store(
            _Inout_ std::unique_ptr<VIEW_MAP> &Map,
            _In_ UINT32 ViewId,
            _In_ UINT64 Value)
        {
            try
            {
                if (!Map)
                    Map = std::make_unique<VIEW_MAP>();
                (*Map)[ViewId] = Value;
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return S_OK;
        }

        static HRESULT
        Forget(
            _Inout_ std::unique_ptr<VIEW_MAP> &Map,
            _In_ UINT32 ViewId)
        {
            if (!Map)
                return E_BOUNDS;
            if (!Map->erase(ViewId))
            {
                RoOriginateError(E_BOUNDS, nullptr);
                return E_BOUNDS;
            }
            return S_OK;
        }

        std::mutex m_Lock;
        std::unique_ptr<VIEW_MAP> m_Conversions;
        std::unique_ptr<VIEW_MAP> m_References;
    };

    /* Where a composition input sink takes its input from */
    typedef struct _CW_INPUT_QUEUE
    {
        ULONG Kind;
        HWND Window;
        BYTE Routing[40];
    } CW_INPUT_QUEUE;

    enum CW_INPUT_QUEUE_KIND : ULONG
    {
        CwQueueNone = 0,
        CwQueueWindow = 2,
        CwQueueRoutedWindow = 3,
        CwQueueRoutedDefault = 4
    };

    /* What a new input sink is made with: one queue for each input kind */
    typedef struct _CW_INPUT_SINK_SETUP
    {
        ULONG64 Size;
        CW_INPUT_QUEUE Queues[4];
    } CW_INPUT_SINK_SETUP;

    typedef BOOL (WINAPI *PFN_GET_ROUTING_INFO)(HWND Window, PVOID Routing);
    typedef LONG (WINAPI *PFN_SET_DROP_TARGET)(HANDLE Sink, CW_INPUT_QUEUE *Queue, UINT64 *Cookie);
    typedef LONG (WINAPI *PFN_CREATE_INPUT_SINK)(CW_INPUT_SINK_SETUP *Setup, HANDLE *Sink);

    const LONG CwStatusNotImplemented = (LONG)0xC0000002L;

    FARPROC
    SystemExport(
        _In_ LPCWSTR Module,
        _In_ LPCSTR Name)
    {
        HMODULE Found = GetModuleHandleW(Module);
        if (!Found)
            Found = LoadLibraryW(Module);
        return Found ? GetProcAddress(Found, Name) : nullptr;
    }

    HRESULT
    FromStatus(
        _In_ LONG Status)
    {
        return Status < 0 ? (HRESULT)(Status | 0x10000000) : S_OK;
    }

    /* Routed input when the system can name a route for the window, plain window input otherwise */
    void
    FillQueue(
        _In_opt_ HWND Window,
        _In_ BOOL UseDefaultRoute,
        _Out_ CW_INPUT_QUEUE *Queue)
    {
        auto Routing = (PFN_GET_ROUTING_INFO)SystemExport(L"user32.dll", "GetRoutingInfoForWindowHandle");

        ZeroMemory(Queue, sizeof(*Queue));
        Queue->Window = Window;
        if (Window)
            Queue->Kind = (Routing && Routing(Window, Queue->Routing)) ? CwQueueRoutedWindow : CwQueueWindow;
        else if (UseDefaultRoute && Routing && Routing(nullptr, Queue->Routing))
            Queue->Kind = CwQueueRoutedDefault;
    }

    /* The input sink behind a composition object, made for it when it can take one but has none */
    HRESULT
    InputSinkOf(
        _In_opt_ IInspectable *Target,
        _In_ BOOL Registering,
        _Out_ HANDLE *Sink,
        _Out_ CW_INPUT_QUEUE *Queue)
    {
        rt::ComPtr<cwabi::IInputSinkOwner> Owner;
        rt::ComPtr<cwabi::IInputSinkTarget> Receiver;
        HWND Window = nullptr;
        BOOL UseDefaultRoute = FALSE;
        HRESULT Status;

        if (!Target)
            return E_INVALIDARG;
        *Sink = nullptr;
        ZeroMemory(Queue, sizeof(*Queue));

        const bool HasOwner = SUCCEEDED(Target->QueryInterface(__uuidof(cwabi::IInputSinkOwner), Owner.PutVoid()));
        const bool HasReceiver = SUCCEEDED(Target->QueryInterface(__uuidof(cwabi::IInputSinkTarget), Receiver.PutVoid()));
        if (HasOwner)
        {
            rt::ComPtr<cwabi::IInputSinkWindow> Source;

            Status = Target->QueryInterface(__uuidof(cwabi::IInputSinkWindow), Source.PutVoid());
            if (SUCCEEDED(Status))
                Status = Source->GetWindow(&Window);
            if (SUCCEEDED(Status))
                Status = Owner->GetInputSink(Sink);
        }
        else if (HasReceiver)
        {
            auto Create = (PFN_CREATE_INPUT_SINK)SystemExport(L"win32u.dll", "NtCreateCompositionInputSink");
            CW_INPUT_SINK_SETUP Setup = {};

            Setup.Size = sizeof(Setup);
            Status = FromStatus(Create ? Create(&Setup, Sink) : CwStatusNotImplemented);
            UseDefaultRoute = Registering;
            if (FAILED(Status))
                return Status;
            Status = Receiver->SetInputSink(*Sink);
        }
        else
        {
            return E_INVALIDARG;
        }

        if (SUCCEEDED(Status))
            FillQueue(Registering ? Window : nullptr, UseDefaultRoute, Queue);
        return Status;
    }

    class UICoreStatics final : public rt::ActivationFactory<UICoreStatics, cwabi::IUICoreDropStatics>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Core.InternalUICoreStatics"; }
        static bool Agile() noexcept { return false; }

        STDMETHODIMP
        RegisterDropTarget(
            IInspectable *Target,
            UINT64 *Cookie) override
        {
            HANDLE Sink;
            CW_INPUT_QUEUE Queue;
            UINT64 Assigned = 0;

            if (!Cookie)
                return E_INVALIDARG;
            *Cookie = 0;

            HRESULT Status = InputSinkOf(Target, TRUE, &Sink, &Queue);
            if (FAILED(Status))
                return Status;

            auto SetTarget = (PFN_SET_DROP_TARGET)SystemExport(L"win32u.dll", "NtCompositionSetDropTarget");
            Status = FromStatus(SetTarget ? SetTarget(Sink, &Queue, &Assigned) : CwStatusNotImplemented);
            if (SUCCEEDED(Status))
                *Cookie = Assigned;
            return Status;
        }

        STDMETHODIMP
        UnregisterDropTarget(
            IInspectable *Target) override
        {
            HANDLE Sink;
            CW_INPUT_QUEUE Queue;

            HRESULT Status = InputSinkOf(Target, FALSE, &Sink, &Queue);
            if (FAILED(Status))
                return Status;

            auto SetTarget = (PFN_SET_DROP_TARGET)SystemExport(L"win32u.dll", "NtCompositionSetDropTarget");
            return FromStatus(SetTarget ? SetTarget(Sink, &Queue, nullptr) : CwStatusNotImplemented);
        }

        STDMETHODIMP
        RegisterDragVisual(
            IInspectable *Visual) override
        {
            rt::ComPtr<cwabi::IDragVisualTarget> Target;

            if (!Visual)
                return E_INVALIDARG;
            HRESULT Status = Visual->QueryInterface(__uuidof(cwabi::IDragVisualTarget), Target.PutVoid());
            if (SUCCEEDED(Status))
                Status = Target->put_IsDragVisual(TRUE);
            return Status;
        }
    };

    class ComponentDisplayChangedEventArgs final
        : public rt::Object<ComponentDisplayChangedEventArgs, cwabi::IComponentDisplayChangedEventArgs>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Core.ComponentDisplayInformationInternalChangedEventArgs"; }
        static bool Agile() noexcept { return false; }

        explicit ComponentDisplayChangedEventArgs(
            _In_ const cwabi::CW_COMPONENT_DISPLAY &State) noexcept : m_State(State)
        {
        }

        STDMETHODIMP
        get_ComponentDisplayInformation(
            cwabi::CW_COMPONENT_DISPLAY *Value) override
        {
            *Value = m_State;
            return S_OK;
        }

    private:
        const cwabi::CW_COMPONENT_DISPLAY m_State;
    };

    class ComponentDisplayInformation final
        : public rt::Object<ComponentDisplayInformation, cwabi::IComponentDisplayInformation, rt::Cloaked<cwabi::IComponentDisplayUpdate>>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Core.ComponentDisplayInformation"; }

        explicit ComponentDisplayInformation(
            _In_ const cwabi::CW_COMPONENT_DISPLAY &State) noexcept : m_State(State)
        {
        }

        /* IComponentDisplayInformation */
        STDMETHODIMP
        get_AggregateTransform(
            cwabi::CW_MATRIX4X4 *Value) override
        {
            *Value = m_State.AggregateTransform;
            return S_OK;
        }

        STDMETHODIMP
        get_AggregateScaleFactor(
            cwabi::CW_VECTOR2 *Value) override
        {
            *Value = m_State.AggregateScaleFactor;
            return S_OK;
        }

        STDMETHODIMP
        get_Bounds(
            wf::Rect *Value) override
        {
            *Value = m_State.Bounds;
            return S_OK;
        }

        STDMETHODIMP
        get_DpiScaleFactor(
            cwabi::CW_VECTOR2 *Value) override
        {
            *Value = m_State.DpiScaleFactor;
            return S_OK;
        }

        STDMETHODIMP
        get_RotationAngle(
            FLOAT *Value) override
        {
            *Value = m_State.RotationAngle;
            return S_OK;
        }

        /* IComponentDisplayUpdate: the new state is kept, then every listener hears of it */
        STDMETHODIMP
        SetComponentDisplayInformation(
            cwabi::CW_COMPONENT_DISPLAY Value) override
        {
            std::vector<rt::ComPtr<cwabi::IComponentDisplayChangedHandler>> Listeners;

            m_State = Value;
            rt::ComPtr<ComponentDisplayChangedEventArgs> Args = rt::Make<ComponentDisplayChangedEventArgs>(m_State);
            if (!Args)
                return E_OUTOFMEMORY;

            try
            {
                std::scoped_lock Lock(m_Lock);
                for (const auto &Item : m_Handlers)
                    Listeners.push_back(Item.second);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }

            for (const auto &Handler : Listeners)
                Handler->Invoke(nullptr, Args.Get());
            return S_OK;
        }

        STDMETHODIMP
        add_ComponentDisplayInformationInternalChanged(
            cwabi::IComponentDisplayChangedHandler *Handler,
            EventRegistrationToken *Token) override
        {
            if (!Handler || !Token)
                return E_INVALIDARG;
            try
            {
                std::scoped_lock Lock(m_Lock);
                Token->value = rt::NextEventToken.fetch_add(1);
                m_Handlers.emplace_back(Token->value, rt::ComPtr<cwabi::IComponentDisplayChangedHandler>(Handler));
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return S_OK;
        }

        STDMETHODIMP
        remove_ComponentDisplayInformationInternalChanged(
            EventRegistrationToken Token) override
        {
            std::scoped_lock Lock(m_Lock);
            auto Where = std::find_if(m_Handlers.begin(), m_Handlers.end(), [&](const auto &Item) { return Item.first == Token.value; });
            if (Where != m_Handlers.end())
                m_Handlers.erase(Where);
            return S_OK;
        }

    private:
        cwabi::CW_COMPONENT_DISPLAY m_State;
        std::mutex m_Lock;
        std::vector<std::pair<__int64, rt::ComPtr<cwabi::IComponentDisplayChangedHandler>>> m_Handlers;
    };

    class ComponentDisplayInformationFactory final
        : public rt::ActivationFactory<ComponentDisplayInformationFactory, cwabi::IComponentDisplayInformationFactory>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.UI.Core.ComponentDisplayInformation"; }

        STDMETHODIMP
        CreateComponentDisplayInformation(
            cwabi::CW_MATRIX4X4 AggregateTransform,
            cwabi::CW_VECTOR2 AggregateScaleFactor,
            cwabi::CW_VECTOR2 DpiScaleFactor,
            FLOAT RotationAngle,
            wf::Rect Bounds,
            cwabi::IComponentDisplayInformation **Result) override
        {
            cwabi::CW_COMPONENT_DISPLAY State;

            *Result = nullptr;
            State.AggregateTransform = AggregateTransform;
            State.AggregateScaleFactor = AggregateScaleFactor;
            State.DpiScaleFactor = DpiScaleFactor;
            State.RotationAngle = RotationAngle;
            State.Bounds = Bounds;
            return rt::MakeAs<cwabi::IComponentDisplayInformation>(new (std::nothrow) ComponentDisplayInformation(State), Result);
        }
    };
}

HRESULT
CwCreateCoordinateConversionFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<CoordinateConversionStatics>(Factory);
}

HRESULT
CwCreateUICoreStaticsFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<UICoreStatics>(Factory);
}

HRESULT
CwCreateComponentDisplayInformationFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<ComponentDisplayInformationFactory>(Factory);
}
