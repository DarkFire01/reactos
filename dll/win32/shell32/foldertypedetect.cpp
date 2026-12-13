/*
 * PROJECT:     shell32
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Picks the folder type (FOLDERTYPEID) a folder view starts with
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "precomp.h"
#include <knownfolders.h>
#include "pinning/pinning.h"
#include "foldertypedesc.h"

WINE_DEFAULT_DEBUG_CHANNEL(shell);

EXTERN_C HRESULT WINAPI SHGetFolderPathEx(REFKNOWNFOLDERID rfid, DWORD dwFlags, HANDLE hToken,
                                        LPWSTR pszPath, DWORD cchPath);
EXTERN_C HRESULT WINAPI SHGetFolderTypeFromCanonicalName(PCWSTR pszCanonicalName, FOLDERTYPEID *pftid);

static const GUID FOLDERTYPEID_ShellInvalid =
    { 0x57807898, 0x8c4f, 0x4462, { 0xbb, 0x63, 0x71, 0x04, 0x23, 0x80, 0xb1, 0x09 } };
static const GUID FOLDERTYPEID_ShellAccountPictures =
    { 0xdb2a5d8f, 0x06e6, 0x4007, { 0xab, 0xa6, 0xaf, 0x87, 0x7d, 0x52, 0x6e, 0xa6 } };

/* The known folder must be the folder itself, not only one of its parents */
#define FOLDERTYPE_MATCH_EXACT  0x2

typedef struct _FOLDERTYPE_KNOWN_ROOT
{
    const KNOWNFOLDERID *pkfid;
    const GUID *pftid;
    DWORD dwFlags;
} FOLDERTYPE_KNOWN_ROOT;

static const FOLDERTYPE_KNOWN_ROOT c_rgKnownRoots[] =
{
    { &FOLDERID_AccountPictures, &FOLDERTYPEID_ShellAccountPictures, FOLDERTYPE_MATCH_EXACT },
    { &FOLDERID_PublicPictures,  &FOLDERTYPEID_Pictures,  0 },
    { &FOLDERID_Pictures,        &FOLDERTYPEID_Pictures,  0 },
    { &FOLDERID_PublicMusic,     &FOLDERTYPEID_Music,     0 },
    { &FOLDERID_Music,           &FOLDERTYPEID_Music,     0 },
    { &FOLDERID_PublicVideos,    &FOLDERTYPEID_Videos,    0 },
    { &FOLDERID_Videos,          &FOLDERTYPEID_Videos,    0 },
    { &FOLDERID_PublicDocuments, &FOLDERTYPEID_Documents, FOLDERTYPE_MATCH_EXACT },
    { &FOLDERID_Documents,       &FOLDERTYPEID_Documents, 0 },
};

static
BOOL
FolderTypeIsSet(
    _In_ const GUID *pftid)
{
    return !IsEqualGUID(*pftid, FOLDERTYPEID_ShellInvalid);
}

/* Reads a canonical folder type name from the bag and maps it */
static
VOID
FolderTypeFromBagName(
    _In_ IPropertyBag *pBag,
    _In_ PCWSTR pszValue,
    _Inout_ GUID *pftid)
{
    WCHAR szName[MAX_PATH];

    szName[0] = UNICODE_NULL;
    SHPropertyBag_ReadStr(pBag, pszValue, szName, _countof(szName));
    if (szName[0])
        SHGetFolderTypeFromCanonicalName(szName, pftid);
}

/* Removable and optical media always open with the generic view */
static
BOOL
FolderTypeOnRemovableMedia(
    _In_ PCWSTR pszPath)
{
    WCHAR szRoot[4];
    INT iDrive = PathGetDriveNumberW(pszPath);
    UINT uType;

    if (iDrive < 0)
        return FALSE;

    PathBuildRootW(szRoot, iDrive);
    uType = GetDriveTypeW(szRoot);
    return uType == DRIVE_REMOVABLE || uType == DRIVE_CDROM;
}

static
VOID
FolderTypeFromDesktopIni(
    _In_ PCWSTR pszPath,
    _Inout_ GUID *pftid)
{
    WCHAR szIni[MAX_PATH];
    WCHAR szName[MAX_PATH];

    if (PathIsRootW(pszPath))
        return;
    if (!PathCombineW(szIni, pszPath, L"desktop.ini"))
        return;

    if (GetPrivateProfileStringW(L"ViewState", L"FolderType", NULL, szName, _countof(szName), szIni))
        SHGetFolderTypeFromCanonicalName(szName, pftid);
}

