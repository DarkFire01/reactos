/*
 * PROJECT:     ReactOS Windows.Globalization
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.Globalization.ApplicationLanguages
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "windows.globalization.hpp"

#include <algorithm>

namespace
{
    typedef LONG (WINAPI *PFN_PACKAGE_NAME)(UINT32 *Length, PWSTR Name);

    const HRESULT ApiUnavailable = HRESULT_FROM_WIN32(ERROR_API_UNAVAILABLE);
    const PCWSTR ContainerStorage = L"Software\\Classes\\Local Settings\\Software\\Microsoft\\Windows\\CurrentVersion\\AppContainer\\Storage\\";

    /* The family name of the calling package; the HRESULT of APPMODEL_ERROR_NO_PACKAGE when there is none */
    HRESULT
    PackageFamily(
        _Out_ std::wstring &Family)
    {
        HMODULE Kernel = GetModuleHandleW(L"kernel32.dll");
        auto GetFamily = Kernel ? (PFN_PACKAGE_NAME)GetProcAddress(Kernel, "GetCurrentPackageFamilyName") : nullptr;
        WCHAR Name[128];
        UINT32 Length = ARRAYSIZE(Name);
        LONG Error;

        Family.clear();
        if (!GetFamily)
            return HRESULT_FROM_WIN32(APPMODEL_ERROR_NO_PACKAGE);
        Error = GetFamily(&Length, Name);
        if (Error != ERROR_SUCCESS)
            return HRESULT_FROM_WIN32(Error);
        Family = Name;
        return S_OK;
    }

    /* The ResourcesConfig key of the package's app container storage */
    std::wstring
    ConfigPath(
        _In_ const std::wstring &Family)
    {
        std::wstring Path = ContainerStorage;

        for (WCHAR Ch : Family)
            Path += (WCHAR)towlower(Ch);
        Path += L"\\ResourcesConfig";
        return Path;
    }

    GL_STRINGS
    SplitList(
        _In_ std::wstring_view Text,
        _In_ WCHAR Delimiter)
    {
        GL_STRINGS Items;
        size_t Start = 0;

        while (Start <= Text.size())
        {
            size_t End = Text.find(Delimiter, Start);
            if (End == std::wstring_view::npos)
                End = Text.size();
            std::wstring Normal = GlNormalizeTag(Text.substr(Start, End - Start));
            if (!Normal.empty() &&
                std::find_if(Items.begin(), Items.end(), [&](const std::wstring &Have) { return GlEqualNoCase(Have, Normal); }) == Items.end())
            {
                Items.push_back(std::move(Normal));
            }
            Start = End + 1;
        }
        return Items;
    }

    std::wstring
    ReadOverride(
        _In_ const std::wstring &Family)
    {
        std::wstring Path = ConfigPath(Family);
        DWORD Size = 0;

        if (RegGetValueW(HKEY_CURRENT_USER, Path.c_str(), L"OverrideLanguagesList", RRF_RT_REG_SZ, nullptr, nullptr, &Size) != ERROR_SUCCESS || Size < sizeof(WCHAR))
            return std::wstring();
        std::wstring Value(Size / sizeof(WCHAR), L'\0');
        if (RegGetValueW(HKEY_CURRENT_USER, Path.c_str(), L"OverrideLanguagesList", RRF_RT_REG_SZ, nullptr, Value.data(), &Size) != ERROR_SUCCESS)
            return std::wstring();
        Value.resize(wcslen(Value.c_str()));
        return Value;
    }

    /* Manifest languages registered for the package, else the user's UI language */
    GL_STRINGS
    ReadManifest(
        _In_ const std::wstring &Family)
    {
        std::wstring Path = ConfigPath(Family);
        DWORD Size = 0;
        GL_STRINGS Items;

        if (RegGetValueW(HKEY_CURRENT_USER, Path.c_str(), L"ManifestLanguagesList", RRF_RT_REG_MULTI_SZ, nullptr, nullptr, &Size) == ERROR_SUCCESS &&
            Size >= sizeof(WCHAR))
        {
            std::wstring Value(Size / sizeof(WCHAR), L'\0');
            if (RegGetValueW(HKEY_CURRENT_USER, Path.c_str(), L"ManifestLanguagesList", RRF_RT_REG_MULTI_SZ, nullptr, Value.data(), &Size) == ERROR_SUCCESS)
                Items = SplitList(Value, L'\0');
        }
        if (Items.empty())
        {
            WCHAR Name[LOCALE_NAME_MAX_LENGTH];
            if (LCIDToLocaleName(MAKELCID(GetUserDefaultUILanguage(), SORT_DEFAULT), Name, ARRAYSIZE(Name), 0) > 1)
                Items.push_back(GlNormalizeTag(Name));
        }
        return Items;
    }

    std::wstring
    PrimarySubtag(
        _In_ const std::wstring &Tag)
    {
        return Tag.substr(0, Tag.find(L'-'));
    }

    /**
     * @brief
     * The languages an app runs in: the override first, then the user languages the
     * manifest supports, then the first manifest language. Unpackaged callers get
     * the user language list.
     */
    GL_STRINGS
    AppLanguages(VOID)
    {
        std::wstring Family;
        GL_STRINGS Result;
        GL_STRINGS Manifest;

        if (FAILED(PackageFamily(Family)))
            return GlUserLanguages();

        auto Add = [&](const std::wstring &Tag)
        {
            if (!Tag.empty() &&
                std::find_if(Result.begin(), Result.end(), [&](const std::wstring &Have) { return GlEqualNoCase(Have, Tag); }) == Result.end())
            {
                Result.push_back(Tag);
            }
        };

        for (const std::wstring &Tag : SplitList(ReadOverride(Family), L';'))
            Add(Tag);
        Manifest = ReadManifest(Family);
        for (const std::wstring &User : GlUserLanguages())
        {
            for (const std::wstring &Supported : Manifest)
            {
                if (GlEqualNoCase(PrimarySubtag(Supported), PrimarySubtag(User)))
                {
                    Add(User);
                    break;
                }
            }
        }
        if (!Manifest.empty())
            Add(Manifest[0]);
        if (Result.empty())
            return GlUserLanguages();
        return Result;
    }

    class ApplicationLanguagesFactory final
        : public rt::ActivationFactory<ApplicationLanguagesFactory, wg::IApplicationLanguagesStatics, wg::IApplicationLanguagesStatics2>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Globalization.ApplicationLanguages"; }

        STDMETHODIMP
        get_PrimaryLanguageOverride(
            _Out_ HSTRING *Value) override
        {
            std::wstring Family;
            HRESULT Status;

            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            Status = PackageFamily(Family);
            if (FAILED(Status))
                return Status;
            try
            {
                GL_STRINGS Items = SplitList(ReadOverride(Family), L';');
                std::wstring Joined;
                for (const std::wstring &Item : Items)
                {
                    if (!Joined.empty())
                        Joined += L';';
                    Joined += Item;
                }
                return rt::MakeString(Joined, Value);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
        }

        /* A null value clears the override */
        STDMETHODIMP
        put_PrimaryLanguageOverride(
            _In_opt_ HSTRING Value) override
        {
            std::wstring Family;
            std::wstring Path;
            HKEY Key;
            LSTATUS Error;
            HRESULT Status;

            if (rt::HasEmbeddedNull(Value))
                return E_INVALIDARG;
            Status = PackageFamily(Family);
            if (FAILED(Status))
                return Status;
            try
            {
                Path = ConfigPath(Family);
                if (!Value)
                {
                    Error = RegDeleteKeyValueW(HKEY_CURRENT_USER, Path.c_str(), L"OverrideLanguagesList");
                    if (Error == ERROR_FILE_NOT_FOUND)
                        Error = ERROR_SUCCESS;
                    return HRESULT_FROM_WIN32(Error);
                }

                std::wstring Text(rt::View(Value));
                if (Text.empty())
                    return E_INVALIDARG;
                Error = RegCreateKeyExW(HKEY_CURRENT_USER, Path.c_str(), 0, nullptr, 0, KEY_SET_VALUE, nullptr, &Key, nullptr);
                if (Error != ERROR_SUCCESS)
                    return Error == ERROR_ACCESS_DENIED ? ApiUnavailable : HRESULT_FROM_WIN32(Error);
                Error = RegSetValueExW(Key, L"OverrideLanguagesList", 0, REG_SZ, (const BYTE *)Text.c_str(), (DWORD)((Text.size() + 1) * sizeof(WCHAR)));
                RegCloseKey(Key);
                return HRESULT_FROM_WIN32(Error);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
        }

        STDMETHODIMP
        get_Languages(
            _Outptr_ wfc::IVectorView<HSTRING> **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            try
            {
                return GlCreateStringView(AppLanguages(), Value);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
        }

        STDMETHODIMP
        get_ManifestLanguages(
            _Outptr_ wfc::IVectorView<HSTRING> **Value) override
        {
            std::wstring Family;
            HRESULT Status;

            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            Status = PackageFamily(Family);
            if (FAILED(Status))
                return GlOriginate(Status, L"ManifestLanguages");
            try
            {
                return GlCreateStringView(ReadManifest(Family), Value);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
        }

        /* Other users' lists live in their own profiles; only the caller's own profile is read */
        STDMETHODIMP
        GetLanguagesForUser(
            _In_ ABI::Windows::System::IUser *User,
            _Outptr_ wfc::IVectorView<HSTRING> **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            if (!User)
                return E_INVALIDARG;
            try
            {
                return GlCreateStringView(AppLanguages(), Value);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
        }
    };

    /* Partial trust view for app containers: only the language list is served, the rest is E_NOTIMPL */
    class ApplicationLanguagesBrokeredFactory final
        : public rt::ActivationFactory<ApplicationLanguagesBrokeredFactory, wg::IApplicationLanguagesStatics>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Globalization.ApplicationLanguagesBrokered"; }

        STDMETHODIMP
        GetTrustLevel(
            _Out_ TrustLevel *Level) override
        {
            *Level = PartialTrust;
            return S_OK;
        }

        STDMETHODIMP
        get_PrimaryLanguageOverride(
            _Out_ HSTRING *Value) override
        {
            UNREFERENCED_PARAMETER(Value);
            return E_NOTIMPL;
        }

        STDMETHODIMP
        put_PrimaryLanguageOverride(
            _In_opt_ HSTRING Value) override
        {
            UNREFERENCED_PARAMETER(Value);
            return E_NOTIMPL;
        }

        STDMETHODIMP
        get_Languages(
            _Outptr_ wfc::IVectorView<HSTRING> **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;
            try
            {
                return GlCreateStringView(AppLanguages(), Value);
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
        }

        STDMETHODIMP
        get_ManifestLanguages(
            _Outptr_ wfc::IVectorView<HSTRING> **Value) override
        {
            UNREFERENCED_PARAMETER(Value);
            return E_NOTIMPL;
        }
    };
}

HRESULT
GlCreateApplicationLanguagesFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<ApplicationLanguagesFactory>(Factory);
}

HRESULT
GlCreateApplicationLanguagesBrokeredFactory(
    _Outptr_ IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<ApplicationLanguagesBrokeredFactory>(Factory);
}
