/*
 * PROJECT:     ReactOS Windows.Graphics.Capture
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Direct3D11CaptureFramePool and Direct3D11CaptureFrame
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "graphicscapture.hpp"

namespace
{
    using CreateSurfaceFunction = HRESULT(WINAPI *)(IDXGISurface *, IInspectable **);

    LONG
    ReadLong(
        _In_ const volatile LONG *Value)
    {
        return InterlockedCompareExchange(const_cast<LONG *>(Value), 0, 0);
    }

    /* QueryPerformanceCounter time in the 100 ns units of a TimeSpan */
    INT64
    ToTimeSpan(
        _In_ LONG64 Counter)
    {
        static LARGE_INTEGER Frequency = {};
        if (!Frequency.QuadPart)
            QueryPerformanceFrequency(&Frequency);
        const LONG64 Whole = Counter / Frequency.QuadPart;
        const LONG64 Part = Counter % Frequency.QuadPart;
        return Whole * 10000000 + Part * 10000000 / Frequency.QuadPart;
    }

    HRESULT
    GetD3DDevice(
        _In_ wgd::IDirect3DDevice *Device,
        _Out_ rt::ComPtr<ID3D11Device> &D3D)
    {
        rt::ComPtr<IDirect3DDxgiInterfaceAccess> Access;
        HRESULT Status = Device->QueryInterface(__uuidof(IDirect3DDxgiInterfaceAccess), Access.PutVoid());
        if (FAILED(Status))
            return E_INVALIDARG;
        return Access->GetInterface(__uuidof(ID3D11Device), D3D.PutVoid());
    }

    /* The pool texture as a runtime surface, through whatever d3d11.dll the device came from */
    HRESULT
    WrapSurface(
        _In_ ID3D11Texture2D *Texture,
        _Out_ rt::ComPtr<wgd::IDirect3DSurface> &Surface)
    {
        static CreateSurfaceFunction CreateSurface = nullptr;
        if (!CreateSurface)
        {
            HMODULE D3D11 = GetModuleHandleW(L"d3d11.dll");
            if (D3D11)
                CreateSurface = reinterpret_cast<CreateSurfaceFunction>(GetProcAddress(D3D11, "CreateDirect3D11SurfaceFromDXGISurface"));
            if (!CreateSurface)
                return HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
        }

        rt::ComPtr<IDXGISurface> Dxgi;
        rt::ComPtr<IInspectable> Inspectable;
        HRESULT Status = Texture->QueryInterface(__uuidof(IDXGISurface), Dxgi.PutVoid());
        if (SUCCEEDED(Status))
            Status = CreateSurface(Dxgi.Get(), Inspectable.Put());
        if (SUCCEEDED(Status))
            Status = Inspectable->QueryInterface(__uuidof(wgd::IDirect3DSurface), Surface.PutVoid());
        return Status;
    }

    bool
    IsPoolFormat(
        _In_ wgx::DirectXPixelFormat Format)
    {
        return Format == wgx::DirectXPixelFormat_B8G8R8A8UIntNormalized || Format == wgx::DirectXPixelFormat_R16G16B16A16Float;
    }

    /* One frame a TryGetNextFrame handed out; its buffer goes back to the pool once it is closed or released */
    class Frame final : public rt::Object<Frame, wgc::IDirect3D11CaptureFrame, wf::IClosable>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Graphics.Capture.Direct3D11CaptureFrame"; }

        Frame(
            _In_ GcFramePool *Pool,
            _In_ wgd::IDirect3DSurface *Surface,
            _In_ LONG Generation,
            _In_ UINT Index,
            _In_ wg::SizeInt32 ContentSize,
            _In_ INT64 Time) noexcept
            : m_Pool(Pool), m_Surface(Surface), m_Generation(Generation), m_Index(Index), m_ContentSize(ContentSize), m_Time(Time)
        {
        }

        ~Frame()
        {
            Close();
        }

        STDMETHODIMP
        get_Surface(
            _Outptr_ wgd::IDirect3DSurface **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            std::scoped_lock Lock(m_Lock);
            if (!m_Pool)
                return RO_E_CLOSED;
            return m_Surface.CopyTo(Value);
        }

        STDMETHODIMP
        get_SystemRelativeTime(
            _Out_ wf::TimeSpan *Value) override
        {
            if (!Value)
                return E_POINTER;
            Value->Duration = m_Time;
            return S_OK;
        }

        STDMETHODIMP
        get_ContentSize(
            _Out_ wg::SizeInt32 *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_ContentSize;
            return S_OK;
        }

        STDMETHODIMP
        Close() override
        {
            rt::ComPtr<GcFramePool> Pool;
            {
                std::scoped_lock Lock(m_Lock);
                Pool = std::move(m_Pool);
                m_Pool.Reset();
                m_Surface.Reset();
            }
            if (Pool)
                Pool->ReleaseSlot(m_Generation, m_Index);
            return S_OK;
        }

    private:
        std::mutex m_Lock;
        rt::ComPtr<GcFramePool> m_Pool;
        rt::ComPtr<wgd::IDirect3DSurface> m_Surface;
        const LONG m_Generation;
        const UINT m_Index;
        const wg::SizeInt32 m_ContentSize;
        const INT64 m_Time;
    };

    /* What the watcher thread of a pool keeps: the pool weakly, and its own copies of the handles */
    struct Watch
    {
        rt::ComPtr<IWeakReference> Pool;
        HANDLE Event;
        HANDLE Stop;
    };

    DWORD
    WINAPI
    WatchPool(
        _In_ PVOID Parameter)
    {
        Watch *Watched = static_cast<Watch *>(Parameter);
        const HANDLE Handles[] = { Watched->Stop, Watched->Event };

        while (WaitForMultipleObjects(_countof(Handles), Handles, FALSE, INFINITE) == WAIT_OBJECT_0 + 1)
        {
            rt::ComPtr<wgc::IDirect3D11CaptureFramePool> Pool;
            if (FAILED(Watched->Pool->Resolve(__uuidof(wgc::IDirect3D11CaptureFramePool), reinterpret_cast<IInspectable **>(Pool.Put()))) || !Pool)
                break;
            static_cast<GcFramePool *>(Pool.Get())->DeliverSignal();
        }

        CloseHandle(Watched->Event);
        CloseHandle(Watched->Stop);
        delete Watched;
        return 0;
    }
}

