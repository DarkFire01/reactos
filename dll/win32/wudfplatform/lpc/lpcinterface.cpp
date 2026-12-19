/*
 * PROJECT:     ReactOS User Mode Driver Framework
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     IUMDFLPC engine and the IUMDFLPCInterface factory
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "lpcp.h"

#define LPC_PORTS_ROOT L"\\UMDFCommunicationPorts"
#define LPC_HOST_PORTS_ROOT L"\\UMDFCommunicationPorts\\WUDF"
#define LPC_PROCESS_MANAGEMENT_PORT L"\\UMDFCommunicationPorts\\ProcessManagement"

/* Directory objects for host ports grant everything to SYSTEM and the UMDF service */
#define LPC_DIRECTORY_ACCESS (STANDARD_RIGHTS_REQUIRED | 0xF)

/* Expired requests are checked once a second */
#define LPC_TIMER_PERIOD_SECONDS 1

/* Legal request and reply body sizes, indexed by WUDFMESSAGE */
static const WUDFMESSAGE_SIZE g_RequestSizes[WudfMsg_Max] =
{
    /* Reserved */                  { 0x00, 0x00,   0x00, 0x00 },
    /* IRP */                       { 0x70, 0x70,   0x60, 0x60 },
    /* IRP_Completion */            { 0x60, 0x60,   0x50, 0x50 },
    /* CREATE_DEVICE_STACK */       { 0x0C, 0x0C,   0x10, 0x10 },
    /* ADD_DEVICE */                { 0x28, 0x28,   0x40, 0x40 },
    /* CREATE */                    { 0x68, 0x68,   0x10, 0x10 },
    /* CLOSE */                     { 0x38, 0x38,   0x04, 0x04 },
    /* CLEANUP */                   { 0x38, 0x38,   0x04, 0x04 },
    /* READ */                      { 0x58, 0x58,   0x04, 0x10 },
    /* WRITE */                     { 0x58, 0x58,   0x04, 0x10 },
    /* IOCONTROL */                 { 0x58, 0x58,   0x04, 0x10 },
    /* FLUSH */                     { 0x40, 0x40,   0x04, 0x10 },
    /* QUERY_INFORMATION_FILE */    { 0x58, 0x58,   0x04, 0x10 },
    /* SET_INFORMATION_FILE */      { 0x58, 0x58,   0x04, 0x10 },
    /* Cancel */                    { 0x38, 0x38,   0x04, 0x04 },
    /* POWER_IRP_COMPLETE */        { 0x20, 0x20,   0x04, 0x04 },
    /* USB_SS_EVENT */              { 0x10, 0x10,   0x04, 0x04 },
    /* CLOSE_DEVICE_STACK */        { 0x10, 0x10,   0x04, 0x04 },
    /* REMOTE_INTERFACE_ARRIVAL */  { 0x28, 0x28,   0x10, 0x10 },
    /* REMOTE_INTERFACE_REMOVAL */  { 0x20, 0x20,   0x04, 0x04 },
    /* TARGET_DEVICE_NOTIFICATION */{ 0x30, 0x30,   0x04, 0x04 },
    /* TRANSPORT_QUERY_ID */        { 0x18, 0x18,   0x04, 0x04 },
    /* COMPANION_ADD */             { 0x18, 0x21A,  0x10, 0x10 },
    /* COMPANION_REMOVE */          { 0x10, 0x10,   0x04, 0x04 },
    /* COMPANION_SYNCHRONOUS_TASK */{ 0x20, 0xFFD7, 0x10, 0xFFD7 },
    /* COMPANION_EVENT */           { 0x28, 0xFFD7, 0x04, 0x04 },
    /* FramworkMax */               { 0x00, 0x00,   0x00, 0x00 },
    /* ExitProcess */               { 0x01, 0x01,   0x04, 0x04 },
    /* ProcMgmt Reserved */         { 0x00, 0x00,   0x00, 0x00 },
    /* ProcMgmt ControlObjectName */{ 0x0C, 0x0C,   0x04, 0x04 },
    /* ProcMgmt QueryProcess */     { 0x10, 0x10,   0x0C, 0x0C },
    /* ProcMgmt OpenProcess */      { 0x10, 0x10,   0x10, 0x10 },
    /* ProcMgmt CloseProcess */     { 0x28, 0x28,   0x04, 0x04 },
    /* Connect */                   { 0x08, 0x08,   0x10, 0x10 },
    /* WMI_POWER_DATA */            { 0x18, 0x18,   0x08, 0x08 },
    /* POFX_EVENT */                { 0x10, 0x10,   0x04, 0x04 },
    /* Custom_Event */              { 0x30, 0x30,   0x04, 0x04 },
};

