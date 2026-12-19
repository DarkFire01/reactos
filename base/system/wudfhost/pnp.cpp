/*
 * PROJECT:     ReactOS User Mode Driver Framework
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     PnP and power requests reflected to the host
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "hostp.h"

/* A PnP or power request the framework of one device stack works on */
class HostPnpIrp : public HostIrpT<IWudfPnpIrp>
{
public:
    static HRESULT
    Create(
        _In_ HostStackObject *Stack,
        _In_ IWudfDevice *Top,
        _In_ PHOST_LPC_REQUEST Request,
        _Out_ HostPnpIrp **Irp);

    /* REMOVE goes down only after the framework returns */
    BOOLEAN
    IsForwardDeferred(VOID)
    {
        return m_ForwardDeferred;
    }

    VOID
    ForwardToKernel(VOID);

    VOID
    OnLowerCompletion(
        _In_ PHOST_LPC_REQUEST Request,
        _In_ const WUDFMESSAGE_IRP_COMPLETION *Done) override;

    HRESULT STDMETHODCALLTYPE
    QueryInterface(
        _In_ REFIID Iid,
        _Out_ PVOID *Object) override
    {
        if (IsEqualIID(Iid, IID_IUnknown) || IsEqualIID(Iid, IID_IWudfIrp) || IsEqualIID(Iid, IID_IWudfPnpIrp))
        {
            *Object = static_cast<IWudfPnpIrp *>(this);
            AddRef();
            return S_OK;
        }

        *Object = NULL;
        return E_NOINTERFACE;
    }

    /* Only wait wake can be canceled, through the reflector control device (D5) */
    BOOL STDMETHODCALLTYPE
    Cancel(VOID) override
    {
        HOST_TRACE("WUDFHost: cancel of PnP IRP 0x%x/0x%x is not supported\n", m_Message.MajorCode, m_Message.MinorCode);
        return FALSE;
    }

    UCHAR STDMETHODCALLTYPE
    GetMinorFunction(VOID) override
    {
        return m_Message.MinorCode;
    }

    UCHAR STDMETHODCALLTYPE
    GetMajorFunction(VOID) override
    {
        return m_Message.MajorCode;
    }

    POWER_STATE_TYPE STDMETHODCALLTYPE
    GetPowerType(VOID) override
    {
        return m_Message.Parameters.Power.Type;
    }

    POWER_STATE STDMETHODCALLTYPE
    GetPowerState(VOID) override
    {
        return m_Message.Parameters.Power.State;
    }

    POWER_ACTION STDMETHODCALLTYPE
    GetPowerAction(VOID) override
    {
        return m_Message.Parameters.Power.ShutdownType;
    }

    PDEVICE_CAPABILITIES STDMETHODCALLTYPE
    GetDeviceCapabilities(VOID) override
    {
        return &m_Message.Parameters.DeviceCapabilities.Capabilities;
    }

    SYSTEM_POWER_STATE STDMETHODCALLTYPE
    GetPowerStateSystemState(VOID) override
    {
        return m_Message.Parameters.Power.State.SystemState;
    }

    DEVICE_POWER_STATE STDMETHODCALLTYPE
    GetPowerStateDeviceState(VOID) override
    {
        return m_Message.Parameters.Power.State.DeviceState;
    }

    ULONG STDMETHODCALLTYPE
    GetSystemPowerStateContext(VOID) override
    {
        return m_Message.Parameters.Power.SystemContext;
    }

    PCM_RESOURCE_LIST STDMETHODCALLTYPE
    GetParameterAllocatedResources(VOID) override
    {
        return m_Raw;
    }

    PCM_RESOURCE_LIST STDMETHODCALLTYPE
    GetParameterAllocatedResourcesTranslated(VOID) override
    {
        return m_Translated;
    }

protected:
    VOID
    DispatchToDevice(
        _In_ IWudfDevice *Device) override;

    VOID
    LeaveHost(VOID) override;

    VOID
    ReplyCompleted(VOID) override;

private:
    HostPnpIrp();
    ~HostPnpIrp();

    HRESULT
    CopyResources(
        _In_ PHOST_LPC_REQUEST Request);

    BOOLEAN
    IsStart(VOID)
    {
        return m_Message.MajorCode == IRP_MJ_PNP && m_Message.MinorCode == IRP_MN_START_DEVICE;
    }

