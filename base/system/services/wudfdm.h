/*
 * PROJECT:     ReactOS Service Control Manager
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     User mode driver framework driver manager entry points
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

DWORD
WINAPI
InitWudfDriverManager(VOID);

VOID
WINAPI
TearDownWudfDriverManager(VOID);

#ifdef __cplusplus
}
#endif
