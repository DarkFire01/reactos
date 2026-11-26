/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Module loader interface
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/*
 * Windows ndis.sys hosts the execution context module and hands it out by
 * module ID. Here the module is linked into this driver, see kloader.cpp.
 */

#pragma once

#include <KLoaderTypes.h>

EXTERN_C
_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS
KLoaderReferenceModule(
    _In_ KLOADER_REFERENCE_MODULE_CONFIG const *Config,
    _Out_ KLOADER_MODULE_REFERENCE *ModuleReference);

EXTERN_C
_IRQL_requires_(PASSIVE_LEVEL)
VOID
KLoaderDereferenceModule(
    _In_ KLOADER_MODULE_REFERENCE ModuleReference);

EXTERN_C
_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS
KLoaderQueryDispatchTable(
    _In_ KLOADER_MODULE_REFERENCE ModuleReference,
    _In_ GUID const *DispatchTableId,
    _Out_ KLOADER_DISPATCH_TABLE const **DispatchTable);