    WUDFMESSAGE_IRP m_Message;
    PCM_RESOURCE_LIST m_Raw;
    PCM_RESOURCE_LIST m_Translated;
    BOOLEAN m_ForwardDeferred;
};

HostPnpIrp::HostPnpIrp() :
    m_Raw(NULL),
    m_Translated(NULL),
    m_ForwardDeferred(FALSE)
{
    ZeroMemory(&m_Message, sizeof(m_Message));
}

HostPnpIrp::~HostPnpIrp()
{
    delete[] (PUCHAR)m_Raw;
    delete[] (PUCHAR)m_Translated;
}

/**
 * @brief Copies the START resource lists out of the view; the view goes away with the first reply.
 */
HRESULT
HostPnpIrp::CopyResources(
    _In_ PHOST_LPC_REQUEST Request)
{
    ULONG64 RawCb = m_Message.Parameters.StartDevice.RawSizeInBytes;
    ULONG64 TranslatedCb = m_Message.Parameters.StartDevice.TranslatedSizeInBytes;
    PUCHAR View = (PUCHAR)Request->ViewBase;

    if (!IsStart())
        return S_OK;

    m_Message.Parameters.StartDevice.AllocatedResources = NULL;
    m_Message.Parameters.StartDevice.AllocatedResourcesTranslated = NULL;

    if (RawCb == 0 && TranslatedCb == 0)
        return S_OK;

    if (View == NULL || RawCb > Request->ViewSize || TranslatedCb > Request->ViewSize - RawCb)
    {
        HOST_TRACE("WUDFHost: START resources do not fit the view (%I64u + %I64u > %Iu)\n", RawCb, TranslatedCb, Request->ViewSize);
        return E_INVALIDARG;
    }

    if (RawCb != 0)
    {
        m_Raw = (PCM_RESOURCE_LIST)new UCHAR[(SIZE_T)RawCb];
        if (m_Raw == NULL)
            return E_OUTOFMEMORY;
        CopyMemory(m_Raw, View, (SIZE_T)RawCb);
    }

    if (TranslatedCb != 0)
    {
        m_Translated = (PCM_RESOURCE_LIST)new UCHAR[(SIZE_T)TranslatedCb];
        if (m_Translated == NULL)
            return E_OUTOFMEMORY;
        CopyMemory(m_Translated, View + RawCb, (SIZE_T)TranslatedCb);
    }

    m_Message.Parameters.StartDevice.AllocatedResources = m_Raw;
    m_Message.Parameters.StartDevice.AllocatedResourcesTranslated = m_Translated;
    return S_OK;
}

HRESULT
HostPnpIrp::Create(
    _In_ HostStackObject *Stack,
    _In_ IWudfDevice *Top,
    _In_ PHOST_LPC_REQUEST Request,
    _Out_ HostPnpIrp **Irp)
{
    HostPnpIrp *Created;
    HRESULT Result;

    *Irp = NULL;

    if (Request->BodyCb < sizeof(WUDFMESSAGE_IRP))
        return E_INVALIDARG;

    Created = new HostPnpIrp();
    if (Created == NULL)
        return E_OUTOFMEMORY;

    CopyMemory(&Created->m_Message, Request->Body, sizeof(Created->m_Message));

    Result = Created->InitializeCore(Stack, Top, Top->GetStackSize(), Request->Port, Request->MessageId, NULL);
    if (SUCCEEDED(Result))
        Result = Created->CopyResources(Request);

    if (FAILED(Result))
    {
        Created->Release();
        return Result;
    }

    /* The framework starts from success; the reflector already knows the old status */
    Created->CoreSetStatus(STATUS_SUCCESS);
    Created->m_Information = 0;

    *Irp = Created;
    return S_OK;
}

VOID
HostPnpIrp::DispatchToDevice(
    _In_ IWudfDevice *Device)
{
    Device->GetMessageDispatch()->DispatchPnP(Self());
}

VOID
HostPnpIrp::LeaveHost(VOID)
{
    if (m_Message.MajorCode == IRP_MJ_PNP && m_Message.MinorCode == IRP_MN_REMOVE_DEVICE)
    {
        m_ForwardDeferred = TRUE;
        return;
    }

    ForwardToKernel();
}

