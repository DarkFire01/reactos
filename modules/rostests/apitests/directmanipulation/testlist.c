#define STANDALONE
#include <apitest.h>

extern void func_viewport(void);

const struct test winetest_testlist[] =
{
    { "viewport", func_viewport },
    { 0, 0 }
};
