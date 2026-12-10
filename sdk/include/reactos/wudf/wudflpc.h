/*
 * PROJECT:     ReactOS User Mode Driver Framework
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     ALPC transport interfaces shared by WUDFPlatform, WUDFRd and WUDFPf
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/*
 * Include the NDK LPC types and wudfmsgtypes.h (or wudfmessage.h) first. These
 * interfaces derive from IUMDFUnknown, whose slot order is AddRef, Release,
 * QueryInterface.
 */

#pragma once

DEFINE_GUID(IID_IUMDFUnknown, 0x9e156ea5, 0x62f8, 0x4450, 0xb0, 0x13, 0xc7, 0x8b, 0x50, 0xa3, 0xa7, 0x23);
DEFINE_GUID(IID_WdfLpcPort, 0x242e3def, 0xe31d, 0x4359, 0xb6, 0x1c, 0xe6, 0x8e, 0x7f, 0x28, 0x48, 0x0a);

#define WUDF_LPC_MAX_MESSAGE_LENGTH 0x400
#define WUDF_LPC_MAX_VIEW_SIZE 0x400000
#define WUDF_LPC_MAX_TOTAL_SECTION_SIZE 0x2000000

typedef union _WUDFMESSAGE_ATTRIBUTES
{
    UCHAR MessageAttributeBuffer[96];
    ALPC_MESSAGE_ATTRIBUTES MessageAttributes;
} WUDFMESSAGE_ATTRIBUTES, *PWUDFMESSAGE_ATTRIBUTES;

/* One received message: the port header, the body and its attribute buffer */
#ifdef WUDFMESSAGE_ALL_DEFINED
typedef struct _WUDFLPC_GET_MESSAGE
{
    PVOID ReceiverViewBase;
    struct
    {
        PORT_MESSAGE MessageHeader;
        union
        {
            WUDFMESSAGE_ALL WudfMessage;
            WUDFMESSAGE_REPLY_ALL WudfReplyMessage;
        };
    } Message;
    WUDFMESSAGE_ATTRIBUTES MessageAttributes;
} WUDFLPC_GET_MESSAGE, *PWUDFLPC_GET_MESSAGE;
#else
typedef struct _WUDFLPC_GET_MESSAGE *PWUDFLPC_GET_MESSAGE;
#endif

#ifdef __cplusplus

struct IUMDFLPCMessage;
struct IUMDFLPCPortInterface;
struct IUMDFLPCCommPortInterface;
struct IUMDFLPCConnPortInterface;
struct IUMDFLPCNotification;
struct IUMDFLPC;
struct IUMDFLPCReply;
struct IUMDFPeriodicTimer;
struct IUMDFPeriodicTimerCallbackPacket;

typedef
VOID
(NTAPI *PFN_WUDF_LPC_REPLY)(
    _In_ IUMDFLPCMessage *Message,
    _In_opt_ PVOID Context,
    _In_opt_ PWUDFMESSAGE_REPLY_HEADER Reply,
    _In_ SIZE_T ReplyCb,
    _In_opt_ PWUDF_PROBLEM Problem);

typedef
NTSTATUS
(NTAPI *PFN_WUDF_LPC_TIMEOUT)(
    _In_ IUMDFLPCMessage *Message,
    _In_opt_ PVOID Context,
    _Out_ PULONG NewTimeoutSeconds);

typedef
VOID
(NTAPI *PFN_WUDF_PERIODIC_CALLBACK)(
    _In_opt_ PVOID Context);

struct DECLSPEC_NOVTABLE IUMDFUnknown
{
    virtual ULONG STDMETHODCALLTYPE AddRef(VOID) = 0;
    virtual ULONG STDMETHODCALLTYPE Release(VOID) = 0;
    virtual NTSTATUS STDMETHODCALLTYPE QueryInterface(_In_ REFIID Iid, _Out_ PVOID *Object) = 0;
};

struct DECLSPEC_NOVTABLE IUMDFLPCPortInterface : public IUMDFUnknown
{
    virtual VOID STDMETHODCALLTYPE MarkForDelete(VOID) = 0;
    virtual VOID STDMETHODCALLTYPE SetContext(_In_opt_ PVOID Context) = 0;
    virtual PVOID STDMETHODCALLTYPE GetContext(VOID) = 0;
    virtual NTSTATUS STDMETHODCALLTYPE ImpersonateClient(_In_ SECURITY_IMPERSONATION_LEVEL Level,
                                                         _In_ PPORT_MESSAGE Message) = 0;
    virtual VOID STDMETHODCALLTYPE FastReply(_In_ ULONG MessageId,
                                             _In_reads_bytes_(BodyCb) PVOID Body,
                                             _In_ ULONG BodyCb) = 0;
};