/**
 * @brief Answers the reflector with FORWARD. Pending completion routines make the
 * reflector call back once the kernel stack below is done.
 */
VOID
HostPnpIrp::ForwardToKernel(VOID)
{
    WUDFMESSAGE_IRP_REPLY Reply;
    BOOLEAN CallBack = HasCompletionRoutines();

    m_ForwardDeferred = FALSE;

    ZeroMemory(&Reply, sizeof(Reply));
    Reply.Header.NtStatus = CoreGetStatus();
    Reply.Information = (ULONG64)m_Information;
    Reply.Parameters = m_Message.Parameters;
    Reply.IrpHandling = IRP_HANDLING__FORWARD;
    if (CallBack)
        Reply.CompletionContext = (IRP_COMPLETION_CONTEXT)static_cast<HostIrpCore *>(this);

    HOST_TRACE("WUDFHost: IRP 0x%x/0x%x for %p leaves the host, 0x%lx%s\n",
               m_Message.MajorCode,
               m_Message.MinorCode,
               m_Message.DevnodeContext,
               Reply.Header.NtStatus,
               CallBack ? ", call back" : "");

    if (!CallBack)
        RemoveFromTable();

    SendReply(&Reply, sizeof(Reply));
}

/* A completion pass answers the completion message, otherwise the original request */
VOID
HostPnpIrp::ReplyCompleted(VOID)
{
    WUDFMESSAGE_IRP_COMPLETION_REPLY Done;
    WUDFMESSAGE_IRP_REPLY Reply;

    HOST_TRACE("WUDFHost: IRP 0x%x/0x%x for %p completed by the host, 0x%lx info 0x%Ix%s\n",
               m_Message.MajorCode,
               m_Message.MinorCode,
               m_Message.DevnodeContext,
               CoreGetStatus(),
               m_Information,
               m_CompletionPass ? " (after lower stack)" : "");

    if (m_CompletionPass)
    {
        ZeroMemory(&Done, sizeof(Done));
        Done.Header.NtStatus = CoreGetStatus();
        Done.Information = (ULONG64)m_Information;
        Done.Parameters = m_Message.Parameters;
        SendReply(&Done, sizeof(Done));
        return;
    }

    ZeroMemory(&Reply, sizeof(Reply));
    Reply.Header.NtStatus = CoreGetStatus();
    Reply.Information = (ULONG64)m_Information;
    Reply.Parameters = m_Message.Parameters;
    Reply.IrpHandling = IRP_HANDLING__COMPLETE;
    SendReply(&Reply, sizeof(Reply));
}

/* START keeps the host copies of its resource lists */
VOID
HostPnpIrp::OnLowerCompletion(
    _In_ PHOST_LPC_REQUEST Request,
    _In_ const WUDFMESSAGE_IRP_COMPLETION *Done)
{
    if (!IsStart())
        m_Message.Parameters = Done->Parameters;

    CoreSetStatus(Done->IoStatus.Status);
    m_Information = Done->IoStatus.Information;
    SetCompletionTarget(Request->Port, Request->MessageId);

    HOST_TRACE("WUDFHost: IRP 0x%x/0x%x for %p back from the lower stack, 0x%lx\n",
               m_Message.MajorCode,
               m_Message.MinorCode,
               m_Message.DevnodeContext,
               Done->IoStatus.Status);

    CoreComplete();
}

/**
 * @brief Requests no host driver handles go down unchanged with their own status.
 */
static
VOID
NTAPI
HostPnpDefault(
    _In_ PHOST_LPC_REQUEST Request)
{
    PWUDFMESSAGE_IRP Irp = (PWUDFMESSAGE_IRP)Request->Body;
    WUDFMESSAGE_IRP_REPLY Reply;

    ZeroMemory(&Reply, sizeof(Reply));
    Reply.Header.NtStatus = Irp->IoStatus.Status;
    Reply.Information = (ULONG64)Irp->IoStatus.Information;
    Reply.Parameters = Irp->Parameters;
    Reply.IrpHandling = IRP_HANDLING__FORWARD;

    HOST_TRACE("WUDFHost: IRP 0x%x/0x%x for %p forwarded untouched, 0x%lx\n",
               Irp->MajorCode,
               Irp->MinorCode,
               Irp->DevnodeContext,
               Reply.Header.NtStatus);

    Request->Port->FastReply(Request->MessageId, &Reply, sizeof(Reply));
}

