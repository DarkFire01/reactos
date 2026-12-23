/*
 * PROJECT:     ReactOS Core Messaging
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Name registrar client, registrar service and service exports
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "registrar.hpp"
#include "faces.hpp"

#include <intrin.h>
#include <winsvc.h>
#include <sddl.h>
#include <strsafe.h>
#include <svc.h>

extern "C"
DECLSPEC_NORETURN
VOID
WINAPI
RaiseFailFastException(
    _In_opt_ PEXCEPTION_RECORD ExceptionRecord,
    _In_opt_ PCONTEXT ContextRecord,
    _In_ DWORD Flags);

/*
 * System, Process and Host names live in the CoreMessagingRegistrar service. A client that can't
 * reach it starts the service, and ends the process when that fails.
 */

namespace cm
{
    namespace
    {
        constexpr WCHAR ServiceName[] = L"CoreMessagingRegistrar";
        constexpr WCHAR RegistrarBase[] = L"\\BaseNamedObjects\\CoreMessagingRegistrar";
        constexpr ULONG RegistrationQuota = 1024;
        constexpr LONGLONG RegistrarConnectTimeout = -100000000LL;
        constexpr DWORD ServicePollInterval = 20;
        constexpr DWORD FailFastProtocol = 0xE0464645;

        struct REG_MESSAGE
        {
            PORT_MESSAGE Header;
            REG_REQUEST Request;
        };

        struct REG_ANSWER
        {
            PORT_MESSAGE Header;
            REG_REPLY Reply;
        };

        struct REG_HELLO
        {
            PORT_MESSAGE Header;
            UINT32 ServerProcess;
            UINT32 Reserved;
        };

        /* How the registrar port is named; set by the service and test entry points */
        struct ROUTING
        {
            UINT32 Mode;
            Gen Naming;
            GUID Suffix;
            GUID Partition;
        };

        void
        FormatGuidText(
            _In_ const GUID &Id,
            _Out_writes_(Count) PWSTR Buffer,
            _In_ size_t Count)
        {
            StringCchPrintfW(Buffer,
                             Count,
                             L"%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x",
                             Id.Data1,
                             Id.Data2,
                             Id.Data3,
                             Id.Data4[0],
                             Id.Data4[1],
                             Id.Data4[2],
                             Id.Data4[3],
                             Id.Data4[4],
                             Id.Data4[5],
                             Id.Data4[6],
                             Id.Data4[7]);
        }

        void
        FormatRegistrarName(
            _In_ const ROUTING &Routing,
            _In_ UINT32 ProcessId,
            _Out_writes_(Count) PWSTR Buffer,
            _In_ size_t Count)
        {
            WCHAR Partition[40];
            WCHAR Suffix[40];

            if (Routing.Mode == 0)
            {
                StringCchCopyW(Buffer, Count, RegistrarBase);
                return;
            }

            if (Routing.Naming == Gen::V1)
            {
                if (Routing.Mode == 1)
                    StringCchPrintfW(Buffer, Count, L"%s-%u", RegistrarBase, ProcessId);
                else if (Routing.Mode == 2)
                    StringCchPrintfW(Buffer, Count, L"%s-Test", RegistrarBase);
                else
                    FailFast(E_CM_CLR_INVALIDOP);
                return;
            }

            FormatGuidText(Routing.Partition, Partition, ARRAYSIZE(Partition));
            if (Routing.Mode == 1)
            {
                StringCchPrintfW(Buffer, Count, L"%s-%u:%s", RegistrarBase, ProcessId, Partition);
                return;
            }
            if (Routing.Mode != 2 && Routing.Mode != 3)
                FailFast(E_CM_INVALIDOP_V2);

            if (IsEqualGUID(Routing.Suffix, GUID_NULL))
                StringCchCopyW(Suffix, ARRAYSIZE(Suffix), L"Test");
            else
                FormatGuidText(Routing.Suffix, Suffix, ARRAYSIZE(Suffix));
            StringCchPrintfW(Buffer, Count, L"%s-%s:%s", RegistrarBase, Suffix, Partition);
        }

        bool
        StartsWith(
            _In_ const std::wstring &Text,
            _In_ PCWSTR Prefix)
        {
            const size_t Length = wcslen(Prefix);
            return Text.size() >= Length && memcmp(Text.data(), Prefix, Length * sizeof(WCHAR)) == 0;
        }

        /* Capability check for "System\" names; tokens outside an app container always pass */
        bool
        TokenMaySystemNames(
            _In_ HANDLE Token)
        {
            using DERIVE_FN = BOOL (WINAPI *)(PCWSTR, PSID **, DWORD *, PSID **, DWORD *);
            using CHECK_FN = BOOL (WINAPI *)(HANDLE, PSID, PBOOL);
            static const PCWSTR Capabilities[] = { L"ID_CAP_SYSTEM_REGISTRAR", L"systemRegistrar" };

            DWORD Container = 0;
            DWORD Returned;
            if (!GetTokenInformation(Token, static_cast<TOKEN_INFORMATION_CLASS>(29), &Container, sizeof(Container), &Returned) || !Container)
                return true;

            HMODULE Base = GetModuleHandleW(L"kernelbase.dll");
            if (!Base)
                Base = GetModuleHandleW(L"kernel32.dll");
            DERIVE_FN Derive = Base ? reinterpret_cast<DERIVE_FN>(GetProcAddress(Base, "DeriveCapabilitySidsFromName")) : nullptr;
            CHECK_FN Check = Base ? reinterpret_cast<CHECK_FN>(GetProcAddress(Base, "CheckTokenCapability")) : nullptr;
            if (!Derive || !Check)
                return false;

            bool Allowed = false;
            for (PCWSTR Name : Capabilities)
            {
                PSID *Groups = nullptr;
                PSID *Sids = nullptr;
                DWORD GroupCount = 0;
                DWORD SidCount = 0;
                if (!Derive(Name, &Groups, &GroupCount, &Sids, &SidCount))
                    continue;
                for (DWORD Index = 0; Index < SidCount && !Allowed; Index += 1)
                {
                    BOOL Has = FALSE;
                    if (Check(Token, Sids[Index], &Has) && Has)
                        Allowed = true;
                }
                for (DWORD Index = 0; Index < GroupCount; Index += 1)
                    LocalFree(Groups[Index]);
                for (DWORD Index = 0; Index < SidCount; Index += 1)
                    LocalFree(Sids[Index]);
                LocalFree(Groups);
                LocalFree(Sids);
                if (Allowed)
                    break;
            }
            return Allowed;
        }

        /* Registrations of the System, Process and Host scopes */
        struct NAME_KEY
        {
            UINT32 Object;
            UINT32 Scope;
            UINT32 Owner;
            std::wstring Name;

            bool
            operator<(
                _In_ const NAME_KEY &Other) const
            {
                if (Object != Other.Object)
                    return Object < Other.Object;
                if (Scope != Other.Scope)
                    return Scope < Other.Scope;
                if (Owner != Other.Owner)
                    return Owner < Other.Owner;
                return Name < Other.Name;
            }
        };

        struct NAME_ENTRY
        {
            ROUTE Route;
            UINT32 Publisher;
            UINT64 Tag;
        };

        struct NAME_STORE
        {
            std::map<NAME_KEY, NAME_ENTRY> Names;
            std::map<UINT32, ULONG> Counts;
        };