struct DECLSPEC_NOVTABLE IUMDFLPCCommPortInterface : public IUMDFLPCPortInterface
{
    virtual HANDLE STDMETHODCALLTYPE PeerProcessId(VOID) = 0;
    virtual VOID STDMETHODCALLTYPE Disconnect(VOID) = 0;
    virtual NTSTATUS STDMETHODCALLTYPE CreateSecurityContext(_In_ PSECURITY_QUALITY_OF_SERVICE Qos,
                                                             _In_opt_ PVOID Reserved,
                                                             _Out_ PHANDLE SecurityContext) = 0;
    virtual NTSTATUS STDMETHODCALLTYPE DeleteSecurityContext(_In_ HANDLE SecurityContext) = 0;
    virtual BOOL STDMETHODCALLTYPE FindMessage(_In_ ULONG MessageId,
                                               _Out_ IUMDFLPCMessage **Message,
                                               _Out_opt_ PVOID *LockTicket) = 0;
    virtual WUDF_LPC_CLIENT_IDENTIFIER STDMETHODCALLTYPE GetClientIdentifier(VOID) = 0;
};

struct DECLSPEC_NOVTABLE IUMDFLPCConnPortInterface : public IUMDFLPCPortInterface
{
    virtual NTSTATUS STDMETHODCALLTYPE SetAccessControl(_In_ HANDLE Token, _In_opt_ PWSTR Sddl) = 0;
    virtual NTSTATUS STDMETHODCALLTYPE ClearAccessControl(_In_ HANDLE Token) = 0;
    virtual HANDLE STDMETHODCALLTYPE GetPortHandle(VOID) = 0;
};

struct DECLSPEC_NOVTABLE IUMDFLPCMessage : public IUMDFUnknown
{
    virtual PVOID STDMETHODCALLTYPE MessageBody(_In_ SIZE_T BodyCb) = 0;
    virtual NTSTATUS STDMETHODCALLTYPE Send(_In_ PFN_WUDF_LPC_REPLY ReplyRoutine,
                                            _In_opt_ PVOID Context,
                                            _In_ ULONG TimeoutSeconds,
                                            _In_opt_ PFN_WUDF_LPC_TIMEOUT TimeoutRoutine) = 0;
    virtual PWUDFMESSAGE_REPLY_HEADER STDMETHODCALLTYPE SendWait(_In_ LARGE_INTEGER Timeout,
                                                                 _Out_ NTSTATUS *Status) = 0;
    virtual VOID STDMETHODCALLTYPE CopyMessageData(_Inout_updates_bytes_(DataCb) PVOID Data,
                                                   _In_ SIZE_T DataCb,
                                                   _In_ SIZE_T Offset,
                                                   _In_ BOOLEAN CopyToSection) = 0;
    virtual NTSTATUS STDMETHODCALLTYPE ResetDataBuffer(_In_ SIZE_T DataCb, _In_ SIZE_T ReplyDataCb) = 0;
    virtual VOID STDMETHODCALLTYPE UnlockPendingMessage(_In_opt_ PVOID Context) = 0;
    virtual PVOID STDMETHODCALLTYPE GetReplyContextLocked(_In_opt_ PVOID Context) = 0;
    virtual SIZE_T STDMETHODCALLTYPE GetMessageDataLength(VOID) = 0;
    virtual SIZE_T STDMETHODCALLTYPE GetMessageReplyDataLength(VOID) = 0;
    virtual VOID STDMETHODCALLTYPE ResetMessageBody(_In_ SIZE_T BodyCb, _In_ SIZE_T ReplyCb) = 0;
};

/* Callbacks from the transport; this interface has no IUMDFUnknown base */
struct DECLSPEC_NOVTABLE IUMDFLPCNotification
{
    virtual VOID STDMETHODCALLTYPE PortIsClosed(_In_ IUMDFLPCCommPortInterface *Port) = 0;
    virtual NTSTATUS STDMETHODCALLTYPE PortIsConnected(_In_ IUMDFLPCConnPortInterface *Listener,
                                                       _In_ IUMDFLPCCommPortInterface *Port,
                                                       _In_opt_ PVOID ConnectionData,
                                                       _In_ MODE RequestorMode) = 0;
    virtual VOID STDMETHODCALLTYPE Message(_In_ IUMDFLPCPortInterface *Port,
                                           _In_ PPORT_MESSAGE Message,
                                           _In_ MODE RequestorMode,
                                           _In_ ULONG MessageId,
                                           _In_ PVOID Body,
                                           _In_ USHORT BodyCb,
                                           _In_opt_ PVOID ViewBase,
                                           _In_ SIZE_T ViewSize) = 0;
};

