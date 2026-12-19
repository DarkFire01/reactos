@ stdcall AcceptSecurityContext(ptr ptr ptr long long ptr ptr ptr ptr) SchanAcceptSecurityContext
@ stdcall AcquireCredentialsHandleA(str str long ptr ptr ptr ptr ptr ptr) SchanAcquireCredentialsHandleA
@ stdcall AcquireCredentialsHandleW(wstr wstr long ptr ptr ptr ptr ptr ptr) SchanAcquireCredentialsHandleW
@ stdcall ApplyControlToken(ptr ptr) SchanApplyControlToken
@ stub CloseSslPerformanceData
@ stub CollectSslPerformanceData
@ stdcall CompleteAuthToken(ptr ptr) SchanCompleteAuthToken
@ stdcall DecryptMessage(ptr ptr long ptr) SchanDecryptMessage
@ stdcall DeleteSecurityContext(ptr) SchanDeleteSecurityContext
@ stdcall EncryptMessage(ptr long ptr long) SchanEncryptMessage
@ stdcall EnumerateSecurityPackagesA(ptr ptr) SchanEnumerateSecurityPackagesA
@ stdcall EnumerateSecurityPackagesW(ptr ptr) SchanEnumerateSecurityPackagesW
@ stdcall FreeContextBuffer(ptr) SchanFreeContextBuffer
@ stdcall FreeCredentialsHandle(ptr) SchanFreeCredentialsHandle
@ stdcall ImpersonateSecurityContext(ptr) SchanImpersonateSecurityContext
@ stdcall InitSecurityInterfaceA() SchanInitSecurityInterfaceA
@ stdcall InitSecurityInterfaceW() SchanInitSecurityInterfaceW
@ stdcall InitializeSecurityContextA(ptr ptr str long long long ptr long ptr ptr ptr ptr) SchanInitializeSecurityContextA
@ stdcall InitializeSecurityContextW(ptr ptr wstr long long long ptr long ptr ptr ptr ptr) SchanInitializeSecurityContextW
@ stdcall MakeSignature(ptr long ptr long) SchanMakeSignature
@ stub OpenSslPerformanceData
@ stdcall QueryContextAttributesA(ptr long ptr) SchanQueryContextAttributesA
@ stdcall QueryContextAttributesW(ptr long ptr) SchanQueryContextAttributesW
@ stdcall QuerySecurityPackageInfoA(str ptr) SchanQuerySecurityPackageInfoA
@ stdcall QuerySecurityPackageInfoW(wstr ptr) SchanQuerySecurityPackageInfoW
@ stdcall RevertSecurityContext(ptr) SchanRevertSecurityContext
@ stdcall SealMessage(ptr long ptr long) SchanEncryptMessage
@ stdcall SpLsaModeInitialize(long ptr ptr ptr)
@ stdcall SpUserModeInitialize(long ptr ptr ptr)
@ stub SslCrackCertificate
@ stdcall SslEmptyCacheA(str long)
@ stdcall SslEmptyCacheW(wstr long)
@ stub SslFreeCertificate
@ stub SslGenerateKeyPair
@ stub SslGenerateRandomBits
@ stub SslGetMaximumKeySize
@ stub SslLoadCertificate
@ stdcall UnsealMessage(ptr ptr long ptr) SchanDecryptMessage
@ stdcall VerifySignature(ptr ptr long ptr) SchanVerifySignature
