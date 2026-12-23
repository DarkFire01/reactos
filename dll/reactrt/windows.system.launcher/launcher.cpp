/*
 * PROJECT:     ReactOS Windows System Launcher
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.System.Launcher statics and LaunchUriResult
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "launcher.hpp"

#include <shlwapi.h>

namespace wam = ABI::Windows::ApplicationModel;

template <>
struct rt::InterfaceName<LnAppInfoList>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.Collections.IVectorView`1<Windows.ApplicationModel.AppInfo>";
};

template <>
struct rt::InterfaceName<wfc::IIterator<wam::AppInfo *>>
{
    static constexpr const wchar_t *Value = L"Windows.Foundation.Collections.IIterator`1<Windows.ApplicationModel.AppInfo>";
};

namespace
{
    constexpr HRESULT NoAssociation = HRESULT_FROM_WIN32(ERROR_NO_ASSOCIATION);

    /* How a URI launch was asked for, as the checks on its options differ */
    enum class UriLaunchKind
    {
        Plain,
        WithData,
        ForResults
    };

    /* Where a URI launch ended up, before it becomes the caller's result type */
    enum class UriOutcome
    {
        Launched,
        FallbackFailed,
        ProtocolUnavailable,
        Failed
    };

    /* Schemes no app may be launched for */
    bool
    IsSchemeForbidden(
        _In_ std::wstring_view Scheme)
    {
        static const PCWSTR Forbidden[] = { L"app", L"exe", L"file", L"testapp", L"token" };

        for (PCWSTR Name : Forbidden)
        {
            if (CompareStringOrdinal(Scheme.data(), (int)Scheme.size(), Name, -1, TRUE) == CSTR_EQUAL)
                return true;
        }
        return false;
    }

    /* Guests may not launch, and a launch for a user checks the URI before anything else */
    HRESULT
    CheckUserLaunch(
        _In_opt_ wsys::IUser *User,
        _In_opt_ wf::IUriRuntimeClass *Uri,
        _In_opt_ void *Operation)
    {
        if (Operation)
            *static_cast<void **>(Operation) = nullptr;
        if (!User)
            return LnOriginateArgumentError(E_INVALIDARG, L"user");

        wsys::UserType Type = wsys::UserType_LocalUser;
        HRESULT Status = User->get_Type(&Type);
        if (FAILED(Status))
            return Status;
        if (Type == wsys::UserType_LocalGuest || Type == wsys::UserType_RemoteGuest)
            return LnOriginateResourceError(E_INVALIDARG, IDS_GUEST_USER);

        if (!Uri)
            return LnOriginateArgumentError(E_INVALIDARG, L"uri");

        rt::String Scheme;
        Status = Uri->get_SchemeName(Scheme.Put());
        if (FAILED(Status))
            return Status;
        if (IsSchemeForbidden(Scheme.View()))
            return LnOriginateResourceError(E_INVALIDARG, IDS_SCHEME_NOT_LAUNCHABLE);
        return S_OK;
    }

    /* Reads the options on the calling thread; ours hand over everything, others what their interfaces show */
    HRESULT
    ReadLaunchSettings(
        _In_opt_ IUnknown *Options,
        _Out_ LnLaunchSettings &Settings)
    {
        if (!Options)
            return S_OK;

        rt::ComPtr<ILnSettingsSource> Source;
        if (SUCCEEDED(Options->QueryInterface(__uuidof(ILnSettingsSource), Source.PutVoid())))
            return Source->ReadSettings(&Settings);

        rt::ComPtr<wsys::ILauncherOptions> Public;
        if (FAILED(Options->QueryInterface(__uuidof(wsys::ILauncherOptions), Public.PutVoid())))
            return S_OK;

        try
        {
            boolean Flag = FALSE;
            if (SUCCEEDED(Public->get_TreatAsUntrusted(&Flag)))
                Settings.TreatAsUntrusted = Flag != FALSE;
            if (SUCCEEDED(Public->get_DisplayApplicationPicker(&Flag)))
                Settings.DisplayApplicationPicker = Flag != FALSE;

            rt::String Text;
            if (SUCCEEDED(Public->get_ContentType(Text.Put())))
                Settings.ContentType = Text.View();

            rt::ComPtr<wf::IUriRuntimeClass> Fallback;
            if (SUCCEEDED(Public->get_FallbackUri(Fallback.Put())) && Fallback && SUCCEEDED(Fallback->get_RawUri(Text.Put())))
                Settings.FallbackUri = Text.View();

            rt::ComPtr<wsys::ILauncherOptions2> Second;
            if (SUCCEEDED(Options->QueryInterface(__uuidof(wsys::ILauncherOptions2), Second.PutVoid())) &&
                SUCCEEDED(Second->get_TargetApplicationPackageFamilyName(Text.Put())))
            {
                Settings.TargetPackage = Text.View();
            }
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
        return S_OK;
    }

    /* Paths of FolderLauncherOptions.ItemsToSelect */
    HRESULT
    ReadItemsToSelect(
        _In_opt_ wsys::IFolderLauncherOptions *Options,
        _Out_ std::vector<std::wstring> &Paths)
    {
        if (!Options)
            return S_OK;

        rt::ComPtr<LnItemVector> Items;
        HRESULT Status = Options->get_ItemsToSelect(Items.Put());
        if (FAILED(Status) || !Items)
            return Status;

        UINT32 Count = 0;
        Status = Items->get_Size(&Count);
        if (FAILED(Status))
            return Status;

        try
        {
            for (UINT32 Index = 0; Index < Count; Index++)
            {
                rt::ComPtr<ws::IStorageItem> Item;
                rt::String Path;
                Status = Items->GetAt(Index, Item.Put());
                if (SUCCEEDED(Status) && Item)
                    Status = Item->get_Path(Path.Put());
                if (FAILED(Status))
                    return Status;
                Paths.emplace_back(Path.View());
            }
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
        return S_OK;
    }

    /* Runs Body on a worker thread with a single threaded apartment, as the shell expects; Body completes the operation */
    template <class Interface, class Work>
    HRESULT
    RunAsync(
        _Outptr_ Interface **Operation,
        _In_ Work &&Body)
    {
        using Async = rt::AsyncOperation<Interface>;

        struct Job
        {
            rt::ComPtr<Async> Operation;
            std::decay_t<Work> Body;
        };

        *Operation = nullptr;
        rt::ComPtr<Async> Created = rt::Make<Async>();
        if (!Created)
            return E_OUTOFMEMORY;

        Job *Item = new (std::nothrow) Job{ Created, std::forward<Work>(Body) };
        if (!Item)
            return E_OUTOFMEMORY;

        auto Run = [](PTP_CALLBACK_INSTANCE Instance, PVOID Context) {
            Job *Item = static_cast<Job *>(Context);
            CallbackMayRunLong(Instance);

            const HRESULT Apartment = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
            try
            {
                Item->Body(*Item->Operation.Get());
            }
            catch (...)
            {
                Item->Operation->Fail(E_OUTOFMEMORY);
            }
            if (SUCCEEDED(Apartment))
                CoUninitialize();
            delete Item;
        };

        if (!TrySubmitThreadpoolCallback(Run, Item, nullptr))
        {
            const HRESULT Status = HRESULT_FROM_WIN32(GetLastError());
            delete Item;
            return Status;
        }
        *Operation = static_cast<Interface *>(Created.Detach());
        return S_OK;
    }

    /* Launches the URI, then the fallback when nothing handles it */
    UriOutcome
    LaunchUri(
        _In_ const std::wstring &Uri,
        _In_ const LnLaunchSettings &Settings)
    {
        /* A launch aimed at one package goes to that package only, and no package can be targeted here */
        if (!Settings.TargetPackage.empty())
            return UriOutcome::ProtocolUnavailable;

        const HRESULT Status = LnShellLaunchUri(Uri, Settings);
        if (SUCCEEDED(Status))
            return UriOutcome::Launched;
        if (Status != NoAssociation)
            return UriOutcome::Failed;

        /* Windows offers a Store search when there is no fallback; there is no Store to search here */
        if (Settings.FallbackUri.empty())
            return UriOutcome::FallbackFailed;

        LnLaunchSettings Fallback = Settings;
        Fallback.FallbackUri.clear();
        return SUCCEEDED(LnShellLaunchUri(Settings.FallbackUri, Fallback)) ? UriOutcome::Launched : UriOutcome::FallbackFailed;
    }

    wsys::LaunchUriStatus
    ToStatus(
        _In_ UriOutcome Outcome)
    {
        switch (Outcome)
        {
            case UriOutcome::Launched:
                return wsys::LaunchUriStatus_Success;
            case UriOutcome::FallbackFailed:
                return wsys::LaunchUriStatus_AppUnavailable;
            case UriOutcome::ProtocolUnavailable:
                return wsys::LaunchUriStatus_ProtocolUnavailable;
            default:
                return wsys::LaunchUriStatus_Unknown;
        }
    }

    class LaunchUriResult final : public rt::Object<LaunchUriResult, wsys::ILaunchUriResult>
    {
    public:
        static PCWSTR ClassName() noexcept { return L"Windows.System.LaunchUriResult"; }

        explicit LaunchUriResult(
            _In_ wsys::LaunchUriStatus Status) noexcept : m_Status(Status)
        {
        }

        STDMETHODIMP
        get_Status(
            wsys::LaunchUriStatus *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Status;
            return S_OK;
        }

        /* Results only come back from an app launched for results, which never happens here */
        STDMETHODIMP
        get_Result(
            wfc::IPropertySet **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            return S_OK;
        }

    private:
        const wsys::LaunchUriStatus m_Status;
    };

    class NoAppIterator final : public rt::Object<NoAppIterator, wfc::IIterator<wam::AppInfo *>>
    {
    public:
        static PCWSTR ClassName() noexcept { return rt::InterfaceName<wfc::IIterator<wam::AppInfo *>>::Value; }

        STDMETHODIMP
        get_Current(
            wam::IAppInfo **Current) override
        {
            if (!Current)
                return E_POINTER;
            *Current = nullptr;
            return E_BOUNDS;
        }

        STDMETHODIMP
        get_HasCurrent(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = FALSE;
            return S_OK;
        }

        STDMETHODIMP
        MoveNext(
            boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = FALSE;
            return S_OK;
        }

        STDMETHODIMP
        GetMany(
            UINT32 Capacity,
            wam::IAppInfo **Items,
            UINT32 *Actual) override
        {
            UNREFERENCED_PARAMETER(Items);

            if (!Actual || (Capacity && !Items))
                return E_POINTER;
            *Actual = 0;
            return S_OK;
        }
    };

    /* The handler lists; only packaged apps are listed and there are none to list */
    class NoAppList final : public rt::Object<NoAppList, LnAppInfoList, wfc::IIterable<wam::AppInfo *>>
    {
    public:
        static PCWSTR ClassName() noexcept { return rt::InterfaceName<LnAppInfoList>::Value; }

        STDMETHODIMP
        GetAt(
            UINT32 Index,
            wam::IAppInfo **Item) override
        {
            UNREFERENCED_PARAMETER(Index);

            if (!Item)
                return E_POINTER;
            *Item = nullptr;
            return E_BOUNDS;
        }

        STDMETHODIMP
        get_Size(
            UINT32 *Size) override
        {
            if (!Size)
                return E_POINTER;
            *Size = 0;
            return S_OK;
        }

        STDMETHODIMP
        IndexOf(
            wam::IAppInfo *Value,
            UINT32 *Index,
            boolean *Found) override
        {
            UNREFERENCED_PARAMETER(Value);

            if (!Index || !Found)
                return E_POINTER;
            *Index = 0;
            *Found = FALSE;
            return S_OK;
        }

        STDMETHODIMP
        GetMany(
            UINT32 Start,
            UINT32 Capacity,
            wam::IAppInfo **Items,
            UINT32 *Actual) override
        {
            if (!Actual || (Capacity && !Items))
                return E_POINTER;
            *Actual = 0;
            return Start == 0 ? S_OK : E_BOUNDS;
        }

        STDMETHODIMP
        First(
            wfc::IIterator<wam::AppInfo *> **Iterator) override
        {
            return rt::MakeAs<wfc::IIterator<wam::AppInfo *>>(new (std::nothrow) NoAppIterator(), Iterator);
        }
    };

    HRESULT
    FindNoHandlers(
        _Outptr_ LnHandlersOperation **Operation)
    {
        return RunAsync(Operation, [](rt::AsyncOperation<LnHandlersOperation> &Async) {
            rt::ComPtr<NoAppList> List = rt::Make<NoAppList>();
            if (!List)
            {
                Async.Fail(E_OUTOFMEMORY);
                return;
            }
            Async.Complete(static_cast<LnAppInfoList *>(List.Get()));
        });
    }

    class Launcher final : public rt::ActivationFactory<Launcher,
                                                        wsys::ILauncherStatics,
                                                        wsys::ILauncherStatics2,
                                                        wsys::ILauncherStatics3,
                                                        wsys::ILauncherStatics4,
                                                        wsys::ILauncherStatics5>
    {
    public:
        static PCWSTR ClassName() noexcept { return L"Windows.System.Launcher"; }

        /* ILauncherStatics */

        STDMETHODIMP
        LaunchFileAsync(
            ws::IStorageFile *File,
            LnBoolOperation **Operation) override
        {
            return LaunchFile(File, nullptr, Operation);
        }

        STDMETHODIMP
        LaunchFileWithOptionsAsync(
            ws::IStorageFile *File,
            wsys::ILauncherOptions *Options,
            LnBoolOperation **Operation) override
        {
            return LaunchFile(File, Options, Operation);
        }

        STDMETHODIMP
        LaunchUriAsync(
            wf::IUriRuntimeClass *Uri,
            LnBoolOperation **Operation) override
        {
            return LaunchUriForBool(Uri, nullptr, UriLaunchKind::Plain, Operation);
        }

        STDMETHODIMP
        LaunchUriWithOptionsAsync(
            wf::IUriRuntimeClass *Uri,
            wsys::ILauncherOptions *Options,
            LnBoolOperation **Operation) override
        {
            return LaunchUriForBool(Uri, Options, UriLaunchKind::Plain, Operation);
        }

        /* ILauncherStatics2 */

        STDMETHODIMP
        LaunchUriForResultsAsync(
            wf::IUriRuntimeClass *Uri,
            wsys::ILauncherOptions *Options,
            LnResultOperation **Operation) override
        {
            return LaunchUriForResult(Uri, Options, Operation);
        }

        STDMETHODIMP
        LaunchUriForResultsWithDataAsync(
            wf::IUriRuntimeClass *Uri,
            wsys::ILauncherOptions *Options,
            wfc::IPropertySet *InputData,
            LnResultOperation **Operation) override
        {
            UNREFERENCED_PARAMETER(InputData);
            return LaunchUriForResult(Uri, Options, Operation);
        }

        STDMETHODIMP
        LaunchUriWithDataAsync(
            wf::IUriRuntimeClass *Uri,
            wsys::ILauncherOptions *Options,
            wfc::IPropertySet *InputData,
            LnBoolOperation **Operation) override
        {
            UNREFERENCED_PARAMETER(InputData);
            return LaunchUriForBool(Uri, Options, UriLaunchKind::WithData, Operation);
        }

        STDMETHODIMP
        QueryUriSupportAsync(
            wf::IUriRuntimeClass *Uri,
            wsys::LaunchQuerySupportType Type,
            LnQueryOperation **Operation) override
        {
            return QueryUri(Uri, Type, nullptr, Operation);
        }

        STDMETHODIMP
        QueryUriSupportWithPackageFamilyNameAsync(
            wf::IUriRuntimeClass *Uri,
            wsys::LaunchQuerySupportType Type,
            HSTRING PackageFamilyName,
            LnQueryOperation **Operation) override
        {
            return QueryUri(Uri, Type, PackageFamilyName, Operation);
        }

        STDMETHODIMP
        QueryFileSupportAsync(
            ws::IStorageFile *File,
            LnQueryOperation **Operation) override
        {
            return QueryFile(File, nullptr, Operation);
        }

        STDMETHODIMP
        QueryFileSupportWithPackageFamilyNameAsync(
            ws::IStorageFile *File,
            HSTRING PackageFamilyName,
            LnQueryOperation **Operation) override
        {
            return QueryFile(File, PackageFamilyName, Operation);
        }

        STDMETHODIMP
        FindUriSchemeHandlersAsync(
            HSTRING Scheme,
            LnHandlersOperation **Operation) override
        {
            UNREFERENCED_PARAMETER(Scheme);

            if (!Operation)
                return E_POINTER;
            return FindNoHandlers(Operation);
        }

        STDMETHODIMP
        FindUriSchemeHandlersWithLaunchUriTypeAsync(
            HSTRING Scheme,
            wsys::LaunchQuerySupportType Type,
            LnHandlersOperation **Operation) override
        {
            UNREFERENCED_PARAMETER(Scheme);
            UNREFERENCED_PARAMETER(Type);

            if (!Operation)
                return E_POINTER;
            return FindNoHandlers(Operation);
        }

        STDMETHODIMP
        FindFileHandlersAsync(
            HSTRING Extension,
            LnHandlersOperation **Operation) override
        {
            UNREFERENCED_PARAMETER(Extension);

            if (!Operation)
                return E_POINTER;
            return FindNoHandlers(Operation);
        }

        /* ILauncherStatics3 */

        STDMETHODIMP
        LaunchFolderAsync(
            ws::IStorageFolder *Folder,
            LnBoolOperation **Operation) override
        {
            return LaunchFolder(Folder, nullptr, Operation);
        }

        STDMETHODIMP
        LaunchFolderWithOptionsAsync(
            ws::IStorageFolder *Folder,
            wsys::IFolderLauncherOptions *Options,
            LnBoolOperation **Operation) override
        {
            return LaunchFolder(Folder, Options, Operation);
        }

        /* ILauncherStatics4 */

        /* Web links are never handed to apps here, so no app claims any address */
        STDMETHODIMP
        QueryAppUriSupportAsync(
            wf::IUriRuntimeClass *Uri,
            LnQueryOperation **Operation) override
        {
            return QueryAppUri(Uri, nullptr, Operation);
        }

        STDMETHODIMP
        QueryAppUriSupportWithPackageFamilyNameAsync(
            wf::IUriRuntimeClass *Uri,
            HSTRING PackageFamilyName,
            LnQueryOperation **Operation) override
        {
            return QueryAppUri(Uri, PackageFamilyName, Operation);
        }

        STDMETHODIMP
        FindAppUriHandlersAsync(
            wf::IUriRuntimeClass *Uri,
            LnHandlersOperation **Operation) override
        {
            if (!Uri)
                return LnOriginateArgumentError(E_POINTER, L"uri");
            if (!Operation)
                return E_POINTER;
            return FindNoHandlers(Operation);
        }

        /* There is one interactive user, so the user argument changes nothing */
        STDMETHODIMP
        LaunchUriForUserAsync(
            wsys::IUser *User,
            wf::IUriRuntimeClass *Uri,
            LnStatusOperation **Operation) override
        {
            const HRESULT Status = CheckUserLaunch(User, Uri, Operation);
            if (FAILED(Status))
                return Status;
            return LaunchUriForStatus(Uri, nullptr, UriLaunchKind::Plain, Operation);
        }

        STDMETHODIMP
        LaunchUriWithOptionsForUserAsync(
            wsys::IUser *User,
            wf::IUriRuntimeClass *Uri,
            wsys::ILauncherOptions *Options,
            LnStatusOperation **Operation) override
        {
            const HRESULT Status = CheckUserLaunch(User, Uri, Operation);
            if (FAILED(Status))
                return Status;
            return LaunchUriForStatus(Uri, Options, UriLaunchKind::Plain, Operation);
        }

        STDMETHODIMP
        LaunchUriWithDataForUserAsync(
            wsys::IUser *User,
            wf::IUriRuntimeClass *Uri,
            wsys::ILauncherOptions *Options,
            wfc::IPropertySet *InputData,
            LnStatusOperation **Operation) override
        {
            const HRESULT Status = CheckUserLaunch(User, Uri, Operation);
            if (FAILED(Status))
                return Status;
            UNREFERENCED_PARAMETER(InputData);
            return LaunchUriForStatus(Uri, Options, UriLaunchKind::WithData, Operation);
        }

        STDMETHODIMP
        LaunchUriForResultsForUserAsync(
            wsys::IUser *User,
            wf::IUriRuntimeClass *Uri,
            wsys::ILauncherOptions *Options,
            LnResultOperation **Operation) override
        {
            const HRESULT Status = CheckUserLaunch(User, Uri, Operation);
            if (FAILED(Status))
                return Status;
            return LaunchUriForResult(Uri, Options, Operation);
        }

        STDMETHODIMP
        LaunchUriForResultsWithDataForUserAsync(
            wsys::IUser *User,
            wf::IUriRuntimeClass *Uri,
            wsys::ILauncherOptions *Options,
            wfc::IPropertySet *InputData,
            LnResultOperation **Operation) override
        {
            const HRESULT Status = CheckUserLaunch(User, Uri, Operation);
            if (FAILED(Status))
                return Status;
            UNREFERENCED_PARAMETER(InputData);
            return LaunchUriForResult(Uri, Options, Operation);
        }

        /* ILauncherStatics5 */

        STDMETHODIMP
        LaunchFolderPathAsync(
            HSTRING Path,
            LnBoolOperation **Operation) override
        {
            return LaunchFolderPath(Path, nullptr, Operation);
        }

        STDMETHODIMP
        LaunchFolderPathWithOptionsAsync(
            HSTRING Path,
            wsys::IFolderLauncherOptions *Options,
            LnBoolOperation **Operation) override
        {
            return LaunchFolderPath(Path, Options, Operation);
        }

        STDMETHODIMP
        LaunchFolderPathForUserAsync(
            wsys::IUser *User,
            HSTRING Path,
            LnBoolOperation **Operation) override
        {
            /* Without a user there is no session to open the folder in */
            if (!User)
                return E_INVALIDARG;
            return LaunchFolderPath(Path, nullptr, Operation);
        }

        STDMETHODIMP
        LaunchFolderPathWithOptionsForUserAsync(
            wsys::IUser *User,
            HSTRING Path,
            wsys::IFolderLauncherOptions *Options,
            LnBoolOperation **Operation) override
        {
            /* Without a user there is no session to open the folder in */
            if (!User)
                return E_INVALIDARG;
            return LaunchFolderPath(Path, Options, Operation);
        }

    private:
        /* The argument checks every URI launch makes before anything starts */
        static HRESULT
        PrepareUriLaunch(
            _In_opt_ wf::IUriRuntimeClass *Uri,
            _In_opt_ wsys::ILauncherOptions *Options,
            _In_ UriLaunchKind Kind,
            _In_opt_ void *Operation,
            _Out_ std::wstring &Raw,
            _Out_ LnLaunchSettings &Settings)
        {
            if (!Uri)
                return LnOriginateArgumentError(E_POINTER, L"uri");
            if (!Operation)
                return LnOriginateArgumentError(E_POINTER, L"operation");

            rt::String Scheme;
            HRESULT Status = Uri->get_SchemeName(Scheme.Put());
            if (FAILED(Status))
                return Status;
            if (IsSchemeForbidden(Scheme.View()))
                return LnOriginateResourceError(E_INVALIDARG, IDS_SCHEME_NOT_LAUNCHABLE);

            Status = ReadLaunchSettings(Options, Settings);
            if (FAILED(Status))
                return Status;

            /* Data and results only go to one named package */
            if (Kind != UriLaunchKind::Plain)
            {
                if (!Options)
                    return LnOriginateArgumentError(E_POINTER, L"options");
                if (Settings.TargetPackage.empty())
                    return LnOriginateArgumentError(E_INVALIDARG, L"options.TargetApplicationPackageFamilyName");
            }

            rt::String Text;
            Status = Uri->get_RawUri(Text.Put());
            if (FAILED(Status))
                return Status;
            try
            {
                Raw = Text.View();
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return S_OK;
        }

        static HRESULT
        LaunchUriForBool(
            _In_opt_ wf::IUriRuntimeClass *Uri,
            _In_opt_ wsys::ILauncherOptions *Options,
            _In_ UriLaunchKind Kind,
            _Outptr_ LnBoolOperation **Operation)
        {
            std::wstring Raw;
            LnLaunchSettings Settings;
            if (Operation)
                *Operation = nullptr;

            const HRESULT Status = PrepareUriLaunch(Uri, Options, Kind, Operation, Raw, Settings);
            if (FAILED(Status))
                return Status;

            return RunAsync(Operation, [Raw = std::move(Raw), Settings = std::move(Settings)](rt::AsyncOperation<LnBoolOperation> &Async) {
                Async.Complete(LaunchUri(Raw, Settings) == UriOutcome::Launched);
            });
        }

        static HRESULT
        LaunchUriForStatus(
            _In_opt_ wf::IUriRuntimeClass *Uri,
            _In_opt_ wsys::ILauncherOptions *Options,
            _In_ UriLaunchKind Kind,
            _Outptr_ LnStatusOperation **Operation)
        {
            std::wstring Raw;
            LnLaunchSettings Settings;
            if (Operation)
                *Operation = nullptr;

            const HRESULT Status = PrepareUriLaunch(Uri, Options, Kind, Operation, Raw, Settings);
            if (FAILED(Status))
                return Status;

            return RunAsync(Operation, [Raw = std::move(Raw), Settings = std::move(Settings)](rt::AsyncOperation<LnStatusOperation> &Async) {
                Async.Complete(ToStatus(LaunchUri(Raw, Settings)));
            });
        }

        static HRESULT
        LaunchUriForResult(
            _In_opt_ wf::IUriRuntimeClass *Uri,
            _In_opt_ wsys::ILauncherOptions *Options,
            _Outptr_ LnResultOperation **Operation)
        {
            std::wstring Raw;
            LnLaunchSettings Settings;
            if (Operation)
                *Operation = nullptr;

            const HRESULT Status = PrepareUriLaunch(Uri, Options, UriLaunchKind::ForResults, Operation, Raw, Settings);
            if (FAILED(Status))
                return Status;

            return RunAsync(Operation, [Raw = std::move(Raw), Settings = std::move(Settings)](rt::AsyncOperation<LnResultOperation> &Async) {
                rt::ComPtr<LaunchUriResult> Result = rt::Make<LaunchUriResult>(ToStatus(LaunchUri(Raw, Settings)));
                if (!Result)
                {
                    Async.Fail(E_OUTOFMEMORY);
                    return;
                }
                Async.Complete(static_cast<wsys::ILaunchUriResult *>(Result.Get()));
            });
        }

        static HRESULT
        LaunchFile(
            _In_opt_ ws::IStorageFile *File,
            _In_opt_ wsys::ILauncherOptions *Options,
            _Outptr_ LnBoolOperation **Operation)
        {
            if (!File)
                return LnOriginateArgumentError(E_POINTER, L"file");
            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;

            rt::ComPtr<ws::IStorageItem> Item;
            if (FAILED(File->QueryInterface(__uuidof(ws::IStorageItem), Item.PutVoid())))
                return LnOriginateArgumentError(E_INVALIDARG, L"file");

            rt::String Path;
            HRESULT Status = Item->get_Path(Path.Put());
            if (FAILED(Status))
                return Status;

            LnLaunchSettings Settings;
            Status = ReadLaunchSettings(Options, Settings);
            if (FAILED(Status))
                return Status;

            std::wstring Target;
            try
            {
                Target = Path.View();
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }

            return RunAsync(Operation, [Target = std::move(Target), Settings = std::move(Settings)](rt::AsyncOperation<LnBoolOperation> &Async) {
                Async.Complete(LaunchFileNow(Target, Settings));
            });
        }

        /* The file, else its fallback when nothing handles the type; a launch aimed at a package cannot be made here */
        static bool
        LaunchFileNow(
            _In_ const std::wstring &Path,
            _In_ const LnLaunchSettings &Settings)
        {
            if (!Settings.TargetPackage.empty())
                return false;

            const HRESULT Status = LnShellLaunchFile(Path, Settings);
            if (SUCCEEDED(Status))
                return true;
            if (Status != NoAssociation || Settings.FallbackUri.empty())
                return false;

            LnLaunchSettings Fallback = Settings;
            Fallback.FallbackUri.clear();
            return SUCCEEDED(LnShellLaunchUri(Settings.FallbackUri, Fallback));
        }

        static HRESULT
        LaunchFolder(
            _In_opt_ ws::IStorageFolder *Folder,
            _In_opt_ wsys::IFolderLauncherOptions *Options,
            _Outptr_ LnBoolOperation **Operation)
        {
            if (!Folder)
                return LnOriginateArgumentError(E_POINTER, L"folder");
            if (!Operation)
                return LnOriginateArgumentError(E_POINTER, L"operation");
            *Operation = nullptr;

            rt::ComPtr<ws::IStorageItem> Item;
            if (FAILED(Folder->QueryInterface(__uuidof(ws::IStorageItem), Item.PutVoid())))
                return LnOriginateArgumentError(E_INVALIDARG, L"folder");

            rt::String Path;
            HRESULT Status = Item->get_Path(Path.Put());
            if (FAILED(Status))
                return Status;

            return StartFolderLaunch(std::wstring(Path.View()), false, Options, Operation);
        }

        static HRESULT
        LaunchFolderPath(
            _In_opt_ HSTRING Path,
            _In_opt_ wsys::IFolderLauncherOptions *Options,
            _Outptr_ LnBoolOperation **Operation)
        {
            if (!Path)
                return LnOriginateArgumentError(E_POINTER, L"path");
            if (!Operation)
                return LnOriginateArgumentError(E_POINTER, L"operation");
            *Operation = nullptr;

            return StartFolderLaunch(std::wstring(rt::View(Path)), true, Options, Operation);
        }

        /* Expands environment variables in a folder path; an empty result means it could not be expanded */
        static std::wstring
        ExpandFolderPath(
            _In_ const std::wstring &Raw)
        {
            std::wstring Expanded(MAX_PATH, L'\0');
            DWORD Length = ExpandEnvironmentStringsW(Raw.c_str(), Expanded.data(), (DWORD)Expanded.size());
            if (Length > Expanded.size())
            {
                Expanded.resize(Length);
                Length = ExpandEnvironmentStringsW(Raw.c_str(), Expanded.data(), (DWORD)Expanded.size());
            }
            if (Length == 0 || Length > Expanded.size())
                return std::wstring();
            Expanded.resize(Length - 1);
            return Expanded;
        }

        /* Opens the folder in the file manager, selecting the requested items in it; a path is resolved on the worker */
        static HRESULT
        StartFolderLaunch(
            _In_ std::wstring Path,
            _In_ bool FromPath,
            _In_opt_ wsys::IFolderLauncherOptions *Options,
            _Outptr_ LnBoolOperation **Operation)
        {
            LnLaunchSettings Settings;
            std::vector<std::wstring> Select;

            HRESULT Status = ReadLaunchSettings(Options, Settings);
            if (SUCCEEDED(Status))
                Status = ReadItemsToSelect(Options, Select);
            if (FAILED(Status))
                return Status;

            const HWND Owner = Settings.Owner;
            return RunAsync(Operation,
                            [Path = std::move(Path), Select = std::move(Select), Owner, FromPath](rt::AsyncOperation<LnBoolOperation> &Async) {
                                std::wstring Target = FromPath ? ExpandFolderPath(Path) : Path;
                                if (FromPath)
                                {
                                    const DWORD Attributes = Target.empty() ? INVALID_FILE_ATTRIBUTES : GetFileAttributesW(Target.c_str());
                                    if (Attributes == INVALID_FILE_ATTRIBUTES || !(Attributes & FILE_ATTRIBUTE_DIRECTORY))
                                    {
                                        Async.Complete(false);
                                        return;
                                    }
                                }
                                Async.Complete(SUCCEEDED(LnShellOpenFolder(Target, Select, Owner)));
                            });
        }

        static HRESULT
        QueryUri(
            _In_opt_ wf::IUriRuntimeClass *Uri,
            _In_ wsys::LaunchQuerySupportType Type,
            _In_opt_ HSTRING PackageFamilyName,
            _Outptr_ LnQueryOperation **Operation)
        {
            if (!Uri)
                return LnOriginateArgumentError(E_POINTER, L"uri");
            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;

            rt::String Scheme;
            const HRESULT Status = Uri->get_SchemeName(Scheme.Put());
            if (FAILED(Status))
                return Status;

            const bool ForPackage = !WindowsIsStringEmpty(PackageFamilyName);
            return RunAsync(Operation, [Scheme = std::wstring(Scheme.View()), Type, ForPackage](rt::AsyncOperation<LnQueryOperation> &Async) {
                Async.Complete(SupportOf(ForPackage, Type == wsys::LaunchQuerySupportType_Uri && LnSchemeHasHandler(Scheme)));
            });
        }

        static HRESULT
        QueryFile(
            _In_opt_ ws::IStorageFile *File,
            _In_opt_ HSTRING PackageFamilyName,
            _Outptr_ LnQueryOperation **Operation)
        {
            if (!File)
                return LnOriginateArgumentError(E_POINTER, L"file");
            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;

            rt::String Type;
            const HRESULT Status = File->get_FileType(Type.Put());
            if (FAILED(Status))
                return Status;

            const bool ForPackage = !WindowsIsStringEmpty(PackageFamilyName);
            return RunAsync(Operation, [Extension = std::wstring(Type.View()), ForPackage](rt::AsyncOperation<LnQueryOperation> &Async) {
                Async.Complete(SupportOf(ForPackage, LnExtensionHasHandler(Extension)));
            });
        }

        static HRESULT
        QueryAppUri(
            _In_opt_ wf::IUriRuntimeClass *Uri,
            _In_opt_ HSTRING PackageFamilyName,
            _Outptr_ LnQueryOperation **Operation)
        {
            if (!Uri)
                return LnOriginateArgumentError(E_POINTER, L"uri");
            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;

            const bool ForPackage = !WindowsIsStringEmpty(PackageFamilyName);
            return RunAsync(Operation, [ForPackage](rt::AsyncOperation<LnQueryOperation> &Async) {
                Async.Complete(SupportOf(ForPackage, false));
            });
        }

        /* A named package is never installed here; otherwise any registered handler makes the target available */
        static wsys::LaunchQuerySupportStatus
        SupportOf(
            _In_ bool ForPackage,
            _In_ bool Handled)
        {
            if (ForPackage)
                return wsys::LaunchQuerySupportStatus_AppNotInstalled;
            return Handled ? wsys::LaunchQuerySupportStatus_Available : wsys::LaunchQuerySupportStatus_NotSupported;
        }
    };
}

HRESULT
LnCreateLauncherFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<Launcher>(Factory);
}
