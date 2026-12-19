/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test list for winsta.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#define STANDALONE
#include <apitest.h>

extern void func_LocalSession(void);
extern void func_RemoteClient(void);

const struct test winetest_testlist[] =
{
    { "LocalSession", func_LocalSession },
    { "RemoteClient", func_RemoteClient },

    { 0, 0 }
};