GcFramePool::~GcFramePool()
{
    Close();
}

HRESULT
GcFramePool::Create(
    _In_ wgd::IDirect3DDevice *Device,
    _In_ wgx::DirectXPixelFormat Format,
    _In_ INT32 Count,
    _In_ wg::SizeInt32 Size,
    _In_opt_ ws::IDispatcherQueue *Queue,
    _Outptr_ wgc::IDirect3D11CaptureFramePool **Result)
{
    if (!Result)
        return E_POINTER;
    *Result = nullptr;

    rt::ComPtr<GcFramePool> Pool = rt::Make<GcFramePool>();
    if (!Pool)
        return E_OUTOFMEMORY;
    Pool->m_Queue = Queue;

    Pool->m_Section = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(*Pool->m_Shared), nullptr);
    if (Pool->m_Section)
        Pool->m_Shared = static_cast<PDWM_CAPTURE_SHARED>(MapViewOfFile(Pool->m_Section, FILE_MAP_WRITE, 0, 0, sizeof(*Pool->m_Shared)));
    Pool->m_Event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    Pool->m_Stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!Pool->m_Shared || !Pool->m_Event || !Pool->m_Stop)
        return E_OUTOFMEMORY;

    HRESULT Status = Pool->Recreate(Device, Format, Count, Size);
    if (SUCCEEDED(Status))
        Status = Pool->StartWatcher();
    if (FAILED(Status))
        return Status;

    *Result = Pool.Detach();
    return S_OK;
}

