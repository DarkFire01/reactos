/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Assertion helpers
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#ifndef NT_FRE_ASSERT
#define NT_FRE_ASSERT(Expression) \
    ((!(Expression)) ? (__annotation(L"Debug", L"AssertFail", L#Expression), DbgRaiseAssertionFailure(), FALSE) : TRUE)
#endif

#ifndef NT_FRE_ASSERTMSG
#define NT_FRE_ASSERTMSG(Message, Expression) \
    ((!(Expression)) ? (__annotation(L"Debug", L"AssertFail", L##Message), DbgRaiseAssertionFailure(), FALSE) : TRUE)
#endif
