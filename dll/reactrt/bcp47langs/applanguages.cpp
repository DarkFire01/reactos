/*
 * PROJECT:     ReactOS BCP47 Language Classes
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Application language lists and overrides
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "bcp47core.hpp"
#include <algorithm>

typedef LONG (WINAPI *PFN_PACKAGE_ID)(UINT32 *Length, BYTE *Buffer);
typedef LONG (WINAPI *PFN_PACKAGE_NAME)(UINT32 *Length, PWSTR Name);
typedef LONG (WINAPI *PFN_FAMILY_FROM_FULL)(PCWSTR FullName, UINT32 *Length, PWSTR Family);
typedef LONG (WINAPI *PFN_STAGED_PATH)(PCWSTR FullName, UINT32 *Length, PWSTR Path);

static const PCWSTR ContainerStorage = L"Software\\Classes\\Local Settings\\Software\\Microsoft\\Windows\\CurrentVersion\\AppContainer\\Storage\\";

static const HRESULT NoPackage = HRESULT_FROM_WIN32(APPMODEL_ERROR_NO_PACKAGE);
static const HRESULT StoreMissing = HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);

/* Tags that sit this close are the same language and script */
#define LT_SAME_LANGUAGE 25

static
FARPROC
AppModelProc(
    _In_ PCSTR Name)
{
    HMODULE Kernel = GetModuleHandleW(L"kernel32.dll");

    return Kernel ? GetProcAddress(Kernel, Name) : nullptr;
}

static
BOOLEAN
ProcessIsPackaged()
{
    PFN_PACKAGE_ID GetId = (PFN_PACKAGE_ID)AppModelProc("GetCurrentPackageId");
    UINT32 Length = 0;

    return GetId && GetId(&Length, nullptr) == ERROR_INSUFFICIENT_BUFFER;
}

static
HRESULT
CurrentPackageName(
    _In_ PCSTR Export,
    _Out_writes_(Count) PWSTR Buffer,
    _In_ UINT32 Count)
{
    PFN_PACKAGE_NAME GetName = (PFN_PACKAGE_NAME)AppModelProc(Export);
    LONG Error;

    Buffer[0] = UNICODE_NULL;
    if (!GetName)
        return NoPackage;
    Error = GetName(&Count, Buffer);
    return Error == ERROR_SUCCESS ? S_OK : HRESULT_FROM_WIN32(Error);
}

/* Package files staged under the Windows directory belong to the system */
static
BOOLEAN
IsSystemPackage(
    _In_ PCWSTR FullName)
{
    PFN_STAGED_PATH GetPath = (PFN_STAGED_PATH)AppModelProc("GetStagedPackagePathByFullName");
    WCHAR Windows[MAX_PATH], Path[MAX_PATH];
    UINT32 Length = ARRAYSIZE(Path);

    if (!GetPath || !GetSystemWindowsDirectoryW(Windows, ARRAYSIZE(Windows)))
        return FALSE;
    if (GetPath(FullName, &Length, Path) != ERROR_SUCCESS)
        return FALSE;
    return FindStringOrdinal(FIND_STARTSWITH, Path, -1, Windows, -1, TRUE) == 0;
}

/* Language settings an application keeps in its container storage */
class AppLanguageStore
{
public:
    AppLanguageStore() : m_Key(nullptr), m_Missing(FALSE), m_System(FALSE) {}
    ~AppLanguageStore()
    {
        if (m_Key)
            RegCloseKey(m_Key);
    }

    HRESULT
    Open(
        _In_opt_ PCWSTR AppId);

    std::wstring
    Override() const;

    std::vector<std::wstring>
    Manifest() const;

    std::vector<std::wstring>
    UserLanguages() const;

    HRESULT
    WriteOverride(
        _In_ const std::wstring &Tag);

    HRESULT
    WriteManifest(
        _In_ const std::vector<std::wstring> &Items);

    HRESULT
    DeleteValue(
        _In_ PCWSTR Name);

private:
    HKEY m_Key;
    BOOLEAN m_Missing;
    BOOLEAN m_System;
};

