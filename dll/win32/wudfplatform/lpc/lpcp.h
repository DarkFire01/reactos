/*
 * PROJECT:     ReactOS User Mode Driver Framework
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Private declarations for the ALPC transport
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include "platformp.h"

/* Body of the connection request every client sends */
#define LPC_CONNECT_DATA_LENGTH 0x10

/* A fast reply carries at most this much reply data */
#define LPC_FAST_REPLY_MAX_BODY 0x60

/* Receive buffer used for routine messages: header plus 0x70 bytes of body */
#define LPC_RECEIVE_MESSAGE_SIZE 0x98

/* Retry buffer when a companion message does not fit the routine one */
#define LPC_LARGE_RECEIVE_SIZE 0xFFFF

/* How long ReleaseAndWait gives the last reference to go away */
#define LPC_RELEASE_WAIT_MS 10000

/* How long a secure companion listener waits for its kernel client to finish connecting */
#define LPC_SECURE_CLIENT_WAIT_MS 10000

#ifndef LPC_KERNELMODE_MESSAGE
#define LPC_KERNELMODE_MESSAGE 0x8000
#endif

/* Flags NtAlpcCancelMessage gets when a request runs out of time */
#define LPC_CANCEL_FLAGS 0x2

/* Low byte of the port message type */
#define LPC_MESSAGE_KIND(Message) ((Message)->u2.s2.Type & 0xFF)

/* Received message layout handed to the port dispatchers */
typedef struct _LPC_RECEIVE_BUFFER
{
    PVOID ViewBase;
    union
    {
        PORT_MESSAGE Header;
        UCHAR Bytes[LPC_RECEIVE_MESSAGE_SIZE];
    } Message;
    WUDFMESSAGE_ATTRIBUTES Attributes;
} LPC_RECEIVE_BUFFER, *PLPC_RECEIVE_BUFFER;

class LpcEngine;
class LpcList;
class LpcCommPort;
class LpcPeriodicTimer;
class LpcTimerPacket;

/* Common lifetime handling for every transport object */
class LpcObject
{
public:
    LpcObject(_In_ PCWSTR Name, _In_opt_ LpcObject *Parent);
    virtual ~LpcObject();

    ULONG AddRefObject(VOID);
    ULONG ReleaseObject(VOID);
    VOID ReleaseAndWait(VOID);
    VOID SetStatus(_In_ NTSTATUS Status);

    virtual VOID Retire(VOID);

    VOID LockObject(VOID) { m_Lock->Lock(); }
    VOID UnlockObject(VOID) { m_Lock->Unlock(); }

    NTSTATUS m_Status;
    IUMDFLock *m_Lock;
    LpcObject *m_Parent;
    LpcObject *m_Next;
    ULONG m_SerialNumber;
    BOOLEAN m_WaitingForRelease;
    IUMDFEvent *m_Released;
    PWSTR m_Name;
    BOOLEAN m_Retired;
    LONG m_References;
};

/* Singly linked, newest first list of transport objects */
class LpcList : public LpcObject
{
public:
    LpcList();
    ~LpcList() override;

    VOID Push(_In_ LpcObject *Object);
    VOID PushLocked(_In_ LpcObject *Object);
    BOOLEAN Unlink(_In_ LpcObject *Object, _Out_opt_ PBOOLEAN Found);
    LpcObject *FirstLiveLocked(VOID);

    ULONG m_NextSerial;
    LpcObject *m_First;
};

/* Thin wrappers over the NtAlpc system calls */
class LpcCore : public IUMDFLPCCorePortInterface
{
public:
    LpcCore();
    virtual ~LpcCore();

    ULONG STDMETHODCALLTYPE AddRef(VOID) override;
    ULONG STDMETHODCALLTYPE Release(VOID) override;
    NTSTATUS STDMETHODCALLTYPE QueryInterface(_In_ REFIID Iid, _Out_ PVOID *Object) override;

