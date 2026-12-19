
#define STANDALONE
#include <apitest.h>

extern void func_CertEnumSystemStoreLocation(void);
extern void func_CngPrivateKey(void);

const struct test winetest_testlist[] =
{
    { "CertEnumSystemStoreLocation", func_CertEnumSystemStoreLocation },
    { "CngPrivateKey", func_CngPrivateKey },

    { 0, 0 }
};