HRESULT
AppLanguageStore::Open(
    _In_opt_ PCWSTR AppId)
{
    WCHAR Family[65], Full[128];
    BOOLEAN HaveFull = TRUE;
    HRESULT hr;
    LONG Error;

    Full[0] = UNICODE_NULL;
    if (!AppId)
    {
        hr = CurrentPackageName("GetCurrentPackageFullName", Full, ARRAYSIZE(Full));
        if (SUCCEEDED(hr))
            hr = CurrentPackageName("GetCurrentPackageFamilyName", Family, ARRAYSIZE(Family));
        if (FAILED(hr))
            return hr;
    }
    else
    {
        PFN_FAMILY_FROM_FULL FromFull = (PFN_FAMILY_FROM_FULL)AppModelProc("PackageFamilyNameFromFullName");
        UINT32 Length = ARRAYSIZE(Family);

        if (FromFull && FromFull(AppId, &Length, Family) == ERROR_SUCCESS)
        {
            if (wcslen(AppId) >= ARRAYSIZE(Full))
                return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
            wcscpy_s(Full, ARRAYSIZE(Full), AppId);
        }
        else
        {
            if (wcslen(AppId) >= ARRAYSIZE(Family))
                return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
            wcscpy_s(Family, ARRAYSIZE(Family), AppId);
            HaveFull = FALSE;
        }
    }

    std::wstring Root = std::wstring(ContainerStorage) + Family;
    std::wstring Config = Root + L"\\ResourcesConfig";

    Error = RegOpenKeyExW(HKEY_CURRENT_USER, Config.c_str(), 0, KEY_READ | KEY_WRITE, &m_Key);
    if (Error == ERROR_FILE_NOT_FOUND)
    {
        Error = RegOpenKeyExW(HKEY_CURRENT_USER, Root.c_str(), 0, KEY_READ | KEY_WRITE, &m_Key);
        if (Error == ERROR_FILE_NOT_FOUND)
            m_Missing = TRUE;
    }
    if (Error != ERROR_SUCCESS)
        m_Key = nullptr;

    m_System = HaveFull && IsSystemPackage(Full);
    if (Error != ERROR_SUCCESS && !m_Missing && Error != ERROR_ACCESS_DENIED)
        return HRESULT_FROM_WIN32(Error);
    return S_OK;
}

std::wstring
AppLanguageStore::Override() const
{
    std::wstring Value;

    if (!m_Missing && m_Key)
        LtRegGetString(m_Key, nullptr, L"OverrideLanguagesList", Value);
    return Value;
}

std::vector<std::wstring>
AppLanguageStore::Manifest() const
{
    std::vector<std::wstring> Items;

    if (m_System)
        return LtInstalledLanguages();
    if (!m_Missing && m_Key)
        LtRegGetMultiString(m_Key, nullptr, L"ManifestLanguagesList", Items);
    if (Items.empty())
        Items = LtInstalledLanguages();
    return Items;
}

std::vector<std::wstring>
AppLanguageStore::UserLanguages() const
{
    return m_System ? LtDisplayLanguages() : LtReadUserLanguages();
}

HRESULT
AppLanguageStore::WriteOverride(
    _In_ const std::wstring &Tag)
{
    if (Tag.empty())
        return E_INVALIDARG;
    if (m_Missing)
        return StoreMissing;
    if (!m_Key)
        return E_ACCESSDENIED;
    return HRESULT_FROM_WIN32(LtRegSetString(m_Key, nullptr, L"OverrideLanguagesList", Tag));
}

HRESULT
AppLanguageStore::WriteManifest(
    _In_ const std::vector<std::wstring> &Items)
{
    if (Items.empty())
        return E_INVALIDARG;
    if (m_Missing)
        return StoreMissing;
    if (!m_Key)
        return E_ACCESSDENIED;
    return HRESULT_FROM_WIN32(LtRegSetMultiString(m_Key, nullptr, L"ManifestLanguagesList", Items));
}

HRESULT
AppLanguageStore::DeleteValue(
    _In_ PCWSTR Name)
{
    if (m_Missing)
        return StoreMissing;
    if (m_Key)
        RegDeleteValueW(m_Key, Name);
    return S_OK;
}

