177 stdcall -private DllCanUnloadNow()
178 stdcall DllGetActivationFactory(ptr ptr)
220 stub GetFolderType
415 stdcall SHCreateItemFromParsingName(wstr ptr ptr ptr) shell32.SHCreateItemFromParsingName
468 stdcall SHGetKnownFolderPath(ptr long ptr ptr) shell32.SHGetKnownFolderPath
543 stdcall STORAGE_CreateStorageItemFromPath_FullTrustCaller_ForPackage(wstr long wstr ptr ptr)
545 stdcall STORAGE_CreateStorageItemFromShellItem_FullTrustCaller(ptr long ptr ptr)
546 stdcall STORAGE_CreateStorageItemFromShellItem_FullTrustCaller_ForPackage(ptr long wstr ptr ptr)
3001 stdcall CreateRandomAccessStreamOverStream(ptr long ptr ptr)
3002 stdcall CreateStreamOverRandomAccessStream(ptr ptr ptr)
