
#include <stdio.h>
#include <tchar.h>

#define WIN32_NO_STATUS
#define _INC_WINDOWS
#define COM_NO_WINDOWS_H

#define COBJMACROS

#include <windef.h>
#include <winbase.h>
#include <winreg.h>
#include <wingdi.h>
#include <winnls.h>
#include <wincon.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlobj_undoc.h>
#include <shlwapi.h>
#include <shlguid_undoc.h>
#include <strsafe.h>
#include <browseui_undoc.h>

#include <atlbase.h>
#include <atlcom.h>
#include <atlwin.h>
#include <undocshell.h>

#include <shellutils.h>
#include "CChangeNotifyServer.h"
#include "../shresdef.h"

#include <wine/debug.h>

extern "C"
{
extern HINSTANCE shell32_hInstance;
}

/* Launch flags understood by the ExplorerFrame folder window launcher */
#define SHELL_LAUNCH_NEWWINDOW  0x00000001
#define SHELL_LAUNCH_SELECTITEM 0x00000004
#define SHELL_LAUNCH_EXPLORE    0x00000008

HRESULT
WINAPI
SHELL_OpenFolderWindow(
    _In_opt_ IUnknown *punkSite,
    _In_ PCIDLIST_ABSOLUTE pidl,
    _In_ DWORD dwLaunchFlags);