        SRWLOCK StoreLock = SRWLOCK_INIT;
        NAME_STORE *Store;

        NAME_STORE *
        StoreLocked()
        {
            if (!Store)
                Store = new (std::nothrow) NAME_STORE();
            if (!Store)
                FailFast(E_OUTOFMEMORY);
            return Store;
        }

        void
        Protocol(
            _Out_ REG_REPLY *Reply,
            _In_ UINT32 Code)
        {
            Reply->Status = Result(RProtocol);
            Reply->Protocol = Code;
        }

        /* Map key owner of a scope: the session, the process, or nothing */
        bool
        ScopeOwner(
            _In_ const REG_REQUEST &Request,
            _In_ const REG_CALLER &Caller,
            _In_ bool Lookup,
            _Out_ UINT32 *Owner,
            _Inout_ REG_REPLY *Reply)
        {
            switch (Request.Scope)
            {
                case ScopeSystem:
                    *Owner = Caller.SessionId;
                    return true;

                case ScopeHost:
                    *Owner = 0;
                    return true;

                case ScopeProcess:
                    if (Lookup)
                    {
                        *Owner = Request.ProcessId ? Request.ProcessId : Caller.ProcessId;
                        return true;
                    }
                    if (Request.ProcessId && Request.ProcessId != Caller.ProcessId)
                    {
                        Protocol(Reply, ProtocolForeignProcess);
                        return false;
                    }
                    *Owner = Caller.ProcessId;
                    return true;
            }
            Protocol(Reply, ProtocolBadScope);
            return false;
        }

        void
        DropRegistrations(
            _In_ UINT32 ProcessId,
            _In_ bool AnyTag,
            _In_ UINT64 Tag)
        {
            SlimHold Guard(StoreLock);
            if (!Store)
                return;
            for (auto Entry = Store->Names.begin(); Entry != Store->Names.end();)
            {
                if (Entry->second.Publisher == ProcessId && (AnyTag || Entry->second.Tag == Tag))
                {
                    auto Count = Store->Counts.find(ProcessId);
                    if (Count != Store->Counts.end() && Count->second)
                        Count->second -= 1;
                    Entry = Store->Names.erase(Entry);
                }
                else
                {
                    ++Entry;
                }
            }
            if (AnyTag)
                Store->Counts.erase(ProcessId);
        }

        /* The registrar itself: runs one request for a caller */
        void
        StoreRun(
            _In_ const REG_REQUEST &Request,
            _In_ const REG_CALLER &Caller,
            _Out_ REG_REPLY *Reply)
        {
            ZeroMemory(Reply, sizeof(*Reply));

            switch (Request.Op)
            {
                case RegThreadGone:
                    DropRegistrations(Caller.ProcessId, false, Request.Tag);
                    WindowStoreThreadGone(Caller.ProcessId, Request.ThreadId);
                    return;

                case RegWindowAllocate:
                case RegWindowFree:
                case RegWindowInfo:
                case RegWindowGet:
                case RegWindowSet:
                case RegWindowClear:
                case RegWindowValidate:
                    WindowStoreRun(Request, Caller, Reply);
                    return;

                case RegPublish:
                case RegRevoke:
                case RegFind:
                    break;

                default:
                    Protocol(Reply, ProtocolBadObject);
                    return;
            }

            if (!Request.NameLength || Request.NameLength > NameLimit)
            {
                Protocol(Reply, ProtocolBadString);
                return;
            }
            const std::wstring Name(Request.Name, Request.NameLength);

            const bool AnyObject = Request.Op == RegFind && (Request.Flags & RegFlagAnyObject);
            if (!AnyObject && Request.Object != ObjectEndpoint && Request.Object != ObjectPort)
            {
                Protocol(Reply, ProtocolBadObject);
                return;
            }

            UINT32 Owner;
            if (!ScopeOwner(Request, Caller, Request.Op == RegFind, &Owner, Reply))
                return;

            if (Request.Op != RegFind && StartsWith(Name, L"Kernel\\"))
            {
                Protocol(Reply, ProtocolKernelName);
                return;
            }

            SlimHold Guard(StoreLock);
            NAME_STORE *Names = StoreLocked();

            if (Request.Op == RegFind)
            {
                static const UINT32 Order[] = { ObjectPort, ObjectEndpoint };
                for (UINT32 Object : Order)
                {
                    if (!AnyObject && Object != Request.Object)
                        continue;
                    auto Found = Names->Names.find(NAME_KEY{ Object, Request.Scope, Owner, Name });
                    if (Found != Names->Names.end())
                    {
                        Reply->Route = Found->second.Route;
                        return;
                    }
                }
                Reply->Status = Result(RNotFound);
                return;
            }

            const NAME_KEY Key{ Request.Object, Request.Scope, Owner, Name };
            if (Request.Op == RegRevoke)
            {
                auto Found = Names->Names.find(Key);
                if (Found == Names->Names.end() || Found->second.Publisher != Caller.ProcessId || Found->second.Tag != Request.Tag)
                {
                    Reply->Status = Result(RNotFound);
                    return;
                }
                Names->Names.erase(Found);
                ULONG &Count = Names->Counts[Caller.ProcessId];
                if (Count)
                    Count -= 1;
                return;
            }

            if ((Request.Scope == ScopeSystem || Request.Scope == ScopeHost) && StartsWith(Name, L"System\\") && !Caller.SystemNames)
            {
                Protocol(Reply, ProtocolSystemName);
                return;
            }
            if (IsEqualGUID(Request.Route.PortId, GUID_NULL))
            {
                Protocol(Reply, ProtocolEmptyPort);
                return;
            }
            ULONG &Count = Names->Counts[Caller.ProcessId];
            if (Count >= RegistrationQuota)
            {
                Protocol(Reply, ProtocolQuota);
                return;
            }
            if (Names->Names.count(Key))
            {
                Reply->Status = Result(RDuplicate);
                return;
            }

            NAME_ENTRY Entry;
            Entry.Route = Request.Route;
            Entry.Route.ProcessId = Caller.ProcessId;
            Entry.Publisher = Caller.ProcessId;
            Entry.Tag = Request.Tag;
            Names->Names.emplace(Key, Entry);
            Count += 1;
        }

        void
        StoreProcessGone(
            _In_ UINT32 ProcessId)
        {
            DropRegistrations(ProcessId, true, 0);
            WindowStoreProcessGone(ProcessId);
        }

        /* Registrar server: one ALPC port served by a dedicated thread */
        struct CLIENT
        {
            UINT32 ProcessId;
            UINT32 SessionId;
            HANDLE Comm;
        };

        class RegistrarHost
        {
        public:
            HRESULT Start(_In_ const ROUTING &Routing);
            void Stop();

        private:
            static DWORD WINAPI Main(_In_ LPVOID Parameter);
            void Serve();
            void Accept(_In_ PPORT_MESSAGE Message);
            void Answer(_In_ REG_MESSAGE *Message, _In_ ULONG_PTR From);
            void Drop(_In_ ULONG_PTR From);

            WCHAR m_Name[160] = {};
            HANDLE m_Port = nullptr;
            HANDLE m_Thread = nullptr;
            HANDLE m_Ready = nullptr;
            HANDLE m_Shutdown = nullptr;
            ULONG_PTR m_NextKey = 0;
            std::map<ULONG_PTR, CLIENT> m_Clients;
        };