    NTSTATUS STDMETHODCALLTYPE Listen(_In_ PCWSTR PortName,
                                      _In_opt_ PSECURITY_DESCRIPTOR SecurityDescriptor,
                                      _In_ SIZE_T MaxMessageLength,
                                      _Out_ PHANDLE Port) override;
    NTSTATUS STDMETHODCALLTYPE Connect(_Out_ PHANDLE Port,
                                       _In_ PCWSTR PortName,
                                       _In_opt_ PSID RequiredServerSid,
                                       _Inout_ PPORT_MESSAGE ConnectionMessage,
                                       _In_ BOOLEAN AsyncConnect,
                                       _In_ SIZE_T MaxMessageLength,
                                       _In_opt_ IUMDFLPCCoreCallback *Callback) override;
    VOID STDMETHODCALLTYPE DeletePort(_In_ HANDLE Port) override;
    NTSTATUS STDMETHODCALLTYPE InitializeMessageAttribute(_In_ ULONG Attributes,
                                                          _Out_ PALPC_MESSAGE_ATTRIBUTES Buffer,
                                                          _In_ SIZE_T BufferCb,
                                                          _Out_ PSIZE_T RequiredCb) override;
    NTSTATUS STDMETHODCALLTYPE SendMessage(_In_ HANDLE Port,
                                           _In_ ULONG Flags,
                                           _In_ PPORT_MESSAGE Message,
                                           _In_opt_ PALPC_MESSAGE_ATTRIBUTES Attributes) override;
    NTSTATUS STDMETHODCALLTYPE GetMessage(_In_ HANDLE Port,
                                          _Out_ PPORT_MESSAGE Message,
                                          _Inout_ PSIZE_T MessageCb,
                                          _Inout_opt_ PALPC_MESSAGE_ATTRIBUTES Attributes) override;
    NTSTATUS STDMETHODCALLTYPE SetInformation(_In_ HANDLE Port,
                                              _In_ ALPC_PORT_INFORMATION_CLASS InformationClass,
                                              _In_reads_bytes_(InformationCb) PVOID Information,
                                              _In_ ULONG InformationCb) override;
    NTSTATUS STDMETHODCALLTYPE CreateResourceReserve(_In_ HANDLE Port,
                                                     _In_ ULONG Flags,
                                                     _In_ SIZE_T MessageSize,
                                                     _Out_ PULONG ResourceId) override;
    NTSTATUS STDMETHODCALLTYPE DeleteResourceReserve(_In_ HANDLE Port,
                                                     _In_ ULONG Flags,
                                                     _In_ ULONG ResourceId) override;
    NTSTATUS STDMETHODCALLTYPE CreatePortSection(_In_ HANDLE Port,
                                                 _In_ ULONG Flags,
                                                 _In_opt_ HANDLE Section,
                                                 _In_ SIZE_T SectionSize,
                                                 _Out_ PHANDLE PortSection,
                                                 _Out_ PSIZE_T ActualSectionSize) override;
    NTSTATUS STDMETHODCALLTYPE DeletePortSection(_In_ HANDLE Port,
                                                 _In_ ULONG Flags,
                                                 _In_ HANDLE PortSection) override;
    NTSTATUS STDMETHODCALLTYPE CreateSectionView(_In_ HANDLE Port,
                                                 _In_ ULONG Flags,
                                                 _Inout_ PALPC_DATA_VIEW_ATTR ViewAttributes) override;
    NTSTATUS STDMETHODCALLTYPE DeleteSectionView(_In_ HANDLE Port,
                                                 _In_ ULONG Flags,
                                                 _In_ PVOID ViewBase) override;
    NTSTATUS STDMETHODCALLTYPE ImpersonateClientOfPort(_In_ HANDLE Port,
                                                       _In_ PPORT_MESSAGE Message,
                                                       _In_ SECURITY_IMPERSONATION_LEVEL Level,
                                                       _In_opt_ PVOID Reserved) override;
    NTSTATUS STDMETHODCALLTYPE CancelMessage(_In_ HANDLE Port,
                                             _In_ ULONG Flags,
                                             _In_ PALPC_CONTEXT_ATTR MessageContext) override;
    NTSTATUS STDMETHODCALLTYPE AcceptConnectPort(_Out_ PHANDLE Port,
                                                 _In_ HANDLE ConnectionPort,
                                                 _In_ ULONG Flags,
                                                 _In_opt_ POBJECT_ATTRIBUTES ObjectAttributes,
                                                 _In_opt_ PALPC_PORT_ATTRIBUTES PortAttributes,
                                                 _In_opt_ PVOID PortContext,
                                                 _In_ PPORT_MESSAGE ConnectionRequest,
                                                 _Inout_opt_ PALPC_MESSAGE_ATTRIBUTES Attributes,
                                                 _In_ BOOLEAN AcceptConnection) override;
    NTSTATUS STDMETHODCALLTYPE SendWaitReceivePort(_In_ HANDLE Port,
                                                   _In_ ULONG Flags,
                                                   _In_opt_ PPORT_MESSAGE SendMessage,
                                                   _Inout_opt_ PALPC_MESSAGE_ATTRIBUTES SendAttributes,
                                                   _Out_opt_ PPORT_MESSAGE ReceiveMessage,
                                                   _Inout_opt_ PSIZE_T ReceiveCb,
                                                   _Inout_opt_ PALPC_MESSAGE_ATTRIBUTES ReceiveAttributes,
                                                   _In_opt_ PLARGE_INTEGER Timeout) override;
    NTSTATUS STDMETHODCALLTYPE CreateSecurityContext(_In_ HANDLE Port,
                                                     _In_ PSECURITY_QUALITY_OF_SERVICE Qos,
                                                     _In_opt_ PVOID Reserved,
                                                     _Out_ PHANDLE SecurityContext) override;
    NTSTATUS STDMETHODCALLTYPE DeleteSecurityContext(_In_ HANDLE Port,
                                                     _In_ HANDLE SecurityContext) override;
    VOID STDMETHODCALLTYPE DisconnectPort(_In_ HANDLE Port, _In_ ULONG Flags) override;
    NTSTATUS STDMETHODCALLTYPE SetAccessControl(_In_ HANDLE Port,
                                                _In_ HANDLE Token,
                                                _In_opt_ PWSTR Sddl) override;
    NTSTATUS STDMETHODCALLTYPE ClearAccessControl(_In_ HANDLE Port, _In_ HANDLE Token) override;