/**
 * @brief Hands a request to the top device of its stack. The framework may wait
 * inside DispatchPnP for the lower stack, so the reply goes out from the forward.
 */
static
VOID
NTAPI
HostPnpToFramework(
    _In_ PHOST_LPC_REQUEST Request)
{
    PWUDFMESSAGE_IRP Message = (PWUDFMESSAGE_IRP)Request->Body;
    HostStackObject *Stack;
    IWudfDevice *Top = NULL;
    HostPnpIrp *Irp = NULL;
    WUDFMESSAGE_IRP_REPLY Reply;
    HRESULT Result;

    Stack = HostReferenceStackObject(Message->DevnodeContext);
    if (Stack != NULL)
        Top = Stack->GetTopDevice();

    if (Top == NULL)
    {
        HostPnpDefault(Request);
        if (Stack != NULL)
            Stack->Release();
        return;
    }

    Top->AddRef();

    Result = HostPnpIrp::Create(Stack, Top, Request, &Irp);
    if (FAILED(Result))
    {
        HOST_TRACE("WUDFHost: no IRP for 0x%x/0x%x on %p (0x%lx)\n", Message->MajorCode, Message->MinorCode, Message->DevnodeContext, Result);

        ZeroMemory(&Reply, sizeof(Reply));
        Reply.Header.NtStatus = STATUS_UNSUCCESSFUL;
        Reply.IrpHandling = IRP_HANDLING__COMPLETE;
        Request->Port->FastReply(Request->MessageId, &Reply, sizeof(Reply));
        goto Exit;
    }

    HOST_TRACE("WUDFHost: IRP 0x%x/0x%x for %p to the framework\n", Message->MajorCode, Message->MinorCode, Message->DevnodeContext);

    Irp->InsertInTable();
    Irp->ForwardEx(Top);

    /* After REMOVE the framework has nothing left to ask the reflector */
    if (Message->MajorCode == IRP_MJ_PNP && Message->MinorCode == IRP_MN_REMOVE_DEVICE)
        HostCloseControlHandles(Stack->GetHostStack());

    if (Irp->IsForwardDeferred())
    {
        HOST_TRACE("WUDFHost: REMOVE for %p forwarded after the framework\n", Message->DevnodeContext);
        Irp->ForwardToKernel();
    }

    Irp->Release();

Exit:
    Top->Release();
    Stack->Release();
}

/* A stack that is not ready, or not known at all, lets the request pass untouched */
static
VOID
NTAPI
HostPnpPassThrough(
    _In_ PHOST_LPC_REQUEST Request)
{
    WUDFMESSAGE_IRP_REPLY Reply;

    ZeroMemory(&Reply, sizeof(Reply));
    Reply.Header.NtStatus = STATUS_SUCCESS;
    Reply.IrpHandling = IRP_HANDLING__FORWARD;
    Request->Port->FastReply(Request->MessageId, &Reply, sizeof(Reply));
}

/*
 * Which minor codes reach the framework and which ones change the device state.
 * State changing requests are serialized on the SystemEvent port by the reflector.
 */
