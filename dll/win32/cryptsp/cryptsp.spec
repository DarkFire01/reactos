1 stub CheckSignatureInFile
2 stdcall CryptAcquireContextA(ptr str str long long) advapi32.CryptAcquireContextA
3 stdcall CryptAcquireContextW(ptr wstr wstr long long) advapi32.CryptAcquireContextW
4 stdcall CryptContextAddRef(long ptr long) advapi32.CryptContextAddRef
5 stdcall CryptCreateHash(long long long long ptr) advapi32.CryptCreateHash
6 stdcall CryptDecrypt(long long long long ptr ptr) advapi32.CryptDecrypt
7 stdcall CryptDeriveKey(long long long long ptr) advapi32.CryptDeriveKey
8 stdcall CryptDestroyHash(long) advapi32.CryptDestroyHash
9 stdcall CryptDestroyKey(long) advapi32.CryptDestroyKey
10 stdcall CryptDuplicateHash(long ptr long ptr) advapi32.CryptDuplicateHash
11 stdcall CryptDuplicateKey(long ptr long ptr) advapi32.CryptDuplicateKey
12 stdcall CryptEncrypt(long long long long ptr ptr long) advapi32.CryptEncrypt
13 stdcall CryptEnumProviderTypesA(long ptr long ptr ptr ptr) advapi32.CryptEnumProviderTypesA
14 stdcall CryptEnumProviderTypesW(long ptr long ptr ptr ptr) advapi32.CryptEnumProviderTypesW
15 stdcall CryptEnumProvidersA(long ptr long ptr ptr ptr) advapi32.CryptEnumProvidersA
16 stdcall CryptEnumProvidersW(long ptr long ptr ptr ptr) advapi32.CryptEnumProvidersW
17 stdcall CryptExportKey(long long long long ptr ptr) advapi32.CryptExportKey
18 stdcall CryptGenKey(long long long ptr) advapi32.CryptGenKey
19 stdcall CryptGenRandom(long long ptr) advapi32.CryptGenRandom
20 stdcall CryptGetDefaultProviderA(long ptr long ptr ptr) advapi32.CryptGetDefaultProviderA
21 stdcall CryptGetDefaultProviderW(long ptr long ptr ptr) advapi32.CryptGetDefaultProviderW
22 stdcall CryptGetHashParam(long long ptr ptr long) advapi32.CryptGetHashParam
23 stdcall CryptGetKeyParam(long long ptr ptr long) advapi32.CryptGetKeyParam
24 stdcall CryptGetProvParam(long long ptr ptr long) advapi32.CryptGetProvParam
25 stdcall CryptGetUserKey(long long ptr) advapi32.CryptGetUserKey
26 stdcall CryptHashData(long ptr long long) advapi32.CryptHashData
27 stdcall CryptHashSessionKey(long long long) advapi32.CryptHashSessionKey
28 stdcall CryptImportKey(long ptr long long long ptr) advapi32.CryptImportKey
29 stdcall CryptReleaseContext(long long) advapi32.CryptReleaseContext
30 stdcall CryptSetHashParam(long long ptr long) advapi32.CryptSetHashParam
31 stdcall CryptSetKeyParam(long long ptr long) advapi32.CryptSetKeyParam
32 stdcall CryptSetProvParam(long long ptr long) advapi32.CryptSetProvParam
33 stdcall CryptSetProviderA(str long) advapi32.CryptSetProviderA
34 stdcall CryptSetProviderExA(str long ptr long) advapi32.CryptSetProviderExA
35 stdcall CryptSetProviderExW(wstr long ptr long) advapi32.CryptSetProviderExW
36 stdcall CryptSetProviderW(wstr long) advapi32.CryptSetProviderW
37 stdcall CryptSignHashA(long long str long ptr ptr) advapi32.CryptSignHashA
38 stdcall CryptSignHashW(long long wstr long ptr ptr) advapi32.CryptSignHashW
39 stdcall CryptVerifySignatureA(long ptr long long str long) advapi32.CryptVerifySignatureA
40 stdcall CryptVerifySignatureW(long ptr long long wstr long) advapi32.CryptVerifySignatureW
41 stdcall SystemFunction006(ptr ptr) advapi32.SystemFunction006
42 stdcall SystemFunction007(ptr ptr) advapi32.SystemFunction007
43 stdcall SystemFunction008(ptr ptr ptr) advapi32.SystemFunction008
44 stdcall SystemFunction009(ptr ptr ptr) advapi32.SystemFunction009
45 stdcall SystemFunction010(ptr ptr ptr) advapi32.SystemFunction010
46 stdcall SystemFunction011(ptr ptr ptr) advapi32.SystemFunction011
47 stdcall SystemFunction012(ptr ptr ptr) advapi32.SystemFunction012
48 stdcall SystemFunction013(ptr ptr ptr) advapi32.SystemFunction013
49 stdcall SystemFunction014(ptr ptr ptr) advapi32.SystemFunction014
50 stdcall SystemFunction015(ptr ptr ptr) advapi32.SystemFunction015
51 stdcall SystemFunction016(ptr ptr ptr) advapi32.SystemFunction016
52 stdcall SystemFunction018(ptr ptr ptr) advapi32.SystemFunction018
53 stdcall SystemFunction020(ptr ptr ptr) advapi32.SystemFunction020
54 stdcall SystemFunction021(ptr ptr ptr) advapi32.SystemFunction021
55 stdcall SystemFunction022(ptr ptr ptr) advapi32.SystemFunction022
56 stdcall SystemFunction023(ptr ptr ptr) advapi32.SystemFunction023
57 stdcall SystemFunction024(ptr ptr ptr) advapi32.SystemFunction024
58 stdcall SystemFunction025(ptr ptr ptr) advapi32.SystemFunction025
59 stdcall SystemFunction026(ptr ptr ptr) advapi32.SystemFunction026
60 stdcall SystemFunction027(ptr ptr ptr) advapi32.SystemFunction027
61 stdcall SystemFunction030(ptr ptr) advapi32.SystemFunction030
62 stdcall SystemFunction031(ptr ptr) advapi32.SystemFunction031
63 stdcall SystemFunction032(ptr ptr) advapi32.SystemFunction032
64 stdcall SystemFunction033(long long) advapi32.SystemFunction033
65 stdcall SystemFunction035(str) advapi32.SystemFunction035