        HRESULT
        RegistrarHost::Start(
            _In_ const ROUTING &Routing)
        {
            FormatRegistrarName(Routing, GetCurrentProcessId(), m_Name, ARRAYSIZE(m_Name));
            m_Ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            m_Shutdown = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            if (!m_Ready || !m_Shutdown)
                return HRESULT_FROM_WIN32(GetLastError());

            m_Thread = CreateThread(nullptr, 0, Main, this, 0, nullptr);
            if (!m_Thread)
                return HRESULT_FROM_WIN32(GetLastError());

            HANDLE Waits[2] = { m_Ready, m_Thread };
            if (WaitForMultipleObjects(2, Waits, FALSE, INFINITE) != WAIT_OBJECT_0)
                FailFast(E_CM_CLR_INVALIDOP);
            return S_OK;
        }

        void
        RegistrarHost::Stop()
        {
            if (m_Thread)
            {
                SetEvent(m_Shutdown);
                if (WaitForSingleObject(m_Thread, 1000) != WAIT_OBJECT_0)
                    FailFast(E_CM_CLR_INVALIDOP);
                CloseHandle(m_Thread);
                m_Thread = nullptr;
            }
            if (m_Ready)
                CloseHandle(m_Ready);
            if (m_Shutdown)
                CloseHandle(m_Shutdown);
            m_Ready = nullptr;
            m_Shutdown = nullptr;
        }

        DWORD
        WINAPI
        RegistrarHost::Main(
            _In_ LPVOID Parameter)
        {
            static_cast<RegistrarHost *>(Parameter)->Serve();
            return 0;
        }

        void
        RegistrarHost::Serve()
        {
            /* Full control for the system and administrators, connect for local users and packages */
            PSECURITY_DESCRIPTOR Sd = nullptr;
            if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
                    L"D:(D;;GR;;;NU)(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;CO)(A;;GR;;;IU)(A;;GR;;;AU)(A;;GR;;;BU)(A;;GR;;;S-1-15-2-1)",
                    SDDL_REVISION_1,
                    &Sd,
                    nullptr))
            {
                ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:(A;;GA;;;WD)", SDDL_REVISION_1, &Sd, nullptr);
            }

            UNICODE_STRING Text;
            RtlInitUnicodeString(&Text, m_Name);
            OBJECT_ATTRIBUTES Object;
            InitializeObjectAttributes(&Object, &Text, 0, nullptr, Sd);
            ALPC_PORT_ATTRIBUTES Attributes;
            FillPortAttributes(&Attributes, ALPC_PORFLG_ALLOW_IMPERSONATION | ALPC_PORFLG_ALLOW_LPC_REQUESTS | ALPC_PORFLG_WAITABLE_PORT);
            NTSTATUS Status = NtAlpcCreatePort(&m_Port, &Object, &Attributes);
            if (Sd)
                LocalFree(Sd);
            if (!NT_SUCCESS(Status))
                return;

            BYTE *Buffer = new (std::nothrow) BYTE[AlpcMaxMessage];
            if (!Buffer)
            {
                NtClose(m_Port);
                m_Port = nullptr;
                return;
            }
            SetEvent(m_Ready);

            for (;;)
            {
                HANDLE Waits[2] = { m_Shutdown, m_Port };
                if (WaitForMultipleObjects(2, Waits, FALSE, INFINITE) != WAIT_OBJECT_0 + 1)
                    break;

                for (;;)
                {
                    struct
                    {
                        ALPC_MESSAGE_ATTRIBUTES Head;
                        ALPC_CONTEXT_ATTR Context;
                    } Received;
                    SIZE_T Required;
                    AlpcInitializeMessageAttribute(ALPC_MESSAGE_CONTEXT_ATTRIBUTE, &Received.Head, sizeof(Received), &Required);

                    PPORT_MESSAGE Message = reinterpret_cast<PPORT_MESSAGE>(Buffer);
                    SIZE_T Length = AlpcMaxMessage;
                    LARGE_INTEGER Zero;
                    Zero.QuadPart = 0;
                    if (NtAlpcSendWaitReceivePort(m_Port, 0, nullptr, nullptr, Message, &Length, &Received.Head, &Zero) != STATUS_SUCCESS)
                        break;

                    ULONG_PTR From = 0;
                    if (Received.Head.ValidAttributes & ALPC_MESSAGE_CONTEXT_ATTRIBUTE)
                    {
                        PALPC_CONTEXT_ATTR Found = static_cast<PALPC_CONTEXT_ATTR>(AlpcGetMessageAttribute(&Received.Head, ALPC_MESSAGE_CONTEXT_ATTRIBUTE));
                        if (Found)
                            From = reinterpret_cast<ULONG_PTR>(Found->PortContext);
                    }

                    switch (Message->u2.s2.Type & 0xFF)
                    {
                        case LPC_CONNECTION_REQUEST:
                            Accept(Message);
                            break;

                        case LPC_REQUEST:
                            Answer(reinterpret_cast<REG_MESSAGE *>(Message), From);
                            break;

                        case LPC_PORT_CLOSED:
                        case LPC_CLIENT_DIED:
                            Drop(From);
                            break;
                    }
                }
            }

