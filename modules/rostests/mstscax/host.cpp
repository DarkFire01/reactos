#include <stdio.h>
#include "site.h"

class Site : public ClientSite
{
public:
    BOOL Connecting = FALSE;
    BOOL Connected = FALSE;
    BOOL Ended = FALSE;

    HRESULT
    STDMETHODCALLTYPE
    Invoke(
        _In_ DISPID Id,
        _In_ REFIID Iid,
        _In_ LCID Locale,
        _In_ WORD Flags,
        _In_ DISPPARAMS *Params,
        _Out_opt_ VARIANT *Result,
        _Out_opt_ EXCEPINFO *Exception,
        _Out_opt_ UINT *Error)
    {
        switch (Id)
        {
            case 1:
                Connecting = TRUE;
                puts("OnConnecting");
                break;
            case 2:
                Connected = TRUE;
                puts("OnConnected");
                break;
            case 3:
                puts("OnLoginComplete");
                break;
            case 4:
                Ended = TRUE;
                if (Params && Params->cArgs == 1 && V_VT(Params->rgvarg) == VT_I4)
                    printf("OnDisconnected %ld\n", V_I4(Params->rgvarg));
                break;
            case 10:
                if (Params && Params->cArgs == 1 && V_VT(Params->rgvarg) == VT_I4)
                    printf("OnFatalError 0x%08lx\n", (ULONG)V_I4(Params->rgvarg));
                break;
            default:
                return DISP_E_MEMBERNOTFOUND;
        }
        return S_OK;
    }
};

static HRESULT
TestSession(
    _Inout_ Site *Host,
    _In_ IMsRdpClient *Client,
    _In_ IOleInPlaceObject *InPlace,
    _In_ PCWSTR Server)
{
    BSTR Target = SysAllocString(Server);
    if (!Target)
        return E_OUTOFMEMORY;
    HRESULT Status = Client->put_Server(Target);
    SysFreeString(Target);
    if (FAILED(Status))
        return Status;

    Status = Client->Connect();
    if (FAILED(Status))
        return Status;

    BOOL Stopping = FALSE;
    RECT Previous = {};
    while (!Host->Ended)
    {
        MSG Message;
        while (PeekMessageW(&Message, NULL, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&Message);
            DispatchMessageW(&Message);
        }
        RECT Bounds;
        if (!GetClientRect(Host->Parent, &Bounds))
        {
            if (!Stopping && !Host->Ended)
                Client->Disconnect();
            Stopping = TRUE;
        }
        else if (!EqualRect(&Previous, &Bounds))
        {
            InPlace->SetObjectRects(&Bounds, &Bounds);
            Previous = Bounds;
        }
        if (!Host->Ended)
            MsgWaitForMultipleObjects(0, NULL, FALSE, 50, QS_ALLINPUT);
    }
    return Host->Connecting && Host->Connected ? S_OK : E_FAIL;
}

