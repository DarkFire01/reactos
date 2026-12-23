/*
 * PROJECT:     ReactOS Application Model Core
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Per-window service registry kept in a named section next to the window
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "viewabi.hpp"
#include <commctrl.h>
#include <sddl.h>
#include <strsafe.h>

extern "C" BOOLEAN NTAPI RtlIsMultiSessionSku(VOID);

/*
 * A window's services live in a section named after its process and handle: a chain of records, each a
 * header and a marshaled object, ended by an empty record. Each record holds a section handle open.
 */

/* Who registered a record; names the section and tells a lifetime manager which window it was */
struct __declspec(uuid("94403615-d8f6-4e76-a2e8-347e4d38318f")) __declspec(novtable) IWsOwner : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE GetSectionName(PWSTR *Name) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPackageFamily(PWSTR *Name) = 0;
};

/* Registered on a window before anything else; watches the window and hears about the others */
struct __declspec(uuid("693c32f6-d4c6-4e38-9199-2542a8b7e11b")) __declspec(novtable) IWsLifetime : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE Watch() = 0;
    virtual HRESULT STDMETHODCALLTYPE ServiceAdded(IWsOwner *Owner, REFGUID Service, IUnknown *Object) = 0;
    virtual HRESULT STDMETHODCALLTYPE ServiceRemoved(IWsOwner *Owner, REFGUID Service) = 0;
};

struct __declspec(uuid("5717b7e7-b930-47c9-81ba-acc4adf90a48")) __declspec(novtable) IWsRundown : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE Rundown(IWsOwner *Owner) = 0;
};

namespace
{
    /* "WSVC" */
    constexpr UINT64 WsRecordTag = 0x43565357;
    constexpr DWORD WsSectionBytes = 0x10000;
    constexpr UINT_PTR WsSubclassId = 0x57535643;
    constexpr DWORD WsNoPackage = 15700;
    constexpr UINT64 WsMaxBytes = ~static_cast<UINT64>(0);

    struct WsRecord
    {
        UINT64 Tag;
        UINT64 Length;
        GUID Service;
        /* Process local IWsOwner pointer holding a reference */
        UINT64 Owner;
        /* Section handle of this record */
        UINT64 Section;
    };
    static_assert(sizeof(WsRecord) == 48, "record header layout");

    /* What a removal tells the lifetime manager */
    enum class WsNotify
    {
        Lifetime = 1,
        Quiet = 2
    };

    /* Leading bytes of a marshaled object reference */
    struct WsObjrefHead
    {
        ULONG Signature;
        ULONG Flags;
        IID Iid;
        CLSID Clsid;
    };
    static_assert(sizeof(WsObjrefHead) == 40, "objref head layout");

    constexpr ULONG WsObjrefSignature = 0x574F454D;
    constexpr ULONG WsObjrefStandard = 0x1;
    constexpr ULONG WsObjrefCustom = 0x4;

    /* Custom marshalers a record may carry */
    constexpr CLSID WsTrustedMarshalers[] = {
        { 0xf6c29334, 0x47dc, 0x4397, { 0x91, 0x50, 0xf5, 0x49, 0xcf, 0x1d, 0x48, 0x61 } },
        { 0xf1c46d71, 0xb791, 0x4110, { 0x8d, 0x5c, 0x71, 0x08, 0xf2, 0x2c, 0x10, 0x10 } },
    };

    /* Capability SID every service section grants */
    constexpr WCHAR WsCapabilitySid[] = L"S-1-15-3-1024-2152139330-3124897132-671935159-3762809077-3273429135-2233686478-1435376800-2420532691";

    /* S-1-5-32-581, the default system managed accounts group */
    constexpr DWORD WsManagedAccountsRid = 581;

    SRWLOCK WsLock = SRWLOCK_INIT;

    HRESULT
    WsLastError() noexcept
    {
        const DWORD Error = GetLastError();
        return Error ? HRESULT_FROM_WIN32(Error) : E_FAIL;
    }

    bool
    WsIsEnd(
        _In_ const WsRecord &Record) noexcept
    {
        return Record.Length == 0 && IsEqualGUID(Record.Service, GUID_NULL) && Record.Section == 0;
    }

    /* Classic COM base with the free-threaded marshaler, for the internal objects of this file */
    template <class... Interfaces>
    class WsUnknown : public Interfaces...
    {
        using Primary = typename rt::FirstOf<Interfaces...>::Type;

    public:
        WsUnknown() noexcept
        {
            rt::ObjectCount.fetch_add(1);
        }

        virtual ~WsUnknown()
        {
            if (m_Marshaler)
                m_Marshaler->Release();
            rt::ObjectCount.fetch_sub(1);
        }

        STDMETHODIMP
        QueryInterface(
            REFIID Iid,
            void **Object) override
        {
            if (!Object)
                return E_POINTER;
            *Object = nullptr;
            if (IsEqualIID(Iid, IID_IUnknown) || IsEqualIID(Iid, IID_IAgileObject))
            {
                *Object = static_cast<Primary *>(this);
            }
            else if (!((IsEqualIID(Iid, __uuidof(Interfaces)) ? (*Object = static_cast<Interfaces *>(this), true) : false) || ...))
            {
                if (!IsEqualIID(Iid, IID_IMarshal))
                    return E_NOINTERFACE;
                if (!m_Marshaler)
                {
                    IUnknown *Created = nullptr;
                    const HRESULT Status = CoCreateFreeThreadedMarshaler(static_cast<Primary *>(this), &Created);
                    if (FAILED(Status))
                        return Status;
                    if (InterlockedCompareExchangePointer(reinterpret_cast<PVOID *>(&m_Marshaler), Created, nullptr))
                        Created->Release();
                }
                return m_Marshaler->QueryInterface(Iid, Object);
            }
            AddRef();
            return S_OK;
        }

        STDMETHODIMP_(ULONG) AddRef() override { return m_References.fetch_add(1) + 1; }

