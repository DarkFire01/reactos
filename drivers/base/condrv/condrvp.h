/*
 * PROJECT:     ReactOS Console Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Private definitions of the console driver
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#ifndef _CONDRVP_H_
#define _CONDRVP_H_

#include <ntifs.h>
#include <ndk/obfuncs.h>
#include <ndk/psfuncs.h>
#include <ndk/rtltypes.h>
#include <pseh/pseh2.h>
#include <string.h>

#include <condrv/ntddcon.h>

/* Kernel exports the public headers do not declare */
PVOID NTAPI PsGetProcessWow64Process(_In_ PEPROCESS Process);
PVOID NTAPI PsGetProcessPeb(_In_ PEPROCESS Process);
PCHAR NTAPI PsGetProcessImageFileName(_In_ PEPROCESS Process);
PVOID NTAPI PsGetCurrentServerSilo(VOID);
BOOLEAN NTAPI PsIsCurrentThreadInServerSilo(VOID);
NTSTATUS NTAPI PsAcquireProcessExitSynchronization(_In_ PEPROCESS Process);
VOID NTAPI PsReleaseProcessExitSynchronization(_In_ PEPROCESS Process);
NTSTATUS NTAPI RtlSetSystemGlobalData(_In_ ULONG DataId, _In_reads_bytes_(Size) PVOID Buffer, _In_ ULONG Size);
NTSTATUS NTAPI BgkGetConsoleState(_Out_ PVOID ConsoleState);
NTSTATUS NTAPI BgkDisplayCharacter(_In_ USHORT Character, _In_ ULONG Column, _In_ ULONG Row, _In_ ULONG TextColor, _In_ ULONG BackColor);
NTSTATUS NTAPI BgkSetCursor(_In_ ULONG Column, _In_ ULONG Row, _In_ ULONG Height);

#if (NTDDI_VERSION < NTDDI_WIN7)
LONG_PTR FASTCALL ObfReferenceObjectWithTag(_In_ PVOID Object, _In_ ULONG Tag);
LONG_PTR FASTCALL ObfDereferenceObjectWithTag(_In_ PVOID Object, _In_ ULONG Tag);
#define ObReferenceObjectWithTag ObfReferenceObjectWithTag
#define ObDereferenceObjectWithTag ObfDereferenceObjectWithTag
#endif

/* The kernel push lock routines take the lock as a pointer sized value */
typedef ULONG_PTR CONDRV_PUSH_LOCK, *PCONDRV_PUSH_LOCK;

#ifndef PROCESS_QUERY_LIMITED_INFORMATION
#define PROCESS_QUERY_LIMITED_INFORMATION   0x1000
#endif

#ifndef FO_INDIRECT_WAIT_OBJECT
#define FO_INDIRECT_WAIT_OBJECT     0x10000000
#endif

/* RtlSetSystemGlobalData id of the console flags in SharedDataFlags */
#define CONDRV_GLOBAL_CONSOLE_FLAGS     14
#define CONDRV_SHARED_FLAG_SET          0x40000000
#define CONDRV_SHARED_FLAG_CLEAR        0x80000000
#define CONDRV_SHARED_BROKER_BIT        6

/* Pool tags */
#define CONDRV_TAG_SERVER       'eSdC'
#define CONDRV_TAG_CONNECTION   'oCdC'
#define CONDRV_TAG_CLIENT       'lCdC'
#define CONDRV_TAG_CONTEXT      'cCdC'
#define CONDRV_TAG_REFERENCE    'fRdC'
#define CONDRV_TAG_BROKER       'rBdC'
#define CONDRV_TAG_DISPLAY      'iDdC'
#define CONDRV_TAG_SILO         'olsB'

/* Access rights a console client may ask for, everything else is refused */
#define CONDRV_CLIENT_ACCESS_DENIED_MASK    0xFFEDFE40

/* Messages that read their sizes from a non pageable mapping */
#define CONDRV_MAPPING_PRIORITY     (NormalPagePriority | MdlMappingNoExecute)

/* Number of lists the messages a server has read are spread over */
#define CONDRV_ACTIVE_LISTS     5

/* Sizes of the process parameter blocks the console handle is read from */
#ifdef _WIN64
#define CONDRV_PROCESS_PARAMETERS_SIZE      0x450
#else
#define CONDRV_PROCESS_PARAMETERS_SIZE      0x2C8
#endif
#define CONDRV_PROCESS_PARAMETERS32_SIZE    0x2C8

