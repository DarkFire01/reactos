/*
 * PROJECT:     ReactOS Shell Core
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Registry, string, path, window and stream helpers for the shell
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include <stdarg.h>
#include <wchar.h>

#define COBJMACROS

#include "windef.h"
#include "winbase.h"
#include "winreg.h"
#include "winuser.h"
#include "winnetwk.h"
#include "winver.h"
#include "objbase.h"
#include "ocidl.h"
#include "servprov.h"
#include "shobjidl.h"
#define WINSHLWAPI
#include "shlwapi.h"
#include <strsafe.h>

#include "shellutil.h"

#ifndef FILE_VER_GET_LOCALISED
#define FILE_VER_GET_LOCALISED   0x01
#define FILE_VER_GET_NEUTRAL     0x02
#endif

/* version.dll exports this but winver.h does not declare it */
BOOL
WINAPI
GetFileVersionInfoExW(
    _In_ DWORD Flags,
    _In_z_ LPCWSTR FileName,
    _Reserved_ DWORD Handle,
    _In_ DWORD Length,
    _Out_writes_bytes_(Length) LPVOID Data);

#ifndef LOCALE_IREADINGLAYOUT
#define LOCALE_IREADINGLAYOUT    0x00000070
#endif

/* SHQueueUserWorkItem flags */
#define SHC_WORK_LONG_FUNCTION   0x00000008
#define SHC_WORK_PIN_CALLER      0x00000010

/* SHChangeNotify arguments for a new folder */
#define SHC_CNE_MKDIR            0x00000008
#define SHC_CNF_PATHW            0x00000005

/* Highest app compatibility flag tracked per process */
#define SHC_APPCOMPAT_COUNT      27

static const GUID ShcIidPersist =
    { 0x0000010c, 0x0000, 0x0000, { 0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46 } };
static const GUID ShcIidPersistFolder =
    { 0x000214ea, 0x0000, 0x0000, { 0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46 } };
static const GUID ShcIidServiceProvider =
    { 0x6d5140c1, 0x7436, 0x11ce, { 0x80, 0x34, 0x00, 0xaa, 0x00, 0x60, 0x09, 0xfa } };
static const GUID ShcIidProfferService =
    { 0xcb728b20, 0xf786, 0x11ce, { 0x92, 0xad, 0x00, 0xaa, 0x00, 0xa7, 0x4c, 0xd0 } };
static const GUID ShcIidBackReferences =
    { 0x321a6a6a, 0xd61f, 0x4bf3, { 0x97, 0xae, 0x14, 0xbe, 0x29, 0x86, 0xbb, 0x36 } };
static const GUID ShcIidUnknown =
    { 0x00000000, 0x0000, 0x0000, { 0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46 } };
static const GUID ShcIidSequentialStream =
    { 0x0c733a30, 0x2a1c, 0x11ce, { 0xad, 0xe5, 0x00, 0xaa, 0x00, 0x44, 0x77, 0x3d } };
static const GUID ShcIidStream =
    { 0x0000000c, 0x0000, 0x0000, { 0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46 } };

/* Objects that can drop references they hold back to their owner */
typedef struct _SHC_BACK_REFERENCES SHC_BACK_REFERENCES;

typedef struct _SHC_BACK_REFERENCES_VTBL
{
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(SHC_BACK_REFERENCES *, REFIID, void **);
    ULONG (STDMETHODCALLTYPE *AddRef)(SHC_BACK_REFERENCES *);
    ULONG (STDMETHODCALLTYPE *Release)(SHC_BACK_REFERENCES *);
    HRESULT (STDMETHODCALLTYPE *RemoveBackReferences)(SHC_BACK_REFERENCES *);
} SHC_BACK_REFERENCES_VTBL;

struct _SHC_BACK_REFERENCES
{
    const SHC_BACK_REFERENCES_VTBL *lpVtbl;
};

typedef VOID (WINAPI *PFN_SHCHANGENOTIFY)(LONG, UINT, LPCVOID, LPCVOID);
typedef HRESULT (WINAPI *PFN_SHLOADINDIRECTSTRING)(PCWSTR, PWSTR, UINT, PVOID *);

typedef struct _SHC_WORK_ITEM
{
    LPTHREAD_START_ROUTINE Callback;
    PVOID Context;
    HMODULE Module;
} SHC_WORK_ITEM, *PSHC_WORK_ITEM;

/* Application compatibility tables */

typedef struct _SHC_APP_COMPAT
{
    PCWSTR Module;
    PCWSTR Version;
    BYTE Flags[3];
} SHC_APP_COMPAT;

typedef struct _SHC_NAMED_FLAG
{
    DWORD Flag;
    PCWSTR Name;
} SHC_NAMED_FLAG;

typedef struct _SHC_OBJECT_COMPAT
{
    GUID Clsid;
    DWORD Flags;
} SHC_OBJECT_COMPAT;

/* A leading 0x01 in a version asks for a major version only match */
static const SHC_APP_COMPAT AppCompatTable[] =
{
    { L"WPWIN7.EXE", NULL, { 1, 3, 0 } },
    { L"PRWIN70.EXE", NULL, { 1, 3, 0 } },
    { L"PS80.EXE", NULL, { 1, 3, 5 } },
    { L"QPW.EXE", L"\x0001" L"7", { 1, 0, 0 } },
    { L"QFINDER.EXE", NULL, { 3, 5, 0 } },
    { L"PFIM80.EXE", NULL, { 1, 3, 5 } },
    { L"UA80.EXE", NULL, { 1, 3, 5 } },
    { L"PDXWIN32.EXE", NULL, { 1, 3, 5 } },
    { L"SITEBUILDER.EXE", NULL, { 1, 3, 5 } },
    { L"HOTDOG4.EXE", NULL, { 2, 0, 0 } },
    { L"RNAAPP.EXE", NULL, { 1, 0, 0 } },
    { L"PDEXPLO.EXE", L"\x0001" L"2", { 1, 4, 0 } },
    { L"PDEXPLO.EXE", L"\x0001" L"1", { 1, 4, 0 } },
    { L"PDEXPLO.EXE", L"\x0001" L"3", { 4, 5, 0 } },
    { L"SIZEMGR.EXE", L"\x0001" L"3", { 3, 5, 0 } },
    { L"SMARTCTR.EXE", L"96.0", { 1, 0, 0 } },
    { L"WPWIN8.EXE", NULL, { 3, 5, 0 } },
    { L"PRWIN8.EXE", NULL, { 3, 5, 0 } },
    { L"UE32.EXE", L"2.00.0.0", { 5, 0, 0 } },
    { L"PP70.EXE", NULL, { 7, 0, 0 } },
    { L"PP80.EXE", NULL, { 7, 0, 0 } },
    { L"PS80.EXE", NULL, { 5, 0, 0 } },
    { L"ABCMM.EXE", NULL, { 7, 0, 0 } },
    { L"QPW.EXE", L"\x0001" L"8", { 3, 5, 17 } },
    { L"CORELDRW.EXE", L"\x0001" L"7", { 5, 0, 0 } },
    { L"FILLER51.EXE", NULL, { 5, 0, 0 } },
    { L"AUTORUN.EXE", L"4.10.1998", { 8, 0, 0 } },
    { L"AUTORUN.EXE", L"4.00.950", { 8, 0, 0 } },
    { L"POWERPNT.EXE", L"\x0001" L"8", { 10, 0, 0 } },
    { L"MSMONEY.EXE", L"7.05.1107", { 10, 0, 0 } },
    { L"soffice.EXE", L"\x0001" L"5", { 11, 0, 0 } },
    { L"WPWIN9.EXE", L"\x0001" L"9", { 3, 0, 0 } },
    { L"QPW.EXE", L"\x0001" L"9", { 3, 0, 0 } },
    { L"PRWIN9.EXE", L"\x0001" L"9", { 3, 0, 0 } },
    { L"DAD9.EXE", L"\x0001" L"9", { 3, 0, 0 } },
};

static const SHC_NAMED_FLAG AppCompatValues[] =
{
    { 1, L"CONTEXTMENU" },
    { 3, L"WIN95DEFVIEW" },
    { 2, L"DOCOBJECT" },
    { 4, L"MYCOMPUTERFIRST" },
    { 5, L"OLDREGITEMGDN" },
    { 7, L"LOADCOLUMNHANDLER" },
    { 8, L"ANSI" },
    { 11, L"STAROFFICE5PRINTER" },
    { 12, L"NOVALIDATEFSIDS" },
    { 10, L"WIN95SHLEXEC" },
    { 14, L"WIN95BINDTOOBJECT" },
    { 15, L"IGNOREENUMRESET" },
    { 17, L"ANSIDISPLAYNAMES" },
    { 18, L"FILEOPENBOGUSCTRLID" },
    { 19, L"FORCELFNIDLIST" },
    { 21, L"RETURNALLATTRIBS" },
    { 22, L"NODEFVIEWMSGPUMP" },
    { 9, L"STRIPFOLDERBIT" },
    { 23, L"RETURNNONURLSASURLS" },
    { 16, L"NOTHREADUSECHECKS" },
    { 13, L"FORCELIBRARYPARSE" },
    { 6, L"STATICJUMPLISTSIZE" },
    { 20, L"APPISOFFICE" },
    { 24, L"IGNOREDEFAULTTOKEN" },
    { 25, L"COINITIALIZE_COMPAREIDS" },
};