        STDMETHODIMP_(ULONG)
        Release() override
        {
            const ULONG Remaining = m_References.fetch_sub(1) - 1;
            if (Remaining == 0)
                delete this;
            return Remaining;
        }

    private:
        std::atomic<ULONG> m_References{ 1 };
        IUnknown *m_Marshaler = nullptr;
    };

    /* A window as the owner of service records */
    class WsWindowOwner final : public WsUnknown<IWsOwner, IOleWindow>
    {
    public:
        WsWindowOwner(
            _In_ HWND Window,
            _In_opt_ HWND NamedWindow) noexcept : m_Window(Window), m_NamedWindow(NamedWindow)
        {
        }

        STDMETHODIMP
        GetSectionName(
            PWSTR *Name) override
        {
            constexpr size_t Chars = 39;
            DWORD ProcessId = 0;

            *Name = nullptr;
            if (!GetWindowThreadProcessId(m_Window, &ProcessId))
            {
                const HRESULT Status = WsLastError();
                if (FAILED(Status))
                    return Status;
            }

            /* There are no app container processes, so every window's section sits in the session namespace */
            PWSTR Text = static_cast<PWSTR>(CoTaskMemAlloc(Chars * sizeof(*Text)));
            if (!Text)
                return E_OUTOFMEMORY;
            const HWND Named = m_NamedWindow ? m_NamedWindow : m_Window;
            const HRESULT Status = StringCchPrintfW(Text, Chars, L"%x%s%llx", ProcessId, L"HWNDInterface:",
                                                    static_cast<ULONGLONG>(reinterpret_cast<ULONG_PTR>(Named)));
            if (FAILED(Status))
            {
                CoTaskMemFree(Text);
                return Status;
            }
            *Name = Text;
            return S_OK;
        }

        /* Desktop processes carry no package identity */
        STDMETHODIMP
        GetPackageFamily(
            PWSTR *Name) override
        {
            DWORD ProcessId = 0;

            *Name = nullptr;
            if (!GetWindowThreadProcessId(m_Window, &ProcessId))
            {
                const HRESULT Status = WsLastError();
                if (FAILED(Status))
                    return Status;
            }
            return HRESULT_FROM_WIN32(WsNoPackage);
        }

        STDMETHODIMP
        GetWindow(
            HWND *Window) override
        {
            *Window = m_Window;
            return S_OK;
        }

        STDMETHODIMP
        ContextSensitiveHelp(
            BOOL Enter) override
        {
            UNREFERENCED_PARAMETER(Enter);
            return E_NOTIMPL;
        }

    private:
        HWND m_Window;
        HWND m_NamedWindow;
    };

    /* A process as the owner of application service records */
    class WsProcessOwner final : public WsUnknown<IWsOwner>
    {
    public:
        explicit WsProcessOwner(
            _In_ DWORD ProcessId) noexcept : m_ProcessId(ProcessId)
        {
        }

        /* Named after the process id and its creation time, so a recycled id gets a fresh section */
        STDMETHODIMP
        GetSectionName(
            PWSTR *Name) override
        {
            constexpr size_t Chars = 43;
            FILETIME Created{};
            FILETIME Unused{};
            HANDLE Process = GetCurrentProcess();
            HRESULT Status = S_OK;

            *Name = nullptr;
            if (m_ProcessId != GetCurrentProcessId())
            {
                Process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, m_ProcessId);
                if (!Process)
                    return WsLastError();
            }
            if (!GetProcessTimes(Process, &Created, &Unused, &Unused, &Unused))
                Status = WsLastError();
            if (m_ProcessId != GetCurrentProcessId())
                CloseHandle(Process);
            if (FAILED(Status))
                return Status;

            /* Every process shares the session namespace here, so no token object path is put in front */
            PWSTR Text = static_cast<PWSTR>(CoTaskMemAlloc((Chars + 1) * sizeof(*Text)));
            if (!Text)
                return E_OUTOFMEMORY;
            const ULONGLONG Stamp = (static_cast<ULONGLONG>(Created.dwHighDateTime) << 32) | Created.dwLowDateTime;
            Status = StringCchPrintfW(Text, Chars, L"%s%x%I64x", L"ApplicationService:", m_ProcessId, Stamp);
            if (FAILED(Status))
            {
                CoTaskMemFree(Text);
                return Status;
            }
            *Name = Text;
            return S_OK;
        }

        STDMETHODIMP
        GetPackageFamily(
            PWSTR *Name) override
        {
            *Name = nullptr;
            return HRESULT_FROM_WIN32(WsNoPackage);
        }