BOOLEAN
LpcValidateRequest(
    _In_reads_bytes_(BodyCb) PWUDFMESSAGE_HEADER Body,
    _In_ SIZE_T BodyCb)
{
    const WUDFMESSAGE_SIZE *Limits;
    BOOLEAN Valid = FALSE;

    if (BodyCb != 0 && Body->Message < WudfMsg_Max)
    {
        Limits = &g_RequestSizes[Body->Message];
        Valid = (BodyCb >= Limits->MinInputMessageSize && BodyCb <= Limits->MaxInputMessageSize);
    }

    VERIFY_STATIC("request body size does not match its message number", Valid);
    return Valid;
}

/* Engine */

LpcEngine::LpcEngine(
    _In_ WdfComponentType Owner,
    _In_opt_ LpcPeriodicTimer *Timer) :
    m_Status(STATUS_SUCCESS),
    m_Core(NULL),
    m_Timer(NULL),
    m_References(1),
    m_Lock(NULL),
    m_ConnPorts(NULL),
    m_CommPorts(NULL),
    m_Owner(Owner)
{
    LpcCore *Core;
    NTSTATUS Status = STATUS_NO_MEMORY;

    if (!g_LibraryPlatform->AllocateLock(&m_Lock) || m_Lock == NULL)
    {
        m_Lock = NULL;
        m_Status = STATUS_INSUFFICIENT_RESOURCES;
        return;
    }

    Core = new LpcCore();
    if (Core == NULL)
        goto Exit;

    m_Core = Core;
    if (!NT_SUCCESS(Core->m_Status))
        goto Exit;

    m_ConnPorts = new LpcList();
    if (m_ConnPorts == NULL)
        goto Exit;

    Status = m_ConnPorts->m_Status;
    if (!NT_SUCCESS(Status))
    {
        m_ConnPorts->ReleaseAndWait();
        m_ConnPorts = NULL;
        goto Exit;
    }

    m_CommPorts = new LpcList();
    if (m_CommPorts == NULL)
    {
        Status = STATUS_NO_MEMORY;
        goto Exit;
    }

    Status = m_CommPorts->m_Status;
    if (!NT_SUCCESS(Status))
    {
        m_CommPorts->ReleaseAndWait();
        m_CommPorts = NULL;
        goto Exit;
    }

    if (Timer != NULL)
    {
        m_Timer = Timer;
        m_Timer->AddRef();
    }
    else if (!g_SecureMode)
    {
        /* Secure hosts run without request timeouts */
        m_Timer = new LpcPeriodicTimer(LPC_TIMER_PERIOD_SECONDS);
        if (m_Timer != NULL && !NT_SUCCESS(m_Timer->m_Status))
        {
            m_Timer->Release();
            m_Timer = NULL;
        }

        if (m_Timer == NULL)
            Status = STATUS_NO_MEMORY;
    }

Exit:
    m_Status = Status;
}