typedef struct _APP_CANDIDATE
{
    std::wstring Tag;
    INT Distance;
} APP_CANDIDATE;

/* Smallest distance from a user language to any supported language */
static
INT
DistanceToSupported(
    _In_ const std::wstring &Tag,
    _In_ const std::vector<std::wstring> &Supported)
{
    INT Best = 100;

    for (const std::wstring &Item : Supported)
    {
        if (!Best)
            break;
        Best = std::min(Best, LtDistance(Tag.c_str(), Item.c_str()));
    }
    return Best;
}

/* Ranks user languages against the supported languages, honoring an override */
static
std::vector<std::wstring>
ResolveAppLanguages(
    _In_ const std::vector<std::wstring> &User,
    _In_ const std::vector<std::wstring> &Supported,
    _In_ const std::wstring &Override)
{
    std::vector<APP_CANDIDATE> Ranked;
    std::vector<std::wstring> Result;

    for (const std::wstring &Item : User)
    {
        INT Distance = DistanceToSupported(Item, Supported);

        if (Distance <= LT_SAME_LANGUAGE)
            Ranked.push_back({ Item, Distance });
    }

    /*
     * Walking from the back, weaker relatives of each entry are moved up against it,
     * until an earlier relative that is a close or exact match is met.
     */
    for (size_t Tail = Ranked.size(); Tail > 1; Tail--)
    {
        const std::wstring Anchor = Ranked[Tail - 1].Tag;
        size_t First = 0;

        for (size_t Scan = Tail - 1; Scan-- > 0;)
        {
            const APP_CANDIDATE &Item = Ranked[Scan];

            if (LtDistance(Anchor.c_str(), Item.Tag.c_str()) > LT_SAME_LANGUAGE)
                continue;
            if (Item.Distance <= 10 || Item.Distance == 20)
            {
                First = Scan + 1;
                break;
            }
        }
        std::stable_partition(Ranked.begin() + First, Ranked.begin() + (Tail - 1), [&](const APP_CANDIDATE &Item)
                              {
                                  return LtDistance(Anchor.c_str(), Item.Tag.c_str()) > LT_SAME_LANGUAGE;
                              });
    }

    if (!Override.empty())
    {
        Result.push_back(LtNormalizeTag(Override.c_str()));
        std::stable_partition(Ranked.begin(), Ranked.end(), [&](const APP_CANDIDATE &Item)
                              {
                                  return LtDistance(Override.c_str(), Item.Tag.c_str()) <= LT_SAME_LANGUAGE;
                              });
    }
    for (const APP_CANDIDATE &Item : Ranked)
        Result.push_back(LtNormalizeTag(Item.Tag.c_str()));

    Result.erase(std::remove_if(Result.begin(), Result.end(), [](const std::wstring &Item) { return Item.empty(); }),
                 Result.end());
    LtUniqueList(Result);

    if (Result.empty())
    {
        for (const std::wstring &Item : Supported)
        {
            std::wstring Normal = LtNormalizeTag(Item.c_str());

            if (!Normal.empty())
            {
                Result.push_back(Normal);
                break;
            }
        }
    }
    return Result;
}

static
HRESULT
ResolveForStore(
    _In_ const AppLanguageStore &Store,
    _Out_ std::vector<std::wstring> &Out)
{
    Out = ResolveAppLanguages(Store.UserLanguages(), Store.Manifest(), Store.Override());
    return S_OK;
}

HRESULT
LtCurrentAppLanguages(
    _Out_ std::vector<std::wstring> &Out)
{
    AppLanguageStore Store;
    HRESULT hr;

    Out.clear();
    if (!ProcessIsPackaged())
        return S_FALSE;
    hr = Store.Open(nullptr);
    if (FAILED(hr))
        return hr;
    return ResolveForStore(Store, Out);
}

