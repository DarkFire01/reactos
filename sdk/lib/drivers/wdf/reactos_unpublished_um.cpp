/*
 * PROJECT:     ReactOS User Mode Driver Framework
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     User mode framework routines the published sources declare but do not define
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "coreprivshared.hpp"
#include <strsafe.h>
#include "fxldrum.h"

extern "C" {
#include "fxdynamics.h"
#include "fxlibrarycommon.h"
}

/* Verifier */

VOID
WudfVerify(
    _In_ WdfComponentType Component,
    _In_ IUMDFPlatform *Platform,
    _In_ PCWSTR File,
    _In_ ULONG Line,
    _In_ PCSTR Function,
    _In_ WdfDriverStopType Kind,
    _In_ WdfErrorClass Class,
    _In_ ULONG Error,
    _In_ PCSTR Message,
    _In_ bool Test,
    _In_opt_ PSTR ActiveDriver)
{
    WCHAR Location[1060];
    CONTEXT Context;
    IUMDFPlatform2 *Platform2 = NULL;
    PCWSTR Where;
    ULONG64 StopCode;
    HRESULT FormatResult;

    if (Test)
        return;

    RtlZeroMemory(Location, sizeof(Location));
    RtlCaptureContext(&Context);

    FormatResult = StringCbPrintfW(Location, sizeof(Location), L"%s:%u(%S)", File, Line, Function);

    if (FAILED(Platform->QueryInterface(IID_IUMDFPlatform2, (PVOID *)&Platform2)))
        return;

    Platform2->SetVerifierErrorCode(Error);

    /* Component in the top byte, then the stop kind and the error class, then the error */
    StopCode = ((ULONG64)Component << 56) |
               ((ULONG64)(((ULONG)Kind << 16) | (ULONG)Class) << 32) |
               Error;

    Where = SUCCEEDED(FormatResult) ? Location : File;
    Platform2->UmdfDriverStopWithActiveDriver(Kind, StopCode, Where, Message, &Context, ActiveDriver);
    Platform2->Release();
}

VOID
UfxVerifierTrapNotImpl(
    VOID)
{
    FX_VERIFY(INTERNAL, TRAPMSG("Not implemented"));
}

extern "C"
VOID
FxVerifierQueryStateSeparationDetection(
    _In_ HANDLE Key,
    _Out_ FxStateSeparationDetectionOption *StateSeparationDetection)
{
    DECLARE_CONST_UNICODE_STRING(ValueName, L"StateSeparationDetection");
    ULONG Value = 0;

    /* Only the values below 3 mean anything, the rest leave detection off */
    if (!NT_SUCCESS(FxRegKey::_QueryULong(Key, &ValueName, &Value)) || Value >= 3)
        Value = FxStateSeparationDetectionNone;

    *StateSeparationDetection = (FxStateSeparationDetectionOption)Value;
}

/* Irp wrapper */

MdIrp
FxIrp::SetIrp(
    _In_ MdIrp Irp)
{
    MdIrp Previous = m_Irp;

    m_Irp = Irp;
    return Previous;
}

/* Client binding */

/**
 * @brief Checks a client's bind info against this framework and, for a client
 * built against a newer one, trims its tables to what exists here.
 */