LpcEngine::~LpcEngine()
{
    LpcObject *Port;

    /* The list owns one reference to each port it still holds */
    if (m_CommPorts != NULL)
    {
        while ((Port = m_CommPorts->FirstLiveLocked()) != NULL)
        {
            m_CommPorts->UnlockObject();
            Port->Retire();
            Port->ReleaseObject();
        }
        m_CommPorts->UnlockObject();
    }

    if (m_ConnPorts != NULL)
    {
        while ((Port = m_ConnPorts->FirstLiveLocked()) != NULL)
        {
            m_ConnPorts->UnlockObject();
            Port->Retire();
            Port->ReleaseObject();
        }
        m_ConnPorts->UnlockObject();
    }

    if (m_CommPorts != NULL)
        m_CommPorts->ReleaseAndWait();

    if (m_ConnPorts != NULL)
        m_ConnPorts->ReleaseAndWait();

    if (m_Timer != NULL)
        m_Timer->Release();

    if (m_Core != NULL)
        m_Core->Release();

    if (m_Lock != NULL)
        m_Lock->Release();
}

ULONG
STDMETHODCALLTYPE
LpcEngine::AddRef(VOID)
{
    return (ULONG)InterlockedIncrement(&m_References);
}

ULONG
STDMETHODCALLTYPE
LpcEngine::Release(VOID)
{
    LONG Count = InterlockedDecrement(&m_References);

    VERIFY_STATIC("double release object", Count != -1);

    if (Count == 0)
        delete this;

    return (ULONG)Count;
}

NTSTATUS
STDMETHODCALLTYPE
LpcEngine::QueryInterface(
    _In_ REFIID Iid,
    _Out_ PVOID *Object)
{
    if (IsEqualIID(Iid, IID_IUMDFUnknown))
    {
        *Object = static_cast<IUMDFLPC *>(this);
        return STATUS_SUCCESS;
    }

    *Object = NULL;
    return STATUS_NOINTERFACE;
}

NTSTATUS
STDMETHODCALLTYPE
LpcEngine::Connect(
    _In_ PCWSTR PortName,
    _In_ IUMDFLPCNotification *Notification,
    _In_opt_ HANDLE ServerProcessId,
    _In_opt_ PSID ServerSid,
    _In_opt_ PVOID IoObject,
    _In_ WUDF_LPC_CLIENT_IDENTIFIER ClientIdentifier,
    _In_ SIZE_T MaxMessageLength,
    _Out_ IUMDFLPCCommPortInterface **Port)
{
    LPC_PORT_SETUP Setup;
    LpcCommPort *Created;
    NTSTATUS Status;

    RtlZeroMemory(&Setup, sizeof(Setup));
    Setup.Name = PortName;
    Setup.Notification = Notification;
    Setup.Engine = this;
    Setup.MaxMessageLength = MaxMessageLength;
    Setup.Owner = m_Owner;
    Setup.PeerProcessId = ServerProcessId;
    Setup.ClientIdentifier = ClientIdentifier;
    Setup.ServerSid = ServerSid;
    Setup.IoObject = IoObject;

    Created = LpcCreateCommPort(m_CommPorts, &Setup, &Status);
    if (NT_SUCCESS(Status))
        *Port = Created;
    else
        UmdfDbgPrint("UMDF: connecting to %S failed %#x\n", PortName, Status);

    return Status;
}

IUMDFLPCConnPortInterface *
STDMETHODCALLTYPE
LpcEngine::Listen(
    _In_ PCWSTR PortName,
    _In_ IUMDFLPCNotification *Notification,
    _In_opt_ PSID *ServerSids,
    _In_ ULONG ServerSidCount,
    _In_ BOOLEAN BypassProcessIdCheck,
    _In_ SIZE_T MaxMessageLength)
{
    LPC_PORT_SETUP Setup;
    LpcConnPort *Listener;

    RtlZeroMemory(&Setup, sizeof(Setup));
    Setup.Name = PortName;
    Setup.Notification = Notification;
    Setup.Engine = this;
    Setup.MaxMessageLength = MaxMessageLength;
    Setup.Owner = m_Owner;
    Setup.CommPorts = m_CommPorts;
    Setup.ServerSids = ServerSids;
    Setup.ServerSidCount = ServerSidCount;
    Setup.BypassProcessIdCheck = BypassProcessIdCheck;

    /* No handle is passed in, so this always opens a fresh listener */
    Listener = new LpcConnPort(&Setup, m_ConnPorts);
    if (Listener == NULL)
        return NULL;

    if (!NT_SUCCESS(Listener->m_Status))
    {
        Listener->Retire();
        Listener->ReleaseObject();
        return NULL;
    }

    return Listener;
}

