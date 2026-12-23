/*
 * PROJECT:     ReactOS Windows Runtime Types
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.Foundation.Metadata.ApiInformation and API contract checks
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "wintypes.hpp"

#include <string>
#include <winreg.h>

namespace wfm = ABI::Windows::Foundation::Metadata;

namespace
{
    constexpr WCHAR WtContractAttribute[] = L"Windows.Foundation.Metadata.ApiContractAttribute";
    constexpr WCHAR WtContractVersionAttribute[] = L"Windows.Foundation.Metadata.ContractVersionAttribute";
    constexpr WCHAR WtWellKnownContracts[] = L"SOFTWARE\\Microsoft\\WindowsRuntime\\WellKnownContracts";

    /* Parameter flag from ECMA-335 II.23.1.13 */
    constexpr DWORD WtParamIn = 0x0001;

    enum class Accessor
    {
        Get,
        Set,
        Either,
    };

    /* Versions pack the major in the high word; a lower major is always covered */
    bool
    IsVersionCovered(
        _In_ UINT16 Major,
        _In_ UINT16 Minor,
        _In_ UINT32 Version,
        _In_ bool CheckMinor)
    {
        if (Major != HIWORD(Version))
            return Major < HIWORD(Version);
        return !CheckMinor || Minor <= LOWORD(Version);
    }

    /* Contracts the system declares in the registry answer without reading metadata */
    bool
    CheckRegisteredContract(
        _In_ PCWSTR Name,
        _In_ UINT16 Major,
        _In_ UINT16 Minor,
        _In_ bool CheckMinor,
        _Out_ bool &Present)
    {
        DWORD Version = 0;
        DWORD Size = sizeof(Version);

        Present = false;
        if (RegGetValueW(HKEY_LOCAL_MACHINE, WtWellKnownContracts, Name, RRF_RT_REG_DWORD | RRF_SUBKEY_WOW6464KEY,
                         nullptr, &Version, &Size) != ERROR_SUCCESS)
        {
            return false;
        }

        Present = IsVersionCovered(Major, Minor, Version, CheckMinor);
        return true;
    }

    bool
    IsMissing(
        _In_ HRESULT hr)
    {
        return hr == RO_E_METADATA_NAME_NOT_FOUND || hr == RO_E_METADATA_NAME_IS_NAMESPACE;
    }

    /* Reads a name of any token kind ApiInformation looks at */
    HRESULT
    GetTokenName(
        _In_ IMetaDataImport2 *Scope,
        _In_ mdToken Token,
        _Out_ std::wstring &Name)
    {
        auto Read = [&](_Out_writes_opt_(Capacity) LPWSTR Buffer, _In_ ULONG Capacity, _Out_ ULONG *Length) -> HRESULT
        {
            switch (TypeFromToken(Token))
            {
                case mdtTypeDef:
                    return Scope->GetTypeDefProps(Token, Buffer, Capacity, Length, nullptr, nullptr);
                case mdtTypeRef:
                    return Scope->GetTypeRefProps(Token, nullptr, Buffer, Capacity, Length);
                case mdtMethodDef:
                    return Scope->GetMethodProps(Token, nullptr, Buffer, Capacity, Length, nullptr, nullptr, nullptr,
                                                 nullptr, nullptr);
                case mdtFieldDef:
                    return Scope->GetFieldProps(Token, nullptr, Buffer, Capacity, Length, nullptr, nullptr, nullptr,
                                                nullptr, nullptr, nullptr);
                case mdtProperty:
                    return Scope->GetPropertyProps(Token, nullptr, Buffer, Capacity, Length, nullptr, nullptr, nullptr,
                                                   nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0, nullptr);
                case mdtEvent:
                    return Scope->GetEventProps(Token, nullptr, Buffer, Capacity, Length, nullptr, nullptr, nullptr,
                                                nullptr, nullptr, nullptr, 0, nullptr);
                default:
                    return E_FAIL;
            }
        };

        ULONG Length = 0;
        HRESULT hr = Read(nullptr, 0, &Length);
        if (FAILED(hr))
            return hr;

        /* Lengths count the terminator */
        Name.resize(Length);
        hr = Read(Name.data(), Length, &Length);
        if (FAILED(hr))
            return hr;
        Name.resize(Length ? Length - 1 : 0);
        return S_OK;
    }

    HRESULT
    GetBaseTypeName(
        _In_ IMetaDataImport2 *Scope,
        _In_ mdTypeDef TypeDef,
        _Out_ std::wstring &Name)
    {
        mdToken Base = 0;
        Name.clear();

        HRESULT hr = Scope->GetTypeDefProps(TypeDef, nullptr, 0, nullptr, nullptr, &Base);
        if (FAILED(hr) || IsNilToken(Base))
            return hr;
        return GetTokenName(Scope, Base, Name);
    }

    /* Walks one of the member lists of a type, closing the enumeration at the end */
    class MemberEnum
    {
    public:
        enum Kind
        {
            Methods,
            Fields,
            Properties,
            Events,
            Params,
        };

        MemberEnum(
            _In_ IMetaDataImport2 *Scope,
            _In_ Kind Which,
            _In_ mdToken Owner) : m_Scope(Scope), m_Kind(Which), m_Owner(Owner)
        {
        }

        ~MemberEnum()
        {
            if (m_Enum)
                m_Scope->CloseEnum(m_Enum);
        }

        /* S_OK with the next token, S_FALSE at the end */
        HRESULT
        Next(
            _Out_ mdToken &Token)
        {
            if (m_Index == m_Count)
            {
                m_Index = 0;
                m_Count = 0;

                HRESULT hr = Fill();
                if (hr != S_OK)
                    return FAILED(hr) ? hr : S_FALSE;
            }

            Token = m_Tokens[m_Index++];
            return S_OK;
        }

    private:
        HRESULT
        Fill()
        {
            switch (m_Kind)
            {
                case Methods:
                    return m_Scope->EnumMethods(&m_Enum, m_Owner, m_Tokens, _countof(m_Tokens), &m_Count);
                case Fields:
                    return m_Scope->EnumFields(&m_Enum, m_Owner, m_Tokens, _countof(m_Tokens), &m_Count);
                case Properties:
                    return m_Scope->EnumProperties(&m_Enum, m_Owner, m_Tokens, _countof(m_Tokens), &m_Count);
                case Events:
                    return m_Scope->EnumEvents(&m_Enum, m_Owner, m_Tokens, _countof(m_Tokens), &m_Count);
                default:
                    return m_Scope->EnumParams(&m_Enum, m_Owner, m_Tokens, _countof(m_Tokens), &m_Count);
            }
        }

        IMetaDataImport2 *m_Scope;
        Kind m_Kind;
        mdToken m_Owner;
        HCORENUM m_Enum = nullptr;
        mdToken m_Tokens[16];
        ULONG m_Count = 0;
        ULONG m_Index = 0;
    };

    /* Number of parameters a method takes in, leaving out the return value */
    HRESULT
    GetInputCount(
        _In_ IMetaDataImport2 *Scope,
        _In_ mdMethodDef Method,
        _Out_ UINT32 &Count)
    {
        MemberEnum Params(Scope, MemberEnum::Params, Method);
        mdToken Param;
        HRESULT hr;

        Count = 0;
        while ((hr = Params.Next(Param)) == S_OK)
        {
            DWORD Flags = 0;
            hr = Scope->GetParamProps(Param, nullptr, nullptr, nullptr, 0, nullptr, &Flags, nullptr, nullptr, nullptr);
            if (FAILED(hr))
                return hr;
            if (Flags & WtParamIn)
                Count++;
        }
        return FAILED(hr) ? hr : S_OK;
    }

    /*
     * Calls Match for each member with the wanted name until it reports a hit.
     * Names that are not in the metadata, or are namespaces, are plain misses.
     */
    template <class Matcher>
    HRESULT
    FindMember(
        _In_ HSTRING TypeName,
        _In_ HSTRING MemberName,
        _In_ MemberEnum::Kind Which,
        _Out_ boolean *Present,
        _In_ Matcher Match,
        _In_ bool EnumOnly = false)
    {
        if (!Present)
            return E_POINTER;
        *Present = FALSE;

        if (rt::HasEmbeddedNull(TypeName) || rt::HasEmbeddedNull(MemberName))
            return E_INVALIDARG;

        rt::ComPtr<IMetaDataImport2> Scope;
        mdTypeDef TypeDef = 0;
        HRESULT hr = RoGetMetaDataFile(TypeName, nullptr, nullptr, Scope.Put(), &TypeDef);
        if (IsMissing(hr))
            return S_OK;
        if (FAILED(hr))
            return hr;

        try
        {
            std::wstring Name;
            if (EnumOnly)
            {
                hr = GetBaseTypeName(Scope.Get(), TypeDef, Name);
                if (FAILED(hr) || Name != L"System.Enum")
                    return hr;
            }

            MemberEnum Members(Scope.Get(), Which, TypeDef);
            const std::wstring_view Wanted = rt::View(MemberName);
            mdToken Token;

            while ((hr = Members.Next(Token)) == S_OK)
            {
                hr = GetTokenName(Scope.Get(), Token, Name);
                if (FAILED(hr))
                    return hr;
                if (Name != Wanted)
                    continue;

                bool Hit = false;
                hr = Match(Scope.Get(), Token, Hit);
                if (FAILED(hr))
                    return hr;
                if (Hit)
                {
                    *Present = TRUE;
                    return S_OK;
                }
            }
            return FAILED(hr) ? hr : S_OK;
        }
        catch (const std::bad_alloc &)
        {
            return E_OUTOFMEMORY;
        }
    }

    /* Every member with the wanted name counts */
    constexpr auto AnyMember = [](IMetaDataImport2 *, mdToken, bool &Hit) -> HRESULT
    {
        Hit = true;
        return S_OK;
    };

    HRESULT
    FindProperty(
        _In_ HSTRING TypeName,
        _In_ HSTRING PropertyName,
        _In_ Accessor Wanted,
        _Out_ boolean *Present)
    {
        return FindMember(TypeName, PropertyName, MemberEnum::Properties, Present,
                          [Wanted](IMetaDataImport2 *Scope, mdToken Property, bool &Hit) -> HRESULT
                          {
                              mdMethodDef Setter = 0;
                              mdMethodDef Getter = 0;
                              HRESULT hr = Scope->GetPropertyProps(Property, nullptr, nullptr, 0, nullptr, nullptr,
                                                                   nullptr, nullptr, nullptr, nullptr, nullptr,
                                                                   &Setter, &Getter, nullptr, 0, nullptr);
                              if (FAILED(hr))
                                  return hr;

                              const bool CanGet = !IsNilToken(Getter);
                              const bool CanSet = !IsNilToken(Setter);
                              Hit = Wanted == Accessor::Get ? CanGet : Wanted == Accessor::Set ? CanSet : CanGet || CanSet;
                              return S_OK;
                          });
    }

    HRESULT
    IsApiContract(
        _In_ IMetaDataImport2 *Scope,
        _In_ mdTypeDef TypeDef,
        _Out_ bool &Contract)
    {
        std::wstring Base;
        Contract = false;

        HRESULT hr = GetBaseTypeName(Scope, TypeDef, Base);
        if (FAILED(hr) || Base != L"System.ValueType")
            return hr;

        Contract = Scope->GetCustomAttributeByName(TypeDef, WtContractAttribute, nullptr, nullptr) == S_OK;
        return S_OK;
    }

    /* Contracts are structs carrying the version they were declared at */
    HRESULT
    CheckContractVersion(
        _In_ PCWSTR Name,
        _In_ UINT16 Major,
        _In_ UINT16 Minor,
        _In_ bool CheckMinor,
        _Out_ bool &Present)
    {
        if (CheckRegisteredContract(Name, Major, Minor, CheckMinor, Present))
            return S_OK;

        try
        {
            rt::StringReference Reference(Name);
            rt::ComPtr<IMetaDataImport2> Scope;
            mdTypeDef TypeDef = 0;

            HRESULT hr = RoGetMetaDataFile(Reference.Get(), nullptr, nullptr, Scope.Put(), &TypeDef);
            if (IsMissing(hr) || hr == HRESULT_FROM_WIN32(APPMODEL_ERROR_NO_PACKAGE))
                return S_OK;
            if (FAILED(hr))
                return hr;

            bool Contract = false;
            hr = IsApiContract(Scope.Get(), TypeDef, Contract);
            if (FAILED(hr) || !Contract)
                return hr;

            const BYTE *Blob = nullptr;
            ULONG Size = 0;
            hr = Scope->GetCustomAttributeByName(TypeDef, WtContractVersionAttribute,
                                                 reinterpret_cast<const void **>(&Blob), &Size);
            if (FAILED(hr))
                return hr;

            /* A 16-bit prolog, the UInt32 version and no named arguments */
            if (Size != 8)
                return E_INVALIDARG;

            const UINT32 Version = Blob[2] | (Blob[3] << 8) | (Blob[4] << 16) | (static_cast<UINT32>(Blob[5]) << 24);
            Present = IsVersionCovered(Major, Minor, Version, CheckMinor);
            return S_OK;
        }
        catch (const std::bad_alloc &)
        {
            return E_OUTOFMEMORY;
        }
    }

    HRESULT
    CheckContractString(
        _In_ HSTRING Name,
        _In_ UINT16 Major,
        _In_ UINT16 Minor,
        _In_ bool CheckMinor,
        _Out_ boolean *Present)
    {
        if (!Present)
            return E_POINTER;
        *Present = FALSE;

        if (rt::HasEmbeddedNull(Name))
            return E_INVALIDARG;

        bool Found = false;
        HRESULT hr = CheckContractVersion(WindowsGetStringRawBuffer(Name, nullptr), Major, Minor, CheckMinor, Found);
        *Present = Found;
        return hr;
    }

    class ApiInformationStatics final : public rt::ActivationFactory<ApiInformationStatics, wfm::IApiInformationStatics>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Foundation.Metadata.ApiInformation"; }

        STDMETHODIMP
        IsTypePresent(
            HSTRING TypeName,
            boolean *Present) override
        {
            if (!Present)
                return E_POINTER;
            *Present = FALSE;

            if (rt::HasEmbeddedNull(TypeName))
                return E_INVALIDARG;

            HRESULT hr = RoGetMetaDataFile(TypeName, nullptr, nullptr, nullptr, nullptr);
            if (IsMissing(hr))
                return S_OK;
            *Present = SUCCEEDED(hr);
            return hr;
        }

        STDMETHODIMP
        IsMethodPresent(
            HSTRING TypeName,
            HSTRING MethodName,
            boolean *Present) override
        {
            return FindMember(TypeName, MethodName, MemberEnum::Methods, Present, AnyMember);
        }

        STDMETHODIMP
        IsMethodPresentWithArity(
            HSTRING TypeName,
            HSTRING MethodName,
            UINT32 InputCount,
            boolean *Present) override
        {
            return FindMember(TypeName, MethodName, MemberEnum::Methods, Present,
                              [InputCount](IMetaDataImport2 *Scope, mdToken Method, bool &Hit) -> HRESULT
                              {
                                  UINT32 Count = 0;
                                  HRESULT hr = GetInputCount(Scope, Method, Count);
                                  Hit = SUCCEEDED(hr) && Count == InputCount;
                                  return hr;
                              });
        }

        STDMETHODIMP
        IsEventPresent(
            HSTRING TypeName,
            HSTRING EventName,
            boolean *Present) override
        {
            return FindMember(TypeName, EventName, MemberEnum::Events, Present, AnyMember);
        }

        STDMETHODIMP
        IsPropertyPresent(
            HSTRING TypeName,
            HSTRING PropertyName,
            boolean *Present) override
        {
            return FindProperty(TypeName, PropertyName, Accessor::Either, Present);
        }

        STDMETHODIMP
        IsReadOnlyPropertyPresent(
            HSTRING TypeName,
            HSTRING PropertyName,
            boolean *Present) override
        {
            return FindProperty(TypeName, PropertyName, Accessor::Get, Present);
        }

        STDMETHODIMP
        IsWriteablePropertyPresent(
            HSTRING TypeName,
            HSTRING PropertyName,
            boolean *Present) override
        {
            return FindProperty(TypeName, PropertyName, Accessor::Set, Present);
        }

        STDMETHODIMP
        IsEnumNamedValuePresent(
            HSTRING EnumTypeName,
            HSTRING ValueName,
            boolean *Present) override
        {
            /* Only the fields of a type deriving from System.Enum are named values */
            return FindMember(EnumTypeName, ValueName, MemberEnum::Fields, Present, AnyMember, true);
        }

        STDMETHODIMP
        IsApiContractPresentByMajor(
            HSTRING ContractName,
            UINT16 Major,
            boolean *Present) override
        {
            return CheckContractString(ContractName, Major, 0, false, Present);
        }

        STDMETHODIMP
        IsApiContractPresentByMajorAndMinor(
            HSTRING ContractName,
            UINT16 Major,
            UINT16 Minor,
            boolean *Present) override
        {
            return CheckContractString(ContractName, Major, Minor, true, Present);
        }
    };
}

HRESULT
WtCreateApiInformationFactory(
    IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<ApiInformationStatics>(Factory);
}

HRESULT
WINAPI
RoIsApiContractPresent(
    _In_ PCWSTR name,
    _In_ UINT16 majorVersion,
    _In_ UINT16 minorVersion,
    _Out_ BOOL *present)
{
    bool Found = false;
    *present = FALSE;

    HRESULT hr = CheckContractVersion(name, majorVersion, minorVersion, true, Found);
    if (SUCCEEDED(hr))
        *present = Found;
    return hr;
}

HRESULT
WINAPI
RoIsApiContractMajorVersionPresent(
    _In_ PCWSTR name,
    _In_ UINT16 majorVersion,
    _Out_ BOOL *present)
{
    bool Found = false;
    *present = FALSE;

    HRESULT hr = CheckContractVersion(name, majorVersion, 0, false, Found);
    if (SUCCEEDED(hr))
        *present = Found;
    return hr;
}
