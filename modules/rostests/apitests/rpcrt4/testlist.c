#define STANDALONE
#include <apitest.h>

extern void func_CallAttributes(void);

const struct test winetest_testlist[] =
{
    { "CallAttributes", func_CallAttributes },

    { 0, 0 }
};
