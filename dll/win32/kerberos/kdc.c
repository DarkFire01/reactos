/*
 * PROJECT:     ReactOS Kerberos Security Package
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     KDC discovery, binding cache and transport
 */

#include "kerbp.h"
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windns.h>
#include <lm.h>
#include <dsgetdc.h>

WINE_DEFAULT_DEBUG_CHANNEL(kerberos);

#ifndef DS_FORCE_REDISCOVERY
#define DS_FORCE_REDISCOVERY    0x00000001
#endif
#ifndef DS_KDC_REQUIRED
#define DS_KDC_REQUIRED         0x00000400
#endif
#ifndef DS_IS_DNS_NAME
#define DS_IS_DNS_NAME          0x00020000
#endif
#ifndef DS_RETURN_DNS_NAME
#define DS_RETURN_DNS_NAME      0x40000000
#endif
#ifndef DS_INET_ADDRESS
#define DS_INET_ADDRESS         1
#endif

#define KRB_KDC_PORT            L"88"
#define KRB_MAX_HOSTS           16
#define KRB_DOMAINS_KEY         L"SYSTEM\\CurrentControlSet\\Control\\Lsa\\Kerberos\\Domains"

/* A KDC the package used or was told to use */
typedef struct _KRB_BINDING
{
    LIST_ENTRY Link;
    UNICODE_STRING Realm;
    UNICODE_STRING KdcName;
    UNICODE_STRING KdcAddress;
    ULONG AddressType;
    ULONG Flags;
    ULONG DcFlags;
    ULONG CacheFlags;
    BOOLEAN Pinned;
    LARGE_INTEGER DiscoveryTime;
} KRB_BINDING, *PKRB_BINDING;

/* Binding cache flags reported to klist */
#define KRB_BINDING_ADDED       0x0001
#define KRB_BINDING_PINNED      0x0002

typedef struct _KRB_HOST_LIST
{
    ULONG Count;
    WCHAR Name[KRB_MAX_HOSTS][256];
} KRB_HOST_LIST, *PKRB_HOST_LIST;

static LIST_ENTRY KrbBindings = {&KrbBindings, &KrbBindings};
static BOOLEAN KrbWinsockReady;


NTSTATUS
KrbKdcInitialize(VOID)
{
    WSADATA Data;

    if (KrbWinsockReady)
        return STATUS_SUCCESS;

    if (WSAStartup(MAKEWORD(2, 2), &Data) != 0)
        return STATUS_INTERNAL_ERROR;

    KrbWinsockReady = TRUE;
    return STATUS_SUCCESS;
}


/* BINDING CACHE ************************************************************/

static
VOID
KrbFreeBinding(
    _In_ PKRB_BINDING Binding)
{
    KrbFreeString(&Binding->Realm);
    KrbFreeString(&Binding->KdcName);
    KrbFreeString(&Binding->KdcAddress);
    KrbFree(Binding);
}


/* Caller holds KrbLock */
static
PKRB_BINDING
KrbFindBinding(
    _In_ PCUNICODE_STRING Realm)
{
    PLIST_ENTRY Entry;

    /* A pinned KDC wins over a discovered one */
    for (Entry = KrbBindings.Flink; Entry != &KrbBindings; Entry = Entry->Flink)
    {
        PKRB_BINDING Binding = CONTAINING_RECORD(Entry, KRB_BINDING, Link);

        if (Binding->Pinned && RtlEqualUnicodeString(&Binding->Realm, Realm, TRUE))
            return Binding;
    }

    for (Entry = KrbBindings.Flink; Entry != &KrbBindings; Entry = Entry->Flink)
    {
        PKRB_BINDING Binding = CONTAINING_RECORD(Entry, KRB_BINDING, Link);

        if (RtlEqualUnicodeString(&Binding->Realm, Realm, TRUE))
            return Binding;
    }

    return NULL;
}