struct DECLSPEC_NOVTABLE IUMDFLPCCoreCallback : public IUMDFUnknown
{
    virtual VOID STDMETHODCALLTYPE DispatchMessage(_In_ PWUDFLPC_GET_MESSAGE Message) = 0;
};

struct DECLSPEC_NOVTABLE IUMDFLPCCorePortInterface : public IUMDFUnknown
{
    virtual NTSTATUS STDMETHODCALLTYPE Listen(_In_ PCWSTR PortName,
                                              _In_opt_ PSECURITY_DESCRIPTOR SecurityDescriptor,
                                              _In_ SIZE_T MaxMessageLength,
                                              _Out_ PHANDLE Port) = 0;
    virtual NTSTATUS STDMETHODCALLTYPE Connect(_Out_ PHANDLE Port,
                                               _In_ PCWSTR PortName,
                                               _In_opt_ PSID RequiredServerSid,
                                               _Inout_ PPORT_MESSAGE ConnectionMessage,
                                               _In_ BOOLEAN AsyncConnect,
                                               _In_ SIZE_T MaxMessageLength,
                                               _In_opt_ IUMDFLPCCoreCallback *Callback) = 0;
    virtual VOID STDMETHODCALLTYPE DeletePort(_In_ HANDLE Port) = 0;
    virtual NTSTATUS STDMETHODCALLTYPE InitializeMessageAttribute(_In_ ULONG Attributes,
                                                                  _Out_ PALPC_MESSAGE_ATTRIBUTES Buffer,
                                                                  _In_ SIZE_T BufferCb,
                                                                  _Out_ PSIZE_T RequiredCb) = 0;
    virtual NTSTATUS STDMETHODCALLTYPE SendMessage(_In_ HANDLE Port,
                                                   _In_ ULONG Flags,
                                                   _In_ PPORT_MESSAGE Message,
                                                   _In_opt_ PALPC_MESSAGE_ATTRIBUTES Attributes) = 0;
    virtual NTSTATUS STDMETHODCALLTYPE GetMessage(_In_ HANDLE Port,
                                                  _Out_ PPORT_MESSAGE Message,
                                                  _Inout_ PSIZE_T MessageCb,
                                                  _Inout_opt_ PALPC_MESSAGE_ATTRIBUTES Attributes) = 0;
    virtual NTSTATUS STDMETHODCALLTYPE SetInformation(_In_ HANDLE Port,
                                                      _In_ ALPC_PORT_INFORMATION_CLASS InformationClass,
                                                      _In_reads_bytes_(InformationCb) PVOID Information,
                                                      _In_ ULONG InformationCb) = 0;
    virtual NTSTATUS STDMETHODCALLTYPE CreateResourceReserve(_In_ HANDLE Port,
                                                             _In_ ULONG Flags,
                                                             _In_ SIZE_T MessageSize,
                                                             _Out_ PULONG ResourceId) = 0;
    virtual NTSTATUS STDMETHODCALLTYPE DeleteResourceReserve(_In_ HANDLE Port,
                                                             _In_ ULONG Flags,
                                                             _In_ ULONG ResourceId) = 0;
    virtual NTSTATUS STDMETHODCALLTYPE CreatePortSection(_In_ HANDLE Port,
                                                         _In_ ULONG Flags,
                                                         _In_opt_ HANDLE Section,
                                                         _In_ SIZE_T SectionSize,
                                                         _Out_ PHANDLE PortSection,
                                                         _Out_ PSIZE_T ActualSectionSize) = 0;
    virtual NTSTATUS STDMETHODCALLTYPE DeletePortSection(_In_ HANDLE Port,
                                                         _In_ ULONG Flags,
                                                         _In_ HANDLE PortSection) = 0;
    virtual NTSTATUS STDMETHODCALLTYPE CreateSectionView(_In_ HANDLE Port,
                                                         _In_ ULONG Flags,
                                                         _Inout_ PALPC_DATA_VIEW_ATTR ViewAttributes) = 0;
    virtual NTSTATUS STDMETHODCALLTYPE DeleteSectionView(_In_ HANDLE Port,
                                                         _In_ ULONG Flags,
                                                         _In_ PVOID ViewBase) = 0;
    virtual NTSTATUS STDMETHODCALLTYPE ImpersonateClientOfPort(_In_ HANDLE Port,
                                                               _In_ PPORT_MESSAGE Message,
                                                               _In_ SECURITY_IMPERSONATION_LEVEL Level,
                                                               _In_opt_ PVOID Reserved) = 0;
    virtual NTSTATUS STDMETHODCALLTYPE CancelMessage(_In_ HANDLE Port,
                                                     _In_ ULONG Flags,
                                                     _In_ PALPC_CONTEXT_ATTR MessageContext) = 0;
    virtual NTSTATUS STDMETHODCALLTYPE AcceptConnectPort(_Out_ PHANDLE Port,
                                                         _In_ HANDLE ConnectionPort,
                                                         _In_ ULONG Flags,
                                                         _In_opt_ POBJECT_ATTRIBUTES ObjectAttributes,
                                                         _In_opt_ PALPC_PORT_ATTRIBUTES PortAttributes,
                                                         _In_opt_ PVOID PortContext,
                                                         _In_ PPORT_MESSAGE ConnectionRequest,
                                                         _Inout_opt_ PALPC_MESSAGE_ATTRIBUTES Attributes,
                                                         _In_ BOOLEAN AcceptConnection) = 0;
    virtual NTSTATUS STDMETHODCALLTYPE SendWaitReceivePort(_In_ HANDLE Port,
                                                           _In_ ULONG Flags,
                                                           _In_opt_ PPORT_MESSAGE SendMessage,
                                                           _Inout_opt_ PALPC_MESSAGE_ATTRIBUTES SendAttributes,
                                                           _Out_opt_ PPORT_MESSAGE ReceiveMessage,
                                                           _Inout_opt_ PSIZE_T ReceiveCb,
                                                           _Inout_opt_ PALPC_MESSAGE_ATTRIBUTES ReceiveAttributes,
                                                           _In_opt_ PLARGE_INTEGER Timeout) = 0;
    virtual NTSTATUS STDMETHODCALLTYPE CreateSecurityContext(_In_ HANDLE Port,
                                                             _In_ PSECURITY_QUALITY_OF_SERVICE Qos,
                                                             _In_opt_ PVOID Reserved,
                                                             _Out_ PHANDLE SecurityContext) = 0;
    virtual NTSTATUS STDMETHODCALLTYPE DeleteSecurityContext(_In_ HANDLE Port,
                                                             _In_ HANDLE SecurityContext) = 0;
    virtual VOID STDMETHODCALLTYPE DisconnectPort(_In_ HANDLE Port, _In_ ULONG Flags) = 0;
    virtual NTSTATUS STDMETHODCALLTYPE SetAccessControl(_In_ HANDLE Port,
                                                        _In_ HANDLE Token,
                                                        _In_opt_ PWSTR Sddl) = 0;
    virtual NTSTATUS STDMETHODCALLTYPE ClearAccessControl(_In_ HANDLE Port, _In_ HANDLE Token) = 0;
};

