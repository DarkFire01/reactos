/*
 * PROJECT:     ReactOS Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     rometadata.dll entry point
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <rometadataapi.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Creates the metadata dispenser; rclsid must be CLSID_CorMetaDataDispenser */
HRESULT
WINAPI
MetaDataGetDispenser(
    _In_ REFCLSID rclsid,
    _In_ REFIID riid,
    _Outptr_ LPVOID *ppv);

typedef HRESULT (WINAPI *PFN_METADATA_GET_DISPENSER)(REFCLSID, REFIID, LPVOID *);

#ifdef __cplusplus
}
#endif
