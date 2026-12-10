/*
 * PROJECT:     ReactOS Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Advanced Local Procedure Call internal definitions
 */

#pragma once

/* Port kinds kept in ALPC_PORT.u1.s1.Type */
#define ALPCP_CONNECTION_PORT           1
#define ALPCP_CLIENT_PORT               2
#define ALPCP_SERVER_PORT               3

/* Message queue kinds kept in KALPC_MESSAGE.u1.s1.QueueType */
#define ALPCP_QUEUE_NONE                0
#define ALPCP_QUEUE_MAIN                1
#define ALPCP_QUEUE_LARGE               2
#define ALPCP_QUEUE_PENDING             3
#define ALPCP_QUEUE_DIRECT              4

/* Port attribute flags a caller may set */
#define ALPCP_PORT_FLAGS_VALID          0x03FF0000

/* Port attribute flags only a kernel caller may set */
#define ALPCP_PORT_FLAGS_KERNEL_ONLY    ALPC_PORFLG_SYSTEM_PROCESS

/* Connect flag that hands back the server port context on refusal */
#define ALPCP_CONNECT_RETURN_CONTEXT    0x00080000

/* Receive flag that picks one completed direct message by its id; never valid on a send */
#define ALPCP_MSGFLG_RECEIVE_DIRECT     0x01000000

/* Internal dispatch flags, passed on to a port callback */
#define ALPCP_DISPATCH_DEFERRED_SIGNAL  0x00000004
#define ALPCP_DISPATCH_CLOSE            0x00010000
#define ALPCP_DISPATCH_SYNC             ALPC_MSGFLG_SYNC_REQUEST

/* NtAlpcCancelMessage flags */
#define ALPCP_CANCEL_TRY                0x00000001
#define ALPCP_CANCEL_NOTIFY_SENDER      0x00000002
#define ALPCP_CANCEL_WOW64_CONTEXT      0x00000004
#define ALPCP_CANCEL_CHECK_CONTEXT      0x00000008
#define ALPCP_CANCEL_FLAGS_VALID        0x0000000F

/* Reserve ids handed to callers carry this bit */
#define ALPCP_RESERVE_ID_FLAG           0x80000000
#define ALPCP_RESERVE_MAX_SIZE          0xFFD7

/* Every PORT_MESSAGE header is this large on a native build */
#define ALPCP_HEADER_LENGTH             ((USHORT)sizeof(PORT_MESSAGE))

/** @brief PORT_MESSAGE as a 32 bit process sees it. */
typedef struct _ALPCP_PORT_MESSAGE32
{
    USHORT DataLength;
    USHORT TotalLength;
    USHORT Type;
    USHORT DataInfoOffset;
    ULONG UniqueProcess;
    ULONG UniqueThread;
    ULONG MessageId;
    ULONG CallbackId;
} ALPCP_PORT_MESSAGE32, *PALPCP_PORT_MESSAGE32;

#define ALPCP_HEADER32_LENGTH           ((USHORT)sizeof(ALPCP_PORT_MESSAGE32))

/* PORT_MESSAGE type bit that marks the 32 bit header layout */
#define ALPCP_MSGTYPE_HEADER32          0x1000

/* Type bits an LPC mode port lets a receiver see */
#define ALPCP_TYPE_LPC_MASK             0xC00F

/* Disconnect flags */
#define ALPCP_DISCONNECT_NO_FLUSH       0x00000001

/* Resource kinds kept in ALPCP_RESOURCE.Type */
#define ALPCP_RESOURCE_SECURITY         3
#define ALPCP_RESOURCE_SECTION          4
#define ALPCP_RESOURCE_VIEW             6
#define ALPCP_RESOURCE_RESERVE          7

/* Handle values handed out by a connection handle table start here */
#define ALPCP_HANDLE_BASE               16
#define ALPCP_HANDLE_TABLE_INITIAL      16

/* NtAlpcCreatePortSection flag asking for a secure internal section */
#define ALPCP_SECTION_SECURE            0x00040000

/* View attribute flags */
#define ALPCP_VIEW_UNMAP_EXISTING       0x00010000
#define ALPCP_VIEW_AUTO_RELEASE         0x00020000
#define ALPCP_VIEW_SECURE               0x00040000
#define ALPCP_VIEW_FLAGS_VALID          0x00070000