static
NTSTATUS
KrbStoreBinding(
    _In_ PCUNICODE_STRING Realm,
    _In_ PCUNICODE_STRING KdcName,
    _In_ PCUNICODE_STRING KdcAddress,
    _In_ ULONG AddressType,
    _In_ ULONG DcFlags,
    _In_ ULONG CacheFlags,
    _In_ BOOLEAN Pinned)
{
    PKRB_BINDING Binding;
    PLIST_ENTRY Entry;
    NTSTATUS Status;

    Binding = KrbAlloc(sizeof(*Binding));
    if (Binding == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Status = KrbDupString(&Binding->Realm, Realm);
    if (NT_SUCCESS(Status))
        Status = KrbDupString(&Binding->KdcName, KdcName);
    if (NT_SUCCESS(Status))
        Status = KrbDupString(&Binding->KdcAddress, KdcAddress);
    if (!NT_SUCCESS(Status))
    {
        KrbFreeBinding(Binding);
        return Status;
    }

    KrbUpcaseString(&Binding->Realm);
    Binding->AddressType = AddressType;
    Binding->DcFlags = DcFlags;
    Binding->CacheFlags = CacheFlags;
    Binding->Pinned = Pinned;
    NtQuerySystemTime(&Binding->DiscoveryTime);

    RtlEnterCriticalSection(&KrbLock);

    /* One entry per realm and kind */
    for (Entry = KrbBindings.Flink; Entry != &KrbBindings;)
    {
        PKRB_BINDING Old = CONTAINING_RECORD(Entry, KRB_BINDING, Link);

        Entry = Entry->Flink;
        if (Old->Pinned == Pinned && RtlEqualUnicodeString(&Old->Realm, &Binding->Realm, TRUE))
        {
            RemoveEntryList(&Old->Link);
            KrbFreeBinding(Old);
        }
    }

    InsertHeadList(&KrbBindings, &Binding->Link);
    RtlLeaveCriticalSection(&KrbLock);
    return STATUS_SUCCESS;
}


NTSTATUS
KrbAddBindingCacheEntry(
    _In_ PCUNICODE_STRING Realm,
    _In_ PCUNICODE_STRING KdcAddress,
    _In_ ULONG AddressType,
    _In_ ULONG Flags,
    _In_ ULONG DcFlags,
    _In_ ULONG CacheFlags)
{
    UNREFERENCED_PARAMETER(Flags);

    if (Realm->Length == 0 || KdcAddress->Length == 0)
        return STATUS_INVALID_PARAMETER;

    return KrbStoreBinding(Realm, KdcAddress, KdcAddress, AddressType, DcFlags,
                           CacheFlags | KRB_BINDING_ADDED, FALSE);
}


NTSTATUS
KrbPinKdc(
    _In_ PCUNICODE_STRING Realm,
    _In_ PCUNICODE_STRING KdcAddress,
    _In_ ULONG DcFlags)
{
    if (Realm->Length == 0 || KdcAddress->Length == 0)
        return STATUS_INVALID_PARAMETER;

    return KrbStoreBinding(Realm, KdcAddress, KdcAddress, DS_INET_ADDRESS, DcFlags,
                           KRB_BINDING_PINNED, TRUE);
}


VOID
KrbPurgeBindingCache(
    _In_ BOOLEAN PinnedToo)
{
    PLIST_ENTRY Entry;

    RtlEnterCriticalSection(&KrbLock);
    for (Entry = KrbBindings.Flink; Entry != &KrbBindings;)
    {
        PKRB_BINDING Binding = CONTAINING_RECORD(Entry, KRB_BINDING, Link);

        Entry = Entry->Flink;
        if (Binding->Pinned != PinnedToo)
            continue;

        RemoveEntryList(&Binding->Link);
        KrbFreeBinding(Binding);
    }
    RtlLeaveCriticalSection(&KrbLock);
}


/* Builds the response in LSA memory, then copies it to the client */
NTSTATUS
KrbQueryBindingCache(
    _Out_ PKERB_QUERY_BINDING_CACHE_RESPONSE *Response,
    _Out_ PULONG ResponseSize,
    _In_ PLSA_CLIENT_REQUEST ClientRequest)
{
    PKERB_QUERY_BINDING_CACHE_RESPONSE Local;
    PKERB_BINDING_CACHE_ENTRY_DATA Entries;
    PLIST_ENTRY Entry;
    PUCHAR ClientBase = NULL;
    PUCHAR Strings;
    ULONG Count = 0;
    ULONG Size;
    ULONG Index = 0;
    NTSTATUS Status;

    *Response = NULL;
    *ResponseSize = 0;

    RtlEnterCriticalSection(&KrbLock);

    Size = sizeof(*Local);
    for (Entry = KrbBindings.Flink; Entry != &KrbBindings; Entry = Entry->Flink)
    {
        PKRB_BINDING Binding = CONTAINING_RECORD(Entry, KRB_BINDING, Link);

        Size += sizeof(*Entries) + Binding->Realm.Length + Binding->KdcAddress.Length +
                Binding->KdcName.Length + 3 * sizeof(WCHAR);
        Count++;
    }

    Local = KrbAlloc(Size);
    if (Local == NULL)
    {
        RtlLeaveCriticalSection(&KrbLock);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    Status = KrbLsa->AllocateClientBuffer(ClientRequest, Size, (PVOID *)&ClientBase);
    if (!NT_SUCCESS(Status))
    {
        RtlLeaveCriticalSection(&KrbLock);
        KrbFree(Local);
        return Status;
    }

    Local->MessageType = KerbQueryBindingCacheMessage;
    Local->CountOfEntries = Count;
    Entries = (PKERB_BINDING_CACHE_ENTRY_DATA)(Local + 1);
    Local->Entries = Count ? (PKERB_BINDING_CACHE_ENTRY_DATA)(ClientBase + sizeof(*Local)) : NULL;
    Strings = (PUCHAR)(Entries + Count);

    for (Entry = KrbBindings.Flink; Entry != &KrbBindings; Entry = Entry->Flink, Index++)
    {
        PKRB_BINDING Binding = CONTAINING_RECORD(Entry, KRB_BINDING, Link);
        PCUNICODE_STRING Sources[3];
        PUNICODE_STRING Targets[3];
        ULONG Part;

        Entries[Index].DiscoveryTime = Binding->DiscoveryTime.QuadPart;
        Entries[Index].AddressType = Binding->AddressType;
        Entries[Index].Flags = Binding->Flags;
        Entries[Index].DcFlags = Binding->DcFlags;
        Entries[Index].CacheFlags = Binding->CacheFlags;

        Sources[0] = &Binding->Realm;
        Sources[1] = &Binding->KdcAddress;
        Sources[2] = &Binding->KdcName;
        Targets[0] = &Entries[Index].RealmName;
        Targets[1] = &Entries[Index].KdcAddress;
        Targets[2] = &Entries[Index].KdcName;

        for (Part = 0; Part < 3; Part++)
        {
            RtlCopyMemory(Strings, Sources[Part]->Buffer, Sources[Part]->Length);
            ((PWCHAR)Strings)[Sources[Part]->Length / sizeof(WCHAR)] = UNICODE_NULL;
            Targets[Part]->Length = Sources[Part]->Length;
            Targets[Part]->MaximumLength = Sources[Part]->Length + sizeof(WCHAR);
            Targets[Part]->Buffer = (PWSTR)(ClientBase + (Strings - (PUCHAR)Local));
            Strings += Sources[Part]->Length + sizeof(WCHAR);
        }
    }

    RtlLeaveCriticalSection(&KrbLock);

    Status = KrbLsa->CopyToClientBuffer(ClientRequest, Size, ClientBase, Local);
    KrbFree(Local);
    if (!NT_SUCCESS(Status))
    {
        KrbLsa->FreeClientBuffer(ClientRequest, ClientBase);
        return Status;
    }

    *Response = (PKERB_QUERY_BINDING_CACHE_RESPONSE)ClientBase;
    *ResponseSize = Size;
    return STATUS_SUCCESS;
}


/* DISCOVERY ****************************************************************/

static
VOID
KrbAddHost(
    _Inout_ PKRB_HOST_LIST Hosts,
    _In_reads_(Chars) PCWSTR Name,
    _In_ ULONG Chars)
{
    ULONG Index;

    while (Chars != 0 && Name[0] == L'\\')
    {
        Name++;
        Chars--;
    }

    if (Chars == 0 || Chars >= ARRAYSIZE(Hosts->Name[0]) || Hosts->Count >= KRB_MAX_HOSTS)
        return;

    for (Index = 0; Index < Hosts->Count; Index++)
    {
        if (_wcsnicmp(Hosts->Name[Index], Name, Chars) == 0 && Hosts->Name[Index][Chars] == UNICODE_NULL)
            return;
    }

    RtlCopyMemory(Hosts->Name[Hosts->Count], Name, Chars * sizeof(WCHAR));
    Hosts->Name[Hosts->Count][Chars] = UNICODE_NULL;
    Hosts->Count++;
}


/* KdcNames under Lsa\Kerberos\Domains\<realm> name KDCs of non Windows realms */
static
VOID
KrbAddRegistryHosts(
    _In_ PCUNICODE_STRING Realm,
    _Inout_ PKRB_HOST_LIST Hosts)
{
    WCHAR Path[512];
    WCHAR Names[1024];
    ULONG Size = sizeof(Names) - 2 * sizeof(WCHAR);
    ULONG Type;
    HKEY Key;
    PWCHAR Name;

    _snwprintf(Path, ARRAYSIZE(Path) - 1, KRB_DOMAINS_KEY L"\\%.*s",
               (int)(Realm->Length / sizeof(WCHAR)), Realm->Buffer);
    Path[ARRAYSIZE(Path) - 1] = UNICODE_NULL;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, Path, 0, KEY_READ, &Key) != ERROR_SUCCESS)
        return;

    RtlZeroMemory(Names, sizeof(Names));
    if (RegQueryValueExW(Key, L"KdcNames", NULL, &Type, (LPBYTE)Names, &Size) == ERROR_SUCCESS &&
        (Type == REG_MULTI_SZ || Type == REG_SZ))
    {
        for (Name = Names; *Name != UNICODE_NULL; Name += wcslen(Name) + 1)
            KrbAddHost(Hosts, Name, (ULONG)wcslen(Name));
    }

    RegCloseKey(Key);
}