    NTSTATUS m_Status;

private:
    IUMDFLock *m_Lock;
    LONG m_References;
};

/* Everything a port constructor may need; unused fields stay zero */
typedef struct _LPC_PORT_SETUP
{
    PCWSTR Name;
    IUMDFLPCNotification *Notification;
    LpcEngine *Engine;
    SIZE_T MaxMessageLength;
    WdfComponentType Owner;
    HANDLE PortHandle;

    /* Communication ports */
    HANDLE PeerProcessId;
    WUDF_LPC_CLIENT_IDENTIFIER ClientIdentifier;
    PSID ServerSid;
    PVOID IoObject;
    BOOLEAN AsyncConnect;
    BOOLEAN ServerSide;

    /* Connection ports */
    LpcList *CommPorts;
    PSID *ServerSids;
    ULONG ServerSidCount;
    BOOLEAN BypassProcessIdCheck;
} LPC_PORT_SETUP, *PLPC_PORT_SETUP;

/* State and dispatch shared by communication and connection ports */
class LpcPort : public LpcObject
{
public:
    LpcPort(_In_ PLPC_PORT_SETUP Setup, _In_opt_ LpcObject *Parent);
    ~LpcPort() override;

    virtual BOOLEAN Dispatch(_In_ PPORT_MESSAGE Message, _In_ PALPC_MESSAGE_ATTRIBUTES Attributes);
    virtual NTSTATUS Transmit(_In_ ULONG Flags,
                              _In_ PPORT_MESSAGE Message,
                              _In_opt_ PALPC_MESSAGE_ATTRIBUTES Attributes,
                              _In_ ULONG TimeoutSeconds,
                              _In_ BOOLEAN ReplyExpected) = 0;
    virtual IUMDFLPCCommPortInterface *AsCommPort(VOID) { return NULL; }
    virtual IUMDFLPCPortInterface *AsPortInterface(VOID) = 0;