/* Shell owned folders whose compatibility flags are never adjusted */
static const GUID ObjectCompatExempt[] =
{
    { 0x00021400, 0x0000, 0x0000, { 0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46 } },
    { 0x20d04fe0, 0x3aea, 0x1069, { 0xa2, 0xd8, 0x08, 0x00, 0x2b, 0x30, 0x30, 0x9d } },
    { 0x59031a47, 0x3f72, 0x44a7, { 0x89, 0xc5, 0x55, 0x95, 0xfe, 0x6b, 0x30, 0xee } },
    { 0xf3364ba0, 0x65b9, 0x11ce, { 0xa9, 0xba, 0x00, 0xaa, 0x00, 0x4a, 0xe8, 0x37 } },
    { 0x323ca680, 0xc24d, 0x4099, { 0xb9, 0x4d, 0x44, 0x6d, 0xd2, 0xd7, 0x24, 0x9e } },
    { 0x21b22460, 0x3aea, 0x1069, { 0xa2, 0xdc, 0x08, 0x00, 0x2b, 0x30, 0x30, 0x9d } },
    { 0xf02c1a0d, 0xbe21, 0x4350, { 0x88, 0xb0, 0x73, 0x67, 0xfc, 0x96, 0xef, 0x3c } },
    { 0x8e74d236, 0x7f35, 0x4720, { 0xb1, 0x38, 0x1f, 0xed, 0x0b, 0x85, 0xea, 0x75 } },
    { 0xb4bfcc3a, 0xdb2c, 0x424c, { 0xb0, 0x29, 0x7f, 0xe9, 0x9a, 0x87, 0xc6, 0x41 } },
    { 0x374de290, 0x123f, 0x4565, { 0x91, 0x64, 0x39, 0xc4, 0x92, 0x5e, 0x46, 0x7b } },
    { 0xa8cdff1c, 0x4878, 0x43be, { 0xb5, 0xfd, 0xf8, 0x09, 0x1c, 0x1c, 0x60, 0xd0 } },
    { 0x1cf1260c, 0x4dd0, 0x4ebb, { 0x81, 0x1f, 0x33, 0xc5, 0x72, 0x69, 0x9f, 0xde } },
    { 0x3add1653, 0xeb32, 0x4cb0, { 0xbb, 0xd7, 0xdf, 0xa0, 0xab, 0xb5, 0xac, 0xca } },
    { 0xa0953c92, 0x50dc, 0x43bf, { 0xbe, 0x83, 0x37, 0x42, 0xfe, 0xd0, 0x3c, 0x9c } },
};

/* Known third party namespace extensions and the flags they need */
static const SHC_OBJECT_COMPAT ObjectCompatKnown[] =
{
    { { 0x49707377, 0x6974, 0x6368, { 0x2e, 0x4a, 0x75, 0x6e, 0x6f, 0x64, 0x4a, 0x01 } }, 0x09 },
    { { 0x49707377, 0x6974, 0x6368, { 0x2e, 0x4a, 0x75, 0x6e, 0x6f, 0x64, 0x4a, 0x0a } }, 0x04 },
    { { 0xe9779583, 0x939d, 0x11ce, { 0x8a, 0x77, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00 } }, 0x03 },
    { { 0x2bbbb600, 0x3f0a, 0x11d1, { 0x8a, 0xeb, 0x00, 0xc0, 0x4f, 0xd2, 0x8d, 0x85 } }, 0x09 },
    { { 0x00f43ee0, 0xeb46, 0x11d1, { 0x84, 0x43, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00 } }, 0x02 },
    { { 0xd1069700, 0x932e, 0x11cf, { 0xab, 0x59, 0x00, 0x60, 0x8c, 0xbf, 0x2c, 0xe0 } }, 0x02 },
    { { 0x7877c8e0, 0x8b13, 0x11d0, { 0x92, 0xc2, 0x00, 0xaa, 0x00, 0x4b, 0x25, 0x6f } }, 0x10 },
    { { 0x61e285c0, 0xdcf4, 0x11cf, { 0x9f, 0xf4, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00 } }, 0x20 },
    { { 0xb8777200, 0xd640, 0x11ce, { 0xb9, 0xaa, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00 } }, 0x08 },
    { { 0x969223c0, 0x26aa, 0x11d0, { 0x90, 0xee, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00 } }, 0x80 },
    { { 0xcd949a20, 0xbdc8, 0x11ce, { 0x89, 0x19, 0x00, 0x60, 0x8c, 0x39, 0xd0, 0x66 } }, 0x40 },
    { { 0x921bd320, 0x8cb5, 0x11cf, { 0x84, 0xcf, 0x88, 0x58, 0x35, 0xd9, 0xdc, 0x01 } }, 0x08 },
};

static const SHC_NAMED_FLAG ObjectCompatValues[] =
{
    { 0x0001, L"OTNEEDSSFCACHE" },
    { 0x0002, L"NO_WEBVIEW" },
    { 0x0004, L"UNBINDABLE" },
    { 0x0008, L"PINDLL" },
    { 0x0010, L"NEEDSFILESYSANCESTOR" },
    { 0x0020, L"NOTAFILESYSTEM" },
    { 0x0040, L"CTXMENU_NOVERBS" },
    { 0x0080, L"CTXMENU_LIMITEDQI" },
    { 0x0100, L"COCREATESHELLFOLDERONLY" },
    { 0x0200, L"NEEDSSTORAGEANCESTOR" },
    { 0x0400, L"NOLEGACYWEBVIEW" },
    { 0x1000, L"CTXMENU_XPQCMFLAGS" },
    { 0x2000, L"NOIPROPERTYSTORE" },
    { 0x4000, L"CTXMENU_ASFW_ANY" },
};

static BOOL AppCompatLoaded;
static BOOL AppCompatFlags[SHC_APPCOMPAT_COUNT];
static LONG ReadingLayoutState = -1;
static PFN_SHCHANGENOTIFY ShellChangeNotify;
static LONG ShellChangeNotifyLoaded;

/* Small path helpers, kept local so shcore stays below shlwapi */

static
PWSTR
ShcFindFileName(
    _In_z_ PCWSTR Path)
{
    PCWSTR Name = Path;

    for (; *Path; Path++)
    {
        if ((*Path == L'\\' || *Path == L'/' || *Path == L':') && Path[1])
            Name = Path + 1;
    }
    return (PWSTR)Name;
}

static
VOID
ShcRemoveFileSpec(
    _Inout_z_ PWSTR Path)
{
    PWSTR Name = ShcFindFileName(Path);

    if (Name > Path && Name[-1] == L'\\' && !(Name - 1 == Path + 2 && Path[1] == L':'))
        Name[-1] = UNICODE_NULL;
    else
        *Name = UNICODE_NULL;
}

static
BOOL
ShcIsPathRelative(
    _In_opt_z_ PCWSTR Path)
{
    if (!Path || !*Path)
        return TRUE;
    if (*Path == L'\\' || (Path[0] && Path[1] == L':'))
        return FALSE;
    return TRUE;
}

static
BOOL
ShcIsUncPath(
    _In_z_ PCWSTR Path)
{
    if (Path[0] != L'\\' || Path[1] != L'\\')
        return FALSE;
    if (Path[2] != L'?')
        return TRUE;
    return _wcsnicmp(Path + 3, L"\\UNC\\", 5) == 0;
}

static
INT
ShcDriveNumber(
    _In_z_ PCWSTR Path)
{
    WCHAR Letter;

    if (Path[0] == L'\\' && Path[1] == L'\\' && Path[2] == L'?' && Path[3] == L'\\')
        Path += 4;

    Letter = Path[0];
    if (Letter >= L'a' && Letter <= L'z')
        Letter -= L'a' - L'A';
    if (Letter >= L'A' && Letter <= L'Z' && Path[1] == L':')
        return Letter - L'A';
    return -1;
}