static
VOID
KrbAddLocatorHosts(
    _In_ PCUNICODE_STRING Realm,
    _In_ BOOLEAN Rediscover,
    _Inout_ PKRB_HOST_LIST Hosts)
{
    PDOMAIN_CONTROLLER_INFOW Info = NULL;
    WCHAR Domain[256];
    ULONG Flags = DS_KDC_REQUIRED | DS_IS_DNS_NAME | DS_RETURN_DNS_NAME;

    if (Realm->Length / sizeof(WCHAR) >= ARRAYSIZE(Domain))
        return;

    RtlCopyMemory(Domain, Realm->Buffer, Realm->Length);
    Domain[Realm->Length / sizeof(WCHAR)] = UNICODE_NULL;

    if (Rediscover)
        Flags |= DS_FORCE_REDISCOVERY;

    if (DsGetDcNameW(NULL, Domain, NULL, NULL, Flags, &Info) != ERROR_SUCCESS || Info == NULL)
        return;

    if (Info->DomainControllerName != NULL)
        KrbAddHost(Hosts, Info->DomainControllerName, (ULONG)wcslen(Info->DomainControllerName));
    if (Info->DomainControllerAddress != NULL)
        KrbAddHost(Hosts, Info->DomainControllerAddress, (ULONG)wcslen(Info->DomainControllerAddress));

    NetApiBufferFree(Info);
}


