#define STANDALONE
#include <apitest.h>

extern void func_Crypto(void);
extern void func_PackageInfo(void);
extern void func_TicketCache(void);

const struct test winetest_testlist[] =
{
    { "Crypto", func_Crypto },
    { "PackageInfo", func_PackageInfo },
    { "TicketCache", func_TicketCache },

    { 0, 0 }
};
