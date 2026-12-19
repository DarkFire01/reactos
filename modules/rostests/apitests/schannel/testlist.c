#define STANDALONE
#include <apitest.h>

extern void func_Loopback(void);

const struct test winetest_testlist[] =
{
    { "Loopback", func_Loopback },

    { 0, 0 }
};