struct DECLSPEC_NOVTABLE IUMDFLPC : public IUMDFUnknown
{
    virtual VOID STDMETHODCALLTYPE RetrieveMessage(VOID) = 0;
    virtual VOID STDMETHODCALLTYPE RetrieveMessageCompanion(_In_ IUMDFLPCConnPortInterface *Port) = 0;
    virtual NTSTATUS STDMETHODCALLTYPE Connect(_In_ PCWSTR PortName,
                                               _In_ IUMDFLPCNotification *Notification,
                                               _In_opt_ HANDLE ServerProcessId,
                                               _In_opt_ PSID ServerSid,
                                               _In_opt_ PVOID IoObject,
                                               _In_ WUDF_LPC_CLIENT_IDENTIFIER ClientIdentifier,
                                               _In_ SIZE_T MaxMessageLength,
                                               _Out_ IUMDFLPCCommPortInterface **Port) = 0;
    virtual IUMDFLPCConnPortInterface * STDMETHODCALLTYPE Listen(_In_ PCWSTR PortName,
                                                                 _In_ IUMDFLPCNotification *Notification,
                                                                 _In_opt_ PSID *ServerSids,
                                                                 _In_ ULONG ServerSidCount,
                                                                 _In_ BOOLEAN BypassProcessIdCheck,
                                                                 _In_ SIZE_T MaxMessageLength) = 0;
    virtual BOOLEAN STDMETHODCALLTYPE ValidateReplyMessage(_In_ PWUDFMESSAGE_REPLY_HEADER Reply,
                                                           _In_ WUDFMESSAGE Message,
                                                           _In_ SIZE_T ReplyCb) = 0;
};

