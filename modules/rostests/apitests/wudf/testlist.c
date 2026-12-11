#define STANDALONE
#include <apitest.h>

extern void func_wudfdm(void);
extern void func_wudfhost(void);
extern void func_wudflpc(void);
extern void func_wudfpnp(void);
extern void func_wudfplatform(void);
extern void func_wudfx02000(void);

const struct test winetest_testlist[] =
{
    { "wudfdm", func_wudfdm },
    { "wudfhost", func_wudfhost },
    { "wudflpc", func_wudflpc },
    { "wudfpnp", func_wudfpnp },
    { "wudfplatform", func_wudfplatform },
    { "wudfx02000", func_wudfx02000 },
    { 0, 0 }
};