static
VOID
ShcAppendPath(
    _Inout_updates_z_(Count) PWSTR Buffer,
    _In_ SIZE_T Count,
    _In_z_ PCWSTR Directory,
    _In_z_ PCWSTR File)
{
    WCHAR Joined[MAX_PATH];

    if (!ShcIsPathRelative(File))
    {
        StringCchCopyW(Joined, ARRAYSIZE(Joined), File);
    }
    else
    {
        StringCchCopyW(Joined, ARRAYSIZE(Joined), Directory);
        if (Joined[0] && Joined[wcslen(Joined) - 1] != L'\\')
            StringCchCatW(Joined, ARRAYSIZE(Joined), L"\\");
        StringCchCatW(Joined, ARRAYSIZE(Joined), File);
    }
    StringCchCopyW(Buffer, Count, Joined);
}

/* Converts ANSI text and truncates instead of failing when the buffer is short */
static
INT
ShcAnsiToUnicode(
    _In_opt_z_ PCSTR Source,
    _Out_writes_z_(Count) PWSTR Buffer,
    _In_ INT Count)
{
    PWSTR Temporary;
    INT Needed;
    INT Length;
    INT Result;

    if (!Buffer || !Count)
        return 0;

    *Buffer = UNICODE_NULL;
    if (!Source)
        Source = "";

    Length = lstrlenA(Source) + 1;
    Result = MultiByteToWideChar(CP_ACP, 0, Source, Length, Buffer, Count);
    if (Result || GetLastError() != ERROR_INSUFFICIENT_BUFFER)
        return Result;

    Needed = MultiByteToWideChar(CP_ACP, 0, Source, Length, NULL, 0);
    if (!Needed)
        return 0;

    Temporary = LocalAlloc(LMEM_FIXED, Needed * sizeof(WCHAR));
    if (!Temporary)
        return 0;

    Result = MultiByteToWideChar(CP_ACP, 0, Source, Length, Temporary, Needed);
    if (Result)
    {
        StringCchCopyW(Buffer, Count, Temporary);
        Result = Count;
    }
    LocalFree(Temporary);
    return Result;
}

static
HRESULT
ShcReadExact(
    _In_ IStream *Stream,
    _Out_writes_bytes_all_(Size) PVOID Buffer,
    _In_ ULONG Size)
{
    ULONG Read = 0;
    HRESULT hr;

    hr = Stream->lpVtbl->Read(Stream, Buffer, Size, &Read);
    if (SUCCEEDED(hr) && Read != Size)
        hr = E_FAIL;
    return hr;
}

static
PFN_SHCHANGENOTIFY
ShcShellChangeNotify(VOID)
{
    if (!InterlockedCompareExchange(&ShellChangeNotifyLoaded, 0, 0))
    {
        HMODULE Shell = LoadLibraryW(L"shell32.dll");

        if (Shell)
            ShellChangeNotify = (PFN_SHCHANGENOTIFY)GetProcAddress(Shell, "SHChangeNotify");
        InterlockedExchange(&ShellChangeNotifyLoaded, 1);
    }
    return ShellChangeNotify;
}

static
HMODULE
ShcSelfModule(VOID)
{
    HMODULE Module = NULL;

    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       (LPCWSTR)ShcSelfModule,
                       &Module);
    return Module;
}

/* Registry */

static
LSTATUS
ShcCheckBootMode(
    _In_ DWORD Flags)
{
    INT Mode;

    if (!(Flags & SHC_SRRF_RM_MASK))
        return ERROR_SUCCESS;

    Mode = GetSystemMetrics(SM_CLEANBOOT);
    switch (Mode)
    {
        case 0:
            return (Flags & SHC_SRRF_RM_NORMAL) ? ERROR_SUCCESS : ERROR_GEN_FAILURE;
        case 1:
            return (Flags & SHC_SRRF_RM_SAFE) ? ERROR_SUCCESS : ERROR_GEN_FAILURE;
        case 2:
            return (Flags & SHC_SRRF_RM_SAFENETWORK) ? ERROR_SUCCESS : ERROR_GEN_FAILURE;
        default:
            return ERROR_CAN_NOT_COMPLETE;
    }
}

static
LSTATUS
ShcCheckRegArguments(
    _In_opt_ HKEY Key,
    _In_ DWORD Flags,
    _In_opt_ PVOID Data,
    _In_opt_ DWORD *DataSize)
{
    if (!Key || !LOWORD(Flags))
        return ERROR_INVALID_PARAMETER;
    if (LOWORD(Flags) != SRRF_RT_ANY && (Flags & (SRRF_NOEXPAND | SRRF_RT_REG_EXPAND_SZ)) == SRRF_RT_REG_EXPAND_SZ)
        return ERROR_INVALID_PARAMETER;
    if (Data && !DataSize)
        return ERROR_INVALID_PARAMETER;
    return ERROR_SUCCESS;
}

LSTATUS
ShcRegGetValueW(
    _In_ HKEY Key,
    _In_opt_ PCWSTR SubKey,
    _In_opt_ PCWSTR ValueName,
    _In_ DWORD Flags,
    _Out_opt_ DWORD *Type,
    _Out_writes_bytes_to_opt_(*DataSize, *DataSize) PVOID Data,
    _Inout_opt_ DWORD *DataSize)
{
    LSTATUS Status = ShcCheckRegArguments(Key, Flags, Data, DataSize);

    if (Status == ERROR_SUCCESS)
        Status = ShcCheckBootMode(Flags);
    if (Status != ERROR_SUCCESS)
        return Status;

    Flags &= ~(SHC_SRRF_RM_MASK | SRRF_NOVIRT);
    return RegGetValueW(Key, SubKey, ValueName, Flags, Type, Data, DataSize);
}

static
LSTATUS
ShcRegGetValueA(
    _In_ HKEY Key,
    _In_opt_ PCSTR SubKey,
    _In_opt_ PCSTR ValueName,
    _In_ DWORD Flags,
    _Out_opt_ DWORD *Type,
    _Out_writes_bytes_to_opt_(*DataSize, *DataSize) PVOID Data,
    _Inout_opt_ DWORD *DataSize)
{
    LSTATUS Status = ShcCheckRegArguments(Key, Flags, Data, DataSize);

    if (Status == ERROR_SUCCESS)
        Status = ShcCheckBootMode(Flags);
    if (Status != ERROR_SUCCESS)
        return Status;

    Flags &= ~(SHC_SRRF_RM_MASK | SRRF_NOVIRT);
    return RegGetValueA(Key, SubKey, ValueName, Flags, Type, Data, DataSize);
}

HRESULT
WINAPI
SHRegGetCLSIDKey(
    _In_ REFGUID Clsid,
    _In_opt_ PCWSTR SubKey,
    _In_ BOOL PerUser,
    _In_ BOOL Create,
    _In_ REGSAM Access,
    _Out_ PHKEY Key)
{
    WCHAR ClsidText[40];
    WCHAR Path[300];
    PCWSTR Prefix;
    HKEY Root;
    LSTATUS Status;
    HRESULT hr;

    StringFromGUID2(Clsid, ClsidText, 39);
    Prefix = PerUser ? L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\" : L"";

    if (SubKey)
        hr = StringCchPrintfW(Path, ARRAYSIZE(Path), L"%sCLSID\\%s\\%s", Prefix, ClsidText, SubKey);
    else
        hr = StringCchPrintfW(Path, ARRAYSIZE(Path), L"%sCLSID\\%s", Prefix, ClsidText);
    if (FAILED(hr))
        return hr;

    Root = PerUser ? HKEY_CURRENT_USER : HKEY_CLASSES_ROOT;
    if (Create)
        Status = RegCreateKeyExW(Root, Path, 0, L"", 0, Access, NULL, Key, NULL);
    else
        Status = RegOpenKeyExW(Root, Path, 0, Access, Key);
    return HRESULT_FROM_WIN32(Status);
}

LSTATUS
WINAPI
SHRegSetValue(
    _In_ HKEY Key,
    _In_opt_ PCWSTR SubKey,
    _In_opt_ PCWSTR ValueName,
    _In_ DWORD Flags,
    _In_ DWORD Type,
    _In_reads_bytes_opt_(DataSize) LPCVOID Data,
    _In_ DWORD DataSize)
{
    HKEY Target = Key;
    LSTATUS Status;

    UNREFERENCED_PARAMETER(Flags);

    if (SubKey && *SubKey)
    {
        Status = RegCreateKeyExW(Key, SubKey, 0, NULL, 0, KEY_SET_VALUE, NULL, &Target, NULL);
        if (Status != ERROR_SUCCESS)
            return Status;
    }

    Status = RegSetValueExW(Target, ValueName, 0, Type, Data, DataSize);
    if (Target != Key)
        RegCloseKey(Target);
    return Status;
}