/* PEB32.ProcessParameters and RTL_USER_PROCESS_PARAMETERS32.ConsoleHandle */
#define CONDRV_PEB32_PARAMETERS_OFFSET      0x10
#define CONDRV_PARAMETERS32_CONSOLE_OFFSET  0x10

typedef enum _CONDRV_OBJECT_KIND
{
    ConDrvServerObject = 1,
    ConDrvConnectionObject,
    ConDrvClientObject,
    ConDrvReferenceObject,
    ConDrvBrokerObject,
    ConDrvDisplayObject
} CONDRV_OBJECT_KIND;

/* Message queue between clients and the server or broker that owns it */
typedef struct _CONDRV_IO_QUEUE
{
    PCONDRV_PUSH_LOCK Lock;
    BOOLEAN Connected;
    PIRP ReadIrp;
    LIST_ENTRY NewIoList;
    LIST_ENTRY ActiveIoList[CONDRV_ACTIVE_LISTS];
} CONDRV_IO_QUEUE, *PCONDRV_IO_QUEUE;

/* Set by IOCTL_CONDRV_ALLOW_VIA_UIACCESS */
#define CONDRV_SERVER_ALLOW_UIACCESS    0x00000001

/* Reference count bit held while the last client drains the queue */
#define CONDRV_SERVER_RUNDOWN   ((LONG64)0x8000000000000000ULL)

typedef struct _CONDRV_CONNECTION *PCONDRV_CONNECTION;

typedef struct _CONDRV_SERVER
{
    CONDRV_OBJECT_KIND Kind;
    LIST_ENTRY GlobalLink;
    volatile LONG64 References;
    PFILE_OBJECT FileObject;
    CONDRV_PUSH_LOCK Lock;
    ULONG Flags;
    PSECURITY_DESCRIPTOR SecurityDescriptor;
    CONDRV_IO_QUEUE Queue;
    HANDLE ServerProcessId;
    PKEVENT InputEvent;
    LIST_ENTRY Connections;

    /* Shared connection used by kernel mode clients */
    CONDRV_PUSH_LOCK KernelLock;
    PCONDRV_CONNECTION KernelConnection;
    struct _CONDRV_KERNEL_REQUEST *KernelRequest;
    LIST_ENTRY KernelWaiters;
    SIZE_T KernelUsers;
} CONDRV_SERVER, *PCONDRV_SERVER;

typedef struct _CONDRV_CONNECTION
{
    CONDRV_OBJECT_KIND Kind;
    LIST_ENTRY ServerLink;
    PCONDRV_SERVER Server;
    PEPROCESS Process;
    CD_CONNECTION_INFORMATION Info;
} CONDRV_CONNECTION;

/* Client flags */
#define CONDRV_CLIENT_KERNEL_CONNECTION     0x00000001
#define CONDRV_CLIENT_SERVER_OBJECT         0x00000002

typedef struct _CONDRV_CLIENT
{
    CONDRV_OBJECT_KIND Kind;
    PCONDRV_SERVER Server;
    ULONG_PTR Object;
    PKEVENT InputEvent;
    ULONG Flags;
} CONDRV_CLIENT, *PCONDRV_CLIENT;

typedef struct _CONDRV_REFERENCE
{
    CONDRV_OBJECT_KIND Kind;
    PCONDRV_SERVER Server;
} CONDRV_REFERENCE, *PCONDRV_REFERENCE;

typedef struct _CONDRV_BROKER
{
    CONDRV_OBJECT_KIND Kind;
    LIST_ENTRY GlobalLink;
    volatile LONG64 References;
    CONDRV_PUSH_LOCK Lock;
    CONDRV_IO_QUEUE Queue;
    PVOID Silo;
} CONDRV_BROKER, *PCONDRV_BROKER;

typedef struct _CONDRV_DISPLAY
{
    CONDRV_OBJECT_KIND Kind;
} CONDRV_DISPLAY, *PCONDRV_DISPLAY;

/* Where a client message goes, resolved per request */
typedef struct _CONDRV_TARGET
{
    ULONG_PTR Process;
    ULONG_PTR Object;
    PCONDRV_SERVER Server;
    PFILE_OBJECT File;
} CONDRV_TARGET, *PCONDRV_TARGET;

/* Boot graphics console state filled by BgkGetConsoleState */
typedef struct _CONDRV_DISPLAY_STATE
{
    ULONG Reserved[2];
    CD_IO_DISPLAY_SIZE Size;
    CD_IO_FONT_SIZE Font;
} CONDRV_DISPLAY_STATE, *PCONDRV_DISPLAY_STATE;