/* Security attribute flags */
#define ALPCP_SECURITY_RELEASE          0x00010000
#define ALPCP_SECURITY_CREATE_HANDLE    0x00020000
#define ALPCP_SECURITY_FLAGS_VALID      0x00030000
#define ALPCP_SECURITY_NEW_CONTEXT      ((ALPC_HANDLE)(LONG_PTR)-2)
#define ALPCP_SECURITY_NO_HANDLE        ((ALPC_HANDLE)(LONG_PTR)-1)

/* Handle attribute flags */
#define ALPCP_HANDLE_SAME_ACCESS        0x00010000
#define ALPCP_HANDLE_SAME_ATTRIBUTES    0x00020000
#define ALPCP_HANDLE_INDIRECT           0x00040000
#define ALPCP_HANDLE_INHERIT            0x00080000
#define ALPCP_HANDLE_FLAGS_VALID        0x000F0000
#define ALPCP_HANDLE_ENTRY_FLAGS_VALID  0x000B0000
#define ALPCP_HANDLE_MAX_COUNT          0x200

/* Object kinds a handle attribute may carry, as reported in ObjectType */
#define ALPCP_OBJECT_FILE               0x00000001
#define ALPCP_OBJECT_THREAD             0x00000004
#define ALPCP_OBJECT_SEMAPHORE          0x00000008
#define ALPCP_OBJECT_EVENT              0x00000010
#define ALPCP_OBJECT_PROCESS            0x00000020
#define ALPCP_OBJECT_MUTANT             0x00000040
#define ALPCP_OBJECT_SECTION            0x00000080
#define ALPCP_OBJECT_KEY                0x00000100
#define ALPCP_OBJECT_TOKEN              0x00000200
#define ALPCP_OBJECT_JOB                0x00000800
#define ALPCP_OBJECT_ALL                0x00000FFD

/* Message attributes a sender may pass in */
#define ALPCP_MESSAGE_SECURE_ATTRIBUTES (ALPC_MESSAGE_SECURITY_ATTRIBUTE | ALPC_MESSAGE_CONTEXT_ATTRIBUTE)

#define TAG_ALPC_MESSAGE                'sMlA'
#define TAG_ALPC_CONNECTION             'nClA'
#define TAG_ALPC_DATA                   'dDlA'
#define TAG_ALPC_HANDLES                'aHlA'
#define TAG_ALPC_SECTION                'cSlA'
#define TAG_ALPC_REGION                 'eRlA'
#define TAG_ALPC_VIEW                   'iVlA'
#define TAG_ALPC_SECURITY               'eSlA'
#define TAG_ALPC_HANDLE_DATA            'DHlA'
#define TAG_ALPC_RESERVE                'sRlA'
#define TAG_ALPC_NAME                   'CPLA'
#define TAG_ALPC_COMPLETION_LIST        'nIlA'

struct _ALPC_PORT;
struct _KALPC_MESSAGE;
struct _KALPC_SECTION;
struct _KALPC_REGION;
struct _KALPC_VIEW;
struct _KALPC_SECURITY_DATA;
struct _ALPC_HANDLE_TABLE;
struct _KALPC_RESERVE;

/** @brief Blob handles of one connection. Guarded by the ALPC lock. */
typedef struct _ALPC_HANDLE_TABLE
{
    PVOID *Handles;
    ULONG TotalHandles;
} ALPC_HANDLE_TABLE, *PALPC_HANDLE_TABLE;

/** @brief Common head of sections, views and security contexts. */
typedef struct _ALPCP_RESOURCE
{
    LIST_ENTRY ResourceListEntry;
    struct _ALPC_PORT *OwnerPort;
    PALPC_HANDLE_TABLE HandleTable;
    ALPC_HANDLE Handle;
    LONG ReferenceCount;
    UCHAR Type;
    BOOLEAN Deleted;
} ALPCP_RESOURCE, *PALPCP_RESOURCE;

typedef struct _KALPC_SECTION
{
    ALPCP_RESOURCE Resource;
    PVOID SectionObject;
    SIZE_T Size;
    PEPROCESS OwnerProcess;
    union
    {
        struct
        {
            ULONG Internal:1;
            ULONG Secure:1;
        } s1;
        ULONG State;
    } u1;
    ULONG NumberOfRegions;
    LIST_ENTRY RegionListHead;
} KALPC_SECTION, *PKALPC_SECTION;