    private:
        DWORD m_ProcessId;
    };

    HRESULT
    WsCreateProcessOwner(
        _In_ DWORD ProcessId,
        _Out_ rt::ComPtr<IWsOwner> &Owner) noexcept
    {
        Owner = rt::Adopt<IWsOwner>(new (std::nothrow) WsProcessOwner(ProcessId));
        return Owner ? S_OK : E_OUTOFMEMORY;
    }

    HRESULT
    WsCreateOwner(
        _In_ HWND Window,
        _In_opt_ HWND NamedWindow,
        _Out_ rt::ComPtr<IWsOwner> &Owner) noexcept
    {
        Owner = rt::Adopt<IWsOwner>(new (std::nothrow) WsWindowOwner(Window, NamedWindow));
        return Owner ? S_OK : E_OUTOFMEMORY;
    }

    void
    WsWindowDestroyed(
        _In_ HWND Window) noexcept;

    LRESULT
    CALLBACK
    WsWatchProc(
        _In_ HWND Window,
        _In_ UINT Message,
        _In_ WPARAM WParam,
        _In_ LPARAM LParam,
        _In_ UINT_PTR Id,
        _In_ DWORD_PTR Data)
    {
        UNREFERENCED_PARAMETER(Data);

        if (Message != WM_NCDESTROY)
            return DefSubclassProc(Window, Message, WParam, LParam);

        const LRESULT Result = DefSubclassProc(Window, Message, WParam, LParam);
        RemoveWindowSubclass(Window, WsWatchProc, Id);
        WsWindowDestroyed(Window);
        return Result;
    }

    /* Watches one window; when it goes away every service registered on it goes too */
    class WsWindowLifetime final : public WsUnknown<IWsLifetime, IWsRundown>
    {
    public:
        explicit WsWindowLifetime(
            _In_ HWND Window) noexcept : m_Window(Window)
        {
        }

        /* A failure to watch is not reported, the services just outlive the window */
        STDMETHODIMP
        Watch() override
        {
            SetWindowSubclass(m_Window, WsWatchProc, WsSubclassId, 0);
            return S_OK;
        }

        STDMETHODIMP
        ServiceAdded(
            IWsOwner *Owner,
            REFGUID Service,
            IUnknown *Object) override
        {
            UNREFERENCED_PARAMETER(Owner);
            UNREFERENCED_PARAMETER(Service);
            UNREFERENCED_PARAMETER(Object);
            return S_OK;
        }

        STDMETHODIMP
        ServiceRemoved(
            IWsOwner *Owner,
            REFGUID Service) override
        {
            UNREFERENCED_PARAMETER(Owner);
            UNREFERENCED_PARAMETER(Service);
            return S_OK;
        }

        STDMETHODIMP
        Rundown(
            IWsOwner *Owner) override
        {
            rt::ComPtr<IOleWindow> Window;
            HWND Handle = nullptr;

            if (m_RanDown.load())
                return S_OK;
            RemoveWindowSubclass(m_Window, WsWatchProc, WsSubclassId);
            Owner->QueryInterface(IID_IOleWindow, Window.PutVoid());
            if (Window && SUCCEEDED(Window->GetWindow(&Handle)))
            {
                m_RanDown.store(true);
                CoreUnregisterAllWindowServices(Handle);
            }
            return S_OK;
        }

    private:
        HWND m_Window;
        std::atomic<bool> m_RanDown{ false };
    };

    /* An object reference is accepted when it is standard or uses a marshaler known to be safe */
    HRESULT
    WsCheckObjref(
        _In_ IStream *Stream) noexcept
    {
        WsObjrefHead Head{};
        ULONG Read = 0;
        LARGE_INTEGER Start{};

        HRESULT Status = Stream->Seek(Start, STREAM_SEEK_SET, nullptr);
        if (SUCCEEDED(Status))
            Status = Stream->Read(&Head, sizeof(Head), &Read);
        if (FAILED(Status))
            return Status;
        if (Read != sizeof(Head) || Head.Signature != WsObjrefSignature)
            return RPC_E_INVALID_OBJREF;

        bool Trusted = Head.Flags == WsObjrefStandard;
        if (Head.Flags == WsObjrefCustom)
        {
            for (const CLSID &Known : WsTrustedMarshalers)
                Trusted = Trusted || IsEqualCLSID(Head.Clsid, Known);
        }
        if (!Trusted)
            return RPC_E_INVALID_OBJREF;
        return Stream->Seek(Start, STREAM_SEEK_SET, nullptr);
    }

    /* A stream holding a copy of a record's object reference */
    HRESULT
    WsRecordStream(
        _In_ const WsRecord &Record,
        _Out_ rt::ComPtr<IStream> &Stream) noexcept
    {
        LARGE_INTEGER Start{};

        Stream.Reset();
        HRESULT Status = CreateStreamOnHGlobal(nullptr, TRUE, Stream.Put());
        if (SUCCEEDED(Status))
            Status = Stream->Write(&Record + 1, static_cast<ULONG>(Record.Length), nullptr);
        if (SUCCEEDED(Status))
            Status = Stream->Seek(Start, STREAM_SEEK_SET, nullptr);
        if (FAILED(Status))
            Stream.Reset();
        return Status;
    }

    HRESULT
    WsUnmarshal(
        _In_ const WsRecord &Record,
        _In_ REFIID Iid,
        _Outptr_ void **Object) noexcept
    {
        rt::ComPtr<IStream> Stream;

        *Object = nullptr;
        HRESULT Status = WsRecordStream(Record, Stream);
        if (SUCCEEDED(Status))
            Status = WsCheckObjref(Stream.Get());
        if (SUCCEEDED(Status))
            Status = CoUnmarshalInterface(Stream.Get(), Iid, Object);
        return Status;
    }

    /*
     * Steps through the records of a mapped section. Remaining is what is left from Record on; Record
     * becomes null once the walk fails, and Status says why.
     */
    class WsCursor
    {
    public:
        WsCursor(
            _In_ BYTE *Base,
            _In_ SIZE_T Size) noexcept : m_Here(Base), m_Remaining(Size)
        {
        }

        /* The current record when its header and data fit */
        WsRecord *
        Current() noexcept
        {
            if (!m_Here)
                return nullptr;
            WsRecord *Record = reinterpret_cast<WsRecord *>(m_Here);
            if (m_Remaining < sizeof(WsRecord) || Record->Tag != WsRecordTag)
                return Fail(HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER));
            if (Record->Length > WsMaxBytes - sizeof(WsRecord))
                return Fail(HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW));
            if (Record->Length + sizeof(WsRecord) > m_Remaining)
                return Fail(HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER));
            return Record;
        }

        /* Moves past the current record; the next one needs room for at least its header */
        void
        Advance() noexcept
        {
            const UINT64 Length = reinterpret_cast<WsRecord *>(m_Here)->Length;
            if (m_Remaining < Length || m_Remaining - Length < sizeof(WsRecord))
            {
                Fail(HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW));
                return;
            }
            m_Remaining -= Length + sizeof(WsRecord);
            if (m_Remaining < sizeof(WsRecord))
            {
                Fail(HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER));
                return;
            }
            m_Here += Length + sizeof(WsRecord);
        }

        HRESULT Status() const noexcept { return m_Status; }

    private:
        WsRecord *
        Fail(
            _In_ HRESULT Status) noexcept
        {
            m_Status = Status;
            m_Here = nullptr;
            return nullptr;
        }

        BYTE *m_Here;
        SIZE_T m_Remaining;
        HRESULT m_Status = S_OK;
    };

    /* A private copy of a window's section, read without holding the registry lock */
    HRESULT
    WsReadSection(
        _In_ PCWSTR Name,
        _Out_ std::vector<BYTE> &Copy) noexcept
    {
        MEMORY_BASIC_INFORMATION Region{};
        HRESULT Status = S_OK;

        Copy.clear();
        HANDLE Section = OpenFileMappingW(FILE_MAP_READ, FALSE, Name);
        if (!Section)
            return WsLastError();
        void *View = MapViewOfFileEx(Section, FILE_MAP_READ, 0, 0, 0, nullptr);
        if (!View)
        {
            Status = WsLastError();
        }
        else
        {
            if (!VirtualQuery(View, &Region, sizeof(Region)))
            {
                Status = WsLastError();
            }
            else
            {
                try
                {
                    Copy.assign(static_cast<const BYTE *>(View), static_cast<const BYTE *>(View) + Region.RegionSize);
                }
                catch (...)
                {
                    Status = E_OUTOFMEMORY;
                }
            }
            UnmapViewOfFile(View);
        }
        CloseHandle(Section);
        return Status;
    }

    /* Finds a service in a section copy; REGDB_E_IIDNOTREG when the chain ends without it */
    HRESULT
    WsFindService(
        _In_ std::vector<BYTE> &Copy,
        _In_ REFGUID Service,
        _Outptr_ const WsRecord **Found) noexcept
    {
        WsCursor Cursor(Copy.data(), Copy.size());

        *Found = nullptr;
        for (;;)
        {
            const WsRecord *Record = Cursor.Current();
            if (!Record)
                return Cursor.Status();
            if (WsIsEnd(*Record))
                return REGDB_E_IIDNOTREG;
            if (IsEqualGUID(Record->Service, Service))
            {
                *Found = Record;
                return S_OK;
            }
            Cursor.Advance();
        }
    }

    HRESULT
    WsSectionName(
        _In_ IWsOwner *Owner,
        _Out_ PWSTR *Name) noexcept
    {
        return Owner->GetSectionName(Name);
    }

    HRESULT
    WsCopyOfOwnerSection(
        _In_ IWsOwner *Owner,
        _Out_ std::vector<BYTE> &Copy) noexcept
    {
        PWSTR Name = nullptr;

        HRESULT Status = WsSectionName(Owner, &Name);
        if (SUCCEEDED(Status))
            Status = WsReadSection(Name, Copy);
        CoTaskMemFree(Name);
        return Status;
    }

    /* The integrity level of this process as a SID string, freed with LocalFree */
    HRESULT
    WsIntegritySid(
        _Out_ PWSTR *Text) noexcept
    {
        HANDLE Token = nullptr;
        DWORD Needed = 0;
        HRESULT Status = S_OK;

        *Text = nullptr;
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
            return WsLastError();
        GetTokenInformation(Token, TokenIntegrityLevel, nullptr, 0, &Needed);
        auto *Label = static_cast<TOKEN_MANDATORY_LABEL *>(LocalAlloc(LPTR, Needed ? Needed : sizeof(TOKEN_MANDATORY_LABEL)));
        if (!Label)
            Status = E_OUTOFMEMORY;
        else if (!GetTokenInformation(Token, TokenIntegrityLevel, Label, Needed, &Needed))
            Status = WsLastError();
        else if (!ConvertSidToStringSidW(Label->Label.Sid, Text))
            Status = WsLastError();
        LocalFree(Label);
        CloseHandle(Token);
        return Status;
    }

    /* The owner of this process's token as a SID string, freed with LocalFree */
    HRESULT
    WsOwnerSid(
        _Out_ PWSTR *Text) noexcept
    {
        HANDLE Token = nullptr;
        DWORD Needed = 0;
        HRESULT Status = S_OK;

        *Text = nullptr;
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
            return WsLastError();
        GetTokenInformation(Token, TokenOwner, nullptr, 0, &Needed);
        auto *Owner = static_cast<TOKEN_OWNER *>(LocalAlloc(LPTR, Needed ? Needed : sizeof(TOKEN_OWNER)));
        if (!Owner)
            Status = E_OUTOFMEMORY;
        else if (!GetTokenInformation(Token, TokenOwner, Owner, Needed, &Needed))
            Status = WsLastError();
        else if (!ConvertSidToStringSidW(Owner->Owner, Text))
            Status = WsLastError();
        LocalFree(Owner);
        CloseHandle(Token);
        return Status;
    }

    HRESULT
    WsManagedAccountsSid(
        _Out_ PWSTR *Text) noexcept
    {
        SID_IDENTIFIER_AUTHORITY NtAuthority = SECURITY_NT_AUTHORITY;
        PSID Sid = nullptr;
        HRESULT Status = S_OK;

        *Text = nullptr;
        if (!AllocateAndInitializeSid(&NtAuthority, 2, SECURITY_BUILTIN_DOMAIN_RID, WsManagedAccountsRid, 0, 0, 0, 0, 0, 0, &Sid))
            return WsLastError();
        if (!ConvertSidToStringSidW(Sid, Text))
            Status = WsLastError();
        FreeSid(Sid);
        return Status;
    }

    /* Low integrity callers may not touch the section; the user, interactive logons and system accounts may */
    HRESULT
    WsSectionSecurity(
        _In_ IWsOwner *Owner,
        _Out_ SECURITY_ATTRIBUTES *Attributes) noexcept
    {
        PWSTR Integrity = nullptr;
        std::wstring Sddl;

        Attributes->nLength = sizeof(*Attributes);
        Attributes->lpSecurityDescriptor = nullptr;
        Attributes->bInheritHandle = FALSE;

        HRESULT Status = WsIntegritySid(&Integrity);
        if (FAILED(Status))
            return Status;
        try
        {
            Sddl = L"S:(ML;CIOI;NXNWNR;;;";
            Sddl += Integrity;
            Sddl += L")";
            if (!RtlIsMultiSessionSku())
            {
                PWSTR Managed = nullptr;
                PWSTR User = nullptr;

                Status = WsManagedAccountsSid(&Managed);
                if (SUCCEEDED(Status))
                    Status = WsOwnerSid(&User);
                if (SUCCEEDED(Status))
                {
                    Sddl += L"D:(A;;GA;;;";
                    Sddl += WsCapabilitySid;
                    Sddl += L")(A;;GA;;;";
                    Sddl += User;
                    Sddl += L")(A;;GA;;;IU)(A;;GA;;;";
                    Sddl += Managed;
                    Sddl += L")";

                    /* The package condition needs conditional ACEs, which ReactOS cannot parse; packaged windows go without it */
                    PWSTR Family = nullptr;
                    Owner->GetPackageFamily(&Family);
                    CoTaskMemFree(Family);
                }
                LocalFree(User);
                LocalFree(Managed);
            }
        }
        catch (...)
        {
            Status = E_OUTOFMEMORY;
        }
        LocalFree(Integrity);
        if (FAILED(Status))
            return Status;

        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(Sddl.c_str(), SDDL_REVISION_1, &Attributes->lpSecurityDescriptor, nullptr))
            return WsLastError();
        return S_OK;
    }

    /* Appends a record to the owner's section, creating the section for the first one */
    HRESULT
    WsAddService(
        _In_ IStream *Data,
        _In_ IWsOwner *Owner,
        _In_ REFGUID Service,
        _In_ SECURITY_ATTRIBUTES *Attributes,
        _In_ IUnknown *Object) noexcept
    {
        STATSTG Info{};
        PWSTR Name = nullptr;
        rt::ComPtr<IWsLifetime> Lifetime;
        SIZE_T Tail = 0;

        HRESULT Status = WsSectionName(Owner, &Name);
        if (FAILED(Status))
            return Status;

        AcquireSRWLockExclusive(&WsLock);
        Status = Data->Stat(&Info, STATFLAG_NONAME);
        const UINT64 DataBytes = Info.cbSize.QuadPart;

        /* The new record and the closing one, plus every record already there */
        UINT64 Needed = DataBytes + 2 * sizeof(WsRecord);
        HANDLE Existing = SUCCEEDED(Status) ? OpenFileMappingW(FILE_MAP_READ, FALSE, Name) : nullptr;
        if (SUCCEEDED(Status) && !Existing)
        {
            if (GetLastError() != ERROR_FILE_NOT_FOUND)
                Status = WsLastError();
        }
        else if (Existing)
        {
            MEMORY_BASIC_INFORMATION Region{};
            BYTE *View = static_cast<BYTE *>(MapViewOfFileEx(Existing, FILE_MAP_READ, 0, 0, 0, nullptr));
            if (!View)
                Status = WsLastError();
            else if (!VirtualQuery(View, &Region, sizeof(Region)))
                Status = WsLastError();

            if (SUCCEEDED(Status))
            {
                WsCursor Cursor(View, Region.RegionSize);
                for (;;)
                {
                    const WsRecord *Record = Cursor.Current();
                    if (!Record)
                    {
                        Status = Cursor.Status();
                        break;
                    }
                    if (WsIsEnd(*Record))
                    {
                        Tail = reinterpret_cast<const BYTE *>(Record) - View;
                        break;
                    }
                    if (IsEqualGUID(Record->Service, Service))
                    {
                        Status = HRESULT_FROM_WIN32(ERROR_ALREADY_REGISTERED);
                        break;
                    }
                    if (IsEqualGUID(Record->Service, __uuidof(IWsLifetime)))
                    {
                        Status = WsUnmarshal(*Record, __uuidof(IWsLifetime), Lifetime.PutVoid());
                        if (FAILED(Status))
                            break;
                    }
                    if (Record->Length > WsMaxBytes - Needed || Needed + Record->Length > WsMaxBytes - sizeof(WsRecord))
                    {
                        Status = HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW);
                        break;
                    }
                    Needed += Record->Length + sizeof(WsRecord);
                    Cursor.Advance();
                }
                if (SUCCEEDED(Status) && Needed > Region.RegionSize)
                    Status = E_OUTOFMEMORY;
            }
            if (View)
                UnmapViewOfFile(View);
            CloseHandle(Existing);
        }

        HANDLE Section = nullptr;
        if (SUCCEEDED(Status))
        {
            Section = CreateFileMappingW(INVALID_HANDLE_VALUE, Attributes, PAGE_READWRITE, 0, WsSectionBytes, Name);
            if (!Section)
                Status = WsLastError();
        }
        if (SUCCEEDED(Status))
        {
            BYTE *View = static_cast<BYTE *>(MapViewOfFile(Section, FILE_MAP_WRITE, 0, 0, 0));
            if (!View)
            {
                Status = WsLastError();
            }
            else
            {
                WsRecord *Record = reinterpret_cast<WsRecord *>(View + Tail);
                Record->Tag = WsRecordTag;
                Record->Length = DataBytes;
                Record->Service = Service;
                Status = Data->Read(Record + 1, static_cast<ULONG>(DataBytes), nullptr);
                if (SUCCEEDED(Status))
                {
                    WsRecord *End = reinterpret_cast<WsRecord *>(reinterpret_cast<BYTE *>(Record + 1) + static_cast<ULONG>(DataBytes));
                    End->Tag = WsRecordTag;
                    End->Length = 0;
                    End->Service = GUID_NULL;
                    End->Section = 0;
                    Record->Section = reinterpret_cast<ULONG_PTR>(Section);
                    Section = nullptr;
                    Owner->AddRef();
                    Record->Owner = reinterpret_cast<ULONG_PTR>(Owner);
                }
                UnmapViewOfFile(View);
            }
        }
        if (Section)
            CloseHandle(Section);
        if (SUCCEEDED(Status) && Lifetime)
            Lifetime->ServiceAdded(Owner, Service, Object);
        ReleaseSRWLockExclusive(&WsLock);
        CoTaskMemFree(Name);

        /* The lifetime manager starts watching once it is in the section */
        if (SUCCEEDED(Status) && IsEqualGUID(Service, __uuidof(IWsLifetime)))
        {
            rt::ComPtr<IWsLifetime> Added;
            if (SUCCEEDED(Object->QueryInterface(__uuidof(IWsLifetime), Added.PutVoid())))
                Added->Watch();
        }
        return Status;
    }

    /* Takes a record out of the owner's section and releases its object */
    HRESULT
    WsRemoveService(
        _In_ IWsOwner *Owner,
        _In_ REFGUID Service,
        _In_ WsNotify Notify) noexcept
    {
        PWSTR Name = nullptr;
        rt::ComPtr<IStream> Released;
        rt::ComPtr<IWsLifetime> Lifetime;
        rt::ComPtr<IWsRundown> Rundown;
        IWsOwner *RecordOwner = nullptr;

        HRESULT Status = WsSectionName(Owner, &Name);
        if (FAILED(Status))
            return Status == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) ? REGDB_E_IIDNOTREG : Status;

        AcquireSRWLockExclusive(&WsLock);
        HANDLE Section = OpenFileMappingW(FILE_MAP_WRITE, FALSE, Name);
        if (!Section)
        {
            Status = WsLastError();
        }
        else
        {
            MEMORY_BASIC_INFORMATION Region{};
            BYTE *View = static_cast<BYTE *>(MapViewOfFileEx(Section, FILE_MAP_WRITE, 0, 0, 0, nullptr));
            if (!View)
                Status = WsLastError();
            else if (!VirtualQuery(View, &Region, sizeof(Region)))
                Status = WsLastError();

            if (SUCCEEDED(Status))
            {
                WsCursor Cursor(View, Region.RegionSize);
                WsRecord *Target = nullptr;
                for (;;)
                {
                    WsRecord *Record = Cursor.Current();
                    if (!Record)
                    {
                        Status = Cursor.Status();
                        break;
                    }
                    if (WsIsEnd(*Record))
                    {
                        if (!Target)
                        {
                            Status = REGDB_E_IIDNOTREG;
                            break;
                        }
                        BYTE *TargetEnd = reinterpret_cast<BYTE *>(Target + 1) + Target->Length;
                        BYTE *ChainEnd = reinterpret_cast<BYTE *>(Record + 1);
                        DWORD Flags = 0;
                        HANDLE TargetSection = reinterpret_cast<HANDLE>(static_cast<ULONG_PTR>(Target->Section));
                        if (ChainEnd > TargetEnd && GetHandleInformation(TargetSection, &Flags))
                        {
                            RecordOwner = reinterpret_cast<IWsOwner *>(static_cast<ULONG_PTR>(Target->Owner));
                            CloseHandle(TargetSection);
                            MoveMemory(Target, TargetEnd, ChainEnd - TargetEnd);
                        }
                        break;
                    }
                    if (IsEqualGUID(Record->Service, Service))
                    {
                        Target = Record;
                        Status = WsRecordStream(*Record, Released);
                        if (FAILED(Status))
                            break;
                    }
                    if (Notify == WsNotify::Lifetime && IsEqualGUID(Record->Service, __uuidof(IWsLifetime)))
                    {
                        rt::ComPtr<IStream> Copy;
                        if (SUCCEEDED(WsRecordStream(*Record, Copy)) && SUCCEEDED(WsCheckObjref(Copy.Get())))
                            CoUnmarshalInterface(Copy.Get(), __uuidof(IWsLifetime), Lifetime.PutVoid());
                        if (Lifetime && IsEqualGUID(Service, __uuidof(IWsLifetime)))
                            Lifetime->QueryInterface(__uuidof(IWsRundown), Rundown.PutVoid());
                    }
                    Cursor.Advance();
                }
            }
            if (View)
                UnmapViewOfFile(View);
        }
        ReleaseSRWLockExclusive(&WsLock);
        CoTaskMemFree(Name);

        if (RecordOwner)
        {
            if (Lifetime)
                Lifetime->ServiceRemoved(RecordOwner, Service);
            if (Rundown)
                Rundown->Rundown(RecordOwner);
            RecordOwner->Release();
        }
        if (Released)
            CoReleaseMarshalData(Released.Get());
        if (Section)
            CloseHandle(Section);
        return Status == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) ? REGDB_E_IIDNOTREG : Status;
    }

    struct WsListed
    {
        GUID Service;
        rt::ComPtr<IWsOwner> Owner;
    };

    /* Every service of the owner's section with the owner that registered it */
    HRESULT
    WsListServices(
        _In_ IWsOwner *Owner,
        _Out_ std::vector<WsListed> &Services) noexcept
    {
        std::vector<BYTE> Copy;

        Services.clear();
        HRESULT Status = WsCopyOfOwnerSection(Owner, Copy);
        if (FAILED(Status))
            return Status;

        WsCursor Cursor(Copy.data(), Copy.size());
        try
        {
            for (;;)
            {
                const WsRecord *Record = Cursor.Current();
                if (!Record)
                    return Cursor.Status();
                if (WsIsEnd(*Record))
                    return S_OK;
                Services.push_back({ Record->Service, reinterpret_cast<IWsOwner *>(static_cast<ULONG_PTR>(Record->Owner)) });
                Cursor.Advance();
            }
        }
        catch (...)
        {
            return E_OUTOFMEMORY;
        }
    }

    HRESULT
    WsRegister(
        _In_ IWsOwner *Owner,
        _In_ REFGUID Service,
        _In_ IUnknown *Object) noexcept
    {
        rt::ComPtr<IStream> Stream;
        SECURITY_ATTRIBUTES Attributes{};
        LARGE_INTEGER Start{};

        HRESULT Status = CreateStreamOnHGlobal(nullptr, TRUE, Stream.Put());
        if (FAILED(Status))
            return Status;
        Status = CoMarshalInterface(Stream.Get(), IID_IUnknown, Object, MSHCTX_LOCAL, nullptr, MSHLFLAGS_TABLESTRONG);
        if (FAILED(Status))
            return Status;

        Status = WsCheckObjref(Stream.Get());
        if (SUCCEEDED(Status))
            Status = WsSectionSecurity(Owner, &Attributes);
        if (SUCCEEDED(Status))
            Status = WsAddService(Stream.Get(), Owner, Service, &Attributes, Object);
        LocalFree(Attributes.lpSecurityDescriptor);
        if (FAILED(Status))
        {
            Stream->Seek(Start, STREAM_SEEK_SET, nullptr);
            CoReleaseMarshalData(Stream.Get());
        }
        return Status;
    }

    /* Only the process that owns a window may change its services */
    HRESULT
    WsCheckWindowProcess(
        _In_ HWND Window) noexcept
    {
        DWORD ProcessId = 0;

        if (!GetWindowThreadProcessId(Window, &ProcessId))
            return WsLastError();
        return ProcessId == GetCurrentProcessId() ? S_OK : E_ACCESSDENIED;
    }

    HRESULT
    WsRegisterOnWindow(
        _In_ HWND Window,
        _In_ REFGUID Service,
        _In_ IUnknown *Object) noexcept
    {
        rt::ComPtr<IWsOwner> Owner;

        HRESULT Status = WsCheckWindowProcess(Window);
        if (SUCCEEDED(Status))
            Status = WsCreateOwner(Window, nullptr, Owner);
        if (SUCCEEDED(Status))
            Status = WsRegister(Owner.Get(), Service, Object);
        return Status;
    }

    void
    WsWindowDestroyed(
        _In_ HWND Window) noexcept
    {
        rt::ComPtr<IWsOwner> Owner;

        if (FAILED(WsCheckWindowProcess(Window)))
            return;
        if (SUCCEEDED(WsCreateOwner(Window, nullptr, Owner)))
            WsRemoveService(Owner.Get(), __uuidof(IWsLifetime), WsNotify::Lifetime);
    }
}