typedef struct _CONDRV_GLOBALS
{
    PDEVICE_OBJECT DeviceObject;
    CONDRV_PUSH_LOCK ServerListLock;
    LIST_ENTRY ServerList;
    CONDRV_PUSH_LOCK BrokerListLock;
    LIST_ENTRY BrokerList;
    RTL_RUN_ONCE DisplayOnce;
    CONDRV_DISPLAY_STATE DisplayState;
} CONDRV_GLOBALS;

extern CONDRV_GLOBALS ConDrvGlobals;
extern const GENERIC_MAPPING ConDrvGenericMapping;

/*
 * Per message state lives in the IRP tail and in the stack location below the
 * current one, which becomes current once the message is queued.
 */
#define ConDrvIrpProcess(Irp)       (*(PULONG_PTR)&(Irp)->Tail.Overlay.DriverContext[0])
#define ConDrvIrpFile(Irp)          (*(PFILE_OBJECT *)&(Irp)->Tail.Overlay.DriverContext[1])
#define ConDrvIrpIdentifier(Irp)    ((PLUID)&(Irp)->Tail.Overlay.DriverContext[2])
#define ConDrvIrpOwner(Irp)         ((Irp)->Tail.Overlay.DriverContext[0])

#define ConDrvIoQueue(Stack)        ((PCONDRV_IO_QUEUE)(Stack)->Parameters.Others.Argument1)
#define ConDrvIoObject(Stack)       ((ULONG_PTR)(Stack)->Parameters.Others.Argument2)
#define ConDrvIoInput(Stack)        ((PMDL)(Stack)->Parameters.Others.Argument3)
#define ConDrvIoOutput(Stack)       ((PMDL)(Stack)->Parameters.Others.Argument4)

/* condrv.c */

BOOLEAN
ConDrvAcquireLock(
    _In_ PCONDRV_PUSH_LOCK Lock,
    _In_ BOOLEAN Exclusive);

VOID
ConDrvReleaseLock(
    _In_ PCONDRV_PUSH_LOCK Lock,
    _In_ BOOLEAN Exclusive,
    _In_ BOOLEAN LeaveRegion);

NTSTATUS
ConDrvFinishIrp(
    _Inout_ PIRP Irp,
    _In_ NTSTATUS Status,
    _In_ ULONG_PTR Information);

PEPROCESS
ConDrvRequestorProcess(
    _In_ PIRP Irp);

PFILE_FULL_EA_INFORMATION
ConDrvFindEa(
    _In_opt_ PVOID EaBuffer,
    _In_z_ PCSTR Name);

NTSTATUS
ConDrvDescribeEa(
    _In_ PIRP Irp,
    _In_z_ PCSTR Name,
    _Out_ PMDL *Mdl);

PVOID
ConDrvFileObjectContext(
    _In_opt_ PFILE_OBJECT FileObject,
    _In_ CONDRV_OBJECT_KIND Kind);

PIRP
ConDrvAllocateMessageIrp(
    _In_ PIRP FallbackIrp);

NTSTATUS
NTAPI
ConDrvFreeMessageIrp(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_opt_ PVOID Context);

/* ioqueue.c */

VOID
ConDrvInitializeQueue(
    _Out_ PCONDRV_IO_QUEUE Queue,
    _In_ PCONDRV_PUSH_LOCK Lock);

VOID
ConDrvPrepareIo(
    _Inout_ PIRP Irp,
    _In_ PCONDRV_IO_QUEUE Queue,
    _In_ UCHAR Function,
    _In_ ULONG_PTR Process,
    _In_ ULONG_PTR Object,
    _In_opt_ PMDL InputMdl,
    _In_opt_ PMDL OutputMdl);

NTSTATUS
ConDrvQueueIo(
    _Inout_ PIRP Irp,
    _In_opt_ PFILE_OBJECT File);

NTSTATUS
ConDrvWaitForIo(
    _In_ PCONDRV_IO_QUEUE Queue,
    _Inout_ PIRP Irp);

NTSTATUS
ConDrvCompleteIo(
    _In_ PCONDRV_IO_QUEUE Queue,
    _In_ KPROCESSOR_MODE PreviousMode,
    _In_reads_bytes_(Length) PVOID Buffer,
    _In_ ULONG Length);

