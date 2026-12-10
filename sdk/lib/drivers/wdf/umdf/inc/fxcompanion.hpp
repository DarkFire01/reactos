/*
 * PROJECT:     ReactOS User Mode Driver Framework
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Device companion object
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 *
 * Companions are hosted only when the reflector starts one beside a kernel
 * driver. Until that path exists WdfCompanionCreate fails and this object
 * is never instantiated.
 */

#pragma once

class FxCompanion : public FxNonPagedObject
{
public:
    FxCompanion(
        _In_ PFX_DRIVER_GLOBALS FxDriverGlobals);

    VOID
    FinishInitializing(
        VOID);

    VOID
    DeleteCompanionFromFailedCreate(
        VOID);

    WDFCOMPANION
    GetHandle(
        VOID)
    {
        return (WDFCOMPANION)GetObjectHandle();
    }
};
