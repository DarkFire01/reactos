/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     WIL error helpers used by kernel code
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <wil/common.h>

#ifndef RETURN_IF_NTSTATUS_FAILED
#define RETURN_IF_NTSTATUS_FAILED(Expression) \
    do { NTSTATUS __statusRet = (Expression); if (!NT_SUCCESS(__statusRet)) return __statusRet; } while (0)
#endif