HRESULT
GcFramePool::StartWatcher()
{
    Watch *Watched = new (std::nothrow) Watch();
    if (!Watched)
        return E_OUTOFMEMORY;
    HRESULT Status = GetWeakReference(Watched->Pool.Put());
    if (FAILED(Status))
    {
        delete Watched;
        return Status;
    }

    const HANDLE Process = GetCurrentProcess();
    if (!DuplicateHandle(Process, m_Event, Process, &Watched->Event, SYNCHRONIZE, FALSE, 0))
        Watched->Event = nullptr;
    if (!DuplicateHandle(Process, m_Stop, Process, &Watched->Stop, SYNCHRONIZE, FALSE, 0))
        Watched->Stop = nullptr;

    HANDLE Thread = (Watched->Event && Watched->Stop) ? CreateThread(nullptr, 0, WatchPool, Watched, 0, nullptr) : nullptr;
    if (!Thread)
    {
        if (Watched->Event)
            CloseHandle(Watched->Event);
        if (Watched->Stop)
            CloseHandle(Watched->Stop);
        delete Watched;
        return HRESULT_FROM_WIN32(GetLastError());
    }
    CloseHandle(Thread);
    return S_OK;
}

HRESULT
GcFramePool::MakeBuffers(
    _In_ wgd::IDirect3DDevice *Device,
    _In_ wgx::DirectXPixelFormat Format,
    _In_ INT32 Count,
    _In_ wg::SizeInt32 Size,
    _Out_ std::vector<Buffer> &Made)
{
    rt::ComPtr<ID3D11Device> D3D;
    HRESULT Status = GetD3DDevice(Device, D3D);
    if (FAILED(Status))
        return Status;

    /* The DWM draws into each buffer from its own device, so each is shared */
    D3D11_TEXTURE2D_DESC Desc = {};
    Desc.Width = static_cast<UINT>(Size.Width);
    Desc.Height = static_cast<UINT>(Size.Height);
    Desc.MipLevels = 1;
    Desc.ArraySize = 1;
    Desc.Format = static_cast<DXGI_FORMAT>(Format);
    Desc.SampleDesc.Count = 1;
    Desc.Usage = D3D11_USAGE_DEFAULT;
    Desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    Desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED;

    try
    {
        Made.resize(static_cast<size_t>(Count));
    }
    catch (...)
    {
        return E_OUTOFMEMORY;
    }

    for (Buffer &Each : Made)
    {
        Status = D3D->CreateTexture2D(&Desc, nullptr, Each.Texture.Put());
        if (SUCCEEDED(Status))
            Status = WrapSurface(Each.Texture.Get(), Each.Surface);
        if (FAILED(Status))
            return Status;
    }
    return S_OK;
}

/* The DWM skips the section while Generation is odd, and never draws into a slot of another generation */
void
GcFramePool::Publish()
{
    InterlockedIncrement(&m_Shared->Generation);
    const LONG Next = m_Shared->Generation + 1;

    m_Shared->Count = static_cast<ULONG>(m_Buffers.size());
    m_Shared->Width = static_cast<ULONG>(m_Size.Width);
    m_Shared->Height = static_cast<ULONG>(m_Size.Height);
    m_Shared->Format = static_cast<ULONG>(m_Format);
    for (UINT Index = 0; Index < DWM_CAPTURE_MAX_BUFFERS; Index++)
    {
        DWM_CAPTURE_SLOT &Slot = m_Shared->Slots[Index];
        HANDLE Shared = nullptr;
        if (Index < m_Buffers.size())
        {
            rt::ComPtr<IDXGIResource> Resource;
            if (SUCCEEDED(m_Buffers[Index].Texture->QueryInterface(__uuidof(IDXGIResource), Resource.PutVoid())))
                Resource->GetSharedHandle(&Shared);
        }
        Slot.Texture = reinterpret_cast<ULONG_PTR>(Shared);
        Slot.ContentWidth = Slot.ContentHeight = 0;
        InterlockedExchange(&Slot.State, DWM_CAPTURE_SLOT(Next, Index < m_Buffers.size() ? DWM_CAPTURE_SLOT_FREE : DWM_CAPTURE_SLOT_TAKEN));
    }

    InterlockedIncrement(&m_Shared->Generation);
    m_Generation = Next;
}

