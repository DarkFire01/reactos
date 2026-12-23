/*
 * PROJECT:     ReactOS Core UI Components
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     CoreUI factory and navigation server exports the shell infrastructure host runs
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "coreuicomponents.hpp"
#include "../coremessaging/cmabi.hpp"

/*
 * Windows runs the navigation, session and rotation managers of the server on the thread's message
 * session. ReactOS runs the session loop between the two named events and has no managers yet.
 */

extern "C" HRESULT WINAPI CoreUICreateEx(_In_ ULONG Flags, _Outptr_ IUnknown **Session);

namespace
{
    /* What Cn throws for an argument that is null, and for an operation the thread cannot do */
    constexpr HRESULT CuiArgumentNull = E_POINTER;
    constexpr HRESULT CuiInvalidOperation = static_cast<HRESULT>(0x80131509L);

    /* What CoreUIServerCreate hands out; the slot after IUnknown serves until the stop event */
    struct __declspec(novtable) ICuiServerFactory : IUnknown
    {
        virtual HRESULT STDMETHODCALLTYPE RunNavigationServer(PCWSTR StartedEvent, PCWSTR StopEvent) = 0;
    };

    HRESULT
    CuiWin32Status()
    {
        const DWORD Error = GetLastError();

        return Error ? HRESULT_FROM_WIN32(Error) : E_FAIL;
    }

    /* Ends the session loop once the stop event is set */
    HRESULT
    STDMETHODCALLTYPE
    CuiOnStopEvent(
        _In_ void *Context,
        _In_ ULONG Status,
        _In_ HANDLE Handle)
    {
        UNREFERENCED_PARAMETER(Status);
        UNREFERENCED_PARAMETER(Handle);

        return static_cast<cm::ISession *>(Context)->Exit();
    }

    HRESULT
    CuiSignalNamedEvent(
        _In_ PCWSTR Name)
    {
        HANDLE Event = OpenEventW(EVENT_MODIFY_STATE, FALSE, Name);
        HRESULT Status = S_OK;

        if (!Event)
            return CuiWin32Status();
        if (!SetEvent(Event))
            Status = CuiWin32Status();
        CloseHandle(Event);
        return Status;
    }

    HRESULT
    CuiServeSession(
        _In_ cm::ISession *Session,
        _In_ PCWSTR StartedEvent,
        _In_ PCWSTR StopEvent)
    {
        HANDLE Stop = OpenEventW(SYNCHRONIZE, FALSE, StopEvent);

        if (!Stop)
            return CuiWin32Status();

        HRESULT Status = Session->RegisterWait(Stop, CuiOnStopEvent, Session);
        if (SUCCEEDED(Status))
        {
            Status = CuiSignalNamedEvent(StartedEvent);
            if (SUCCEEDED(Status))
                Status = Session->Run();
            Session->UnregisterWait(Stop);
        }
        CloseHandle(Stop);
        return Status;
    }

    class CuiServerFactory final : public ICuiServerFactory
    {
    public:
        STDMETHODIMP
        QueryInterface(
            REFIID Iid,
            void **Result) override
        {
            if (!Result)
                return E_POINTER;
            if (!IsEqualIID(Iid, IID_IUnknown))
            {
                *Result = nullptr;
                return E_NOINTERFACE;
            }
            *Result = static_cast<ICuiServerFactory *>(this);
            AddRef();
            return S_OK;
        }

        STDMETHODIMP_(ULONG)
        AddRef() override
        {
            return InterlockedIncrement(&m_References);
        }

        STDMETHODIMP_(ULONG)
        Release() override
        {
            const ULONG Remaining = InterlockedDecrement(&m_References);

            if (!Remaining)
                delete this;
            return Remaining;
        }

        /* Runs on the calling thread until the stop event is set */
        STDMETHODIMP
        RunNavigationServer(
            PCWSTR StartedEvent,
            PCWSTR StopEvent) override
        {
            rt::ComPtr<IUnknown> Face;
            rt::ComPtr<cm::ISession> Session;

            if (!StartedEvent || !StopEvent)
                return CuiArgumentNull;
            if (FAILED(RoInitialize(RO_INIT_MULTITHREADED)))
                return CuiInvalidOperation;

            HRESULT Status = CoreUICreateEx(0, Face.Put());
            if (SUCCEEDED(Status))
                Status = Face->QueryInterface(cm::IID_Session, Session.PutVoid());
            if (SUCCEEDED(Status))
                Status = CuiServeSession(Session.Get(), StartedEvent, StopEvent);

            Session.Reset();
            Face.Reset();
            CoUninitialize();
            return Status;
        }

    private:
        LONG m_References = 1;
    };
}

/* The thread's message session, as CoreUICreate gives it */
extern "C"
HRESULT
WINAPI
CoreUIFactoryCreate(
    _Outptr_ void **Factory)
{
    if (!Factory)
        return E_POINTER;
    *Factory = nullptr;
    return CoreUICreateEx(0, reinterpret_cast<IUnknown **>(Factory));
}

extern "C"
HRESULT
WINAPI
CoreUIServerCreate(
    _Outptr_ void **Server)
{
    if (!Server)
        return E_POINTER;
    *Server = nullptr;

    CuiServerFactory *Made = new (std::nothrow) CuiServerFactory();
    if (!Made)
        return E_OUTOFMEMORY;
    *Server = static_cast<ICuiServerFactory *>(Made);
    return S_OK;
}