static
VOID
KrbAddSrvHosts(
    _In_ PCWSTR Prefix,
    _In_ PCUNICODE_STRING Realm,
    _Inout_ PKRB_HOST_LIST Hosts)
{
    PDNS_RECORDW Records = NULL;
    PDNS_RECORDW Record;
    WCHAR Query[300];

    _snwprintf(Query, ARRAYSIZE(Query) - 1, L"%s%.*s", Prefix,
               (int)(Realm->Length / sizeof(WCHAR)), Realm->Buffer);
    Query[ARRAYSIZE(Query) - 1] = UNICODE_NULL;

    if (DnsQuery_W(Query, DNS_TYPE_SRV, DNS_QUERY_STANDARD, NULL, &Records, NULL) != ERROR_SUCCESS)
        return;

    /* Lowest priority first, the resolver keeps weight order inside one */
    for (Record = Records; Record != NULL; Record = Record->pNext)
    {
        PDNS_RECORDW Best = NULL;
        PDNS_RECORDW Scan;

        for (Scan = Records; Scan != NULL; Scan = Scan->pNext)
        {
            if (Scan->wType != DNS_TYPE_SRV || Scan->Data.SRV.pNameTarget == NULL)
                continue;
            if (Scan->Data.SRV.wPort == 0xFFFF)
                continue;
            if (Best == NULL || Scan->Data.SRV.wPriority < Best->Data.SRV.wPriority)
                Best = Scan;
        }

        if (Best == NULL)
            break;

        KrbAddHost(Hosts, Best->Data.SRV.pNameTarget, (ULONG)wcslen(Best->Data.SRV.pNameTarget));
        Best->Data.SRV.wPort = 0xFFFF;
    }

    DnsRecordListFree(Records, DnsFreeRecordList);
}