/* Ordinal 6: registers Object as Service of a window of this process */
extern "C"
HRESULT
WINAPI
CoreRegisterWindowService(
    _In_ HWND Window,
    _In_ REFGUID Service,
    _In_ IUnknown *Object)
{
    /* The first service of a window brings the lifetime manager that cleans up after it */
    if (!IsEqualGUID(Service, __uuidof(IWsLifetime)) && FAILED(CoreIsWindowServiceSupported(Window, __uuidof(IWsLifetime))))
    {
        rt::ComPtr<IWsLifetime> Lifetime = rt::Adopt<IWsLifetime>(new (std::nothrow) WsWindowLifetime(Window));
        if (!Lifetime)
            return E_OUTOFMEMORY;
        const HRESULT Status = WsRegisterOnWindow(Window, __uuidof(IWsLifetime), Lifetime.Get());
        if (FAILED(Status))
            return Status;
    }
    return WsRegisterOnWindow(Window, Service, Object);
}

/* Ordinal 7 */
extern "C"
HRESULT
WINAPI
CoreQueryWindowService(
    _In_ HWND Window,
    _In_ REFGUID Service,
    _In_ REFIID Iid,
    _Outptr_ void **Object)
{
    rt::ComPtr<IWsOwner> Owner;
    std::vector<BYTE> Copy;
    const WsRecord *Record = nullptr;

    *Object = nullptr;
    HRESULT Status = WsCreateOwner(Window, nullptr, Owner);
    if (SUCCEEDED(Status))
        Status = WsCopyOfOwnerSection(Owner.Get(), Copy);
    if (SUCCEEDED(Status))
        Status = WsFindService(Copy, Service, &Record);
    if (SUCCEEDED(Status))
        Status = WsUnmarshal(*Record, Iid, Object);
    return Status == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) ? REGDB_E_IIDNOTREG : Status;
}