STDMETHODIMP
GcFramePool::Recreate(
    _In_ wgd::IDirect3DDevice *Device,
    _In_ wgx::DirectXPixelFormat Format,
    _In_ INT32 Count,
    _In_ wg::SizeInt32 Size)
{
    if (!Device || Count < 1 || Size.Width <= 0 || Size.Height <= 0 || !IsPoolFormat(Format))
        return E_INVALIDARG;

    /* A section holds this many; more buffers would only add latency */
    if (Count > DWM_CAPTURE_MAX_BUFFERS)
        Count = DWM_CAPTURE_MAX_BUFFERS;

    std::vector<Buffer> Made;
    HRESULT Status = MakeBuffers(Device, Format, Count, Size, Made);
    if (FAILED(Status))
        return Status;

    std::scoped_lock Lock(m_Lock);
    if (m_Closed)
        return RO_E_CLOSED;
    m_Device = Device;
    m_Format = Format;
    m_Size = Size;
    m_Buffers.swap(Made);
    Publish();
    return S_OK;
}

/* The oldest frame nobody took yet; none is a null frame and S_OK */
STDMETHODIMP
GcFramePool::TryGetNextFrame(
    _Outptr_result_maybenull_ wgc::IDirect3D11CaptureFrame **Result)
{
    if (!Result)
        return E_POINTER;
    *Result = nullptr;

    std::scoped_lock Lock(m_Lock);
    if (m_Closed)
        return RO_E_CLOSED;

    const LONG Ready = DWM_CAPTURE_SLOT(m_Generation, DWM_CAPTURE_SLOT_READY);
    for (;;)
    {
        int Oldest = -1;
        for (UINT Index = 0; Index < m_Buffers.size(); Index++)
        {
            if (ReadLong(&m_Shared->Slots[Index].State) != Ready)
                continue;
            if (Oldest < 0 || m_Shared->Slots[Index].Frame < m_Shared->Slots[Oldest].Frame)
                Oldest = static_cast<int>(Index);
        }
        if (Oldest < 0)
            return S_OK;

        DWM_CAPTURE_SLOT &Slot = m_Shared->Slots[Oldest];
        if (InterlockedCompareExchange(&Slot.State, DWM_CAPTURE_SLOT(m_Generation, DWM_CAPTURE_SLOT_TAKEN), Ready) != Ready)
            continue;

        const wg::SizeInt32 ContentSize = { static_cast<INT32>(Slot.ContentWidth), static_cast<INT32>(Slot.ContentHeight) };
        rt::ComPtr<Frame> Taken = rt::Make<Frame>(this, m_Buffers[Oldest].Surface.Get(), m_Generation, static_cast<UINT>(Oldest),
                                                 ContentSize, ToTimeSpan(Slot.Time));
        if (!Taken)
        {
            InterlockedExchange(&Slot.State, DWM_CAPTURE_SLOT(m_Generation, DWM_CAPTURE_SLOT_FREE));
            return E_OUTOFMEMORY;
        }
        *Result = Taken.Detach();
        return S_OK;
    }
}

void
GcFramePool::ReleaseSlot(
    _In_ LONG Generation,
    _In_ UINT Index)
{
    std::scoped_lock Lock(m_Lock);
    if (!m_Shared || Index >= DWM_CAPTURE_MAX_BUFFERS)
        return;

    const LONG Taken = DWM_CAPTURE_SLOT(Generation, DWM_CAPTURE_SLOT_TAKEN);
    InterlockedCompareExchange(&m_Shared->Slots[Index].State, DWM_CAPTURE_SLOT(Generation, DWM_CAPTURE_SLOT_FREE), Taken);
}

STDMETHODIMP
GcFramePool::add_FrameArrived(
    _In_ GcFrameArrivedHandler *Handler,
    _Out_ EventRegistrationToken *Token)
{
    if (!Handler || !Token)
        return E_INVALIDARG;

    /* A free-threaded pool invokes handlers directly on its worker. */
    if (!m_Queue)
    {
        rt::ComPtr<IAgileObject> Agile;
        if (FAILED(Handler->QueryInterface(IID_IAgileObject, Agile.PutVoid())))
            return RO_E_MUST_BE_AGILE;
    }

    return m_FrameArrived.Add(Handler, Token);
}

STDMETHODIMP
GcFramePool::remove_FrameArrived(
    _In_ EventRegistrationToken Token)
{
    return m_FrameArrived.Remove(Token);
}

