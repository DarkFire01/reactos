/*
 * PROJECT:     ReactOS User Mode Driver Framework
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Companion task queue object
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

class FxTaskQueue : public FxNonPagedObject
{
public:
    FxTaskQueue(
        _In_ PFX_DRIVER_GLOBALS FxDriverGlobals);
};