typedef struct _KALPC_REGION
{
    LIST_ENTRY RegionListEntry;
    PKALPC_SECTION Section;
    SIZE_T Offset;
    SIZE_T Size;
    SIZE_T ViewSize;
    union
    {
        struct
        {
            ULONG Secure:1;
        } s1;
        ULONG State;
    } u1;
    ULONG NumberOfViews;
    LIST_ENTRY ViewListHead;
    struct _KALPC_VIEW *ReadOnlyView;
    struct _KALPC_VIEW *ReadWriteView;
    LONG ReferenceCount;
} KALPC_REGION, *PKALPC_REGION;

typedef struct _KALPC_VIEW
{
    ALPCP_RESOURCE Resource;
    LIST_ENTRY ViewListEntry;
    PKALPC_REGION Region;
    PEPROCESS OwnerProcess;
    PVOID Address;
    SIZE_T Size;
    PVOID SecureViewHandle;
    PVOID WriteAccessHandle;
    LIST_ENTRY ProcessListEntry;
    union
    {
        struct
        {
            ULONG WriteAccess:1;
            ULONG AutoRelease:1;
            ULONG ForceUnlink:1;
            ULONG SystemSpace:1;
            ULONG Unmapped:1;
        } s1;
        ULONG State;
    } u1;
    ULONG NumberOfOwnerMessages;
} KALPC_VIEW, *PKALPC_VIEW;

typedef struct _KALPC_SECURITY_DATA
{
    ALPCP_RESOURCE Resource;
    PEPROCESS OwningProcess;
    SECURITY_CLIENT_CONTEXT DynamicSecurity;
    union
    {
        struct
        {
            ULONG Revoked:1;
            ULONG Impersonated:1;
        } s1;
        ULONG State;
    } u1;
} KALPC_SECURITY_DATA, *PKALPC_SECURITY_DATA;

/** @brief A message kept aside so a send can never fail for lack of memory. */
typedef struct _KALPC_RESERVE
{
    ALPCP_RESOURCE Resource;
    struct _KALPC_MESSAGE *Message;
    SIZE_T Size;
    LONG Active;
} KALPC_RESERVE, *PKALPC_RESERVE;

/** @brief One object captured from a handle attribute. */
typedef struct _ALPCP_HANDLE_ENTRY
{
    PVOID Object;
    ULONG ObjectTypeMask;
    ACCESS_MASK TargetAccess;
    ULONG HandleAttributes;
} ALPCP_HANDLE_ENTRY, *PALPCP_HANDLE_ENTRY;

typedef struct _ALPCP_HANDLE_DATA
{
    ULONG Count;
    ALPCP_HANDLE_ENTRY Entries[ANYSIZE_ARRAY];
} ALPCP_HANDLE_DATA, *PALPCP_HANDLE_DATA;

/** @brief Attributes a message carries between sender and receiver. */
typedef struct _KALPC_MESSAGE_ATTRIBUTES
{
    PVOID ClientContext;
    PVOID ServerContext;
    PVOID PortContext;
    PVOID CancelPortContext;
    PKALPC_SECURITY_DATA SecurityData;
    PKALPC_VIEW View;
    PALPCP_HANDLE_DATA HandleData;
    PKEVENT DirectEvent;
    BOOLEAN DirectEventReferenced;
    ULONGLONG WorkOnBehalfTicket;
} KALPC_MESSAGE_ATTRIBUTES, *PKALPC_MESSAGE_ATTRIBUTES;

/** @brief Attributes taken from a sender before the message is known. */
typedef struct _ALPCP_SEND_ATTRIBUTES
{
    ULONG ValidAttributes;
    BOOLEAN ContextValid;
    BOOLEAN ClientSlot;
    BOOLEAN UnmapExisting;
    BOOLEAN DeleteView;
    BOOLEAN ReceiverView;
    PVOID MessageContext;
    PALPC_CONTEXT_ATTR ContextBuffer;
    KPROCESSOR_MODE PreviousMode;
    KALPC_MESSAGE_ATTRIBUTES Attributes;
} ALPCP_SEND_ATTRIBUTES, *PALPCP_SEND_ATTRIBUTES;

