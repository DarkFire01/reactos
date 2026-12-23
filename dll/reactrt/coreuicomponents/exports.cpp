/*
 * PROJECT:     ReactOS Core UI Components
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Flat exports of CoreUIComponents.dll: CoreUI factories, window factories, MinUser input and the service
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "coreuicomponents.hpp"

#include <intrin.h>
#include <winsvc.h>
#include <windows.ui.core.corewindowfactory.h>

/* Window client adapter the navigation client hands to its CoreWindow */
struct __declspec(uuid("6d015416-85e6-48c2-8b21-66b2be166aeb")) __declspec(novtable) ICuiWindowClientAdapter : IUnknown
{
};

/* Creation operation RegisterNavigationClientWindowAdapter returns; only its IID is checked */
struct __declspec(uuid("abf53c57-ee50-5342-b52a-26e3b8cc024f")) __declspec(novtable) ICuiAdapterCreateOperation : IUnknown
{
};

/* Window identity a duplicate window factory is made for; only its IID is checked */
struct __declspec(uuid("79b9d5f2-879e-4b89-b798-79e47598030c")) __declspec(novtable) ICuiDuplicateWindowSource : IUnknown
{
};

/* Source of the view a duplicate window factory copies */
struct __declspec(uuid("45d64a29-a63e-4cb6-b498-5781d298cb4f")) __declspec(novtable) ICuiDuplicateViewSource : IUnknown
{
};

namespace
{
    /* What a delay loaded API set that is not on the system leaves behind */
    constexpr HRESULT CuiApiSetMissing = HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);

    /* The thread's last error as an HRESULT, passed through when it is not a positive code */
    HRESULT
    CuiLastError()
    {
        const DWORD Error = GetLastError();
        if (static_cast<LONG>(Error) > 0)
            return HRESULT_FROM_WIN32(Error);
        return static_cast<HRESULT>(Error);
    }

    /* UAP window factory as CoreUI hands it to the activation broker */
    class CuiWindowFactory final : public rt::Object<CuiWindowFactory, wuc::ICoreWindowFactory>
    {
    public:
        static constexpr std::wstring_view ClassName() { return L"Windows.UI.Core.UAPCoreWindowFactory"; }

        explicit CuiWindowFactory(
            _In_ bool ReuseAllowed) noexcept : m_ReuseAllowed(ReuseAllowed)
        {
        }

        STDMETHODIMP
        GetTrustLevel(
            _Out_ TrustLevel *Level) override
        {
            if (!Level)
                return E_POINTER;
            *Level = PartialTrust;
            return S_OK;
        }

        /* Windows makes the window through the private factory interfaces; this one never does */
        STDMETHODIMP
        CreateCoreWindow(
            _In_opt_ HSTRING Title,
            _Outptr_ wuc::ICoreWindow **Window) override
        {
            UNREFERENCED_PARAMETER(Title);

            if (Window)
                *Window = nullptr;
            return E_NOTIMPL;
        }

        STDMETHODIMP
        get_WindowReuseAllowed(
            _Out_ boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_ReuseAllowed;
            return S_OK;
        }

    private:
        boolean m_ReuseAllowed;
    };

    /* MinUser input injector thread state */
    HANDLE CuiInjectorReady;
    HWND CuiInjectorWindow;

    /* Service host data svchost pushes before ServiceMain */
    PVOID CuiServiceGlobals;
    SERVICE_STATUS_HANDLE CuiServiceStatus;

    LRESULT
    CALLBACK
    CuiInjectorProc(
        _In_ HWND Window,
        _In_ UINT Message,
        _In_ WPARAM WParam,
        _In_ LPARAM LParam)
    {
        if (Message != WM_USER)
            return DefWindowProcW(Window, Message, WParam, LParam);

        /* The input host API set is absent, so there is no endpoint to attach */
        *reinterpret_cast<void **>(WParam) = nullptr;
        return 0;
    }

    /* Asks the injector thread for its input endpoint, after waiting for it to come up */
    HRESULT
    CuiGetInputEndpoint(
        _Out_ void **Endpoint)
    {
        DWORD_PTR Result = 0;

        *Endpoint = nullptr;
        while (!CuiInjectorReady)
            Sleep(100);
        if (WaitForSingleObject(CuiInjectorReady, 60000) != WAIT_OBJECT_0)
            __fastfail(FAST_FAIL_FATAL_APP_EXIT);
        if (!CuiInjectorWindow)
            return E_UNEXPECTED;

        if (!SendMessageTimeoutW(CuiInjectorWindow, WM_USER, reinterpret_cast<WPARAM>(Endpoint), 0, SMTO_BLOCK, INFINITE, &Result))
            __fastfail(FAST_FAIL_FATAL_APP_EXIT);
        if (*Endpoint)
            return S_OK;
        return CuiApiSetMissing;
    }

    DWORD
    WINAPI
    CuiServiceHandler(
        _In_ DWORD Control,
        _In_ DWORD EventType,
        _In_opt_ LPVOID EventData,
        _In_opt_ LPVOID Context)
    {
        UNREFERENCED_PARAMETER(Control);
        UNREFERENCED_PARAMETER(EventType);
        UNREFERENCED_PARAMETER(EventData);
        UNREFERENCED_PARAMETER(Context);

        return ERROR_CALL_NOT_IMPLEMENTED;
    }
}