    NTSTATUS QueryPort(_In_ REFIID Iid, _Out_ PVOID *Object);
    NTSTATUS Impersonate(_In_ SECURITY_IMPERSONATION_LEVEL Level, _In_ PPORT_MESSAGE Message);

    PALPC_MESSAGE_ATTRIBUTES m_ReceiveAttributes;
    IUMDFLPCNotification *m_Notification;
    PVOID m_Context;
    IUMDFLPCCorePortInterface *m_Core;
    HANDLE m_Handle;
    LpcEngine *m_Engine;
    SIZE_T m_MaxMessageLength;
    WdfComponentType m_Owner;
};

class LpcCommPort : public LpcPort, public IUMDFLPCCommPortInterface
{
public:
    LpcCommPort(_In_ PLPC_PORT_SETUP Setup, _In_opt_ LpcList *List);
    ~LpcCommPort() override;

    /* IUMDFUnknown */
    ULONG STDMETHODCALLTYPE AddRef(VOID) override;
    ULONG STDMETHODCALLTYPE Release(VOID) override;
    NTSTATUS STDMETHODCALLTYPE QueryInterface(_In_ REFIID Iid, _Out_ PVOID *Object) override;

    /* IUMDFLPCPortInterface */
    VOID STDMETHODCALLTYPE MarkForDelete(VOID) override;
    VOID STDMETHODCALLTYPE SetContext(_In_opt_ PVOID Context) override;
    PVOID STDMETHODCALLTYPE GetContext(VOID) override;
    NTSTATUS STDMETHODCALLTYPE ImpersonateClient(_In_ SECURITY_IMPERSONATION_LEVEL Level,
                                                 _In_ PPORT_MESSAGE Message) override;
    VOID STDMETHODCALLTYPE FastReply(_In_ ULONG MessageId,
                                     _In_reads_bytes_(BodyCb) PVOID Body,
                                     _In_ ULONG BodyCb) override;

    /* IUMDFLPCCommPortInterface */
    HANDLE STDMETHODCALLTYPE PeerProcessId(VOID) override;
    VOID STDMETHODCALLTYPE Disconnect(VOID) override;
    NTSTATUS STDMETHODCALLTYPE CreateSecurityContext(_In_ PSECURITY_QUALITY_OF_SERVICE Qos,
                                                     _In_opt_ PVOID Reserved,
                                                     _Out_ PHANDLE SecurityContext) override;
    NTSTATUS STDMETHODCALLTYPE DeleteSecurityContext(_In_ HANDLE SecurityContext) override;
    BOOL STDMETHODCALLTYPE FindMessage(_In_ ULONG MessageId,
                                       _Out_ IUMDFLPCMessage **Message,
                                       _Out_opt_ PVOID *LockTicket) override;
    WUDF_LPC_CLIENT_IDENTIFIER STDMETHODCALLTYPE GetClientIdentifier(VOID) override;

