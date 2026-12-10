/*
 * PROJECT:     ReactOS User Mode Driver Framework
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     WNF subscription primitive for the user mode framework
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

/* The user mode framework does not track Sleep Study either, so it shares the failing primitive */
#include "../km/mxwnf.h"