NTSTATUS
ConDrvReadInput(
    _In_ PCONDRV_IO_QUEUE Queue,
    _In_ KPROCESSOR_MODE PreviousMode,
    _In_reads_bytes_(Length) PVOID Buffer,
    _In_ ULONG Length,
    _Out_opt_ PULONG_PTR Transferred);

NTSTATUS
ConDrvWriteOutput(
    _In_ PCONDRV_IO_QUEUE Queue,
    _In_ KPROCESSOR_MODE PreviousMode,
    _In_reads_bytes_(Length) PVOID Buffer,
    _In_ ULONG Length,
    _Out_opt_ PULONG_PTR Transferred);

VOID
ConDrvDisconnectQueue(
    _In_ PCONDRV_IO_QUEUE Queue);

VOID
ConDrvFinishIo(
    _Inout_ PIRP Irp,
    _In_ NTSTATUS Status,
    _In_ ULONG_PTR Information);

VOID
ConDrvFreeMdlChain(
    _In_opt_ PMDL Mdl);

NTSTATUS
ConDrvLockBuffers(
    _Out_ PMDL *Chain,
    _In_reads_(Count) PCD_IO_BUFFER Buffers,
    _In_ ULONG Count,
    _In_ KPROCESSOR_MODE AccessMode,
    _In_ LOCK_OPERATION Operation);

/* server.c */

NTSTATUS
ConDrvOpenServer(
    _Inout_ PIRP Irp,
    _In_ ULONG Parameter);

NTSTATUS
ConDrvOpenReference(
    _Inout_ PIRP Irp,
    _In_ ULONG Parameter);

VOID
ConDrvReferenceServer(
    _In_ PCONDRV_SERVER Server);

VOID
ConDrvReleaseServer(
    _In_ PCONDRV_SERVER Server);

NTSTATUS
ConDrvCheckServerAccess(
    _In_ PCONDRV_SERVER Server,
    _In_ PSECURITY_SUBJECT_CONTEXT Subject,
    _In_ KPROCESSOR_MODE AccessMode);

NTSTATUS
ConDrvAssignServerSecurity(
    _Out_ PSECURITY_DESCRIPTOR *Descriptor,
    _In_ PACCESS_STATE AccessState);

NTSTATUS
ConDrvServerIoctl(
    _In_ PCONDRV_SERVER Server,
    _Inout_ PIRP Irp);

BOOLEAN
ConDrvServerFastIoctl(
    _In_ PCONDRV_SERVER Server,
    _In_opt_ PVOID InputBuffer,
    _In_ ULONG InputLength,
    _In_opt_ PVOID OutputBuffer,
    _In_ ULONG OutputLength,
    _In_ ULONG IoControlCode,
    _Out_ PIO_STATUS_BLOCK IoStatus);

NTSTATUS
ConDrvServerCleanup(
    _In_ PCONDRV_SERVER Server,
    _Inout_ PIRP Irp);

NTSTATUS
ConDrvServerClose(
    _In_ PCONDRV_SERVER Server,
    _Inout_ PIRP Irp);

NTSTATUS
ConDrvServerQuerySecurity(
    _In_ PCONDRV_SERVER Server,
    _Inout_ PIRP Irp);

NTSTATUS
ConDrvServerSetSecurity(
    _In_ PCONDRV_SERVER Server,
    _Inout_ PIRP Irp);

NTSTATUS
ConDrvReferenceClose(
    _In_ PCONDRV_REFERENCE Reference,
    _Inout_ PIRP Irp);

/* connect.c */

NTSTATUS
ConDrvOpenConnect(
    _Inout_ PIRP Irp,
    _In_ ULONG Parameter);

NTSTATUS
ConDrvOpenKernelConnect(
    _Inout_ PIRP Irp,
    _In_ ULONG Parameter);

NTSTATUS
ConDrvStartConnection(
    _Inout_ PIRP Irp,
    _In_ PCONDRV_SERVER Server,
    _Out_ PVOID *Slot);

NTSTATUS
ConDrvFindProcessConnection(
    _Out_ PFILE_OBJECT *File,
    _Out_ PCONDRV_CONNECTION *Connection,
    _In_opt_ PIRP Irp,
    _In_ PEPROCESS Process);

VOID
ConDrvDeleteConnection(
    _In_ PCONDRV_CONNECTION Connection);

NTSTATUS
ConDrvConnectionIoctl(
    _In_ PCONDRV_CONNECTION Connection,
    _Inout_ PIRP Irp);