LSTATUS
WINAPI
SHRegGetValueFromHKCUHKLM(
    _In_z_ PCWSTR SubKey,
    _In_opt_z_ PCWSTR ValueName,
    _In_ SRRF Flags,
    _Out_opt_ DWORD *Type,
    _Out_writes_bytes_to_opt_(*DataSize, *DataSize) PVOID Data,
    _Inout_opt_ DWORD *DataSize)
{
    DWORD Requested = DataSize ? *DataSize : 0;
    LSTATUS Status;

    Status = ShcRegGetValueW(HKEY_CURRENT_USER, SubKey, ValueName, Flags, Type, Data, DataSize);
    if (Status == ERROR_FILE_NOT_FOUND || Status == ERROR_PATH_NOT_FOUND)
    {
        if (DataSize)
            *DataSize = Requested;
        Status = ShcRegGetValueW(HKEY_LOCAL_MACHINE, SubKey, ValueName, Flags, Type, Data, DataSize);
    }
    return Status;
}

BOOL
WINAPI
SHRegGetBoolValueFromHKCUHKLM(
    _In_z_ PCWSTR SubKey,
    _In_opt_z_ PCWSTR ValueName,
    _In_ BOOL Default)
{
    union
    {
        WCHAR Text[MAX_PATH];
        DWORD Number;
        ULONGLONG Wide;
    } Value;
    DWORD Type = 0;
    DWORD Size = sizeof(Value);
    LSTATUS Status;

    ZeroMemory(&Value, sizeof(Value));
    Status = ShcRegGetValueW(HKEY_CURRENT_USER, SubKey, ValueName, SRRF_RT_ANY, &Type, &Value, &Size);
    if (Status == ERROR_FILE_NOT_FOUND || Status == ERROR_PATH_NOT_FOUND)
    {
        Size = sizeof(Value);
        Status = ShcRegGetValueW(HKEY_LOCAL_MACHINE, SubKey, ValueName, SRRF_RT_ANY, &Type, &Value, &Size);
    }
    if (Status != ERROR_SUCCESS)
        return Default;

    switch (Type)
    {
        case REG_SZ:
        case REG_EXPAND_SZ:
            if (!_wcsicmp(Value.Text, L"YES") || !_wcsicmp(Value.Text, L"TRUE") || !_wcsicmp(Value.Text, L"1"))
                return TRUE;
            if (!_wcsicmp(Value.Text, L"NO") || !_wcsicmp(Value.Text, L"FALSE") || !_wcsicmp(Value.Text, L"0"))
                return FALSE;
            return Default;

        case REG_BINARY:
        case REG_DWORD:
            return Value.Number != 0;

        case REG_QWORD:
            return Value.Wide != 0;

        default:
            return Default;
    }
}

DWORD
WINAPI
SHGetValueGoodBootA(
    _In_ HKEY Key,
    _In_opt_z_ PCSTR SubKey,
    _In_opt_z_ PCSTR ValueName,
    _Out_opt_ DWORD *Type,
    _Out_writes_bytes_to_opt_(*DataSize, *DataSize) PVOID Data,
    _Inout_opt_ DWORD *DataSize)
{
    return ShcRegGetValueA(Key, SubKey, ValueName, SRRF_RT_ANY | SRRF_RM_NORMAL, Type, Data, DataSize);
}

DWORD
WINAPI
SHGetValueGoodBootW(
    _In_ HKEY Key,
    _In_opt_z_ PCWSTR SubKey,
    _In_opt_z_ PCWSTR ValueName,
    _Out_opt_ DWORD *Type,
    _Out_writes_bytes_to_opt_(*DataSize, *DataSize) PVOID Data,
    _Inout_opt_ DWORD *DataSize)
{
    return ShcRegGetValueW(Key, SubKey, ValueName, SRRF_RT_ANY | SRRF_RM_NORMAL, Type, Data, DataSize);
}

HRESULT
WINAPI
SHLoadRegUIStringW(
    _In_ HKEY Key,
    _In_opt_z_ PCWSTR ValueName,
    _Out_writes_z_(Count) PWSTR Buffer,
    _In_ UINT Count)
{
    PFN_SHLOADINDIRECTSTRING LoadIndirect;
    PWSTR Text;
    DWORD Size;
    LSTATUS Status;
    HMODULE Module;
    HRESULT hr;

    if (Count)
        *Buffer = UNICODE_NULL;
    if (!Key || Key == (HKEY)INVALID_HANDLE_VALUE || !Buffer)
        return E_INVALIDARG;

    Text = Buffer;
    Size = Count * sizeof(WCHAR);
    Status = ShcRegGetValueW(Key, NULL, ValueName, SRRF_RT_ANY, NULL, Text, &Size);
    if (Status == ERROR_MORE_DATA)
    {
        /* Indirect strings may be longer than the result they resolve to */
        Text = LocalAlloc(LMEM_FIXED, ((Size + 1) / sizeof(WCHAR)) * sizeof(WCHAR));
        if (!Text)
            return E_OUTOFMEMORY;
        Status = ShcRegGetValueW(Key, NULL, ValueName, SRRF_RT_ANY, NULL, Text, &Size);
    }

    if (Status != ERROR_SUCCESS)
    {
        hr = E_FAIL;
    }
    else if (*Buffer == L'#')
    {
        /* Old style resource references get the modern prefix */
        *Buffer = L'@';
        hr = S_OK;
    }
    else
    {
        Module = LoadLibraryW(L"shlwapi.dll");
        LoadIndirect = Module ? (PFN_SHLOADINDIRECTSTRING)GetProcAddress(Module, "SHLoadIndirectString") : NULL;
        hr = LoadIndirect ? LoadIndirect(Text, Buffer, Count, NULL) : E_FAIL;
        if (Module)
            FreeLibrary(Module);
    }

    if (Text != Buffer)
        LocalFree(Text);
    return hr;
}

/* COM object helpers */

HRESULT
WINAPI
IUnknown_ProfferService(
    _In_opt_ IUnknown *Site,
    _In_ REFGUID Service,
    _In_opt_ IServiceProvider *Provider,
    _Inout_ DWORD *Cookie)
{
    IServiceProvider *ServiceProvider = NULL;
    IProfferService *Proffer = NULL;
    HRESULT hr = E_NOTIMPL;

    if (Site && SUCCEEDED(IUnknown_QueryInterface(Site, &ShcIidServiceProvider, (void **)&ServiceProvider)))
    {
        hr = IServiceProvider_QueryService(ServiceProvider, &ShcIidProfferService, &ShcIidProfferService,
                                           (void **)&Proffer);
        IServiceProvider_Release(ServiceProvider);
    }
    if (FAILED(hr))
        return hr;

    if (Provider)
    {
        hr = IProfferService_ProfferService(Proffer, Service, Provider, Cookie);
    }
    else
    {
        hr = IProfferService_RevokeService(Proffer, *Cookie);
        *Cookie = 0;
    }

    IProfferService_Release(Proffer);
    return hr;
}

HRESULT
WINAPI
IUnknown_RemoveBackReferences(
    _In_opt_ IUnknown *Object)
{
    SHC_BACK_REFERENCES *BackReferences = NULL;
    HRESULT hr;

    if (!Object)
        return E_FAIL;

    hr = IUnknown_QueryInterface(Object, &ShcIidBackReferences, (void **)&BackReferences);
    if (SUCCEEDED(hr))
    {
        hr = BackReferences->lpVtbl->RemoveBackReferences(BackReferences);
        BackReferences->lpVtbl->Release(BackReferences);
    }
    return hr;
}

/* Asks IPersist, then IPersistFolder, for the class of an object */
static
HRESULT
ShcObjectClassId(
    _In_ IUnknown *Object,
    _Out_ CLSID *Clsid)
{
    IPersist *Persist = NULL;
    HRESULT hr;

    hr = IUnknown_QueryInterface(Object, &ShcIidPersist, (void **)&Persist);
    if (FAILED(hr))
        hr = IUnknown_QueryInterface(Object, &ShcIidPersistFolder, (void **)&Persist);
    if (FAILED(hr))
        return hr;

    hr = IPersist_GetClassID(Persist, Clsid);
    IPersist_Release(Persist);
    return hr;
}

HRESULT
WINAPI
IUnknown_GetClassID(
    _In_opt_ IUnknown *Object,
    _Out_ CLSID *Clsid)
{
    ZeroMemory(Clsid, sizeof(*Clsid));
    if (!Object)
        return E_FAIL;
    return ShcObjectClassId(Object, Clsid);
}

/* STRRET conversion */