    /* LpcPort */
    VOID Retire(VOID) override;
    BOOLEAN Dispatch(_In_ PPORT_MESSAGE Message, _In_ PALPC_MESSAGE_ATTRIBUTES Attributes) override;
    NTSTATUS Transmit(_In_ ULONG Flags,
                      _In_ PPORT_MESSAGE Message,
                      _In_opt_ PALPC_MESSAGE_ATTRIBUTES Attributes,
                      _In_ ULONG TimeoutSeconds,
                      _In_ BOOLEAN ReplyExpected) override;
    IUMDFLPCCommPortInterface *AsCommPort(VOID) override { return this; }
    IUMDFLPCPortInterface *AsPortInterface(VOID) override { return this; }

private:
    static VOID NTAPI TimerTick(_In_opt_ PVOID Context);
    VOID ExpireMessages(_In_ BOOLEAN Force);
    VOID DropTimedRequest(VOID);

    LpcList *m_HomeList;
    LpcList *m_Pending;
    HANDLE m_PeerProcessId;
    LpcTimerPacket *m_TimerPacket;
    PPORT_MESSAGE m_FastReply;
    PALPC_MESSAGE_ATTRIBUTES m_FastReplyAttributes;
    PVOID m_FastReplyBody;
    ULONG m_TimedRequests;
    BOOLEAN m_TimerPacketActive;
    BOOLEAN m_CloseSeen;
    WUDF_LPC_CLIENT_IDENTIFIER m_ClientIdentifier;
};

class LpcConnPort : public LpcPort, public IUMDFLPCConnPortInterface
{
public:
    LpcConnPort(_In_ PLPC_PORT_SETUP Setup, _In_ LpcList *List);
    ~LpcConnPort() override;

    /* IUMDFUnknown */
    ULONG STDMETHODCALLTYPE AddRef(VOID) override;
    ULONG STDMETHODCALLTYPE Release(VOID) override;
    NTSTATUS STDMETHODCALLTYPE QueryInterface(_In_ REFIID Iid, _Out_ PVOID *Object) override;

    /* IUMDFLPCPortInterface */
    VOID STDMETHODCALLTYPE MarkForDelete(VOID) override;
    VOID STDMETHODCALLTYPE SetContext(_In_opt_ PVOID Context) override;
    PVOID STDMETHODCALLTYPE GetContext(VOID) override;
    NTSTATUS STDMETHODCALLTYPE ImpersonateClient(_In_ SECURITY_IMPERSONATION_LEVEL Level,
                                                 _In_ PPORT_MESSAGE Message) override;
    VOID STDMETHODCALLTYPE FastReply(_In_ ULONG MessageId,
                                     _In_reads_bytes_(BodyCb) PVOID Body,
                                     _In_ ULONG BodyCb) override;

    /* IUMDFLPCConnPortInterface */
    NTSTATUS STDMETHODCALLTYPE SetAccessControl(_In_ HANDLE Token, _In_opt_ PWSTR Sddl) override;
    NTSTATUS STDMETHODCALLTYPE ClearAccessControl(_In_ HANDLE Token) override;
    HANDLE STDMETHODCALLTYPE GetPortHandle(VOID) override;

    /* LpcPort */
    VOID Retire(VOID) override;
    BOOLEAN Dispatch(_In_ PPORT_MESSAGE Message, _In_ PALPC_MESSAGE_ATTRIBUTES Attributes) override;
    NTSTATUS Transmit(_In_ ULONG Flags,
                      _In_ PPORT_MESSAGE Message,
                      _In_opt_ PALPC_MESSAGE_ATTRIBUTES Attributes,
                      _In_ ULONG TimeoutSeconds,
                      _In_ BOOLEAN ReplyExpected) override;
    IUMDFLPCPortInterface *AsPortInterface(VOID) override { return this; }

private:
    BOOLEAN AcceptClient(_In_ PPORT_MESSAGE Message, _In_ PALPC_MESSAGE_ATTRIBUTES Attributes);
    BOOLEAN IsSecureCompanionHost(VOID);

    LpcList *m_HomeList;
    LpcList *m_CommPorts;
    BOOLEAN m_BypassProcessIdCheck;
    BOOLEAN m_ExpectSecureClient;
    HANDLE m_SecureClientEvent;
};