/** @brief Kernel side of a completion list registered on a connection port. */
typedef struct _ALPC_COMPLETION_LIST
{
    LIST_ENTRY Entry;
    PEPROCESS OwnerProcess;
    PMDL Mdl;
    PVOID UserVa;
    PVOID UserLimit;
    PVOID DataUserVa;
    PVOID SystemVa;
    SIZE_T TotalSize;
    PALPC_COMPLETION_LIST_HEADER Header;
    PVOID List;
    SIZE_T ListSize;
    PVOID Bitmap;
    SIZE_T BitmapSize;
    PVOID Data;
    SIZE_T DataSize;
    ULONG BitmapLimit;
    ULONG BitmapNextHint;
    ULONG ConcurrencyCount;
    ULONG AttributeFlags;
    ULONG AttributeSize;
} ALPC_COMPLETION_LIST, *PALPC_COMPLETION_LIST;

/** @brief Per wait record a blocked thread keeps on its own stack. */
typedef struct _ALPCP_WAIT_BLOCK
{
    LIST_ENTRY WaitListEntry;
    KEVENT Event;
    struct _KALPC_MESSAGE *Message;
    BOOLEAN Signaled;
} ALPCP_WAIT_BLOCK, *PALPCP_WAIT_BLOCK;

/** @brief State shared by the two ends of one connection, or owned by a connection port. */
typedef struct _ALPC_COMMUNICATION_INFO
{
    struct _ALPC_PORT *ConnectionPort;
    struct _ALPC_PORT *ServerCommunicationPort;
    struct _ALPC_PORT *ClientCommunicationPort;
    LIST_ENTRY CommunicationList;
    ALPC_HANDLE_TABLE HandleTable;
    struct _KALPC_MESSAGE *CloseMessage;
    LONG ReferenceCount;
} ALPC_COMMUNICATION_INFO, *PALPC_COMMUNICATION_INFO;

/** @brief A thread in AlpcWaitForPortReferences, waiting for ReferenceNo to reach Target. */
typedef struct _ALPCP_REFERENCE_WAIT
{
    KEVENT Event;
    LONG Target;
} ALPCP_REFERENCE_WAIT, *PALPCP_REFERENCE_WAIT;

typedef struct _ALPC_PORT
{
    LIST_ENTRY PortListEntry;
    PALPC_COMMUNICATION_INFO CommunicationInfo;
    PEPROCESS OwnerProcess;
    PVOID PortContext;
    SECURITY_CLIENT_CONTEXT StaticSecurity;
    LIST_ENTRY MainQueue;
    LIST_ENTRY LargeMessageQueue;
    LIST_ENTRY PendingQueue;
    LIST_ENTRY WaitQueue;
    LIST_ENTRY DirectQueue;
    KSEMAPHORE Semaphore;
    ALPC_PORT_ATTRIBUTES PortAttributes;
    LIST_ENTRY ResourceListHead;
    PVOID CompletionPort;
    PVOID CompletionKey;
    PALPC_COMPLETION_LIST CompletionList;
    PVOID CallbackObject;
    PVOID CallbackContext;
    LIST_ENTRY CanceledQueue;
    ULONG SequenceNo;
    union
    {
        struct
        {
            ULONG Initialized:1;
            ULONG Type:2;
            ULONG ConnectionPending:1;
            ULONG ConnectionRefused:1;
            ULONG Disconnected:1;
            ULONG Closed:1;
            ULONG NoFlushOnClose:1;
            ULONG ReturnExtendedInfo:1;
            ULONG Waitable:1;
            ULONG DynamicSecurity:1;
            ULONG Wow64CompletionList:1;
            ULONG Lpc:1;
            ULONG LpcToLpc:1;
            ULONG HasCompletionList:1;
            ULONG HadCompletionList:1;
            ULONG EnableCompletionList:1;
        } s1;
        ULONG State;
    } u1;
    struct _ALPC_PORT *TargetQueuePort;
    struct _ALPC_PORT *TargetSequencePort;
    ULONG MainQueueLength;
    ULONG LargeMessageQueueLength;
    ULONG PendingQueueLength;
    ULONG DirectQueueLength;
    ULONG CanceledQueueLength;
    volatile LONG ReferenceNo;
    PALPCP_REFERENCE_WAIT ReferenceNoWait;
} ALPC_PORT, *PALPC_PORT;

