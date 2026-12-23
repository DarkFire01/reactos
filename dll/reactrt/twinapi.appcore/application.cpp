/*
 * PROJECT:     ReactOS Application Model Core
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.ApplicationModel.Core.CoreApplication and the application server
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "appcore.hpp"
#include <shellapi.h>
#include <appmodel.h>
#include <shlwapi.h>

/* Service identity of the view service; the same GUID as ICoreApplication */
static const GUID AcViewServiceId = { 0x0aacf7a4, 0x5e1d, 0x49df, { 0x80, 0x34, 0xfb, 0x6a, 0x68, 0xbc, 0x5e, 0xd1 } };

extern "C"
DECLSPEC_NORETURN
VOID
WINAPI
RoFailFastWithErrorContext(
    _In_ HRESULT Error);

extern "C"
HRESULT
WINAPI
SetRestrictedErrorInfo(
    _In_opt_ IRestrictedErrorInfo *Info);

/* What ForwardRemoteError answers in the process that owns the shell window */
static constexpr HRESULT AcErrorFromShellProcess = static_cast<HRESULT>(0x80004021);

template <>
struct rt::InterfaceName<wf::IAsyncOperation<wac::AppRestartFailureReason>>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.IAsyncOperation`1<Windows.ApplicationModel.Core.AppRestartFailureReason>";
};

namespace
{
    /* Server registration entry points, looked up at run time so a combase without them still loads us */
    using GetServerClassesFunction = HRESULT(WINAPI *)(HSTRING, HSTRING **, DWORD *);
    using RegisterFactoriesFunction = HRESULT(WINAPI *)(HSTRING *, PFNGETACTIVATIONFACTORY *, UINT32, RO_REGISTRATION_COOKIE *);
    using RevokeFactoriesFunction = void(WINAPI *)(RO_REGISTRATION_COOKIE);
    using ShutdownDelayFunction = HRESULT(WINAPI *)(HANDLE, DWORD);

    /* Windows exports CoRegisterServerShutdownDelay from combase by this ordinal only */
    constexpr WORD ShutdownDelayOrdinal = 69;

    class AppState
    {
    public:
        std::mutex Lock;
        rt::String Id;
        rt::String Aumid;
        rt::String PackageFullName;
        rt::String DisplayName;
        bool Packaged = false;
        rt::ComPtr<wfc::IPropertySet> Properties;
        rt::ComPtr<wfc::IPropertySet> PrivateProperties;
        HANDLE ExitEvent = nullptr;
        HANDLE MainViewEvent = nullptr;
        std::atomic<LONG> RunState{ 0 };
        bool Started = false;
        rt::ComPtr<wac::IFrameworkViewSource> Source;
        rt::ComPtr<wf::IGetActivationFactory> Factories;
        RO_REGISTRATION_COOKIE Cookie = nullptr;
        bool ShutdownDelayed = false;
        std::atomic<LONG> ServerReferences{ 0 };
        std::vector<std::shared_ptr<ViewHost>> Views;
        std::shared_ptr<ViewHost> MainHost;
        bool MainActivated = false;
        rt::ComPtr<IUnknown> Site;
        rt::GlobalPtr<IUnknown> SiteGlobal;
        HANDLE ViewService = nullptr;
        AcEvents Events;
    };

    AppState *Application;
    INIT_ONCE ApplicationOnce = INIT_ONCE_STATIC_INIT;

    HMODULE
    Combase() noexcept
    {
        return GetModuleHandleW(L"combase.dll");
    }

    /* True when some export name maps to the ordinal, which means it is not the unnamed one we want */
    bool
    OrdinalHasName(
        _In_ HMODULE Module,
        _In_ WORD Ordinal) noexcept
    {
        const BYTE *Base = reinterpret_cast<const BYTE *>(Module);
        const auto *Dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(Base);
        const auto *Nt = reinterpret_cast<const IMAGE_NT_HEADERS *>(Base + Dos->e_lfanew);
        const IMAGE_DATA_DIRECTORY &Directory = Nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];

        if (!Directory.VirtualAddress)
            return true;
        const auto *Exports = reinterpret_cast<const IMAGE_EXPORT_DIRECTORY *>(Base + Directory.VirtualAddress);
        const WORD *Ordinals = reinterpret_cast<const WORD *>(Base + Exports->AddressOfNameOrdinals);
        for (DWORD Index = 0; Index < Exports->NumberOfNames; Index++)
        {
            if (Ordinals[Index] + Exports->Base == Ordinal)
                return true;
        }
        return false;
    }

    ShutdownDelayFunction
    FindShutdownDelay() noexcept
    {
        HMODULE Module = Combase();
        FARPROC Found;

        if (!Module)
            return nullptr;
        Found = GetProcAddress(Module, "CoRegisterServerShutdownDelay");
        if (!Found && !OrdinalHasName(Module, ShutdownDelayOrdinal))
            Found = GetProcAddress(Module, MAKEINTRESOURCEA(ShutdownDelayOrdinal));
        return reinterpret_cast<ShutdownDelayFunction>(Found);
    }

    /* Copies the text of an XML attribute that follows Start in Text */
    std::wstring
    Attribute(
        _In_ std::wstring_view Tag,
        _In_ std::wstring_view Name)
    {
        size_t Where = 0;

        while ((Where = Tag.find(Name, Where)) != std::wstring_view::npos)
        {
            const bool Whole = Where > 0 && iswspace(Tag[Where - 1]);
            size_t Cursor = Where + Name.size();
            while (Cursor < Tag.size() && iswspace(Tag[Cursor]))
                Cursor++;
            if (Whole && Cursor < Tag.size() && Tag[Cursor] == L'=')
            {
                Cursor++;
                while (Cursor < Tag.size() && iswspace(Tag[Cursor]))
                    Cursor++;
                if (Cursor < Tag.size() && (Tag[Cursor] == L'"' || Tag[Cursor] == L'\''))
                {
                    const size_t End = Tag.find(Tag[Cursor], Cursor + 1);
                    if (End != std::wstring_view::npos)
                        return std::wstring(Tag.substr(Cursor + 1, End - Cursor - 1));
                }
            }
            Where += Name.size();
        }
        return std::wstring();
    }

    std::wstring
    Unescape(
        _In_ std::wstring Text)
    {
        static const struct
        {
            const wchar_t *Entity;
            wchar_t Value;
        } Entities[] = { { L"&lt;", L'<' }, { L"&gt;", L'>' }, { L"&quot;", L'"' }, { L"&apos;", L'\'' }, { L"&amp;", L'&' } };

        for (const auto &Entry : Entities)
        {
            size_t Where;
            while ((Where = Text.find(Entry.Entity)) != std::wstring::npos)
                Text.replace(Where, wcslen(Entry.Entity), 1, Entry.Value);
        }
        return Text;
    }

    /* A manifest string as the frame shows it: an ms-resource reference is looked up in the package's resources */
    std::wstring
    ResolveManifestString(
        _In_ const std::wstring &Value)
    {
        static const WCHAR Scheme[] = L"ms-resource:";
        const size_t SchemeLength = ARRAYSIZE(Scheme) - 1;
        WCHAR FullName[PACKAGE_FULL_NAME_MAX_LENGTH + 1];
        UINT32 Length = ARRAYSIZE(FullName);
        WCHAR Resolved[1024];

        if (Value.size() < SchemeLength || _wcsnicmp(Value.c_str(), Scheme, SchemeLength))
            return Value;
        if (GetCurrentPackageFullName(&Length, FullName) != ERROR_SUCCESS)
            return Value;

        /* The package name is the full name up to its first underscore */
        const std::wstring Name(FullName, wcscspn(FullName, L"_"));
        std::wstring Reference = Value.substr(SchemeLength);
        if (Reference.compare(0, 2, L"//") == 0)
            Reference = Scheme + Reference;
        else if (!Reference.empty() && Reference[0] == L'/')
            Reference = std::wstring(Scheme) + L"//" + Name + Reference;
        else
            Reference = std::wstring(Scheme) + L"//" + Name + L"/Resources/" + Reference;

        const std::wstring Indirect = std::wstring(L"@{") + FullName + L"?" + Reference + L"}";
        if (FAILED(SHLoadIndirectString(Indirect.c_str(), Resolved, ARRAYSIZE(Resolved), nullptr)))
            return Value;
        return Resolved;
    }

    /* An attribute of this application's VisualElements in the package manifest */
    std::wstring
    ManifestVisualElement(
        _In_ std::wstring_view ApplicationId,
        _In_ PCWSTR Name)
    {
        WCHAR Path[MAX_PATH];
        UINT32 Length = ARRAYSIZE(Path);

        if (GetCurrentPackagePath(&Length, Path) != ERROR_SUCCESS || wcscat_s(Path, ARRAYSIZE(Path), L"\\AppxManifest.xml"))
            return std::wstring();

        HANDLE File = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (File == INVALID_HANDLE_VALUE)
            return std::wstring();
        std::string Bytes;
        LARGE_INTEGER Size;
        DWORD Read = 0;
        if (GetFileSizeEx(File, &Size) && Size.QuadPart < 0x1000000)
        {
            Bytes.resize(static_cast<size_t>(Size.QuadPart));
            if (!ReadFile(File, Bytes.data(), static_cast<DWORD>(Bytes.size()), &Read, nullptr))
                Read = 0;
        }
        CloseHandle(File);

        std::wstring Text(Read, L'\0');
        Text.resize(MultiByteToWideChar(CP_UTF8, 0, Bytes.data(), static_cast<int>(Read), Text.data(), static_cast<int>(Text.size())));

        size_t Where = 0;
        while ((Where = Text.find(L"<Application", Where)) != std::wstring::npos)
        {
            const size_t TagEnd = Text.find(L'>', Where);
            const size_t Close = Text.find(L"</Application>", Where);
            if (TagEnd == std::wstring::npos)
                break;
            const std::wstring_view Tag(Text.data() + Where, TagEnd - Where);
            Where = TagEnd;
            if (Attribute(Tag, L"Id") != ApplicationId)
                continue;

            const size_t Visual = Text.find(L"VisualElements", TagEnd);
            if (Visual == std::wstring::npos || (Close != std::wstring::npos && Visual > Close))
                break;
            const size_t VisualEnd = Text.find(L'>', Visual);
            if (VisualEnd == std::wstring::npos)
                break;
            return Unescape(Attribute(std::wstring_view(Text.data() + Visual, VisualEnd - Visual), Name));
        }
        return std::wstring();
    }

    BOOL
    CALLBACK
    CreateApplication(
        _In_ PINIT_ONCE Once,
        _In_opt_ PVOID Parameter,
        _Out_opt_ PVOID *Context)
    {
        UNREFERENCED_PARAMETER(Once);
        UNREFERENCED_PARAMETER(Parameter);
        UNREFERENCED_PARAMETER(Context);

        AppState *State = new (std::nothrow) AppState();
        if (!State)
            return FALSE;
        State->ExitEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        State->MainViewEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!State->ExitEvent || !State->MainViewEvent)
        {
            if (State->ExitEvent)
                CloseHandle(State->ExitEvent);
            if (State->MainViewEvent)
                CloseHandle(State->MainViewEvent);
            delete State;
            return FALSE;
        }

        /* The id is the application part of the AUMID, after the '!' */
        WCHAR Aumid[APPLICATION_USER_MODEL_ID_MAX_LENGTH];
        UINT32 Length = ARRAYSIZE(Aumid);
        if (GetCurrentApplicationUserModelId(&Length, Aumid) == ERROR_SUCCESS)
        {
            const wchar_t *Bang = wcschr(Aumid, L'!');
            State->Aumid.Set(Aumid);
            State->Id.Set(Bang ? Bang + 1 : L"");
        }

        WCHAR FullName[PACKAGE_FULL_NAME_MAX_LENGTH + 1];
        Length = ARRAYSIZE(FullName);
        if (GetCurrentPackageFullName(&Length, FullName) == ERROR_SUCCESS)
        {
            State->Packaged = true;
            State->PackageFullName.Set(FullName);
        }

        Application = State;
        return TRUE;
    }

    AppState *
    App() noexcept
    {
        if (!InitOnceExecuteOnce(&ApplicationOnce, CreateApplication, nullptr, nullptr))
            return nullptr;
        return Application;
    }

    /* Reads argv[argc - 1], which must be -ServerName:<name> */
    HRESULT
    ServerNameFromCommandLine(
        _Out_ rt::String &Name)
    {
        int Count = 0;
        LPWSTR *Arguments = CommandLineToArgvW(GetCommandLineW(), &Count);
        static const wchar_t Prefix[] = L"-ServerName:";
        HRESULT Status;

        if (!Arguments)
            return HRESULT_FROM_WIN32(GetLastError());
        if (Count < 1 || !Arguments[Count - 1])
        {
            LocalFree(Arguments);
            return E_POINTER;
        }

        const std::wstring_view Last(Arguments[Count - 1]);
        const std::wstring_view Expected(Prefix, ARRAYSIZE(Prefix) - 1);
        if (Last.size() <= Expected.size())
        {
            /* Too short to carry the prefix; Windows takes it as the name itself */
            Status = Name.Set(Last);
        }
        else if (Last.substr(0, Expected.size()) != Expected)
        {
            const rt::StringReference Message(L"serverName");
            RoOriginateError(E_INVALIDARG, Message.Get());
            Status = E_INVALIDARG;
        }
        else
        {
            Status = Name.Set(Last.substr(Expected.size()));
        }
        LocalFree(Arguments);
        return Status;
    }

    /* Registers CoreApplication's factory for every class the server owns */
    HRESULT
    RegisterApplicationServers(
        _In_ AppState *State)
    {
        rt::String ServerName;
        HSTRING *Classes = nullptr;
        DWORD Count = 0;
        HRESULT Status;

        Status = ServerNameFromCommandLine(ServerName);
        if (FAILED(Status))
            return Status;

        HMODULE Module = Combase();
        auto GetServerClasses = reinterpret_cast<GetServerClassesFunction>(GetProcAddress(Module, "RoGetServerActivatableClasses"));
        auto RegisterFactories = reinterpret_cast<RegisterFactoriesFunction>(GetProcAddress(Module, "RoRegisterActivationFactories"));
        if (!GetServerClasses || !RegisterFactories)
            AcFailFast(HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND));

        Status = GetServerClasses(ServerName.Get(), &Classes, &Count);
        if (FAILED(Status))
            AcFailFast(Status);

        std::vector<PFNGETACTIVATIONFACTORY> Callbacks;
        try
        {
            Callbacks.assign(Count, AcGetServerFactory);
        }
        catch (...)
        {
            AcFailFast(E_OUTOFMEMORY);
        }

        /* COM signals the exit event two seconds after the last server reference goes */
        ShutdownDelayFunction ShutdownDelay = FindShutdownDelay();
        if (ShutdownDelay)
        {
            Status = ShutdownDelay(State->ExitEvent, 2000);
            State->ShutdownDelayed = SUCCEEDED(Status);
        }
        else
        {
            Status = S_OK;
        }

        if (SUCCEEDED(Status))
        {
            Status = RegisterFactories(Classes, Callbacks.data(), Count, &State->Cookie);
            if (FAILED(Status))
                AcFailFast(Status);
        }

        for (DWORD Index = 0; Index < Count; Index++)
            WindowsDeleteString(Classes[Index]);
        CoTaskMemFree(Classes);
        return Status;
    }

    /* Publishes the application object in a named section other processes of the user can open */
    HRESULT
    RegisterViewService(
        _In_ AppState *State,
        _In_ IUnknown *Service)
    {
        rt::ComPtr<IStream> Stream;
        FILETIME Created, Unused;
        WCHAR Name[64];
        HRESULT Status;

        if (!GetProcessTimes(GetCurrentProcess(), &Created, &Unused, &Unused, &Unused))
            return HRESULT_FROM_WIN32(GetLastError());
        swprintf_s(Name, ARRAYSIZE(Name), L"ApplicationService:%x%I64x", GetCurrentProcessId(),
                   (static_cast<ULONGLONG>(Created.dwHighDateTime) << 32) | Created.dwLowDateTime);

        Status = CreateStreamOnHGlobal(nullptr, TRUE, Stream.Put());
        if (FAILED(Status))
            return Status;
        Status = CoMarshalInterface(Stream.Get(), __uuidof(wac::ICoreApplication), Service, MSHCTX_LOCAL, nullptr, MSHLFLAGS_TABLESTRONG);
        if (FAILED(Status))
            return Status;

        HGLOBAL Memory = nullptr;
        GetHGlobalFromStream(Stream.Get(), &Memory);
        STATSTG Stat = {};
        Stream->Stat(&Stat, STATFLAG_NONAME);
        const DWORD DataSize = Stat.cbSize.LowPart;

        /* Layout: service GUID, data size, then the marshaled interface */
        const DWORD Total = sizeof(GUID) + sizeof(DWORD) + DataSize;
        HANDLE Section = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, Total, Name);
        if (!Section)
        {
            Status = HRESULT_FROM_WIN32(GetLastError());
        }
        else
        {
            BYTE *View = static_cast<BYTE *>(MapViewOfFile(Section, FILE_MAP_WRITE, 0, 0, Total));
            if (View)
            {
                const void *Data = GlobalLock(Memory);
                memcpy(View, &AcViewServiceId, sizeof(GUID));
                memcpy(View + sizeof(GUID), &DataSize, sizeof(DWORD));
                if (Data)
                    memcpy(View + sizeof(GUID) + sizeof(DWORD), Data, DataSize);
                GlobalUnlock(Memory);
                UnmapViewOfFile(View);
                State->ViewService = Section;
                return S_OK;
            }
            Status = HRESULT_FROM_WIN32(GetLastError());
            CloseHandle(Section);
        }

        const LARGE_INTEGER Start = {};
        Stream->Seek(Start, STREAM_SEEK_SET, nullptr);
        CoReleaseMarshalData(Stream.Get());
        return Status;
    }

    /* What COM does two seconds after the last server reference went, when it was not asked to */
    DWORD
    WINAPI
    DelayedShutdown(
        _In_ LPVOID Parameter)
    {
        AppState *State = static_cast<AppState *>(Parameter);

        Sleep(2000);
        if (State->ServerReferences.load() <= 0)
            SetEvent(State->ExitEvent);
        return 0;
    }

    /* Waits for the exit event, letting COM free DLLs nobody uses meanwhile */
    void
    WaitForExit(
        _In_ AppState *State)
    {
        while (WaitForSingleObject(State->ExitEvent, 60 * 1000) == WAIT_TIMEOUT)
            CoFreeUnusedLibraries();
    }

    void
    WINAPI
    IgnoreHostResult(
        _In_opt_ PVOID Context)
    {
        UNREFERENCED_PARAMETER(Context);
    }

    /* The host activity manager ends the process on its own time, and the next launch reports Terminated */
    void
    AskHostToTerminate()
    {
        using ConnectFunction = HRESULT(WINAPI *)(void(WINAPI *)(PVOID), HANDLE *);
        using TerminateFunction = HRESULT(WINAPI *)(HANDLE, ULONG);
        using DisconnectFunction = void(WINAPI *)(HANDLE);
        HMODULE Module = LoadLibraryExW(L"rmclient.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        HANDLE Connection = nullptr;

        if (!Module)
            return;
        auto Connect = reinterpret_cast<ConnectFunction>(GetProcAddress(Module, "HamConnectForExtendedExecution"));
        auto Terminate = reinterpret_cast<TerminateFunction>(GetProcAddress(Module, "HamTerminateSelfEx"));
        auto Disconnect = reinterpret_cast<DisconnectFunction>(GetProcAddress(Module, "HamDisconnectForExtendedExecution"));
        if (Connect && Terminate && Disconnect && SUCCEEDED(Connect(IgnoreHostResult, &Connection)))
        {
            Terminate(Connection, 3);
            Disconnect(Connection);
        }
    }

    void
    TearDown(
        _In_ AppState *State)
    {
        HMODULE Module = Combase();
        auto RevokeFactories = reinterpret_cast<RevokeFactoriesFunction>(GetProcAddress(Module, "RoRevokeActivationFactories"));

        if (State->Cookie && RevokeFactories)
            RevokeFactories(State->Cookie);
        State->Cookie = nullptr;

        State->Events.Exiting.Invoke(static_cast<IInspectable *>(nullptr), static_cast<IInspectable *>(nullptr));
        State->RunState.store(2);

        /* A packaged application is ended by the host activity manager where there is one */
        if (State->Packaged)
            AskHostToTerminate();

        std::vector<std::shared_ptr<ViewHost>> Views;
        {
            std::scoped_lock Lock(State->Lock);
            Views = State->Views;
        }
        for (const auto &Host : Views)
            AcCloseView(Host);

        if (State->ViewService)
        {
            CloseHandle(State->ViewService);
            State->ViewService = nullptr;
        }
        if (ShutdownDelayFunction ShutdownDelay = FindShutdownDelay())
            ShutdownDelay(nullptr, 0);

        /* Without a host activity manager the process ends here */
        if (State->Packaged)
            TerminateProcess(GetCurrentProcess(), 1);
    }

    HRESULT
    StartApplication(
        _In_ AppState *State,
        _In_ IUnknown *Service)
    {
        HRESULT Status = RegisterApplicationServers(State);
        if (FAILED(Status))
            return Status;

        if (!State->Factories)
            AcServerAddRef();

        if (State->Source)
        {
            std::shared_ptr<ViewHost> Host;
            Status = AcCreateView(true, State->Source.Get(), nullptr, Host);
            if (SUCCEEDED(Status))
            {
                std::scoped_lock Lock(State->Lock);
                State->MainHost = Host;
            }
            SetEvent(State->MainViewEvent);
            if (FAILED(Status))
                return Status;
        }

        State->RunState.store(1);
        return RegisterViewService(State, Service);
    }

    HRESULT
    RunApplication(
        _In_ IUnknown *Service,
        _In_opt_ wac::IFrameworkViewSource *Source,
        _In_opt_ wf::IGetActivationFactory *Factories)
    {
        APTTYPE Type;
        APTTYPEQUALIFIER Qualifier;
        AppState *State = App();
        HRESULT Status;
        bool First;

        if (!State)
            return E_OUTOFMEMORY;

        Status = CoGetApartmentType(&Type, &Qualifier);
        if (FAILED(Status))
            return Status;
        if (Type != APTTYPE_MTA || Qualifier == APTTYPEQUALIFIER_IMPLICIT_MTA)
        {
            RoOriginateError(RPC_E_WRONG_THREAD, nullptr);
            return RPC_E_WRONG_THREAD;
        }

        {
            std::scoped_lock Lock(State->Lock);
            First = !State->Started;
            if (First)
            {
                if (State->RunState.load() == 1)
                    return E_ILLEGAL_STATE_CHANGE;
                State->Started = true;
                State->Source = Source;
                State->Factories = Factories;
            }
        }

        if (First)
        {
            Status = StartApplication(State, Service);
            if (FAILED(Status))
            {
                TearDown(State);
                return Status;
            }
        }

        WaitForExit(State);
        if (First)
            TearDown(State);
        return S_OK;
    }

    /* IVectorView over the views, as CoreApplication.Views hands it out */
    class ViewList final : public rt::Object<ViewList, wfc::IVectorView<wac::CoreApplicationView *>, wfc::IIterable<wac::CoreApplicationView *>>
    {
    public:
        static constexpr ULONG WeakReferenceSlot = 2;
        static const wchar_t *ClassName() { return L"Windows.Foundation.Collections.IVectorView`1<Windows.ApplicationModel.Core.CoreApplicationView>"; }

        std::vector<rt::ComPtr<wac::ICoreApplicationView>> Items;

        STDMETHODIMP
        GetAt(
            UINT32 Index,
            wac::ICoreApplicationView **Item) override
        {
            if (!Item)
                return E_POINTER;
            *Item = nullptr;
            if (Index >= Items.size())
                return E_BOUNDS;
            return Items[Index].CopyTo(Item);
        }

        STDMETHODIMP
        get_Size(
            UINT32 *Size) override
        {
            if (!Size)
                return E_POINTER;
            *Size = static_cast<UINT32>(Items.size());
            return S_OK;
        }

        STDMETHODIMP
        IndexOf(
            wac::ICoreApplicationView *Item,
            UINT32 *Index,
            boolean *Found) override
        {
            if (!Index || !Found)
                return E_POINTER;
            *Index = 0;
            *Found = FALSE;
            for (size_t Position = 0; Position < Items.size(); Position++)
            {
                if (Items[Position].Get() == Item)
                {
                    *Index = static_cast<UINT32>(Position);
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
            wac::ICoreApplicationView **Out,
            UINT32 *Actual) override
        {
            if (!Actual || (Capacity && !Out))
                return E_POINTER;
            *Actual = 0;
            if (Start > Items.size())
                return E_BOUNDS;
            for (size_t Index = Start; Index < Items.size() && *Actual < Capacity; Index++)
                Items[Index].CopyTo(&Out[(*Actual)++]);
            return S_OK;
        }

        STDMETHODIMP
        First(
            wfc::IIterator<wac::CoreApplicationView *> **Iterator) override;
    };

    class ViewIterator final : public rt::Object<ViewIterator, wfc::IIterator<wac::CoreApplicationView *>>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Foundation.Collections.IIterator`1<Windows.ApplicationModel.Core.CoreApplicationView>"; }

        explicit ViewIterator(
            ViewList *List) noexcept : m_List(List)
        {
        }

        STDMETHODIMP
        get_Current(
            wac::ICoreApplicationView **Item) override
        {
            return m_List->GetAt(m_Index, Item);
        }

        STDMETHODIMP
        get_HasCurrent(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Index < m_List->Items.size();
            return S_OK;
        }

        STDMETHODIMP
        MoveNext(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            if (m_Index < m_List->Items.size())
                m_Index++;
            *Value = m_Index < m_List->Items.size();
            return S_OK;
        }

        STDMETHODIMP
        GetMany(
            UINT32 Capacity,
            wac::ICoreApplicationView **Out,
            UINT32 *Actual) override
        {
            const HRESULT Status = m_List->GetMany(m_Index, Capacity, Out, Actual);
            if (SUCCEEDED(Status))
                m_Index += *Actual;
            return Status;
        }

    private:
        rt::ComPtr<ViewList> m_List;
        UINT32 m_Index = 0;
    };

    STDMETHODIMP
    ViewList::First(
        wfc::IIterator<wac::CoreApplicationView *> **Iterator)
    {
        return rt::MakeAs<wfc::IIterator<wac::CoreApplicationView *>>(new (std::nothrow) ViewIterator(this), Iterator);
    }

    /* Hands out the view of Host if it is in a state that may be used */
    HRESULT
    UsableView(
        _In_ const std::shared_ptr<ViewHost> &Host,
        _Outptr_ wac::ICoreApplicationView **View)
    {
        const ViewState State = AcHostState(Host);
        if (State == ViewState::Created || State == ViewState::Closed)
        {
            RoOriginateError(E_ILLEGAL_METHOD_CALL, nullptr);
            return E_ILLEGAL_METHOD_CALL;
        }
        return AcGetHostView(Host, View);
    }

    /* The view whose thread is ThreadId */
    std::shared_ptr<ViewHost>
    HostOnThread(
        _In_ DWORD ThreadId)
    {
        AppState *State = App();
        if (!State)
            return nullptr;

        std::scoped_lock Lock(State->Lock);
        for (const auto &Host : State->Views)
        {
            if (AcHostThreadId(Host) == ThreadId)
                return Host;
        }
        return nullptr;
    }

    /* An error nobody handled; it stays unhandled until a handler propagates it and returns success */
    class UnhandledError final : public rt::Object<UnhandledError, wac::IUnhandledError>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.ApplicationModel.Core.UnhandledError"; }

        explicit UnhandledError(
            _In_ IRestrictedErrorInfo *Info) noexcept : m_Info(Info)
        {
        }

        STDMETHODIMP
        get_Handled(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Handled.load() ? TRUE : FALSE;
            return S_OK;
        }

        /* Puts the error back on the thread and returns its code, for the projection to throw */
        STDMETHODIMP
        Propagate() override
        {
            BSTR Description = nullptr;
            BSTR Restricted = nullptr;
            BSTR Capability = nullptr;
            HRESULT Error = S_OK;
            HRESULT Status;

            Status = m_Info->GetErrorDetails(&Description, &Error, &Restricted, &Capability);
            if (FAILED(Status))
                return Status;
            SysFreeString(Description);
            SysFreeString(Restricted);
            SysFreeString(Capability);

            SetRestrictedErrorInfo(m_Info.Get());
            m_Handled.store(true);
            return Error;
        }

        bool Handled() const noexcept { return m_Handled.load(); }
        void MarkUnhandled() noexcept { m_Handled.store(false); }

    private:
        rt::ComPtr<IRestrictedErrorInfo> m_Info;
        std::atomic<bool> m_Handled{ false };
    };

    class UnhandledErrorDetectedEventArgs final : public rt::Object<UnhandledErrorDetectedEventArgs, wac::IUnhandledErrorDetectedEventArgs>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.ApplicationModel.Core.UnhandledErrorDetectedEventArgs"; }

        explicit UnhandledErrorDetectedEventArgs(
            _In_ UnhandledError *Error) noexcept : m_Error(Error)
        {
        }

        STDMETHODIMP
        get_UnhandledError(
            wac::IUnhandledError **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Error.Get();
            (*Value)->AddRef();
            return S_OK;
        }

    private:
        rt::ComPtr<UnhandledError> m_Error;
    };

    /**
     * @brief
     * Raises UnhandledErrorDetected, then FinalUnhandledErrorDetected. A handler that fails leaves the
     * error unhandled; an error of this process still unhandled while the application runs ends it.
     */
    HRESULT
    RaiseUnhandledError(
        _In_ AppState *State,
        _In_ IRestrictedErrorInfo *Info,
        _In_ bool Local)
    {
        rt::ComPtr<UnhandledError> Error = rt::Make<UnhandledError>(Info);
        if (!Error)
            return E_OUTOFMEMORY;
        rt::ComPtr<UnhandledErrorDetectedEventArgs> Args = rt::Make<UnhandledErrorDetectedEventArgs>(Error.Get());
        if (!Args)
            return E_OUTOFMEMORY;

        const auto Report = [&Error](HRESULT Status)
        {
            if (FAILED(Status))
                Error->MarkUnhandled();
        };
        State->Events.UnhandledErrorDetected.InvokeReporting(Report, static_cast<IInspectable *>(nullptr), Args.Get());
        State->Events.FinalUnhandledErrorDetected.InvokeReporting(Report, static_cast<IInspectable *>(nullptr), Args.Get());

        if (Local && !Error->Handled() && State->RunState.load() == 1)
            RoFailFastWithErrorContext(Error->Propagate());
        return S_OK;
    }

    /* The process that owns the shell window; remote errors are never forwarded to it */
    bool
    IsShellProcess() noexcept
    {
        HWND Shell = GetShellWindow();
        DWORD ProcessId = 0;

        if (!Shell)
            return false;
        GetWindowThreadProcessId(Shell, &ProcessId);
        return ProcessId == GetCurrentProcessId();
    }

    class CoreApplicationStatics final
        : public rt::Object<CoreApplicationStatics, IActivationFactory, wac::ICoreApplication, wac::ICoreApplication2, wac::ICoreApplication3,
                            wac::ICoreApplicationExit, wac::ICoreApplicationUnhandledError, wac::ICoreApplicationUseCount,
                            wac::ICoreImmersiveApplication, wac::ICoreImmersiveApplication2, wac::ICoreImmersiveApplication3,
                            rt::Cloaked<ICoreApplicationInternalStatics>, rt::Cloaked<ICoreApplicationWindowHost>,
                            rt::Cloaked<IAcErrorForwarder>>
    {
    public:
        static constexpr bool WeakReferences = false;
        static const wchar_t *ClassName() { return L"Windows.ApplicationModel.Core.CoreApplication"; }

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
        ActivateInstance(
            IInspectable **Instance) override
        {
            if (!Instance)
                return E_POINTER;
            *Instance = nullptr;
            return E_NOTIMPL;
        }

        /* ICoreApplication */
        STDMETHODIMP
        get_Id(
            HSTRING *Value) override
        {
            AppState *State = App();
            if (!Value)
                return E_POINTER;
            if (!State)
                return E_OUTOFMEMORY;
            return State->Id.CopyTo(Value);
        }

        STDMETHODIMP
        add_Suspending(
            wf::IEventHandler<wam::SuspendingEventArgs *> *Handler,
            EventRegistrationToken *Token) override
        {
            return App() ? App()->Events.Suspending.Add(Handler, Token) : E_OUTOFMEMORY;
        }

        STDMETHODIMP
        remove_Suspending(
            EventRegistrationToken Token) override
        {
            return App() ? App()->Events.Suspending.Remove(Token) : E_OUTOFMEMORY;
        }

        STDMETHODIMP
        add_Resuming(
            wf::IEventHandler<IInspectable *> *Handler,
            EventRegistrationToken *Token) override
        {
            return App() ? App()->Events.Resuming.Add(Handler, Token) : E_OUTOFMEMORY;
        }

        STDMETHODIMP
        remove_Resuming(
            EventRegistrationToken Token) override
        {
            return App() ? App()->Events.Resuming.Remove(Token) : E_OUTOFMEMORY;
        }

        STDMETHODIMP
        get_Properties(
            wfc::IPropertySet **Value) override
        {
            AppState *State = App();
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            if (!State)
                return E_OUTOFMEMORY;

            std::scoped_lock Lock(State->Lock);
            if (!State->Properties)
            {
                const HRESULT Status = AcCreatePropertySet(State->Properties.Put());
                if (FAILED(Status))
                    return Status;
            }
            return State->Properties.CopyTo(Value);
        }

        STDMETHODIMP
        GetCurrentView(
            wac::ICoreApplicationView **Value) override
        {
            AppState *State = App();
            std::shared_ptr<ViewHost> Found;

            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            if (!State)
                return E_OUTOFMEMORY;
            {
                std::scoped_lock Lock(State->Lock);
                for (const auto &Host : State->Views)
                {
                    if (AcHostOnCurrentThread(Host))
                        Found = Host;
                }
            }
            if (!Found)
                return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
            return UsableView(Found, Value);
        }

        /* ICoreApplicationInternalStatics; the context is the private property set under another name */
        STDMETHODIMP
        get_Context(
            wfc::IPropertySet **Value) override
        {
            return get_PrivateProperties(Value);
        }

        STDMETHODIMP
        get_PrivateProperties(
            wfc::IPropertySet **Value) override
        {
            AppState *State = App();
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            if (!State)
                return E_OUTOFMEMORY;

            std::scoped_lock Lock(State->Lock);
            if (!State->PrivateProperties)
            {
                const HRESULT Status = AcCreatePropertySet(State->PrivateProperties.Put());
                if (FAILED(Status))
                    return Status;
            }
            return State->PrivateProperties.CopyTo(Value);
        }

        STDMETHODIMP
        GetWindowFromThreadId(
            UINT32 ThreadId,
            wuc::ICoreWindow **Window) override
        {
            if (!Window)
                return E_POINTER;
            *Window = nullptr;

            std::shared_ptr<ViewHost> Found = HostOnThread(ThreadId);
            if (!Found)
                return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
            return AcGetHostWindow(Found, Window);
        }

        /* Views have no internal interface here for other components to drive */
        STDMETHODIMP
        GetViewFromThreadId(
            UINT32 ThreadId,
            IInspectable **View) override
        {
            if (!View)
                return E_POINTER;
            *View = nullptr;
            return HostOnThread(ThreadId) ? E_NOINTERFACE : HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        }

        STDMETHODIMP
        GetAppDisplayName(
            HSTRING *Name) override
        {
            if (!Name)
                return E_POINTER;
            *Name = nullptr;

            HSTRING Display = AcDisplayName();
            if (WindowsIsStringEmpty(Display))
                return E_ILLEGAL_METHOD_CALL;
            return WindowsDuplicateString(Display, Name);
        }

        STDMETHODIMP
        add_FinalUnhandledErrorDetected(
            wf::IEventHandler<wac::UnhandledErrorDetectedEventArgs *> *Handler,
            EventRegistrationToken *Token) override
        {
            return App() ? App()->Events.FinalUnhandledErrorDetected.Add(Handler, Token) : E_OUTOFMEMORY;
        }

        STDMETHODIMP
        remove_FinalUnhandledErrorDetected(
            EventRegistrationToken Token) override
        {
            return App() ? App()->Events.FinalUnhandledErrorDetected.Remove(Token) : E_OUTOFMEMORY;
        }

        STDMETHODIMP
        GetDispatcherFromHwnd(
            UINT32 Window,
            wuc::ICoreDispatcher **Dispatcher) override
        {
            AppState *State = App();
            std::shared_ptr<ViewHost> Found;

            if (!Dispatcher)
                return E_POINTER;
            *Dispatcher = nullptr;
            if (!State)
                return E_OUTOFMEMORY;
            {
                std::scoped_lock Lock(State->Lock);
                for (const auto &Host : State->Views)
                {
                    if (HandleToUlong(AcHostWindowHandle(Host)) == Window)
                        Found = Host;
                }
            }
            if (!Found)
                return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
            return AcGetHostDispatcher(Found, Dispatcher);
        }

        STDMETHODIMP
        IsMainWindowCreated(
            boolean *Created) override
        {
            if (!Created)
                return E_POINTER;
            *Created = FALSE;

            std::shared_ptr<ViewHost> Main = AcMainHost();
            if (!Main)
                return E_ILLEGAL_METHOD_CALL;
            *Created = AcHostState(Main) >= ViewState::WindowSet;
            return S_OK;
        }

        /* Component hosting is not supported, so no site is ever registered */
        STDMETHODIMP
        GetComponentSiteFromSiteId(
            GUID SiteId,
            IInspectable **Site) override
        {
            if (!Site)
                return E_POINTER;
            *Site = nullptr;
            return E_BOUNDS;
        }

        STDMETHODIMP
        GetCurrentView(
            UINT32 Options,
            wac::ICoreApplicationView **View) override
        {
            if (!View)
                return E_POINTER;
            *View = nullptr;

            std::shared_ptr<ViewHost> Found = HostOnThread(GetCurrentThreadId());
            if (!Found)
                return E_BOUNDS;

            /* A closed view still answers its own thread when the caller asks for that */
            const ViewState State = AcHostState(Found);
            const bool ClosedOk = (Options & 2) && State == ViewState::Closed;
            if (!ClosedOk && (State == ViewState::Created || State == ViewState::Closed))
            {
                RoOriginateError(E_ILLEGAL_METHOD_CALL, nullptr);
                return E_ILLEGAL_METHOD_CALL;
            }
            return AcGetHostView(Found, View);
        }

        STDMETHODIMP
        GetHwndFromViewOnASTA(
            wac::ICoreApplicationView *View,
            UINT32 *Window) override
        {
            AppState *State = App();
            std::shared_ptr<ViewHost> Found;

            if (!View || !Window)
                return E_POINTER;
            *Window = 0;
            if (!State)
                return E_OUTOFMEMORY;
            {
                std::scoped_lock Lock(State->Lock);
                for (const auto &Host : State->Views)
                {
                    rt::ComPtr<wac::ICoreApplicationView> Each;
                    if (SUCCEEDED(AcGetHostView(Host, Each.Put())) && Each.Get() == View)
                        Found = Host;
                }
            }
            if (!Found)
                return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
            *Window = HandleToUlong(AcHostWindowHandle(Found));
            return S_OK;
        }

        STDMETHODIMP
        GetComponentSiteByViewInstanceId(
            UINT32 InstanceId,
            IInspectable **Site) override
        {
            if (!Site)
                return E_POINTER;
            *Site = nullptr;
            return S_OK;
        }

        /* ICoreApplicationWindowHost; attaching to an activation server without Run is not supported */
        STDMETHODIMP
        InitializeForAttach() override
        {
            APTTYPE Type;
            APTTYPEQUALIFIER Qualifier;

            if (FAILED(CoGetApartmentType(&Type, &Qualifier)) || (Type != APTTYPE_STA && Type != APTTYPE_MAINSTA))
                return E_ILLEGAL_METHOD_CALL;
            return E_NOTIMPL;
        }

        /* Only valid after an attach, which never succeeds here */
        STDMETHODIMP
        WaitForActivate(
            wuc::ICoreWindow **Window) override
        {
            if (!Window)
                return E_POINTER;
            *Window = nullptr;
            return E_ILLEGAL_METHOD_CALL;
        }

        STDMETHODIMP
        CreateNonImmersiveView(
            wac::ICoreApplicationView **View) override
        {
            if (!View)
                return E_POINTER;
            *View = nullptr;
            if (!App())
                return E_OUTOFMEMORY;
            return AcCreateNonImmersiveView(View);
        }

        STDMETHODIMP
        Run(
            wac::IFrameworkViewSource *Source) override
        {
            return RunApplication(static_cast<wac::ICoreApplication *>(this), Source, nullptr);
        }

        STDMETHODIMP
        RunWithActivationFactories(
            wf::IGetActivationFactory *Factories) override
        {
            rt::ComPtr<IAgileObject> Agile;

            /* The callback runs on COM threads, so it has to be agile */
            if (Factories && FAILED(Factories->QueryInterface(IID_IAgileObject, Agile.PutVoid())))
            {
                RoOriginateError(E_INVALIDARG, nullptr);
                return E_INVALIDARG;
            }
            return RunApplication(static_cast<wac::ICoreApplication *>(this), nullptr, Factories);
        }

        /* ICoreApplication2 */
        STDMETHODIMP
        add_BackgroundActivated(
            wf::IEventHandler<waa::BackgroundActivatedEventArgs *> *Handler,
            EventRegistrationToken *Token) override
        {
            return App() ? App()->Events.BackgroundActivated.Add(Handler, Token) : E_OUTOFMEMORY;
        }

        STDMETHODIMP
        remove_BackgroundActivated(
            EventRegistrationToken Token) override
        {
            return App() ? App()->Events.BackgroundActivated.Remove(Token) : E_OUTOFMEMORY;
        }

        STDMETHODIMP
        add_LeavingBackground(
            wf::IEventHandler<wam::LeavingBackgroundEventArgs *> *Handler,
            EventRegistrationToken *Token) override
        {
            return App() ? App()->Events.LeavingBackground.Add(Handler, Token) : E_OUTOFMEMORY;
        }

        STDMETHODIMP
        remove_LeavingBackground(
            EventRegistrationToken Token) override
        {
            return App() ? App()->Events.LeavingBackground.Remove(Token) : E_OUTOFMEMORY;
        }

        STDMETHODIMP
        add_EnteredBackground(
            wf::IEventHandler<wam::EnteredBackgroundEventArgs *> *Handler,
            EventRegistrationToken *Token) override
        {
            return App() ? App()->Events.EnteredBackground.Add(Handler, Token) : E_OUTOFMEMORY;
        }

        STDMETHODIMP
        remove_EnteredBackground(
            EventRegistrationToken Token) override
        {
            return App() ? App()->Events.EnteredBackground.Remove(Token) : E_OUTOFMEMORY;
        }

        /* Prelaunch is a per application setting kept by the prelaunch configuration class */
        STDMETHODIMP
        EnablePrelaunch(
            boolean Value) override
        {
            AppState *State = App();
            rt::ComPtr<IInspectable> Instance;
            rt::ComPtr<IPrelaunchSettings> Settings;
            const rt::StringReference Name(L"Windows.ApplicationModel.Core.Internal.PrelaunchConfig");

            if (!State)
                return E_OUTOFMEMORY;
            HRESULT Status = RoActivateInstance(Name.Get(), Instance.Put());
            if (SUCCEEDED(Status))
                Status = Instance.As(Settings);
            if (SUCCEEDED(Status))
                Status = Settings->SetPrelaunchEnabled(Value, State->Aumid.Get());
            return Status;
        }

        /* ICoreApplication3: restarting needs the activation manager, so the request always reports Other */
        STDMETHODIMP
        RequestRestartAsync(
            HSTRING Arguments,
            wf::IAsyncOperation<wac::AppRestartFailureReason> **Operation) override
        {
            UNREFERENCED_PARAMETER(Arguments);
            return RestartOperation(Operation);
        }

        STDMETHODIMP
        RequestRestartForUserAsync(
            ws::IUser *User,
            HSTRING Arguments,
            wf::IAsyncOperation<wac::AppRestartFailureReason> **Operation) override
        {
            UNREFERENCED_PARAMETER(User);
            UNREFERENCED_PARAMETER(Arguments);
            return RestartOperation(Operation);
        }

        /* ICoreApplicationExit */
        STDMETHODIMP
        Exit() override
        {
            AppState *State = App();
            if (!State)
                return E_OUTOFMEMORY;
            SetEvent(State->ExitEvent);
            return S_OK;
        }

        STDMETHODIMP
        add_Exiting(
            wf::IEventHandler<IInspectable *> *Handler,
            EventRegistrationToken *Token) override
        {
            return App() ? App()->Events.Exiting.Add(Handler, Token) : E_OUTOFMEMORY;
        }

        STDMETHODIMP
        remove_Exiting(
            EventRegistrationToken Token) override
        {
            return App() ? App()->Events.Exiting.Remove(Token) : E_OUTOFMEMORY;
        }

        /* ICoreApplicationUnhandledError */
        STDMETHODIMP
        add_UnhandledErrorDetected(
            wf::IEventHandler<wac::UnhandledErrorDetectedEventArgs *> *Handler,
            EventRegistrationToken *Token) override
        {
            return App() ? App()->Events.UnhandledErrorDetected.Add(Handler, Token) : E_OUTOFMEMORY;
        }

        STDMETHODIMP
        remove_UnhandledErrorDetected(
            EventRegistrationToken Token) override
        {
            return App() ? App()->Events.UnhandledErrorDetected.Remove(Token) : E_OUTOFMEMORY;
        }

        /* ICoreApplicationUseCount */
        STDMETHODIMP
        IncrementApplicationUseCount() override
        {
            if (!App())
                return E_OUTOFMEMORY;
            AcServerAddRef();
            return S_OK;
        }

        STDMETHODIMP
        DecrementApplicationUseCount() override
        {
            if (!App())
                return E_OUTOFMEMORY;
            AcServerRelease();
            return S_OK;
        }

        /* ICoreImmersiveApplication */
        STDMETHODIMP
        get_Views(
            wfc::IVectorView<wac::CoreApplicationView *> **Value) override
        {
            AppState *State = App();
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            if (!State)
                return E_OUTOFMEMORY;

            rt::ComPtr<ViewList> List = rt::Make<ViewList>();
            if (!List)
                return E_OUTOFMEMORY;
            std::vector<std::shared_ptr<ViewHost>> Views;
            {
                std::scoped_lock Lock(State->Lock);
                Views = State->Views;
            }
            for (const auto &Host : Views)
            {
                rt::ComPtr<wac::ICoreApplicationView> View;
                if (SUCCEEDED(AcGetHostView(Host, View.Put())))
                    List->Items.push_back(View);
            }
            *Value = List.Detach();
            return S_OK;
        }

        STDMETHODIMP
        CreateNewView(
            HSTRING RuntimeType,
            HSTRING EntryPoint,
            wac::ICoreApplicationView **View) override
        {
            UNREFERENCED_PARAMETER(EntryPoint);
            return NewView(nullptr, RuntimeType, View);
        }

        STDMETHODIMP
        get_MainView(
            wac::ICoreApplicationView **Value) override
        {
            AppState *State = App();
            std::shared_ptr<ViewHost> Main;

            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            if (!State)
                return E_OUTOFMEMORY;
            {
                std::scoped_lock Lock(State->Lock);
                if (State->MainActivated)
                    Main = State->MainHost;
            }
            if (!Main)
            {
                RoOriginateError(E_ILLEGAL_METHOD_CALL, nullptr);
                return E_ILLEGAL_METHOD_CALL;
            }
            return UsableView(Main, Value);
        }

        /* ICoreImmersiveApplication2 */
        STDMETHODIMP
        CreateNewViewFromMainView(
            wac::ICoreApplicationView **View) override
        {
            return NewView(nullptr, nullptr, View);
        }

        /* ICoreImmersiveApplication3 */
        STDMETHODIMP
        CreateNewViewWithViewSource(
            wac::IFrameworkViewSource *Source,
            wac::ICoreApplicationView **View) override
        {
            return NewView(Source, nullptr, View);
        }

        /* IAcErrorForwarder; nobody can listen before the application object exists */
        STDMETHODIMP
        ForwardLocalError(
            IRestrictedErrorInfo *Info) override
        {
            AppState *State;

            if (!Application)
                return S_OK;
            State = App();
            if (!State)
                return E_OUTOFMEMORY;
            if (!Info)
                return E_INVALIDARG;
            return RaiseUnhandledError(State, Info, true);
        }

        STDMETHODIMP
        ForwardRemoteError(
            DWORD ProcessId,
            IRestrictedErrorInfo *Info) override
        {
            AppState *State;

            UNREFERENCED_PARAMETER(ProcessId);

            if (IsShellProcess())
                return AcErrorFromShellProcess;
            if (!Application)
                return S_OK;
            State = App();
            if (!State)
                return E_OUTOFMEMORY;
            if (!Info)
                return E_INVALIDARG;
            return RaiseUnhandledError(State, Info, false);
        }

    private:
        static HRESULT
        RestartOperation(
            wf::IAsyncOperation<wac::AppRestartFailureReason> **Operation)
        {
            using Restart = rt::AsyncOperation<wf::IAsyncOperation<wac::AppRestartFailureReason>>;

            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;
            rt::ComPtr<Restart> Created = rt::Make<Restart>();
            if (!Created)
                return E_OUTOFMEMORY;
            Created->Complete(wac::AppRestartFailureReason_Other);
            *Operation = Created.Detach();
            return S_OK;
        }

        /* Secondary views need a main view that already has its window */
        static HRESULT
        NewView(
            _In_opt_ wac::IFrameworkViewSource *Source,
            _In_opt_ HSTRING RuntimeType,
            _Outptr_ wac::ICoreApplicationView **View)
        {
            AppState *State = App();
            std::shared_ptr<ViewHost> Main;
            rt::ComPtr<wac::IFrameworkViewSource> UseSource(Source);

            if (!View)
                return E_POINTER;
            *View = nullptr;
            if (!State)
                return E_OUTOFMEMORY;
            {
                std::scoped_lock Lock(State->Lock);
                Main = State->MainHost;
                if (!UseSource)
                    UseSource = State->Source;
            }
            const ViewState MainState = Main ? AcHostState(Main) : ViewState::Created;
            if (MainState < ViewState::WindowSet || MainState == ViewState::Closed)
            {
                RoOriginateError(E_ILLEGAL_METHOD_CALL, nullptr);
                return E_ILLEGAL_METHOD_CALL;
            }

            std::shared_ptr<ViewHost> Host;
            HRESULT Status = AcCreateView(false, WindowsIsStringEmpty(RuntimeType) ? UseSource.Get() : nullptr, RuntimeType, Host);
            if (SUCCEEDED(Status))
                Status = AcStartNewView(Host);
            if (FAILED(Status))
                return Status;
            return AcGetHostView(Host, View);
        }
    };
}

AcEvents &
AcAppEvents() noexcept
{
    return App()->Events;
}

HSTRING
AcDisplayName() noexcept
{
    AppState *State = App();

    if (!State)
        return nullptr;
    std::scoped_lock Lock(State->Lock);
    if (State->DisplayName.Empty())
        State->DisplayName.Set(ResolveManifestString(ManifestVisualElement(State->Id.View(), L"DisplayName")));
    return State->DisplayName.Get();
}

namespace
{

/* Windows.UI.ViewManagement.IUISettings3, for the accent color */
struct UiColor
{
    BYTE A, R, G, B;
};

MIDL_INTERFACE("03021BE4-5254-4781-8194-5168F7D06D7B")
IUISettings3 : public IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE GetColorValue(INT32 Type, UiColor *Value) = 0;
};

const INT32 UiColorTypeAccent = 5;

COLORREF
AccentColor() noexcept
{
    rt::ComPtr<IInspectable> Settings;
    rt::ComPtr<IUISettings3> Colors;
    UiColor Color;

    if (SUCCEEDED(RoActivateInstance(rt::StringReference(L"Windows.UI.ViewManagement.UISettings").Get(), Settings.Put())) &&
        SUCCEEDED(Settings->QueryInterface(__uuidof(IUISettings3), reinterpret_cast<void **>(Colors.Put()))) &&
        SUCCEEDED(Colors->GetColorValue(UiColorTypeAccent, &Color)))
    {
        return RGB(Color.R, Color.G, Color.B);
    }
    return GetSysColor(COLOR_HIGHLIGHT);
}

}

COLORREF
AcBackgroundColor() noexcept
{
    AppState *State = App();
    std::wstring Value;

    if (State)
    {
        std::scoped_lock Lock(State->Lock);
        Value = ManifestVisualElement(State->Id.View(), L"BackgroundColor");
    }

    /* "#RRGGBB" names the color; "transparent" stands for the user's accent color */
    if (Value.size() == 7 && Value[0] == L'#')
    {
        WCHAR *End;
        const ULONG Rgb = wcstoul(Value.c_str() + 1, &End, 16);
        if (*End == UNICODE_NULL)
            return RGB((Rgb >> 16) & 0xFF, (Rgb >> 8) & 0xFF, Rgb & 0xFF);
    }
    return AccentColor();
}

bool
AcIsPackaged() noexcept
{
    AppState *State = App();
    return State && State->Packaged;
}

HRESULT
AcWaitForMainView() noexcept
{
    AppState *State = App();

    if (!State)
        return E_OUTOFMEMORY;
    {
        std::scoped_lock Lock(State->Lock);
        if (!State->Source)
            return S_OK;
    }
    WaitForSingleObject(State->MainViewEvent, INFINITE);
    return S_OK;
}

std::shared_ptr<ViewHost>
AcMainHost() noexcept
{
    AppState *State = App();

    if (!State)
        return nullptr;
    std::scoped_lock Lock(State->Lock);
    return State->MainHost;
}

HRESULT
AcCustomFactory(
    _In_ HSTRING ClassId,
    _Outptr_ IActivationFactory **Factory) noexcept
{
    AppState *State = App();
    rt::ComPtr<wf::IGetActivationFactory> Factories;
    rt::ComPtr<IInspectable> Found;

    *Factory = nullptr;
    if (!State)
        return E_OUTOFMEMORY;
    {
        std::scoped_lock Lock(State->Lock);
        Factories = State->Factories;
    }
    if (!Factories)
        return CLASS_E_CLASSNOTAVAILABLE;
    const HRESULT Status = Factories->GetActivationFactory(ClassId, Found.Put());
    if (FAILED(Status))
        return Status;
    return Found->QueryInterface(__uuidof(IActivationFactory), reinterpret_cast<void **>(Factory));
}

HRESULT
AcSetSite(
    _In_opt_ IUnknown *Site) noexcept
{
    AppState *State = App();
    rt::ComPtr<IAgileObject> Agile;

    if (!State)
        return E_OUTOFMEMORY;
    if (!Site)
    {
        std::scoped_lock Lock(State->Lock);
        State->Site.Reset();
        State->SiteGlobal.Reset();
        return S_OK;
    }

    /* A site bound to an apartment is kept in the global interface table */
    if (SUCCEEDED(Site->QueryInterface(IID_IAgileObject, Agile.PutVoid())))
    {
        std::scoped_lock Lock(State->Lock);
        State->Site = Site;
        State->SiteGlobal.Reset();
        return S_OK;
    }
    rt::GlobalPtr<IUnknown> Global;
    const HRESULT Status = Global.Register(Site);
    if (FAILED(Status))
        return Status;
    std::scoped_lock Lock(State->Lock);
    State->Site.Reset();
    State->SiteGlobal = Global;
    return S_OK;
}

HRESULT
AcGetSite(
    _In_ REFIID Iid,
    _Outptr_ void **Site) noexcept
{
    AppState *State = App();
    rt::ComPtr<IUnknown> Found;

    *Site = nullptr;
    if (!State)
        return E_OUTOFMEMORY;
    {
        std::scoped_lock Lock(State->Lock);
        Found = State->Site;
        if (!Found && State->SiteGlobal)
            Found = State->SiteGlobal.Get();
    }
    if (!Found)
        return E_FAIL;
    return Found->QueryInterface(Iid, Site);
}

void
AcAddView(
    _In_ const std::shared_ptr<ViewHost> &Host) noexcept
{
    AppState *State = App();

    if (!State)
        return;
    std::scoped_lock Lock(State->Lock);
    try
    {
        State->Views.push_back(Host);
    }
    catch (...)
    {
    }
}

void
AcRemoveView(
    _In_ const ViewHost *Host) noexcept
{
    AppState *State = App();

    if (!State)
        return;
    std::scoped_lock Lock(State->Lock);
    for (auto Where = State->Views.begin(); Where != State->Views.end(); ++Where)
    {
        if (Where->get() == Host)
        {
            State->Views.erase(Where);
            break;
        }
    }
}

void
AcMarkMainViewActivated(
    _In_ const std::shared_ptr<ViewHost> &Host) noexcept
{
    AppState *State = App();

    if (!State)
        return;
    std::scoped_lock Lock(State->Lock);
    if (State->MainHost == Host)
        State->MainActivated = true;
}

void
AcRequestExit() noexcept
{
    AppState *State = App();

    if (State)
        SetEvent(State->ExitEvent);
}

void
AcServerAddRef() noexcept
{
    AppState *State = App();

    if (State)
        State->ServerReferences.fetch_add(1);
    CoAddRefServerProcess();
}

/* Without a shutdown delay registration nothing would signal the exit event, so do what COM would */
void
AcServerRelease() noexcept
{
    AppState *State = App();
    const ULONG Remaining = CoReleaseServerProcess();

    if (!State)
        return;
    State->ServerReferences.fetch_sub(1);
    if (Remaining != 0 || State->ShutdownDelayed || !State->Started)
        return;

    HANDLE Thread = CreateThread(nullptr, 0, DelayedShutdown, State, 0, nullptr);
    if (Thread)
        CloseHandle(Thread);
}

HRESULT
AcCreateCoreApplicationFactory(
    IActivationFactory **Factory) noexcept
{
    if (!App())
        return E_OUTOFMEMORY;
    return rt::CreateFactory<CoreApplicationStatics>(Factory);
}