static
VOID
KrbCollectHosts(
    _In_ PCUNICODE_STRING Realm,
    _In_ BOOLEAN Rediscover,
    _Out_ PKRB_HOST_LIST Hosts)
{
    PKRB_BINDING Binding;

    RtlZeroMemory(Hosts, sizeof(*Hosts));

    if (!Rediscover)
    {
        RtlEnterCriticalSection(&KrbLock);
        Binding = KrbFindBinding(Realm);
        if (Binding != NULL)
            KrbAddHost(Hosts, Binding->KdcAddress.Buffer, Binding->KdcAddress.Length / sizeof(WCHAR));
        RtlLeaveCriticalSection(&KrbLock);
    }

    KrbAddRegistryHosts(Realm, Hosts);
    KrbAddLocatorHosts(Realm, Rediscover, Hosts);
    KrbAddSrvHosts(L"_kerberos._tcp.dc._msdcs.", Realm, Hosts);
    KrbAddSrvHosts(L"_kerberos._tcp.", Realm, Hosts);
    KrbAddSrvHosts(L"_kerberos._udp.", Realm, Hosts);
}


/* TRANSPORT ****************************************************************/

static
BOOLEAN
KrbWaitSocket(
    _In_ SOCKET Socket,
    _In_ BOOLEAN Write)
{
    struct timeval Timeout;
    fd_set Set;

    FD_ZERO(&Set);
    FD_SET(Socket, &Set);
    Timeout.tv_sec = max(KrbParams.KdcWaitTime, 1);
    Timeout.tv_usec = 0;

    if (Write)
        return select(0, NULL, &Set, NULL, &Timeout) == 1;

    return select(0, &Set, NULL, NULL, &Timeout) == 1;
}


static
BOOLEAN
KrbSendAll(
    _In_ SOCKET Socket,
    _In_reads_bytes_(Length) const UCHAR *Data,
    _In_ ULONG Length)
{
    while (Length != 0)
    {
        int Sent;

        if (!KrbWaitSocket(Socket, TRUE))
            return FALSE;

        Sent = send(Socket, (const char *)Data, (int)min(Length, 0x10000), 0);
        if (Sent <= 0)
            return FALSE;

        Data += Sent;
        Length -= Sent;
    }

    return TRUE;
}


static
BOOLEAN
KrbRecvAll(
    _In_ SOCKET Socket,
    _Out_writes_bytes_(Length) PUCHAR Data,
    _In_ ULONG Length)
{
    while (Length != 0)
    {
        int Got;

        if (!KrbWaitSocket(Socket, FALSE))
            return FALSE;

        Got = recv(Socket, (char *)Data, (int)min(Length, 0x10000), 0);
        if (Got <= 0)
            return FALSE;

        Data += Got;
        Length -= Got;
    }

    return TRUE;
}