VOID
HostPortServer::InitializePnpTables(VOID)
{
    static const UCHAR FrameworkPnp[] =
    {
        IRP_MN_START_DEVICE,
        IRP_MN_QUERY_REMOVE_DEVICE,
        IRP_MN_REMOVE_DEVICE,
        IRP_MN_CANCEL_REMOVE_DEVICE,
        IRP_MN_STOP_DEVICE,
        IRP_MN_QUERY_STOP_DEVICE,
        IRP_MN_CANCEL_STOP_DEVICE,
        IRP_MN_QUERY_CAPABILITIES,
        IRP_MN_QUERY_PNP_DEVICE_STATE,
        IRP_MN_SURPRISE_REMOVAL,
    };
    static const UCHAR StateChangingPnp[] =
    {
        IRP_MN_START_DEVICE,
        IRP_MN_QUERY_REMOVE_DEVICE,
        IRP_MN_REMOVE_DEVICE,
        IRP_MN_CANCEL_REMOVE_DEVICE,
        IRP_MN_STOP_DEVICE,
        IRP_MN_QUERY_STOP_DEVICE,
        IRP_MN_CANCEL_STOP_DEVICE,
        IRP_MN_EJECT,
        IRP_MN_QUERY_PNP_DEVICE_STATE,
        IRP_MN_SURPRISE_REMOVAL,
    };
    static const UCHAR FrameworkPower[] =
    {
        IRP_MN_WAIT_WAKE,
        IRP_MN_SET_POWER,
        IRP_MN_QUERY_POWER,
    };
    ULONG Index;

    for (Index = 0; Index < HOST_PNP_MINOR_COUNT; Index++)
    {
        m_PnpHandlers[Index] = HostPnpDefault;
        m_PnpStateChanging[Index] = FALSE;
    }

    for (Index = 0; Index < HOST_POWER_MINOR_COUNT; Index++)
    {
        m_PowerHandlers[Index] = HostPnpDefault;
        m_PowerStateChanging[Index] = FALSE;
    }

    for (Index = 0; Index < RTL_NUMBER_OF(FrameworkPnp); Index++)
        m_PnpHandlers[FrameworkPnp[Index]] = HostPnpToFramework;

    for (Index = 0; Index < RTL_NUMBER_OF(StateChangingPnp); Index++)
        m_PnpStateChanging[StateChangingPnp[Index]] = TRUE;

    for (Index = 0; Index < RTL_NUMBER_OF(FrameworkPower); Index++)
        m_PowerHandlers[FrameworkPower[Index]] = HostPnpToFramework;

    m_PowerStateChanging[IRP_MN_SET_POWER] = TRUE;
}

/* WudfMsg_IRP: one PnP or power request of a device stack */
VOID
HostPortServer::OnPnpPowerIrp(
    _In_ PHOST_LPC_REQUEST Request)
{
    PWUDFMESSAGE_IRP Irp = (PWUDFMESSAGE_IRP)Request->Body;
    PFN_HOST_PNP_HANDLER Handler = HostPnpDefault;

    if (!HostIsDeviceStackAdded(Irp->DevnodeContext))
    {
        HOST_TRACE("WUDFHost: IRP 0x%x/0x%x for stack %p passes through\n", Irp->MajorCode, Irp->MinorCode, Irp->DevnodeContext);
        HostPnpPassThrough(Request);
        return;
    }

    if (Irp->MajorCode == IRP_MJ_PNP && Irp->MinorCode < HOST_PNP_MINOR_COUNT)
        Handler = m_PnpHandlers[Irp->MinorCode];
    else if (Irp->MajorCode == IRP_MJ_POWER && Irp->MinorCode < HOST_POWER_MINOR_COUNT)
        Handler = m_PowerHandlers[Irp->MinorCode];

    Handler(Request);
}

/* WudfMsg_IRP_Completion: the lower stack finished a request the host asked to see again */
VOID
HostPortServer::OnIrpCompletion(
    _In_ PHOST_LPC_REQUEST Request)
{
    PWUDFMESSAGE_IRP_COMPLETION Done = (PWUDFMESSAGE_IRP_COMPLETION)Request->Body;
    WUDFMESSAGE_IRP_COMPLETION_REPLY Reply;
    HostIrpCore *Irp;

    Irp = HostReferenceIrp(Done->CompletionContext);
    if (Irp != NULL)
    {
        Irp->OnLowerCompletion(Request, Done);
        Irp->Dereference();
        return;
    }

    /* Nothing in the host waits for it, the lower stack has the last word */
    ZeroMemory(&Reply, sizeof(Reply));
    Reply.Header.NtStatus = Done->IoStatus.Status;
    Reply.Information = (ULONG64)Done->IoStatus.Information;
    Reply.Parameters = Done->Parameters;

    HOST_TRACE("WUDFHost: IRP completion for unknown context %p: 0x%lx\n", Done->CompletionContext, Reply.Header.NtStatus);

    Request->Port->FastReply(Request->MessageId, &Reply, sizeof(Reply));
}

/* WudfMsg_POWER_IRP_COMPLETE: a power request the driver asked for completed (D5) */
VOID
HostPortServer::OnPowerIrpComplete(
    _In_ PHOST_LPC_REQUEST Request)
{
    HostReplyStatus(Request, STATUS_NOT_IMPLEMENTED);
}
