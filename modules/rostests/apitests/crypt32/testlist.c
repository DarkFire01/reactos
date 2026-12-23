
#define STANDALONE
#include <apitest.h>

extern void func_CertCreateCertificateChainEngine(void);
extern void func_CertEnumSystemStoreLocation(void);
extern void func_CngPrivateKey(void);

const struct test winetest_testlist[] =
{
    { "CertCreateCertificateChainEngine", func_CertCreateCertificateChainEngine },
    { "CertEnumSystemStoreLocation", func_CertEnumSystemStoreLocation },
    { "CngPrivateKey", func_CngPrivateKey },

    { 0, 0 }
};