/* Picks the live listener with the next higher serial number, with a reference */
LpcPort *
LpcEngine::NextListener(
    _Inout_ PULONG LastSerial)
{
    LpcObject *Object;
    LpcObject *Best = NULL;
    ULONG Wanted = *LastSerial + 1;

    m_ConnPorts->LockObject();

    for (Object = m_ConnPorts->m_First; Object != NULL; Object = Object->m_Next)
    {
        if (Object->m_Retired || Object->m_SerialNumber < Wanted)
            continue;

        if (Best == NULL || Object->m_SerialNumber < Best->m_SerialNumber)
            Best = Object;

        if (Best->m_SerialNumber == Wanted)
            break;
    }

    if (Best != NULL)
    {
        Best->AddRefObject();
        *LastSerial = Best->m_SerialNumber;
    }

    m_ConnPorts->UnlockObject();

    return static_cast<LpcPort *>(Best);
}

/* Takes at most one waiting message from every listener */
VOID
STDMETHODCALLTYPE
LpcEngine::RetrieveMessage(VOID)
{
    LPC_RECEIVE_BUFFER Buffer;
    LpcPort *Listener;
    ULONG LastSerial = 0;
    SIZE_T MessageCb;
    NTSTATUS Status;

    while ((Listener = NextListener(&LastSerial)) != NULL)
    {
        RtlZeroMemory(&Buffer, sizeof(Buffer));

        if (Listener->m_Handle != NULL)
        {
            Buffer.Attributes.MessageAttributes.AllocatedAttributes = ALPC_MESSAGE_SECURITY_ATTRIBUTE |
                                                                      ALPC_MESSAGE_VIEW_ATTRIBUTE |
                                                                      ALPC_MESSAGE_CONTEXT_ATTRIBUTE;
            MessageCb = sizeof(Buffer.Message);

            Status = m_Core->GetMessage(Listener->m_Handle,
                                        &Buffer.Message.Header,
                                        &MessageCb,
                                        &Buffer.Attributes.MessageAttributes);
            if (NT_SUCCESS(Status))
                Listener->Dispatch(&Buffer.Message.Header, &Buffer.Attributes.MessageAttributes);
        }

        Listener->ReleaseObject();
    }
}

/* Companion messages may be larger than the routine receive buffer */
VOID
STDMETHODCALLTYPE
LpcEngine::RetrieveMessageCompanion(
    _In_ IUMDFLPCConnPortInterface *Port)
{
    LPC_RECEIVE_BUFFER Buffer;
    PPORT_MESSAGE Message = &Buffer.Message.Header;
    PPORT_MESSAGE Large = NULL;
    LpcPort *Listener = NULL;
    SIZE_T MessageCb = sizeof(Buffer.Message);
    NTSTATUS Status;

    RtlZeroMemory(&Buffer, sizeof(Buffer));

    Status = Port->QueryInterface(IID_WdfLpcPort, (PVOID *)&Listener);
    if (!NT_SUCCESS(Status) || Listener->m_Handle == NULL)
        return;

    Buffer.Attributes.MessageAttributes.AllocatedAttributes = ALPC_MESSAGE_SECURITY_ATTRIBUTE |
                                                              ALPC_MESSAGE_VIEW_ATTRIBUTE |
                                                              ALPC_MESSAGE_CONTEXT_ATTRIBUTE;

    for (;;)
    {
        Status = m_Core->GetMessage(Listener->m_Handle,
                                    Message,
                                    &MessageCb,
                                    &Buffer.Attributes.MessageAttributes);
        if (NT_SUCCESS(Status))
            break;

        /* One retry with the largest possible message */
        if (Status != STATUS_BUFFER_TOO_SMALL || MessageCb <= LPC_RECEIVE_MESSAGE_SIZE || Large != NULL)
            goto Exit;

        Large = (PPORT_MESSAGE)new UCHAR[LPC_LARGE_RECEIVE_SIZE];
        if (Large == NULL)
            return;

        MessageCb = LPC_LARGE_RECEIVE_SIZE;
        Message = Large;
    }

    Listener->Dispatch(Message, &Buffer.Attributes.MessageAttributes);

Exit:
    delete[] (PUCHAR)Large;
}