HRESULT
WINAPI
StrRetToStrW(
    _Inout_ STRRET *StrRet,
    _In_opt_ LPCITEMIDLIST Pidl,
    _Outptr_ LPWSTR *Result)
{
    switch (StrRet->uType)
    {
        case STRRET_WSTR:
            *Result = StrRet->pOleStr;
            StrRet->pOleStr = NULL;
            return *Result ? S_OK : E_FAIL;

        case STRRET_OFFSET:
            if (!Pidl)
                return E_INVALIDARG;
            return SHStrDupA((PCSTR)Pidl + StrRet->uOffset, Result);

        case STRRET_CSTR:
            return SHStrDupA(StrRet->cStr, Result);

        default:
            *Result = NULL;
            return E_FAIL;
    }
}

HRESULT
WINAPI
StrRetToBufW(
    _Inout_ STRRET *StrRet,
    _In_opt_ LPCITEMIDLIST Pidl,
    _Out_writes_(Count) LPWSTR Buffer,
    _In_ UINT Count)
{
    HRESULT hr = E_FAIL;
    PWSTR Text;

    switch (StrRet->uType)
    {
        case STRRET_WSTR:
            Text = StrRet->pOleStr;
            if (!Text)
                break;

            if (Count == 0 || Count > STRSAFE_MAX_CCH)
                hr = E_INVALIDARG;
            else
                hr = StringCchCopyW(Buffer, Count, Text);

            /* The caller owned string is consumed either way */
            CoTaskMemFree(Text);
            StrRet->uType = STRRET_CSTR;
            StrRet->cStr[0] = '\0';
            if (SUCCEEDED(hr))
                return hr;
            break;

        case STRRET_OFFSET:
            if (!Pidl)
                break;
            ShcAnsiToUnicode((PCSTR)Pidl + StrRet->uOffset, Buffer, Count);
            return S_OK;

        case STRRET_CSTR:
            ShcAnsiToUnicode(StrRet->cStr, Buffer, Count);
            return S_OK;

        default:
            break;
    }

    if (Count)
        *Buffer = UNICODE_NULL;
    return hr;
}

/* Work items */

static
DWORD
WINAPI
ShcWorkItemThunk(
    _In_ PVOID Parameter)
{
    PSHC_WORK_ITEM Item = Parameter;

    Item->Callback(Item->Context);
    if (Item->Module)
        FreeLibrary(Item->Module);
    LocalFree(Item);
    return 0;
}

BOOL
WINAPI
SHQueueUserWorkItem(
    _In_ LPTHREAD_START_ROUTINE Callback,
    _In_opt_ PVOID Context,
    _In_ LONG Priority,
    _In_ DWORD_PTR Tag,
    _Out_opt_ DWORD_PTR *Id,
    _In_opt_z_ PCSTR ModuleName,
    _In_ DWORD Flags)
{
    WCHAR Library[MAX_PATH];
    PSHC_WORK_ITEM Item;
    DWORD Error;

    UNREFERENCED_PARAMETER(Priority);
    UNREFERENCED_PARAMETER(Tag);
    UNREFERENCED_PARAMETER(Id);

    Item = LocalAlloc(LPTR, sizeof(*Item));
    if (!Item)
    {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }

    Item->Callback = Callback;
    Item->Context = Context;

    /* Keep the code behind the callback loaded until it has run */
    if (Flags & SHC_WORK_PIN_CALLER)
    {
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (LPCWSTR)Callback, &Item->Module);
    }
    else if (ModuleName && *ModuleName)
    {
        ShcAnsiToUnicode(ModuleName, Library, ARRAYSIZE(Library));
        Item->Module = LoadLibraryExW(Library, NULL, 0);
    }

    if (QueueUserWorkItem(ShcWorkItemThunk, Item, (Flags & SHC_WORK_LONG_FUNCTION) ? WT_EXECUTELONGFUNCTION : 0))
        return TRUE;

    Error = GetLastError();
    if (Item->Module)
        FreeLibrary(Item->Module);
    LocalFree(Item);
    if (!Error)
        return TRUE;

    SetLastError(Error);
    return FALSE;
}

/* Drives and paths */

LPWSTR
WINAPI
PathBuildRootW(
    _Out_writes_(4) LPWSTR Root,
    _In_ int Drive)
{
    if ((UINT)Drive >= 26)
    {
        Root[0] = UNICODE_NULL;
        return Root;
    }

    Root[0] = (WCHAR)(L'A' + Drive);
    Root[1] = L':';
    Root[2] = L'\\';
    Root[3] = UNICODE_NULL;
    return Root;
}

int
WINAPI
DriveType(
    _In_ int Drive)
{
    WCHAR Root[4];

    return GetDriveTypeW(PathBuildRootW(Root, Drive));
}

int
WINAPI
IsNetDrive(
    _In_ int Drive)
{
    WCHAR Root[4];
    WCHAR Device[3];
    WCHAR Remote[MAX_PATH];
    DWORD Length;
    DWORD Status;
    UINT Type;

    if ((UINT)Drive >= 26)
        return 0;

    Type = GetDriveTypeW(PathBuildRootW(Root, Drive));
    if (Type != DRIVE_UNKNOWN && Type != DRIVE_NO_ROOT_DIR && Type != DRIVE_REMOTE)
        return 0;

    Device[0] = Root[0];
    Device[1] = L':';
    Device[2] = UNICODE_NULL;
    Length = ARRAYSIZE(Remote);
    Status = WNetGetConnectionW(Device, Remote, &Length);
    if (Status == NO_ERROR)
        return 1;

    /* Mapped but currently unreachable */
    if (Status == ERROR_CONNECTION_UNAVAIL || Status == ERROR_GEN_FAILURE)
        return 2;
    return 0;
}

BOOL
WINAPI
PathIsNetworkPathW(
    _In_opt_z_ LPCWSTR Path)
{
    if (!Path)
        return FALSE;
    return ShcIsUncPath(Path) || IsNetDrive(ShcDriveNumber(Path)) != 0;
}

/* Windows */

static
BOOL
ShcIsRightToLeftUi(VOID)
{
    LONG State = InterlockedCompareExchange(&ReadingLayoutState, 0, 0);
    DWORD Layout = 0;
    LANGID Language;

    if (State == -1)
    {
        State = 0;
        Language = GetUserDefaultUILanguage();
        if (Language &&
            GetLocaleInfoW(Language, LOCALE_IREADINGLAYOUT | LOCALE_RETURN_NUMBER, (PWSTR)&Layout,
                           sizeof(Layout) / sizeof(WCHAR)) > 0)
        {
            State = (Layout == 1);
        }
        InterlockedExchange(&ReadingLayoutState, State);
    }
    return State == 1;
}

HWND
WINAPI
SHCreateWorkerWindowW(
    _In_opt_ WNDPROC WindowProc,
    _In_opt_ HWND Parent,
    _In_ DWORD ExStyle,
    _In_ DWORD Style,
    _In_opt_ HMENU Menu,
    _In_ LONG_PTR Extra)
{
    WNDCLASSW Class;
    WNDCLASSW Existing;
    HINSTANCE Instance = ShcSelfModule();
    HWND Window;

    ZeroMemory(&Class, sizeof(Class));
    Class.lpfnWndProc = DefWindowProcW;
    Class.cbWndExtra = sizeof(LONG_PTR);
    Class.hInstance = Instance;
    Class.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    Class.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    Class.lpszClassName = L"WorkerW";

    /* Top level workers follow the reading order of the UI language */
    if (!Parent && ShcIsRightToLeftUi())
        ExStyle |= WS_EX_LAYOUTRTL;

    ZeroMemory(&Existing, sizeof(Existing));
    if (!GetClassInfoW(Instance, Class.lpszClassName, &Existing))
        RegisterClassW(&Class);

    Window = CreateWindowExW(ExStyle, L"WorkerW", NULL, Style, 0, 0, 0, 0, Parent, Menu, Instance, NULL);
    if (Window)
    {
        SetWindowLongPtrW(Window, 0, Extra);
        if (WindowProc)
            SetWindowLongPtrW(Window, GWLP_WNDPROC, (LONG_PTR)WindowProc);
    }
    return Window;
}

/* Strings */

static
BOOL
ShcParseHex(
    _Inout_ PCWSTR *Cursor,
    _In_ UINT Digits,
    _Out_ ULONG *Value)
{
    PCWSTR Text = *Cursor;
    ULONG Result = 0;
    UINT Index;

    for (Index = 0; Index < Digits; Index++)
    {
        WCHAR Char = Text[Index];
        ULONG Nibble;

        if (Char >= L'0' && Char <= L'9')
            Nibble = Char - L'0';
        else if ((Char | 0x20) >= L'a' && (Char | 0x20) <= L'f')
            Nibble = (Char | 0x20) - L'a' + 10;
        else
            return FALSE;
        Result = (Result << 4) | Nibble;
    }

    *Cursor = Text + Digits;
    *Value = Result;
    return TRUE;
}