static
VOID
FolderTypeFromKnownRoots(
    _In_ PCWSTR pszPath,
    _Inout_ GUID *pftid)
{
    WCHAR szRoot[MAX_PATH];
    UINT uMatch;
    SIZE_T i;

    for (i = 0; i < _countof(c_rgKnownRoots); i++)
    {
        if (FAILED(SHGetFolderPathEx(*c_rgKnownRoots[i].pkfid, KF_FLAG_DONT_VERIFY, NULL,
                                     szRoot, _countof(szRoot))))
        {
            continue;
        }

        uMatch = (c_rgKnownRoots[i].dwFlags & FOLDERTYPE_MATCH_EXACT) ? PCP_EQUAL : (PCP_EQUAL | PCP_CHILD);
        if (PathComparePaths(szRoot, pszPath) & uMatch)
        {
            *pftid = *c_rgKnownRoots[i].pftid;
            return;
        }
    }
}

/* Asks the known folder registration covering the path, and caches the answer in the bag */
static
VOID
FolderTypeFromKnownFolder(
    _In_ IPropertyBag *pBag,
    _In_ PCWSTR pszPath,
    _Inout_ GUID *pftid)
{
    CComPtr<IKnownFolderManager> pManager;
    CComPtr<IKnownFolder> pFolder;
    FOLDERTYPEID ftid = FOLDERTYPEID_ShellInvalid;

    if (SUCCEEDED(SHPropertyBag_ReadGUID(pBag, L"KnownFolderDerivedFolderType", &ftid)))
        *pftid = ftid;
    if (FolderTypeIsSet(&ftid))
        return;

    if (FAILED(CoCreateInstance(CLSID_KnownFolderManager, NULL, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARG(IKnownFolderManager, &pManager))))
    {
        return;
    }

    if (FAILED(pManager->FindFolderFromPath(pszPath, FFFP_NEARESTPARENTMATCH, &pFolder)))
        return;

    if (!FolderTypeIsSet(pftid) && SUCCEEDED(pFolder->GetFolderType(&ftid)))
    {
        SHPropertyBag_WriteGUID(pBag, L"KnownFolderDerivedFolderType", &ftid);
        *pftid = ftid;
    }
}

/*************************************************************************
 * GetFolderType [SHELL32.@]
 *
 * Windows.Storage export on Windows 11. Order: saved view state, network and
 * removable media, desktop.ini, sniffed type, known folder roots, known folder
 * registrations.
 */
EXTERN_C
FOLDERTYPEID
WINAPI
GetFolderType(
    _In_opt_ IUnknown *punkFolder,
    _In_z_ PCWSTR pszPath,
    _In_ PCIDLIST_ABSOLUTE pidl)
{
    CComPtr<IPropertyBag> pBag;
    FOLDERTYPEID ftid = FOLDERTYPEID_ShellInvalid;

    UNREFERENCED_PARAMETER(punkFolder);

    SHGetViewStatePropertyBag(pidl, L"Shell", SHGVSPB_FOLDER, IID_PPV_ARG(IPropertyBag, &pBag));

    if (pBag)
        FolderTypeFromBagName(pBag, L"FolderType", &ftid);

    /* No offline files support: a network folder is never available offline */
    if (!FolderTypeIsSet(&ftid) && PathIsNetworkPathW(pszPath))
        ftid = FOLDERTYPEID_Generic;

    if (!FolderTypeIsSet(&ftid) && FolderTypeOnRemovableMedia(pszPath))
        ftid = FOLDERTYPEID_Generic;

    if (!FolderTypeIsSet(&ftid))
        FolderTypeFromDesktopIni(pszPath, &ftid);

    if (!FolderTypeIsSet(&ftid) && pBag)
        FolderTypeFromBagName(pBag, L"SniffedFolderType", &ftid);

    if (!FolderTypeIsSet(&ftid))
        FolderTypeFromKnownRoots(pszPath, &ftid);

    if (pBag)
        FolderTypeFromKnownFolder(pBag, pszPath, &ftid);

    if (!FolderTypeIsSet(&ftid))
        ftid = FOLDERTYPEID_Generic;

    return ftid;
}

