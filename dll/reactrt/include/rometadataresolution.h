/*
 * PROJECT:     ReactOS Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows Runtime type and namespace resolution
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <hstring.h>
#include <rometadata.h>

#ifdef __cplusplus
extern "C" {
#endif

HRESULT
WINAPI
RoGetMetaDataFile(
    _In_ const HSTRING name,
    _In_opt_ IMetaDataDispenserEx *metaDataDispenser,
    _Out_opt_ HSTRING *metaDataFilePath,
    _Outptr_opt_ IMetaDataImport2 **metaDataImport,
    _Out_opt_ mdTypeDef *typeDefToken);

HRESULT
WINAPI
RoParseTypeName(
    _In_ HSTRING typeName,
    _Out_ DWORD *partsCount,
    _Outptr_result_buffer_(*partsCount) HSTRING **typeNameParts);

HRESULT
WINAPI
RoResolveNamespace(
    _In_opt_ const HSTRING name,
    _In_opt_ const HSTRING windowsMetaDataDir,
    _In_ const DWORD packageGraphDirsCount,
    _In_reads_opt_(packageGraphDirsCount) const HSTRING *packageGraphDirs,
    _Out_opt_ DWORD *metaDataFilePathsCount,
    _Outptr_opt_result_buffer_(*metaDataFilePathsCount) HSTRING **metaDataFilePaths,
    _Out_opt_ DWORD *subNamespacesCount,
    _Outptr_opt_result_buffer_(*subNamespacesCount) HSTRING **subNamespaces);

HRESULT
WINAPI
RoIsApiContractPresent(
    _In_ PCWSTR name,
    _In_ UINT16 majorVersion,
    _In_ UINT16 minorVersion,
    _Out_ BOOL *present);

HRESULT
WINAPI
RoIsApiContractMajorVersionPresent(
    _In_ PCWSTR name,
    _In_ UINT16 majorVersion,
    _Out_ BOOL *present);

#ifdef __cplusplus
}
#endif
