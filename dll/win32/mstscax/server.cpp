#include "control.h"

HINSTANCE Instance;
LONG Objects;

BOOL
WINAPI
DllMain(
    _In_ HINSTANCE Module,
    _In_ DWORD Reason,
    _In_opt_ PVOID Reserved)
{
    if (Reason == DLL_PROCESS_ATTACH)
    {
        Instance = Module;
        DisableThreadLibraryCalls(Module);
    }
    return TRUE;
}

HRESULT
LoadControlLibrary(
    _Out_ ITypeLib **Library)
{
    WCHAR Path[MAX_PATH];
    DWORD Length = GetModuleFileNameW(Instance, Path, ARRAYSIZE(Path));
    if (!Length || Length >= ARRAYSIZE(Path))
        return TYPE_E_CANTLOADLIBRARY;

    return LoadTypeLibEx(Path, REGKIND_NONE, Library);
}

class Factory : public IClassFactory
{
    LONG References;
public:
    Factory() : References(1)
    {
        InterlockedIncrement(&Objects);
    }

    HRESULT
    STDMETHODCALLTYPE
    QueryInterface(
        _In_ REFIID Iid,
        _COM_Outptr_ void **Result)
    {
        if (!Result)
            return E_POINTER;
        *Result = NULL;
        if (Iid != IID_IUnknown && Iid != IID_IClassFactory)
            return E_NOINTERFACE;
        *Result = this;
        AddRef();
        return S_OK;
    }

    ULONG STDMETHODCALLTYPE AddRef()
    {
        return InterlockedIncrement(&References);
    }

    ULONG STDMETHODCALLTYPE Release()
    {
        LONG Count = InterlockedDecrement(&References);
        if (!Count)
        {
            delete this;
            InterlockedDecrement(&Objects);
        }
        return Count;
    }

    HRESULT
    STDMETHODCALLTYPE
    CreateInstance(
        _In_opt_ IUnknown *Outer,
        _In_ REFIID Iid,
        _COM_Outptr_ void **Result)
    {
        if (!Result)
            return E_POINTER;
        *Result = NULL;
        if (Outer)
            return CLASS_E_NOAGGREGATION;
        return CreateControl(Iid, Result);
    }

    HRESULT
    STDMETHODCALLTYPE
    LockServer(
        _In_ BOOL Lock)
    {
        if (Lock)
            InterlockedIncrement(&Objects);
        else
            InterlockedDecrement(&Objects);
        return S_OK;
    }
};

extern "C" HRESULT
WINAPI
DllGetClassObject(
    _In_ REFCLSID Class,
    _In_ REFIID Iid,
    _COM_Outptr_ void **Result)
{
    if (!Result)
        return E_POINTER;
    *Result = NULL;
    if (Class != CLSID_MsRdpClientNotSafeForScripting)
        return CLASS_E_CLASSNOTAVAILABLE;

    Factory *Object = new Factory;
    if (!Object)
        return E_OUTOFMEMORY;
    HRESULT Status = Object->QueryInterface(Iid, Result);
    Object->Release();
    return Status;
}

extern "C" HRESULT WINAPI DllCanUnloadNow()
{
    return Objects ? S_FALSE : S_OK;
}

extern "C" DWORD WINAPI DllGetTscCtlVer()
{
    return 26100;
}

static const WCHAR ClassKey[] = L"CLSID\\{7CACBD7B-0D99-468F-AC33-22E495C0AFE5}";

static HRESULT
WriteValue(
    _In_ HKEY Parent,
    _In_ PCWSTR Path,
    _In_opt_ PCWSTR Name,
    _In_ PCWSTR Value)
{
    HKEY Key;
    LONG Error = RegCreateKeyExW(Parent, Path, 0, NULL, 0, KEY_WRITE, NULL, &Key, NULL);
    if (Error == ERROR_SUCCESS)
    {
        Error = RegSetValueExW(Key, Name, 0, REG_SZ, (const BYTE *)Value,
                               (lstrlenW(Value) + 1) * sizeof(*Value));
        RegCloseKey(Key);
    }
    return HRESULT_FROM_WIN32(Error);
}

extern "C" HRESULT WINAPI DllRegisterServer()
{
    WCHAR Path[MAX_PATH];
    DWORD Length = GetModuleFileNameW(Instance, Path, ARRAYSIZE(Path));
    if (!Length || Length >= ARRAYSIZE(Path))
        return SELFREG_E_CLASS;

    ITypeLib *Library;
    HRESULT Status = LoadControlLibrary(&Library);
    if (FAILED(Status))
        return Status;
    Status = RegisterTypeLib(Library, Path, NULL);
    Library->Release();
    if (FAILED(Status))
        return Status;

    HKEY Key;
    LONG Error = RegCreateKeyExW(HKEY_CLASSES_ROOT, ClassKey, 0, NULL, 0,
                                 KEY_WRITE, NULL, &Key, NULL);
    if (Error)
        return HRESULT_FROM_WIN32(Error);

    Status = WriteValue(Key, L"InprocServer32", NULL, Path);
    if (SUCCEEDED(Status))
        Status = WriteValue(Key, L"InprocServer32", L"ThreadingModel", L"Apartment");
    if (SUCCEEDED(Status))
        Status = WriteValue(Key, L"Control", NULL, L"");
    if (SUCCEEDED(Status))
        Status = WriteValue(Key, L"TypeLib", NULL, L"{8C11EFA1-92C3-11D1-BC1E-00C04FA31489}");
    RegCloseKey(Key);
    return Status;
}

extern "C" HRESULT WINAPI DllUnregisterServer()
{
    LONG Error = RegDeleteTreeW(HKEY_CLASSES_ROOT, ClassKey);
    if (Error && Error != ERROR_FILE_NOT_FOUND)
        return HRESULT_FROM_WIN32(Error);
#ifdef _WIN64
    SYSKIND Kind = SYS_WIN64;
#else
    SYSKIND Kind = SYS_WIN32;
#endif
    return UnRegisterTypeLib(LIBID_MSTSCLib, 1, 0, 0, Kind);
}
