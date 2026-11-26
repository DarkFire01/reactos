/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     IRP plumbing that needs the adapter object
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "Nx.hpp"
#include "NxAdapter.hpp"
#include "irphandler/IrpHandler.hpp"

_Use_decl_annotations_
NTSTATUS
IrpHandler::NdisWdfCreateIrpHandler(
    NxAdapter *Adapter,
    IRP *Irp,
    WDFCONTEXT DispatchContext) const
{
    NDIS_HANDLE miniportHandle;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(DispatchContext);

    /* NDIS takes its own reference for the open handle */
    miniportHandle = Adapter->GetNdisHandle();
    status = ::NdisWdfCreateIrpHandler(miniportHandle, Irp);
    NdisWdfMiniportDereference(miniportHandle);

    return status;
}