static
NTSTATUS
KrbSendTcp(
    _In_ const ADDRINFOW *Address,
    _In_ const KRB_DATA *Request,
    _Out_ PKRB_DATA Reply)
{
    SOCKET Socket;
    UCHAR Prefix[4];
    ULONG Length;
    u_long NonBlocking = 1;
    NTSTATUS Status = STATUS_NO_LOGON_SERVERS;

    Socket = socket(Address->ai_family, SOCK_STREAM, IPPROTO_TCP);
    if (Socket == INVALID_SOCKET)
        return STATUS_NO_LOGON_SERVERS;

    ioctlsocket(Socket, FIONBIO, &NonBlocking);
    if (connect(Socket, Address->ai_addr, (int)Address->ai_addrlen) != 0 &&
        WSAGetLastError() != WSAEWOULDBLOCK)
    {
        closesocket(Socket);
        return STATUS_NO_LOGON_SERVERS;
    }

    Prefix[0] = (UCHAR)(Request->Length >> 24);
    Prefix[1] = (UCHAR)(Request->Length >> 16);
    Prefix[2] = (UCHAR)(Request->Length >> 8);
    Prefix[3] = (UCHAR)Request->Length;

    if (KrbSendAll(Socket, Prefix, sizeof(Prefix)) &&
        KrbSendAll(Socket, Request->Data, Request->Length) &&
        KrbRecvAll(Socket, Prefix, sizeof(Prefix)))
    {
        Length = ((ULONG)Prefix[0] << 24) | ((ULONG)Prefix[1] << 16) |
                 ((ULONG)Prefix[2] << 8) | Prefix[3];

        if (Length == 0 || Length > KrbParams.MaxTcpPacketSize)
        {
            Status = STATUS_INVALID_BUFFER_SIZE;
        }
        else
        {
            Reply->Data = KrbAlloc(Length);
            if (Reply->Data == NULL)
            {
                Status = STATUS_INSUFFICIENT_RESOURCES;
            }
            else if (KrbRecvAll(Socket, Reply->Data, Length))
            {
                Reply->Length = Length;
                Status = STATUS_SUCCESS;
            }
            else
            {
                KrbFree(Reply->Data);
                Reply->Data = NULL;
            }
        }
    }

    closesocket(Socket);
    return Status;
}