NTSTATUS
WdfBindClientHelper(
    _Inout_ PWDF_BIND_INFO BindInfo,
    _In_ WDF_MAJOR_VERSION FxMajorVersion,
    _In_ WDF_MINOR_VERSION FxMinorVersion)
{
    PWDF_BIND_INFO2 Info2;
    ULONG Target;
    ULONG Minimum;
    ULONG ClientStructs;

    if (BindInfo->Version.Major != FxMajorVersion)
    {
        __Print(("Unsupported Major version %lu. Expect %lu\n",
                 BindInfo->Version.Major, FxMajorVersion));
        return STATUS_INVALID_PARAMETER;
    }

    if (BindInfo->Size == sizeof(WDF_BIND_INFO))
    {
        Minimum = BindInfo->Version.Minor;
        if (Minimum <= FxMinorVersion)
            return STATUS_SUCCESS;

        __Print(("Unsupported Minor version %lu. Expect %lu or smaller\n",
                 Minimum, FxMinorVersion));
        return STATUS_INVALID_PARAMETER;
    }

    if (BindInfo->Size != sizeof(*Info2))
    {
        __Print(("Unrecognized bind info. Size is %lu\n", BindInfo->Size));
        return STATUS_INVALID_PARAMETER;
    }

    Info2 = CONTAINING_RECORD(BindInfo, WDF_BIND_INFO2, V1);
    Target = BindInfo->Version.Minor;
    Minimum = *Info2->MinimumVersionRequired;

    if (Minimum > Target)
    {
        __Print(("Invalid bind info. Target version %lu, minimum required version %lu\n",
                 Target, Minimum));
        return STATUS_INVALID_PARAMETER;
    }

    if (Minimum > FxMinorVersion)
    {
        __Print(("Unsupported Minor version %lu. Expect %lu or smaller\n",
                 Minimum, FxMinorVersion));
        return STATUS_INVALID_PARAMETER;
    }

    *Info2->ClientVersionHigherThanFramework = (Target > FxMinorVersion);
    ClientStructs = *Info2->StructCountPtr;

    if (Target > FxMinorVersion)
    {
        /* A newer client must know at least everything this framework has */
        if (ClientStructs < WdfVersion.StructCount || BindInfo->FuncCount < WdfVersion.FuncCount)
        {
            __Print(("Version mismatch detected when running on old framework\n"
                     "function  count: client %lu, library %lu\n"
                     "structure count: client %lu, library %lu\n",
                     BindInfo->FuncCount, WdfVersion.FuncCount,
                     ClientStructs, WdfVersion.StructCount));
            return STATUS_INVALID_PARAMETER;
        }

        BindInfo->FuncCount = WdfVersion.FuncCount;
        *Info2->FuncCountPtr = WdfVersion.FuncCount;
        *Info2->StructTable = (WDF_STRUCT_INFO)&WdfVersion.Structures;
        *Info2->StructCountPtr = WdfVersion.StructCount;
        return STATUS_SUCCESS;
    }

    if (Target == FxMinorVersion)
        return STATUS_SUCCESS;

    /* An older client's tables have to fit inside this framework's */
    if (ClientStructs > WdfVersion.StructCount || BindInfo->FuncCount > WdfVersion.FuncCount)
    {
        __Print(("Version mismatch detected\n"
                 "function  count: client %lu, library %lu\n"
                 "structure count: client %lu, library %lu\n",
                 BindInfo->FuncCount, WdfVersion.FuncCount,
                 ClientStructs, WdfVersion.StructCount));
        return STATUS_INVALID_PARAMETER;
    }

    return STATUS_SUCCESS;
}

/* Status mapping */