typedef struct _KALPC_MESSAGE
{
    LIST_ENTRY Entry;
    PALPC_PORT PortQueue;
    PALPC_PORT OwnerPort;
    PETHREAD WaitingThread;
    union
    {
        struct
        {
            ULONG QueueType:3;
            ULONG QueuePortType:4;
            ULONG Canceled:1;
            ULONG Ready:1;
            ULONG ReleaseMessage:1;
            ULONG SharedQuota:1;
            ULONG ReplyWaitReply:1;
            ULONG OwnerPortReference:1;
            ULONG ReceiverReference:1;
            ULONG ViewAttributeRetrieved:1;
            ULONG InDispatch:1;
            ULONG ReceiverView:1;
            ULONG OnCanceledQueue:1;
            ULONG CancelDispatch:1;
            ULONG ReserveMessage:1;
            ULONG DispatchWaiter:1;
        } s1;
        ULONG State;
    } u1;
    ULONG SequenceNo;
    LIST_ENTRY CancelListEntry;
    PALPC_PORT CancelSequencePort;
    PALPC_PORT CancelQueuePort;
    ULONG CancelSequenceNo;
    struct _KALPC_RESERVE *Reserve;
    PALPC_COMMUNICATION_INFO CommunicationInfo;
    PALPC_PORT ConnectionPort;
    PETHREAD ServerThread;
    KALPC_MESSAGE_ATTRIBUTES MessageAttributes;
    PVOID ExtensionBuffer;
    SIZE_T ExtensionBufferSize;
    PEPROCESS QuotaProcess;
    SIZE_T QuotaExtension;
    PALPCP_WAIT_BLOCK WaitBlock;
    PORT_MESSAGE PortMessage;
} KALPC_MESSAGE, *PKALPC_MESSAGE;

/** @brief Captured copy of a caller message header and its data. */
typedef struct _ALPCP_CAPTURED_MESSAGE
{
    PORT_MESSAGE Header;
    PVOID Data;
    BOOLEAN DataAllocated;
} ALPCP_CAPTURED_MESSAGE, *PALPCP_CAPTURED_MESSAGE;

/* port.c */
extern POBJECT_TYPE AlpcPortObjectType;
extern KGUARDED_MUTEX AlpcpLock;
extern KEVENT AlpcpDispatchEvent;
extern PHANDLE_TABLE AlpcpMessageTable;

CODE_SEG("INIT")
BOOLEAN
NTAPI
AlpcInitSystem(VOID);

NTSTATUS
NTAPI
AlpcpCreatePortObject(
    _In_ KPROCESSOR_MODE PreviousMode,
    _In_opt_ POBJECT_ATTRIBUTES ObjectAttributes,
    _In_ ULONG Type,
    _In_ BOOLEAN Waitable,
    _Out_ PALPC_PORT *Port);

NTSTATUS
NTAPI
AlpcpSetPortAttributes(
    _Inout_ PALPC_PORT Port,
    _In_opt_ PALPC_PORT_ATTRIBUTES Attributes,
    _In_opt_ PALPC_PORT ConnectionPort);

VOID
NTAPI
AlpcpSetOwnerProcess(
    _Inout_ PALPC_PORT Port);

PALPC_COMMUNICATION_INFO
NTAPI
AlpcpAllocateCommunicationInfo(VOID);

VOID
NTAPI
AlpcpDereferenceCommunicationInfo(
    _In_ PALPC_COMMUNICATION_INFO CommunicationInfo);

PALPC_PORT
NTAPI
AlpcpReferenceConnectedPort(
    _In_ PALPC_PORT Port);

NTSTATUS
NTAPI
AlpcpCheckProcessUserSid(
    _In_ PEPROCESS Process,
    _In_ PSID Sid);

NTSTATUS
NTAPI
AlpcpCaptureMessageHeader(
    _In_ PPORT_MESSAGE Message,
    _In_ KPROCESSOR_MODE PreviousMode,
    _Out_ PPORT_MESSAGE Captured);

