/*
 * Provides default file shell extension
 *
 * Copyright 2005 Johannes Anderwald
 * Copyright 2012 Rafal Harabien
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

#include "precomp.h"
#include "assocchoice.h"
#include "orbitprop.h"
#include "orbitdialog.h"
#include "orbitfile.h"

#define NTOS_MODE_USER
#include <ndk/iofuncs.h>
#include <ndk/obfuncs.h>

WINE_DEFAULT_DEBUG_CHANNEL(shell);

EXTERN_C BOOL PathIsExeW(LPCWSTR lpszPath);

static BOOL SH32_GetFileFindData(PCWSTR pszPath, WIN32_FIND_DATAW *pWFD)
{
    HANDLE hFind = FindFirstFileW(pszPath, pWFD);
    return hFind != INVALID_HANDLE_VALUE ? FindClose(hFind) : FALSE;
}

BOOL GetPhysicalFileSize(LPCWSTR pszPath, PULARGE_INTEGER Size)
{
    HANDLE hFile = CreateFileW(pszPath, FILE_READ_ATTRIBUTES, FILE_SHARE_READ |
                               FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                               FILE_FLAG_OPEN_NO_RECALL, NULL);
    if (hFile == INVALID_HANDLE_VALUE)
    {
        ERR("Failed to open file for GetPhysicalFileSize\n");
        return FALSE;
    }

    IO_STATUS_BLOCK IoStatusBlock;
    FILE_STANDARD_INFORMATION FileInfo;
    NTSTATUS Status = NtQueryInformationFile(hFile, &IoStatusBlock, &FileInfo,
                                             sizeof(FileInfo), FileStandardInformation);
    if (NT_SUCCESS(Status))
    {
        Size->QuadPart = FileInfo.AllocationSize.QuadPart;
    }
    else
    {
        ERR("NtQueryInformationFile failed for %S (Status: %08lX)\n", pszPath, Status);
    }
    CloseHandle(hFile);
    return NT_SUCCESS(Status);
}

static UINT
GetFileStats(HANDLE hFile, PULARGE_INTEGER pVirtSize, PULARGE_INTEGER pPhysSize)
{
    NTSTATUS Status;
    IO_STATUS_BLOCK IoStatusBlock;
    FILE_BASIC_INFORMATION BasicInfo;
    Status = NtQueryInformationFile(hFile, &IoStatusBlock, &BasicInfo, sizeof(BasicInfo), FileBasicInformation);
    if (!NT_SUCCESS(Status))
        return INVALID_FILE_ATTRIBUTES;

    if ((pVirtSize || pPhysSize) && !(BasicInfo.FileAttributes & FILE_ATTRIBUTE_DIRECTORY))
    {
        FILE_STANDARD_INFORMATION FileInfo;
        Status = NtQueryInformationFile(hFile, &IoStatusBlock, &FileInfo,
                                        sizeof(FileInfo), FileStandardInformation);
        if (!NT_SUCCESS(Status))
            return INVALID_FILE_ATTRIBUTES;
        if (pVirtSize)
            pVirtSize->QuadPart = FileInfo.EndOfFile.QuadPart;
        if (pPhysSize)
            pPhysSize->QuadPart = FileInfo.AllocationSize.QuadPart;
    }
    return BasicInfo.FileAttributes;
}

static UINT
GetFileStats(PCWSTR pszPath, PULARGE_INTEGER pVirtSize, PULARGE_INTEGER pPhysSize)
{
    HANDLE hFile = CreateFileW(pszPath, FILE_READ_ATTRIBUTES, FILE_SHARE_READ |
                               FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                               FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_NO_RECALL | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (hFile != INVALID_HANDLE_VALUE)
    {
        UINT Attrib = GetFileStats(hFile, pVirtSize, pPhysSize);
        CloseHandle(hFile);
        return Attrib;
    }

    WIN32_FIND_DATAW Data;
    if (!SH32_GetFileFindData(pszPath, &Data))
        return INVALID_FILE_ATTRIBUTES;
    if (pVirtSize)
    {
        pVirtSize->u.LowPart = Data.nFileSizeLow;
        pVirtSize->u.HighPart = Data.nFileSizeHigh;
    }
    if (pPhysSize)
    {
        pPhysSize->u.LowPart = Data.nFileSizeLow;
        pPhysSize->u.HighPart = Data.nFileSizeHigh;
        // TODO: Should we round up to cluster size?
    }
    return Data.dwFileAttributes;
}

BOOL CFileVersionInfo::Load(LPCWSTR pwszPath)
{
    ULONG cbInfo = GetFileVersionInfoSizeW(pwszPath, NULL);
    if (!cbInfo)
    {
        WARN("GetFileVersionInfoSize %ls failed\n", pwszPath);
        return FALSE;
    }

    m_pInfo = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, cbInfo);
    if (!m_pInfo)
    {
        ERR("HeapAlloc failed bytes %x\n", cbInfo);
        return FALSE;
    }

    if (!GetFileVersionInfoW(pwszPath, 0, cbInfo, m_pInfo))
    {
        ERR("GetFileVersionInfoW failed\n");
        return FALSE;
    }

    LPLANGANDCODEPAGE lpLangCode;
    UINT cBytes;
    if (!VerQueryValueW(m_pInfo, L"\\VarFileInfo\\Translation", (LPVOID *)&lpLangCode, &cBytes) || cBytes < sizeof(LANGANDCODEPAGE))
    {
        ERR("VerQueryValueW failed\n");
        return FALSE;
    }

    /* FIXME: find language from current locale / if not available,
     * default to english
     * for now default to first available language
     */
    m_wLang = lpLangCode->wLang;
    m_wCode = lpLangCode->wCode;
    TRACE("Lang %hx Code %hu\n", m_wLang, m_wCode);

    return TRUE;
}

LPCWSTR CFileVersionInfo::GetString(LPCWSTR pwszName)
{
    if (!m_pInfo)
        return NULL;

    WCHAR wszBuf[256];
    _swprintf(wszBuf, L"\\StringFileInfo\\%04x%04x\\%s", m_wLang, m_wCode, pwszName);

    /* Query string in version block */
    LPCWSTR pwszResult = NULL;
    UINT cBytes = 0;
    if (!VerQueryValueW(m_pInfo, wszBuf, (LPVOID *)&pwszResult, &cBytes))
        pwszResult = NULL;

    if (!pwszResult)
    {
        /* Try US English */
        _swprintf(wszBuf, L"\\StringFileInfo\\%04x%04x\\%s", MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US), 1252, pwszName);
        if (!VerQueryValueW(m_pInfo, wszBuf, (LPVOID *)&pwszResult, &cBytes))
            pwszResult = NULL;
    }

    if (!pwszResult)
        TRACE("No version value for %ls\n", pwszName);
    else
        TRACE("%ls: %ls\n", pwszName, pwszResult);

    return pwszResult;
}

VS_FIXEDFILEINFO *CFileVersionInfo::GetFixedInfo()
{
    if (!m_pInfo)
        return NULL;

    VS_FIXEDFILEINFO *pInfo;
    UINT cBytes;
    if (!VerQueryValueW(m_pInfo, L"\\", (PVOID*)&pInfo, &cBytes))
        return NULL;
    return pInfo;
}

LPCWSTR CFileVersionInfo::GetLangName()
{
    if (!m_pInfo)
        return NULL;

    if (!m_wszLang[0])
    {
        if (!VerLanguageNameW(m_wLang, m_wszLang, _countof(m_wszLang)))
            ERR("VerLanguageNameW failed\n");
    }

    return m_wszLang;
}

UINT
SH_FormatInteger(LONGLONG Num, LPWSTR pwszResult, UINT cchResultMax)
{
    // Print the number in uniform mode
    WCHAR wszNumber[24];
    _swprintf(wszNumber, L"%I64u", Num);

    // Get system strings for decimal and thousand separators.
    WCHAR wszDecimalSep[8], wszThousandSep[8];
    GetLocaleInfoW(LOCALE_USER_DEFAULT, LOCALE_SDECIMAL, wszDecimalSep, _countof(wszDecimalSep));
    GetLocaleInfoW(LOCALE_USER_DEFAULT, LOCALE_STHOUSAND, wszThousandSep, _countof(wszThousandSep));

    // Initialize format for printing the number in bytes
    NUMBERFMTW nf;
    ZeroMemory(&nf, sizeof(nf));
    nf.lpDecimalSep = wszDecimalSep;
    nf.lpThousandSep = wszThousandSep;

    // Get system string for groups separator
    WCHAR wszGrouping[12];
    INT cchGrouping = GetLocaleInfoW(LOCALE_USER_DEFAULT,
                                     LOCALE_SGROUPING,
                                     wszGrouping,
                                     _countof(wszGrouping));

    // Convert grouping specs from string to integer
    for (INT i = 0; i < cchGrouping; i++)
    {
        WCHAR wch = wszGrouping[i];

        if (wch >= L'0' && wch <= L'9')
            nf.Grouping = nf.Grouping * 10 + (wch - L'0');
        else if (wch != L';')
            break;
    }

    if ((nf.Grouping % 10) == 0)
        nf.Grouping /= 10;
    else
        nf.Grouping *= 10;

    // Format the number
    INT cchResult = GetNumberFormatW(LOCALE_USER_DEFAULT,
                                    0,
                                    wszNumber,
                                    &nf,
                                    pwszResult,
                                    cchResultMax);

    if (!cchResult)
        return 0;

    // GetNumberFormatW returns number of characters including UNICODE_NULL
    return cchResult - 1;
}

UINT
SH_FormatByteSize(LONGLONG cbSize, LPWSTR pwszResult, UINT cchResultMax)
{
    /* Write formated bytes count */
    INT cchWritten = SH_FormatInteger(cbSize, pwszResult, cchResultMax);
    if (!cchWritten)
        return 0;

    /* Copy " bytes" to buffer */
    LPWSTR pwszEnd = pwszResult + cchWritten;
    size_t cchRemaining = cchResultMax - cchWritten;
    StringCchCopyExW(pwszEnd, cchRemaining, L" ", &pwszEnd, &cchRemaining, 0);
    cchWritten = LoadStringW(shell32_hInstance, IDS_BYTES_FORMAT, pwszEnd, cchRemaining);
    cchRemaining -= cchWritten;

    return cchResultMax - cchRemaining;
}

/*************************************************************************
 *
 * SH_FormatFileSizeWithBytes
 *
 * Format a size in bytes to string.
 *
 * lpQwSize = Pointer to 64bit large integer to format
 * pszBuf   = Buffer to fill with output string
 * cchBuf   = size of pszBuf in characters
 *
 */