/* Ordinal 8 */
extern "C"
HRESULT
WINAPI
CoreIsWindowServiceSupported(
    _In_ HWND Window,
    _In_ REFGUID Service)
{
    rt::ComPtr<IWsOwner> Owner;
    std::vector<BYTE> Copy;
    const WsRecord *Record = nullptr;

    HRESULT Status = WsCreateOwner(Window, nullptr, Owner);
    if (SUCCEEDED(Status))
        Status = WsCopyOfOwnerSection(Owner.Get(), Copy);
    if (SUCCEEDED(Status))
        Status = WsFindService(Copy, Service, &Record);
    return Status == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) ? REGDB_E_IIDNOTREG : Status;
}

/* Ordinal 9 */
extern "C"
HRESULT
WINAPI
CoreUnregisterWindowService(
    _In_ HWND Window,
    _In_ REFGUID Service)
{
    rt::ComPtr<IWsOwner> Owner;

    HRESULT Status = WsCheckWindowProcess(Window);
    if (SUCCEEDED(Status))
        Status = WsCreateOwner(Window, nullptr, Owner);
    if (SUCCEEDED(Status))
        Status = WsRemoveService(Owner.Get(), Service, WsNotify::Lifetime);
    return Status;
}

/* Ordinal 10: drops every service of a window, newest first, without telling the lifetime manager */
extern "C"
HRESULT
WINAPI
CoreUnregisterAllWindowServices(
    _In_ HWND Window)
{
    rt::ComPtr<IWsOwner> Owner;
    std::vector<WsListed> Services;

    HRESULT Status = WsCheckWindowProcess(Window);
    if (SUCCEEDED(Status))
        Status = WsCreateOwner(Window, nullptr, Owner);
    if (SUCCEEDED(Status))
        Status = WsListServices(Owner.Get(), Services);
    if (FAILED(Status))
        return Status;

    for (size_t Index = Services.size(); Index > 0; Index -= 1)
    {
        WsListed &Entry = Services[Index - 1];
        if (Entry.Owner)
            WsRemoveService(Entry.Owner.Get(), Entry.Service, WsNotify::Quiet);
    }
    return S_OK;
}