class LpcMessage : public LpcObject, public IUMDFLPCMessage
{
public:
    static NTSTATUS Create(_In_ LpcCommPort *Port,
                           _In_ BOOLEAN Reserve,
                           _In_ SIZE_T BodyCb,
                           _In_ SIZE_T ReplyCb,
                           _In_ SIZE_T DataCb,
                           _In_ SIZE_T ReplyDataCb,
                           _In_opt_ PALPC_SECURITY_ATTR Security,
                           _Out_ IUMDFLPCMessage **Message);

    ~LpcMessage() override;

    /* IUMDFUnknown */
    ULONG STDMETHODCALLTYPE AddRef(VOID) override;
    ULONG STDMETHODCALLTYPE Release(VOID) override;
    NTSTATUS STDMETHODCALLTYPE QueryInterface(_In_ REFIID Iid, _Out_ PVOID *Object) override;

    /* IUMDFLPCMessage */
    PVOID STDMETHODCALLTYPE MessageBody(_In_ SIZE_T BodyCb) override;
    NTSTATUS STDMETHODCALLTYPE Send(_In_ PFN_WUDF_LPC_REPLY ReplyRoutine,
                                    _In_opt_ PVOID Context,
                                    _In_ ULONG TimeoutSeconds,
                                    _In_opt_ PFN_WUDF_LPC_TIMEOUT TimeoutRoutine) override;
    PWUDFMESSAGE_REPLY_HEADER STDMETHODCALLTYPE SendWait(_In_ LARGE_INTEGER Timeout,
                                                         _Out_ NTSTATUS *Status) override;
    VOID STDMETHODCALLTYPE CopyMessageData(_Inout_updates_bytes_(DataCb) PVOID Data,
                                           _In_ SIZE_T DataCb,
                                           _In_ SIZE_T Offset,
                                           _In_ BOOLEAN CopyToSection) override;
    NTSTATUS STDMETHODCALLTYPE ResetDataBuffer(_In_ SIZE_T DataCb, _In_ SIZE_T ReplyDataCb) override;
    VOID STDMETHODCALLTYPE UnlockPendingMessage(_In_opt_ PVOID Context) override;
    PVOID STDMETHODCALLTYPE GetReplyContextLocked(_In_opt_ PVOID Context) override;
    SIZE_T STDMETHODCALLTYPE GetMessageDataLength(VOID) override;
    SIZE_T STDMETHODCALLTYPE GetMessageReplyDataLength(VOID) override;
    VOID STDMETHODCALLTYPE ResetMessageBody(_In_ SIZE_T BodyCb, _In_ SIZE_T ReplyCb) override;

    /* Used by the communication port */
    PVOID LockForReply(VOID);
    VOID CompleteReply(_In_reads_bytes_(ReplyCb) PWUDFMESSAGE_REPLY_HEADER Reply,
                       _In_ SIZE_T ReplyCb,
                       _In_opt_ PWUDF_PROBLEM Problem);
    NTSTATUS AskForMoreTime(_Out_ PULONG NewTimeoutSeconds);
    PALPC_CONTEXT_ATTR ContextAttribute(VOID);

    ULONG m_SecondsLeft;
    BOOLEAN m_TimedOut;
    BOOLEAN m_HasTimeout;
    ULONG m_MessageId;

private:
    LpcMessage(_In_ LpcCommPort *Port,
               _In_ BOOLEAN Reserve,
               _In_ SIZE_T BodyCb,
               _In_ SIZE_T ReplyCb,
               _In_ SIZE_T DataCb,
               _In_ SIZE_T ReplyDataCb,
               _In_opt_ PALPC_SECURITY_ATTR Security,
               _In_ SIZE_T AttributesCb,
               _In_ ULONG AttributeFlags);

    VOID CheckTicket(_In_opt_ PVOID Ticket);
    VOID ReleaseDataView(VOID);

