/*
 * PROJECT:     ReactOS User Mode Driver Framework
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     IUMDFLPCCorePortInterface over the NtAlpc system calls
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "lpcp.h"

/* Flags the host and reflector ports are created with */
#define LPC_LISTEN_FLAGS 0x00060000
#define LPC_SECURE_LISTEN_FLAGS 0x01070000

/* Connection attempts give up after 15 seconds */
#define LPC_CONNECT_TIMEOUT (-150000000LL)

/* Every UMDF port gets the same limits and an anonymous, dynamic QoS */
VOID
LpcFillPortLimits(
    _Out_ PALPC_PORT_ATTRIBUTES Attributes,
    _In_ ULONG Flags,
    _In_ SIZE_T MaxMessageLength)
{
    RtlZeroMemory(Attributes, sizeof(*Attributes));
    Attributes->Flags = Flags;
    Attributes->SecurityQos.Length = sizeof(Attributes->SecurityQos);
    Attributes->SecurityQos.ImpersonationLevel = SecurityAnonymous;
    Attributes->SecurityQos.ContextTrackingMode = SECURITY_DYNAMIC_TRACKING;
    Attributes->SecurityQos.EffectiveOnly = TRUE;
    Attributes->MaxMessageLength = (MaxMessageLength != 0) ? MaxMessageLength : WUDF_LPC_MAX_MESSAGE_LENGTH;
    Attributes->MaxPoolUsage = WUDF_LPC_MAX_VIEW_SIZE;
    Attributes->MaxSectionSize = WUDF_LPC_MAX_VIEW_SIZE;
    Attributes->MaxViewSize = WUDF_LPC_MAX_VIEW_SIZE;
    Attributes->MaxTotalSectionSize = WUDF_LPC_MAX_TOTAL_SECTION_SIZE;
}

LpcCore::LpcCore() :
    m_Status(STATUS_SUCCESS),
    m_Lock(NULL),
    m_References(1)
{
    if (!g_LibraryPlatform->AllocateLock(&m_Lock) || m_Lock == NULL)
    {
        m_Lock = NULL;
        m_Status = STATUS_INSUFFICIENT_RESOURCES;
    }
}

LpcCore::~LpcCore()
{
    if (m_Lock != NULL)
        m_Lock->Release();
}

ULONG
STDMETHODCALLTYPE
LpcCore::AddRef(VOID)
{
    return (ULONG)InterlockedIncrement(&m_References);
}

ULONG
STDMETHODCALLTYPE
LpcCore::Release(VOID)
{
    LONG Count = InterlockedDecrement(&m_References);

    VERIFY_STATIC("double release object", Count != -1);

    if (Count == 0)
        delete this;

    return (ULONG)Count;
}

NTSTATUS
STDMETHODCALLTYPE
LpcCore::QueryInterface(
    _In_ REFIID Iid,
    _Out_ PVOID *Object)
{
    if (IsEqualIID(Iid, IID_IUMDFUnknown))
    {
        *Object = this;
        return STATUS_SUCCESS;
    }

    *Object = NULL;
    return STATUS_NOINTERFACE;
}

NTSTATUS
STDMETHODCALLTYPE
LpcCore::Listen(
    _In_ PCWSTR PortName,
    _In_opt_ PSECURITY_DESCRIPTOR SecurityDescriptor,
    _In_ SIZE_T MaxMessageLength,
    _Out_ PHANDLE Port)
{
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES ObjectAttributes;
    ALPC_PORT_ATTRIBUTES PortAttributes;
    HANDLE Handle = NULL;
    NTSTATUS Status;

    RtlInitUnicodeString(&Name, PortName);

    /* Secure processes rely on the default descriptor */
    if (g_SecureMode)
        SecurityDescriptor = NULL;

    InitializeObjectAttributes(&ObjectAttributes, &Name, 0, NULL, SecurityDescriptor);
    LpcFillPortLimits(&PortAttributes,
                   g_SecureMode ? LPC_SECURE_LISTEN_FLAGS : LPC_LISTEN_FLAGS,
                   MaxMessageLength);

    Status = NtAlpcCreatePort(&Handle, &ObjectAttributes, &PortAttributes);
    if (NT_SUCCESS(Status))
        *Port = Handle;

    return Status;
}

