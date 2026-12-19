/*
 * PROJECT:     ReactOS User Mode Driver Framework Reflector
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Unified device and interface properties read and written for the host
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "wudfrd.h"

#define NDEBUG
#include <debug.h>

/* Roots the host may name: the device itself and its interfaces */
#define RD_PROPERTY_ROOT_DEVICE     0
#define RD_PROPERTY_ROOT_INTERFACE  2

static
BOOLEAN
RdIsPropertyRoot(
    _In_ ULONG RootClass)
{
    return (RootClass == RD_PROPERTY_ROOT_DEVICE || RootClass == RD_PROPERTY_ROOT_INTERFACE);
}

/**
 * @brief IOCTL_WUDF_UNIFIED_PROPERTY_GET. The reply holds the size the value needs, its type,
 * then the value. A short buffer completes with only the size.
 */
NTSTATUS
RdCtrlDevice::OnGetUnifiedProperty(
    _In_ PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    ULONG InputCb = Stack->Parameters.DeviceIoControl.InputBufferLength;
    ULONG OutputCb = Stack->Parameters.DeviceIoControl.OutputBufferLength;
    PWUDF_GET_UNIFIED_PROPERTY_REPLY Reply = (PWUDF_GET_UNIFIED_PROPERTY_REPLY)Irp->AssociatedIrp.SystemBuffer;
    WUDF_UNIFIED_PROPERTY_REQUEST Request;
    UNICODE_STRING Link;
    DEVPROPKEY Key;
    PVOID Data;
    NTSTATUS Status;

    Irp->IoStatus.Information = 0;

    if (InputCb != sizeof(Request))
        return CompleteAndRelease(Irp, STATUS_INVALID_PARAMETER);

    if (OutputCb < FIELD_OFFSET(WUDF_GET_UNIFIED_PROPERTY_REPLY, Data))
        return CompleteAndRelease(Irp, STATUS_BUFFER_TOO_SMALL);

    /* The reply reuses the buffer, so take the request out first */
    RtlCopyMemory(&Request, Irp->AssociatedIrp.SystemBuffer, sizeof(Request));

    if (!RdIsPropertyRoot(Request.RootClass) ||
        OutputCb - FIELD_OFFSET(WUDF_GET_UNIFIED_PROPERTY_REPLY, Data) != Request.BufferCb)
    {
        return CompleteAndRelease(Irp, STATUS_INVALID_PARAMETER);
    }

    RtlZeroMemory(Reply, OutputCb);
    Data = (Request.BufferCb != 0) ? Reply->Data : NULL;
    Key.fmtid = Request.PropertySet;
    Key.pid = Request.PropertyId;

    if (Request.RootClass == RD_PROPERTY_ROOT_DEVICE)
    {
        Status = IoGetDevicePropertyData(m_Pdo,
                                         &Key,
                                         Request.Lcid,
                                         Request.Flags,
                                         Request.BufferCb,
                                         Data,
                                         &Reply->RequiredCb,
                                         &Reply->PropertyType);
    }
    else
    {
        Status = CopyInterfaceLink(Request.InterfaceParameters, Request.InterfaceParametersCb, &Link);
        if (NT_SUCCESS(Status))
        {
            Status = IoGetDeviceInterfacePropertyData(&Link,
                                                      &Key,
                                                      Request.Lcid,
                                                      Request.Flags,
                                                      Request.BufferCb,
                                                      Data,
                                                      &Reply->RequiredCb,
                                                      &Reply->PropertyType);
            ExFreePoolWithTag(Link.Buffer, RD_POOL_TAG);
        }
    }

    if (NT_SUCCESS(Status))
    {
        Irp->IoStatus.Information = FIELD_OFFSET(WUDF_GET_UNIFIED_PROPERTY_REPLY, Data) + Reply->RequiredCb;
    }
    else if (Status == STATUS_BUFFER_TOO_SMALL)
    {
        Irp->IoStatus.Information = sizeof(Reply->RequiredCb);
        Status = STATUS_BUFFER_OVERFLOW;
    }

    return CompleteAndRelease(Irp, Status);
}

/**
 * @brief IOCTL_WUDF_UNIFIED_PROPERTY_SET. The value follows the request; nothing comes back.
 */
NTSTATUS
RdCtrlDevice::OnSetUnifiedProperty(
    _In_ PIRP Irp)
{
    PIO_STACK_LOCATION Stack = IoGetCurrentIrpStackLocation(Irp);
    ULONG InputCb = Stack->Parameters.DeviceIoControl.InputBufferLength;
    ULONG OutputCb = Stack->Parameters.DeviceIoControl.OutputBufferLength;
    PWUDF_SET_UNIFIED_PROPERTY_REQUEST Request = (PWUDF_SET_UNIFIED_PROPERTY_REQUEST)Irp->AssociatedIrp.SystemBuffer;
    UNICODE_STRING Link;
    DEVPROPKEY Key;
    PVOID Data;
    NTSTATUS Status;

    Irp->IoStatus.Information = 0;

    if (Request == NULL || InputCb < FIELD_OFFSET(WUDF_SET_UNIFIED_PROPERTY_REQUEST, Data))
        return CompleteAndRelease(Irp, STATUS_BUFFER_TOO_SMALL);

    if (OutputCb != 0 ||
        !RdIsPropertyRoot(Request->Header.RootClass) ||
        InputCb - FIELD_OFFSET(WUDF_SET_UNIFIED_PROPERTY_REQUEST, Data) != Request->DataCb)
    {
        return CompleteAndRelease(Irp, STATUS_INVALID_PARAMETER);
    }

    Data = (Request->DataCb != 0) ? Request->Data : NULL;
    Key.fmtid = Request->Header.PropertySet;
    Key.pid = Request->Header.PropertyId;

    if (Request->Header.RootClass == RD_PROPERTY_ROOT_DEVICE)
    {
        Status = IoSetDevicePropertyData(m_Pdo,
                                         &Key,
                                         Request->Header.Lcid,
                                         Request->Header.Flags,
                                         Request->Header.PropertyType,
                                         Request->DataCb,
                                         Data);
    }
    else
    {
        Status = CopyInterfaceLink(Request->Header.InterfaceParameters, Request->Header.InterfaceParametersCb, &Link);
        if (NT_SUCCESS(Status))
        {
            Status = IoSetDeviceInterfacePropertyData(&Link,
                                                      &Key,
                                                      Request->Header.Lcid,
                                                      Request->Header.Flags,
                                                      Request->Header.PropertyType,
                                                      Request->DataCb,
                                                      Data);
            ExFreePoolWithTag(Link.Buffer, RD_POOL_TAG);
        }
    }

    if (!NT_SUCCESS(Status))
        DPRINT1("WUDFRd: setting a property on root %lu of %S failed (0x%lx)\n", Request->Header.RootClass, m_Name, Status);

    return CompleteAndRelease(Irp, Status);
}
