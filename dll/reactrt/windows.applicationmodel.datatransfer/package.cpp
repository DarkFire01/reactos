/*
 * PROJECT:     ReactOS Windows.ApplicationModel.DataTransfer
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     DataPackage, DataPackageView, delay rendering requests and their OLE data objects
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "datatransfer.hpp"

namespace
{
    using DtEntryPtr = std::shared_ptr<DtEntry>;
    using DtCompletedHandler = wf::ITypedEventHandler<wadt::DataPackage *, wadt::OperationCompletedEventArgs *>;
    using DtDestroyedHandler = wf::ITypedEventHandler<wadt::DataPackage *, IInspectable *>;
    using DtShareHandler = wf::ITypedEventHandler<wadt::DataPackage *, wadt::ShareCompletedEventArgs *>;

    bool
    DtSameFormat(
        _In_ std::wstring_view Left,
        _In_ std::wstring_view Right)
    {
        return CompareStringOrdinal(Left.data(), static_cast<int>(Left.size()), Right.data(), static_cast<int>(Right.size()), TRUE) == CSTR_EQUAL;
    }

    HRESULT
    DtOriginateArgument(
        _In_ HRESULT Status,
        _In_ PCWSTR Name)
    {
        const rt::StringReference Text(Name);

        RoOriginateError(Status, Text.Get());
        return Status;
    }

    HRESULT
    DtDwordGlobal(
        _In_ DWORD Value,
        _Out_ HGLOBAL *Memory)
    {
        DWORD *Data;

        *Memory = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, sizeof(Value));
        if (!*Memory)
            return E_OUTOFMEMORY;
        Data = static_cast<DWORD *>(GlobalLock(*Memory));
        if (Data)
        {
            *Data = Value;
            GlobalUnlock(*Memory);
        }
        return S_OK;
    }

    DWORD
    DtGlobalDword(
        _In_ HGLOBAL Memory)
    {
        const DWORD *Data;
        DWORD Value = 0;

        Data = static_cast<const DWORD *>(GlobalLock(Memory));
        if (!Data)
            return 0;
        if (GlobalSize(Memory) >= sizeof(Value))
            Value = *Data;
        GlobalUnlock(Memory);
        return Value;
    }

    class DtOperationArgs final
        : public rt::Object<DtOperationArgs, wadt::IOperationCompletedEventArgs, wadt::IOperationCompletedEventArgs2>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.ApplicationModel.DataTransfer.OperationCompletedEventArgs"; }

        STDMETHODIMP
        get_Operation(
            _Out_ wadt::DataPackageOperation *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Operation;
            return S_OK;
        }

        STDMETHODIMP
        get_AcceptedFormatId(
            _Out_ HSTRING *Value) override
        {
            return m_Accepted.CopyTo(Value);
        }

        wadt::DataPackageOperation m_Operation = wadt::DataPackageOperation_None;
        rt::String m_Accepted;
    };

    class DtDeferral;

    /* One call of a delay rendering handler; the package waits on Done when the handler took a deferral */
    class DtRequest final : public rt::Object<DtRequest, wadt::IDataProviderRequest>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.ApplicationModel.DataTransfer.DataProviderRequest"; }

        DtRequest(
            _In_ wadt::IDataPackage *Package,
            _In_ HANDLE Done) : m_Package(Package), m_Done(Done)
        {
            FILETIME Now;
            ULARGE_INTEGER Ticks;

            GetSystemTimeAsFileTime(&Now);
            Ticks.LowPart = Now.dwLowDateTime;
            Ticks.HighPart = Now.dwHighDateTime;
            m_Deadline.UniversalTime = static_cast<INT64>(Ticks.QuadPart) + static_cast<INT64>(DT_PROVIDER_TIMEOUT) * 10000;
        }

        STDMETHODIMP
        get_FormatId(
            _Out_ HSTRING *Value) override
        {
            return m_Format.CopyTo(Value);
        }

        STDMETHODIMP
        get_Deadline(
            _Out_ wf::DateTime *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = m_Deadline;
            return S_OK;
        }

        STDMETHODIMP
        GetDeferral(
            _Out_ wadt::IDataProviderDeferral **Value) override;

        STDMETHODIMP
        SetData(
            _In_opt_ IInspectable *Value) override
        {
            rt::ComPtr<wadt::IDataPackage> Package;

            if (!Value)
                return DtOriginateArgument(E_POINTER, L"value");
            {
                std::scoped_lock Lock(m_Lock);
                if (m_Completed)
                    return DtOriginate(E_ILLEGAL_STATE_CHANGE, IDS_DT_SET_AFTER_COMPLETE);
                if (m_Returned && !m_Deferral)
                    return DtOriginate(E_ILLEGAL_STATE_CHANGE, IDS_DT_SET_WITHOUT_DEFERRAL);
                Package = m_Package;
            }
            return Package->SetData(m_Format.Get(), Value);
        }

        /* Marks the handler as returned and tells whether it took a deferral */
        bool
        HandlerReturned()
        {
            std::scoped_lock Lock(m_Lock);
            m_Returned = true;
            return m_Deferral && !m_Completed;
        }

        VOID
        Finish()
        {
            std::scoped_lock Lock(m_Lock);
            m_Completed = true;
            if (m_Done)
                SetEvent(m_Done);
        }

        /* Ends the request once the package stops waiting; this also breaks the link with the deferral */
        VOID
        Detach()
        {
            rt::ComPtr<wadt::IDataProviderDeferral> Deferral;
            rt::ComPtr<wadt::IDataPackage> Package;
            {
                std::scoped_lock Lock(m_Lock);
                m_Completed = true;
                m_Done = nullptr;
                Deferral = std::move(m_Deferral);
                Package = std::move(m_Package);
            }
        }

        rt::String m_Format;

    private:
        std::mutex m_Lock;
        rt::ComPtr<wadt::IDataPackage> m_Package;
        rt::ComPtr<wadt::IDataProviderDeferral> m_Deferral;
        wf::DateTime m_Deadline = {};
        HANDLE m_Done;
        bool m_Returned = false;
        bool m_Completed = false;
    };

    class DtDeferral final : public rt::Object<DtDeferral, wadt::IDataProviderDeferral>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.ApplicationModel.DataTransfer.DataProviderDeferral"; }

        explicit DtDeferral(
            _In_ DtRequest *Request) : m_Request(Request)
        {
        }

        STDMETHODIMP
        Complete() override
        {
            m_Request->Finish();
            return S_OK;
        }

    private:
        rt::ComPtr<DtRequest> m_Request;
    };

    /* Every call hands back the same deferral */
    STDMETHODIMP
    DtRequest::GetDeferral(
        _Out_ wadt::IDataProviderDeferral **Value)
    {
        if (!Value)
            return E_POINTER;
        *Value = nullptr;
        std::scoped_lock Lock(m_Lock);
        if (m_Completed)
            return E_ILLEGAL_STATE_CHANGE;
        if (!m_Deferral)
        {
            HRESULT Status = rt::MakeAs<wadt::IDataProviderDeferral>(new (std::nothrow) DtDeferral(this), m_Deferral.Put());
            if (FAILED(Status))
                return Status;
        }
        return m_Deferral.CopyTo(Value);
    }

    /* Format list handed out by EnumFormatEtc */
    class DtFormatEnum final : public IEnumFORMATETC
    {
    public:
        DtFormatEnum(
            _In_ std::shared_ptr<const std::vector<FORMATETC>> List,
            _In_ size_t Position) : m_List(std::move(List)), m_Position(Position)
        {
            rt::ObjectCount.fetch_add(1);
        }

        ~DtFormatEnum()
        {
            rt::ObjectCount.fetch_sub(1);
        }

        STDMETHODIMP
        QueryInterface(
            _In_ REFIID Iid,
            _Out_ void **Object) override
        {
            if (!Object)
                return E_POINTER;
            if (IsEqualIID(Iid, IID_IUnknown) || IsEqualIID(Iid, IID_IEnumFORMATETC))
            {
                *Object = static_cast<IEnumFORMATETC *>(this);
                AddRef();
                return S_OK;
            }
            *Object = nullptr;
            return E_NOINTERFACE;
        }

        STDMETHODIMP_(ULONG) AddRef() override { return ++m_References; }

        STDMETHODIMP_(ULONG)
        Release() override
        {
            const ULONG Remaining = --m_References;
            if (!Remaining)
                delete this;
            return Remaining;
        }

        STDMETHODIMP
        Next(
            _In_ ULONG Count,
            _Out_writes_to_(Count, *Fetched) FORMATETC *Items,
            _Out_opt_ ULONG *Fetched) override
        {
            ULONG Given = 0;

            if (!Items || (Count != 1 && !Fetched))
                return E_INVALIDARG;
            while (Given < Count && m_Position < m_List->size())
                Items[Given++] = (*m_List)[m_Position++];
            if (Fetched)
                *Fetched = Given;
            return Given == Count ? S_OK : S_FALSE;
        }

        STDMETHODIMP
        Skip(
            _In_ ULONG Count) override
        {
            const size_t Left = m_List->size() - m_Position;

            if (Count > Left)
            {
                m_Position = m_List->size();
                return S_FALSE;
            }
            m_Position += Count;
            return S_OK;
        }

        STDMETHODIMP
        Reset() override
        {
            m_Position = 0;
            return S_OK;
        }

        STDMETHODIMP
        Clone(
            _Out_ IEnumFORMATETC **Copy) override
        {
            if (!Copy)
                return E_POINTER;
            *Copy = new (std::nothrow) DtFormatEnum(m_List, m_Position);
            return *Copy ? S_OK : E_OUTOFMEMORY;
        }

    private:
        std::atomic<ULONG> m_References{ 1 };
        std::shared_ptr<const std::vector<FORMATETC>> m_List;
        size_t m_Position;
    };

    class DtPackage final
        : public rt::Object<DtPackage,
                            wadt::IDataPackage,
                            wadt::IDataPackage2,
                            wadt::IDataPackage3,
                            wadt::IDataPackage4,
                            rt::Cloaked<IDataObject>>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.ApplicationModel.DataTransfer.DataPackage"; }

        DtPackage()
            : m_OperationCompleted(rt::EventWrap::GlobalTable),
              m_Destroyed(rt::EventWrap::GlobalTable),
              m_ShareCompleted(rt::EventWrap::GlobalTable),
              m_ShareCanceled(rt::EventWrap::GlobalTable)
        {
        }

        HRESULT
        Initialize()
        {
            HRESULT Status;

            DtInitializeFormats();
            Status = DtCreatePropertySet(m_Properties.Put());
            if (SUCCEEDED(Status))
                Status = DtCreateResourceMap(m_Resources.Put());
            return Status;
        }

        VOID
        FinalRelease()
        {
            m_Destroyed.Invoke(static_cast<wadt::IDataPackage *>(this), static_cast<IInspectable *>(nullptr));
        }

        /* Another data object, usually the OLE clipboard's, that answers formats the package does not hold */
        VOID
        SetInner(
            _In_ IDataObject *Source)
        {
            rt::ComPtr<IAgileReference> Reference;

            std::scoped_lock Lock(m_Lock);
            m_Inner.Reset();
            m_InnerDirect.Reset();
            if (SUCCEEDED(RoGetAgileReference(AGILEREFERENCE_DEFAULT, IID_IDataObject, Source, Reference.Put())))
                m_Inner = std::move(Reference);
            else
                m_InnerDirect = Source;
        }

        rt::ComPtr<IDataObject>
        Inner()
        {
            rt::ComPtr<IAgileReference> Reference;
            rt::ComPtr<IDataObject> Source;
            {
                std::scoped_lock Lock(m_Lock);
                if (m_InnerDirect)
                    return m_InnerDirect;
                Reference = m_Inner;
            }
            if (Reference)
                Reference->Resolve(IID_IDataObject, Source.PutVoid());
            return Source;
        }

        DtEntryPtr
        Find(
            _In_ std::wstring_view Name)
        {
            std::scoped_lock Lock(m_Lock);
            for (const DtEntryPtr &Entry : m_Entries)
            {
                if (DtSameFormat(Entry->Name, Name))
                    return Entry;
            }
            return nullptr;
        }

        /* Puts a new entry in place of the one with the same name, keeping its position */
        HRESULT
        Publish(
            _In_ DtEntryPtr Entry)
        {
            std::scoped_lock Lock(m_Lock);
            for (DtEntryPtr &Existing : m_Entries)
            {
                if (DtSameFormat(Existing->Name, Entry->Name))
                {
                    Existing = std::move(Entry);
                    return S_OK;
                }
            }
            try
            {
                m_Entries.push_back(std::move(Entry));
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            return S_OK;
        }

        static HRESULT
        NewEntry(
            _In_ std::wstring_view Name,
            _In_ DtKind Kind,
            _Out_ DtEntryPtr &Entry)
        {
            try
            {
                Entry = std::make_shared<DtEntry>();
                Entry->Name = Name;
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            Entry->Kind = Kind;
            return S_OK;
        }

        HRESULT
        PutText(
            _In_ PCWSTR Name,
            _In_ DtKind Kind,
            _In_opt_ HSTRING Text)
        {
            DtEntryPtr Entry;
            HRESULT Status = NewEntry(Name, Kind, Entry);

            if (SUCCEEDED(Status))
                Status = DtStoreText(*Entry, Text);
            if (SUCCEEDED(Status))
                Status = Publish(std::move(Entry));
            return Status;
        }

        HRESULT
        PutValue(
            _In_ std::wstring_view Name,
            _In_ IInspectable *Value)
        {
            DtEntryPtr Entry;
            HRESULT Status = NewEntry(Name, DtKindForName(Name, false), Entry);

            if (FAILED(Status))
                return Status;

            /* An existing format loses its data and handler even when the new value is refused */
            Status = DtStoreValue(*Entry, Value);
            if (SUCCEEDED(Status))
                return Publish(std::move(Entry));
            if (Find(Name))
            {
                DtEntryPtr Empty;
                if (SUCCEEDED(NewEntry(Name, Entry->Kind, Empty)))
                    Publish(std::move(Empty));
            }
            return Status;
        }

        /*
         * Runs the delay rendering handler of a format that has one. When the handler takes a deferral the
         * package waits for it, still dispatching calls and messages, up to the request deadline.
         */
        HRESULT
        RunProvider(
            _In_ std::wstring_view Name)
        {
            DtEntryPtr Entry = Find(Name);
            rt::ComPtr<wadt::IDataProviderHandler> Handler;
            rt::ComPtr<DtRequest> Request;
            HANDLE Done;
            HRESULT Status;

            if (!Entry || !Entry->Provider)
                return S_OK;
            Status = Entry->Provider->Resolve(__uuidof(wadt::IDataProviderHandler), Handler.PutVoid());
            if (FAILED(Status))
                return Status;
            Done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            if (!Done)
                return HRESULT_FROM_WIN32(GetLastError());
            Request = rt::Make<DtRequest>(static_cast<wadt::IDataPackage *>(this), Done);
            Status = Request ? Request->m_Format.Set(Entry->Name) : E_OUTOFMEMORY;
            if (SUCCEEDED(Status))
            {
                bool Deferred;

                Status = Handler->Invoke(Request.Get());
                Deferred = Request->HandlerReturned();

                /* Only a handler that took a deferral is waited for and then checked for data */
                if (SUCCEEDED(Status) && Deferred)
                {
                    DWORD Index = 0;

                    Status = CoWaitForMultipleHandles(0, DT_PROVIDER_TIMEOUT, 1, &Done, &Index);
                    if (Status == RPC_E_NO_SYNC || Status == CO_E_NOTINITIALIZED)
                        Status = WaitForSingleObject(Done, DT_PROVIDER_TIMEOUT) == WAIT_OBJECT_0 ? S_OK : RPC_S_CALLPENDING;
                    if (Status == RPC_S_CALLPENDING)
                    {
                        Status = RPC_E_CALL_CANCELED;
                    }
                    else if (SUCCEEDED(Status))
                    {
                        Entry = Find(Name);
                        Status = (Entry && Entry->HasData()) ? S_OK : HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
                    }
                }
                Request->Detach();
            }
            CloseHandle(Done);
            if (Status == RPC_E_CALL_CANCELED)
                return DtOriginate(Status, IDS_DT_PROVIDER_TIMEOUT);
            if (Status == HRESULT_FROM_WIN32(ERROR_NOT_FOUND))
                return DtOriginate(Status, IDS_DT_PROVIDER_NO_DATA);
            return Status;
        }

        /* The data of a format the package holds, after its handler ran */
        HRESULT
        Fetch(
            _In_ std::wstring_view Name,
            _Out_ DtEntryPtr &Entry)
        {
            const HRESULT Status = RunProvider(Name);

            if (FAILED(Status))
                return Status;
            Entry = Find(Name);
            if (!Entry || !Entry->HasData())
                return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
            return S_OK;
        }

        /*
         * Checks a format is there before an asynchronous read starts. A format only the inner data object
         * has is read here, in the caller's apartment, which owns that object.
         */
        HRESULT
        Prepare(
            _In_ std::wstring_view Name,
            _Out_ DtEntryPtr &Foreign)
        {
            rt::ComPtr<IDataObject> Source;
            HRESULT Status;

            Foreign.reset();
            {
                const rt::StringReference FormatId(Name);
                Status = ContainsFormat(FormatId.Get());
            }
            if (FAILED(Status))
                return DtOriginate(Status, IDS_DT_NO_FORMAT);
            if (Find(Name))
                return S_OK;
            Source = Inner();
            if (!Source)
                return DV_E_CLIPFORMAT;
            try
            {
                Foreign = std::make_shared<DtEntry>();
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            Status = DtReadForeign(Source.Get(), Name, *Foreign);
            if (FAILED(Status))
                Foreign.reset();
            return Status;
        }

        HRESULT
        ContainsFormat(
            _In_opt_ HSTRING FormatId)
        {
            rt::ComPtr<IDataObject> Source;
            FORMATETC Found;
            CLIPFORMAT Format;
            BOOL Embedded = FALSE;
            HRESULT Status;

            if (!FormatId)
                return E_POINTER;
            if (Find(rt::View(FormatId)))
                return S_OK;
            Source = Inner();
            if (!Source)
                return DV_E_CLIPFORMAT;
            WindowsStringHasEmbeddedNull(FormatId, &Embedded);
            if (Embedded)
                return DV_E_CLIPFORMAT;
            Status = DtFormatIdForName(rt::View(FormatId), &Format);
            if (SUCCEEDED(Status))
                Status = DtFindFormatEtc(false, Source.Get(), Format, &Found);
            return Status;
        }

        HRESULT
        FormatNames(
            _Out_ std::vector<std::wstring> &Names)
        {
            rt::ComPtr<IDataObject> Source = Inner();
            std::vector<DtEntryPtr> Entries;

            Names.clear();
            if (Source)
                DtForeignFormatNames(Source.Get(), Names);
            {
                std::scoped_lock Lock(m_Lock);
                try
                {
                    Entries = m_Entries;
                }
                catch (...)
                {
                    return E_OUTOFMEMORY;
                }
            }
            for (const DtEntryPtr &Entry : Entries)
            {
                bool Known = false;
                for (const std::wstring &Name : Names)
                    Known = Known || DtSameFormat(Name, Entry->Name);
                if (Known)
                    continue;
                try
                {
                    Names.push_back(Entry->Name);
                }
                catch (...)
                {
                    return E_OUTOFMEMORY;
                }
            }
            return S_OK;
        }

        VOID
        SetAccepted(
            _In_opt_ HSTRING FormatId)
        {
            std::scoped_lock Lock(m_Lock);
            m_Accepted.Duplicate(FormatId);
        }

        VOID
        RaiseCompleted(
            _In_ DWORD Operation)
        {
            rt::ComPtr<DtOperationArgs> Args = rt::Make<DtOperationArgs>();

            if (!Args)
                return;
            Args->m_Operation = static_cast<wadt::DataPackageOperation>(Operation);
            {
                std::scoped_lock Lock(m_Lock);
                Args->m_Accepted.Duplicate(m_Accepted.Get());
            }
            m_OperationCompleted.Invoke(static_cast<wadt::IDataPackage *>(this), static_cast<wadt::IOperationCompletedEventArgs *>(Args.Get()));
        }

        /* Looks up the format a FORMATETC asks for; a file drop is served from the item list */
        DtEntryPtr
        EntryForFormat(
            _In_ CLIPFORMAT Format)
        {
            std::wstring Name;
            DtEntryPtr Entry;

            if (SUCCEEDED(DtNameForFormatId(Format, Name)))
                Entry = Find(Name);
            if (!Entry && Format == CF_HDROP)
                Entry = Find(DT_NAME_STORAGEITEMS);
            if (Entry && (Entry->Kind == DtKind::Unsupported))
                Entry.reset();
            return Entry;
        }

        static HRESULT
        CheckFormatEtc(
            _In_ const FORMATETC *Request,
            _In_ const DtEntry &Entry)
        {
            if (Request->dwAspect != DVASPECT_CONTENT)
                return DtOriginate(DV_E_DVASPECT, IDS_DT_BAD_FORMATETC);
            if (Request->lindex != -1)
                return DtOriginate(DV_E_LINDEX, IDS_DT_BAD_FORMATETC);
            if (Request->ptd)
                return DtOriginate(DV_E_DVTARGETDEVICE, IDS_DT_BAD_FORMATETC);
            if (!(Request->tymed & DtMediumForKind(Entry.Kind)))
                return DtOriginate(DV_E_TYMED, IDS_DT_BAD_FORMATETC);
            return S_OK;
        }

        /* IDataPackage */
        STDMETHODIMP GetView(_Out_ wadt::IDataPackageView **View) override;

        STDMETHODIMP
        get_Properties(
            _Out_ wadt::IDataPackagePropertySet **Value) override
        {
            return m_Properties.CopyTo(Value);
        }

        STDMETHODIMP
        get_RequestedOperation(
            _Out_ wadt::DataPackageOperation *Value) override
        {
            DtEntryPtr Entry;

            if (!Value)
                return E_POINTER;
            Entry = Find(L"Preferred DropEffect");
            if (Entry && Entry->Memory)
            {
                *Value = static_cast<wadt::DataPackageOperation>(DtGlobalDword(Entry->Memory));
                return S_OK;
            }
            std::scoped_lock Lock(m_Lock);
            *Value = m_Requested;
            return S_OK;
        }

        /* The operation also goes out as the Preferred DropEffect format, as the shell expects */
        STDMETHODIMP
        put_RequestedOperation(
            _In_ wadt::DataPackageOperation Value) override
        {
            FORMATETC Request = { DtClipPreferredEffect, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
            STGMEDIUM Medium = {};
            HRESULT Status;

            Medium.tymed = TYMED_HGLOBAL;
            Status = DtDwordGlobal(static_cast<DWORD>(Value), &Medium.hGlobal);
            if (SUCCEEDED(Status))
            {
                Status = SetData(&Request, &Medium, TRUE);
                if (FAILED(Status))
                    GlobalFree(Medium.hGlobal);
            }
            std::scoped_lock Lock(m_Lock);
            m_Requested = Value;
            return Status;
        }

        STDMETHODIMP
        add_OperationCompleted(
            _In_ DtCompletedHandler *Handler,
            _Out_ EventRegistrationToken *Token) override
        {
            return m_OperationCompleted.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_OperationCompleted(
            _In_ EventRegistrationToken Token) override
        {
            return m_OperationCompleted.Remove(Token);
        }

        STDMETHODIMP
        add_Destroyed(
            _In_ DtDestroyedHandler *Handler,
            _Out_ EventRegistrationToken *Token) override
        {
            return m_Destroyed.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_Destroyed(
            _In_ EventRegistrationToken Token) override
        {
            return m_Destroyed.Remove(Token);
        }

        STDMETHODIMP
        SetData(
            _In_opt_ HSTRING FormatId,
            _In_opt_ IInspectable *Value) override
        {
            if (!FormatId || !Value)
                return E_POINTER;
            return PutValue(rt::View(FormatId), Value);
        }

        STDMETHODIMP
        SetDataProvider(
            _In_opt_ HSTRING FormatId,
            _In_opt_ wadt::IDataProviderHandler *Provider) override
        {
            DtEntryPtr Entry;
            HRESULT Status;

            if (!FormatId || !Provider)
                return E_POINTER;
            Status = NewEntry(rt::View(FormatId), DtKindForName(rt::View(FormatId), false), Entry);
            if (SUCCEEDED(Status))
                Status = DtAgile(Provider, Entry->Provider);
            if (SUCCEEDED(Status))
                Status = Publish(std::move(Entry));
            return Status;
        }

        STDMETHODIMP
        SetText(
            _In_opt_ HSTRING Value) override
        {
            return PutText(DT_NAME_TEXT, DtKind::UnicodeText, Value);
        }

        STDMETHODIMP
        SetUri(
            _In_opt_ wf::IUriRuntimeClass *Value) override
        {
            if (!Value)
                return DtOriginateArgument(E_POINTER, L"value");
            return PutValue(DT_NAME_WEBLINK, Value);
        }

        STDMETHODIMP
        SetHtmlFormat(
            _In_opt_ HSTRING Value) override
        {
            return PutText(DT_NAME_HTML, DtKind::Html, Value);
        }

        STDMETHODIMP
        get_ResourceMap(
            _Out_ DtResourceMap **Value) override
        {
            return m_Resources.CopyTo(Value);
        }

        STDMETHODIMP
        SetRtf(
            _In_opt_ HSTRING Value) override
        {
            return PutText(DT_NAME_RTF, DtKind::Utf8Text, Value);
        }

        STDMETHODIMP
        SetBitmap(
            _In_opt_ wss::IRandomAccessStreamReference *Value) override
        {
            if (!Value)
                return E_POINTER;
            return PutValue(DT_NAME_BITMAP, Value);
        }

        STDMETHODIMP
        SetStorageItemsReadOnly(
            _In_opt_ wfc::IIterable<ws::IStorageItem *> *Value) override
        {
            return SetStorageItems(Value, TRUE);
        }

        STDMETHODIMP
        SetStorageItems(
            _In_opt_ wfc::IIterable<ws::IStorageItem *> *Value,
            _In_ boolean ReadOnly) override
        {
            DtEntryPtr Entry;
            HRESULT Status;

            UNREFERENCED_PARAMETER(ReadOnly);
            if (!Value)
                return E_INVALIDARG;
            Status = NewEntry(DT_NAME_STORAGEITEMS, DtKind::StorageItems, Entry);
            if (SUCCEEDED(Status))
                Status = DtStoreStorageItems(*Entry, Value);
            if (SUCCEEDED(Status))
                Status = Publish(std::move(Entry));
            return Status;
        }

        /* IDataPackage2 */
        STDMETHODIMP
        SetApplicationLink(
            _In_opt_ wf::IUriRuntimeClass *Value) override
        {
            if (!Value)
                return DtOriginateArgument(E_POINTER, L"value");
            return PutValue(DT_NAME_APPLINK, Value);
        }

        STDMETHODIMP
        SetWebLink(
            _In_opt_ wf::IUriRuntimeClass *Value) override
        {
            if (!Value)
                return DtOriginateArgument(E_POINTER, L"value");
            return PutValue(DT_NAME_WEBLINK, Value);
        }

        /* IDataPackage3 and 4; the share UI that raises these is not part of this module */
        STDMETHODIMP
        add_ShareCompleted(
            _In_ DtShareHandler *Handler,
            _Out_ EventRegistrationToken *Token) override
        {
            return m_ShareCompleted.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_ShareCompleted(
            _In_ EventRegistrationToken Token) override
        {
            return m_ShareCompleted.Remove(Token);
        }

        STDMETHODIMP
        add_ShareCanceled(
            _In_ DtDestroyedHandler *Handler,
            _Out_ EventRegistrationToken *Token) override
        {
            return m_ShareCanceled.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_ShareCanceled(
            _In_ EventRegistrationToken Token) override
        {
            return m_ShareCanceled.Remove(Token);
        }

        /* IDataObject */
        STDMETHODIMP
        GetData(
            _In_ FORMATETC *Request,
            _Out_ STGMEDIUM *Medium) override
        {
            DtEntryPtr Entry;
            HRESULT Status;

            if (!Request || !Medium)
                return E_INVALIDARG;
            ZeroMemory(Medium, sizeof(*Medium));
            Entry = EntryForFormat(Request->cfFormat);
            Status = Entry ? CheckFormatEtc(Request, *Entry) : DV_E_CLIPFORMAT;

            /* The medium is the one asked for, which has to be exactly the format's own */
            if (SUCCEEDED(Status))
            {
                Medium->tymed = Request->tymed;
                if (Medium->tymed != DtMediumForKind(Entry->Kind))
                    Status = DV_E_TYMED;
            }
            if (SUCCEEDED(Status) && Entry->Provider)
            {
                const std::wstring Name = Entry->Name;
                Status = Fetch(Name, Entry);
            }
            if (SUCCEEDED(Status))
                Status = DtRender(*Entry, Request->cfFormat, Medium);
            if (SUCCEEDED(Status))
            {
                if (Medium->tymed == TYMED_ISTREAM && Medium->pstm)
                {
                    LARGE_INTEGER End = {};
                    Medium->pstm->Seek(End, STREAM_SEEK_END, nullptr);
                }
                return S_OK;
            }

            /* Whatever the package cannot give is asked of the inner data object */
            ZeroMemory(Medium, sizeof(*Medium));
            {
                rt::ComPtr<IDataObject> Source = Inner();
                if (Source)
                    Status = Source->GetData(Request, Medium);
            }
            return Status;
        }

        STDMETHODIMP
        GetDataHere(
            _In_ FORMATETC *Request,
            _Inout_ STGMEDIUM *Medium) override
        {
            UNREFERENCED_PARAMETER(Request);
            UNREFERENCED_PARAMETER(Medium);
            return E_NOTIMPL;
        }

        STDMETHODIMP
        QueryGetData(
            _In_opt_ FORMATETC *Request) override
        {
            DtEntryPtr Entry;

            if (!Request)
                return E_INVALIDARG;
            Entry = EntryForFormat(Request->cfFormat);
            if (!Entry)
            {
                rt::ComPtr<IDataObject> Source = Inner();
                return Source ? Source->QueryGetData(Request) : DV_E_CLIPFORMAT;
            }
            return CheckFormatEtc(Request, *Entry);
        }

        STDMETHODIMP
        GetCanonicalFormatEtc(
            _In_opt_ FORMATETC *Request,
            _Out_ FORMATETC *Result) override
        {
            if (!Request || !Result)
                return E_INVALIDARG;
            *Result = *Request;
            Result->ptd = nullptr;
            return DATA_S_SAMEFORMATETC;
        }

        STDMETHODIMP
        SetData(
            _In_ FORMATETC *Request,
            _In_ STGMEDIUM *Medium,
            _In_ BOOL Release) override
        {
            rt::ComPtr<IDataObject> Source;
            std::wstring Name;
            DtEntryPtr Entry;
            HRESULT Status;

            if (!Request || !Medium)
                return E_INVALIDARG;
            Source = Inner();
            if (Source)
            {
                Status = Source->SetData(Request, Medium, Release);
                if (Request->cfFormat == DtClipPasteSucceeded)
                    return S_OK;
                if (SUCCEEDED(Status) || Request->cfFormat != DtClipPreferredEffect)
                    return Status;
            }
            if (!Release || Medium->tymed != TYMED_HGLOBAL)
                return E_NOTIMPL;

            if (Request->cfFormat == DtClipPasteSucceeded && Request->tymed == TYMED_HGLOBAL)
                RaiseCompleted(DtGlobalDword(Medium->hGlobal));

            /* Keep the memory as the format of the same name */
            Status = DtNameForFormatId(Request->cfFormat, Name);
            if (SUCCEEDED(Status))
            {
                DtKind Kind = DtKindForName(Name, false);
                if (DtMediumForKind(Kind) != TYMED_HGLOBAL || Kind == DtKind::StorageItems)
                    Kind = DtKind::Memory;
                Status = NewEntry(Name, Kind, Entry);
            }
            if (FAILED(Status))
                return Status;
            if (Medium->pUnkForRelease)
            {
                Entry->Memory = OleDuplicateData(Medium->hGlobal, Request->cfFormat, GMEM_MOVEABLE);
                if (!Entry->Memory)
                    return E_OUTOFMEMORY;
                ReleaseStgMedium(Medium);
            }
            else
            {
                Entry->Memory = Medium->hGlobal;
            }
            return Publish(std::move(Entry));
        }

        STDMETHODIMP
        EnumFormatEtc(
            _In_ DWORD Direction,
            _Out_ IEnumFORMATETC **Enum) override
        {
            std::shared_ptr<std::vector<FORMATETC>> List;
            std::vector<DtEntryPtr> Entries;

            if (!Enum)
                return E_INVALIDARG;
            *Enum = nullptr;
            if (Direction != DATADIR_GET)
                return E_NOTIMPL;
            try
            {
                List = std::make_shared<std::vector<FORMATETC>>();
                {
                    std::scoped_lock Lock(m_Lock);
                    Entries = m_Entries;
                }
                for (const DtEntryPtr &Entry : Entries)
                {
                    FORMATETC Item = { 0, nullptr, DVASPECT_CONTENT, -1, DtMediumForKind(Entry->Kind) };

                    if (Entry->Kind == DtKind::Unsupported || FAILED(DtFormatIdForName(Entry->Name, &Item.cfFormat)))
                        continue;
                    List->push_back(Item);
                    if (Entry->Kind == DtKind::StorageItems)
                    {
                        Item.cfFormat = CF_HDROP;
                        Item.tymed = TYMED_HGLOBAL;
                        List->push_back(Item);
                    }
                }
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            *Enum = new (std::nothrow) DtFormatEnum(std::move(List), 0);
            return *Enum ? S_OK : E_OUTOFMEMORY;
        }

        STDMETHODIMP
        DAdvise(
            _In_ FORMATETC *Request,
            _In_ DWORD Flags,
            _In_opt_ IAdviseSink *Sink,
            _Out_ DWORD *Connection) override
        {
            UNREFERENCED_PARAMETER(Request);
            UNREFERENCED_PARAMETER(Flags);
            UNREFERENCED_PARAMETER(Sink);
            UNREFERENCED_PARAMETER(Connection);
            return OLE_E_ADVISENOTSUPPORTED;
        }

        STDMETHODIMP
        DUnadvise(
            _In_ DWORD Connection) override
        {
            UNREFERENCED_PARAMETER(Connection);
            return OLE_E_ADVISENOTSUPPORTED;
        }

        STDMETHODIMP
        EnumDAdvise(
            _Out_ IEnumSTATDATA **Enum) override
        {
            UNREFERENCED_PARAMETER(Enum);
            return OLE_E_ADVISENOTSUPPORTED;
        }

        rt::ComPtr<DtResourceMap> m_Resources;

    private:
        std::mutex m_Lock;
        std::vector<DtEntryPtr> m_Entries;
        rt::ComPtr<IAgileReference> m_Inner;
        rt::ComPtr<IDataObject> m_InnerDirect;
        rt::ComPtr<wadt::IDataPackagePropertySet> m_Properties;
        rt::String m_Accepted;
        wadt::DataPackageOperation m_Requested = wadt::DataPackageOperation_None;
        rt::EventSource<DtCompletedHandler> m_OperationCompleted;
        rt::EventSource<DtDestroyedHandler> m_Destroyed;
        rt::EventSource<DtShareHandler> m_ShareCompleted;
        rt::EventSource<DtDestroyedHandler> m_ShareCanceled;
    };

    using DtObjectOperation = rt::AsyncOperation<wf::IAsyncOperation<IInspectable *>>;
    using DtUriOperation = rt::AsyncOperation<wf::IAsyncOperation<wf::Uri *>>;
    using DtBitmapOperation = rt::AsyncOperation<wf::IAsyncOperation<wss::RandomAccessStreamReference *>>;
    using DtItemsOperation = rt::AsyncOperation<wf::IAsyncOperation<DtStorageItems *>>;
    using DtResourcesOperation = rt::AsyncOperation<wf::IAsyncOperation<DtResourceMapView *>>;
    using DtAccessOperation = rt::AsyncOperation<wf::IAsyncOperation<wsed::ProtectionPolicyEvaluationResult>>;

    class DtView final
        : public rt::Object<DtView,
                            wadt::IDataPackageView,
                            wadt::IDataPackageView2,
                            wadt::IDataPackageView3,
                            wadt::IDataPackageView4,
                            rt::Cloaked<IDataObject>>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.ApplicationModel.DataTransfer.DataPackageView"; }

        explicit DtView(
            _In_ DtPackage *Package) : m_Package(Package)
        {
        }

        /* Starts an asynchronous read of a format; Convert turns the entry into the operation's result */
        template <class Operation, class Interface, class Convert>
        HRESULT
        Start(
            _In_ std::wstring_view Name,
            _Out_ Interface **Result,
            _In_ Convert Make)
        {
            rt::ComPtr<Operation> Pending;
            DtEntryPtr Foreign;
            std::wstring Format;
            HRESULT Status;

            if (!Result)
                return E_POINTER;
            *Result = nullptr;
            Status = m_Package->Prepare(Name, Foreign);
            if (FAILED(Status))
                return Status;
            Pending = rt::Make<Operation>();
            if (!Pending)
                return E_OUTOFMEMORY;
            try
            {
                Format = Name;
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            Status = DtQueue([Package = m_Package, Pending, Format = std::move(Format), Foreign, Make]() mutable {
                DtEntryPtr Entry = Foreign;
                HRESULT Read = Entry ? S_OK : Package->Fetch(Format, Entry);

                if (SUCCEEDED(Read))
                    Read = Make(*Entry, Pending.Get());
                if (FAILED(Read))
                    Pending->Fail(Read);
            });
            if (FAILED(Status))
                return Status;
            *Result = Pending.Detach();
            return S_OK;
        }

        template <class Operation, class Interface, class Wanted>
        HRESULT
        StartObject(
            _In_ std::wstring_view Name,
            _Out_ Interface **Result)
        {
            return Start<Operation>(Name, Result, [](const DtEntry &Entry, Operation *Pending) -> HRESULT {
                rt::ComPtr<IInspectable> Value;
                rt::ComPtr<Wanted> Typed;
                HRESULT Status = DtReadValue(Entry, Value.Put());

                if (SUCCEEDED(Status) && Value)
                    Status = Value.As(Typed);
                if (SUCCEEDED(Status))
                    Pending->Complete(Typed.Get());
                return Status;
            });
        }

        HRESULT
        StartText(
            _In_ std::wstring_view Name,
            _Out_ wf::IAsyncOperation<HSTRING> **Result)
        {
            rt::ComPtr<wf::IAsyncOperation<HSTRING>> Pending;
            DtEntryPtr Foreign;
            std::wstring Format;
            HRESULT Status;

            if (!Result)
                return E_POINTER;
            *Result = nullptr;
            Status = m_Package->Prepare(Name, Foreign);
            if (SUCCEEDED(Status))
                Status = DtCreateTextOperation(Pending.Put());
            if (FAILED(Status))
                return Status;
            try
            {
                Format = Name;
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            Status = DtQueue([Package = m_Package, Pending, Format = std::move(Format), Foreign]() mutable {
                DtEntryPtr Entry = Foreign;
                rt::String Text;
                HRESULT Read = Entry ? S_OK : Package->Fetch(Format, Entry);

                if (SUCCEEDED(Read))
                    Read = DtReadText(*Entry, Text.Put());
                DtFinishTextOperation(Pending.Get(), Read, Text.Get());
            });
            if (FAILED(Status))
                return Status;
            *Result = Pending.Detach();
            return S_OK;
        }

        /* IDataPackageView */
        STDMETHODIMP
        get_Properties(
            _Out_ wadt::IDataPackagePropertySetView **Value) override
        {
            rt::ComPtr<wadt::IDataPackagePropertySet> Set;
            HRESULT Status;

            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            Status = m_Package->get_Properties(Set.Put());
            if (SUCCEEDED(Status))
                Status = DtCreatePropertySetView(Set.Get(), Value);
            return Status;
        }

        STDMETHODIMP
        get_RequestedOperation(
            _Out_ wadt::DataPackageOperation *Value) override
        {
            return m_Package->get_RequestedOperation(Value);
        }

        /* The source learns the result through the Paste Succeeded format */
        STDMETHODIMP
        ReportOperationCompleted(
            _In_ wadt::DataPackageOperation Value) override
        {
            FORMATETC Request = { DtClipPasteSucceeded, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
            STGMEDIUM Medium = {};
            HRESULT Status;

            Medium.tymed = TYMED_HGLOBAL;
            Status = DtDwordGlobal(static_cast<DWORD>(Value), &Medium.hGlobal);
            if (FAILED(Status))
                return Status;
            Status = m_Package->SetData(&Request, &Medium, TRUE);
            if (FAILED(Status))
                GlobalFree(Medium.hGlobal);
            return Status;
        }

        STDMETHODIMP
        get_AvailableFormats(
            _Out_ wfc::IVectorView<HSTRING> **Value) override
        {
            rt::ComPtr<wfc::IVector<HSTRING>> List;
            std::vector<std::wstring> Names;
            HRESULT Status;

            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            Status = m_Package->FormatNames(Names);
            if (SUCCEEDED(Status))
                Status = DtCreateStringVector(std::move(Names), List.Put());
            if (SUCCEEDED(Status))
                Status = List->GetView(Value);
            return Status;
        }

        STDMETHODIMP
        Contains(
            _In_opt_ HSTRING FormatId,
            _Out_ boolean *Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = SUCCEEDED(m_Package->ContainsFormat(FormatId));
            return S_OK;
        }

        STDMETHODIMP
        GetDataAsync(
            _In_opt_ HSTRING FormatId,
            _Out_ wf::IAsyncOperation<IInspectable *> **Operation) override
        {
            if (!FormatId)
                return E_POINTER;
            return StartObject<DtObjectOperation, wf::IAsyncOperation<IInspectable *>, IInspectable>(rt::View(FormatId), Operation);
        }

        STDMETHODIMP
        GetTextAsync(
            _Out_ wf::IAsyncOperation<HSTRING> **Operation) override
        {
            return StartText(DT_NAME_TEXT, Operation);
        }

        STDMETHODIMP
        GetCustomTextAsync(
            _In_opt_ HSTRING FormatId,
            _Out_ wf::IAsyncOperation<HSTRING> **Operation) override
        {
            if (!FormatId)
                return E_POINTER;
            if (rt::HasEmbeddedNull(FormatId))
                return E_INVALIDARG;
            return StartText(rt::View(FormatId), Operation);
        }

        STDMETHODIMP
        GetUriAsync(
            _Out_ wf::IAsyncOperation<wf::Uri *> **Operation) override
        {
            return StartObject<DtUriOperation, wf::IAsyncOperation<wf::Uri *>, wf::IUriRuntimeClass>(DT_NAME_WEBLINK, Operation);
        }

        STDMETHODIMP
        GetHtmlFormatAsync(
            _Out_ wf::IAsyncOperation<HSTRING> **Operation) override
        {
            return StartText(DT_NAME_HTML, Operation);
        }

        STDMETHODIMP
        GetResourceMapAsync(
            _Out_ wf::IAsyncOperation<DtResourceMapView *> **Operation) override
        {
            rt::ComPtr<DtResourcesOperation> Pending;
            rt::ComPtr<DtResourceMapView> View;
            HRESULT Status;

            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;
            Pending = rt::Make<DtResourcesOperation>();
            if (!Pending)
                return E_OUTOFMEMORY;
            Status = m_Package->m_Resources->GetView(View.Put());
            if (FAILED(Status))
                return Status;
            Pending->Complete(View.Get());
            *Operation = Pending.Detach();
            return S_OK;
        }

        STDMETHODIMP
        GetRtfAsync(
            _Out_ wf::IAsyncOperation<HSTRING> **Operation) override
        {
            return StartText(DT_NAME_RTF, Operation);
        }

        STDMETHODIMP
        GetBitmapAsync(
            _Out_ wf::IAsyncOperation<wss::RandomAccessStreamReference *> **Operation) override
        {
            return StartObject<DtBitmapOperation, wf::IAsyncOperation<wss::RandomAccessStreamReference *>, wss::IRandomAccessStreamReference>(
                DT_NAME_BITMAP,
                Operation);
        }

        STDMETHODIMP
        GetStorageItemsAsync(
            _Out_ wf::IAsyncOperation<DtStorageItems *> **Operation) override
        {
            return StartObject<DtItemsOperation, wf::IAsyncOperation<DtStorageItems *>, DtStorageItems>(DT_NAME_STORAGEITEMS, Operation);
        }

        /* IDataPackageView2 */
        STDMETHODIMP
        GetApplicationLinkAsync(
            _Out_ wf::IAsyncOperation<wf::Uri *> **Operation) override
        {
            return StartObject<DtUriOperation, wf::IAsyncOperation<wf::Uri *>, wf::IUriRuntimeClass>(DT_NAME_APPLINK, Operation);
        }

        STDMETHODIMP
        GetWebLinkAsync(
            _Out_ wf::IAsyncOperation<wf::Uri *> **Operation) override
        {
            return StartObject<DtUriOperation, wf::IAsyncOperation<wf::Uri *>, wf::IUriRuntimeClass>(DT_NAME_WEBLINK, Operation);
        }

        /* IDataPackageView3; there is no enterprise data protection, so access is always allowed */
        STDMETHODIMP
        RequestAccessAsync(
            _Out_ wf::IAsyncOperation<wsed::ProtectionPolicyEvaluationResult> **Operation) override
        {
            rt::ComPtr<DtAccessOperation> Pending;

            if (!Operation)
                return E_POINTER;
            *Operation = nullptr;
            Pending = rt::Make<DtAccessOperation>();
            if (!Pending)
                return E_OUTOFMEMORY;
            Pending->Complete(wsed::ProtectionPolicyEvaluationResult_Allowed);
            *Operation = Pending.Detach();
            return S_OK;
        }

        STDMETHODIMP
        RequestAccessWithEnterpriseIdAsync(
            _In_opt_ HSTRING EnterpriseId,
            _Out_ wf::IAsyncOperation<wsed::ProtectionPolicyEvaluationResult> **Operation) override
        {
            UNREFERENCED_PARAMETER(EnterpriseId);
            return RequestAccessAsync(Operation);
        }

        STDMETHODIMP
        UnlockAndAssumeEnterpriseIdentity(
            _Out_ wsed::ProtectionPolicyEvaluationResult *Result) override
        {
            if (!Result)
                return E_POINTER;
            *Result = wsed::ProtectionPolicyEvaluationResult_Allowed;
            return S_OK;
        }

        /* IDataPackageView4 */
        STDMETHODIMP
        SetAcceptedFormatId(
            _In_opt_ HSTRING FormatId) override
        {
            m_Package->SetAccepted(FormatId);
            return S_OK;
        }

        /* IDataObject, answered by the package */
        STDMETHODIMP
        GetData(
            _In_ FORMATETC *Request,
            _Out_ STGMEDIUM *Medium) override
        {
            return m_Package->GetData(Request, Medium);
        }

        STDMETHODIMP
        GetDataHere(
            _In_ FORMATETC *Request,
            _Inout_ STGMEDIUM *Medium) override
        {
            return m_Package->GetDataHere(Request, Medium);
        }

        STDMETHODIMP
        QueryGetData(
            _In_opt_ FORMATETC *Request) override
        {
            return m_Package->QueryGetData(Request);
        }

        STDMETHODIMP
        GetCanonicalFormatEtc(
            _In_opt_ FORMATETC *Request,
            _Out_ FORMATETC *Result) override
        {
            return m_Package->GetCanonicalFormatEtc(Request, Result);
        }

        STDMETHODIMP
        SetData(
            _In_ FORMATETC *Request,
            _In_ STGMEDIUM *Medium,
            _In_ BOOL Release) override
        {
            return m_Package->SetData(Request, Medium, Release);
        }

        STDMETHODIMP
        EnumFormatEtc(
            _In_ DWORD Direction,
            _Out_ IEnumFORMATETC **Enum) override
        {
            return m_Package->EnumFormatEtc(Direction, Enum);
        }

        STDMETHODIMP
        DAdvise(
            _In_ FORMATETC *Request,
            _In_ DWORD Flags,
            _In_opt_ IAdviseSink *Sink,
            _Out_ DWORD *Connection) override
        {
            return m_Package->DAdvise(Request, Flags, Sink, Connection);
        }

        STDMETHODIMP
        DUnadvise(
            _In_ DWORD Connection) override
        {
            return m_Package->DUnadvise(Connection);
        }

        STDMETHODIMP
        EnumDAdvise(
            _Out_ IEnumSTATDATA **Enum) override
        {
            return m_Package->EnumDAdvise(Enum);
        }

    private:
        rt::ComPtr<DtPackage> m_Package;
    };

    STDMETHODIMP
    DtPackage::GetView(
        _Out_ wadt::IDataPackageView **View)
    {
        return rt::MakeAs<wadt::IDataPackageView>(new (std::nothrow) DtView(this), View);
    }

    class DtPackageFactory final : public rt::ActivationFactory<DtPackageFactory>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.ApplicationModel.DataTransfer.DataPackage"; }

        STDMETHODIMP
        ActivateInstance(
            _Out_ IInspectable **Instance) override
        {
            rt::ComPtr<wadt::IDataPackage> Package;
            HRESULT Status;

            if (!Instance)
                return E_POINTER;
            *Instance = nullptr;
            Status = DtCreatePackage(Package.Put());
            if (SUCCEEDED(Status))
                *Instance = Package.Detach();
            return Status;
        }
    };
}

HRESULT
DtCreatePackage(
    _COM_Outptr_ wadt::IDataPackage **Package)
{
    rt::ComPtr<DtPackage> Made = rt::Make<DtPackage>();
    HRESULT Status;

    *Package = nullptr;
    if (!Made)
        return E_OUTOFMEMORY;
    Status = Made->Initialize();
    if (FAILED(Status))
        return Status;
    *Package = Made.Detach();
    return S_OK;
}

HRESULT
DtWrapDataObject(
    _In_ wadt::IDataPackage *Package,
    _In_ IDataObject *Source)
{
    static_cast<DtPackage *>(Package)->SetInner(Source);
    return S_OK;
}

HRESULT
DtCreatePackageFactory(
    _COM_Outptr_ IActivationFactory **Factory)
{
    return rt::CreateFactory<DtPackageFactory>(Factory);
}
