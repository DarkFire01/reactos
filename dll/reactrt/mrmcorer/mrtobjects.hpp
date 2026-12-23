/*
 * PROJECT:     ReactOS Modern Resource Technology
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Shared state for desktop resource maps and contexts
 */

#pragma once

#include "mrtabi.hpp"

struct MrtCatalog
{
    std::shared_ptr<PriFile> File;
    std::mutex Lock;
    MRM_CONTEXT Defaults;
};

HRESULT
MrtCreateContext(
    _In_ const std::shared_ptr<MrtCatalog> &Catalog,
    _In_ REFIID Iid,
    _Outptr_ void **Context);

HRESULT
MrtCreateMap(
    _In_ const std::shared_ptr<MrtCatalog> &Catalog,
    _In_ UINT Index,
    _In_ REFIID Iid,
    _Outptr_ void **Map);