NTSTATUS
STDMETHODCALLTYPE
LpcCore::Connect(
    _Out_ PHANDLE Port,
    _In_ PCWSTR PortName,
    _In_opt_ PSID RequiredServerSid,
    _Inout_ PPORT_MESSAGE ConnectionMessage,
    _In_ BOOLEAN AsyncConnect,
    _In_ SIZE_T MaxMessageLength,
    _In_opt_ IUMDFLPCCoreCallback *Callback)
{
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES ObjectAttributes;
    ALPC_PORT_ATTRIBUTES PortAttributes;
    LARGE_INTEGER Timeout;
    SIZE_T MessageCb;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(Callback);

    if (ConnectionMessage->u1.s1.TotalLength < sizeof(PORT_MESSAGE))
        return STATUS_INVALID_BUFFER_SIZE;

    RtlInitUnicodeString(&Name, PortName);
    InitializeObjectAttributes(&ObjectAttributes, NULL, 0, NULL, NULL);
    LpcFillPortLimits(&PortAttributes, ALPC_SYNC_CONNECTION, MaxMessageLength);

    Timeout.QuadPart = LPC_CONNECT_TIMEOUT;
    ConnectionMessage->u2.s2.Type |= LPC_KERNELMODE_MESSAGE;
    MessageCb = ConnectionMessage->u1.s1.TotalLength;
    *Port = NULL;

    Status = NtAlpcConnectPort(Port,
                               &Name,
                               &ObjectAttributes,
                               &PortAttributes,
                               AsyncConnect ? 0 : ALPC_SYNC_CONNECTION,
                               RequiredServerSid,
                               ConnectionMessage,
                               &MessageCb,
                               NULL,
                               NULL,
                               &Timeout);
    if (Status == STATUS_SUCCESS)
        return Status;

    UmdfDbgPrint("UMDF: Connect to %S failed %#x\n", PortName, Status);

    if (Status == STATUS_TIMEOUT)
        return STATUS_IO_TIMEOUT;

    if (NT_SUCCESS(Status) && *Port == NULL)
        return STATUS_UNSUCCESSFUL;

    return Status;
}

VOID
STDMETHODCALLTYPE
LpcCore::DeletePort(
    _In_ HANDLE Port)
{
    CloseHandle(Port);
}

NTSTATUS
STDMETHODCALLTYPE
LpcCore::InitializeMessageAttribute(
    _In_ ULONG Attributes,
    _Out_ PALPC_MESSAGE_ATTRIBUTES Buffer,
    _In_ SIZE_T BufferCb,
    _Out_ PSIZE_T RequiredCb)
{
    return AlpcInitializeMessageAttribute(Attributes, Buffer, BufferCb, RequiredCb);
}

NTSTATUS
STDMETHODCALLTYPE
LpcCore::SendMessage(
    _In_ HANDLE Port,
    _In_ ULONG Flags,
    _In_ PPORT_MESSAGE Message,
    _In_opt_ PALPC_MESSAGE_ATTRIBUTES Attributes)
{
    Message->u2.s2.Type |= LPC_KERNELMODE_MESSAGE;
    return NtAlpcSendWaitReceivePort(Port, Flags, Message, Attributes, NULL, NULL, NULL, NULL);
}

/* Blocks until a message arrives; there is no timeout */
NTSTATUS
STDMETHODCALLTYPE
LpcCore::GetMessage(
    _In_ HANDLE Port,
    _Out_ PPORT_MESSAGE Message,
    _Inout_ PSIZE_T MessageCb,
    _Inout_opt_ PALPC_MESSAGE_ATTRIBUTES Attributes)
{
    return NtAlpcSendWaitReceivePort(Port, 0, NULL, NULL, Message, MessageCb, Attributes, NULL);
}

