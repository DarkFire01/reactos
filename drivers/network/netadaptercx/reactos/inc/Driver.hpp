/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Driver object of the NBL translator
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

/* The translator lives in the framework driver itself */
PDRIVER_OBJECT
GetTranslatorDriverObject(VOID);
