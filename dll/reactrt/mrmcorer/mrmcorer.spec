@ stdcall -private DllCanUnloadNow()
@ stdcall DllGetActivationFactory(ptr ptr)
@ stdcall -private DllGetClassObject(ptr ptr ptr)
@ stub GetInternalReferenceBlobForManifestValue
@ stub GetMergedSystemPri
@ stub GetMergedSystemPriEx
@ stub GetStringValueForManifestField
@ stub MergeResourcePackPri
@ stub MergeSystemPriFiles
@ stdcall ResourceManagerQueueGetCurrentDepth(ptr)
@ stdcall ResourceManagerQueueGetGlobalFlags(ptr)
@ stub ResourceManagerQueueGetMrtCachePathForPackage
@ stdcall ResourceManagerQueueGetString(wstr wstr wstr ptr long ptr)
@ stdcall ResourceManagerQueueGetStringDirect(wstr wstr wstr ptr long ptr)
@ stdcall ResourceManagerQueueIsResourceReference(wstr)
@ stdcall ResourceManagerQueueReset(long)
@ stdcall ResourceManagerQueueSetGlobalFlags(long)
@ stub ShouldMergeInproc