NTSTATUS
NTAPI
AlpcpCaptureMessage(
    _In_ PPORT_MESSAGE Message,
    _In_ KPROCESSOR_MODE PreviousMode,
    _Out_ PALPCP_CAPTURED_MESSAGE Captured);

VOID
NTAPI
AlpcpReleaseCapturedMessage(
    _In_ PALPCP_CAPTURED_MESSAGE Captured);

/* info.c */
BOOLEAN
NTAPI
AlpcpPostToCompletionList(
    _Inout_ PALPC_PORT Port,
    _Inout_ PKALPC_MESSAGE Message,
    _Inout_ PLIST_ENTRY FreeList,
    _Out_ PBOOLEAN Signal);

ULONG
NTAPI
AlpcpAttributeSize32(
    _In_ ULONG Flags);

PALPC_COMPLETION_LIST
NTAPI
AlpcpDetachCompletionList(
    _Inout_ PALPC_PORT Port);

VOID
NTAPI
AlpcpFreeCompletionList(
    _In_opt_ PALPC_COMPLETION_LIST List);

/* message.c */
NTSTATUS
NTAPI
AlpcpAllocateMessage(
    _Out_ PKALPC_MESSAGE *Message);

NTSTATUS
NTAPI
AlpcpChargeMessageQuota(
    _Inout_ PKALPC_MESSAGE Message);

NTSTATUS
NTAPI
AlpcpChargeMessageData(
    _Inout_ PKALPC_MESSAGE Message,
    _In_ ULONG DataLength);

VOID
NTAPI
AlpcpReturnMessageQuota(
    _Inout_ PKALPC_MESSAGE Message);

VOID
NTAPI
AlpcpDiscardNewMessage(
    _Inout_ PKALPC_MESSAGE Message);

VOID
NTAPI
AlpcpFreeMessageList(
    _Inout_ PLIST_ENTRY FreeList);

VOID
NTAPI
AlpcpRetireMessage(
    _Inout_ PKALPC_MESSAGE Message,
    _Inout_ PLIST_ENTRY FreeList);

PVOID
NTAPI
AlpcpMessageData(
    _In_ PKALPC_MESSAGE Message);

VOID
NTAPI
AlpcpSetMessageData(
    _Inout_ PKALPC_MESSAGE Message,
    _Inout_ PALPCP_CAPTURED_MESSAGE Captured);

NTSTATUS
NTAPI
AlpcpLookupMessage(
    _In_ PALPC_PORT Port,
    _In_ ULONG MessageId,
    _In_ ULONG CallbackId,
    _Out_ PKALPC_MESSAGE *Message);

VOID
NTAPI
AlpcpUnlinkMessage(
    _Inout_ PKALPC_MESSAGE Message);

VOID
NTAPI
AlpcpEndDispatch(
    _Inout_ PKALPC_MESSAGE Message);

VOID
NTAPI
AlpcpInsertMessage(
    _Inout_ PALPC_PORT Port,
    _Inout_ PKALPC_MESSAGE Message,
    _In_ ULONG QueueType,
    _In_ BOOLEAN AtHead);

PALPC_PORT
NTAPI
AlpcpQueueMessage(
    _Inout_ PALPC_PORT Port,
    _Inout_ PKALPC_MESSAGE Message,
    _In_ ULONG DispatchFlags,
    _Inout_ PLIST_ENTRY FreeList);

VOID
NTAPI
AlpcpTrackPortReference(
    _Inout_ PALPC_PORT Port);

VOID
NTAPI
AlpcpSignalPort(
    _In_opt_ PALPC_PORT Port,
    _In_ ULONG Flags);

VOID
NTAPI
AlpcpCancelMessage(
    _Inout_ PKALPC_MESSAGE Message,
    _Inout_ PLIST_ENTRY FreeList);

NTSTATUS
NTAPI
AlpcpDeliverReply(
    _Inout_ PKALPC_MESSAGE Message,
    _In_ PALPC_PORT ReplyPort,
    _Inout_ PALPCP_CAPTURED_MESSAGE Captured,
    _In_ BOOLEAN Release,
    _In_opt_ PALPCP_WAIT_BLOCK WaitBlock,
    _In_ ULONG DispatchFlags,
    _Inout_ PLIST_ENTRY FreeList,
    _Out_ PALPC_PORT *OldOwner,
    _Out_ PALPC_PORT *CallbackPort);

