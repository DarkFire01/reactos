/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Module loader stand-in serving the built in execution context module
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/*
 * Windows ndis.sys keeps a registry of modules and hands out their dispatch
 * tables by ID. The only module the framework asks for is the execution
 * context, which is linked into this driver, so the loader just counts users
 * of it and brings its dispatcher subsystem up and down with them.
 */

#include "precompiled.hpp"

#include <initguid.h>
#include <ExecutionContextDispatch.h>
#include <KLoaderApi.h>
#include "ExecutionContext.hpp"
#include "ExecutionContextStatistics.hpp"
#include "DispatcherSubsystem.hpp"

typedef struct _NETCX_LOADED_MODULE
{
    KGUARDED_MUTEX Lock;
    ULONG References;
    BOOLEAN LockReady;
} NETCX_LOADED_MODULE;

static NETCX_LOADED_MODULE NxExecutionContextModule;
static LONG NxExecutionContextModuleLockInit;

static
VOID
NxEnsureModuleLock(VOID)
{
    /* DriverEntry runs once, but keep the first reference safe on its own */
    if (InterlockedCompareExchange(&NxExecutionContextModuleLockInit, 1, 0) == 0)
    {
        KeInitializeGuardedMutex(&NxExecutionContextModule.Lock);
        InterlockedExchange8(reinterpret_cast<CHAR volatile *>(&NxExecutionContextModule.LockReady), TRUE);
    }

    while (!NxExecutionContextModule.LockReady)
        YieldProcessor();
}

_Use_decl_annotations_
EXTERN_C
NTSTATUS
KLoaderReferenceModule(
    KLOADER_REFERENCE_MODULE_CONFIG const *Config,
    KLOADER_MODULE_REFERENCE *ModuleReference)
{
    NTSTATUS status = STATUS_SUCCESS;

    *ModuleReference = nullptr;

    if (Config->Size < sizeof(*Config))
        return STATUS_INFO_LENGTH_MISMATCH;

    if (!IsEqualGUID(Config->ModuleID, EXECUTION_CONTEXT_MODULE_ID))
        return STATUS_NOT_FOUND;

    NxEnsureModuleLock();
    KeAcquireGuardedMutex(&NxExecutionContextModule.Lock);

    if (NxExecutionContextModule.References == 0)
    {
        status = InitializeGlobalEcStatistic();
        if (NT_SUCCESS(status))
        {
            status = InitializeDispatcherSubsystem();
            if (!NT_SUCCESS(status))
                FreeGlobalEcStatistics();
        }
    }

    if (NT_SUCCESS(status))
    {
        NxExecutionContextModule.References++;
        *ModuleReference = reinterpret_cast<KLOADER_MODULE_REFERENCE>(&NxExecutionContextModule);
    }

    KeReleaseGuardedMutex(&NxExecutionContextModule.Lock);
    return status;
}

_Use_decl_annotations_
EXTERN_C
VOID
KLoaderDereferenceModule(
    KLOADER_MODULE_REFERENCE ModuleReference)
{
    NT_FRE_ASSERT(ModuleReference == reinterpret_cast<KLOADER_MODULE_REFERENCE>(&NxExecutionContextModule));

    KeAcquireGuardedMutex(&NxExecutionContextModule.Lock);

    NT_FRE_ASSERT(NxExecutionContextModule.References > 0);
    NxExecutionContextModule.References--;

    if (NxExecutionContextModule.References == 0)
    {
        CleanupDispatcherSubsystem();
        FreeGlobalEcStatistics();
    }

    KeReleaseGuardedMutex(&NxExecutionContextModule.Lock);
}

_Use_decl_annotations_
EXTERN_C
NTSTATUS
KLoaderQueryDispatchTable(
    KLOADER_MODULE_REFERENCE ModuleReference,
    GUID const *DispatchTableId,
    KLOADER_DISPATCH_TABLE const **DispatchTable)
{
    *DispatchTable = nullptr;

    if (ModuleReference != reinterpret_cast<KLOADER_MODULE_REFERENCE>(&NxExecutionContextModule))
        return STATUS_INVALID_PARAMETER;

    if (!IsEqualGUID(*DispatchTableId, EXECUTION_CONTEXT_DISPATCH_TABLE_ID))
        return STATUS_NOINTERFACE;

    *DispatchTable = reinterpret_cast<KLOADER_DISPATCH_TABLE const *>(GetExecutionContextDispatch());
    return STATUS_SUCCESS;
}

/*
 * Kernel side of user mode execution contexts. Only UMDF clients hand one in
 * by handle, and the framework here serves KMDF clients only.
 */

_Use_decl_annotations_
NTSTATUS
ExecutionContextReferenceByHandle(
    HANDLE EcUmHandle,
    NET_EXECUTION_CONTEXT *EcKmHandle)
{
    UNREFERENCED_PARAMETER(EcUmHandle);

    *EcKmHandle = nullptr;
    return STATUS_NOT_SUPPORTED;
}

_Use_decl_annotations_
VOID
ExecutionContextDereference(
    NET_EXECUTION_CONTEXT EcKmHandle)
{
    UNREFERENCED_PARAMETER(EcKmHandle);
}