            for (auto &Entry : m_Clients)
            {
                if (Entry.second.Comm)
                    NtClose(Entry.second.Comm);
            }
            m_Clients.clear();
            NtClose(m_Port);
            m_Port = nullptr;
            delete[] Buffer;
        }

        void
        RegistrarHost::Accept(
            _In_ PPORT_MESSAGE Message)
        {
            REG_HELLO Reply = {};
            CopyMemory(&Reply.Header, Message, sizeof(Reply.Header));
            Reply.Header.u1.s1.DataLength = sizeof(REG_HELLO) - sizeof(PORT_MESSAGE);
            Reply.Header.u1.s1.TotalLength = sizeof(REG_HELLO);
            Reply.ServerProcess = GetCurrentProcessId();

            CLIENT Client = {};
            Client.ProcessId = static_cast<UINT32>(reinterpret_cast<ULONG_PTR>(Message->ClientId.UniqueProcess));
            DWORD Session = 0;
            ProcessIdToSessionId(Client.ProcessId, &Session);
            Client.SessionId = Session;

            m_NextKey += 1;
            const ULONG_PTR Key = m_NextKey;
            ALPC_PORT_ATTRIBUTES Attributes;
            FillPortAttributes(&Attributes, ALPC_PORFLG_ALLOW_IMPERSONATION);
            HANDLE Comm = nullptr;
            NTSTATUS Status = NtAlpcAcceptConnectPort(&Comm,
                                                      m_Port,
                                                      0,
                                                      nullptr,
                                                      &Attributes,
                                                      reinterpret_cast<PVOID>(Key),
                                                      &Reply.Header,
                                                      nullptr,
                                                      Client.ProcessId != 0);
            if (!NT_SUCCESS(Status) || !Client.ProcessId)
                return;
            Client.Comm = Comm;
            m_Clients.emplace(Key, Client);
        }

        void
        RegistrarHost::Answer(
            _In_ REG_MESSAGE *Message,
            _In_ ULONG_PTR From)
        {
            REG_ANSWER Out = {};
            Out.Header.MessageId = Message->Header.MessageId;
            Out.Header.CallbackId = Message->Header.CallbackId;
            Out.Header.ClientId = Message->Header.ClientId;
            Out.Header.u1.s1.DataLength = sizeof(REG_REPLY);
            Out.Header.u1.s1.TotalLength = sizeof(REG_ANSWER);

            auto Found = m_Clients.find(From);
            if (Found == m_Clients.end())
            {
                Out.Reply.Status = Result(RInvalidDestination);
            }
            else if (static_cast<USHORT>(Message->Header.u1.s1.DataLength) != sizeof(REG_REQUEST))
            {
                Protocol(&Out.Reply, ProtocolBadString);
            }
            else
            {
                REG_CALLER Caller;
                Caller.ProcessId = Found->second.ProcessId;
                Caller.SessionId = Found->second.SessionId;
                Caller.SystemNames = true;

                const REG_REQUEST &Request = Message->Request;
                if (Request.Op == RegPublish && (Request.Scope == ScopeSystem || Request.Scope == ScopeHost) &&
                    Request.NameLength >= 7 && Request.NameLength <= NameLimit && memcmp(Request.Name, L"System\\", 7 * sizeof(WCHAR)) == 0)
                {
                    Caller.SystemNames = false;
                    if (NT_SUCCESS(NtAlpcImpersonateClientOfPort(m_Port, &Message->Header, nullptr)))
                    {
                        HANDLE Token;
                        if (OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &Token))
                        {
                            Caller.SystemNames = TokenMaySystemNames(Token);
                            CloseHandle(Token);
                        }
                        RevertToSelf();
                    }
                }
                StoreRun(Request, Caller, &Out.Reply);
            }

            NtAlpcSendWaitReceivePort(m_Port, ALPC_MSGFLG_RELEASE_MESSAGE, &Out.Header, nullptr, nullptr, nullptr, nullptr, nullptr);
        }

        void
        RegistrarHost::Drop(
            _In_ ULONG_PTR From)
        {
            auto Found = m_Clients.find(From);
            if (Found == m_Clients.end())
                return;
            const UINT32 ProcessId = Found->second.ProcessId;
            if (Found->second.Comm)
                NtClose(Found->second.Comm);
            m_Clients.erase(Found);

            for (const auto &Entry : m_Clients)
            {
                if (Entry.second.ProcessId == ProcessId)
                    return;
            }
            StoreProcessGone(ProcessId);
        }

        SRWLOCK HostLock = SRWLOCK_INIT;
        RegistrarHost *Host;

        /* Client side of the registrar channel */
        SRWLOCK ClientLock = SRWLOCK_INIT;
        ROUTING Routing = { 0, Gen::V2, {}, {} };
        HANDLE ClientPort;
        UINT32 ClientServer;

        NTSTATUS
        ConnectRegistrar(
            _Out_ PHANDLE Port,
            _Out_ UINT32 *ServerProcess)
        {
            WCHAR Name[160];
            FormatRegistrarName(Routing, GetCurrentProcessId(), Name, ARRAYSIZE(Name));

            UNICODE_STRING Text;
            RtlInitUnicodeString(&Text, Name);
            OBJECT_ATTRIBUTES Object;
            InitializeObjectAttributes(&Object, nullptr, 0, nullptr, nullptr);
            ALPC_PORT_ATTRIBUTES Attributes;
            FillPortAttributes(&Attributes, ALPC_PORFLG_ALLOW_IMPERSONATION);
            LARGE_INTEGER Timeout;
            Timeout.QuadPart = RegistrarConnectTimeout;

            REG_HELLO Hello = {};
            Hello.Header.u1.s1.DataLength = sizeof(REG_HELLO) - sizeof(PORT_MESSAGE);
            Hello.Header.u1.s1.TotalLength = sizeof(REG_HELLO);
            SIZE_T Length = sizeof(Hello);

            *Port = nullptr;
            *ServerProcess = 0;
            NTSTATUS Status = NtAlpcConnectPort(Port,
                                                &Text,
                                                &Object,
                                                &Attributes,
                                                ALPC_SYNC_CONNECTION,
                                                nullptr,
                                                &Hello.Header,
                                                &Length,
                                                nullptr,
                                                nullptr,
                                                &Timeout);
            if (Status != STATUS_SUCCESS || !*Port)
            {
                if (*Port)
                    NtClose(*Port);
                *Port = nullptr;
                return NT_SUCCESS(Status) ? STATUS_UNSUCCESSFUL : Status;
            }
            *ServerProcess = Hello.ServerProcess;
            return STATUS_SUCCESS;
        }

        /* Polls a starting service until it runs; false once it stopped instead */
        bool
        WaitServiceRunning(
            _In_ SC_HANDLE Service)
        {
            SERVICE_STATUS Status;
            for (;;)
            {
                if (!QueryServiceStatus(Service, &Status))
                    return false;
                if (Status.dwCurrentState == SERVICE_RUNNING)
                    return true;
                if (Status.dwCurrentState == SERVICE_STOPPED)
                    return false;
                Sleep(ServicePollInterval);
            }
        }

        /*
         * Starts the registrar service and waits for it to run. False only when the caller may not
         * query the service; anything else that goes wrong ends the process.
         */
        bool
        WaitForService()
        {
            bool Usable = true;
            SC_HANDLE Service = nullptr;
            SERVICE_STATUS Status = {};
            SC_HANDLE Manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
            if (Manager)
                Service = OpenServiceW(Manager, ServiceName, SERVICE_QUERY_STATUS | SERVICE_START);

            if (!Service || !QueryServiceStatus(Service, &Status))
            {
                const DWORD Error = GetLastError();
                if (Error == ERROR_ACCESS_DENIED)
                    Usable = false;
                else if (Error != NO_ERROR)
                    FailFast(HRESULT_FROM_WIN32(Error));
            }
            else if (Status.dwCurrentState != SERVICE_RUNNING)
            {
                while (!StartServiceW(Service, 0, nullptr))
                {
                    const DWORD Error = GetLastError();
                    if (Error == ERROR_SERVICE_ALREADY_RUNNING)
                        break;
                    if (Error != ERROR_SERVICE_REQUEST_TIMEOUT)
                        FailFast(HRESULT_FROM_WIN32(Error));
                }
                if (!WaitServiceRunning(Service))
                    FailFast(HRESULT_FROM_WIN32(ERROR_SERVICE_NOT_ACTIVE));
            }

            if (Service)
                CloseServiceHandle(Service);
            if (Manager)
                CloseServiceHandle(Manager);
            return Usable;
        }

        /* ClientLock held; a registrar that stays out of reach ends the process */
        HRESULT
        EnsureClientLocked()
        {
            if (ClientPort)
                return S_OK;

            NTSTATUS Status = ConnectRegistrar(&ClientPort, &ClientServer);
            if (Status == STATUS_ACCESS_DENIED)
                return E_ACCESSDENIED;
            if (!NT_SUCCESS(Status))
            {
                if (!WaitForService())
                    FailFast(HRESULT_FROM_NT(Status));
                Status = ConnectRegistrar(&ClientPort, &ClientServer);
                if (!NT_SUCCESS(Status))
                    FailFast(HRESULT_FROM_NT(Status));
            }
            return S_OK;
        }

        /* ClientLock held; false when the channel broke */
        bool
        SendLocked(
            _In_ const REG_REQUEST &Request,
            _Out_ REG_REPLY *Reply)
        {
            REG_MESSAGE *Out = static_cast<REG_MESSAGE *>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(REG_MESSAGE) + sizeof(REG_ANSWER)));
            if (!Out)
                FailFast(E_OUTOFMEMORY);
            REG_ANSWER *In = reinterpret_cast<REG_ANSWER *>(Out + 1);

            Out->Header.u1.s1.DataLength = sizeof(REG_REQUEST);
            Out->Header.u1.s1.TotalLength = sizeof(REG_MESSAGE);
            Out->Request = Request;
            SIZE_T Length = sizeof(REG_ANSWER);
            NTSTATUS Status = NtAlpcSendWaitReceivePort(ClientPort,
                                                        ALPC_MSGFLG_SYNC_REQUEST,
                                                        &Out->Header,
                                                        nullptr,
                                                        &In->Header,
                                                        &Length,
                                                        nullptr,
                                                        nullptr);
            const bool Delivered = Status == STATUS_SUCCESS && static_cast<USHORT>(In->Header.u1.s1.DataLength) >= sizeof(REG_REPLY);
            if (Delivered)
                *Reply = In->Reply;
            HeapFree(GetProcessHeap(), 0, Out);
            return Delivered;
        }
    }

    [[noreturn]] void
    ProtocolFailure(
        _In_ UINT32 Code)
    {
        EXCEPTION_RECORD Record = {};
        Record.ExceptionCode = FailFastProtocol;
        Record.ExceptionFlags = EXCEPTION_NONCONTINUABLE;
        Record.ExceptionAddress = _ReturnAddress();
        Record.NumberParameters = 1;
        Record.ExceptionInformation[0] = Code;
        RaiseFailFastException(&Record, nullptr, 0);
        __fastfail(FAST_FAIL_FATAL_APP_EXIT);
    }

    void
    RegistrarCall(
        _Inout_ REG_REQUEST *Request,
        _Out_ REG_REPLY *Reply)
    {
        ZeroMemory(Reply, sizeof(*Reply));
        {
            SlimHold Guard(ClientLock);
            const HRESULT Status = EnsureClientLocked();
            if (FAILED(Status))
            {
                Reply->Status = Status;
                return;
            }
            if (!SendLocked(*Request, Reply))
            {
                /* The registrar went away; a new one has none of this process's state */
                NtClose(ClientPort);
                ClientPort = nullptr;
                const UINT32 Previous = ClientServer;
                if (!NT_SUCCESS(ConnectRegistrar(&ClientPort, &ClientServer)) || ClientServer != Previous)
                    FailFast(E_CM_INVALIDOP_V2);
                if (!SendLocked(*Request, Reply))
                    FailFast(E_CM_INVALIDOP_V2);
            }
        }
        if (Reply->Protocol)
            ProtocolFailure(Reply->Protocol);
    }

    namespace
    {
        /* Local scope: visible only inside this process */
        struct LOCAL_ENTRY
        {
            std::wstring Name;
            ROUTE Route;
        };

        SRWLOCK LocalLock = SRWLOCK_INIT;
        std::vector<LOCAL_ENTRY> *LocalNames;

        HRESULT
        LocalPublish(
            _In_ PCWSTR Name,
            _In_ const ROUTE &Route)
        {
            SlimHold Guard(LocalLock);
            if (!LocalNames)
                LocalNames = new (std::nothrow) std::vector<LOCAL_ENTRY>();
            if (!LocalNames)
                return E_OUTOFMEMORY;
            for (const auto &Entry : *LocalNames)
            {
                if (Entry.Name == Name)
                    return Result(RDuplicate);
            }
            LOCAL_ENTRY Made;
            Made.Name = Name;
            Made.Route = Route;
            Made.Route.PortId = GUID_NULL;
            LocalNames->push_back(std::move(Made));
            return S_OK;
        }

        HRESULT
        LocalRevoke(
            _In_ PCWSTR Name,
            _In_ const ROUTE &Owner)
        {
            SlimHold Guard(LocalLock);
            if (!LocalNames)
                return Result(RNotFound);
            for (auto Entry = LocalNames->begin(); Entry != LocalNames->end(); ++Entry)
            {
                if (Entry->Name != Name)
                    continue;
                if (Entry->Route.ProcessId != Owner.ProcessId || Entry->Route.ThreadId != Owner.ThreadId)
                    return Result(RWrongThread);
                LocalNames->erase(Entry);
                return S_OK;
            }
            return Result(RNotFound);
        }

        HRESULT
        LocalFind(
            _In_ PCWSTR Name,
            _Out_ ROUTE *Route)
        {
            SlimHold Guard(LocalLock);
            if (LocalNames)
            {
                for (const auto &Entry : *LocalNames)
                {
                    if (Entry.Name == Name)
                    {
                        *Route = Entry.Route;
                        return S_OK;
                    }
                }
            }
            return Result(RNotFound);
        }

        void
        LocalThreadGone(
            _In_ UINT64 Tag)
        {
            SlimHold Guard(LocalLock);
            if (!LocalNames)
                return;
            LocalNames->erase(std::remove_if(LocalNames->begin(), LocalNames->end(), [Tag](const LOCAL_ENTRY &Entry)
            {
                return Entry.Route.ContextTag == Tag;
            }), LocalNames->end());
        }

        /* Fills the name of a server request; names past the limit break the protocol */
        void
        SetRequestName(
            _Out_ REG_REQUEST *Request,
            _In_ PCWSTR Name)
        {
            const size_t Length = wcslen(Name);
            if (!Length || Length > NameLimit)
                ProtocolFailure(ProtocolBadString);
            Request->NameLength = static_cast<UINT32>(Length);
            CopyMemory(Request->Name, Name, Length * sizeof(WCHAR));
        }

        REG_REQUEST *
        NewRequest(
            _In_ UINT32 Op)
        {
            REG_REQUEST *Request = static_cast<REG_REQUEST *>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(REG_REQUEST)));
            if (!Request)
                FailFast(E_OUTOFMEMORY);
            Request->Op = Op;
            return Request;
        }

        void
        FreeRequest(
            _In_ REG_REQUEST *Request)
        {
            HeapFree(GetProcessHeap(), 0, Request);
        }

        HRESULT
        PublishName(
            _In_ UINT32 Object,
            _In_ PCWSTR Name,
            _In_ UINT32 Scope,
            _In_ const ROUTE &Route)
        {
            if (Scope == ScopeLocal)
                return LocalPublish(Name, Route);

            REG_REQUEST *Request = NewRequest(RegPublish);
            Request->Object = Object;
            Request->Scope = Scope;
            Request->ThreadId = Route.ThreadId;
            Request->Tag = Route.ContextTag;
            Request->Route = Route;
            SetRequestName(Request, Name);
            REG_REPLY Reply;
            RegistrarCall(Request, &Reply);
            FreeRequest(Request);
            return Reply.Status;
        }

        HRESULT
        RevokeName(
            _In_ UINT32 Object,
            _In_ PCWSTR Name,
            _In_ UINT32 Scope,
            _In_ const ROUTE &Owner)
        {
            if (Scope == ScopeLocal)
                return LocalRevoke(Name, Owner);

            REG_REQUEST *Request = NewRequest(RegRevoke);
            Request->Object = Object;
            Request->Scope = Scope;
            Request->ThreadId = Owner.ThreadId;
            Request->Tag = Owner.ContextTag;
            SetRequestName(Request, Name);
            REG_REPLY Reply;
            RegistrarCall(Request, &Reply);
            FreeRequest(Request);
            return Reply.Status;
        }

        HRESULT
        FindName(
            _In_ UINT32 Object,
            _In_ bool AnyObject,
            _In_ PCWSTR Name,
            _In_ UINT32 Scope,
            _In_ UINT32 ProcessId,
            _Out_ ROUTE *Route)
        {
            ZeroMemory(Route, sizeof(*Route));
            if (Scope == ScopeLocal)
                return LocalFind(Name, Route);

            REG_REQUEST *Request = NewRequest(RegFind);
            Request->Object = Object;
            Request->Flags = AnyObject ? RegFlagAnyObject : 0;
            Request->Scope = Scope;
            Request->ProcessId = ProcessId;
            Request->ThreadId = GetCurrentThreadId();
            SetRequestName(Request, Name);
            REG_REPLY Reply;
            RegistrarCall(Request, &Reply);
            FreeRequest(Request);
            if (SUCCEEDED(Reply.Status))
                *Route = Reply.Route;
            return Reply.Status;
        }

        HRESULT
        TranslateScope(
            _In_ UINT32 Scope,
            _In_ Gen Layout,
            _Out_ UINT32 *Internal)
        {
            switch (Scope)
            {
                case ScopeLocal:
                case ScopeSystem:
                case ScopeProcess:
                    *Internal = Scope;
                    return S_OK;

                case ScopeHost:
                    if (Layout == Gen::V2)
                    {
                        *Internal = Scope;
                        return S_OK;
                    }
                    break;
            }
            *Internal = 0;
            return E_INVALIDARG;
        }

        /* IMessageRegistrar for both layouts */
        class RegistrarFace final : public IRegistrar, public IRegistrarV1, private FaceRefs
        {
        public:
            RegistrarFace(
                _In_ Context *Owner,
                _In_ Gen Layout) : m_Owner(Owner), m_Layout(Layout)
            {
            }

            CM_REFCOUNT

            IUnknown *
            Face()
            {
                if (m_Layout == Gen::V1)
                    return static_cast<IRegistrarV1 *>(this);
                return static_cast<IRegistrar *>(this);
            }

            HRESULT STDMETHODCALLTYPE
            QueryInterface(
                _In_ REFIID Iid,
                _Outptr_ void **Out) override
            {
                if (!Out)
                    return E_POINTER;
                *Out = nullptr;
                if (!IsEqualIID(Iid, IID_IUnknown) && !IsEqualIID(Iid, IID_Registrar))
                    return E_NOINTERFACE;
                *Out = Face();
                AddRef();
                return S_OK;
            }

            /* IRegistrar */

            HRESULT STDMETHODCALLTYPE
            FindEndpoint(
                _In_ PCWSTR Name,
                _In_ UINT32 Scope,
                _Out_ UINT64 *Out) override
            {
                if (Out)
                    *Out = 0;
                return Find(Name, Scope, 0, false, 0, Out);
            }

            HRESULT STDMETHODCALLTYPE
            FindProcessEndpoint(
                _In_ PCWSTR Name,
                _In_ UINT32 ProcessId,
                _Out_ UINT64 *Out) override
            {
                if (Out)
                    *Out = 0;
                return Find(Name, ScopeProcess, ProcessId, true, 0, Out);
            }

            HRESULT STDMETHODCALLTYPE
            PublishEndpoint(
                _In_ PCWSTR Name,
                _In_ UINT64 Endpoint,
                _In_ UINT32 Scope) override
            {
                return Publish(Name, Endpoint, Scope);
            }

            HRESULT STDMETHODCALLTYPE
            RevokeEndpoint(
                _In_ PCWSTR Name,
                _In_ UINT32 Scope) override
            {
                UINT32 Internal;
                ROUTE Owner = {};

                {
                    CM_ENTER(m_Owner.Get(), m_Layout);
                    Owner.ProcessId = GetCurrentProcessId();
                    Owner.ThreadId = m_Owner->ThreadId();
                    Owner.ContextTag = m_Owner->Tag();
                }
                HRESULT Status = TranslateScope(Scope, m_Layout, &Internal);
                if (FAILED(Status))
                    return Status;
                if (!Name || !*Name)
                    return E_POINTER;
                return RevokeName(ObjectEndpoint, Name, Internal, Owner);
            }

            HRESULT STDMETHODCALLTYPE
            FindEndpointInfo(
                _In_ PCWSTR Name,
                _In_ UINT32 Scope,
                _Out_ ROUTE *Route) override
            {
                if (Route)
                    ZeroMemory(Route, sizeof(*Route));
                ROUTE Found;
                HRESULT Status = FindInfo(Name, Scope, Route != nullptr, &Found);
                if (SUCCEEDED(Status))
                    *Route = Found;
                return Status;
            }

            HRESULT STDMETHODCALLTYPE
            FindProcessEndpointTimeout(
                _In_ PCWSTR Name,
                _In_ UINT32 ProcessId,
                _In_ UINT32 Timeout,
                _Out_ UINT64 *Out) override
            {
                if (Out)
                    *Out = 0;
                return Find(Name, ScopeProcess, ProcessId, true, Timeout, Out);
            }

            /* IRegistrarV1 */

            HRESULT STDMETHODCALLTYPE
            FindEndpoint(
                _In_ PCWSTR Name,
                _In_ UINT32 Scope,
                _Out_ UINT32 *Out) override
            {
                UINT64 Wide = 0;
                HRESULT Status = Find(Name, Scope, 0, false, 0, Out ? &Wide : nullptr);
                if (Out)
                    *Out = HandleToV1(Wide);
                return Status;
            }

            HRESULT STDMETHODCALLTYPE
            FindProcessEndpoint(
                _In_ PCWSTR Name,
                _In_ UINT32 ProcessId,
                _Out_ UINT32 *Out) override
            {
                UINT64 Wide = 0;
                HRESULT Status = Find(Name, ScopeProcess, ProcessId, true, 0, Out ? &Wide : nullptr);
                if (Out)
                    *Out = HandleToV1(Wide);
                return Status;
            }

            HRESULT STDMETHODCALLTYPE
            PublishEndpoint(
                _In_ PCWSTR Name,
                _In_ UINT32 Endpoint,
                _In_ UINT32 Scope) override
            {
                return Publish(Name, HandleFromV1(Endpoint), Scope);
            }

            HRESULT STDMETHODCALLTYPE
            FindEndpointInfo(
                _In_ PCWSTR Name,
                _In_ UINT32 Scope,
                _Out_ ROUTE_V1 *Route) override
            {
                ROUTE Found;
                HRESULT Status = FindInfo(Name, Scope, Route != nullptr, &Found);
                if (Route)
                    RouteToV1(Found, Route);
                return Status;
            }

            HRESULT STDMETHODCALLTYPE
            FindProcessEndpointTimeout(
                _In_ PCWSTR Name,
                _In_ UINT32 ProcessId,
                _In_ UINT32 Timeout,
                _Out_ UINT32 *Out) override
            {
                UINT64 Wide = 0;
                HRESULT Status = Find(Name, ScopeProcess, ProcessId, true, Timeout, Out ? &Wide : nullptr);
                if (Out)
                    *Out = HandleToV1(Wide);
                return Status;
            }

        private:
            ~RegistrarFace() override = default;

            HRESULT
            Gone()
            {
                CM_ENTER(m_Owner.Get(), m_Layout);
                return S_OK;
            }

            /* Looks a name up and opens a thunk to it; the timeout only bounds the connection */
            HRESULT
            Find(
                _In_opt_ PCWSTR Name,
                _In_ UINT32 Scope,
                _In_ UINT32 ProcessId,
                _In_ bool ByProcess,
                _In_ UINT32 Timeout,
                _Out_opt_ UINT64 *Out)
            {
                UINT32 Internal = ScopeProcess;
                HRESULT Status = Gone();
                if (FAILED(Status))
                    return Status;

                if (ByProcess)
                {
                    if (!ProcessId)
                        return E_INVALIDARG;
                }
                else
                {
                    Status = TranslateScope(Scope, m_Layout, &Internal);
                    if (FAILED(Status))
                        return Status;
                }
                if (!Name || !*Name || !Out)
                    return E_POINTER;

                ROUTE Route;
                Status = FindName(ObjectEndpoint, false, Name, Internal, ProcessId, &Route);
                if (FAILED(Status))
                    return Status;

                CM_ENTER(m_Owner.Get(), m_Layout);
                TransportSetConnectTimeout(Timeout);
                Status = m_Owner->OpenEndpoint(Route, false, Out);
                TransportSetConnectTimeout(0);
                if (m_Layout == Gen::V2 && Status == Result(RInvalidDestination))
                    Status = Result(RNotFound);
                return Status;
            }

            HRESULT
            FindInfo(
                _In_opt_ PCWSTR Name,
                _In_ UINT32 Scope,
                _In_ bool HaveRoute,
                _Out_ ROUTE *Found)
            {
                UINT32 Internal;

                ZeroMemory(Found, sizeof(*Found));
                HRESULT Status = Gone();
                if (FAILED(Status))
                    return Status;
                Status = TranslateScope(Scope, m_Layout, &Internal);
                if (FAILED(Status))
                    return Status;
                if (!Name || !*Name || !HaveRoute)
                    return E_POINTER;

                ROUTE Route;
                Status = FindName(ObjectEndpoint, false, Name, Internal, 0, &Route);
                if (FAILED(Status))
                    return Status;

                CM_ENTER(m_Owner.Get(), m_Layout);
                UINT64 Raw;
                Status = m_Owner->OpenEndpoint(Route, true, &Raw);
                if (m_Layout == Gen::V2 && Status == Result(RInvalidDestination))
                    Status = Result(RNotFound);
                if (SUCCEEDED(Status))
                    *Found = Route;
                return Status;
            }

            HRESULT
            Publish(
                _In_opt_ PCWSTR Name,
                _In_ UINT64 Handle,
                _In_ UINT32 Scope)
            {
                UINT32 Internal;
                ROUTE Route;
                UINT32 Kind = 0;

                HRESULT Status = Gone();
                if (FAILED(Status))
                    return Status;
                Status = TranslateScope(Scope, m_Layout, &Internal);
                if (FAILED(Status))
                    return Status;
                if (!Name || !*Name)
                    return E_POINTER;

                {
                    CM_ENTER(m_Owner.Get(), m_Layout);
                    if (!Handle || HandleLink(Handle) != m_Owner->SelfLink() || m_Owner->SlotKind(Handle) != SlotEndpoint)
                        return Result(RInvalidHandle);
                    if (FAILED(m_Owner->EndpointInfo(Handle, &Route)))
                        return Result(RInvalidHandle);
                    Ref<Port> Bound;
                    m_Owner->EndpointPort(Handle, &Bound);
                    if (Bound)
                        Kind = Bound->Kind();
                }

                if (Internal != ScopeLocal && IsEqualGUID(Route.PortId, GUID_NULL))
                    return Result(RNoBoundPort);
                if (m_Layout == Gen::V2 && ((Kind == 1) != (Internal == ScopeHost)))
                    return E_INVALIDARG;
                return PublishName(ObjectEndpoint, Name, Internal, Route);
            }

            Ref<Context> m_Owner;
            Gen m_Layout;
        };

        /* Service state */
        PSVCHOST_GLOBAL_DATA SvchostGlobals;
        SERVICE_STATUS_HANDLE ServiceHandle;
        SERVICE_STATUS ServiceState;
        HANDLE StopEvent;
        HANDLE StopWait;

        void
        ReportService(
            _In_ DWORD State,
            _In_ DWORD Hint,
            _In_ DWORD Controls)
        {
            ServiceState.dwServiceType = SERVICE_WIN32_SHARE_PROCESS;
            ServiceState.dwCurrentState = State;
            ServiceState.dwControlsAccepted = Controls;
            ServiceState.dwWin32ExitCode = NO_ERROR;
            ServiceState.dwServiceSpecificExitCode = 0;
            ServiceState.dwCheckPoint = 0;
            ServiceState.dwWaitHint = Hint;
            if (ServiceHandle)
                SetServiceStatus(ServiceHandle, &ServiceState);
        }

        /* Starts the in-process registrar; this process's own client follows it */
        HRESULT
        HostStart(
            _In_ const ROUTING &Wanted)
        {
            SlimHold Guard(HostLock);
            if (Host)
                return S_OK;

            {
                SlimHold Client(ClientLock);
                Routing = Wanted;
            }

            RegistrarHost *Made = new (std::nothrow) RegistrarHost();
            if (!Made)
                return E_OUTOFMEMORY;
            HRESULT Status = Made->Start(Wanted);
            if (FAILED(Status))
            {
                Made->Stop();
                delete Made;
                return Status;
            }
            Host = Made;
            return S_OK;
        }

        void
        HostStop()
        {
            RegistrarHost *Gone;
            {
                SlimHold Guard(HostLock);
                Gone = Host;
                Host = nullptr;
            }
            if (!Gone)
                return;
            Gone->Stop();
            delete Gone;
        }

        VOID
        CALLBACK
        ServiceStopped(
            _In_opt_ PVOID Parameter,
            _In_ BOOLEAN TimedOut)
        {
            UNREFERENCED_PARAMETER(Parameter);
            UNREFERENCED_PARAMETER(TimedOut);

            HostStop();
            if (StopWait)
                UnregisterWaitEx(StopWait, nullptr);
            StopWait = nullptr;
            ReportService(SERVICE_STOPPED, 0, 0);
        }

        DWORD
        WINAPI
        ServiceControl(
            _In_ DWORD Control,
            _In_ DWORD Type,
            _In_opt_ LPVOID Data,
            _In_opt_ LPVOID Parameter)
        {
            UNREFERENCED_PARAMETER(Type);
            UNREFERENCED_PARAMETER(Data);
            UNREFERENCED_PARAMETER(Parameter);

            switch (Control)
            {
                case SERVICE_CONTROL_STOP:
                    ReportService(SERVICE_STOP_PENDING, 10000, 0);
                    SetEvent(StopEvent);
                    return NO_ERROR;

                case SERVICE_CONTROL_INTERROGATE:
                    SetServiceStatus(ServiceHandle, &ServiceState);
                    return NO_ERROR;
            }
            return ERROR_CALL_NOT_IMPLEMENTED;
        }
    }

    HRESULT
    RegistrarPublish(
        _In_ PCWSTR Name,
        _In_ UINT32 Scope,
        _In_ const ROUTE &Route)
    {
        if (!Name || !*Name)
            return E_POINTER;
        return PublishName(Route.Identity ? ObjectEndpoint : ObjectPort, Name, Scope, Route);
    }

    HRESULT
    RegistrarRevoke(
        _In_ PCWSTR Name,
        _In_ UINT32 Scope,
        _In_ const ROUTE &Owner)
    {
        if (!Name || !*Name)
            return E_POINTER;
        return RevokeName(Owner.Identity ? ObjectEndpoint : ObjectPort, Name, Scope, Owner);
    }

    HRESULT
    RegistrarFind(
        _In_ PCWSTR Name,
        _In_ UINT32 Scope,
        _In_ UINT32 ProcessId,
        _In_ UINT32 Timeout,
        _Out_ ROUTE *Route)
    {
        ZeroMemory(Route, sizeof(*Route));
        if (!Name || !*Name)
            return E_POINTER;

        /* Internal callers may wait for a name to show up */
        const ULONGLONG Started = GetTickCount64();
        for (;;)
        {
            HRESULT Status = FindName(ObjectPort, true, Name, Scope, ProcessId, Route);
            if (Status != Result(RNotFound) || !Timeout || GetTickCount64() - Started >= Timeout)
                return Status;
            Sleep(10);
        }
    }

    HRESULT
    ConnectSessionRegistrar()
    {
        SlimHold Guard(ClientLock);
        return EnsureClientLocked();
    }

    void
    RegistrarContextGone(
        _In_ UINT32 ThreadId,
        _In_ UINT64 Tag)
    {
        LocalThreadGone(Tag);
        TransportContextGone(Tag);
        WindowContextGone(Tag);

        /* Nothing reached the registrar for a process that never used it */
        {
            SlimHold Guard(ClientLock);
            if (!ClientPort)
                return;
        }

        REG_REQUEST *Request = NewRequest(RegThreadGone);
        Request->ThreadId = ThreadId;
        Request->Tag = Tag;
        REG_REPLY Reply;
        RegistrarCall(Request, &Reply);
        FreeRequest(Request);
    }

    HRESULT
    CreateRegistrarFace(
        _In_ Context *Owner,
        _In_ Gen Layout,
        _Outptr_ IUnknown **Out)
    {
        *Out = nullptr;
        const ULONG Slot = Layout == Gen::V1 ? ExtraRegistrarV1 : ExtraRegistrarV2;
        if (IUnknown *Existing = Owner->Extra(Slot))
        {
            Existing->AddRef();
            *Out = Existing;
            return S_OK;
        }

        RegistrarFace *Made = new (std::nothrow) RegistrarFace(Owner, Layout);
        if (!Made)
            return E_OUTOFMEMORY;
        Owner->SetExtra(Slot, Made->Face());
        *Out = Made->Face();
        return S_OK;
    }
}

