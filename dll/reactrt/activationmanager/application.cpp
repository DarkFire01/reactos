/*
 * PROJECT:     ReactOS Application Activation Manager
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Finding the package, application and Launch class behind an AUMID
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "activationmanager.hpp"

namespace
{
    /* Error codes Windows gives for an AUMID that does not parse, per contract */
    HRESULT
    MalformedError(
        _In_ AmLookup Kind)
    {
        switch (Kind)
        {
            case AmLookup::File:
                return HRESULT_FROM_WIN32(ERROR_INSTALL_FAILED);
            case AmLookup::Protocol:
                return HRESULT_FROM_WIN32(ERROR_MORE_DATA);
            default:
                return E_INVALIDARG;
        }
    }

    HRESULT
    MissingPackageError(
        _In_ AmLookup Kind)
    {
        if (Kind == AmLookup::Launch)
            return HRESULT_FROM_WIN32(ERROR_INSTALL_PACKAGE_NOT_FOUND);
        return HRESULT_FROM_WIN32(ERROR_INSTALL_FAILED);
    }

    /* First registered package of a family; there is one per family unless several architectures are */
    HRESULT
    PackageOfFamily(
        _In_ PCWSTR FamilyName,
        _Out_ std::wstring &FullName)
    {
        std::vector<PWSTR> Names;
        std::vector<WCHAR> Buffer;
        UINT32 Count = 0;
        UINT32 Length = 0;
        LONG Error;

        Error = GetPackagesByPackageFamily(FamilyName, &Count, nullptr, &Length, nullptr);
        if (Error != ERROR_SUCCESS && Error != ERROR_INSUFFICIENT_BUFFER)
            return HRESULT_FROM_WIN32(Error);
        if (!Count)
            return S_FALSE;

        Names.resize(Count);
        Buffer.resize(Length);
        Error = GetPackagesByPackageFamily(FamilyName, &Count, Names.data(), &Length, Buffer.data());
        if (Error != ERROR_SUCCESS)
            return HRESULT_FROM_WIN32(Error);
        if (!Count)
            return S_FALSE;
        FullName = Names[0];
        return S_OK;
    }

    /* The PRAID the package registered for Praid, compared without regard to case */
    HRESULT
    RegisteredApplicationId(
        _In_ const std::wstring &FullName,
        _In_ PCWSTR Praid,
        _Out_ std::wstring &Registered)
    {
        PACKAGE_INFO_REFERENCE Info = nullptr;
        std::vector<BYTE> Buffer;
        UINT32 Length = 0;
        UINT32 Count = 0;
        LONG Error;

        Registered.clear();
        Error = OpenPackageInfoByFullName(FullName.c_str(), 0, &Info);
        if (Error != ERROR_SUCCESS)
            return HRESULT_FROM_WIN32(Error);

        Error = GetPackageApplicationIds(Info, &Length, nullptr, &Count);
        if (Error == ERROR_INSUFFICIENT_BUFFER)
        {
            Buffer.resize(Length);
            Error = GetPackageApplicationIds(Info, &Length, Buffer.data(), &Count);
        }
        ClosePackageInfo(Info);
        if (Error != ERROR_SUCCESS)
            return HRESULT_FROM_WIN32(Error);

        /* The buffer starts with Count pointers to full AUMIDs */
        PCWSTR *Ids = reinterpret_cast<PCWSTR *>(Buffer.data());
        for (UINT32 Index = 0; Index < Count; Index++)
        {
            PCWSTR Separator = wcsrchr(Ids[Index], L'!');

            if (Separator && CompareStringOrdinal(Separator + 1, -1, Praid, -1, TRUE) == CSTR_EQUAL)
            {
                Registered = Separator + 1;
                return S_OK;
            }
        }
        return AM_E_NO_CONTRACT_REGISTRATION;
    }
}

std::wstring
AmTileIdFromAumid(
    _In_ PCWSTR AppUserModelId)
{
    PCWSTR Separator = wcsrchr(AppUserModelId, L'!');

    if (!Separator || Separator == AppUserModelId || !Separator[1])
        return AppUserModelId;
    return Separator + 1;
}