BOOLEAN
STDMETHODCALLTYPE
LpcEngine::ValidateReplyMessage(
    _In_ PWUDFMESSAGE_REPLY_HEADER Reply,
    _In_ WUDFMESSAGE Message,
    _In_ SIZE_T ReplyCb)
{
    const WUDFMESSAGE_SIZE *Limits;

    if ((ULONG)Message >= WudfMsg_Max || ReplyCb < sizeof(*Reply))
        return FALSE;

    /* STATUS_PENDING never travels back as a final answer */
    if (Reply->NtStatus == STATUS_PENDING)
        return FALSE;

    Limits = &g_RequestSizes[Message];
    return ReplyCb >= Limits->MinOutputMessageSize && ReplyCb <= Limits->MaxOutputMessageSize;
}

/* Factory */

class LpcFactory : public IUMDFLPCInterface
{
public:
    LpcFactory() : m_References(1) {}
    virtual ~LpcFactory() {}

    ULONG STDMETHODCALLTYPE AddRef(VOID) override;
    ULONG STDMETHODCALLTYPE Release(VOID) override;
    NTSTATUS STDMETHODCALLTYPE QueryInterface(_In_ REFIID Iid, _Out_ PVOID *Object) override;

    PCWSTR STDMETHODCALLTYPE WdfGetLpcPortBaseName(_In_ WdfComponentType Component) override;
    NTSTATUS STDMETHODCALLTYPE WdfCreateHostProcessLpcObjectDirectory(_In_ PCWSTR Name,
                                                                      _Out_ PHANDLE Directory) override;
    PCWSTR STDMETHODCALLTYPE WdfGetProcessManagementName(VOID) override;
    NTSTATUS STDMETHODCALLTYPE GetPeriodicTimer(_Out_ IUMDFPeriodicTimer **Timer,
                                                _In_ ULONG PeriodSeconds,
                                                _In_opt_ PVOID IoObject) override;
    NTSTATUS STDMETHODCALLTYPE GetPeriodicTimerCallbackPacket(_Out_ IUMDFPeriodicTimerCallbackPacket **Packet,
                                                              _In_ PFN_WUDF_PERIODIC_CALLBACK Callback,
                                                              _In_opt_ PVOID Context) override;
    NTSTATUS STDMETHODCALLTYPE WdfGetLpc(_Out_ IUMDFLPC **Lpc,
                                         _In_ WdfComponentType Owner,
                                         _In_opt_ IUMDFPeriodicTimer *Timer) override;
    NTSTATUS STDMETHODCALLTYPE WdfGetLpcMessage(_Out_ IUMDFLPCMessage **Message,
                                                _In_ SIZE_T BodyCb,
                                                _In_ SIZE_T ReplyCb,
                                                _In_ IUMDFLPCCommPortInterface *Port,
                                                _In_ SIZE_T DataCb,
                                                _In_ SIZE_T ReplyDataCb,
                                                _In_opt_ PALPC_SECURITY_ATTR Security,
                                                _In_ BOOLEAN Reserve) override;
    NTSTATUS STDMETHODCALLTYPE WdfGetLpcReply(_Out_ IUMDFLPCReply **Reply,
                                              _In_ IUMDFLPCPortInterface *Port,
                                              _In_ SIZE_T BodyCb,
                                              _In_ ULONG MessageId,
                                              _In_ BOOLEAN UnmapView) override;

private:
    LONG m_References;
};

