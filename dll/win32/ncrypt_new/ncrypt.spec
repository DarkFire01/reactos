1 stdcall BCryptAddContextFunction(long wstr long wstr long) bcrypt.BCryptAddContextFunction
2 stdcall BCryptAddContextFunctionProvider(long wstr long wstr wstr long) bcrypt.BCryptAddContextFunctionProvider
3 stdcall BCryptCloseAlgorithmProvider(ptr long) bcrypt.BCryptCloseAlgorithmProvider
4 stub BCryptConfigureContext
5 stub BCryptConfigureContextFunction
6 stub BCryptCreateContext
7 stdcall BCryptCreateHash(ptr ptr ptr long ptr long long) bcrypt.BCryptCreateHash
8 stub BCryptCreateMultiHash
9 stub BCryptDecapsulate
10 stdcall BCryptDecrypt(ptr ptr long ptr ptr long ptr long ptr long) bcrypt.BCryptDecrypt
11 stub BCryptDeleteContext
12 stdcall BCryptDeriveKey(ptr wstr ptr ptr long ptr long) bcrypt.BCryptDeriveKey
13 stdcall BCryptDeriveKeyCapi(ptr ptr ptr long long) bcrypt.BCryptDeriveKeyCapi
14 stdcall BCryptDeriveKeyPBKDF2(ptr ptr long ptr long int64 ptr long long) bcrypt.BCryptDeriveKeyPBKDF2
15 stdcall BCryptDestroyHash(ptr) bcrypt.BCryptDestroyHash
16 stdcall BCryptDestroyKey(ptr) bcrypt.BCryptDestroyKey
17 stdcall BCryptDestroySecret(ptr) bcrypt.BCryptDestroySecret
18 stdcall BCryptDuplicateHash(ptr ptr ptr long long) bcrypt.BCryptDuplicateHash
19 stdcall BCryptDuplicateKey(ptr ptr ptr long long) bcrypt.BCryptDuplicateKey
20 stub BCryptEncapsulate
21 stdcall BCryptEncrypt(ptr ptr long ptr ptr long ptr long ptr long) bcrypt.BCryptEncrypt
22 stdcall BCryptEnumAlgorithms(long ptr ptr long) bcrypt.BCryptEnumAlgorithms
23 stub BCryptEnumContextFunctionProviders
24 stdcall BCryptEnumContextFunctions(long wstr long ptr ptr) bcrypt.BCryptEnumContextFunctions
25 stub BCryptEnumContexts
26 stub BCryptEnumProviders
27 stdcall BCryptEnumRegisteredProviders(ptr ptr) bcrypt.BCryptEnumRegisteredProviders
28 stdcall BCryptExportKey(ptr ptr wstr ptr long ptr long) bcrypt.BCryptExportKey
29 stdcall BCryptFinalizeKeyPair(ptr long) bcrypt.BCryptFinalizeKeyPair
30 stdcall BCryptFinishHash(ptr ptr long long) bcrypt.BCryptFinishHash
31 stdcall BCryptFreeBuffer(ptr) bcrypt.BCryptFreeBuffer
32 stdcall BCryptGenRandom(ptr ptr long long) bcrypt.BCryptGenRandom
33 stdcall BCryptGenerateKeyPair(ptr ptr long long) bcrypt.BCryptGenerateKeyPair
34 stdcall BCryptGenerateSymmetricKey(ptr ptr ptr long ptr long long) bcrypt.BCryptGenerateSymmetricKey
35 stdcall BCryptGetFipsAlgorithmMode(ptr) bcrypt.BCryptGetFipsAlgorithmMode
36 stdcall BCryptGetProperty(ptr wstr ptr long ptr long) bcrypt.BCryptGetProperty
37 stdcall BCryptHash(ptr ptr long ptr long ptr long) bcrypt.BCryptHash
38 stdcall BCryptHashData(ptr ptr long long) bcrypt.BCryptHashData
39 stdcall BCryptImportKey(ptr ptr wstr ptr ptr long ptr long long) bcrypt.BCryptImportKey
40 stdcall BCryptImportKeyPair(ptr ptr wstr ptr ptr long long) bcrypt.BCryptImportKeyPair
41 stdcall BCryptKeyDerivation(ptr ptr ptr long ptr long) bcrypt.BCryptKeyDerivation
42 stdcall BCryptOpenAlgorithmProvider(ptr wstr wstr long) bcrypt.BCryptOpenAlgorithmProvider
43 stub BCryptProcessMultiOperations
44 stub BCryptQueryContextConfiguration
45 stub BCryptQueryContextFunctionConfiguration
46 stub BCryptQueryContextFunctionProperty
47 stub BCryptQueryProviderRegistration
48 stub BCryptRegisterConfigChangeNotify
49 stdcall BCryptRegisterProvider(wstr long ptr) bcrypt.BCryptRegisterProvider
50 stdcall BCryptRemoveContextFunction(long wstr long wstr) bcrypt.BCryptRemoveContextFunction
51 stdcall BCryptRemoveContextFunctionProvider(long wstr long wstr wstr) bcrypt.BCryptRemoveContextFunctionProvider
52 stdcall BCryptResolveProviders(wstr long wstr wstr long long ptr ptr) bcrypt.BCryptResolveProviders
53 stdcall BCryptSecretAgreement(ptr ptr ptr long) bcrypt.BCryptSecretAgreement
54 stub BCryptSetAuditingInterface
55 stub BCryptSetContextFunctionProperty
56 stdcall BCryptSetProperty(ptr wstr ptr long long) bcrypt.BCryptSetProperty
57 stdcall BCryptSignHash(ptr ptr ptr long ptr long ptr long) bcrypt.BCryptSignHash
58 stub BCryptUnregisterConfigChangeNotify
59 stdcall BCryptUnregisterProvider(wstr) bcrypt.BCryptUnregisterProvider
60 stdcall BCryptVerifySignature(ptr ptr ptr long ptr long long) bcrypt.BCryptVerifySignature
61 stdcall GetIsolationServerInterface(wstr ptr long)
62 stdcall GetKeyStorageInterface(wstr ptr long)
63 stdcall GetSChannelInterface(wstr ptr long)
64 stub NCryptCloseKeyProtector
65 stdcall NCryptCloseProtectionDescriptor(ptr)
66 stdcall NCryptCreateClaim(ptr ptr long ptr ptr long ptr long)
67 stdcall NCryptCreatePersistedKey(ptr ptr wstr wstr long long)
68 stdcall NCryptCreateProtectionDescriptor(wstr long ptr)
69 stdcall NCryptDecapsulate(ptr ptr long ptr long ptr long)
70 stdcall NCryptDecrypt(ptr ptr long ptr ptr long ptr long)
71 stdcall NCryptDeleteKey(ptr long)
72 stdcall NCryptDeriveKey(ptr wstr ptr ptr long ptr long)
73 stub NCryptDuplicateKeyProtectorHandle
74 stdcall NCryptEncapsulate(ptr ptr long ptr ptr long ptr long)
75 stdcall NCryptEncrypt(ptr ptr long ptr ptr long ptr long)
76 stdcall NCryptEnumAlgorithms(ptr long ptr ptr long)
77 stdcall NCryptEnumKeys(ptr wstr ptr ptr long)
78 stdcall NCryptEnumStorageProviders(ptr ptr long)
79 stdcall NCryptExportKey(ptr ptr wstr ptr ptr long ptr long)
80 stdcall NCryptFinalizeKey(ptr long)
81 stdcall NCryptFreeBuffer(ptr)
82 stdcall NCryptFreeObject(ptr)
83 stdcall NCryptGetProperty(ptr wstr ptr long ptr long)
84 stdcall NCryptGetProtectionDescriptorInfo(ptr ptr long ptr)
85 stdcall NCryptImportKey(ptr ptr wstr ptr ptr ptr long long)
86 stdcall NCryptIsAlgSupported(ptr wstr long)
87 stdcall NCryptIsKeyHandle(ptr)
88 stdcall NCryptKeyDerivation(ptr ptr ptr long ptr long)
89 stdcall NCryptNotifyChangeKey(ptr ptr long)
90 stdcall NCryptOpenKey(ptr ptr wstr long long)
91 stub NCryptOpenKeyProtector
92 stdcall NCryptOpenStorageProvider(ptr wstr long)
93 stub NCryptProtectKey
94 stdcall NCryptProtectSecret(ptr long ptr long ptr ptr ptr ptr)
95 stdcall NCryptQueryProtectionDescriptorName(wstr ptr ptr long)
96 stdcall NCryptRegisterProtectionDescriptorName(wstr wstr long)
97 stdcall NCryptSecretAgreement(ptr ptr ptr long)
98 stdcall NCryptSetAuditingInterface(ptr)
99 stdcall NCryptSetProperty(ptr wstr ptr long long)
100 stdcall NCryptSignHash(ptr ptr ptr long ptr long ptr long)
101 stdcall NCryptStreamClose(ptr)
102 stdcall NCryptStreamOpenToProtect(ptr long ptr ptr ptr)
103 stdcall NCryptStreamOpenToUnprotect(ptr long ptr ptr)
104 stdcall NCryptStreamOpenToUnprotectEx(ptr long ptr ptr)
105 stdcall NCryptStreamUpdate(ptr ptr ptr long)
106 stdcall NCryptTranslateHandle(ptr ptr ptr ptr long long)
107 stub NCryptUnprotectKey
108 stdcall NCryptUnprotectSecret(ptr long ptr long ptr ptr ptr ptr)
109 stdcall NCryptVerifyClaim(ptr ptr long ptr ptr long ptr long)
110 stdcall NCryptVerifySignature(ptr ptr ptr long ptr long long)
111 stdcall SslChangeNotify(ptr long)
112 stdcall SslCombineKeys(ptr long ptr ptr ptr long)
113 stdcall SslComputeClientAuthHash(ptr ptr ptr wstr ptr long ptr long)
114 stdcall SslComputeEapKeyBlock(ptr ptr ptr long ptr long ptr long)
115 stdcall SslComputeFinishedHash(ptr ptr ptr ptr long long)
116 stdcall SslComputeSessionHash(ptr ptr long ptr long ptr long)
117 stdcall SslCreateClientAuthHash(ptr ptr long long wstr long)
118 stdcall SslCreateEphemeralKey(ptr ptr long long long long ptr long long)
119 stdcall SslCreateHandshakeHash(ptr ptr long long long)
120 stdcall SslDecrementProviderReferenceCount(ptr)
121 stdcall SslDecryptPacket(ptr ptr ptr long ptr long ptr int64 long)
122 stdcall SslDeriveSessionTicketKey(ptr long ptr long ptr long ptr long)
123 stdcall SslDuplicateTranscriptHash(ptr ptr ptr)
124 stdcall SslEncryptPacket(ptr ptr ptr long ptr long ptr int64 long long)
125 stdcall SslEnumCipherSuites(ptr ptr ptr ptr long)
126 stdcall SslEnumCipherSuitesEx(ptr ptr ptr ptr long)
127 stdcall SslEnumEccCurves(ptr ptr ptr long)
128 stdcall SslEnumGroups(ptr ptr ptr long)
129 stdcall SslEnumProtocolProviders(ptr ptr long)
130 stdcall SslExpandBinderKey(ptr ptr ptr ptr long)
131 stdcall SslExpandExporterMasterKey(ptr ptr ptr ptr ptr long)
132 stdcall SslExpandNextGenTrafficKey(ptr ptr ptr ptr long)
133 stdcall SslExpandPreSharedKey(ptr ptr ptr long ptr ptr long)
134 stdcall SslExpandResumptionMasterKey(ptr ptr ptr ptr ptr long)
135 stdcall SslExpandTrafficKeys(ptr ptr ptr ptr ptr ptr long)
136 stdcall SslExpandWriteKey(ptr ptr ptr ptr long)
137 stdcall SslExportKey(ptr ptr wstr ptr long ptr long)
138 stdcall SslExportKeyingMaterial(ptr ptr str ptr long ptr long ptr long long)
139 stdcall SslExtractEarlyKey(ptr ptr ptr long long ptr long)
140 stdcall SslExtractHandshakeKey(ptr ptr ptr ptr ptr ptr long)
141 stdcall SslExtractMasterKey(ptr ptr ptr ptr long)
142 stdcall SslFreeBuffer(ptr)
143 stdcall SslFreeObject(ptr long)
144 stdcall SslGenerateMasterKey(ptr ptr ptr ptr long long ptr ptr long ptr long)
145 stdcall SslGeneratePreMasterKey(ptr ptr ptr long long ptr ptr long ptr long)
146 stdcall SslGenerateSessionKeys(ptr ptr ptr ptr ptr long)
147 stdcall SslGetCipherSuitePRFHashAlgorithm(ptr long long long ptr long)
148 stdcall SslGetKeyProperty(ptr wstr ptr ptr long)
149 stdcall SslGetProviderProperty(ptr wstr ptr ptr ptr long)
150 stdcall SslGetSessionTicketProtectionHeaderSize(ptr long ptr long)
151 stdcall SslHashHandshake(ptr ptr ptr long long)
152 stdcall SslImportKey(ptr ptr wstr ptr long long)
153 stdcall SslImportMasterKey(ptr ptr ptr long long ptr ptr long long)
154 stdcall SslIncrementProviderReferenceCount(ptr)
155 stdcall SslLookupCipherLengths(ptr long long long ptr long long)
156 stdcall SslLookupCipherSuiteInfo(ptr long long long ptr long)
157 stdcall SslOpenPrivateKey(ptr ptr ptr long)
158 stdcall SslOpenProvider(ptr wstr long)
159 stdcall SslProtectSessionTicket(ptr ptr ptr long ptr ptr long)
160 stdcall SslSignHash(ptr ptr ptr long ptr long ptr long)
161 stdcall SslUnprotectSessionTicket(ptr ptr ptr long ptr ptr long)
162 stdcall SslVerifySignature(ptr ptr ptr long ptr long long)