NTSTATUS
CHostFxUtil::NtStatusFromHr(
    _In_ HRESULT Hr,
    _In_ ULONG DriverMajorVersion,
    _In_ ULONG DriverMinorVersion,
    _In_ BOOL PreserveCompatibility)
{
    UNREFERENCED_PARAMETER(DriverMajorVersion);
    UNREFERENCED_PARAMETER(DriverMinorVersion);
    UNREFERENCED_PARAMETER(PreserveCompatibility);

    if (Hr == S_OK)
        return STATUS_SUCCESS;

    if (Hr == E_INVALIDARG)
        return STATUS_INVALID_PARAMETER;

    /* Customer defined codes pass through untouched */
    if (Hr & 0x20000000)
        return (NTSTATUS)Hr;

    /* HRESULT_FROM_NT values carry the NTSTATUS under the facility bit */
    if (Hr & FACILITY_NT_BIT)
        return (NTSTATUS)(Hr & ~FACILITY_NT_BIT);

    if (HRESULT_FACILITY(Hr) == FACILITY_WIN32)
    {
        if (HRESULT_CODE(Hr) == ERROR_OPERATION_ABORTED)
            return STATUS_CANCELLED;

        return (NTSTATUS)MAKE_HRESULT(SEVERITY_ERROR, FACILITY_WIN32, HRESULT_CODE(Hr));
    }

    switch (Hr)
    {
        case E_NOTIMPL:
            return STATUS_NOT_IMPLEMENTED;
        case E_NOINTERFACE:
            return STATUS_NOINTERFACE;
        case E_POINTER:
            return STATUS_INVALID_PARAMETER;
        case E_UNEXPECTED:
            return STATUS_UNSUCCESSFUL;
        default:
            return FAILED(Hr) ? STATUS_UNSUCCESSFUL : STATUS_SUCCESS;
    }
}

/* Companion */

FxCompanion::FxCompanion(
    _In_ PFX_DRIVER_GLOBALS FxDriverGlobals) :
    FxNonPagedObject(FX_TYPE_COMPANION, sizeof(FxCompanion), FxDriverGlobals)
{
}

VOID
FxCompanion::FinishInitializing(
    VOID)
{
    /* WdfCompanionCreate never succeeds yet, so there is nothing to finish */
}

VOID
FxCompanion::DeleteCompanionFromFailedCreate(
    VOID)
{
    DeleteFromFailedCreate();
}

FxTaskQueue::FxTaskQueue(
    _In_ PFX_DRIVER_GLOBALS FxDriverGlobals) :
    FxNonPagedObject(FX_TYPE_TASK_QUEUE, sizeof(FxTaskQueue), FxDriverGlobals)
{
}

extern "C" {

/* The host cannot start a companion yet, so a companion driver never gets this far. */

_Must_inspect_result_
NTSTATUS
WDFEXPORT(WdfCompanionCreate)(
    _In_ PWDF_DRIVER_GLOBALS DriverGlobals,
    _Inout_ PWDFDEVICE_INIT *DeviceInit,
    _In_opt_ PWDF_OBJECT_ATTRIBUTES DeviceAttributes,
    _Out_ WDFCOMPANION *Companion)
{
    DDI_ENTRY();

    UNREFERENCED_PARAMETER(DriverGlobals);
    UNREFERENCED_PARAMETER(DeviceInit);
    UNREFERENCED_PARAMETER(DeviceAttributes);

    *Companion = NULL;
    return STATUS_NOT_SUPPORTED;
}

HANDLE
WDFEXPORT(WdfCompanionWdmGetSecureDeviceHandle)(
    _In_ PWDF_DRIVER_GLOBALS DriverGlobals,
    _In_ WDFCOMPANION Companion)
{
    DDI_ENTRY();

    UNREFERENCED_PARAMETER(DriverGlobals);
    UNREFERENCED_PARAMETER(Companion);

    return NULL;
}

_Must_inspect_result_
NTSTATUS
WDFEXPORT(WdfCompanionCreateTaskQueue)(
    _In_ PWDF_DRIVER_GLOBALS DriverGlobals,
    _In_ WDFCOMPANION Companion,
    _In_ PWDF_TASK_QUEUE_CONFIG Config,
    _In_opt_ PWDF_OBJECT_ATTRIBUTES QueueAttributes,
    _Out_opt_ WDFTASKQUEUE *Queue)
{
    DDI_ENTRY();

    UNREFERENCED_PARAMETER(DriverGlobals);
    UNREFERENCED_PARAMETER(Companion);
    UNREFERENCED_PARAMETER(Config);
    UNREFERENCED_PARAMETER(QueueAttributes);

    if (Queue != NULL)
        *Queue = NULL;

    return STATUS_NOT_SUPPORTED;
}

}
