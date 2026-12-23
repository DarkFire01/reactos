/* Exercise IPv4 datagram routing without a live adapter. */

#include "precomp.h"
#include <ntifs.h>
#include <stdio.h>
#include <stdlib.h>

static ULONG Checks;
#define CHECK(Condition) do { Checks++; if (!(Condition)) { \
    printf("Failed at line %d: %s\n", __LINE__, #Condition); exit(1); } } while (0)

LIST_ENTRY InterfaceListHead;
KSPIN_LOCK InterfaceListLock;
PIP_INTERFACE Loopback;
static NEIGHBOR_CACHE_ENTRY Peer;

/* Unexpected calls outside the route lookup must fail the test. */
#undef LockObject
#undef UnlockObject
#define LockObject(Object) abort()
#define UnlockObject(Object) abort()
#define ExAllocatePoolWithTag(Type, Size, Tag) (abort(), NULL)
#define ExFreePoolWithTag(Object, Tag) abort()
#define TcpipInterlockedInsertTailList(Head, Entry, Lock) abort()
#define TcpipInitializeSpinLock(Lock) abort()
#define RtlUnicodeToMultiByteN(...) (abort(), STATUS_UNSUCCESSFUL)
#define DbgPrint(...) abort()
#include "../ip/network/address.c"
#include "../ip/network/interface.c"
#include "../ip/network/router.c"
#include "../ip/transport/datagram/datagram.c"

VOID
TcpipAcquireSpinLock(
    _Inout_ PKSPIN_LOCK Lock,
    _Out_ PKIRQL Irql)
{
    *Irql = PASSIVE_LEVEL;
    *Lock = 1;
}

VOID
TcpipReleaseSpinLock(
    _Inout_ PKSPIN_LOCK Lock,
    _In_ KIRQL Irql)
{
    *Lock = 0;
}

PNEIGHBOR_CACHE_ENTRY
NBFindOrCreateNeighbor(
    _In_ PIP_INTERFACE Interface,
    _In_ PIP_ADDRESS Address,
    _In_ BOOLEAN NoTimeout)
{
    Peer.Interface = Interface;
    Peer.Address = *Address;
    return &Peer;
}

static
VOID
AddInterface(
    _Out_ PIP_INTERFACE Interface,
    _In_ ULONG Index,
    _In_ ULONG Address)
{
    RtlZeroMemory(Interface, sizeof(*Interface));
    Interface->Index = Index;
    AddrInitIPv4(&Interface->Unicast, DH2N(Address));
    AddrInitIPv4(&Interface->Netmask, DH2N(0xffffff00));
    AddrInitIPv4(&Interface->Broadcast, DH2N(Address | 0xff));
    InsertTailList(&InterfaceListHead, &Interface->ListEntry);
}

static
VOID
AddGateway(
    _In_ PIP_INTERFACE Interface,
    _In_ ULONG Address,
    _Out_ PNEIGHBOR_CACHE_ENTRY Gateway,
    _Out_ PFIB_ENTRY Route)
{
    RtlZeroMemory(Gateway, sizeof(*Gateway));
    Gateway->Interface = Interface;
    Gateway->State = NUD_PERMANENT;
    AddrInitIPv4(&Gateway->Address, DH2N(Address));
    RtlZeroMemory(Route, sizeof(*Route));
    AddrInitIPv4(&Route->NetworkAddress, 0);
    AddrInitIPv4(&Route->Netmask, 0);
    Route->Router = Gateway;
    InsertTailList(&FIBListHead, &Route->ListEntry);
}

int
main(VOID)
{
    IP_INTERFACE First, Second;
    NEIGHBOR_CACHE_ENTRY Gateway1, Gateway2;
    FIB_ENTRY Route1, Route2;
    ADDRESS_FILE Socket = {0};
    TCPIP_DGRAM_SEND_INFO Info = {0};
    IP_ADDRESS Local, Remote;
    PNEIGHBOR_CACHE_ENTRY Hop;

    InitializeListHead(&InterfaceListHead);
    InitializeListHead(&FIBListHead);
    AddInterface(&First, 1, 0xc0000202);
    AddInterface(&Second, 2, 0xc6336402);
    AddGateway(&First, 0xc0000201, &Gateway1, &Route1);

    /* A bound socket cannot borrow the other adapter's default route. */
    Socket.Address = Second.Unicast;
    AddrInitIPv4(&Remote, DH2N(0xcb007108));
    CHECK(DGSelectSendRoute(&Socket, NULL, &Remote, &Local, &Hop) == STATUS_NETWORK_UNREACHABLE);
    CHECK(Hop == NULL);
    AddGateway(&Second, 0xc6336401, &Gateway2, &Route2);
    CHECK(DGSelectSendRoute(&Socket, NULL, &Remote, &Local, &Hop) == STATUS_SUCCESS);
    CHECK(Hop == &Gateway2);
    CHECK(AddrIsEqual(&Local, &Second.Unicast));

    AddrInitIPv4(&Remote, DH2N(0xc6336407));
    CHECK(DGSelectSendRoute(&Socket, NULL, &Remote, &Local, &Hop) == STATUS_SUCCESS);
    CHECK(Hop == &Peer && Hop->Interface == &Second);
    CHECK(AddrIsEqual(&Hop->Address, &Remote));
    CHECK(AddrIsEqual(&Local, &Second.Unicast));

    /* An interface hint also applies to limited broadcasts. */
    AddrInitIPv4(&Socket.Address, 0);
    AddrInitIPv4(&Remote, 0xffffffff);
    Info.Fields = TCPIP_DGRAM_SEND_SOURCE;
    Info.AddressType = TDI_ADDRESS_TYPE_IP;
    Info.InterfaceIndex = 2;
    CHECK(DGSelectSendRoute(&Socket, &Info, &Remote, &Local, &Hop) == STATUS_SUCCESS);
    CHECK(Hop == &Peer && Hop->Interface == &Second);
    CHECK(AddrIsEqual(&Hop->Address, &Remote));
    CHECK(AddrIsEqual(&Local, &Second.Unicast));

    AddrInitIPv4(&Remote, DH2N(0xcb007108));
    CHECK(DGSelectSendRoute(&Socket, &Info, &Remote, &Local, &Hop) == STATUS_SUCCESS);
    CHECK(Hop == &Gateway2);
    RtlCopyMemory(Info.SourceAddress, &First.Unicast.Address.IPv4Address, sizeof(ULONG));
    CHECK(DGSelectSendRoute(&Socket, &Info, &Remote, &Local, &Hop) == STATUS_INVALID_PARAMETER);
    CHECK(Hop == NULL);
    Info.InterfaceIndex = 0;
    CHECK(DGSelectSendRoute(&Socket, &Info, &Remote, &Local, &Hop) == STATUS_SUCCESS);
    CHECK(Hop == &Gateway1 && AddrIsEqual(&Local, &First.Unicast));
    CHECK(DGSelectSendRoute(&Socket, NULL, &Remote, &Local, &Hop) == STATUS_SUCCESS);
    CHECK(Hop == &Gateway1 && AddrIsEqual(&Local, &First.Unicast));
    CHECK(!FIBLock && !InterfaceListLock);
    printf("%lu routing checks passed\n", Checks);
    return 0;
}