ULONG
STDMETHODCALLTYPE
LpcFactory::AddRef(VOID)
{
    return (ULONG)InterlockedIncrement(&m_References);
}

ULONG
STDMETHODCALLTYPE
LpcFactory::Release(VOID)
{
    LONG Count = InterlockedDecrement(&m_References);

    VERIFY_STATIC("double release object", Count != -1);

    if (Count == 0)
        delete this;

    return (ULONG)Count;
}

NTSTATUS
STDMETHODCALLTYPE
LpcFactory::QueryInterface(
    _In_ REFIID Iid,
    _Out_ PVOID *Object)
{
    if (IsEqualIID(Iid, IID_IUMDFUnknown))
    {
        *Object = static_cast<IUMDFLPCInterface *>(this);
        return STATUS_SUCCESS;
    }

    *Object = NULL;
    return STATUS_NOINTERFACE;
}

PCWSTR
STDMETHODCALLTYPE
LpcFactory::WdfGetLpcPortBaseName(
    _In_ WdfComponentType Component)
{
    switch (Component)
    {
        case WdfComponentReflector:
        case WdfComponentDriverManager:
            return LPC_PORTS_ROOT;

        case WdfComponentHost:
            return LPC_HOST_PORTS_ROOT;

        default:
            VERIFY_STATIC("unexpected UMDF component", FALSE);
            return NULL;
    }
}

PCWSTR
STDMETHODCALLTYPE
LpcFactory::WdfGetProcessManagementName(VOID)
{
    return LPC_PROCESS_MANAGEMENT_PORT;
}

NTSTATUS
STDMETHODCALLTYPE
LpcFactory::WdfCreateHostProcessLpcObjectDirectory(
    _In_ PCWSTR Name,
    _Out_ PHANDLE Directory)
{
    UNICODE_STRING DirectoryName;
    OBJECT_ATTRIBUTES ObjectAttributes;
    PSECURITY_DESCRIPTOR Descriptor = NULL;
    PSID Sids[2] = { NULL, NULL };
    HANDLE Handle = NULL;
    NTSTATUS Status;
    ULONG Index;

    if (Name == NULL)
    {
        *Directory = NULL;
        return STATUS_SUCCESS;
    }

    RtlInitUnicodeString(&DirectoryName, Name);

    /* The host runs as LocalService; the UMDF service connects to its ports */
    Sids[0] = g_LibrarySecurity->AllocateWellKnownSid(WinLocalServiceSid);
    if (Sids[0] != NULL)
        Sids[1] = g_LibrarySecurity->AllocateServiceSid(L"WudfSvc");

    if (Sids[0] == NULL || Sids[1] == NULL)
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Exit;
    }

    Descriptor = g_LibrarySecurity->AllocateSecurityDescriptor(Sids, RTL_NUMBER_OF(Sids));
    if (Descriptor == NULL)
    {
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto Exit;
    }

    InitializeObjectAttributes(&ObjectAttributes, &DirectoryName, 0, NULL, Descriptor);

    Status = NtCreateDirectoryObject(&Handle, LPC_DIRECTORY_ACCESS, &ObjectAttributes);
    if (Status == STATUS_OBJECT_NAME_COLLISION)
    {
        /* Someone else made it first; nothing to hand back */
        Handle = NULL;
        Status = STATUS_SUCCESS;
    }
    else if (!NT_SUCCESS(Status))
    {
        UmdfDbgPrint("UMDF: creating directory %wZ failed %#x\n", &DirectoryName, Status);
        goto Exit;
    }

    *Directory = Handle;

Exit:
    delete[] (PUCHAR)Descriptor;

    for (Index = 0; Index < RTL_NUMBER_OF(Sids); Index++)
        g_LibrarySecurity->FreeSid(Sids[Index]);

    return Status;
}

