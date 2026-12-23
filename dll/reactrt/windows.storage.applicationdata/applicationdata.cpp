/*
 * PROJECT:     ReactOS Windows Storage Application Data
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.Storage.ApplicationData and its activation entry points
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "applicationdata.hpp"

namespace
{
    using DataChangedHandler = wf::ITypedEventHandler<ws::ApplicationData *, IInspectable *>;

    /* State functions take the package state from the caller's token, so one state serves the process */
    HRESULT
    OpenProcessState(
        _Out_ AD_STATE *State) noexcept
    {
        *State = OpenState();
        if (*State)
            return S_OK;
        const DWORD Error = GetLastError();
        return Error ? HRESULT_FROM_WIN32(Error) : AdNoPackage;
    }

    HRESULT
    StateFolderPath(
        _In_ AD_STATE State,
        _In_ DWORD Bucket,
        _Out_ std::wstring *Path) noexcept
    {
        UINT32 Length = 0;

        if (GetStateFolder(State, Bucket, nullptr, &Length) || GetLastError() != ERROR_INSUFFICIENT_BUFFER)
            return AdLastError();
        try
        {
            std::wstring Buffer(Length, L'\0');
            if (!GetStateFolder(State, Bucket, Buffer.data(), &Length))
                return AdLastError();
            Buffer.resize(wcsnlen(Buffer.c_str(), Buffer.size()));
            *Path = std::move(Buffer);
            return S_OK;
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
    }

    HRESULT
    FolderAt(
        _In_ const std::wstring &Path,
        _Outptr_ ws::IStorageFolder **Folder) noexcept
    {
        static AD_CREATE_ITEM CreateItem;

        const DWORD Attributes = GetFileAttributesW(Path.c_str());
        if (Attributes == INVALID_FILE_ATTRIBUTES || !(Attributes & FILE_ATTRIBUTE_DIRECTORY))
            return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
        if (!CreateItem)
        {
            HMODULE Storage = LoadLibraryW(L"windows.storage.dll");
            if (!Storage)
                return AdLastError();
            CreateItem = reinterpret_cast<AD_CREATE_ITEM>(GetProcAddress(Storage, "STORAGE_CreateStorageItemFromShellItem_FullTrustCaller_ForPackage"));
            if (!CreateItem)
                return AdLastError();
        }

        IShellItem *ShellItem = nullptr;
        HRESULT Status = SHCreateItemFromParsingName(Path.c_str(), nullptr, IID_PPV_ARGS(&ShellItem));
        if (FAILED(Status))
            return Status;
        Status = CreateItem(ShellItem, AdFolderItemFlags, nullptr, __uuidof(ws::IStorageFolder), reinterpret_cast<void **>(Folder));
        ShellItem->Release();
        return Status;
    }

    /* Deletes everything inside Path, but not Path itself */
    HRESULT
    EmptyFolder(
        _In_ const std::wstring &Path)
    {
        WIN32_FIND_DATAW Found;
        HRESULT First = S_OK;

        HANDLE Search = FindFirstFileExW((Path + L"\\*").c_str(), FindExInfoBasic, &Found, FindExSearchNameMatch, nullptr, 0);
        if (Search == INVALID_HANDLE_VALUE)
        {
            const DWORD Error = GetLastError();
            return (Error == ERROR_FILE_NOT_FOUND || Error == ERROR_PATH_NOT_FOUND) ? S_OK : HRESULT_FROM_WIN32(Error);
        }

        do
        {
            if (!wcscmp(Found.cFileName, L".") || !wcscmp(Found.cFileName, L".."))
                continue;
            const std::wstring Child = Path + L"\\" + Found.cFileName;
            HRESULT Status = S_OK;
            if (Found.dwFileAttributes & FILE_ATTRIBUTE_READONLY)
                SetFileAttributesW(Child.c_str(), Found.dwFileAttributes & ~FILE_ATTRIBUTE_READONLY);
            if ((Found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && !(Found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
            {
                Status = EmptyFolder(Child);
                if (SUCCEEDED(Status) && !RemoveDirectoryW(Child.c_str()))
                    Status = HRESULT_FROM_WIN32(GetLastError());
            }
            else if (Found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            {
                if (!RemoveDirectoryW(Child.c_str()))
                    Status = HRESULT_FROM_WIN32(GetLastError());
            }
            else if (!DeleteFileW(Child.c_str()))
            {
                Status = HRESULT_FROM_WIN32(GetLastError());
            }
            if (FAILED(Status) && SUCCEEDED(First))
                First = Status;
        } while (FindNextFileW(Search, &Found));

        FindClose(Search);
        return First;
    }

    /* Removes every setting and child container of a locality's root container */
    HRESULT
    EmptySettings(
        _In_ AD_STATE State,
        _In_ DWORD Bucket) noexcept
    {
        std::vector<std::wstring> Names;

        AD_CONTAINER Root = CreateStateContainer(State, Bucket, nullptr, AdDispositionCreate);
        if (!Root)
            return AdLastError();

        HRESULT Status = AdListItems(Root, nullptr, AdItemSetting, &Names);
        for (size_t Index = 0; SUCCEEDED(Status) && Index < Names.size(); Index++)
        {
            if (!DeleteStateContainerValue(Root, Names[Index].c_str()))
                Status = AdLastError();
        }
        if (SUCCEEDED(Status))
            Status = AdListItems(Root, nullptr, AdItemContainer, &Names);
        for (size_t Index = 0; SUCCEEDED(Status) && Index < Names.size(); Index++)
        {
            if (!DeleteStateContainer(Root, Names[Index].c_str()))
                Status = AdLastError();
        }
        CloseStateContainer(Root);
        return Status;
    }

    HRESULT
    ClearLocality(
        _In_ AD_STATE State,
        _In_ ws::ApplicationDataLocality Locality) noexcept
    {
        std::wstring Path;

        const DWORD Bucket = static_cast<DWORD>(Locality) + 1;
        HRESULT Status = StateFolderPath(State, Bucket, &Path);
        try
        {
            if (SUCCEEDED(Status))
                Status = EmptyFolder(Path);
        }
        catch (...)
        {
            Status = E_OUTOFMEMORY;
        }
        if (SUCCEEDED(Status) && (Bucket == AdBucketLocal || Bucket == AdBucketRoaming))
            Status = EmptySettings(State, Bucket);
        return Status;
    }

    class VersionDeferral final : public rt::Object<VersionDeferral, ws::ISetVersionDeferral>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Storage.SetVersionDeferral"; }

        explicit VersionDeferral(
            _In_ std::shared_ptr<std::atomic<LONG>> Pending,
            _In_ HANDLE Done) : m_Pending(std::move(Pending)), m_Done(Done)
        {
        }

        STDMETHODIMP
        Complete() override
        {
            if (m_Completed.exchange(true))
                return S_OK;
            if (m_Pending->fetch_sub(1) == 1)
                SetEvent(m_Done);
            return S_OK;
        }

    private:
        std::shared_ptr<std::atomic<LONG>> m_Pending;
        HANDLE m_Done;
        std::atomic<bool> m_Completed{ false };
    };

    /* The handler holds one count itself until it returns, each deferral holds another */
    class VersionRequest final : public rt::Object<VersionRequest, ws::ISetVersionRequest>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Storage.SetVersionRequest"; }

        VersionRequest(
            _In_ UINT32 Current,
            _In_ UINT32 Desired,
            _In_ std::shared_ptr<std::atomic<LONG>> Pending,
            _In_ HANDLE Done) : m_Current(Current), m_Desired(Desired), m_Pending(std::move(Pending)), m_Done(Done)
        {
        }

        STDMETHODIMP
        get_CurrentVersion(
            UINT32 *Value) override
        {
            if (!Value)
                return E_INVALIDARG;
            *Value = m_Current;
            return S_OK;
        }

        STDMETHODIMP
        get_DesiredVersion(
            UINT32 *Value) override
        {
            if (!Value)
                return E_INVALIDARG;
            *Value = m_Desired;
            return S_OK;
        }

        STDMETHODIMP
        GetDeferral(
            ws::ISetVersionDeferral **Deferral) override
        {
            if (!Deferral)
                return E_INVALIDARG;
            *Deferral = nullptr;
            m_Pending->fetch_add(1);
            try
            {
                const HRESULT Status = rt::MakeAs<ws::ISetVersionDeferral>(new (std::nothrow) VersionDeferral(m_Pending, m_Done), Deferral);
                if (FAILED(Status) && m_Pending->fetch_sub(1) == 1)
                    SetEvent(m_Done);
                return Status;
            }
            catch (...)
            {
                if (m_Pending->fetch_sub(1) == 1)
                    SetEvent(m_Done);
                return E_OUTOFMEMORY;
            }
        }

    private:
        UINT32 m_Current;
        UINT32 m_Desired;
        std::shared_ptr<std::atomic<LONG>> m_Pending;
        HANDLE m_Done;
    };

    class ApplicationData final : public rt::Object<ApplicationData, ws::IApplicationData, ws::IApplicationData2, ws::IApplicationData3>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Storage.ApplicationData"; }

        explicit ApplicationData(
            _In_ AD_STATE State) noexcept : m_State(State), m_Changed(rt::EventWrap::GlobalTable)
        {
        }

        ~ApplicationData()
        {
            CloseState(m_State);
        }

        STDMETHODIMP
        get_Version(
            UINT32 *Value) override
        {
            DWORD Version = 0;

            if (!Value)
                return E_INVALIDARG;
            *Value = 0;
            if (!GetStateVersion(m_State, &Version, nullptr))
                return AdLastError();
            *Value = Version;
            return S_OK;
        }

        STDMETHODIMP
        SetVersionAsync(
            UINT32 Desired,
            ws::IApplicationDataSetVersionHandler *Handler,
            wf::IAsyncAction **Operation) override
        {
            if (!Operation)
                return E_INVALIDARG;
            *Operation = nullptr;
            rt::ComPtr<ApplicationData> Self(this);
            rt::ComPtr<ws::IApplicationDataSetVersionHandler> Callback(Handler);
            return AdRunAction([Self, Callback, Desired]() -> HRESULT {
                return Self->RunSetVersion(Desired, Callback.Get());
            }, Operation);
        }

        STDMETHODIMP
        ClearAllAsync(
            wf::IAsyncAction **Operation) override
        {
            if (!Operation)
                return E_INVALIDARG;
            *Operation = nullptr;
            rt::ComPtr<ApplicationData> Self(this);
            return AdRunAction([Self]() -> HRESULT {
                HRESULT First = S_OK;
                for (int Locality = ws::ApplicationDataLocality_Local; Locality <= ws::ApplicationDataLocality_LocalCache; Locality++)
                {
                    const HRESULT Status = ClearLocality(Self->m_State, static_cast<ws::ApplicationDataLocality>(Locality));
                    if (FAILED(Status) && SUCCEEDED(First))
                        First = Status;
                }
                return First;
            }, Operation);
        }

        STDMETHODIMP
        ClearAsync(
            ws::ApplicationDataLocality Locality,
            wf::IAsyncAction **Operation) override
        {
            if (!Operation)
                return E_INVALIDARG;
            *Operation = nullptr;
            if (static_cast<UINT32>(Locality) > ws::ApplicationDataLocality_SharedLocal)
            {
                RoOriginateErrorW(E_INVALIDARG, 0, L"locality");
                return E_INVALIDARG;
            }
            /* There is no shared local folder to clear */
            if (Locality == ws::ApplicationDataLocality_SharedLocal)
                return AdRunAction([]() -> HRESULT { return S_OK; }, Operation);
            rt::ComPtr<ApplicationData> Self(this);
            return AdRunAction([Self, Locality]() -> HRESULT {
                return ClearLocality(Self->m_State, Locality);
            }, Operation);
        }

        STDMETHODIMP
        get_LocalSettings(
            ws::IApplicationDataContainer **Value) override
        {
            return Settings(AdBucketLocal, ws::ApplicationDataLocality_Local, &m_LocalSettings, Value);
        }

        STDMETHODIMP
        get_RoamingSettings(
            ws::IApplicationDataContainer **Value) override
        {
            return Settings(AdBucketRoaming, ws::ApplicationDataLocality_Roaming, &m_RoamingSettings, Value);
        }

        STDMETHODIMP
        get_LocalFolder(
            ws::IStorageFolder **Value) override
        {
            return Folder(AdBucketLocal, Value);
        }

        STDMETHODIMP
        get_RoamingFolder(
            ws::IStorageFolder **Value) override
        {
            return Folder(AdBucketRoaming, Value);
        }

        STDMETHODIMP
        get_TemporaryFolder(
            ws::IStorageFolder **Value) override
        {
            return Folder(AdBucketTemporary, Value);
        }

        STDMETHODIMP
        add_DataChanged(
            DataChangedHandler *Handler,
            EventRegistrationToken *Token) override
        {
            return m_Changed.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_DataChanged(
            EventRegistrationToken Token) override
        {
            return m_Changed.Remove(Token);
        }

        /* Handlers run on the thread pool, not on the caller's thread */
        STDMETHODIMP
        SignalDataChanged() override
        {
            rt::ComPtr<wf::IAsyncAction> Action;
            rt::ComPtr<ApplicationData> Self(this);
            return AdRunAction([Self]() -> HRESULT {
                Self->m_Changed.Invoke(static_cast<ws::IApplicationData *>(Self.Get()), static_cast<IInspectable *>(nullptr));
                return S_OK;
            }, Action.Put());
        }

        /* Roaming data is not synchronized, so there is no quota */
        STDMETHODIMP
        get_RoamingStorageQuota(
            UINT64 *Value) override
        {
            if (!Value)
                return E_INVALIDARG;
            *Value = 0;
            return S_OK;
        }

        STDMETHODIMP
        get_LocalCacheFolder(
            ws::IStorageFolder **Value) override
        {
            return Folder(AdBucketCache, Value);
        }

        STDMETHODIMP
        GetPublisherCacheFolder(
            HSTRING FolderName,
            ws::IStorageFolder **Value) override
        {
            std::wstring Path;

            if (!Value)
                return E_INVALIDARG;
            *Value = nullptr;
            const HRESULT Status = PublisherCachePath(FolderName, &Path);
            return FAILED(Status) ? Status : FolderAt(Path, Value);
        }

        STDMETHODIMP
        ClearPublisherCacheFolderAsync(
            HSTRING FolderName,
            wf::IAsyncAction **Operation) override
        {
            std::wstring Path;

            if (!Operation)
                return E_INVALIDARG;
            *Operation = nullptr;
            const HRESULT Status = PublisherCachePath(FolderName, &Path);
            if (FAILED(Status))
                return Status;
            return AdRunAction([Path = std::move(Path)]() -> HRESULT {
                try
                {
                    return EmptyFolder(Path);
                }
                catch (...)
                {
                    return E_OUTOFMEMORY;
                }
            }, Operation);
        }

        /* A shared local folder is only there when policy turns it on, which it never is here */
        STDMETHODIMP
        get_SharedLocalFolder(
            ws::IStorageFolder **Value) override
        {
            if (!Value)
                return E_INVALIDARG;
            *Value = nullptr;
            return S_OK;
        }

    private:
        HRESULT
        RunSetVersion(
            _In_ UINT32 Desired,
            _In_opt_ ws::IApplicationDataSetVersionHandler *Handler) noexcept
        {
            DWORD Current = 0;

            if (!GetStateVersion(m_State, &Current, nullptr))
                return AdLastError();

            if (Handler)
            {
                HANDLE Done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
                if (!Done)
                    return AdLastError();

                HRESULT Status;
                try
                {
                    auto Pending = std::make_shared<std::atomic<LONG>>(1);
                    rt::ComPtr<ws::ISetVersionRequest> Request;
                    Status = rt::MakeAs<ws::ISetVersionRequest>(new (std::nothrow) VersionRequest(Current, Desired, Pending, Done), Request.Put());
                    if (SUCCEEDED(Status))
                        Status = Handler->Invoke(Request.Get());
                    if (Pending->fetch_sub(1) == 1)
                        SetEvent(Done);
                    if (SUCCEEDED(Status))
                        WaitForSingleObject(Done, INFINITE);
                }
                catch (...)
                {
                    Status = E_OUTOFMEMORY;
                }
                CloseHandle(Done);
                if (FAILED(Status))
                    return Status;
            }

            return SetStateVersion(m_State, Desired) ? S_OK : AdLastError();
        }

        HRESULT
        Settings(
            _In_ DWORD Bucket,
            _In_ ws::ApplicationDataLocality Locality,
            _Inout_ rt::ComPtr<ws::IApplicationDataContainer> *Cached,
            _Outptr_ ws::IApplicationDataContainer **Value) noexcept
        {
            if (!Value)
                return E_INVALIDARG;
            *Value = nullptr;

            std::scoped_lock Guard(m_Lock);
            if (!*Cached)
            {
                AD_CONTAINER Root = CreateStateContainer(m_State, Bucket, nullptr, AdDispositionCreate);
                if (!Root)
                    return AdLastError();
                const HRESULT Status = AdCreateContainer(Root, L"", Locality, Cached->Put());
                if (FAILED(Status))
                    return Status;
            }
            return Cached->CopyTo(Value);
        }

        HRESULT
        Folder(
            _In_ DWORD Bucket,
            _Outptr_ ws::IStorageFolder **Value) noexcept
        {
            std::wstring Path;

            if (!Value)
                return E_INVALIDARG;
            *Value = nullptr;
            const HRESULT Status = StateFolderPath(m_State, Bucket, &Path);
            return FAILED(Status) ? Status : FolderAt(Path, Value);
        }

        HRESULT
        PublisherCachePath(
            _In_ HSTRING FolderName,
            _Out_ std::wstring *Path) noexcept
        {
            UINT32 Length = 0;

            try
            {
                const std::wstring Name(rt::View(FolderName));
                if (::GetPublisherCacheFolder(m_State, Name.c_str(), nullptr, &Length) || GetLastError() != ERROR_INSUFFICIENT_BUFFER)
                    return AdLastError();
                std::wstring Buffer(Length, L'\0');
                if (!::GetPublisherCacheFolder(m_State, Name.c_str(), Buffer.data(), &Length))
                    return AdLastError();
                Buffer.resize(wcsnlen(Buffer.c_str(), Buffer.size()));
                *Path = std::move(Buffer);
                return S_OK;
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
        }

        AD_STATE m_State;
        std::mutex m_Lock;
        rt::ComPtr<ws::IApplicationDataContainer> m_LocalSettings;
        rt::ComPtr<ws::IApplicationDataContainer> m_RoamingSettings;
        rt::EventSource<DataChangedHandler> m_Changed;
    };

    /* ApplicationData.Current is made once per process; a process without a package gets the state error */
    class ApplicationDataStatics final : public rt::ActivationFactory<ApplicationDataStatics, ws::IApplicationDataStatics, ws::IApplicationDataStatics2>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Storage.ApplicationData"; }

        STDMETHODIMP
        get_Current(
            ws::IApplicationData **Value) override
        {
            if (!Value)
                return E_INVALIDARG;
            *Value = nullptr;

            std::scoped_lock Guard(s_Lock);
            if (!s_Current)
            {
                AD_STATE State;
                const HRESULT Status = OpenProcessState(&State);
                if (FAILED(Status))
                    return Status;
                ApplicationData *Created = new (std::nothrow) ApplicationData(State);
                if (!Created)
                {
                    CloseState(State);
                    return E_OUTOFMEMORY;
                }
                s_Current = rt::Adopt<ws::IApplicationData>(Created);
            }
            return s_Current.CopyTo(Value);
        }

        /* Only the calling user is served here */
        STDMETHODIMP
        GetForUserAsync(
            ABI::Windows::System::IUser *User,
            AdDataOperation **Operation) override
        {
            rt::ComPtr<ws::IApplicationData> Current;

            UNREFERENCED_PARAMETER(User);
            if (!Operation)
                return E_INVALIDARG;
            *Operation = nullptr;

            rt::ComPtr<rt::AsyncOperation<AdDataOperation>> Pending = rt::Make<rt::AsyncOperation<AdDataOperation>>();
            if (!Pending)
                return E_OUTOFMEMORY;
            const HRESULT Status = get_Current(Current.Put());
            if (FAILED(Status))
                Pending->Fail(Status);
            else
                Pending->Complete(Current.Get());
            *Operation = static_cast<AdDataOperation *>(Pending.Detach());
            return S_OK;
        }

    private:
        static inline std::mutex s_Lock;
        static inline rt::ComPtr<ws::IApplicationData> s_Current;
    };

    const rt::ClassEntry AdClasses[] = {
        { L"Windows.Storage.ApplicationData", AdCreateApplicationDataFactory },
        { L"Windows.Storage.ApplicationDataCompositeValue", AdCreateCompositeValueFactory },
    };
}

HRESULT
AdRunActionWork(
    _In_ IUnknown *Handler,
    _Outptr_ wf::IAsyncAction **Action) noexcept
{
    rt::ComPtr<ABI::Windows::System::Threading::IThreadPoolStatics> Pool;
    rt::ComPtr<ABI::Windows::System::Threading::IWorkItemHandler> Work;
    rt::StringReference ClassId(L"Windows.System.Threading.ThreadPool");

    HRESULT Status = Handler->QueryInterface(__uuidof(ABI::Windows::System::Threading::IWorkItemHandler), Work.PutVoid());
    if (SUCCEEDED(Status))
        Status = RoGetActivationFactory(ClassId.Get(), __uuidof(ABI::Windows::System::Threading::IThreadPoolStatics), Pool.PutVoid());
    if (SUCCEEDED(Status))
        Status = Pool->RunAsync(Work.Get(), Action);
    return Status;
}

HRESULT
AdCreateApplicationDataFactory(
    IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<ApplicationDataStatics>(Factory);
}

extern "C"
HRESULT
WINAPI
DllGetActivationFactory(
    _In_ HSTRING ClassId,
    _Outptr_ IActivationFactory **Factory)
{
    return rt::GetActivationFactory(AdClasses, ClassId, Factory);
}

extern "C"
HRESULT
WINAPI
DllCanUnloadNow(VOID)
{
    return rt::CanUnloadNow();
}