/* Ordinal 1: registers Object as Service of this process */
extern "C"
HRESULT
WINAPI
CoreRegisterApplicationService(
    _In_ REFGUID Service,
    _In_ IUnknown *Object)
{
    rt::ComPtr<IWsOwner> Owner;

    HRESULT Status = WsCreateProcessOwner(GetCurrentProcessId(), Owner);
    if (SUCCEEDED(Status))
        Status = WsRegister(Owner.Get(), Service, Object);
    return Status;
}

/* Ordinal 2 */
extern "C"
HRESULT
WINAPI
CoreQueryApplicationService(
    _In_ DWORD ProcessId,
    _In_ REFGUID Service,
    _In_ REFIID Iid,
    _Outptr_ void **Object)
{
    rt::ComPtr<IWsOwner> Owner;
    std::vector<BYTE> Copy;
    const WsRecord *Record = nullptr;

    *Object = nullptr;
    HRESULT Status = WsCreateProcessOwner(ProcessId, Owner);
    if (SUCCEEDED(Status))
        Status = WsCopyOfOwnerSection(Owner.Get(), Copy);
    if (SUCCEEDED(Status))
        Status = WsFindService(Copy, Service, &Record);
    if (SUCCEEDED(Status))
        Status = WsUnmarshal(*Record, Iid, Object);
    return Status == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) ? REGDB_E_IIDNOTREG : Status;
}

