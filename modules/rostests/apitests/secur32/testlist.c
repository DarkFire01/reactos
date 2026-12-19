#define STANDALONE
#include <apitest.h>

extern void func_Exchange(void);
extern void func_SchannelOutput(void);
extern void func_ServiceLogon(void);

const struct test winetest_testlist[] =
{
    { "Exchange", func_Exchange },
    { "SchannelOutput", func_SchannelOutput },
    { "ServiceLogon", func_ServiceLogon },

    { 0, 0 }
};
