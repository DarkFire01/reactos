/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     WDM IRP plumbing between WDF, the framework and NDIS
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

class NxAdapter;

/**
 * @brief
 * Thin layer over the IRP calls the device object makes, so the kernel and
 * user mode builds of the framework can share the IRP handling code.
 */
class IrpHandler
{
public:
    VOID
    SetWdfDevice(
        _In_ WDFDEVICE Device)
    {
        m_device = Device;
    }

    NTSTATUS
    Initialize(
        _In_ WDFDEVICE_INIT *DeviceInit)
    {
        UNREFERENCED_PARAMETER(DeviceInit);
        return STATUS_SUCCESS;
    }

    NTSTATUS
    AssingIrpPreprocessCallback(
        _In_ WDFCXDEVICE_INIT *CxDeviceInit,
        _In_ PFN_WDFCXDEVICE_WDM_IRP_PREPROCESS Callback,
        _In_ UCHAR MajorFunction,
        _In_reads_opt_(NumberOfMinorFunctions) UCHAR *MinorFunctions,
        _In_ ULONG NumberOfMinorFunctions)
    {
        return WdfCxDeviceInitAssignWdmIrpPreprocessCallback(CxDeviceInit,
                                                             Callback,
                                                             MajorFunction,
                                                             MinorFunctions,
                                                             NumberOfMinorFunctions);
    }

    IO_STACK_LOCATION *
    IoGetCurrentIrpStackLocation(
        _In_ IRP *Irp) const
    {
        return ::IoGetCurrentIrpStackLocation(Irp);
    }

    VOID
    IoSkipCurrentIrpStackLocation(
        _Inout_ IRP *Irp) const
    {
        ::IoSkipCurrentIrpStackLocation(Irp);
    }

    NTSTATUS
    IoDispatchIrp(
        _Inout_ IRP *Irp,
        _In_ WDFCONTEXT DispatchContext) const
    {
        return WdfDeviceWdmDispatchIrp(m_device, Irp, DispatchContext);
    }

    VOID
    IoCompleteIrp(
        _Inout_ IRP *Irp,
        _In_ CCHAR PriorityBoost,
        _In_ WDFCONTEXT DispatchContext) const
    {
        UNREFERENCED_PARAMETER(DispatchContext);
        IoCompleteRequest(Irp, PriorityBoost);
    }

    /* The adapter comes referenced by the caller, the reference is dropped here */
    NTSTATUS
    NdisWdfCreateIrpHandler(
        _In_ NxAdapter *Adapter,
        _Inout_ IRP *Irp,
        _In_ WDFCONTEXT DispatchContext) const;

    NTSTATUS
    NdisWdfCloseIrpHandler(
        _Inout_ IRP *Irp,
        _In_ WDFCONTEXT DispatchContext) const
    {
        UNREFERENCED_PARAMETER(DispatchContext);
        return ::NdisWdfCloseIrpHandler(Irp);
    }

    NTSTATUS
    NdisWdfDeviceControlIrpHandler(
        _Inout_ IRP *Irp,
        _In_ WDFCONTEXT DispatchContext) const
    {
        UNREFERENCED_PARAMETER(DispatchContext);
        return ::NdisWdfDeviceControlIrpHandler(Irp);
    }

    NTSTATUS
    NdisWdfDeviceInternalControlIrpHandler(
        _Inout_ IRP *Irp,
        _In_ WDFCONTEXT DispatchContext) const
    {
        UNREFERENCED_PARAMETER(DispatchContext);
        return ::NdisWdfDeviceInternalControlIrpHandler(Irp);
    }

    NTSTATUS
    GetGuidToOidMap(
        _In_reads_(OidCount) NDIS_OID *OidList,
        _In_ USHORT OidCount,
        _Out_writes_opt_(*GuidToOidCount) NDIS_GUID *GuidToOidMap,
        _Inout_ USHORT *GuidToOidCount) const
    {
        ::NdisWdfGetGuidToOidMap(OidList, OidCount, GuidToOidMap, GuidToOidCount);
        return STATUS_SUCCESS;
    }

    ULONG_PTR
    GetWmiProviderId(VOID) const
    {
        return IoWMIDeviceObjectToProviderId(WdfDeviceWdmGetDeviceObject(m_device));
    }

    NTSTATUS
    IoWMIWriteEvent(
        _In_ PVOID WnodeEventItem) const
    {
        return ::IoWMIWriteEvent(WnodeEventItem);
    }

private:
    WDFDEVICE m_device = WDF_NO_HANDLE;
};