STDMETHODIMP
GcFramePool::CreateCaptureSession(
    _In_ wgc::IGraphicsCaptureItem *Item,
    _Outptr_ wgc::IGraphicsCaptureSession **Result)
{
    if (!Result)
        return E_POINTER;
    *Result = nullptr;
    if (!Item)
        return E_INVALIDARG;

    /* Only items this module made can be captured */
    rt::String Name;
    if (FAILED(Item->GetRuntimeClassName(Name.Put())) || Name.View() != GcItem::ClassName())
        return E_INVALIDARG;

    {
        std::scoped_lock Lock(m_Lock);
        if (m_Closed)
            return RO_E_CLOSED;
    }

    rt::ComPtr<GcSession> Session = rt::Make<GcSession>(this, static_cast<GcItem *>(Item));
    if (!Session)
        return E_OUTOFMEMORY;
    *Result = Session.Detach();
    return S_OK;
}

STDMETHODIMP
GcFramePool::get_DispatcherQueue(
    _Outptr_result_maybenull_ ws::IDispatcherQueue **Value)
{
    if (!Value)
        return E_POINTER;
    return m_Queue.CopyTo(Value);
}

HRESULT
GcFramePool::Attach(
    _In_ GcSession *Session,
    _Out_ HANDLE *Section,
    _Out_ HANDLE *Event)
{
    *Section = nullptr;
    *Event = nullptr;

    std::scoped_lock Lock(m_Lock);
    if (m_Closed)
        return RO_E_CLOSED;
    if (m_Session && m_Session != Session)
        return E_ILLEGAL_METHOD_CALL;

    rt::ComPtr<IWeakReference> Reference;
    HRESULT Status = Session->GetWeakReference(Reference.Put());
    if (FAILED(Status))
        return Status;
    m_Session = Session;
    m_SessionReference = Reference;
    *Section = m_Section;
    *Event = m_Event;
    return S_OK;
}

void
GcFramePool::Detach(
    _In_ GcSession *Session)
{
    std::scoped_lock Lock(m_Lock);
    if (m_Session != Session)
        return;
    m_Session = nullptr;
    m_SessionReference.Reset();
}

void
GcFramePool::SetCursor(
    _In_ bool Enabled)
{
    std::scoped_lock Lock(m_Lock);
    if (!m_Shared)
        return;
    if (Enabled)
        InterlockedOr(&m_Shared->Flags, DWM_CAPTURE_CURSOR);
    else
        InterlockedAnd(&m_Shared->Flags, ~DWM_CAPTURE_CURSOR);
}

/* Create's pool raises its events on the queue of the thread that made it; a free threaded one right here */
void
GcFramePool::DeliverSignal()
{
    if (!m_Queue)
    {
        ProcessSignal();
        return;
    }

    rt::ComPtr<GcFramePool> Self(this);
    rt::ComPtr<ws::IDispatcherQueueHandler> Handler = rt::MakeDelegate<ws::IDispatcherQueueHandler>([Self]() -> HRESULT
    {
        Self->ProcessSignal();
        return S_OK;
    });
    boolean Queued = FALSE;
    if (Handler)
        m_Queue->TryEnqueue(Handler.Get(), &Queued);
}

void
GcFramePool::ProcessSignal()
{
    UINT NewFrames = 0;
    bool ItemGone = false;
    rt::ComPtr<IWeakReference> SessionReference;
    {
        std::scoped_lock Lock(m_Lock);
        if (m_Closed)
            return;

        /* Each frame that came in since the last look is announced once */
        const LONG Ready = DWM_CAPTURE_SLOT(m_Generation, DWM_CAPTURE_SLOT_READY);
        LONG64 Newest = m_Announced;
        for (UINT Index = 0; Index < m_Buffers.size(); Index++)
        {
            const DWM_CAPTURE_SLOT &Slot = m_Shared->Slots[Index];
            if (ReadLong(&Slot.State) != Ready || Slot.Frame <= m_Announced)
                continue;
            NewFrames++;
            if (Slot.Frame > Newest)
                Newest = Slot.Frame;
        }
        m_Announced = Newest;

        if (ReadLong(&m_Shared->Closed) && !m_ClosedSeen)
        {
            m_ClosedSeen = true;
            ItemGone = true;
            SessionReference = m_SessionReference;
        }
    }

    for (UINT Count = 0; Count < NewFrames; Count++)
        m_FrameArrived.Invoke(static_cast<wgc::IDirect3D11CaptureFramePool *>(this), static_cast<IInspectable *>(nullptr));

    if (ItemGone && SessionReference)
    {
        rt::ComPtr<wgc::IGraphicsCaptureSession> Session;
        if (SUCCEEDED(SessionReference->Resolve(__uuidof(wgc::IGraphicsCaptureSession), reinterpret_cast<IInspectable **>(Session.Put()))) && Session)
            static_cast<GcSession *>(Session.Get())->ItemClosed();
    }
}