static HRESULT
TestEmbedding(
    _Inout_ Site *Host,
    _In_ IMsRdpClient *Client,
    _In_opt_ PCWSTR Server)
{
    IOleInPlaceActiveObject *Active;
    HRESULT Status = Client->QueryInterface(IID_PPV_ARGS(&Active));
    if (FAILED(Status))
        return Status;
    Active->Release();

    IPersistStreamInit *Persist;
    Status = Client->QueryInterface(IID_PPV_ARGS(&Persist));
    if (FAILED(Status))
        return Status;
    CLSID Class = {};
    Status = Persist->GetClassID(&Class);
    if (SUCCEEDED(Status))
        Status = Persist->InitNew();
    Persist->Release();
    if (FAILED(Status) || Class != __uuidof(MsRdpClientNotSafeForScripting))
        return E_FAIL;

    IViewObject2 *View;
    Status = Client->QueryInterface(IID_PPV_ARGS(&View));
    if (FAILED(Status))
        return Status;
    SIZEL Size;
    Status = View->GetExtent(DVASPECT_CONTENT, -1, NULL, &Size);
    View->Release();
    if (FAILED(Status) || Size.cx <= 0 || Size.cy <= 0)
        return E_FAIL;

    OLECHAR Property[] = L"DesktopWidth";
    LPOLESTR Names[] = {Property};
    DISPID Id;
    HRESULT Lookup = Client->GetIDsOfNames(IID_NULL, Names, 1, LOCALE_USER_DEFAULT, &Id);
    if (FAILED(Lookup) || Id != 12)
        return E_FAIL;
    DISPPARAMS Params = {};
    VARIANT Value;
    VariantInit(&Value);
    Lookup = Client->Invoke(Id, IID_NULL, LOCALE_USER_DEFAULT, DISPATCH_PROPERTYGET,
                            &Params, &Value, NULL, NULL);
    BOOL Valid = SUCCEEDED(Lookup) && V_VT(&Value) == VT_I4 && V_I4(&Value) > 0;
    VariantClear(&Value);
    if (!Valid)
        return E_FAIL;

    IOleObject *Object = NULL;
    IOleInPlaceObject *InPlace = NULL;
    IConnectionPointContainer *Container = NULL;
    IConnectionPoint *Point = NULL;
    DWORD Cookie = 0;
    RECT Bounds;
    HWND Child = NULL;
    BSTR Text = SysAllocString(L"Remote Desktop Connection");
    if (!Text)
        return E_OUTOFMEMORY;
    Status = Client->put_DisconnectedText(Text);
    SysFreeString(Text);

    if (SUCCEEDED(Status))
        Status = Client->QueryInterface(IID_PPV_ARGS(&Container));
    if (SUCCEEDED(Status))
        Status = Container->FindConnectionPoint(__uuidof(IMsTscAxEvents), &Point);
    if (SUCCEEDED(Status))
        Status = Point->Advise(static_cast<IDispatch *>(Host), &Cookie);
    if (SUCCEEDED(Status))
        Status = Client->QueryInterface(IID_PPV_ARGS(&Object));
    if (SUCCEEDED(Status))
        Status = Client->QueryInterface(IID_PPV_ARGS(&InPlace));
    if (SUCCEEDED(Status))
        Status = Object->SetClientSite(Host);
    GetClientRect(Host->Parent, &Bounds);
    if (SUCCEEDED(Status))
    {
        Status = Object->DoVerb(OLEIVERB_INPLACEACTIVATE, NULL, Host,
                                0, Host->Parent, &Bounds);
    }
    if (SUCCEEDED(Status))
        Status = InPlace->GetWindow(&Child);
    if (SUCCEEDED(Status) && (!Host->Shown || !Host->Active ||
        GetParent(Child) != Host->Parent || !IsWindowVisible(Child)))
    {
        Status = E_FAIL;
    }
    if (SUCCEEDED(Status))
    {
        InflateRect(&Bounds, -8, -8);
        Status = InPlace->SetObjectRects(&Bounds, &Bounds);
        RECT Actual;
        if (!GetClientRect(Child, &Actual) || Actual.right != Bounds.right - Bounds.left)
            Status = E_FAIL;
    }

    if (SUCCEEDED(Status) && Server)
    {
        Status = TestSession(Host, Client, InPlace, Server);
    }
    else if (SUCCEEDED(Status))
    {
        if (Client->Connect() != E_INVALIDARG)
            Status = E_FAIL;
        DWORD Start = GetTickCount();
        while (GetTickCount() - Start < 2000 && IsWindow(Host->Parent))
        {
            MSG Message;
            while (PeekMessageW(&Message, NULL, 0, 0, PM_REMOVE))
            {
                TranslateMessage(&Message);
                DispatchMessageW(&Message);
            }
            MsgWaitForMultipleObjects(0, NULL, FALSE, 50, QS_ALLINPUT);
        }
    }

    if (Object)
    {
        Object->Close(OLECLOSE_NOSAVE);
        Object->SetClientSite(NULL);
        Object->Release();
    }
    if (InPlace)
        InPlace->Release();
    if (Point)
    {
        if (Cookie && FAILED(Point->Unadvise(Cookie)))
            Status = E_FAIL;
        Point->Release();
    }
    if (Container)
        Container->Release();
    if (Host->Active || IsWindow(Child))
        return E_FAIL;
    return Status;
}