NTSTATUS
STDMETHODCALLTYPE
LpcFactory::GetPeriodicTimer(
    _Out_ IUMDFPeriodicTimer **Timer,
    _In_ ULONG PeriodSeconds,
    _In_opt_ PVOID IoObject)
{
    LpcPeriodicTimer *Created;

    UNREFERENCED_PARAMETER(IoObject);

    *Timer = NULL;

    Created = new LpcPeriodicTimer(PeriodSeconds);
    if (Created != NULL && !NT_SUCCESS(Created->m_Status))
    {
        Created->Release();
        Created = NULL;
    }

    if (Created == NULL)
        return STATUS_UNSUCCESSFUL;

    *Timer = Created;
    return STATUS_SUCCESS;
}

NTSTATUS
STDMETHODCALLTYPE
LpcFactory::GetPeriodicTimerCallbackPacket(
    _Out_ IUMDFPeriodicTimerCallbackPacket **Packet,
    _In_ PFN_WUDF_PERIODIC_CALLBACK Callback,
    _In_opt_ PVOID Context)
{
    LpcTimerPacket *Created;

    *Packet = NULL;

    Created = new LpcTimerPacket(Callback, Context);
    if (Created == NULL)
        return STATUS_NO_MEMORY;

    *Packet = Created;
    return STATUS_SUCCESS;
}

NTSTATUS
STDMETHODCALLTYPE
LpcFactory::WdfGetLpc(
    _Out_ IUMDFLPC **Lpc,
    _In_ WdfComponentType Owner,
    _In_opt_ IUMDFPeriodicTimer *Timer)
{
    LpcEngine *Engine;
    NTSTATUS Status;

    *Lpc = NULL;

    Engine = new LpcEngine(Owner, static_cast<LpcPeriodicTimer *>(Timer));
    if (Engine == NULL)
        return STATUS_NO_MEMORY;

    Status = Engine->m_Status;
    if (!NT_SUCCESS(Status))
    {
        Engine->Release();
        return Status;
    }

    *Lpc = Engine;
    return STATUS_SUCCESS;
}

NTSTATUS
STDMETHODCALLTYPE
LpcFactory::WdfGetLpcMessage(
    _Out_ IUMDFLPCMessage **Message,
    _In_ SIZE_T BodyCb,
    _In_ SIZE_T ReplyCb,
    _In_ IUMDFLPCCommPortInterface *Port,
    _In_ SIZE_T DataCb,
    _In_ SIZE_T ReplyDataCb,
    _In_opt_ PALPC_SECURITY_ATTR Security,
    _In_ BOOLEAN Reserve)
{
    return LpcMessage::Create(static_cast<LpcCommPort *>(Port),
                              Reserve,
                              BodyCb,
                              ReplyCb,
                              DataCb,
                              ReplyDataCb,
                              Security,
                              Message);
}

NTSTATUS
STDMETHODCALLTYPE
LpcFactory::WdfGetLpcReply(
    _Out_ IUMDFLPCReply **Reply,
    _In_ IUMDFLPCPortInterface *Port,
    _In_ SIZE_T BodyCb,
    _In_ ULONG MessageId,
    _In_ BOOLEAN UnmapView)
{
    LpcPort *Target = NULL;
    LpcReply *Created;
    NTSTATUS Status;

    *Reply = NULL;

    Status = Port->QueryInterface(IID_WdfLpcPort, (PVOID *)&Target);
    if (!NT_SUCCESS(Status))
        return Status;

    Created = new LpcReply(Target, BodyCb, MessageId, UnmapView);
    if (Created == NULL)
        return STATUS_NO_MEMORY;

    Status = Created->m_Status;
    if (!NT_SUCCESS(Status))
    {
        Created->ReleaseObject();
        return Status;
    }

    *Reply = Created;
    return STATUS_SUCCESS;
}

extern "C"
NTSTATUS
NTAPI
WdfGetLpcInterface(
    _Out_ IUMDFLPCInterface **Interface)
{
    LpcFactory *Factory = new LpcFactory();

    *Interface = Factory;
    return (Factory != NULL) ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL;
}