    LpcCommPort *m_Port;
    IUMDFEvent *m_ReplyGate;
    BOOLEAN m_Replied;
    PFN_WUDF_LPC_REPLY m_ReplyRoutine;
    PFN_WUDF_LPC_TIMEOUT m_TimeoutRoutine;
    PVOID m_ReplyContext;
    PPORT_MESSAGE m_Header;
    SIZE_T m_BodyCb;
    SIZE_T m_ReplyCb;
    SIZE_T m_DataCb;
    SIZE_T m_ReplyDataCb;
    SIZE_T m_AttributesCb;
    PALPC_MESSAGE_ATTRIBUTES m_Attributes;
    BOOLEAN m_Reserved;
    IUMDFLPCCorePortInterface *m_Core;
};

class LpcReply : public LpcObject, public IUMDFLPCReply
{
public:
    LpcReply(_In_ LpcPort *Port, _In_ SIZE_T BodyCb, _In_ ULONG MessageId, _In_ BOOLEAN UnmapView);
    ~LpcReply() override;

    /* IUMDFUnknown */
    ULONG STDMETHODCALLTYPE AddRef(VOID) override;
    ULONG STDMETHODCALLTYPE Release(VOID) override;
    NTSTATUS STDMETHODCALLTYPE QueryInterface(_In_ REFIID Iid, _Out_ PVOID *Object) override;

    /* IUMDFLPCReply */
    PVOID STDMETHODCALLTYPE MessageBody(_In_ SIZE_T BodyCb) override;
    NTSTATUS STDMETHODCALLTYPE Reply(_In_ ULONG MessageId, _In_opt_ IUMDFLPCPortInterface *Port) override;
    VOID STDMETHODCALLTYPE SetContext(_In_opt_ PVOID Context) override;
    PVOID STDMETHODCALLTYPE GetContext(VOID) override;
    VOID STDMETHODCALLTYPE SetMessageID(_In_ ULONG MessageId) override;

private:
    LpcPort *m_Port;
    SIZE_T m_MaxBodyCb;
    PALPC_MESSAGE_ATTRIBUTES m_Attributes;
    PVOID m_Context;
    PPORT_MESSAGE m_Header;
};

class LpcTimerPacket : public IUMDFPeriodicTimerCallbackPacket
{
public:
    LpcTimerPacket(_In_ PFN_WUDF_PERIODIC_CALLBACK Callback, _In_opt_ PVOID Context);
    virtual ~LpcTimerPacket() {}

    ULONG STDMETHODCALLTYPE AddRef(VOID) override;
    ULONG STDMETHODCALLTYPE Release(VOID) override;
    NTSTATUS STDMETHODCALLTYPE QueryInterface(_In_ REFIID Iid, _Out_ PVOID *Object) override;

    ULONG m_Generation;
    LpcTimerPacket *m_Next;
    PFN_WUDF_PERIODIC_CALLBACK m_Callback;
    PVOID m_Context;

private:
    LONG m_References;
};

class LpcPeriodicTimer : public IUMDFPeriodicTimer
{
public:
    explicit LpcPeriodicTimer(_In_ ULONG PeriodSeconds);
    virtual ~LpcPeriodicTimer();

    ULONG STDMETHODCALLTYPE AddRef(VOID) override;
    ULONG STDMETHODCALLTYPE Release(VOID) override;
    NTSTATUS STDMETHODCALLTYPE QueryInterface(_In_ REFIID Iid, _Out_ PVOID *Object) override;

    VOID STDMETHODCALLTYPE MarkForDelete(VOID) override;
    VOID STDMETHODCALLTYPE InstallCallbackPacket(_In_ IUMDFPeriodicTimerCallbackPacket *Packet) override;
    VOID STDMETHODCALLTYPE UninstallCallbackPacket(_In_ IUMDFPeriodicTimerCallbackPacket *Packet) override;
    VOID STDMETHODCALLTYPE FlushQueuedCallbackPacket(VOID) override;