static
NTSTATUS
KrbSendUdp(
    _In_ const ADDRINFOW *Address,
    _In_ const KRB_DATA *Request,
    _Out_ PKRB_DATA Reply)
{
    SOCKET Socket;
    PUCHAR Buffer;
    int Got;
    NTSTATUS Status = STATUS_NO_LOGON_SERVERS;

    Socket = socket(Address->ai_family, SOCK_DGRAM, IPPROTO_UDP);
    if (Socket == INVALID_SOCKET)
        return STATUS_NO_LOGON_SERVERS;

    Buffer = KrbAlloc(0x10000);
    if (Buffer == NULL)
    {
        closesocket(Socket);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    if (sendto(Socket, (const char *)Request->Data, (int)Request->Length, 0,
               Address->ai_addr, (int)Address->ai_addrlen) == (int)Request->Length &&
        KrbWaitSocket(Socket, FALSE))
    {
        Got = recv(Socket, (char *)Buffer, 0x10000, 0);
        if (Got > 0)
        {
            Reply->Data = KrbAlloc(Got);
            if (Reply->Data != NULL)
            {
                RtlCopyMemory(Reply->Data, Buffer, Got);
                Reply->Length = Got;
                Status = STATUS_SUCCESS;
            }
            else
            {
                Status = STATUS_INSUFFICIENT_RESOURCES;
            }
        }
    }

    KrbFree(Buffer);
    closesocket(Socket);
    return Status;
}


/* A KRB-ERROR saying the reply was too big for a datagram */
static
BOOLEAN
KrbIsTooBig(
    _In_ const KRB_DATA *Reply)
{
    KRB_ERROR Error;

    return NT_SUCCESS(KrbDecodeError(Reply, &Error)) && Error.Code == KRB_ERR_RESPONSE_TOO_BIG;
}


static
NTSTATUS
KrbSendToHost(
    _In_ PCWSTR Host,
    _In_ const KRB_DATA *Request,
    _In_ BOOLEAN ForceTcp,
    _Out_ PKRB_DATA Reply,
    _Out_writes_(AddressChars) PWSTR AddressText,
    _In_ ULONG AddressChars)
{
    ADDRINFOW Hints;
    PADDRINFOW Addresses = NULL;
    PADDRINFOW Address;
    WCHAR Name[256];
    PCWSTR Port = KRB_KDC_PORT;
    PWCHAR Colon;
    BOOLEAN UseUdp;
    NTSTATUS Status = STATUS_NO_LOGON_SERVERS;

    wcsncpy(Name, Host, ARRAYSIZE(Name) - 1);
    Name[ARRAYSIZE(Name) - 1] = UNICODE_NULL;

    /* host:port, but leave bare IPv6 literals alone */
    Colon = wcsrchr(Name, L':');
    if (Colon != NULL && wcschr(Name, L':') == Colon)
    {
        *Colon = UNICODE_NULL;
        Port = Colon + 1;
    }

    RtlZeroMemory(&Hints, sizeof(Hints));
    Hints.ai_family = AF_UNSPEC;
    if (GetAddrInfoW(Name, Port, &Hints, &Addresses) != 0)
        return STATUS_NO_LOGON_SERVERS;

    /* MaxPacketSize 0 means every request goes over TCP */
    UseUdp = !ForceTcp && Request->Length <= KrbParams.MaxPacketSize;

    for (Address = Addresses; Address != NULL; Address = Address->ai_next)
    {
        if (Address->ai_family != AF_INET && Address->ai_family != AF_INET6)
            continue;

        RtlZeroMemory(Reply, sizeof(*Reply));
        if (UseUdp)
        {
            Status = KrbSendUdp(Address, Request, Reply);
            if (NT_SUCCESS(Status) && KrbIsTooBig(Reply))
            {
                KrbFreeData(Reply);
                Status = KrbSendTcp(Address, Request, Reply);
            }
        }
        else
        {
            Status = KrbSendTcp(Address, Request, Reply);
        }

        if (NT_SUCCESS(Status))
        {
            DWORD Chars = AddressChars;

            if (WSAAddressToStringW(Address->ai_addr, (DWORD)Address->ai_addrlen, NULL,
                                    AddressText, &Chars) != 0)
            {
                wcsncpy(AddressText, Name, AddressChars - 1);
                AddressText[AddressChars - 1] = UNICODE_NULL;
            }
            break;
        }
    }

    FreeAddrInfoW(Addresses);
    return Status;
}


NTSTATUS
KrbCallKdc(
    _In_ PCUNICODE_STRING Realm,
    _In_ const KRB_DATA *Request,
    _Out_ PKRB_DATA Reply,
    _In_ BOOLEAN ForceTcp)
{
    PKRB_HOST_LIST Hosts;
    WCHAR AddressText[128];
    ULONG Round;
    ULONG Index;
    NTSTATUS Status = STATUS_NO_LOGON_SERVERS;

    RtlZeroMemory(Reply, sizeof(*Reply));

    if (Realm->Length == 0)
        return STATUS_NO_LOGON_SERVERS;

    Status = KrbKdcInitialize();
    if (!NT_SUCCESS(Status))
        return Status;

    Hosts = KrbAlloc(sizeof(*Hosts));
    if (Hosts == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    /* Second round forces the locator to look again */
    for (Round = 0; Round < 2 && !NT_SUCCESS(Status); Round++)
    {
        ULONG Try;

        KrbCollectHosts(Realm, Round != 0, Hosts);
        TRACE("Realm %wZ round %lu: %lu KDC names\n", Realm, Round, Hosts->Count);

        for (Try = 0; Try < KrbParams.KdcSendRetries && !NT_SUCCESS(Status); Try++)
        {
            for (Index = 0; Index < Hosts->Count; Index++)
            {
                Status = KrbSendToHost(Hosts->Name[Index], Request, ForceTcp, Reply,
                                       AddressText, ARRAYSIZE(AddressText));
                if (NT_SUCCESS(Status))
                {
                    UNICODE_STRING Name;

                    RtlInitUnicodeString(&Name, Hosts->Name[Index]);
                    KrbStoreBinding(Realm, &Name, &Name, DS_INET_ADDRESS, 0, 0, FALSE);
                    TRACE("KDC %S (%S) answered for %wZ\n", Hosts->Name[Index], AddressText, Realm);
                    break;
                }
            }
        }
    }

    KrbFree(Hosts);
    return NT_SUCCESS(Status) ? STATUS_SUCCESS : STATUS_NO_LOGON_SERVERS;
}