/* The package and registered PRAID behind an AUMID; a deployed app's Windows.Launch class is named after its PRAID */
HRESULT
AmFindApplication(
    _In_ PCWSTR AppUserModelId,
    _In_ AmLookup Kind,
    _Out_ AmApplication &Application)
{
    WCHAR Family[PACKAGE_FAMILY_NAME_MAX_LENGTH + 1];
    WCHAR Praid[PACKAGE_RELATIVE_APPLICATION_ID_MAX_LENGTH + 1];
    UINT32 FamilyLength = RTL_NUMBER_OF(Family);
    UINT32 PraidLength = RTL_NUMBER_OF(Praid);
    HRESULT Status;

    Application = AmApplication();
    if (VerifyApplicationUserModelId(AppUserModelId) != ERROR_SUCCESS ||
        ParseApplicationUserModelId(AppUserModelId, &FamilyLength, Family, &PraidLength, Praid) != ERROR_SUCCESS)
    {
        return MalformedError(Kind);
    }

    Status = PackageOfFamily(Family, Application.PackageFullName);
    if (FAILED(Status))
        return Status;
    if (Status == S_FALSE)
        return MissingPackageError(Kind);

    Status = RegisteredApplicationId(Application.PackageFullName, Praid, Application.Praid);
    if (FAILED(Status))
        return Status;
    Application.TileId = AmTileIdFromAumid(AppUserModelId);
    return S_OK;
}

/* Developer mode as the Settings app turns it on */
bool
AmIsDeveloperModeEnabled()
{
    DWORD Value = 0;
    DWORD Size = sizeof(Value);

    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\AppModelUnlock", L"AllowDevelopmentWithoutDevLicense",
                     RRF_RT_REG_DWORD, nullptr, &Value, &Size) != ERROR_SUCCESS)
    {
        return false;
    }
    return Value != 0;
}

typedef LONG (WINAPI *PFN_PSM_CREATE_KEY)(PCWSTR PackageFullName, PCWSTR Praid, PWSTR Key, ULONG *Length);
typedef HRESULT (WINAPI *PFN_HOST_ID_KEY)(PCWSTR PsmKey, PSID User, DWORD SessionId, PVOID Reserved1, PVOID Reserved2, BYTE *HostKey);
typedef HRESULT (WINAPI *PFN_HOST_ID_FIND)(BYTE *HostKey, UINT64 *HostId);

/* Without the system's host activity store there is no host id and the launcher picks one */
bool
AmApplicationHostId(
    _In_ const AmApplication &Application,
    _Out_ UINT64 *HostId)
{
    HMODULE Base = GetModuleHandleW(L"kernelbase.dll");
    HMODULE Store;
    PFN_PSM_CREATE_KEY CreateKey;
    PFN_HOST_ID_KEY InitializeKey;
    PFN_HOST_ID_FIND FindOrCreate;
    WCHAR Key[512] = {};
    ULONG Length = 464;
    BYTE User[SECURITY_MAX_SID_SIZE + sizeof(TOKEN_USER)];
    BYTE HostKey[0x418] = {};
    DWORD Size;
    DWORD Session = 0;
    HANDLE Token;
    bool Found = false;

    *HostId = 0;
    CreateKey = Base ? reinterpret_cast<PFN_PSM_CREATE_KEY>(GetProcAddress(Base, "PsmCreateKey")) : nullptr;
    if (!CreateKey)
        return false;
    Store = LoadLibraryExW(L"rmclient.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!Store)
        return false;
    InitializeKey = reinterpret_cast<PFN_HOST_ID_KEY>(GetProcAddress(Store, "HamHostIdInitializeKey"));
    FindOrCreate = reinterpret_cast<PFN_HOST_ID_FIND>(GetProcAddress(Store, "HamHostIdFindOrCreate"));

    if (InitializeKey && FindOrCreate && CreateKey(Application.PackageFullName.c_str(), Application.Praid.c_str(), Key, &Length) >= 0 &&
        OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
    {
        if (GetTokenInformation(Token, TokenUser, User, sizeof(User), &Size) && ProcessIdToSessionId(GetCurrentProcessId(), &Session))
        {
            Found = SUCCEEDED(InitializeKey(Key, reinterpret_cast<TOKEN_USER *>(User)->User.Sid, Session, nullptr, nullptr, HostKey)) &&
                    SUCCEEDED(FindOrCreate(HostKey, HostId));
        }
        CloseHandle(Token);
    }
    FreeLibrary(Store);
    return Found;
}