BOOL
WINAPI
GUIDFromStringW(
    _In_z_ PCWSTR Text,
    _Out_ GUID *Guid)
{
    PCWSTR Cursor = Text;
    ULONG Value;
    UINT Index;

    if (*Cursor++ != L'{')
        return FALSE;

    if (!ShcParseHex(&Cursor, 8, &Value))
        return FALSE;
    Guid->Data1 = Value;
    if (*Cursor++ != L'-')
        return FALSE;

    if (!ShcParseHex(&Cursor, 4, &Value) || *Cursor++ != L'-')
        return FALSE;
    Guid->Data2 = (USHORT)Value;

    if (!ShcParseHex(&Cursor, 4, &Value) || *Cursor++ != L'-')
        return FALSE;
    Guid->Data3 = (USHORT)Value;

    for (Index = 0; Index < 8; Index++)
    {
        if (!ShcParseHex(&Cursor, 2, &Value))
            return FALSE;

        /* The dash after the first two bytes is checked before storing the second */
        if (Index == 1 && *Cursor++ != L'-')
            return FALSE;
        if (Index == 7 && *Cursor != L'}')
            return FALSE;
        Guid->Data4[Index] = (BYTE)Value;
    }
    return TRUE;
}

PWSTR
WINAPI
ualstrcpynW(
    _Out_writes_(Count) PWSTR Destination,
    _In_z_ PCWSTR Source,
    _In_ int Count)
{
    PWSTR Cursor = Destination;
    UINT Remaining = (UINT)Count;

    if (!Remaining)
        return Destination;

    /* Returns where the terminator went, not the start of the buffer */
    while (Remaining)
    {
        if (!*Source)
        {
            *Cursor = UNICODE_NULL;
            return Cursor;
        }
        *Cursor++ = *Source++;
        Remaining -= 1;
    }

    Cursor -= 1;
    *Cursor = UNICODE_NULL;
    return Cursor;
}

int
WINAPI
ualstrcmpiW(
    _In_z_ PCWSTR First,
    _In_z_ PCWSTR Second)
{
    return lstrcmpiW(First, Second);
}

int
WINAPI
ualstrcmpW(
    _In_z_ PCWSTR First,
    _In_z_ PCWSTR Second)
{
    /* The host compares the strings in reverse argument order */
    return lstrcmpW(Second, First);
}

int
WINAPI
ualstrlenW(
    _In_z_ PCWSTR Text)
{
    PCWSTR End = Text;

    while (*End)
        End++;
    return (int)(End - Text);
}

/* Directories */

static
BOOL
ShcCreateOneDirectory(
    _In_z_ PCWSTR Path,
    _In_opt_ SECURITY_ATTRIBUTES *Security)
{
    PFN_SHCHANGENOTIFY Notify;

    if (!CreateDirectoryW(Path, Security))
        return FALSE;

    Notify = ShcShellChangeNotify();
    if (Notify)
        Notify(SHC_CNE_MKDIR, SHC_CNF_PATHW, Path, NULL);
    return TRUE;
}

static
DWORD
ShcCreateDirectoryTree(
    _In_opt_ HWND Owner,
    _In_z_ PCWSTR Path,
    _In_opt_ SECURITY_ATTRIBUTES *Security)
{
    PWSTR Copy;
    PWSTR Cursor;
    PWSTR End;
    SIZE_T Length;
    DWORD Error;

    if (ShcIsPathRelative(Path))
    {
        SetLastError(ERROR_BAD_PATHNAME);
        return ERROR_BAD_PATHNAME;
    }

    if (ShcCreateOneDirectory(Path, Security))
        return ERROR_SUCCESS;

    Error = GetLastError();
    if (Error != ERROR_PATH_NOT_FOUND)
        return Error;

    Length = wcslen(Path) + 1;
    if (Length > MAX_PATH)
        return ERROR_FILENAME_EXCED_RANGE;

    Copy = LocalAlloc(LMEM_FIXED, (Length + 1) * sizeof(WCHAR));
    if (!Copy)
        return ERROR_OUTOFMEMORY;
    CopyMemory(Copy, Path, Length * sizeof(WCHAR));

    End = Copy + Length - 1;
    if (End == Copy || End[-1] != L'\\')
    {
        *End++ = L'\\';
        *End = UNICODE_NULL;
    }

    /* Create each missing parent in turn; the last result decides the outcome */
    for (Cursor = Copy + 3; *Cursor; Cursor++)
    {
        if (*Cursor != L'\\')
            continue;

        *Cursor = UNICODE_NULL;
        Error = ShcCreateOneDirectory(Copy, (Cursor + 1 == End) ? Security : NULL) ? ERROR_SUCCESS : GetLastError();
        *Cursor = L'\\';
    }

    LocalFree(Copy);

    /* There is no error UI here, so report a handled failure as cancelled */
    if (Error != ERROR_SUCCESS && Owner && Error != ERROR_CANCELLED)
        Error = ERROR_CANCELLED;
    return Error;
}

int
WINAPI
SHCreateDirectoryExW(
    _In_opt_ HWND Owner,
    _In_z_ LPCWSTR Path,
    _In_opt_ const SECURITY_ATTRIBUTES *Security)
{
    return ShcCreateDirectoryTree(Owner, Path, (SECURITY_ATTRIBUTES *)Security);
}

int
WINAPI
SHCreateDirectory(
    _In_opt_ HWND Owner,
    _In_z_ LPCWSTR Path)
{
    return ShcCreateDirectoryTree(Owner, Path, NULL);
}

/* Compatibility flags */

static
BOOL
ShcProductVersionMatches(
    _In_z_ PCWSTR ModulePath,
    _In_opt_z_ PCWSTR Versions)
{
    static const PCWSTR Blocks[] =
    {
        L"\\StringFileInfo\\040904E4\\ProductVersion",
        L"\\StringFileInfo\\040704E4\\ProductVersion",
        L"\\StringFileInfo\\040904B0\\ProductVersion",
        L"\\StringFileInfo\\04090000\\ProductVersion",
        L"\\StringFileInfo\\100904B0\\ProductVersion",
        L"\\StringFileInfo\\041104B0\\ProductVersion",
        L"\\StringFileInfo\\041D04B0\\ProductVersion",
        L"\\StringFileInfo\\000004E4\\ProductVersion",
    };
    BYTE Info[4096];
    WCHAR List[MAX_PATH];
    PWSTR Product = NULL;
    PWSTR Token;
    PWSTR Next;
    PWSTR Mark;
    DWORD Handle = 0;
    UINT Length = 0;
    UINT Index;

    if (!Versions)
        return TRUE;

    if (GetFileVersionInfoSizeExW(FILE_VER_GET_LOCALISED, ModulePath, &Handle) > sizeof(Info) ||
        !GetFileVersionInfoExW(FILE_VER_GET_LOCALISED | FILE_VER_GET_NEUTRAL, ModulePath, Handle, sizeof(Info), Info))
    {
        return FALSE;
    }

    for (Index = 0; Index < ARRAYSIZE(Blocks) && !Product; Index++)
    {
        if (!VerQueryValueW(Info, Blocks[Index], (PVOID *)&Product, &Length))
            Product = NULL;
    }
    if (!Product)
        return FALSE;

    StringCchCopyW(List, ARRAYSIZE(List), Versions);
    for (Token = List; Token; Token = Next)
    {
        Next = wcschr(Token, L';');
        if (Next)
            *Next++ = UNICODE_NULL;

        if (*Token == 0x0001)
        {
            /* Major version only: cut the product version at the first separator */
            Mark = wcschr(Product, L',');
            if (Mark)
                *Mark = UNICODE_NULL;
            Mark = wcschr(Product, L'.');
            if (Mark)
                *Mark = UNICODE_NULL;
            Token++;
        }
        else
        {
            Mark = wcschr(Token, L'*');
            if (Mark && Mark != Token && !_wcsnicmp(Product, Token, Mark - Token))
                return TRUE;
        }

        if (!lstrcmpiW(Product, Token))
            return TRUE;
    }
    return FALSE;
}