NTSTATUS
STDMETHODCALLTYPE
LpcCore::SetInformation(
    _In_ HANDLE Port,
    _In_ ALPC_PORT_INFORMATION_CLASS InformationClass,
    _In_reads_bytes_(InformationCb) PVOID Information,
    _In_ ULONG InformationCb)
{
    return NtAlpcSetInformation(Port, InformationClass, Information, InformationCb);
}

NTSTATUS
STDMETHODCALLTYPE
LpcCore::CreateResourceReserve(
    _In_ HANDLE Port,
    _In_ ULONG Flags,
    _In_ SIZE_T MessageSize,
    _Out_ PULONG ResourceId)
{
    ALPC_HANDLE Reserve = NULL;
    NTSTATUS Status;

    /* The reserve id doubles as the message id, so only its low 32 bits matter */
    Status = NtAlpcCreateResourceReserve(Port, Flags, MessageSize, &Reserve);
    if (NT_SUCCESS(Status))
        *ResourceId = (ULONG)(ULONG_PTR)Reserve;

    return Status;
}

NTSTATUS
STDMETHODCALLTYPE
LpcCore::DeleteResourceReserve(
    _In_ HANDLE Port,
    _In_ ULONG Flags,
    _In_ ULONG ResourceId)
{
    return NtAlpcDeleteResourceReserve(Port, Flags, (ALPC_HANDLE)(ULONG_PTR)ResourceId);
}

NTSTATUS
STDMETHODCALLTYPE
LpcCore::CreatePortSection(
    _In_ HANDLE Port,
    _In_ ULONG Flags,
    _In_opt_ HANDLE Section,
    _In_ SIZE_T SectionSize,
    _Out_ PHANDLE PortSection,
    _Out_ PSIZE_T ActualSectionSize)
{
    return NtAlpcCreatePortSection(Port, Flags, Section, SectionSize, PortSection, ActualSectionSize);
}

NTSTATUS
STDMETHODCALLTYPE
LpcCore::DeletePortSection(
    _In_ HANDLE Port,
    _In_ ULONG Flags,
    _In_ HANDLE PortSection)
{
    return NtAlpcDeletePortSection(Port, Flags, PortSection);
}

NTSTATUS
STDMETHODCALLTYPE
LpcCore::CreateSectionView(
    _In_ HANDLE Port,
    _In_ ULONG Flags,
    _Inout_ PALPC_DATA_VIEW_ATTR ViewAttributes)
{
    return NtAlpcCreateSectionView(Port, Flags, ViewAttributes);
}

NTSTATUS
STDMETHODCALLTYPE
LpcCore::DeleteSectionView(
    _In_ HANDLE Port,
    _In_ ULONG Flags,
    _In_ PVOID ViewBase)
{
    return NtAlpcDeleteSectionView(Port, Flags, ViewBase);
}

NTSTATUS
STDMETHODCALLTYPE
LpcCore::ImpersonateClientOfPort(
    _In_ HANDLE Port,
    _In_ PPORT_MESSAGE Message,
    _In_ SECURITY_IMPERSONATION_LEVEL Level,
    _In_opt_ PVOID Reserved)
{
    ULONG_PTR Flags;

    UNREFERENCED_PARAMETER(Reserved);

    /* Bit 1 asks for an explicit level, carried from bit 2 up */
    Flags = ((ULONG_PTR)Level << 2) | 2;
    return NtAlpcImpersonateClientOfPort(Port, Message, (PVOID)Flags);
}

NTSTATUS
STDMETHODCALLTYPE
LpcCore::CancelMessage(
    _In_ HANDLE Port,
    _In_ ULONG Flags,
    _In_ PALPC_CONTEXT_ATTR MessageContext)
{
    return NtAlpcCancelMessage(Port, Flags, MessageContext);
}

