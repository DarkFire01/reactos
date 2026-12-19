
#define STANDALONE
#include <wine/test.h>

extern void func_redirected_swap(void);
extern void func_sw_extensions(void);
extern void func_sw_pixelformat(void);

const struct test winetest_testlist[] =
{
    { "redirected_swap", func_redirected_swap },
    { "sw_extensions", func_sw_extensions },
    { "sw_pixelformat", func_sw_pixelformat },

    { 0, 0 }
};