/* The Cn message runtime behind the CoreUI client and server factories is not part of ReactOS */
extern "C"
HRESULT
WINAPI
CoreUIClientCreate(
    _Outptr_ void **Client)
{
    if (!Client)
        return E_POINTER;
    *Client = nullptr;
    return E_NOTIMPL;
}

/* The Cn message runtime behind the CoreUI client and server factories is not part of ReactOS */
extern "C"
HRESULT
WINAPI
CoreUIClientTestCreate(
    _Outptr_ void **Client)
{
    if (!Client)
        return E_POINTER;
    *Client = nullptr;
    return E_NOTIMPL;
}

extern "C"
HRESULT
WINAPI
CoreUIConfigureTestHost(VOID)
{
    return S_OK;
}

/* The Cn message runtime behind the CoreUI client and server factories is not part of ReactOS */
extern "C"
HRESULT
WINAPI
CoreUIServerTestCreate(
    _Outptr_ void **Server)
{
    if (!Server)
        return E_POINTER;
    *Server = nullptr;
    return E_NOTIMPL;
}

extern "C"
HRESULT
WINAPI
CoreUICreateICoreWindowFactory(
    _In_ UINT32 ViewId,
    _In_opt_ void *AppId,
    _In_opt_ void *Arguments,
    _In_ UINT32 Flags,
    _In_ BOOLEAN LoadSplashScreen,
    _Outptr_ wuc::ICoreWindowFactory **Factory)
{
    UNREFERENCED_PARAMETER(ViewId);
    UNREFERENCED_PARAMETER(AppId);
    UNREFERENCED_PARAMETER(Arguments);
    UNREFERENCED_PARAMETER(LoadSplashScreen);

    if (!Factory)
        return E_POINTER;

    /* Flag 1 keeps the window from being handed to a later activation */
    rt::ComPtr<CuiWindowFactory> Made = rt::Make<CuiWindowFactory>((Flags & 1) == 0);
    if (!Made)
        return E_OUTOFMEMORY;

    *Factory = Made.Detach();
    return S_OK;
}

extern "C"
HRESULT
WINAPI
CoreUICreateICoreWindowFactoryEx(
    _In_opt_ void *AppId,
    _In_ const GUID *ActivationId,
    _In_opt_ void *Host,
    _In_opt_ void *SplashImage,
    _In_opt_ void *SplashColor,
    _In_opt_ void *Context,
    _In_opt_ void *Reserved,
    _In_ UINT32 Flags,
    _Outptr_ wuc::ICoreWindowFactory **Factory)
{
    UNREFERENCED_PARAMETER(AppId);
    UNREFERENCED_PARAMETER(ActivationId);
    UNREFERENCED_PARAMETER(Host);
    UNREFERENCED_PARAMETER(SplashImage);
    UNREFERENCED_PARAMETER(SplashColor);
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(Reserved);

    if (!Factory)
        return E_POINTER;
    *Factory = nullptr;

    /* Here flag 0x10 is the one that keeps the window from reuse */
    rt::ComPtr<CuiWindowFactory> Made = rt::Make<CuiWindowFactory>((Flags & 0x10) == 0);
    if (!Made)
        return E_OUTOFMEMORY;

    *Factory = Made.Detach();
    return S_OK;
}