static
VOID
ShcLoadRegistryAppCompat(
    _In_z_ PCWSTR ModulePath)
{
    WCHAR Path[MAX_PATH];
    WCHAR Directory[MAX_PATH];
    WCHAR Name[MAX_PATH];
    DWORD Length;
    DWORD Size;
    DWORD Index = 0;
    HKEY AppKey = NULL;
    HKEY EntryKey;
    UINT Flag;

    StringCchPrintfW(Path, ARRAYSIZE(Path),
                     L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\ShellCompatibility\\Applications\\%s",
                     ShcFindFileName(ModulePath));
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, Path, 0, KEY_QUERY_VALUE | KEY_ENUMERATE_SUB_KEYS, &AppKey) != ERROR_SUCCESS)
        return;

    StringCchCopyW(Directory, ARRAYSIZE(Directory), ModulePath);
    ShcRemoveFileSpec(Directory);

    /* The application key itself comes first, then each of its subkeys */
    Name[0] = UNICODE_NULL;
    do
    {
        EntryKey = NULL;
        if (RegOpenKeyExW(AppKey, Name, 0, KEY_QUERY_VALUE, &EntryKey) == ERROR_SUCCESS)
        {
            BOOL Applies = TRUE;

            Size = sizeof(Name);
            if (ShcRegGetValueW(EntryKey, NULL, L"RequiredFile", SRRF_RT_ANY, NULL, Name, &Size) == ERROR_SUCCESS)
            {
                ShcAppendPath(Name, ARRAYSIZE(Name), Directory, Name);
                Applies = GetFileAttributesW(Name) != INVALID_FILE_ATTRIBUTES;
            }

            if (Applies)
            {
                Size = sizeof(Name);
                if (ShcProductVersionMatches(ModulePath,
                                             ShcRegGetValueW(EntryKey, NULL, L"Version", SRRF_RT_ANY, NULL, Name,
                                                             &Size) == ERROR_SUCCESS ? Name : NULL))
                {
                    for (Flag = 0; Flag < ARRAYSIZE(AppCompatValues); Flag++)
                    {
                        if (ShcRegGetValueW(EntryKey, NULL, AppCompatValues[Flag].Name, SRRF_RT_ANY, NULL, NULL,
                                            NULL) == ERROR_SUCCESS &&
                            AppCompatValues[Flag].Flag < SHC_APPCOMPAT_COUNT)
                        {
                            AppCompatFlags[AppCompatValues[Flag].Flag] = TRUE;
                        }
                    }
                }
            }
            RegCloseKey(EntryKey);
        }

        Length = ARRAYSIZE(Name);
    } while (RegEnumKeyExW(AppKey, Index++, Name, &Length, NULL, NULL, NULL, NULL) == ERROR_SUCCESS);

    RegCloseKey(AppKey);
}

BOOL
WINAPI
IsAppCompatModeEnabled(
    _In_ int Flag)
{
    WCHAR ModulePath[128];
    PCWSTR Name;
    UINT Index;
    UINT Slot;

    if (!AppCompatLoaded)
    {
        if (GetModuleFileNameW(GetModuleHandleW(NULL), ModulePath, ARRAYSIZE(ModulePath)))
        {
            Name = ShcFindFileName(ModulePath);
            for (Index = 0; Index < ARRAYSIZE(AppCompatTable); Index++)
            {
                if (lstrcmpiW(AppCompatTable[Index].Module, Name) ||
                    !ShcProductVersionMatches(ModulePath, AppCompatTable[Index].Version))
                {
                    continue;
                }

                for (Slot = 0; Slot < ARRAYSIZE(AppCompatTable[Index].Flags); Slot++)
                    AppCompatFlags[AppCompatTable[Index].Flags[Slot]] = TRUE;
                break;
            }
            ShcLoadRegistryAppCompat(ModulePath);
        }
        AppCompatLoaded = TRUE;
    }

    if ((UINT)Flag >= SHC_APPCOMPAT_COUNT)
        return FALSE;
    return AppCompatFlags[Flag];
}

DWORD
WINAPI
SHGetObjectCompatFlags(
    _In_opt_ IUnknown *Object,
    _In_opt_ const CLSID *Clsid)
{
    WCHAR ClsidText[40];
    WCHAR Path[MAX_PATH];
    CLSID Class;
    DWORD Flags = 0;
    DWORD Type;
    HKEY Key = NULL;
    UINT Index;

    ZeroMemory(&Class, sizeof(Class));
    if (Object)
    {
        if (FAILED(ShcObjectClassId(Object, &Class)))
            return 0;
    }
    else if (Clsid)
    {
        Class = *Clsid;
    }
    else
    {
        return 0;
    }

    for (Index = 0; Index < ARRAYSIZE(ObjectCompatExempt); Index++)
    {
        if (IsEqualGUID(&Class, &ObjectCompatExempt[Index]))
            return 0;
    }

    for (Index = 0; Index < ARRAYSIZE(ObjectCompatKnown); Index++)
    {
        if (IsEqualGUID(&Class, &ObjectCompatKnown[Index].Clsid))
        {
            Flags = ObjectCompatKnown[Index].Flags;
            break;
        }
    }

    StringFromGUID2(&Class, ClsidText, 39);
    StringCchPrintfW(Path, ARRAYSIZE(Path),
                     L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\ShellCompatibility\\Objects\\%s", ClsidText);
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, Path, 0, KEY_QUERY_VALUE, &Key) == ERROR_SUCCESS)
    {
        for (Index = 0; Index < ARRAYSIZE(ObjectCompatValues); Index++)
        {
            Type = 0;
            if (ShcRegGetValueW(Key, NULL, ObjectCompatValues[Index].Name, SRRF_RT_ANY, &Type, NULL, NULL) ==
                    ERROR_SUCCESS &&
                Type == REG_SZ)
            {
                Flags |= ObjectCompatValues[Index].Flag;
            }
        }
        RegCloseKey(Key);
    }
    return Flags;
}

/* Streams */

BOOL
WINAPI
SHIsEmptyStream(
    _In_ IStream *Stream)
{
    LARGE_INTEGER Start;
    STATSTG Stat;
    DWORD Probe = 0;

    ZeroMemory(&Stat, sizeof(Stat));
    if (SUCCEEDED(IStream_Stat(Stream, &Stat, STATFLAG_NONAME)))
        return Stat.cbSize.QuadPart == 0;

    /* No size available, so try to read a little and rewind */
    if (FAILED(ShcReadExact(Stream, &Probe, sizeof(Probe))))
        return TRUE;

    Start.QuadPart = 0;
    IStream_Seek(Stream, Start, STREAM_SEEK_SET, NULL);
    return FALSE;
}

HRESULT
WINAPI
SHCreateStreamOnModuleResourceW(
    _In_opt_ HMODULE Module,
    _In_z_ PCWSTR Name,
    _In_z_ PCWSTR Type,
    _Outptr_ IStream **Stream)
{
    HGLOBAL Loaded;
    HRSRC Resource;
    PVOID Data;
    DWORD Size;

    *Stream = NULL;

    Resource = FindResourceExW(Module, Type, Name, 0);
    if (!Resource)
        return ShcLastErrorResult();

    Size = SizeofResource(Module, Resource);
    Loaded = Size ? LoadResource(Module, Resource) : NULL;
    Data = Loaded ? LockResource(Loaded) : NULL;
    if (!Data)
        return ShcLastErrorResult();

    *Stream = SHCreateMemStream(Data, Size);
    return *Stream ? S_OK : E_OUTOFMEMORY;
}

/* Read only stream over a private page file backed copy of another stream */

typedef struct _SHC_SNAPSHOT_STREAM
{
    IStream Stream;
    LONG RefCount;
    HANDLE Section;
    PBYTE View;
    ULONG Size;
    ULONG Position;
    CRITICAL_SECTION Lock;
} SHC_SNAPSHOT_STREAM, *PSHC_SNAPSHOT_STREAM;

static
PSHC_SNAPSHOT_STREAM
ShcSnapshotFromStream(
    _In_ IStream *Stream)
{
    return CONTAINING_RECORD(Stream, SHC_SNAPSHOT_STREAM, Stream);
}

static
HRESULT
STDMETHODCALLTYPE
ShcSnapshot_QueryInterface(
    _In_ IStream *This,
    _In_ REFIID Iid,
    _Outptr_ void **Object)
{
    if (IsEqualIID(Iid, &ShcIidUnknown) ||
        IsEqualIID(Iid, &ShcIidSequentialStream) ||
        IsEqualIID(Iid, &ShcIidStream))
    {
        *Object = This;
        IStream_AddRef(This);
        return S_OK;
    }

    *Object = NULL;
    return E_NOINTERFACE;
}

static
ULONG
STDMETHODCALLTYPE
ShcSnapshot_AddRef(
    _In_ IStream *This)
{
    return InterlockedIncrement(&ShcSnapshotFromStream(This)->RefCount);
}

static
ULONG
STDMETHODCALLTYPE
ShcSnapshot_Release(
    _In_ IStream *This)
{
    PSHC_SNAPSHOT_STREAM Snapshot = ShcSnapshotFromStream(This);
    ULONG Count = InterlockedDecrement(&Snapshot->RefCount);

    if (!Count)
    {
        if (Snapshot->View)
            UnmapViewOfFile(Snapshot->View);
        if (Snapshot->Section)
            CloseHandle(Snapshot->Section);
        DeleteCriticalSection(&Snapshot->Lock);
        LocalFree(Snapshot);
    }
    return Count;
}

