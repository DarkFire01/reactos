#define STANDALONE
#include <apitest.h>

extern void func_NCryptKeyStorage(void);

const struct test winetest_testlist[] =
{
    { "NCryptKeyStorage", func_NCryptKeyStorage },

    { 0, 0 }
};