struct DECLSPEC_NOVTABLE IUMDFPeriodicTimerCallbackPacket : public IUMDFUnknown
{
};

struct DECLSPEC_NOVTABLE IUMDFPeriodicTimer : public IUMDFUnknown
{
    virtual VOID STDMETHODCALLTYPE MarkForDelete(VOID) = 0;
    virtual VOID STDMETHODCALLTYPE InstallCallbackPacket(_In_ IUMDFPeriodicTimerCallbackPacket *Packet) = 0;
    virtual VOID STDMETHODCALLTYPE UninstallCallbackPacket(_In_ IUMDFPeriodicTimerCallbackPacket *Packet) = 0;
    virtual VOID STDMETHODCALLTYPE FlushQueuedCallbackPacket(VOID) = 0;
};

struct DECLSPEC_NOVTABLE IUMDFLPCReply : public IUMDFUnknown
{
    virtual PVOID STDMETHODCALLTYPE MessageBody(_In_ SIZE_T BodyCb) = 0;
    virtual NTSTATUS STDMETHODCALLTYPE Reply(_In_ ULONG MessageId, _In_opt_ IUMDFLPCPortInterface *Port) = 0;
    virtual VOID STDMETHODCALLTYPE SetContext(_In_opt_ PVOID Context) = 0;
    virtual PVOID STDMETHODCALLTYPE GetContext(VOID) = 0;
    virtual VOID STDMETHODCALLTYPE SetMessageID(_In_ ULONG MessageId) = 0;
};

struct DECLSPEC_NOVTABLE IUMDFLPCInterface : public IUMDFUnknown
{
    virtual PCWSTR STDMETHODCALLTYPE WdfGetLpcPortBaseName(_In_ WdfComponentType Component) = 0;
    virtual NTSTATUS STDMETHODCALLTYPE WdfCreateHostProcessLpcObjectDirectory(_In_ PCWSTR Name,
                                                                              _Out_ PHANDLE Directory) = 0;
    virtual PCWSTR STDMETHODCALLTYPE WdfGetProcessManagementName(VOID) = 0;
    virtual NTSTATUS STDMETHODCALLTYPE GetPeriodicTimer(_Out_ IUMDFPeriodicTimer **Timer,
                                                        _In_ ULONG PeriodSeconds,
                                                        _In_opt_ PVOID IoObject) = 0;
    virtual NTSTATUS STDMETHODCALLTYPE GetPeriodicTimerCallbackPacket(_Out_ IUMDFPeriodicTimerCallbackPacket **Packet,
                                                                      _In_ PFN_WUDF_PERIODIC_CALLBACK Callback,
                                                                      _In_opt_ PVOID Context) = 0;
    virtual NTSTATUS STDMETHODCALLTYPE WdfGetLpc(_Out_ IUMDFLPC **Lpc,
                                                 _In_ WdfComponentType Owner,
                                                 _In_opt_ IUMDFPeriodicTimer *Timer) = 0;
    virtual NTSTATUS STDMETHODCALLTYPE WdfGetLpcMessage(_Out_ IUMDFLPCMessage **Message,
                                                        _In_ SIZE_T BodyCb,
                                                        _In_ SIZE_T ReplyCb,
                                                        _In_ IUMDFLPCCommPortInterface *Port,
                                                        _In_ SIZE_T DataCb,
                                                        _In_ SIZE_T ReplyDataCb,
                                                        _In_opt_ PALPC_SECURITY_ATTR Security,
                                                        _In_ BOOLEAN Reserve) = 0;
    virtual NTSTATUS STDMETHODCALLTYPE WdfGetLpcReply(_Out_ IUMDFLPCReply **Reply,
                                                      _In_ IUMDFLPCPortInterface *Port,
                                                      _In_ SIZE_T BodyCb,
                                                      _In_ ULONG MessageId,
                                                      _In_ BOOLEAN UnmapView) = 0;
};

extern "C"
NTSTATUS
NTAPI
WdfGetLpcInterface(
    _Out_ IUMDFLPCInterface **Interface);

#endif /* __cplusplus */