/* The session stops with the pool; frames handed out keep their surfaces */
STDMETHODIMP
GcFramePool::Close()
{
    rt::ComPtr<IWeakReference> SessionReference;
    std::vector<Buffer> Released;
    {
        std::scoped_lock Lock(m_Lock);
        if (m_Closed && !m_Shared)
            return S_OK;
        m_Closed = true;
        SessionReference = std::move(m_SessionReference);
        m_SessionReference.Reset();
        m_Session = nullptr;
        Released.swap(m_Buffers);
        if (m_Stop)
            SetEvent(m_Stop);
        if (m_Shared)
            UnmapViewOfFile(m_Shared);
        m_Shared = nullptr;
        if (m_Section)
            CloseHandle(m_Section);
        if (m_Event)
            CloseHandle(m_Event);
        if (m_Stop)
            CloseHandle(m_Stop);
        m_Section = m_Event = m_Stop = nullptr;
        m_Device.Reset();
    }

    if (SessionReference)
    {
        rt::ComPtr<wgc::IGraphicsCaptureSession> Session;
        if (SUCCEEDED(SessionReference->Resolve(__uuidof(wgc::IGraphicsCaptureSession), reinterpret_cast<IInspectable **>(Session.Put()))) && Session)
            static_cast<GcSession *>(Session.Get())->PoolClosed();
    }
    return S_OK;
}

namespace
{
    /* Create needs a DispatcherQueue on the calling thread, CreateFreeThreaded raises its events on a worker thread */
    class FramePoolStatics final
        : public rt::ActivationFactory<FramePoolStatics, wgc::IDirect3D11CaptureFramePoolStatics, wgc::IDirect3D11CaptureFramePoolStatics2>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Graphics.Capture.Direct3D11CaptureFramePool"; }

        STDMETHODIMP
        Create(
            _In_ wgd::IDirect3DDevice *Device,
            _In_ wgx::DirectXPixelFormat Format,
            _In_ INT32 Count,
            _In_ wg::SizeInt32 Size,
            _Outptr_ wgc::IDirect3D11CaptureFramePool **Result) override
        {
            if (!Result)
                return E_POINTER;
            *Result = nullptr;

            rt::ComPtr<ws::IDispatcherQueueStatics> Statics;
            rt::ComPtr<ws::IDispatcherQueue> Queue;
            const rt::StringReference Name(L"Windows.System.DispatcherQueue");
            if (SUCCEEDED(RoGetActivationFactory(Name.Get(), __uuidof(ws::IDispatcherQueueStatics), Statics.PutVoid())))
                Statics->GetForCurrentThread(Queue.Put());
            if (!Queue)
            {
                OutputDebugStringW(L"GraphicsCapture: Direct3D11CaptureFramePool::Create on a thread without a DispatcherQueue\n");
                return RPC_E_WRONG_THREAD;
            }
            return GcFramePool::Create(Device, Format, Count, Size, Queue.Get(), Result);
        }

        STDMETHODIMP
        CreateFreeThreaded(
            _In_ wgd::IDirect3DDevice *Device,
            _In_ wgx::DirectXPixelFormat Format,
            _In_ INT32 Count,
            _In_ wg::SizeInt32 Size,
            _Outptr_ wgc::IDirect3D11CaptureFramePool **Result) override
        {
            return GcFramePool::Create(Device, Format, Count, Size, nullptr, Result);
        }
    };
}

HRESULT
GcCreateFramePoolFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<FramePoolStatics>(Factory);
}