    NTSTATUS m_Status;

private:
    static VOID NTAPI Expired(_In_opt_ PVOID Context);
    VOID RunPackets(VOID);

    IUMDFLock *m_Lock;
    LONG m_References;
    ULONG m_Generation;
    LpcTimerPacket *m_Packets;
    IUMDFTimer *m_Timer;
    IUMDFEvent *m_Idle;
    LARGE_INTEGER m_FirstDue;
    LONG m_PeriodMs;
};

/* The IUMDFLPC object; owns the port lists for one component */
class LpcEngine : public IUMDFLPC
{
public:
    LpcEngine(_In_ WdfComponentType Owner, _In_opt_ LpcPeriodicTimer *Timer);
    virtual ~LpcEngine();

    ULONG STDMETHODCALLTYPE AddRef(VOID) override;
    ULONG STDMETHODCALLTYPE Release(VOID) override;
    NTSTATUS STDMETHODCALLTYPE QueryInterface(_In_ REFIID Iid, _Out_ PVOID *Object) override;

    VOID STDMETHODCALLTYPE RetrieveMessage(VOID) override;
    VOID STDMETHODCALLTYPE RetrieveMessageCompanion(_In_ IUMDFLPCConnPortInterface *Port) override;
    NTSTATUS STDMETHODCALLTYPE Connect(_In_ PCWSTR PortName,
                                       _In_ IUMDFLPCNotification *Notification,
                                       _In_opt_ HANDLE ServerProcessId,
                                       _In_opt_ PSID ServerSid,
                                       _In_opt_ PVOID IoObject,
                                       _In_ WUDF_LPC_CLIENT_IDENTIFIER ClientIdentifier,
                                       _In_ SIZE_T MaxMessageLength,
                                       _Out_ IUMDFLPCCommPortInterface **Port) override;
    IUMDFLPCConnPortInterface * STDMETHODCALLTYPE Listen(_In_ PCWSTR PortName,
                                                         _In_ IUMDFLPCNotification *Notification,
                                                         _In_opt_ PSID *ServerSids,
                                                         _In_ ULONG ServerSidCount,
                                                         _In_ BOOLEAN BypassProcessIdCheck,
                                                         _In_ SIZE_T MaxMessageLength) override;
    BOOLEAN STDMETHODCALLTYPE ValidateReplyMessage(_In_ PWUDFMESSAGE_REPLY_HEADER Reply,
                                                   _In_ WUDFMESSAGE Message,
                                                   _In_ SIZE_T ReplyCb) override;

    NTSTATUS m_Status;
    IUMDFLPCCorePortInterface *m_Core;
    LpcPeriodicTimer *m_Timer;

private:
    LpcPort *NextListener(_Inout_ PULONG LastSerial);

    LONG m_References;
    IUMDFLock *m_Lock;
    LpcList *m_ConnPorts;
    LpcList *m_CommPorts;
    WdfComponentType m_Owner;
};

/* Port limits shared by listen, connect and accept */
VOID
LpcFillPortLimits(
    _Out_ PALPC_PORT_ATTRIBUTES Attributes,
    _In_ ULONG Flags,
    _In_ SIZE_T MaxMessageLength);

/* Size checks for request bodies by message number */
BOOLEAN
LpcValidateRequest(
    _In_reads_bytes_(BodyCb) PWUDFMESSAGE_HEADER Body,
    _In_ SIZE_T BodyCb);

/* Creates a communication port and links it into the engine's list */
LpcCommPort *
LpcCreateCommPort(
    _In_ LpcList *List,
    _In_ PLPC_PORT_SETUP Setup,
    _Out_opt_ NTSTATUS *Status);

/* Returns the first live port whose ALPC handle matches, with a reference */
LpcPort *
LpcFindPortByHandle(
    _In_ LpcList *List,
    _In_ HANDLE Handle);