extern "C"
HRESULT
WINAPI
CoreUICreateDuplicateWindowFactory(
    _In_opt_ void *AppId,
    _In_opt_ void *Arguments,
    _In_ REFIID SourceIid,
    _In_ IUnknown *Source,
    _In_ REFIID FactoryIid,
    _Outptr_ void **Factory)
{
    rt::ComPtr<ICuiDuplicateViewSource> View;

    UNREFERENCED_PARAMETER(AppId);
    UNREFERENCED_PARAMETER(Arguments);
    UNREFERENCED_PARAMETER(Factory);

    if (!IsEqualIID(SourceIid, __uuidof(ICuiDuplicateWindowSource)))
        return E_INVALIDARG;
    if (!IsEqualIID(FactoryIid, __uuidof(wuc::ICoreWindowFactory)))
        return E_INVALIDARG;

    HRESULT Status = Source->QueryInterface(__uuidof(ICuiDuplicateViewSource), View.PutVoid());
    if (FAILED(Status))
        return Status;

    /* The duplicate needs a navigation server task, which desktop does not run */
    return E_NOTIMPL;
}

extern "C"
HRESULT
WINAPI
CreateNavigationClientWindowAdapter(
    _In_ UINT32 ViewId,
    _In_ REFIID Iid,
    _Outptr_ void **Adapter)
{
    rt::ComPtr<wuc::ICoreWindow> Window;
    HWND WindowHandle;

    UNREFERENCED_PARAMETER(ViewId);
    UNREFERENCED_PARAMETER(Adapter);

    if (!IsEqualIID(Iid, __uuidof(ICuiWindowClientAdapter)))
        return E_INVALIDARG;

    HRESULT Status = CuiGetThreadCoreWindow(Window.Put(), &WindowHandle);
    if (FAILED(Status))
        return Status;

    /* The adapter is a navigation server task, which desktop does not run */
    return E_NOTIMPL;
}

extern "C"
HRESULT
WINAPI
RegisterNavigationClientWindowAdapter(
    _In_ HWND Window,
    _In_ REFIID AdapterIid,
    _In_ IUnknown *Adapter,
    _In_ REFIID OperationIid,
    _Outptr_ void **Operation)
{
    UNREFERENCED_PARAMETER(Window);
    UNREFERENCED_PARAMETER(Adapter);
    UNREFERENCED_PARAMETER(Operation);

    if (!IsEqualIID(AdapterIid, __uuidof(ICuiWindowClientAdapter)))
        return E_INVALIDARG;
    if (!IsEqualIID(OperationIid, __uuidof(ICuiAdapterCreateOperation)))
        return E_INVALIDARG;

    /* Only adapters from CreateNavigationClientWindowAdapter qualify, and none can be made here */
    return E_NOTIMPL;
}

/* Windows faults when the input host API set is missing; the failure is returned instead */
extern "C"
HRESULT
WINAPI
MinUserGetInputHost(
    _Outptr_ IUnknown **InputHost)
{
    void *Endpoint;

    *InputHost = nullptr;
    return CuiGetInputEndpoint(&Endpoint);
}

/* Windows faults when the input host API set is missing; the failure is returned instead */
extern "C"
HRESULT
WINAPI
MinUserGetInputRoutingInfo(
    _Out_ void *RoutingInfo)
{
    rt::ComPtr<IUnknown> Session;
    void *Endpoint;

    UNREFERENCED_PARAMETER(RoutingInfo);

    HRESULT Status = CoreUICreate(Session.Put());
    if (FAILED(Status))
        return Status;
    return CuiGetInputEndpoint(&Endpoint);
}