LPWSTR
SH_FormatFileSizeWithBytes(const PULARGE_INTEGER lpQwSize, LPWSTR pwszResult, UINT cchResultMax)
{
    /* Format bytes in KBs, MBs etc */
    if (StrFormatByteSizeW(lpQwSize->QuadPart, pwszResult, cchResultMax) == NULL)
        return NULL;

    /* If there is less bytes than 1KB, we have nothing to do */
    if (lpQwSize->QuadPart < 1024)
        return pwszResult;

    /* Concatenate " (" */
    UINT cchWritten = wcslen(pwszResult);
    LPWSTR pwszEnd = pwszResult + cchWritten;
    size_t cchRemaining = cchResultMax - cchWritten;
    StringCchCopyExW(pwszEnd, cchRemaining, L" (", &pwszEnd, &cchRemaining, 0);

    /* Write formated bytes count */
    cchWritten = SH_FormatByteSize(lpQwSize->QuadPart, pwszEnd, cchRemaining);
    pwszEnd += cchWritten;
    cchRemaining -= cchWritten;

    /* Copy ")" to the buffer */
    StringCchCopyW(pwszEnd, cchRemaining, L")");

    return pwszResult;
}

VOID
CFileDefExt::InitOpensWithField(HWND hwndDlg)
{
    WCHAR wszBuf[MAX_PATH] = L"";
    WCHAR wszPath[MAX_PATH] = L"";
    DWORD dwSize = sizeof(wszBuf);
    BOOL bUnknownApp = TRUE;
    LPCWSTR pwszExt = PathFindExtensionW(m_wszPath);

    HWND icon = GetDlgItem(hwndDlg, 14025);
    HICON previous = (HICON)SendMessageW(icon, STM_SETICON, 0, 0);
    if (previous)
        DestroyIcon(previous);
    ShowWindow(icon, SW_HIDE);

    if (SH32_GetUserChoice(pwszExt, FALSE, wszBuf, _countof(wszBuf)) ||
        RegGetValueW(HKEY_CLASSES_ROOT, pwszExt, L"", RRF_RT_REG_SZ, NULL, wszBuf, &dwSize) == ERROR_SUCCESS)
    {
        if (FAILED(StringCbCatW(wszBuf, sizeof(wszBuf), L"\\shell\\open\\command")))
            return;
        dwSize = sizeof(wszPath);
        // FIXME: Use HCR_GetDefaultVerbW to find the default verb
        if (RegGetValueW(HKEY_CLASSES_ROOT, wszBuf, L"", RRF_RT_REG_SZ, NULL, wszPath, &dwSize) == ERROR_SUCCESS)
        {
            /* Get path from command line */
            ExpandEnvironmentStringsW(wszPath, wszBuf, _countof(wszBuf));
            if (SHELL32_GetDllFromRundll32CommandLine(wszBuf, wszBuf, _countof(wszBuf)) != S_OK)
            {
                PathRemoveArgs(wszBuf);
                PathUnquoteSpacesW(wszBuf);
            }
            PathSearchAndQualify(wszBuf, wszPath, _countof(wszPath));

            HICON hIcon;
            if (ExtractIconExW(wszPath, 0, NULL, &hIcon, 1))
            {
                HWND hIconCtrl = GetDlgItem(hwndDlg, 14025);
                HWND hDescrCtrl = GetDlgItem(hwndDlg, 14007);
                ShowWindow(hIconCtrl, SW_SHOW);
                RECT rcIcon, rcDescr;
                GetWindowRect(hIconCtrl, &rcIcon);

                rcIcon.right = rcIcon.left + GetSystemMetrics(SM_CXSMICON);
                rcIcon.bottom = rcIcon.top + GetSystemMetrics(SM_CYSMICON);

                MapWindowPoints(NULL, hwndDlg, (LPPOINT)&rcIcon, 2);
                GetWindowRect(hDescrCtrl, &rcDescr);
                MapWindowPoints(NULL, hwndDlg, (LPPOINT)&rcDescr, 2);
                INT cxOffset = rcIcon.right + 2 - rcDescr.left;
                SetWindowPos(hDescrCtrl, NULL,
                             rcDescr.left + cxOffset, rcDescr.top,
                             rcDescr.right - rcDescr.left - cxOffset, rcDescr.bottom - rcDescr.top,
                             SWP_NOZORDER);
                HICON old = (HICON)SendMessageW(hIconCtrl, STM_SETICON, (WPARAM)hIcon, 0);
                if (old)
                    DestroyIcon(old);
            } else
                ERR("Failed to extract icon\n");

            if (PathFileExistsW(wszPath))
            {
                bUnknownApp = FALSE;
                /* Get file description */
                CFileVersionInfo VerInfo;
                VerInfo.Load(wszPath);
                LPCWSTR pwszDescr = VerInfo.GetString(L"FileDescription");
                if (pwszDescr)
                    SetDlgItemTextW(hwndDlg, 14007, pwszDescr);
                else
                {
                    /* File has no description - display filename */
                    LPWSTR pwszFilename = PathFindFileNameW(wszPath);
                    PathRemoveExtension(pwszFilename);
                    pwszFilename[0] = towupper(pwszFilename[0]);
                    SetDlgItemTextW(hwndDlg, 14007, pwszFilename);
                }
            }
            else
                bUnknownApp = TRUE;
        } else
            WARN("RegGetValueW %ls failed\n", wszBuf);
    } else
        WARN("RegGetValueW %ls failed\n", pwszExt);

    if (bUnknownApp)
    {
        /* Unknown application */
        LoadStringW(shell32_hInstance, IDS_UNKNOWN_APP, wszBuf, _countof(wszBuf));
        SetDlgItemTextW(hwndDlg, 14007, wszBuf);
    }
}

/*************************************************************************
 *
 * SH_FileGeneralFileType [Internal]
 *
 * retrieves file extension description from registry and sets it in dialog
 *
 * TODO: retrieve file extension default icon and load it
 *       find executable name from registry, retrieve description from executable
 */

BOOL
CFileDefExt::InitFileType(HWND hwndDlg)
{
    TRACE("path %s\n", debugstr_w(m_wszPath));

    HWND hDlgCtrl = GetDlgItem(hwndDlg, 14005);
    if (hDlgCtrl == NULL)
        return FALSE;

    /* Get file information */
    SHFILEINFOW fi;
    if (!SHGetFileInfoW(m_wszPath, 0, &fi, sizeof(fi), SHGFI_TYPENAME|SHGFI_ICON))
    {
        ERR("SHGetFileInfoW failed for %ls (%lu)\n", m_wszPath, GetLastError());
        fi.szTypeName[0] = L'\0';
        fi.hIcon = NULL;
    }

    LPCWSTR pwszExt = PathFindExtensionW(m_wszPath);
    if (!m_bDir && pwszExt[0])
    {
        WCHAR wszBuf[256];

        if (!fi.szTypeName[0])
        {
            /* The file type is unknown, so default to string "FileExtension File" */
            size_t cchRemaining = 0;
            LPWSTR pwszEnd = NULL;

            StringCchPrintfExW(wszBuf, _countof(wszBuf), &pwszEnd, &cchRemaining, 0, L"%s ", pwszExt + 1);
            SendMessageW(hDlgCtrl, WM_GETTEXT, (WPARAM)cchRemaining, (LPARAM)pwszEnd);

            SendMessageW(hDlgCtrl, WM_SETTEXT, (WPARAM)NULL, (LPARAM)wszBuf);
        }
        else
        {
            /* Update file type */
            StringCbPrintfW(wszBuf, sizeof(wszBuf), L"%s (%s)", fi.szTypeName, pwszExt);
            SendMessageW(hDlgCtrl, WM_SETTEXT, (WPARAM)NULL, (LPARAM)wszBuf);
        }
    }

    /* Update file icon */
    if (fi.hIcon)
    {
        HICON old = (HICON)SendDlgItemMessageW(hwndDlg, 14000, STM_SETICON, (WPARAM)fi.hIcon, 0);
        if (old)
            DestroyIcon(old);
    }
    else
        ERR("No icon %ls\n", m_wszPath);

    return TRUE;
}

/*************************************************************************
 *
 * CFileDefExt::InitFilePath [Internal]
 *
 * sets file path string and filename string
 *
 */

BOOL
CFileDefExt::InitFilePath(HWND hwndDlg)
{
    /* Find the filename */
    WCHAR *pwszFilename = PathFindFileNameW(m_wszPath);

    if (pwszFilename > m_wszPath)
    {
        /* Location field */
        WCHAR wszLocation[MAX_PATH];
        StringCchCopyNW(wszLocation, _countof(wszLocation), m_wszPath, pwszFilename - m_wszPath);
        PathRemoveBackslashW(wszLocation);

        SetDlgItemTextW(hwndDlg, 14009, wszLocation);
    }

    /* Filename field */
    SendDlgItemMessageW(hwndDlg, 14001, EM_SETLIMITTEXT,
                        _countof(m_wszPath) - (pwszFilename - m_wszPath) - 1, 0);
    SetDlgItemTextW(hwndDlg, 14001, pwszFilename);
    SendDlgItemMessageW(hwndDlg, 14001, EM_SETMODIFY, FALSE, 0);

    return TRUE;
}

/*************************************************************************
 *
 * CFileDefExt::GetFileTimeString [Internal]
 *
 * formats a given LPFILETIME struct into readable user format
 */

BOOL
CFileDefExt::GetFileTimeString(LPFILETIME lpFileTime, LPWSTR pwszResult, UINT cchResult)
{
    FILETIME ft;
    SYSTEMTIME st;

    if (!FileTimeToLocalFileTime(lpFileTime, &ft) || !FileTimeToSystemTime(&ft, &st))
        return FALSE;

    size_t cchRemaining = cchResult;
    LPWSTR pwszEnd = pwszResult;
    int cchWritten = GetDateFormatW(LOCALE_USER_DEFAULT, DATE_LONGDATE, &st, NULL, pwszEnd, cchRemaining);
    if (cchWritten)
        --cchWritten; // GetDateFormatW returns count with terminating zero
    else
        ERR("GetDateFormatW failed\n");
    cchRemaining -= cchWritten;
    pwszEnd += cchWritten;

    StringCchCopyExW(pwszEnd, cchRemaining, L", ", &pwszEnd, &cchRemaining, 0);

    cchWritten = GetTimeFormatW(LOCALE_USER_DEFAULT, 0, &st, NULL, pwszEnd, cchRemaining);
    if (cchWritten)
        --cchWritten; // GetTimeFormatW returns count with terminating zero
    else
        ERR("GetTimeFormatW failed\n");
    TRACE("result %s\n", debugstr_w(pwszResult));
    return TRUE;
}