/* Ordinal 3 */
extern "C"
HRESULT
WINAPI
CoreIsApplicationServiceSupported(
    _In_ DWORD ProcessId,
    _In_ REFGUID Service)
{
    rt::ComPtr<IWsOwner> Owner;
    std::vector<BYTE> Copy;
    const WsRecord *Record = nullptr;

    HRESULT Status = WsCreateProcessOwner(ProcessId, Owner);
    if (SUCCEEDED(Status))
        Status = WsCopyOfOwnerSection(Owner.Get(), Copy);
    if (SUCCEEDED(Status))
        Status = WsFindService(Copy, Service, &Record);
    return Status == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) ? REGDB_E_IIDNOTREG : Status;
}

/* Ordinal 4 */
extern "C"
HRESULT
WINAPI
CoreUnregisterApplicationService(
    _In_ REFGUID Service)
{
    rt::ComPtr<IWsOwner> Owner;

    HRESULT Status = WsCreateProcessOwner(GetCurrentProcessId(), Owner);
    if (SUCCEEDED(Status))
        Status = WsRemoveService(Owner.Get(), Service, WsNotify::Lifetime);
    return Status;
}

/* Ordinal 5: drops every service of this process, newest first */
extern "C"
HRESULT
WINAPI
CoreUnregisterAllApplicationServices(VOID)
{
    rt::ComPtr<IWsOwner> Owner;
    std::vector<WsListed> Services;

    HRESULT Status = WsCreateProcessOwner(GetCurrentProcessId(), Owner);
    if (SUCCEEDED(Status))
        Status = WsListServices(Owner.Get(), Services);
    if (FAILED(Status))
        return Status;

    while (!Services.empty())
    {
        if (Services.back().Owner)
            WsRemoveService(Services.back().Owner.Get(), Services.back().Service, WsNotify::Quiet);
        Services.pop_back();
    }
    return S_OK;
}

