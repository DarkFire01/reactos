1 stdcall SpInitialize(long ptr ptr)
2 stub KerbDomainChangeCallback
3 stdcall SpLsaModeInitialize(long ptr ptr ptr)
4 stdcall SpUserModeInitialize(long ptr ptr ptr)
6 stub KerbCreateTokenFromTicketForKdc
7 stdcall KerbIsInitialized()
8 stub KerbKdcCallBack
9 stub KerbMakeKdcCall
10 stub Kerberos
32 stdcall SpInstanceInit(long ptr ptr)
@ stdcall LsaApCallPackage(ptr ptr ptr long ptr ptr ptr)
@ stdcall LsaApCallPackagePassthrough(ptr ptr ptr long ptr ptr ptr)
@ stdcall LsaApCallPackageUntrusted(ptr ptr ptr long ptr ptr ptr)
@ stdcall LsaApInitializePackage(long ptr ptr ptr ptr)
@ stdcall LsaApLogonTerminated(ptr)
@ stdcall LsaApLogonUserEx2(ptr long ptr ptr long ptr ptr ptr ptr ptr ptr ptr ptr ptr ptr ptr)
