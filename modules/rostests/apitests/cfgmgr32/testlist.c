#define STANDALONE
#include <apitest.h>

extern void func_SwDeviceCreate(void);

const struct test winetest_testlist[] =
{
    { "SwDeviceCreate", func_SwDeviceCreate },
    { 0, 0 }
};