static
HRESULT
STDMETHODCALLTYPE
ShcSnapshot_Read(
    _In_ IStream *This,
    _Out_writes_bytes_to_(Size, *Read) void *Buffer,
    _In_ ULONG Size,
    _Out_opt_ ULONG *Read)
{
    PSHC_SNAPSHOT_STREAM Snapshot = ShcSnapshotFromStream(This);
    ULONG Available;

    if (Read)
        *Read = 0;

    EnterCriticalSection(&Snapshot->Lock);
    Available = Snapshot->Size - Snapshot->Position;
    if (Size > Available)
        Size = Available;
    CopyMemory(Buffer, Snapshot->View + Snapshot->Position, Size);
    Snapshot->Position += Size;
    LeaveCriticalSection(&Snapshot->Lock);

    if (Read)
        *Read = Size;
    return Size ? S_OK : S_FALSE;
}

static
HRESULT
STDMETHODCALLTYPE
ShcSnapshot_Write(
    _In_ IStream *This,
    _In_reads_bytes_(Size) const void *Buffer,
    _In_ ULONG Size,
    _Out_opt_ ULONG *Written)
{
    UNREFERENCED_PARAMETER(This);
    UNREFERENCED_PARAMETER(Buffer);
    UNREFERENCED_PARAMETER(Size);

    if (Written)
        *Written = 0;
    return STG_E_ACCESSDENIED;
}

static
HRESULT
STDMETHODCALLTYPE
ShcSnapshot_Seek(
    _In_ IStream *This,
    _In_ LARGE_INTEGER Move,
    _In_ DWORD Origin,
    _Out_opt_ ULARGE_INTEGER *NewPosition)
{
    PSHC_SNAPSHOT_STREAM Snapshot = ShcSnapshotFromStream(This);
    LONGLONG Target;
    HRESULT hr = S_OK;

    if (NewPosition)
        NewPosition->QuadPart = 0;

    EnterCriticalSection(&Snapshot->Lock);
    switch (Origin)
    {
        case STREAM_SEEK_SET:
            Target = Move.QuadPart;
            break;
        case STREAM_SEEK_CUR:
            Target = (LONGLONG)Snapshot->Position + Move.QuadPart;
            break;
        case STREAM_SEEK_END:
            Target = (LONGLONG)Snapshot->Size + Move.QuadPart;
            break;
        default:
            LeaveCriticalSection(&Snapshot->Lock);
            return STG_E_INVALIDPARAMETER;
    }

    if (Target < 0 || Target > (LONGLONG)Snapshot->Size)
    {
        hr = STG_E_INVALIDFUNCTION;
    }
    else
    {
        Snapshot->Position = (ULONG)Target;
        if (NewPosition)
            NewPosition->QuadPart = Target;
    }
    LeaveCriticalSection(&Snapshot->Lock);
    return hr;
}

static
HRESULT
STDMETHODCALLTYPE
ShcSnapshot_SetSize(
    _In_ IStream *This,
    _In_ ULARGE_INTEGER NewSize)
{
    UNREFERENCED_PARAMETER(This);
    UNREFERENCED_PARAMETER(NewSize);
    return STG_E_ACCESSDENIED;
}

static
HRESULT
STDMETHODCALLTYPE
ShcSnapshot_CopyTo(
    _In_ IStream *This,
    _In_ IStream *Target,
    _In_ ULARGE_INTEGER Size,
    _Out_opt_ ULARGE_INTEGER *Read,
    _Out_opt_ ULARGE_INTEGER *Written)
{
    PSHC_SNAPSHOT_STREAM Snapshot = ShcSnapshotFromStream(This);
    ULONG Count;
    ULONG Done = 0;
    HRESULT hr;

    if (Read)
        Read->QuadPart = 0;
    if (Written)
        Written->QuadPart = 0;

    EnterCriticalSection(&Snapshot->Lock);
    Count = Snapshot->Size - Snapshot->Position;
    if (Size.QuadPart < Count)
        Count = (ULONG)Size.QuadPart;

    hr = IStream_Write(Target, Snapshot->View + Snapshot->Position, Count, &Done);
    Snapshot->Position += Count;
    LeaveCriticalSection(&Snapshot->Lock);

    if (Read)
        Read->QuadPart = Count;
    if (Written)
        Written->QuadPart = Done;
    return hr;
}

static
HRESULT
STDMETHODCALLTYPE
ShcSnapshot_Commit(
    _In_ IStream *This,
    _In_ DWORD Flags)
{
    UNREFERENCED_PARAMETER(This);
    UNREFERENCED_PARAMETER(Flags);
    return S_OK;
}

static
HRESULT
STDMETHODCALLTYPE
ShcSnapshot_Revert(
    _In_ IStream *This)
{
    UNREFERENCED_PARAMETER(This);
    return E_NOTIMPL;
}

static
HRESULT
STDMETHODCALLTYPE
ShcSnapshot_LockRegion(
    _In_ IStream *This,
    _In_ ULARGE_INTEGER Offset,
    _In_ ULARGE_INTEGER Size,
    _In_ DWORD Type)
{
    UNREFERENCED_PARAMETER(This);
    UNREFERENCED_PARAMETER(Offset);
    UNREFERENCED_PARAMETER(Size);
    UNREFERENCED_PARAMETER(Type);
    return STG_E_INVALIDFUNCTION;
}

static
HRESULT
STDMETHODCALLTYPE
ShcSnapshot_Stat(
    _In_ IStream *This,
    _Out_ STATSTG *Stat,
    _In_ DWORD Flags)
{
    PSHC_SNAPSHOT_STREAM Snapshot = ShcSnapshotFromStream(This);

    ZeroMemory(Stat, sizeof(*Stat));
    Stat->type = STGTY_STREAM;
    Stat->cbSize.QuadPart = Snapshot->Size;

    /* There is no backing file, so the name is empty */
    if (!(Flags & STATFLAG_NONAME))
    {
        Stat->pwcsName = CoTaskMemAlloc(sizeof(WCHAR));
        if (!Stat->pwcsName)
            return E_OUTOFMEMORY;
        Stat->pwcsName[0] = UNICODE_NULL;
    }
    return S_OK;
}

static
HRESULT
STDMETHODCALLTYPE
ShcSnapshot_Clone(
    _In_ IStream *This,
    _Outptr_ IStream **Clone)
{
    UNREFERENCED_PARAMETER(This);
    *Clone = NULL;
    return E_NOTIMPL;
}

static const IStreamVtbl ShcSnapshotVtbl =
{
    ShcSnapshot_QueryInterface,
    ShcSnapshot_AddRef,
    ShcSnapshot_Release,
    ShcSnapshot_Read,
    ShcSnapshot_Write,
    ShcSnapshot_Seek,
    ShcSnapshot_SetSize,
    ShcSnapshot_CopyTo,
    ShcSnapshot_Commit,
    ShcSnapshot_Revert,
    ShcSnapshot_LockRegion,
    ShcSnapshot_LockRegion,
    ShcSnapshot_Stat,
    ShcSnapshot_Clone,
};

HRESULT
WINAPI
SHCreateReadOnlySharedMemoryStream(
    _In_ IStream *Source,
    _In_ UINT Size,
    _In_ REFIID Iid,
    _Outptr_ void **Object)
{
    PSHC_SNAPSHOT_STREAM Snapshot;
    HRESULT hr;

    *Object = NULL;

    Snapshot = LocalAlloc(LPTR, sizeof(*Snapshot));
    if (!Snapshot)
        return E_OUTOFMEMORY;

    Snapshot->Stream.lpVtbl = (IStreamVtbl *)&ShcSnapshotVtbl;
    Snapshot->RefCount = 1;
    InitializeCriticalSection(&Snapshot->Lock);

    Snapshot->Section = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, Size, NULL);
    if (!Snapshot->Section)
    {
        hr = E_OUTOFMEMORY;
    }
    else
    {
        Snapshot->View = MapViewOfFile(Snapshot->Section, FILE_MAP_ALL_ACCESS, 0, 0, Size);
        hr = Snapshot->View ? ShcReadExact(Source, Snapshot->View, Size) : ShcLastErrorResult();
        if (SUCCEEDED(hr))
            Snapshot->Size = Size;
    }

    if (SUCCEEDED(hr))
        hr = IStream_QueryInterface(&Snapshot->Stream, Iid, Object);
    IStream_Release(&Snapshot->Stream);
    return hr;
}