BOOLEAN
ConDrvConnectionFastIoctl(
    _In_ PCONDRV_CONNECTION Connection,
    _In_opt_ PVOID InputBuffer,
    _In_ ULONG InputLength,
    _In_opt_ PVOID OutputBuffer,
    _In_ ULONG OutputLength,
    _In_ ULONG IoControlCode,
    _Out_ PIO_STATUS_BLOCK IoStatus);

NTSTATUS
ConDrvConnectionClose(
    _In_ PCONDRV_CONNECTION Connection,
    _Inout_ PIRP Irp);

/* client.c */

NTSTATUS
ConDrvOpenDefaultClient(
    _Inout_ PIRP Irp,
    _In_ ULONG Parameter);

NTSTATUS
ConDrvOpenClient(
    _Inout_ PIRP Irp,
    _In_ ULONG Parameter);

NTSTATUS
ConDrvSubmitUserIo(
    _In_ PCONDRV_SERVER Server,
    _In_opt_ PFILE_OBJECT File,
    _Inout_ PIRP Irp,
    _In_ ULONG_PTR Process,
    _In_ ULONG_PTR Object);

NTSTATUS
ConDrvClientUserIo(
    _In_ PCONDRV_CLIENT Client,
    _Inout_ PIRP Irp);

NTSTATUS
ConDrvClientRead(
    _In_ PCONDRV_CLIENT Client,
    _Inout_ PIRP Irp);

NTSTATUS
ConDrvClientWrite(
    _In_ PCONDRV_CLIENT Client,
    _Inout_ PIRP Irp);

NTSTATUS
ConDrvClientFlush(
    _In_ PCONDRV_CLIENT Client,
    _Inout_ PIRP Irp);

NTSTATUS
ConDrvClientIoctl(
    _In_ PCONDRV_CLIENT Client,
    _Inout_ PIRP Irp);

NTSTATUS
ConDrvClientClose(
    _In_ PCONDRV_CLIENT Client,
    _Inout_ PIRP Irp);

/* broker.c */

NTSTATUS
ConDrvOpenBroker(
    _Inout_ PIRP Irp,
    _In_ ULONG Parameter);

NTSTATUS
ConDrvStartBrokerConnection(
    _Inout_ PIRP Irp);

NTSTATUS
ConDrvHandServerToBroker(
    _In_ HANDLE BrokerHandle,
    _In_ PLUID Request,
    _In_ PCONDRV_SERVER Server,
    _In_ PEPROCESS Process);

NTSTATUS
ConDrvBrokerIoctl(
    _In_ PCONDRV_BROKER Broker,
    _Inout_ PIRP Irp);

BOOLEAN
ConDrvBrokerFastIoctl(
    _In_ PCONDRV_BROKER Broker,
    _In_opt_ PVOID InputBuffer,
    _In_ ULONG InputLength,
    _In_opt_ PVOID OutputBuffer,
    _In_ ULONG OutputLength,
    _In_ ULONG IoControlCode,
    _Out_ PIO_STATUS_BLOCK IoStatus);

NTSTATUS
ConDrvBrokerCleanup(
    _In_ PCONDRV_BROKER Broker,
    _Inout_ PIRP Irp);

NTSTATUS
ConDrvBrokerClose(
    _In_ PCONDRV_BROKER Broker,
    _Inout_ PIRP Irp);

/* display.c */

NTSTATUS
ConDrvOpenDisplay(
    _Inout_ PIRP Irp,
    _In_ ULONG Parameter);

BOOLEAN
ConDrvDisplayFastIoctl(
    _In_ PCONDRV_DISPLAY Display,
    _In_opt_ PVOID InputBuffer,
    _In_ ULONG InputLength,
    _In_opt_ PVOID OutputBuffer,
    _In_ ULONG OutputLength,
    _In_ ULONG IoControlCode,
    _Out_ PIO_STATUS_BLOCK IoStatus);

NTSTATUS
ConDrvDisplayClose(
    _In_ PCONDRV_DISPLAY Display,
    _Inout_ PIRP Irp);

/**
 * @brief Takes an entry off its list, tolerating one that is already off.
 *
 * Entries that left a list are kept self-linked, which the strict list
 * checks reject in RemoveEntryList.
 */
FORCEINLINE
VOID
ConDrvUnlinkEntry(
    _Inout_ PLIST_ENTRY Entry)
{
    if (!IsListEmpty(Entry))
        RemoveEntryList(Entry);

    InitializeListHead(Entry);
}

#endif /* _CONDRVP_H_ */