/*************************************************************************
 *
 * CFileDefExt::InitFileAttr [Internal]
 *
 * retrieves file information from file and sets in dialog
 *
 */

BOOL
CFileDefExt::InitFileAttr(HWND hwndDlg)
{
    BOOL Success;
    WIN32_FIND_DATAW FileInfo; // WIN32_FILE_ATTRIBUTE_DATA
    WCHAR wszBuf[MAX_PATH];

    TRACE("InitFileAttr %ls\n", m_wszPath);

    /*
     * There are situations where GetFileAttributes(Ex) can fail even if the
     * specified path represents a file. This happens when e.g. the file is a
     * locked system file, such as C:\pagefile.sys . In this case, the function
     * returns INVALID_FILE_ATTRIBUTES and GetLastError returns ERROR_SHARING_VIOLATION.
     * (this would allow us to distinguish between this failure and a failure
     * due to the fact that the path actually refers to a directory).
     *
     * Because we really want to retrieve the file attributes/size/date&time,
     * we do the following trick:
     * - First we call GetFileAttributesEx. If it succeeds we know we have
     *   a file or a directory, and we have retrieved its attributes.
     * - If GetFileAttributesEx fails, we call FindFirstFile on the full path.
     *   While we could have called FindFirstFile at first and skip GetFileAttributesEx
     *   altogether, we do it after GetFileAttributesEx because it performs more
     *   work to retrieve the file attributes. However it actually works even
     *   for locked system files.
     * - If FindFirstFile succeeds we have retrieved its attributes.
     * - Otherwise (FindFirstFile has failed), we do not retrieve anything.
     *
     * The following code also relies on the fact that the first 6 members
     * of WIN32_FIND_DATA are *exactly* the same as the WIN32_FILE_ATTRIBUTE_DATA
     * structure. Therefore it is safe to use a single WIN32_FIND_DATA
     * structure for both the GetFileAttributesEx and FindFirstFile calls.
     */

    Success = GetFileAttributesExW(m_wszPath, GetFileExInfoStandard,
                                   (LPWIN32_FILE_ATTRIBUTE_DATA)&FileInfo);
    if (Success || (Success = SH32_GetFileFindData(m_wszPath, &FileInfo)) != FALSE)
    {
        /* Update attribute checkboxes */
        if (FileInfo.dwFileAttributes & FILE_ATTRIBUTE_READONLY)
            SendDlgItemMessage(hwndDlg, 14021, BM_SETCHECK, BST_CHECKED, 0);
        if (FileInfo.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN)
            SendDlgItemMessage(hwndDlg, 14022, BM_SETCHECK, BST_CHECKED, 0);
        if (FileInfo.dwFileAttributes & FILE_ATTRIBUTE_ARCHIVE)
            SendDlgItemMessage(hwndDlg, 14023, BM_SETCHECK, BST_CHECKED, 0);

        /* Update creation time */
        if (GetFileTimeString(&FileInfo.ftCreationTime, wszBuf, _countof(wszBuf)))
            SetDlgItemTextW(hwndDlg, 14015, wszBuf);

        /* For files display last access and last write time */
        if (!m_bDir)
        {
            if (GetFileTimeString(&FileInfo.ftLastAccessTime, wszBuf, _countof(wszBuf)))
                SetDlgItemTextW(hwndDlg, 14019, wszBuf);
            else if (m_Orbit)
            {
                LoadStringW(shell32_hInstance, IDS_PROP_UNAVAILABLE, wszBuf, _countof(wszBuf));
                SetDlgItemTextW(hwndDlg, 14019, wszBuf);
            }

            if (GetFileTimeString(&FileInfo.ftLastWriteTime, wszBuf, _countof(wszBuf)))
                SetDlgItemTextW(hwndDlg, 14017, wszBuf);

            /* Update size of file */
            ULARGE_INTEGER FileSize;
            FileSize.u.LowPart = FileInfo.nFileSizeLow;
            FileSize.u.HighPart = FileInfo.nFileSizeHigh;
            if (SH_FormatFileSizeWithBytes(&FileSize, wszBuf, _countof(wszBuf)))
            {
                SetDlgItemTextW(hwndDlg, 14011, wszBuf);

                // Compute file on disk. If fails, use logical size
                if (GetPhysicalFileSize(m_wszPath, &FileSize))
                    SH_FormatFileSizeWithBytes(&FileSize, wszBuf, _countof(wszBuf));
                else
                    ERR("Unreliable size on disk\n");

                SetDlgItemTextW(hwndDlg, 14012, wszBuf);
            }
        }
    }

    if (m_bDir)
    {
        // For directories, files have to be counted
        StringCchCopyW(m_ScanRoot, _countof(m_ScanRoot), m_wszPath);
        m_hWndDirStatsDlg = hwndDlg;
        AddRef();
        if (!SHCreateThread(_CountFolderAndFilesThreadProc, this, 0, NULL))
        {
            ShowWindow(GetDlgItem(hwndDlg, IDC_PROP_PARTIAL), SW_SHOW);
            Release();
        }
    }

    /* Hide Advanced button. TODO: Implement advanced dialog and enable this button if filesystem supports compression or encryption */
    ShowWindow(GetDlgItem(hwndDlg, 14028), SW_HIDE);

    return TRUE;
}

/*************************************************************************
 *
 * CFileDefExt::InitGeneralPage [Internal]
 *
 * sets all file general properties in dialog
 */

BOOL
CFileDefExt::InitGeneralPage(HWND hwndDlg)
{
    /* Set general text properties filename filelocation and icon */
    InitFilePath(hwndDlg);

    /* Set file type and icon */
    InitFileType(hwndDlg);

    /* Set open with application */
    if (!m_bDir)
    {
        if (!PathIsExeW(m_wszPath))
            InitOpensWithField(hwndDlg);
        else
        {
            WCHAR wszBuf[MAX_PATH];
            LoadStringW(shell32_hInstance, IDS_EXE_DESCRIPTION, wszBuf, _countof(wszBuf));
            SetDlgItemTextW(hwndDlg, 14006, wszBuf);
            ShowWindow(GetDlgItem(hwndDlg, 14024), SW_HIDE);

            /* hidden button 14024 allows to draw edit 14007 larger than defined in resources , we use edit 14009 as idol */
            RECT rectIdol, rectToAdjust;
            GetClientRect(GetDlgItem(hwndDlg, 14009), &rectIdol);
            GetClientRect(GetDlgItem(hwndDlg, 14007), &rectToAdjust);
            SetWindowPos(GetDlgItem(hwndDlg, 14007), HWND_TOP, 0, 0,
                rectIdol.right-rectIdol.left /* make it as wide as its idol */,
                rectToAdjust.bottom-rectToAdjust.top /* but keep its current height */,
                SWP_NOMOVE | SWP_NOZORDER );

            LPCWSTR pwszDescr = m_VerInfo.GetString(L"FileDescription");
            if (pwszDescr)
                SetDlgItemTextW(hwndDlg, 14007, pwszDescr);
            else
            {
                StringCbCopyW(wszBuf, sizeof(wszBuf), PathFindFileNameW(m_wszPath));
                PathRemoveExtension(wszBuf);
                SetDlgItemTextW(hwndDlg, 14007, wszBuf);
            }
        }
    }

    /* Set file created/modfied/accessed time, size and attributes */
    InitFileAttr(hwndDlg);

    return TRUE;
}

static const DWORD s_Attributes[] =
{
    FILE_ATTRIBUTE_READONLY, FILE_ATTRIBUTE_HIDDEN, FILE_ATTRIBUTE_ARCHIVE
};

static
BOOL
SelectionPath(
    _In_ PCIDLIST_ABSOLUTE Parent,
    _In_ PCUIDLIST_RELATIVE Child,
    _Out_writes_(MAX_PATH) PWSTR Path)
{
    PIDLIST_ABSOLUTE pidl = ILCombine(Parent, Child);
    if (!pidl)
        return FALSE;
    BOOL success = SHGetPathFromIDListW(pidl, Path);
    ILFree(pidl);
    return success;
}

static
INT_PTR
CALLBACK
ScopeProc(
    _In_ HWND Dialog,
    _In_ UINT Message,
    _In_ WPARAM Param,
    _In_ LPARAM Data)
{
    if (Message == WM_INITDIALOG)
    {
        OrbitDialog::Attach(Dialog);
        CheckRadioButton(Dialog, IDC_PROP_ONLY, IDC_PROP_TREE, IDC_PROP_ONLY);
        return TRUE;
    }
    if (Message == WM_COMMAND && LOWORD(Param) == IDOK)
    {
        EndDialog(Dialog, IsDlgButtonChecked(Dialog, IDC_PROP_TREE) ? IDC_PROP_TREE : IDC_PROP_ONLY);
        return TRUE;
    }
    if (Message == WM_COMMAND && LOWORD(Param) == IDCANCEL)
    {
        EndDialog(Dialog, IDCANCEL);
        return TRUE;
    }
    return FALSE;
}

class AttributeChange
{
    DWORD m_Mask;
    DWORD m_Value;
    BOOL m_Recurse;
    CComPtr<IProgressDialog> m_Progress;
    DWORD m_LastTick = 0;

public:
    WCHAR FailedPath[MAX_PATH] = {};

    AttributeChange(
        _In_ HWND Page,
        _In_ DWORD Mask,
        _In_ DWORD Value,
        _In_ BOOL Recurse,
        _In_ UINT Count) :
        m_Mask(Mask),
        m_Value(Value & Mask),
        m_Recurse(Recurse)
    {
        if ((Recurse || Count > 32) &&
            SUCCEEDED(m_Progress.CoCreateInstance(CLSID_ProgressDialog, IID_IProgressDialog,
                                                  NULL, CLSCTX_INPROC_SERVER)))
        {
            WCHAR title[100];
            LoadStringW(shell32_hInstance, IDS_PROP_APPLYING, title, _countof(title));
            m_Progress->SetTitle(title);
            if (FAILED(m_Progress->StartProgressDialog(GetParent(Page), NULL,
                                                       PROGDLG_MODAL | PROGDLG_NOPROGRESSBAR, NULL)))
                m_Progress.Release();
        }
    }