/* Ordinal 11: the services of a window as a CoTaskMem array */
extern "C"
HRESULT
WINAPI
CoreEnumWindowServices(
    _In_ HWND Window,
    _Out_ UINT *Count,
    _Outptr_result_buffer_maybenull_(*Count) GUID **Services)
{
    rt::ComPtr<IWsOwner> Owner;
    std::vector<WsListed> Listed;

    *Count = 0;
    *Services = nullptr;
    HRESULT Status = WsCreateOwner(Window, nullptr, Owner);
    if (SUCCEEDED(Status))
        Status = WsListServices(Owner.Get(), Listed);
    if (FAILED(Status))
        return Status;
    if (Listed.empty())
        return S_OK;

    GUID *Array = static_cast<GUID *>(CoTaskMemAlloc(Listed.size() * sizeof(*Array)));
    if (!Array)
        return E_OUTOFMEMORY;
    for (size_t Index = 0; Index < Listed.size(); Index++)
        Array[Index] = Listed[Index].Service;
    *Services = Array;
    *Count = static_cast<UINT>(Listed.size());
    return S_OK;
}

/* user32 exports this from Windows 8 on, with no header declaring it */
extern "C"
BOOL
WINAPI
GetWindowBand(
    _In_ HWND Window,
    _Out_ DWORD *Band);

/* Ordinal 12: windows of the application bands, 8 to 11, are immersive; any other band clears the last error */
extern "C"
BOOL
WINAPI
IsImmersiveWindow(
    _In_ HWND Window)
{
    DWORD Band = 0;

    if (!GetWindowBand(Window, &Band))
        return FALSE;
    if (Band >= 8 && Band <= 11)
        return TRUE;
    SetLastError(ERROR_SUCCESS);
    return FALSE;
}