NTSTATUS
NTAPI
AlpcpWaitForReply(
    _Inout_ PALPCP_WAIT_BLOCK WaitBlock,
    _In_ PKALPC_MESSAGE Message,
    _In_ KPROCESSOR_MODE WaitMode,
    _In_ BOOLEAN Alertable,
    _In_opt_ PLARGE_INTEGER Timeout,
    _Out_ PKALPC_MESSAGE *Reply);

NTSTATUS
NTAPI
AlpcpCopyMessageOut(
    _In_ PALPC_PORT Port,
    _In_ PKALPC_MESSAGE Message,
    _Out_opt_ PPORT_MESSAGE Buffer,
    _Inout_opt_ PSIZE_T BufferLength,
    _Inout_opt_ PALPC_MESSAGE_ATTRIBUTES Attributes,
    _In_ KPROCESSOR_MODE PreviousMode);

VOID
NTAPI
AlpcpFlushPortQueues(
    _Inout_ PALPC_PORT Port,
    _Inout_ PLIST_ENTRY FreeList);

VOID
NTAPI
AlpcpFlushCanceledQueue(
    _Inout_ PALPC_PORT Port,
    _In_opt_ PALPC_PORT SequencePort,
    _Inout_ PLIST_ENTRY FreeList);

VOID
NTAPI
AlpcpCancelMessagesByOwner(
    _In_ PALPC_PORT Owner,
    _Inout_ PALPC_PORT Peer,
    _In_ BOOLEAN IncludePending,
    _In_ BOOLEAN RequesterSide,
    _In_opt_ PALPC_PORT NotifyPort,
    _Inout_ PLIST_ENTRY FreeList);

/* resource.c */
VOID
NTAPI
AlpcpFreeHandleTable(
    _Inout_ PALPC_HANDLE_TABLE Table);

PALPCP_RESOURCE
NTAPI
AlpcpLookupResource(
    _In_ PALPC_PORT Port,
    _In_ ALPC_HANDLE Handle,
    _In_ UCHAR Type);

VOID
NTAPI
AlpcpDereferenceResource(
    _In_ PALPCP_RESOURCE Resource);

BOOLEAN
NTAPI
AlpcpDeleteResource(
    _Inout_ PALPCP_RESOURCE Resource);

VOID
NTAPI
AlpcpFlushResourcesPort(
    _Inout_ PALPC_PORT Port);

NTSTATUS
NTAPI
AlpcpCreateSecurityContext(
    _In_ PALPC_PORT Port,
    _In_ PETHREAD Thread,
    _In_ BOOLEAN InsertHandle,
    _In_ PSECURITY_QUALITY_OF_SERVICE Qos,
    _Out_ PKALPC_SECURITY_DATA *Context);

PKALPC_VIEW
NTAPI
AlpcpLocatePortView(
    _In_ PALPC_PORT Port,
    _In_ PVOID ViewBase);

NTSTATUS
NTAPI
AlpcpPrepareViewForDelivery(
    _Inout_ PKALPC_VIEW View,
    _In_ BOOLEAN Secure,
    _In_ BOOLEAN AutoRelease);

VOID
NTAPI
AlpcpDeliverSendView(
    _In_ PALPC_PORT Port,
    _Inout_ PALPCP_SEND_ATTRIBUTES Captured);

VOID
NTAPI
AlpcCleanupProcessViews(
    _In_ PEPROCESS Process);

VOID
NTAPI
AlpcpReleaseMessageView(
    _In_ PKALPC_VIEW View,
    _In_ BOOLEAN Delete);

PKALPC_RESERVE
NTAPI
AlpcpLookupReserveLocked(
    _In_ PALPC_PORT Port,
    _In_ ULONG ReserveId);

BOOLEAN
NTAPI
AlpcpParkReserveMessage(
    _Inout_ PKALPC_MESSAGE Message);

/* attrib.c */
ULONG
NTAPI
AlpcpProbeMessageAttributes(
    _In_ PALPC_MESSAGE_ATTRIBUTES Buffer,
    _In_ BOOLEAN ForWrite,
    _In_ KPROCESSOR_MODE PreviousMode);