/* Perceived types that make a folder one of the media types, tried in this order */
static const struct
{
    PERCEIVED Perceived;
    const GUID *pftid;
} c_rgSniffTypes[] =
{
    { PERCEIVED_TYPE_DOCUMENT, &FOLDERTYPEID_Documents },
    { PERCEIVED_TYPE_AUDIO,    &FOLDERTYPEID_Music },
    { PERCEIVED_TYPE_IMAGE,    &FOLDERTYPEID_Pictures },
    { PERCEIVED_TYPE_VIDEO,    &FOLDERTYPEID_Videos },
};

/* Only this many items are looked at */
#define FOLDERTYPE_SNIFF_ITEMS  100

static
PERCEIVED
FolderTypeItemPerceived(
    _In_ IShellFolder *psf,
    _In_ PCUITEMID_CHILD pidl)
{
    WCHAR szName[MAX_PATH];
    PERCEIVED Perceived = PERCEIVED_TYPE_UNSPECIFIED;
    INT Flags = 0;

    if (FAILED(DisplayNameOfW(psf, pidl, SHGDN_INFOLDER | SHGDN_FORPARSING, szName, _countof(szName))))
        return PERCEIVED_TYPE_UNSPECIFIED;
    if (FAILED(AssocGetPerceivedType(PathFindExtensionW(szName), &Perceived, &Flags, NULL)))
        return PERCEIVED_TYPE_UNSPECIFIED;
    return Perceived;
}

/*
 * Picks a folder type from the items a view lists. A media type wins when at
 * least three in five of the sampled items have it; folders count toward the
 * sample but never toward a type.
 */
EXTERN_C
FOLDERTYPEID
FolderTypeFromItems(
    _In_ IShellFolder *psf,
    _In_ HDPA hdpaItems)
{
    UINT rgCounts[_countof(c_rgSniffTypes)] = { 0 };
    INT cItems = DPA_GetPtrCount(hdpaItems);
    UINT cSampled = 0, iType, cNeeded;
    INT iItem;

    for (iItem = 0; iItem < cItems && cSampled < FOLDERTYPE_SNIFF_ITEMS; iItem++)
    {
        PCUITEMID_CHILD pidl = (PCUITEMID_CHILD)DPA_FastGetPtr(hdpaItems, iItem);
        SFGAOF Attributes = SFGAO_FOLDER;
        PERCEIVED Perceived;

        if (!pidl)
            continue;

        cSampled++;
        if (SUCCEEDED(psf->GetAttributesOf(1, &pidl, &Attributes)) && (Attributes & SFGAO_FOLDER))
            continue;

        Perceived = FolderTypeItemPerceived(psf, pidl);
        for (iType = 0; iType < _countof(c_rgSniffTypes); iType++)
        {
            if (c_rgSniffTypes[iType].Perceived == Perceived)
            {
                rgCounts[iType]++;
                break;
            }
        }
    }

    if (!cSampled)
        return FOLDERTYPEID_Generic;

    cNeeded = MulDiv(cSampled, 3, 5);
    for (iType = 0; iType < _countof(c_rgSniffTypes); iType++)
    {
        if (rgCounts[iType] >= cNeeded)
            return *c_rgSniffTypes[iType].pftid;
    }
    return FOLDERTYPEID_Generic;
}

/* Remembers a sniffed type by canonical name so GetFolderType finds it next time */
EXTERN_C
VOID
FolderTypeCommitSniffed(
    _In_ PCIDLIST_ABSOLUTE pidlFolder,
    _In_ REFFOLDERTYPEID ftid)
{
    CComPtr<IPropertyBag> spBag;
    CComPtr<IFolderTypeDescription> spType;
    PWSTR pszName = NULL;

    if (!FolderTypeIsSet(&ftid))
        return;
    if (FAILED(SHGetViewStatePropertyBag(pidlFolder, L"Shell", SHGVSPB_FOLDER, IID_PPV_ARG(IPropertyBag, &spBag))))
        return;
    if (FAILED(SHGetFolderTypeDescription(ftid, IID_PPV_ARG(IFolderTypeDescription, &spType))))
        return;
    if (SUCCEEDED(spType->GetCanonicalName(&pszName)))
    {
        PSPropertyBag_WriteStr(spBag, L"SniffedFolderType", pszName);
        CoTaskMemFree(pszName);
    }
}