static HRESULT
TestFactory(
    _In_ HMODULE Module,
    _In_opt_ PCWSTR Server)
{
    typedef HRESULT (WINAPI *GETCLASS)(REFCLSID, REFIID, void **);
    typedef HRESULT (WINAPI *CANUNLOAD)(void);
    GETCLASS GetClass = (GETCLASS)GetProcAddress(Module, "DllGetClassObject");
    CANUNLOAD CanUnload = (CANUNLOAD)GetProcAddress(Module, "DllCanUnloadNow");
    if (!GetClass || !CanUnload || CanUnload() != S_OK)
        return E_FAIL;

    IClassFactory *Factory;
    HRESULT Status = GetClass(__uuidof(MsRdpClientNotSafeForScripting), IID_PPV_ARGS(&Factory));
    if (FAILED(Status))
        return Status;
    IUnknown *Aggregated = NULL;
    Status = Factory->CreateInstance(Factory, IID_PPV_ARGS(&Aggregated));
    if (Status != CLASS_E_NOAGGREGATION || Aggregated)
    {
        if (Aggregated)
            Aggregated->Release();
        Factory->Release();
        return E_FAIL;
    }
    IMsRdpClient *Client;
    Status = Factory->CreateInstance(NULL, IID_PPV_ARGS(&Client));
    Factory->Release();
    if (FAILED(Status))
        return Status;

    Site Host;
    Host.Parent = CreateWindowW(L"STATIC", L"mstscax_test", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                CW_USEDEFAULT, CW_USEDEFAULT, 640, 400, NULL, NULL,
                                GetModuleHandleW(NULL), NULL);
    if (Host.Parent && CanUnload() == S_FALSE)
        Status = TestEmbedding(&Host, Client, Server);
    else
        Status = E_FAIL;
    Client->Release();
    if (IsWindow(Host.Parent))
        DestroyWindow(Host.Parent);
    if (Host.References != 1 || CanUnload() != S_OK)
        return E_FAIL;
    return Status;
}

int
__cdecl
wmain(
    _In_ int Count,
    _In_reads_(Count) WCHAR **Arguments)
{
    PCWSTR Server = NULL;
    if (Count == 2 && !_wcsnicmp(Arguments[1], L"/v:", 3) && Arguments[1][3])
        Server = Arguments[1] + 3;
    else if (Count != 1)
    {
        puts("Usage: mstscax_test.exe [/v:server]");
        return 1;
    }
    HRESULT Status = OleInitialize(NULL);
    if (FAILED(Status))
        return 1;
    WCHAR Path[MAX_PATH];
    DWORD Length = GetModuleFileNameW(NULL, Path, ARRAYSIZE(Path));
    if (!Length || Length >= ARRAYSIZE(Path))
    {
        OleUninitialize();
        return 1;
    }
    PWSTR File = wcsrchr(Path, L'\\');
    if (!File || ARRAYSIZE(Path) - (File + 1 - Path) < ARRAYSIZE(L"mstscax.dll"))
    {
        OleUninitialize();
        return 1;
    }
    lstrcpyW(File + 1, L"mstscax.dll");
    HMODULE Module = LoadLibraryW(Path);
    if (Module)
    {
        Status = TestFactory(Module, Server);
        FreeLibrary(Module);
    }
    else
    {
        Status = HRESULT_FROM_WIN32(GetLastError());
    }
    OleUninitialize();
    printf("mstscax_test 0x%08lx\n", Status);
    return Status != S_OK;
}