NTSTATUS
NTAPI
AlpcpCaptureAttributes(
    _In_ PALPC_PORT Port,
    _In_ BOOLEAN ExistingMessage,
    _In_ ULONG Flags,
    _In_opt_ PALPC_MESSAGE_ATTRIBUTES Buffer,
    _In_ KPROCESSOR_MODE PreviousMode,
    _Out_ PALPCP_SEND_ATTRIBUTES Captured);

VOID
NTAPI
AlpcpInstallAttributes(
    _Inout_ PKALPC_MESSAGE Message,
    _Inout_ PALPCP_SEND_ATTRIBUTES Captured,
    _Out_ PALPCP_SEND_ATTRIBUTES Old);

VOID
NTAPI
AlpcpWriteContextAttribute(
    _In_ PALPCP_SEND_ATTRIBUTES Captured,
    _In_ PALPC_PORT Port,
    _In_ ULONG MessageId,
    _In_ ULONG CallbackId);

VOID
NTAPI
AlpcpReleaseSendAttributes(
    _Inout_ PALPCP_SEND_ATTRIBUTES Captured);

VOID
NTAPI
AlpcpReleaseMessageAttributes(
    _Inout_ PKALPC_MESSAGE Message);

VOID
NTAPI
AlpcpExposeAttributes(
    _In_ PALPC_PORT Port,
    _Inout_ PKALPC_MESSAGE Message,
    _In_ ULONG Allocated,
    _Out_ PALPC_MESSAGE_ATTRIBUTES Buffer);

VOID
NTAPI
AlpcpExposeListAttributes(
    _In_ PALPC_PORT Port,
    _In_ PKALPC_MESSAGE Message,
    _In_ BOOLEAN Wow64,
    _Inout_ PALPC_MESSAGE_ATTRIBUTES Buffer);

NTSTATUS
NTAPI
AlpcpDuplicateHandleEntry(
    _In_ PALPCP_HANDLE_ENTRY Entry,
    _In_ PEPROCESS Process,
    _Out_ PHANDLE Handle);

VOID
NTAPI
AlpcpDetachMessageAttributes(
    _Inout_ PKALPC_MESSAGE Message,
    _Out_ PALPCP_SEND_ATTRIBUTES Old);

VOID
NTAPI
AlpcpFillContextAttribute(
    _In_ PALPC_PORT Port,
    _In_ PKALPC_MESSAGE Message,
    _Out_ PALPC_CONTEXT_ATTR Context,
    _Out_ PBOOLEAN Valid);

VOID
NTAPI
AlpcpExposeContextOnly(
    _Out_ PALPC_MESSAGE_ATTRIBUTES Buffer,
    _In_ PALPC_CONTEXT_ATTR Context,
    _In_ BOOLEAN Valid,
    _In_ KPROCESSOR_MODE PreviousMode);

NTSTATUS
NTAPI
AlpcpReferenceMessageToken(
    _In_ PALPC_PORT Port,
    _In_ PKALPC_MESSAGE Message,
    _Out_ PACCESS_TOKEN *Token,
    _Out_ PETHREAD *Waiter,
    _Out_ PSECURITY_QUALITY_OF_SERVICE Qos);

NTSTATUS
NTAPI
AlpcpResolveMessageToken(
    _Inout_ PACCESS_TOKEN *Token,
    _In_opt_ PETHREAD Waiter,
    _In_ PSECURITY_QUALITY_OF_SERVICE Qos);

NTSTATUS
NTAPI
AlpcCreateSecurityContext(
    _In_ HANDLE PortHandle,
    _In_ PETHREAD Thread,
    _Reserved_ ULONG Flags,
    _Inout_ PALPC_SECURITY_ATTR SecurityAttribute);

/* Inline helpers */
FORCEINLINE
VOID
AlpcpAcquireLock(VOID)
{
    KeAcquireGuardedMutex(&AlpcpLock);
}

FORCEINLINE
VOID
AlpcpReleaseLock(VOID)
{
    KeReleaseGuardedMutex(&AlpcpLock);
}

/** @brief Port that receives replies and new messages for this port. */
FORCEINLINE
PALPC_PORT
AlpcpGetReceivePort(
    _In_ PALPC_PORT Port)
{
    if (Port->u1.s1.Type == ALPCP_SERVER_PORT)
        return Port->CommunicationInfo->ConnectionPort;

    return Port;
}