    ~AttributeChange()
    {
        Stop();
    }

    void Stop()
    {
        if (m_Progress)
        {
            m_Progress->StopProgressDialog();
            m_Progress.Release();
        }
    }

    DWORD
    Apply(
        _In_ PCWSTR Path)
    {
        StringCchCopyW(FailedPath, _countof(FailedPath), Path);
        if (m_Progress)
        {
            if (m_Progress->HasUserCancelled())
                return ERROR_CANCELLED;
            DWORD now = GetTickCount();
            if (!m_LastTick || now - m_LastTick > 150)
            {
                m_LastTick = now;
                m_Progress->SetLine(1, Path, TRUE, NULL);
            }
        }

        DWORD old = GetFileAttributesW(Path);
        if (old == INVALID_FILE_ATTRIBUTES)
            return GetLastError();
        DWORD updated = (old & ~m_Mask) | m_Value;
        if (old != updated)
        {
            if (!SetFileAttributesW(Path, updated ? updated : FILE_ATTRIBUTE_NORMAL))
                return GetLastError();
            SHChangeNotify(SHCNE_ATTRIBUTES, SHCNF_PATHW, Path, NULL);
        }
        if (!m_Recurse || !(old & FILE_ATTRIBUTE_DIRECTORY) || (old & FILE_ATTRIBUTE_REPARSE_POINT))
            return ERROR_SUCCESS;

        WCHAR child[MAX_PATH];
        if (!PathCombineW(child, Path, L"*"))
            return ERROR_FILENAME_EXCED_RANGE;
        WIN32_FIND_DATAW file;
        HANDLE find = FindFirstFileW(child, &file);
        if (find == INVALID_HANDLE_VALUE)
        {
            DWORD error = GetLastError();
            return error == ERROR_FILE_NOT_FOUND ? ERROR_SUCCESS : error;
        }

        DWORD error = ERROR_SUCCESS;
        do
        {
            if (PathIsDotOrDotDotW(file.cFileName) || (file.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
                continue;
            if (!PathCombineW(child, Path, file.cFileName))
            {
                StringCchCopyW(FailedPath, _countof(FailedPath), Path);
                error = ERROR_FILENAME_EXCED_RANGE;
                break;
            }
            error = Apply(child);
            if (error)
                break;
        } while (FindNextFileW(find, &file));

        if (!error && GetLastError() != ERROR_NO_MORE_FILES)
        {
            error = GetLastError();
            StringCchCopyW(FailedPath, _countof(FailedPath), Path);
        }
        FindClose(find);
        return error;
    }
};

BOOL
CFileDefExt::ApplyChanges(
    _In_ HWND Page)
{
    DWORD mask = m_ChangedAttributes, flags = 0;
    for (UINT i = 0; i < _countof(s_Attributes); ++i)
    {
        UINT state = IsDlgButtonChecked(Page, 14021 + i);
        if (state == BST_INDETERMINATE)
            mask &= ~s_Attributes[i];
        else if (state == BST_CHECKED)
            flags |= s_Attributes[i];
    }

    BOOL recurse = FALSE;
    if (mask && m_Orbit && (m_bDir || m_HasFolders))
    {
        INT_PTR result = DialogBoxParamW(shell32_hInstance, MAKEINTRESOURCEW(IDD_ORBIT_SCOPE),
                                         Page, ScopeProc, 0);
        if (result != IDC_PROP_ONLY && result != IDC_PROP_TREE)
            return FALSE;
        recurse = result == IDC_PROP_TREE;
    }

    if (!m_bMultifile && SendDlgItemMessageW(Page, 14001, EM_GETMODIFY, 0, 0))
    {
        WCHAR path[MAX_PATH];
        StringCchCopyW(path, _countof(path), m_wszPath);
        PWSTR name = PathFindFileNameW(path);
        int room = (int)_countof(path) - (int)(name - path);
        int length = GetWindowTextLengthW(GetDlgItem(Page, 14001));
        DWORD error = ERROR_SUCCESS;
        if (length >= room)
            error = ERROR_FILENAME_EXCED_RANGE;
        else if (!GetDlgItemTextW(Page, 14001, name, room) || wcspbrk(name, L"\\/:*?\"<>|") ||
                 name[length - 1] == L'.' || name[length - 1] == L' ')
            error = ERROR_INVALID_NAME;

        OrbitTransfer dialog(Page, 1);
        if (!error && lstrcmpW(path, m_wszPath))
        {
            if (!m_bDir && *PathFindExtensionW(m_wszPath) &&
                lstrcmpiW(PathFindExtensionW(m_wszPath), PathFindExtensionW(path)) &&
                !dialog.ConfirmRename(m_wszPath, path))
                return FALSE;

            if (MoveFileW(m_wszPath, path))
            {
                SHChangeNotify(m_bDir ? SHCNE_RENAMEFOLDER : SHCNE_RENAMEITEM,
                               SHCNF_PATHW, m_wszPath, path);
                StringCchCopyW(m_wszPath, _countof(m_wszPath), path);
                WCHAR format[80], title[MAX_PATH + 80];
                LoadStringW(shell32_hInstance, IDS_PROP_TITLE, format, _countof(format));
                StringCchPrintfW(title, _countof(title), format, name);
                SetWindowTextW(GetParent(Page), title);
                PropSheet_QuerySiblings(GetParent(Page), IDD_ORBIT_LINK, (LPARAM)m_wszPath);
            }
            else
                error = GetLastError();
        }
        if (error)
        {
            dialog.Failure(FO_RENAME, error, m_wszPath, FALSE, FALSE);
            return FALSE;
        }
        SendDlgItemMessageW(Page, 14001, EM_SETMODIFY, FALSE, 0);
    }

    UINT count = m_bMultifile ? m_cidl : 1;
    AttributeChange change(Page, mask, flags, recurse, mask ? count : 0);
    for (UINT i = 0; mask && i < count; ++i)
    {
        WCHAR selected[MAX_PATH];
        PCWSTR path = m_wszPath;
        if (m_bMultifile)
        {
            if (!SelectionPath(m_pidlFolder, m_pidls[i], selected))
            {
                change.Stop();
                OrbitProperties::ReportError(Page, ERROR_PATH_NOT_FOUND);
                return FALSE;
            }
            path = selected;
        }
        DWORD error = change.Apply(path);
        if (error)
        {
            change.Stop();
            if (error != ERROR_CANCELLED)
                OrbitProperties::ReportError(Page, error, change.FailedPath);
            return FALSE;
        }
    }
    m_ChangedAttributes = 0;
    return TRUE;
}

void
CFileDefExt::ShowDetails(
    _In_ HWND Page)
{
    using OrbitProperties::AddRow;
    HWND list = GetDlgItem(Page, IDC_PROP_LIST);
    SendMessageW(list, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(list);
    WCHAR buf[MAX_PATH];
    SHFILEINFOW info;
    AddRow(list, IDS_PROP_NAME, PathFindFileNameW(m_wszPath));
    if (SHGetFileInfoW(m_wszPath, 0, &info, sizeof(info), SHGFI_TYPENAME))
        AddRow(list, IDS_PROP_TYPE, info.szTypeName);

    VS_FIXEDFILEINFO *version = m_VerInfo.GetFixedInfo();
    if (version)
    {
        AddRow(list, IDS_PROP_DESCRIPTION, m_VerInfo.GetString(L"FileDescription"));
        StringCchPrintfW(buf, _countof(buf), L"%u.%u.%u.%u",
                         HIWORD(version->dwFileVersionMS), LOWORD(version->dwFileVersionMS),
                         HIWORD(version->dwFileVersionLS), LOWORD(version->dwFileVersionLS));
        AddRow(list, IDS_PROP_FILEVER, buf);
        AddRow(list, IDS_PROP_PRODUCT, m_VerInfo.GetString(L"ProductName"));
        AddRow(list, IDS_PROP_PRODUCTVER, m_VerInfo.GetString(L"ProductVersion"));
        AddRow(list, IDS_PROP_COMPANY, m_VerInfo.GetString(L"CompanyName"));
        AddRow(list, IDS_PROP_COPYRIGHT, m_VerInfo.GetString(L"LegalCopyright"));
        AddRow(list, IDS_PROP_ORIGINAL, m_VerInfo.GetString(L"OriginalFilename"));
        AddRow(list, IDS_PROP_INTERNAL, m_VerInfo.GetString(L"InternalName"));
        AddRow(list, IDS_PROP_COMMENTS, m_VerInfo.GetString(L"Comments"));
        AddRow(list, IDS_PROP_LANGUAGE, m_VerInfo.GetLangName());
    }

    StringCchCopyW(buf, _countof(buf), m_wszPath);
    PathRemoveFileSpecW(buf);
    AddRow(list, IDS_PROP_PATH, buf);
    WIN32_FILE_ATTRIBUTE_DATA data;
    if (GetFileAttributesExW(m_wszPath, GetFileExInfoStandard, &data))
    {
        ULARGE_INTEGER size;
        size.HighPart = data.nFileSizeHigh;
        size.LowPart = data.nFileSizeLow;
        if (!m_bDir && SH_FormatFileSizeWithBytes(&size, buf, _countof(buf)))
            AddRow(list, IDS_PROP_SIZE, buf);
        if (GetFileTimeString(&data.ftCreationTime, buf, _countof(buf)))
            AddRow(list, IDS_PROP_CREATED, buf);
        if (GetFileTimeString(&data.ftLastWriteTime, buf, _countof(buf)))
            AddRow(list, IDS_PROP_CHANGED, buf);
        if (GetFileTimeString(&data.ftLastAccessTime, buf, _countof(buf)))
            AddRow(list, IDS_PROP_ACCESSED, buf);

        static const WCHAR letters[] = L"RHS DA  NTPLCOIE";
        PWSTR next = buf;
        for (UINT i = 0; letters[i]; ++i)
        {
            if (letters[i] != L' ' && (data.dwFileAttributes & (1u << i)))
                *next++ = letters[i];
        }
        *next = UNICODE_NULL;
        AddRow(list, IDS_PROP_ATTRIBUTES, buf);
    }
    SendMessageW(list, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(list, NULL, TRUE);
}

INT_PTR
CALLBACK
CFileDefExt::DetailsPageProc(
    _In_ HWND Page,
    _In_ UINT Message,
    _In_ WPARAM Param,
    _In_ LPARAM Data)
{
    if (Message == WM_INITDIALOG)
    {
        LPCPROPSHEETPAGEW info = (LPCPROPSHEETPAGEW)Data;
        SetWindowLongPtrW(Page, DWLP_USER, info->lParam);
        OrbitProperties::Attach(Page, info);
        OrbitProperties::InitList(GetDlgItem(Page, IDC_PROP_LIST));
        return TRUE;
    }
    if (Message == WM_NOTIFY && ((LPNMHDR)Data)->code == PSN_SETACTIVE)
    {
        CFileDefExt *ext = (CFileDefExt *)GetWindowLongPtrW(Page, DWLP_USER);
        ext->ShowDetails(Page);
    }
    if (Message == WM_COMMAND && LOWORD(Param) == IDC_PROP_COPY)
        OrbitProperties::CopyList(GetDlgItem(Page, IDC_PROP_LIST));
    return FALSE;
}


INT_PTR CALLBACK
CFileDefExt::GeneralPageProc(HWND hwndDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    CFileDefExt *pFileDefExt = reinterpret_cast<CFileDefExt *>(GetWindowLongPtr(hwndDlg, DWLP_USER));
    switch (uMsg)
    {
        case WM_INITDIALOG:
        {
            LPPROPSHEETPAGEW ppsp = (LPPROPSHEETPAGEW)lParam;

            if (ppsp == NULL || !ppsp->lParam)
                break;

            TRACE("WM_INITDIALOG hwnd %p lParam %p ppsplParam %S\n", hwndDlg, lParam, ppsp->lParam);

            pFileDefExt = reinterpret_cast<CFileDefExt *>(ppsp->lParam);
            SetWindowLongPtr(hwndDlg, DWLP_USER, (LONG_PTR)pFileDefExt);
            OrbitProperties::Attach(hwndDlg, ppsp);
            pFileDefExt->InitGeneralPage(hwndDlg);
            break;
        }
        case WM_COMMAND:
            if (LOWORD(wParam) == 14024) /* Opens With - Change */
            {
                OPENASINFO oainfo;
                oainfo.pcszFile = pFileDefExt->m_wszPath;
                oainfo.pcszClass = NULL;
                oainfo.oaifInFlags = OAIF_REGISTER_EXT | OAIF_FORCE_REGISTRATION;
                if (SHOpenWithDialog(hwndDlg, &oainfo) == S_OK)
                    pFileDefExt->InitOpensWithField(hwndDlg);
                break;
            }
            else if (LOWORD(wParam) >= 14021 && LOWORD(wParam) <= 14023 && HIWORD(wParam) == BN_CLICKED)
            {
                pFileDefExt->m_ChangedAttributes |= s_Attributes[LOWORD(wParam) - 14021];
                PropSheet_Changed(GetParent(hwndDlg), hwndDlg);
            }
            else if (LOWORD(wParam) == 14001) /* Name */
            {
                if (HIWORD(wParam) == EN_CHANGE && SendMessageW((HWND)lParam, EM_GETMODIFY, 0, 0))
                    PropSheet_Changed(GetParent(hwndDlg), hwndDlg);
            }
            break;
        case WM_NOTIFY:
        {
            LPPSHNOTIFY lppsn = (LPPSHNOTIFY)lParam;
            if (lppsn->hdr.code == PSN_APPLY)
            {
                BOOL success = pFileDefExt->ApplyChanges(hwndDlg);
                SetWindowLongPtr(hwndDlg, DWLP_MSGRESULT, success ? PSNRET_NOERROR : PSNRET_INVALID);
                return TRUE;
            }
            break;
        }
        case PSM_QUERYSIBLINGS:
            pFileDefExt->InitFileType(hwndDlg);
            return FALSE;
        case WM_DESTROY:
        {
            InterlockedIncrement(&pFileDefExt->m_Destroyed);
            HICON icon = (HICON)SendDlgItemMessageW(hwndDlg, 14000, STM_SETICON, 0, 0);
            if (icon)
                DestroyIcon(icon);
            icon = (HICON)SendDlgItemMessageW(hwndDlg, 14025, STM_SETICON, 0, 0);
            if (icon)
                DestroyIcon(icon);
            break;
        }
        case WM_UPDATEDIRSTATS:
            if ((CFileDefExt *)wParam == pFileDefExt)
                pFileDefExt->UpdateDirStatsResults();
            break;
    }

    return FALSE;
}

struct DIRTREESTATS
{
    PDWORD pDirCount, pFileCount;
    PULARGE_INTEGER pTotVirtSize, pTotPhysSize;
    UINT nTick;
};

void
CFileDefExt::UpdateDirStatsResults()
{
    WCHAR fmt[200], buf[200];
    UINT folders = m_cFolders;
    if (!m_bMultifile && folders)
        folders -= 1;
    if (m_Orbit)
    {
        WCHAR filesText[32], foldersText[32];
        LoadStringW(shell32_hInstance, IDS_PROP_COUNTS, fmt, _countof(fmt));
        LoadStringW(shell32_hInstance, m_cFiles == 1 ? IDS_PROP_FILE_ONE : IDS_PROP_FILE_MANY,
                    filesText, _countof(filesText));
        LoadStringW(shell32_hInstance, folders == 1 ? IDS_PROP_FOLDER_ONE : IDS_PROP_FOLDER_MANY,
                    foldersText, _countof(foldersText));
        StringCchPrintfW(buf, _countof(buf), fmt, m_cFiles, filesText, folders, foldersText);
    }
    else
    {
        LoadStringW(shell32_hInstance, IDS_FILE_FOLDER, fmt, _countof(fmt));
        StringCchPrintfW(buf, _countof(buf), fmt, m_cFiles, folders);
    }
    if (m_Partial)
        ShowWindow(GetDlgItem(m_hWndDirStatsDlg, IDC_PROP_PARTIAL), SW_SHOW);
    SetDlgItemTextW(m_hWndDirStatsDlg, m_bMultifile ? 14001 : 14027, buf);

    if (SH_FormatFileSizeWithBytes(&m_DirSize, buf, _countof(buf)))
        SetDlgItemTextW(m_hWndDirStatsDlg, 14011, buf);
    if (SH_FormatFileSizeWithBytes(&m_DirSizeOnDisc, buf, _countof(buf)))
        SetDlgItemTextW(m_hWndDirStatsDlg, 14012, buf);
    if (m_Orbit)
    {
        InvalidateRect(GetDlgItem(m_hWndDirStatsDlg, 14011), NULL, TRUE);
        InvalidateRect(GetDlgItem(m_hWndDirStatsDlg, 14012), NULL, TRUE);
    }
}

void
CFileDefExt::InitDirStats(struct DIRTREESTATS *pStats)
{
    pStats->pDirCount = &m_cFolders;
    pStats->pFileCount = &m_cFiles;
    pStats->pTotVirtSize = &m_DirSize;
    pStats->pTotPhysSize = &m_DirSizeOnDisc;
    pStats->nTick = GetTickCount();
}

static UINT
ProcessDirStatsItem(PCWSTR pszPath, DIRTREESTATS &Stats, WIN32_FIND_DATAW *pWFD)
{
    UINT fAttrib;
    ULARGE_INTEGER nVirtSize, nPhysSize;
    if (pWFD && (pWFD->dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
    {
        fAttrib = pWFD->dwFileAttributes;
    }
    else
    {
        fAttrib = GetFileStats(pszPath, &nVirtSize, &nPhysSize);
        if (fAttrib == INVALID_FILE_ATTRIBUTES)
            return fAttrib;
    }

    if (fAttrib & FILE_ATTRIBUTE_DIRECTORY)
    {
        (*Stats.pDirCount)++;
    }
    else
    {
        (*Stats.pFileCount)++;
        Stats.pTotVirtSize->QuadPart += nVirtSize.QuadPart;
        Stats.pTotPhysSize->QuadPart += nPhysSize.QuadPart;
    }

    return fAttrib;
}

BOOL
CFileDefExt::WalkDirTree(PCWSTR pszBase, struct DIRTREESTATS *pStats, WIN32_FIND_DATAW *pWFD)
{
    WIN32_FIND_DATAW wfd;
    wfd.dwFileAttributes = ProcessDirStatsItem(pszBase, *pStats, pWFD);
    if (wfd.dwFileAttributes == INVALID_FILE_ATTRIBUTES)
        return FALSE;
    if (!(wfd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || (wfd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
        return TRUE;

    BOOL bSuccess = TRUE;
    SIZE_T cch = lstrlenW(pszBase);
    PWSTR pszFull = (PWSTR)SHAlloc((cch + 1 + MAX_PATH) * sizeof(*pszFull));
    if (!pszFull)
        return FALSE;
    PWSTR pszFile = pszFull + cch;
    wcscpy(pszFull, pszBase);
    wcscpy(pszFile++, L"\\*");
    HANDLE hFind = FindFirstFileW(pszFull, &wfd);
    if (hFind != INVALID_HANDLE_VALUE)
    {
        while (!IsDestroyed())
        {
            UINT nTickNow = GetTickCount();
            if (nTickNow - pStats->nTick >= 500)
            {
                pStats->nTick = nTickNow;
                SendMessageW(m_hWndDirStatsDlg, WM_UPDATEDIRSTATS, (WPARAM)this, 0);
            }

            wcscpy(pszFile, wfd.cFileName);
            if (!(wfd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
            {
                if (ProcessDirStatsItem(pszFull, *pStats, NULL) == INVALID_FILE_ATTRIBUTES)
                    bSuccess = FALSE;
            }
            else if (!PathIsDotOrDotDotW(wfd.cFileName))
            {
                if (!WalkDirTree(pszFull, pStats, &wfd))
                    bSuccess = FALSE;
            }

            if (!FindNextFileW(hFind, &wfd))
            {
                if (GetLastError() != ERROR_NO_MORE_FILES)
                    bSuccess = FALSE;
                break;
            }
        }
        FindClose(hFind);
    }
    else if (GetLastError() != ERROR_FILE_NOT_FOUND)
        bSuccess = FALSE;
    SHFree(pszFull);
    return bSuccess;
}

struct SelectionInfo
{
    WCHAR Type[100];
    WCHAR Location[MAX_PATH];
    DWORD Common;
    DWORD Any;
    BOOL Valid;
};

static
void
ShowSelection(
    _In_ HWND Page,
    _In_ const SelectionInfo *Info)
{
    SetDlgItemTextW(Page, 14005, Info->Type);
    SetDlgItemTextW(Page, 14009, Info->Location);
    for (UINT i = 0; i < _countof(s_Attributes); ++i)
    {
        DWORD flag = s_Attributes[i];
        UINT state = (Info->Common & flag) ? BST_CHECKED :
                     (Info->Any & flag) ? BST_INDETERMINATE : BST_UNCHECKED;
        CheckDlgButton(Page, 14021 + i, state);
        if (Info->Valid && GetDlgItem(Page, IDC_PROP_COUNT))
            EnableWindow(GetDlgItem(Page, 14021 + i), TRUE);
    }
}

void
CFileDefExt::InitMultifilePageThread()
{
    SelectionInfo info = {};
    info.Common = MAXDWORD;
    info.Valid = TRUE;
    BOOL mixedType = FALSE, mixedLocation = FALSE;
    WCHAR path[MAX_PATH];
    for (UINT i = 0; i < m_cidl && !IsDestroyed(); ++i)
    {
        if (!SelectionPath(m_pidlFolder, m_pidls[i], path))
        {
            info.Valid = FALSE;
            continue;
        }

        DWORD attrs = GetFileAttributesW(path);
        if (attrs == INVALID_FILE_ATTRIBUTES)
        {
            info.Valid = FALSE;
            continue;
        }
        info.Common &= attrs;
        info.Any |= attrs;
        if (!mixedType)
        {
            SHFILEINFOW item;
            if (!SHGetFileInfoW(path, attrs, &item, sizeof(item), SHGFI_TYPENAME | SHGFI_USEFILEATTRIBUTES))
                mixedType = TRUE;
            else if (!*info.Type)
                StringCchCopyW(info.Type, _countof(info.Type), item.szTypeName);
            else
                mixedType = lstrcmpiW(info.Type, item.szTypeName) != 0;
        }
        PathRemoveFileSpecW(path);
        if (!*info.Location)
            StringCchCopyW(info.Location, _countof(info.Location), path);
        else if (lstrcmpiW(info.Location, path))
            mixedLocation = TRUE;
    }
    if (IsDestroyed())
        return;
    if (mixedType || !info.Valid)
        LoadStringW(shell32_hInstance, IDS_MULTIPLETYPES, info.Type, _countof(info.Type));
    if (mixedLocation || !info.Valid)
        LoadStringW(shell32_hInstance, IDS_VARIOUSFOLDERS, info.Location, _countof(info.Location));
    SendMessageW(m_hWndDirStatsDlg, WM_UPDATEDIRSTATS, (WPARAM)this, (LPARAM)&info);

    DIRTREESTATS stats;
    InitDirStats(&stats);
    for (UINT i = 0; i < m_cidl && !IsDestroyed(); ++i)
    {
        if (!SelectionPath(m_pidlFolder, m_pidls[i], path) || !WalkDirTree(path, &stats, NULL))
            m_Partial = TRUE;
    }
    if (!IsDestroyed())
        SendMessageW(m_hWndDirStatsDlg, WM_UPDATEDIRSTATS, (WPARAM)this, 0);
}

DWORD CALLBACK
CFileDefExt::_InitializeMultifileThreadProc(LPVOID lpParameter)
{
    CFileDefExt *pThis = static_cast<CFileDefExt*>(lpParameter);
    pThis->InitMultifilePageThread();
    return pThis->Release();
}

void
CFileDefExt::InitMultifilePage(HWND hwndDlg)
{
    m_hWndDirStatsDlg = hwndDlg;
    HICON hIco = LoadIconW(shell32_hInstance, MAKEINTRESOURCEW(IDI_SHELL_MULTIPLE_FILES));
    SendDlgItemMessageW(hwndDlg, 14000, STM_SETICON, (WPARAM)hIco, 0);

    if (m_Orbit)
    {
        WCHAR format[80], label[100];
        LoadStringW(shell32_hInstance, IDS_PROP_SELECTED, format, _countof(format));
        StringCchPrintfW(label, _countof(label), format, m_cidl);
        SetDlgItemTextW(hwndDlg, IDC_PROP_COUNT, label);
        for (UINT i = 0; i < _countof(s_Attributes); ++i)
            EnableWindow(GetDlgItem(hwndDlg, 14021 + i), FALSE);
    }
    else
    {
        HWND hCtrl = GetDlgItem(hwndDlg, 14001);
        SetWindowLongPtrW(hCtrl, GWL_STYLE, GetWindowLongPtrW(GetDlgItem(hwndDlg, 14027), GWL_STYLE));
        SetWindowLongPtrW(hCtrl, GWL_EXSTYLE, 0);
        SendMessageW(hCtrl, EM_SETREADONLY, TRUE, 0);
        SetDlgItemTextW(hwndDlg, 14005, NULL);

        static const WORD idAttr[] = { 14021, 14022, 14023 };
        for (SIZE_T i = 0; i < _countof(idAttr); ++i)
        {
            hCtrl = GetDlgItem(hwndDlg, idAttr[i]);
            SendMessageW(hCtrl, BM_SETSTYLE, BS_AUTO3STATE, TRUE);
            EnableWindow(hCtrl, FALSE);
        }

        static const WORD idUnused[] = { 14026, 14027, 14028, 14014, 14015 };
        for (SIZE_T i = 0; i < _countof(idUnused); ++i)
            DestroyWindow(GetDlgItem(hwndDlg, idUnused[i]));
    }

    if (!m_cidl)
        return;

    AddRef();
    if (!SHCreateThread(_InitializeMultifileThreadProc, this, CTF_COINIT, NULL))
    {
        ShowWindow(GetDlgItem(hwndDlg, IDC_PROP_PARTIAL), SW_SHOW);
        Release();
    }
}

/*************************************************************************
 *
 * CFileDefExt::MultifilePageProc
 *
 */

INT_PTR CALLBACK
CFileDefExt::MultifilePageProc(HWND hwndDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    CFileDefExt *pFileDefExt = reinterpret_cast<CFileDefExt *>(GetWindowLongPtr(hwndDlg, DWLP_USER));
    switch (uMsg)
    {
        case WM_INITDIALOG:
        {
            LPPROPSHEETPAGEW ppsp = (LPPROPSHEETPAGEW)lParam;
            if (ppsp == NULL || !ppsp->lParam)
                break;
            pFileDefExt = reinterpret_cast<CFileDefExt *>(ppsp->lParam);
            SetWindowLongPtr(hwndDlg, DWLP_USER, (LONG_PTR)pFileDefExt);
            OrbitProperties::Attach(hwndDlg, ppsp);
            pFileDefExt->InitMultifilePage(hwndDlg);
            break;
        }
        case WM_COMMAND:
            if (LOWORD(wParam) >= 14021 && LOWORD(wParam) <= 14023 && HIWORD(wParam) == BN_CLICKED)
            {
                pFileDefExt->m_ChangedAttributes |= s_Attributes[LOWORD(wParam) - 14021];
                PropSheet_Changed(GetParent(hwndDlg), hwndDlg);
            }
            break;
        case WM_NOTIFY:
            if (((LPNMHDR)lParam)->code == PSN_APPLY)
            {
                BOOL success = pFileDefExt->ApplyChanges(hwndDlg);
                SetWindowLongPtrW(hwndDlg, DWLP_MSGRESULT, success ? PSNRET_NOERROR : PSNRET_INVALID);
                return TRUE;
            }
            break;
        case WM_DESTROY:
            InterlockedIncrement(&pFileDefExt->m_Destroyed);
            break;
        case WM_UPDATEDIRSTATS:
            if ((CFileDefExt *)wParam != pFileDefExt)
                break;
            if (lParam)
            {
                const SelectionInfo *info = (const SelectionInfo *)lParam;
                pFileDefExt->m_HasFolders = (info->Any & FILE_ATTRIBUTE_DIRECTORY) != 0;
                ShowSelection(hwndDlg, info);
            }
            else
                pFileDefExt->UpdateDirStatsResults();
            break;
    }
    return FALSE;
}

/*************************************************************************
 *
 * CFileDefExt::InitVersionPage [Internal]
 *
 * sets all file version properties in dialog
 */

BOOL
CFileDefExt::InitVersionPage(HWND hwndDlg)
{
    /* Get fixed info */
    VS_FIXEDFILEINFO *pInfo = m_VerInfo.GetFixedInfo();
    if (pInfo)
    {
        WCHAR wszVersion[256];
        _swprintf(wszVersion, L"%u.%u.%u.%u", HIWORD(pInfo->dwFileVersionMS),
                  LOWORD(pInfo->dwFileVersionMS),
                  HIWORD(pInfo->dwFileVersionLS),
                  LOWORD(pInfo->dwFileVersionLS));
        TRACE("MS %x LS %x ver %s \n", pInfo->dwFileVersionMS, pInfo->dwFileVersionLS, debugstr_w(wszVersion));
        SetDlgItemTextW(hwndDlg, 14001, wszVersion);
    }

    /* Update labels */
    SetVersionLabel(hwndDlg, 14003, L"FileDescription");
    SetVersionLabel(hwndDlg, 14005, L"LegalCopyright");

    /* Add items to listbox */
    AddVersionString(hwndDlg, L"CompanyName");
    LPCWSTR pwszLang = m_VerInfo.GetLangName();
    if (pwszLang)
    {
        HWND hDlgCtrl = GetDlgItem(hwndDlg, 14009);
        UINT Index = SendMessageW(hDlgCtrl, LB_ADDSTRING, (WPARAM)-1, (LPARAM)L"Language");
        SendMessageW(hDlgCtrl, LB_SETITEMDATA, (WPARAM)Index, (LPARAM)(WCHAR *)pwszLang);
    }
    AddVersionString(hwndDlg, L"ProductName");
    AddVersionString(hwndDlg, L"InternalName");
    AddVersionString(hwndDlg, L"OriginalFilename");
    AddVersionString(hwndDlg, L"FileVersion");
    AddVersionString(hwndDlg, L"ProductVersion");
    AddVersionString(hwndDlg, L"Comments");
    AddVersionString(hwndDlg, L"LegalTrademarks");

    if (pInfo && (pInfo->dwFileFlags & VS_FF_PRIVATEBUILD))
        AddVersionString(hwndDlg, L"PrivateBuild");

    if (pInfo && (pInfo->dwFileFlags & VS_FF_SPECIALBUILD))
        AddVersionString(hwndDlg, L"SpecialBuild");

    /* Attach file version to dialog window */
    SetWindowLongPtr(hwndDlg, DWLP_USER, (LONG_PTR)this);

    /* Select first item */
    HWND hDlgCtrl = GetDlgItem(hwndDlg, 14009);
    SendMessageW(hDlgCtrl, LB_SETCURSEL, 0, 0);
    LPCWSTR pwszText = (LPCWSTR)SendMessageW(hDlgCtrl, LB_GETITEMDATA, (WPARAM)0, (LPARAM)NULL);
    if (pwszText && pwszText != (LPCWSTR)LB_ERR)
        SetDlgItemTextW(hwndDlg, 14010, pwszText);

    return TRUE;
}

/*************************************************************************
 *
 * CFileDefExt::SetVersionLabel [Internal]
 *
 * retrieves a version string and uses it to set label text
 */

BOOL
CFileDefExt::SetVersionLabel(HWND hwndDlg, DWORD idCtrl, LPCWSTR pwszName)
{
    if (hwndDlg == NULL || pwszName == NULL)
        return FALSE;

    LPCWSTR pwszValue = m_VerInfo.GetString(pwszName);
    if (pwszValue)
    {
        /* file description property */
        TRACE("%s :: %s\n", debugstr_w(pwszName), debugstr_w(pwszValue));
        SetDlgItemTextW(hwndDlg, idCtrl, pwszValue);
        return TRUE;
    }

    return FALSE;
}

/*************************************************************************
 *
 * CFileDefExt::AddVersionString [Internal]
 *
 * retrieves a version string and adds it to listbox
 */

BOOL
CFileDefExt::AddVersionString(HWND hwndDlg, LPCWSTR pwszName)
{
    TRACE("pwszName %s, hwndDlg %p\n", debugstr_w(pwszName), hwndDlg);

    if (hwndDlg == NULL || pwszName == NULL)
        return FALSE;

    LPCWSTR pwszValue = m_VerInfo.GetString(pwszName);
    if (pwszValue)
    {
        /* listbox name property */
        HWND hDlgCtrl = GetDlgItem(hwndDlg, 14009);
        TRACE("%s :: %s\n", debugstr_w(pwszName), debugstr_w(pwszValue));
        UINT Index = SendMessageW(hDlgCtrl, LB_ADDSTRING, (WPARAM) -1, (LPARAM)pwszName);
        SendMessageW(hDlgCtrl, LB_SETITEMDATA, (WPARAM)Index, (LPARAM)(WCHAR *)pwszValue);
        return TRUE;
    }

    return FALSE;
}

/*************************************************************************
 *
 * CFileDefExt::VersionPageProc
 *
 * wnd proc of 'Version' property sheet page
 */

INT_PTR CALLBACK
CFileDefExt::VersionPageProc(HWND hwndDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    switch (uMsg)
    {
        case WM_INITDIALOG:
        {
            LPPROPSHEETPAGE ppsp = (LPPROPSHEETPAGE)lParam;

            if (ppsp == NULL || !ppsp->lParam)
                break;

            TRACE("WM_INITDIALOG hwnd %p lParam %p ppsplParam %x\n", hwndDlg, lParam, ppsp->lParam);

            CFileDefExt *pFileDefExt = reinterpret_cast<CFileDefExt *>(ppsp->lParam);
            return pFileDefExt->InitVersionPage(hwndDlg);
        }
        case WM_COMMAND:
            if (LOWORD(wParam) == 14009 && HIWORD(wParam) == LBN_SELCHANGE)
            {
                HWND hDlgCtrl = (HWND)lParam;

                LRESULT Index = SendMessageW(hDlgCtrl, LB_GETCURSEL, (WPARAM)NULL, (LPARAM)NULL);
                if (Index == LB_ERR)
                    break;

                LPCWSTR pwszData = (LPCWSTR)SendMessageW(hDlgCtrl, LB_GETITEMDATA, (WPARAM)Index, (LPARAM)NULL);
                if (pwszData == NULL)
                    break;

                CString str(pwszData);
                str.Trim();

                TRACE("hDlgCtrl %x string %s\n", hDlgCtrl, debugstr_w(str));
                SetDlgItemTextW(hwndDlg, 14010, str);

                return TRUE;
            }
            break;
    }

    return FALSE;
}

/*************************************************************************/
/* Folder Customize */

static const WCHAR s_szShellClassInfo[] = L".ShellClassInfo";
static const WCHAR s_szIconIndex[] = L"IconIndex";
static const WCHAR s_szIconFile[] = L"IconFile";
static const WCHAR s_szIconResource[] = L"IconResource";

// IDD_FOLDER_CUSTOMIZE
INT_PTR CALLBACK
CFileDefExt::FolderCustomizePageProc(HWND hwndDlg, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    CFileDefExt *pFileDefExt = reinterpret_cast<CFileDefExt *>(GetWindowLongPtr(hwndDlg, DWLP_USER));
    switch (uMsg)
    {
        case WM_INITDIALOG:
        {
            LPPROPSHEETPAGE ppsp = (LPPROPSHEETPAGE)lParam;

            if (ppsp == NULL || !ppsp->lParam)
                break;

            TRACE("WM_INITDIALOG hwnd %p lParam %p ppsplParam %x\n", hwndDlg, lParam, ppsp->lParam);

            pFileDefExt = reinterpret_cast<CFileDefExt *>(ppsp->lParam);
            OrbitProperties::Attach(hwndDlg, ppsp);
            return pFileDefExt->InitFolderCustomizePage(hwndDlg);
        }

        case WM_COMMAND:
            switch (LOWORD(wParam))
            {
                case IDC_FOLDERCUST_CHANGE_ICON:
                    pFileDefExt->OnFolderCustChangeIcon(hwndDlg);
                    break;

                case IDC_FOLDERCUST_CHOOSE_PIC:
                    // TODO:
                    break;

                case IDC_FOLDERCUST_RESTORE_DEFAULTS:
                    pFileDefExt->m_szFolderIconPath[0] = UNICODE_NULL;
                    pFileDefExt->m_nFolderIconIndex = 0;
                    pFileDefExt->m_bFolderIconIsSet = TRUE;
                    pFileDefExt->UpdateFolderIcon(hwndDlg);
                    PropSheet_Changed(GetParent(hwndDlg), hwndDlg);
                    break;
            }
            break;

        case WM_NOTIFY:
        {
            LPPSHNOTIFY lppsn = (LPPSHNOTIFY)lParam;
            if (lppsn->hdr.code == PSN_APPLY)
            {
                // apply or not
                if (pFileDefExt->OnFolderCustApply(hwndDlg))
                {
                    SetWindowLongPtr(hwndDlg, DWLP_MSGRESULT, PSNRET_NOERROR);
                }
                else
                {
                    SetWindowLongPtr(hwndDlg, DWLP_MSGRESULT, PSNRET_INVALID_NOCHANGEPAGE);
                }
                return TRUE;
            }
            break;
        }

        case PSM_QUERYSIBLINGS:
            return FALSE;   // continue

        case WM_DESTROY:
            pFileDefExt->OnFolderCustDestroy(hwndDlg);
            break;

        default:
            break;
    }

    return FALSE;
}

// IDD_FOLDER_CUSTOMIZE WM_DESTROY
void CFileDefExt::OnFolderCustDestroy(HWND hwndDlg)
{
    ::DestroyIcon(m_hFolderIcon);
    m_hFolderIcon = NULL;

    /* Detach the object from dialog window */
    SetWindowLongPtr(hwndDlg, DWLP_USER, (LONG_PTR)0);
}

void CFileDefExt::UpdateFolderIcon(HWND hwndDlg)
{
    // destroy icon if any
    if (m_hFolderIcon)
    {
        ::DestroyIcon(m_hFolderIcon);
        m_hFolderIcon = NULL;
    }

    // create the icon
    if (m_szFolderIconPath[0] == 0 && m_nFolderIconIndex == 0)
    {
        // Windows ignores shell customization here and uses the default icon
        m_hFolderIcon = CopyIcon(LoadIconW(shell32_hInstance, MAKEINTRESOURCEW(IDI_SHELL_FOLDER)));
    }
    else
    {
        ExtractIconExW(m_szFolderIconPath, m_nFolderIconIndex, &m_hFolderIcon, NULL, 1);
    }

    // set icon
    SendDlgItemMessageW(hwndDlg, IDC_FOLDERCUST_ICON, STM_SETICON, (WPARAM)m_hFolderIcon, 0);
    if (m_Orbit)
    {
        WCHAR label[80];
        LoadStringW(shell32_hInstance, IDS_PROP_DEFAULT, label, _countof(label));
        SetDlgItemTextW(hwndDlg, IDC_PROP_SOURCE, *m_szFolderIconPath ? m_szFolderIconPath : label);
        EnableWindow(GetDlgItem(hwndDlg, IDC_FOLDERCUST_RESTORE_DEFAULTS), *m_szFolderIconPath != 0);
    }
}

// IDD_FOLDER_CUSTOMIZE WM_INITDIALOG
BOOL CFileDefExt::InitFolderCustomizePage(HWND hwndDlg)
{
    /* Attach the object to dialog window */
    SetWindowLongPtr(hwndDlg, DWLP_USER, (LONG_PTR)this);

    EnableWindow(GetDlgItem(hwndDlg, IDC_FOLDERCUST_COMBOBOX), FALSE);
    EnableWindow(GetDlgItem(hwndDlg, IDC_FOLDERCUST_CHECKBOX), FALSE);
    EnableWindow(GetDlgItem(hwndDlg, IDC_FOLDERCUST_CHOOSE_PIC), FALSE);
    EnableWindow(GetDlgItem(hwndDlg, IDC_FOLDERCUST_RESTORE_DEFAULTS), FALSE);

    // build the desktop.ini file path
    WCHAR szIniFile[MAX_PATH];
    StringCchCopyW(szIniFile, _countof(szIniFile), m_wszPath);
    PathAppendW(szIniFile, L"desktop.ini");

    // desktop.ini --> m_szFolderIconPath, m_nFolderIconIndex
    m_szFolderIconPath[0] = 0;
    m_nFolderIconIndex = 0;
    if (GetPrivateProfileStringW(s_szShellClassInfo, s_szIconFile, NULL,
                                 m_szFolderIconPath, _countof(m_szFolderIconPath), szIniFile))
    {
        m_nFolderIconIndex = GetPrivateProfileIntW(s_szShellClassInfo, s_szIconIndex, 0, szIniFile);
    }
    else if (GetPrivateProfileStringW(s_szShellClassInfo, s_szIconResource, NULL,
                                      m_szFolderIconPath, _countof(m_szFolderIconPath), szIniFile))
    {
        m_nFolderIconIndex = PathParseIconLocationW(m_szFolderIconPath);
    }

    // update icon
    UpdateFolderIcon(hwndDlg);

    return TRUE;
}

// IDD_FOLDER_CUSTOMIZE IDC_FOLDERCUST_CHANGE_ICON
void CFileDefExt::OnFolderCustChangeIcon(HWND hwndDlg)
{
    WCHAR szPath[MAX_PATH];
    INT nIconIndex;

    // m_szFolderIconPath, m_nFolderIconIndex --> szPath, nIconIndex
    if (m_szFolderIconPath[0])
    {
        StringCchCopyW(szPath, _countof(szPath), m_szFolderIconPath);
        nIconIndex = m_nFolderIconIndex;
    }
    else
    {
        szPath[0] = 0;
        nIconIndex = 0;
    }

    // let the user choose the icon
    if (PickIconDlg(hwndDlg, szPath, _countof(szPath), &nIconIndex))
    {
        // changed
        m_bFolderIconIsSet = TRUE;
        PropSheet_Changed(GetParent(hwndDlg), hwndDlg);

        // update
        StringCchCopyW(m_szFolderIconPath, _countof(m_szFolderIconPath), szPath);
        m_nFolderIconIndex = nIconIndex;
        UpdateFolderIcon(hwndDlg);
    }
}

// IDD_FOLDER_CUSTOMIZE PSN_APPLY
BOOL CFileDefExt::OnFolderCustApply(HWND hwndDlg)
{
    if (!m_bFolderIconIsSet)
        return TRUE;

    WCHAR ini[MAX_PATH];
    StringCchCopyW(ini, _countof(ini), m_wszPath);
    if (!PathAppendW(ini, L"desktop.ini"))
    {
        OrbitProperties::ReportError(hwndDlg, ERROR_FILENAME_EXCED_RANGE, m_wszPath);
        return FALSE;
    }

    DWORD folder = GetFileAttributesW(m_wszPath);
    if (folder == INVALID_FILE_ATTRIBUTES)
    {
        OrbitProperties::ReportError(hwndDlg, GetLastError(), m_wszPath);
        return FALSE;
    }

    DWORD original = GetFileAttributesW(ini);
    BOOL exists = original != INVALID_FILE_ATTRIBUTES;
    if (exists && (original & FILE_ATTRIBUTE_READONLY) &&
        !SetFileAttributesW(ini, original & ~FILE_ATTRIBUTE_READONLY))
    {
        OrbitProperties::ReportError(hwndDlg, GetLastError(), ini);
        return FALSE;
    }

    WCHAR index[32];
    StringCchPrintfW(index, _countof(index), L"%d", m_nFolderIconIndex);
    BOOL custom = *m_szFolderIconPath != 0;
    BOOL success = WritePrivateProfileStringW(s_szShellClassInfo, s_szIconFile,
                                              custom ? m_szFolderIconPath : NULL, ini) &&
                   WritePrivateProfileStringW(s_szShellClassInfo, s_szIconIndex, custom ? index : NULL, ini);
    if (success && exists)
    {
        WCHAR value[MAX_PATH];
        if (GetPrivateProfileStringW(s_szShellClassInfo, s_szIconResource, NULL, value, _countof(value), ini))
            success = WritePrivateProfileStringW(s_szShellClassInfo, s_szIconResource, NULL, ini);
    }
    DWORD error = success ? ERROR_SUCCESS : GetLastError();
    if (success)
        WritePrivateProfileStringW(NULL, NULL, NULL, ini);

    DWORD flags = exists ? original : 0;
    if (success && custom)
        flags |= FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_HIDDEN;
    if (flags && !SetFileAttributesW(ini, flags) && success)
    {
        success = FALSE;
        error = GetLastError();
    }
    if (success && custom && !SetFileAttributesW(m_wszPath, folder | FILE_ATTRIBUTE_READONLY))
    {
        success = FALSE;
        error = GetLastError();
    }
    if (!success)
    {
        OrbitProperties::ReportError(hwndDlg, error ? error : ERROR_WRITE_FAULT, ini);
        return FALSE;
    }

    SHChangeNotify(SHCNE_UPDATEITEM, SHCNF_PATHW, m_wszPath, NULL);
    PropSheet_QuerySiblings(GetParent(hwndDlg), 0, 0);
    m_bFolderIconIsSet = FALSE;

    return TRUE;
}

/*****************************************************************************/

CFileDefExt::CFileDefExt():
    m_bDir(FALSE), m_bMultifile(FALSE), m_cFiles(0), m_cFolders(0)
{
    m_wszPath[0] = L'\0';
    m_DirSize.QuadPart = 0ull;
    m_DirSizeOnDisc.QuadPart = 0ull;

    m_szFolderIconPath[0] = 0;
    m_nFolderIconIndex = 0;
    m_hFolderIcon = NULL;
    m_bFolderIconIsSet = FALSE;
}

CFileDefExt::~CFileDefExt()
{
    _ILFreeaPidl(m_pidls, m_cidl);
    ILFree(m_pidlFolder);
}

HRESULT WINAPI
CFileDefExt::Initialize(PCIDLIST_ABSOLUTE pidlFolder, IDataObject *pDataObj, HKEY hkeyProgID)
{
    FORMATETC format;
    STGMEDIUM stgm;
    HRESULT hr;

    TRACE("%p %p %p %p\n", this, pidlFolder, pDataObj, hkeyProgID);

    if (!pDataObj)
        return E_FAIL;

    int count = DataObject_GetHIDACount(pDataObj);
    m_bMultifile = count > 1;
    if (m_bMultifile)
    {
        CDataObjectHIDA cida(pDataObj);
        if (SUCCEEDED(cida.hr()))
        {
            m_pidls = _ILCopyCidaToaPidl(&m_pidlFolder, cida);
            if (m_pidls)
                m_cidl = cida->cidl;
        }
    }

    format.cfFormat = CF_HDROP;
    format.ptd = NULL;
    format.dwAspect = DVASPECT_CONTENT;
    format.lindex = -1;
    format.tymed = TYMED_HGLOBAL;

    hr = pDataObj->GetData(&format, &stgm);
    if (FAILED_UNEXPECTEDLY(hr))
        return hr;

    if (!DragQueryFileW((HDROP)stgm.hGlobal, 0, m_wszPath, _countof(m_wszPath)))
    {
        ERR("DragQueryFileW failed\n");
        ReleaseStgMedium(&stgm);
        return E_FAIL;
    }

    ReleaseStgMedium(&stgm);

    TRACE("File properties %ls\n", m_wszPath);
    m_bDir = !m_bMultifile && PathIsDirectoryW(m_wszPath);
    if (!m_bDir && !m_bMultifile)
        m_VerInfo.Load(m_wszPath);

    return S_OK;
}

HRESULT WINAPI
CFileDefExt::QueryContextMenu(HMENU hmenu, UINT indexMenu, UINT idCmdFirst, UINT idCmdLast, UINT uFlags)
{
    UNIMPLEMENTED;
    return E_NOTIMPL;
}

HRESULT WINAPI
CFileDefExt::InvokeCommand(LPCMINVOKECOMMANDINFO lpici)
{
    UNIMPLEMENTED;
    return E_NOTIMPL;
}

HRESULT WINAPI
CFileDefExt::GetCommandString(UINT_PTR idCmd, UINT uType, UINT *pwReserved, LPSTR pszName, UINT cchMax)
{
    UNIMPLEMENTED;
    return E_NOTIMPL;
}

HRESULT WINAPI
CFileDefExt::AddPages(LPFNADDPROPSHEETPAGE pfnAddPage, LPARAM lParam)
{
    HPROPSHEETPAGE hPage;
    WORD wResId = (m_bDir || m_bMultifile) ? IDD_FOLDER_PROPERTIES : IDD_FILE_PROPERTIES;
    m_Orbit = OrbitDialog::Active();
    if (m_Orbit)
        wResId = m_bMultifile ? IDD_ORBIT_SELECTION : (m_bDir ? IDD_ORBIT_DIRECTORY : IDD_ORBIT_FILE);
    DLGPROC pfnFirstPage = m_bMultifile ? MultifilePageProc : GeneralPageProc;

    hPage = SH_CreatePropertySheetPageEx(wResId, pfnFirstPage, (LPARAM)this, NULL,
                                         &PropSheetPageLifetimeCallback<CFileDefExt>);
    HRESULT hr = AddPropSheetPage(hPage, pfnAddPage, lParam);
    if (FAILED_UNEXPECTEDLY(hr))
        return hr;
    else
        AddRef(); // For PropSheetPageLifetimeCallback

    if (m_bMultifile)
        return S_OK;

    if (m_Orbit)
    {
        OrbitProperties::AddSecurity(m_wszPath, pfnAddPage, lParam);
        hPage = SH_CreatePropertySheetPage(IDD_ORBIT_DETAILS, DetailsPageProc, (LPARAM)this, NULL);
        AddPropSheetPage(hPage, pfnAddPage, lParam);
    }
    else if (!m_bDir && GetFileVersionInfoSizeW(m_wszPath, NULL))
    {
        hPage = SH_CreatePropertySheetPage(IDD_FILE_VERSION,
                                            VersionPageProc,
                                            (LPARAM)this,
                                            NULL);
        AddPropSheetPage(hPage, pfnAddPage, lParam);
    }

    if (m_bDir)
    {
        WORD id = m_Orbit ? IDD_ORBIT_CUSTOMIZE : IDD_FOLDER_CUSTOMIZE;
        hPage = SH_CreatePropertySheetPage(id,
                                           FolderCustomizePageProc,
                                           (LPARAM)this,
                                           NULL);
        AddPropSheetPage(hPage, pfnAddPage, lParam);
    }

    return S_OK;
}

HRESULT WINAPI
CFileDefExt::ReplacePage(UINT uPageID, LPFNADDPROPSHEETPAGE pfnReplacePage, LPARAM lParam)
{
    UNIMPLEMENTED;
    return E_NOTIMPL;
}

void
CFileDefExt::CountFolderAndFiles()
{
    DIRTREESTATS Stats;
    InitDirStats(&Stats);
    m_Partial = !WalkDirTree(m_ScanRoot, &Stats, NULL);
    if (!IsDestroyed())
        SendMessageW(m_hWndDirStatsDlg, WM_UPDATEDIRSTATS, (WPARAM)this, 0);
}

DWORD CALLBACK
CFileDefExt::_CountFolderAndFilesThreadProc(LPVOID lpParameter)
{
    CFileDefExt *pThis = static_cast<CFileDefExt*>(lpParameter);
    pThis->CountFolderAndFiles();
    return pThis->Release();
}
