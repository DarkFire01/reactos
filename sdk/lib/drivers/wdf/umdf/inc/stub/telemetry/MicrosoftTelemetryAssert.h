/*
 * PROJECT:     ReactOS User Mode Driver Framework
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Telemetry assert shims
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#define MICROSOFT_TELEMETRY_ASSERT(Expression) ((void)0)
#define MICROSOFT_TELEMETRY_ASSERT_KM(Expression) ((void)0)
#define MICROSOFT_TELEMETRY_ASSERT_MSG(Expression, Message) ((void)0)
