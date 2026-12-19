#define STANDALONE
#include <apitest.h>

extern void func_codec(void);

const struct test winetest_testlist[] =
{
    { "codec", func_codec },
    { 0, 0 }
};