extern "C"
HRESULT
WINAPI
MinUserInputInitialize(VOID)
{
    WNDCLASSW Class = {};
    ATOM Atom;

    CuiInjectorReady = CreateEventW(nullptr, TRUE, FALSE, nullptr);

    Class.lpfnWndProc = CuiInjectorProc;
    Class.lpszClassName = L"MinUserInputInjectorWindowClass";

    if (!SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST))
        return CuiLastError();
    if (CuiInjectorWindow)
        return E_UNEXPECTED;

    Atom = RegisterClassW(&Class);
    if (!Atom)
        return CuiLastError();

    CuiInjectorWindow = CreateWindowExW(0,
                                        MAKEINTATOM(Atom),
                                        nullptr,
                                        0,
                                        CW_USEDEFAULT,
                                        CW_USEDEFAULT,
                                        CW_USEDEFAULT,
                                        CW_USEDEFAULT,
                                        HWND_MESSAGE,
                                        nullptr,
                                        nullptr,
                                        nullptr);
    if (!CuiInjectorWindow)
        return CuiLastError();

    SetEvent(CuiInjectorReady);
    return S_OK;
}

extern "C"
HRESULT
WINAPI
MinUserNotifyOneCoreTransformMode(
    _In_ UINT32 Mode)
{
    UNREFERENCED_PARAMETER(Mode);
    return S_OK;
}

/* Redirection runs on the Cn message runtime, so registration stops at its factory */
extern "C"
HRESULT
WINAPI
MinUserRegisterPointerInputTarget(
    _In_ UINT32 Target,
    _In_ const void *Info,
    _In_ INT32 Kind,
    _In_ BOOL Exclusive)
{
    void *Factory;

    UNREFERENCED_PARAMETER(Target);
    UNREFERENCED_PARAMETER(Info);
    UNREFERENCED_PARAMETER(Kind);
    UNREFERENCED_PARAMETER(Exclusive);

    const HRESULT Status = CoreUIFactoryCreate(&Factory);
    if (FAILED(Status))
        return Status;
    static_cast<IUnknown *>(Factory)->Release();
    return E_NOTIMPL;
}

/* The view hit test client comes from the input host API set, which is absent */
extern "C"
HRESULT
WINAPI
MinUserRequestViewHitTest(
    _In_ UINT32 X,
    _In_ UINT32 Y,
    _In_opt_ void *Context)
{
    UNREFERENCED_PARAMETER(X);
    UNREFERENCED_PARAMETER(Y);
    UNREFERENCED_PARAMETER(Context);

    return CuiApiSetMissing;
}

/* No registration ever reaches the redirection factory, so there is nothing to redo */
extern "C"
HRESULT
WINAPI
MinUserReregisterPointerInputTargets(VOID)
{
    return S_OK;
}

/* No registration ever reaches the redirection factory, so there is nothing to undo */
extern "C"
HRESULT
WINAPI
MinUserUnregisterPointerInputTarget(
    _In_ UINT32 Target,
    _In_ const void *Info,
    _In_ INT32 Kind)
{
    UNREFERENCED_PARAMETER(Target);
    UNREFERENCED_PARAMETER(Info);
    UNREFERENCED_PARAMETER(Kind);

    return S_OK;
}

extern "C"
VOID
WINAPI
ServiceMain(
    _In_ DWORD Argc,
    _In_reads_(Argc) LPWSTR *Argv)
{
    SERVICE_STATUS Status = {};

    /* Windows faults on purpose for a missing or unknown service name */
    if (!Argc || _wcsicmp(Argv[0], L"CoreUINavigation") != 0)
        __fastfail(FAST_FAIL_INVALID_ARG);

    /* The navigation server is not ported, so the service stops as soon as it starts */
    CuiServiceStatus = RegisterServiceCtrlHandlerExW(Argv[0], CuiServiceHandler, nullptr);
    if (!CuiServiceStatus)
        return;

    Status.dwServiceType = SERVICE_WIN32_SHARE_PROCESS;
    Status.dwCurrentState = SERVICE_STOPPED;
    Status.dwWin32ExitCode = ERROR_NOT_SUPPORTED;
    SetServiceStatus(CuiServiceStatus, &Status);
}

extern "C"
VOID
WINAPI
SvchostPushServiceGlobals(
    _In_ PVOID Globals)
{
    CuiServiceGlobals = Globals;
}