NTSTATUS
STDMETHODCALLTYPE
LpcCore::AcceptConnectPort(
    _Out_ PHANDLE Port,
    _In_ HANDLE ConnectionPort,
    _In_ ULONG Flags,
    _In_opt_ POBJECT_ATTRIBUTES ObjectAttributes,
    _In_opt_ PALPC_PORT_ATTRIBUTES PortAttributes,
    _In_opt_ PVOID PortContext,
    _In_ PPORT_MESSAGE ConnectionRequest,
    _Inout_opt_ PALPC_MESSAGE_ATTRIBUTES Attributes,
    _In_ BOOLEAN AcceptConnection)
{
    return NtAlpcAcceptConnectPort(Port,
                                   ConnectionPort,
                                   Flags,
                                   ObjectAttributes,
                                   PortAttributes,
                                   PortContext,
                                   ConnectionRequest,
                                   Attributes,
                                   AcceptConnection);
}

NTSTATUS
STDMETHODCALLTYPE
LpcCore::SendWaitReceivePort(
    _In_ HANDLE Port,
    _In_ ULONG Flags,
    _In_opt_ PPORT_MESSAGE SendMessage,
    _Inout_opt_ PALPC_MESSAGE_ATTRIBUTES SendAttributes,
    _Out_opt_ PPORT_MESSAGE ReceiveMessage,
    _Inout_opt_ PSIZE_T ReceiveCb,
    _Inout_opt_ PALPC_MESSAGE_ATTRIBUTES ReceiveAttributes,
    _In_opt_ PLARGE_INTEGER Timeout)
{
    NTSTATUS Status;

    SendMessage->u2.s2.Type |= LPC_KERNELMODE_MESSAGE;

    Status = NtAlpcSendWaitReceivePort(Port,
                                       Flags,
                                       SendMessage,
                                       SendAttributes,
                                       ReceiveMessage,
                                       ReceiveCb,
                                       ReceiveAttributes,
                                       Timeout);
    if (Status == STATUS_TIMEOUT)
        return STATUS_IO_TIMEOUT;

    return Status;
}

NTSTATUS
STDMETHODCALLTYPE
LpcCore::CreateSecurityContext(
    _In_ HANDLE Port,
    _In_ PSECURITY_QUALITY_OF_SERVICE Qos,
    _In_opt_ PVOID Reserved,
    _Out_ PHANDLE SecurityContext)
{
    ALPC_SECURITY_ATTR Security;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(Reserved);

    RtlZeroMemory(&Security, sizeof(Security));
    Security.QoS = Qos;
    *SecurityContext = NULL;

    Status = NtAlpcCreateSecurityContext(Port, 0, &Security);
    if (NT_SUCCESS(Status))
        *SecurityContext = Security.ContextHandle;

    return Status;
}

NTSTATUS
STDMETHODCALLTYPE
LpcCore::DeleteSecurityContext(
    _In_ HANDLE Port,
    _In_ HANDLE SecurityContext)
{
    return NtAlpcDeleteSecurityContext(Port, 0, SecurityContext);
}

VOID
STDMETHODCALLTYPE
LpcCore::DisconnectPort(
    _In_ HANDLE Port,
    _In_ ULONG Flags)
{
    NtAlpcDisconnectPort(Port, Flags);
}

/* Port access control lists are not used by this implementation */
NTSTATUS
STDMETHODCALLTYPE
LpcCore::SetAccessControl(
    _In_ HANDLE Port,
    _In_ HANDLE Token,
    _In_opt_ PWSTR Sddl)
{
    UNREFERENCED_PARAMETER(Port);
    UNREFERENCED_PARAMETER(Token);
    UNREFERENCED_PARAMETER(Sddl);

    return STATUS_SUCCESS;
}

NTSTATUS
STDMETHODCALLTYPE
LpcCore::ClearAccessControl(
    _In_ HANDLE Port,
    _In_ HANDLE Token)
{
    UNREFERENCED_PARAMETER(Port);
    UNREFERENCED_PARAMETER(Token);

    return STATUS_SUCCESS;
}