extern "C"
{

HRESULT
WINAPI
GetApplicationLanguages(
    _In_opt_ PCWSTR AppId,
    _In_ WCHAR Delimiter,
    _Outptr_result_maybenull_ HSTRING *Result)
{
    AppLanguageStore Store;
    std::vector<std::wstring> Languages;
    HRESULT hr;

    if (!AppId && !ProcessIsPackaged())
        return NoPackage;
    *Result = nullptr;
    hr = Store.Open(AppId);
    if (SUCCEEDED(hr))
        hr = ResolveForStore(Store, Languages);
    if (FAILED(hr))
        return hr;
    return LtMakeHString(LtJoinList(Languages, Delimiter), Result);
}

HRESULT
WINAPI
GetApplicationLanguageOverride(
    _In_opt_ PCWSTR AppId,
    _Outptr_result_maybenull_ HSTRING *Result,
    _In_ bool Reserved)
{
    AppLanguageStore Store;
    HRESULT hr;

    UNREFERENCED_PARAMETER(Reserved);
    *Result = nullptr;
    hr = Store.Open(AppId);
    if (FAILED(hr))
        return hr;
    return LtMakeHString(LtNormalizeTag(Store.Override().c_str()), Result);
}

HRESULT
WINAPI
SetApplicationLanguageOverride(
    _In_opt_ PCWSTR AppId,
    _In_opt_ PCWSTR Language)
{
    AppLanguageStore Store;
    HRESULT hr;

    hr = Store.Open(AppId);
    if (FAILED(hr))
        return hr;
    if (!Language || !*Language)
        return E_INVALIDARG;
    return Store.WriteOverride(LtNormalizeTag(Language));
}

HRESULT
WINAPI
ClearApplicationLanguageOverride(
    _In_opt_ PCWSTR AppId)
{
    AppLanguageStore Store;
    HRESULT hr;

    hr = Store.Open(AppId);
    if (FAILED(hr))
        return hr;
    return Store.DeleteValue(L"OverrideLanguagesList");
}

HRESULT
WINAPI
GetApplicationManifestLanguages(
    _In_opt_ PCWSTR AppId,
    _In_ WCHAR Delimiter,
    _Outptr_result_maybenull_ HSTRING *Result)
{
    AppLanguageStore Store;
    std::vector<std::wstring> Languages;
    HRESULT hr;

    *Result = nullptr;
    if (!AppId && !ProcessIsPackaged())
        return NoPackage;
    hr = Store.Open(AppId);
    if (FAILED(hr))
        return hr;

    Languages = Store.Manifest();
    LtNormalizeList(Languages);
    LtUniqueList(Languages);
    return LtMakeHString(LtJoinList(Languages, Delimiter), Result);
}

HRESULT
WINAPI
SetApplicationManifestLanguages(
    _In_opt_ PCWSTR AppId,
    _In_ WCHAR Delimiter,
    _In_opt_ PCWSTR Languages)
{
    AppLanguageStore Store;
    std::vector<std::wstring> Items;
    HRESULT hr;

    if (!AppId && !ProcessIsPackaged())
        return NoPackage;
    hr = Store.Open(AppId);
    if (FAILED(hr))
        return hr;

    Items = LtSplitList(Languages, Delimiter);
    if (Items.empty())
        return E_INVALIDARG;
    LtNormalizeList(Items);
    return Store.WriteManifest(Items);
}

HRESULT
WINAPI
ClearApplicationManifestLanguages(
    _In_opt_ PCWSTR AppId)
{
    AppLanguageStore Store;
    HRESULT hr;

    if (!AppId && !ProcessIsPackaged())
        return NoPackage;
    hr = Store.Open(AppId);
    if (FAILED(hr))
        return hr;
    return Store.DeleteValue(L"ManifestLanguagesList");
}

HRESULT
WINAPI
ResolveLanguages(
    _In_ WCHAR UserDelimiter,
    _In_opt_ PCWSTR UserLanguages,
    _In_ WCHAR SupportedDelimiter,
    _In_opt_ PCWSTR SupportedLanguages,
    _In_ WCHAR ResultDelimiter,
    _Outptr_result_maybenull_ HSTRING *Result)
{
    std::vector<std::wstring> Languages;

    *Result = nullptr;
    Languages = ResolveAppLanguages(LtSplitList(UserLanguages, UserDelimiter),
                                    LtSplitList(SupportedLanguages, SupportedDelimiter),
                                    std::wstring());
    return LtMakeHString(LtJoinList(Languages, ResultDelimiter), Result);
}

} /* extern "C" */