using namespace cm;

extern "C"
VOID
WINAPI
ServiceMain(
    _In_ DWORD Argc,
    _In_reads_(Argc) PWSTR *Argv)
{
    if (!Argc || !Argv || !Argv[0])
        FailFast(E_INVALIDARG);
    if (_wcsicmp(Argv[0], ServiceName) != 0)
        FailFast(E_INVALIDARG);

    ServiceHandle = RegisterServiceCtrlHandlerExW(Argv[0], ServiceControl, nullptr);
    if (!ServiceHandle)
        FailFast(HRESULT_FROM_WIN32(GetLastError()));
    ReportService(SERVICE_START_PENDING, 10000, 0);

    StopEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!StopEvent)
        FailFast(HRESULT_FROM_WIN32(GetLastError()));
    if (SvchostGlobals && SvchostGlobals->RegisterStopCallback)
        SvchostGlobals->RegisterStopCallback(&StopWait, ServiceName, StopEvent, ServiceStopped, nullptr, WT_EXECUTEONLYONCE);
    else
        RegisterWaitForSingleObject(&StopWait, StopEvent, ServiceStopped, nullptr, INFINITE, WT_EXECUTEONLYONCE);

    const ROUTING Production = { 0, Gen::V1, {}, {} };
    HRESULT Status = HostStart(Production);
    if (FAILED(Status))
    {
        ServiceState.dwWin32ExitCode = ERROR_SERVICE_SPECIFIC_ERROR;
        ServiceState.dwServiceSpecificExitCode = static_cast<DWORD>(Status);
        ServiceState.dwCurrentState = SERVICE_STOPPED;
        SetServiceStatus(ServiceHandle, &ServiceState);
        return;
    }
    ReportService(SERVICE_RUNNING, 0, SERVICE_ACCEPT_STOP);
}

extern "C"
VOID
WINAPI
SvchostPushServiceGlobals(
    _In_ PVOID Globals)
{
    SvchostGlobals = static_cast<PSVCHOST_GLOBAL_DATA>(Globals);
}

extern "C"
HRESULT
WINAPI
InitializeServices(
    _In_ UINT32 Mode)
{
    if (Mode > 2)
        FailFast(E_CM_CLR_INVALIDOP);
    const ROUTING Wanted = { Mode, Gen::V1, {}, {} };
    HRESULT Status = HostStart(Wanted);
    if (FAILED(Status))
        FailFast(Status);
    return S_OK;
}

extern "C"
HRESULT
WINAPI
UninitializeServices(VOID)
{
    HostStop();
    return S_OK;
}

extern "C"
HRESULT
WINAPI
CoreUIRouteToTestRegistrar(
    _In_opt_ const GUID *Suffix,
    _In_opt_ const GUID *Partition)
{
    const Gen Layout = CallerGeneration(_ReturnAddress());
    if (SessionCreated)
        FailFast(InvalidOperation(Layout));

    ROUTING Wanted = { 2, Layout, {}, {} };
    if (Layout == Gen::V2)
    {
        /* 14393 callers pass nothing, so only newer callers have arguments to read */
        if (Suffix)
            Wanted.Suffix = *Suffix;
        if (Partition && !IsEqualGUID(*Partition, GUID_NULL))
        {
            Wanted.Mode = 3;
            Wanted.Partition = *Partition;
        }
    }

    SlimHold Guard(ClientLock);
    Routing = Wanted;
    return S_OK;
}

extern "C"
HRESULT
WINAPI
CoreUIInitializeTestService(
    _In_ UINT32 Mode,
    _In_opt_ const GUID *Suffix,
    _In_opt_ const GUID *Partition)
{
    if (Mode < 1 || Mode > 3)
        FailFast(E_CM_INVALIDOP_V2);

    ROUTING Wanted = { Mode, Gen::V2, {}, {} };
    if (Suffix)
        Wanted.Suffix = *Suffix;
    if (Partition)
        Wanted.Partition = *Partition;
    HRESULT Status = HostStart(Wanted);
    if (FAILED(Status))
        FailFast(Status);
    return S_OK;
}

extern "C"
HRESULT
WINAPI
CoreUIUninitializeTestService(VOID)
{
    HostStop();
    return S_OK;
}
