/*
 * PROJECT:     ReactOS Runtime Metadata
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     IMetaDataImport and IMetaDataImport2 on an opened scope
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "precomp.h"

/* Column numbers used below */
#define TYPEDEF_FLAGS       0
#define TYPEDEF_NAME        1
#define TYPEDEF_NAMESPACE   2
#define TYPEDEF_EXTENDS     3
#define TYPEDEF_FIELDS      4
#define TYPEDEF_METHODS     5
#define METHOD_RVA          0
#define METHOD_IMPLFLAGS    1
#define METHOD_FLAGS        2
#define METHOD_NAME         3
#define METHOD_SIGNATURE    4
#define METHOD_PARAMS       5

/* The global <Module> type stands in for a nil type token */
#define MD_MODULE_TYPE      TokenFromRid(1, mdtTypeDef)

static
mdToken
MdTypeOrModule(
    _In_ mdToken Token)
{
    return (Token & 0xFDFFFFFF) == 0 ? MD_MODULE_TYPE : Token;
}

MdScope::MdScope()
    : m_Refs(0),
      m_Flags(0),
      m_Path(NULL),
      m_Cached(FALSE)
{
}

MdScope::~MdScope()
{
    MdFree(m_Path);
}

HRESULT
MdScope::Open(
    _In_opt_ PCWSTR Path,
    _In_opt_ const void *Data,
    _In_ ULONG Size,
    _In_ DWORD Flags)
{
    HRESULT hr;

    m_Flags = Flags;
    if (!Path && !Data)
        return E_FAIL;
    if (Data && Size == 0)
        return MD_E_NO_DATA;
    if (Flags & ofTakeOwnership)
        return E_INVALIDARG;

    if (Path)
    {
        SIZE_T Length = wcslen(Path) + 1;

        m_Path = (PWSTR)HeapAlloc(GetProcessHeap(), 0, Length * sizeof(WCHAR));
        if (!m_Path)
            return E_OUTOFMEMORY;
        CopyMemory(m_Path, Path, Length * sizeof(WCHAR));
        hr = m_Image.LoadFile(Path, Flags);
    }
    else
    {
        hr = m_Image.LoadMemory(Data, Size, Flags);
    }
    if (FAILED(hr))
        return hr;

    if (Path && (Flags & ofReadOnly))
    {
        m_Cached = TRUE;
        MdCacheAdd(this);
    }

    return S_OK;
}

STDMETHODIMP
MdScope::QueryInterface(
    _In_ REFIID riid,
    _Outptr_ void **ppv)
{
    if (!ppv)
        return E_POINTER;

    if (IsEqualIID(riid, MdIidUnknown) ||
        IsEqualIID(riid, MdIidImport) ||
        IsEqualIID(riid, MdIidImport2))
    {
        *ppv = static_cast<IMetaDataImport2 *>(this);
    }
    else if (IsEqualIID(riid, MdIidAssemblyImport))
    {
        *ppv = static_cast<IMetaDataAssemblyImport *>(this);
    }
    else if (IsEqualIID(riid, MdIidTables) || IsEqualIID(riid, MdIidTables2))
    {
        *ppv = static_cast<IMetaDataTables2 *>(this);
    }
    else
    {
        *ppv = NULL;
        return E_NOINTERFACE;
    }

    AddRef();
    return S_OK;
}

STDMETHODIMP_(ULONG)
MdScope::AddRef()
{
    return InterlockedIncrement(&m_Refs);
}

STDMETHODIMP_(ULONG)
MdScope::Release()
{
    LONG Refs;

    if (!m_Cached)
    {
        Refs = InterlockedDecrement(&m_Refs);
        if (Refs == 0)
            delete this;
        return Refs;
    }

    /* Cache lookups take a reference under the same lock */
    MdCacheLockExclusive();
    Refs = InterlockedDecrement(&m_Refs);
    if (Refs == 0)
        MdCacheRemove(this);
    MdCacheUnlockExclusive();

    if (Refs == 0)
        delete this;
    return Refs;
}

STDMETHODIMP_(void)
MdScope::CloseEnum(
    _In_ HCORENUM hEnum)
{
    MdEnumDestroy((PMD_ENUM)hEnum);
}

STDMETHODIMP
MdScope::CountEnum(
    _In_ HCORENUM hEnum,
    _Out_ ULONG *pulCount)
{
    PMD_ENUM Enum = (PMD_ENUM)hEnum;
    ULONG Count = 0;

    if (Enum)
    {
        Count = Enum->Count;
        if (Enum->TokenType == MD_ENUM_METHOD_IMPL)
            Count >>= 1;
    }

    *pulCount = Count;
    return S_OK;
}

STDMETHODIMP
MdScope::ResetEnum(
    _In_ HCORENUM hEnum,
    _In_ ULONG ulPos)
{
    PMD_ENUM Enum = (PMD_ENUM)hEnum;

    if (Enum)
        Enum->Current = Enum->Start + ulPos;
    return S_OK;
}

/* Enumerates every row of a table */
HRESULT
MdScope::EnumAll(
    _Inout_ HCORENUM *Enum,
    _In_ ULONG Table,
    _Out_writes_opt_(Max) mdToken *Tokens,
    _In_ ULONG Max,
    _Out_opt_ ULONG *Fetched)
{
    PMD_ENUM Current = (PMD_ENUM)*Enum;
    HRESULT hr = S_OK;

    if (!Current)
    {
        hr = MdEnumCreateRange(Table << 24, 1, m_Image.Rows(Table) + 1, &Current);
        if (SUCCEEDED(hr))
            *Enum = Current;
    }
    if (SUCCEEDED(hr))
        hr = MdEnumFetch(Current, Max, Tokens, Fetched);

    MdEnumDestroyIfEmpty(Enum);
    return hr;
}

/* Enumerates the rows of Table whose Column holds Value, as a range when the table is sorted */
HRESULT
MdScope::EnumKeyed(
    _Inout_ HCORENUM *Enum,
    _In_ ULONG TokenType,
    _In_ ULONG Table,
    _In_ ULONG Column,
    _In_ ULONG Value,
    _Out_writes_opt_(Max) mdToken *Tokens,
    _In_ ULONG Max,
    _Out_opt_ ULONG *Fetched)
{
    PMD_ENUM Current = (PMD_ENUM)*Enum;
    HRESULT hr = S_OK;

    if (!Current)
    {
        if (m_Image.IsSorted(Table))
        {
            ULONG First;
            ULONG Last;

            hr = m_Image.FindRange(Table, Column, Value, &First, &Last);
            if (SUCCEEDED(hr))
                hr = MdEnumCreateRange(TokenType, First, Last, &Current);
        }
        else
        {
            MdTokenList Rows;
            MdTokenList List;
            ULONG Index;

            hr = m_Image.FindRows(Table, Column, Value, Rows);
            for (Index = 0; SUCCEEDED(hr) && Index < Rows.Count(); Index++)
                hr = List.Append(TokenType | Rows.At(Index));
            if (SUCCEEDED(hr))
                hr = MdEnumCreateList(TokenType, List, &Current);
        }

        if (FAILED(hr))
            goto Exit;
        *Enum = Current;
    }

    hr = MdEnumFetch(Current, Max, Tokens, Fetched);

Exit:
    MdEnumDestroyIfEmpty(Enum);
    return hr;
}

STDMETHODIMP
MdScope::EnumTypeDefs(
    _Inout_ HCORENUM *phEnum,
    _Out_writes_opt_(cMax) mdTypeDef *rTypeDefs,
    _In_ ULONG cMax,
    _Out_opt_ ULONG *pcTypeDefs)
{
    PMD_ENUM Enum = (PMD_ENUM)*phEnum;
    HRESULT hr = S_OK;

    if (!Enum)
    {
        ULONG Rows = m_Image.Rows(MdTypeDef);

        /* The first row is the global <Module> type, which is never listed */
        if (!m_Image.HasDeletedNames())
        {
            hr = MdEnumCreateRange(mdtTypeDef, 2, Rows + 1, &Enum);
        }
        else
        {
            MdTokenList List;
            ULONG Rid;

            for (Rid = 2; SUCCEEDED(hr) && Rid <= Rows; Rid++)
            {
                const BYTE *Row;
                PCSTR Name;

                hr = m_Image.GetRow(MdTypeDef, Rid, &Row);
                if (SUCCEEDED(hr))
                    hr = m_Image.RowString(MdTypeDef, Row, TYPEDEF_NAME, &Name);
                if (SUCCEEDED(hr) && strncmp(Name, "_Deleted", 8))
                    hr = List.Append(TokenFromRid(Rid, mdtTypeDef));
            }
            if (SUCCEEDED(hr))
                hr = MdEnumCreateList(mdtTypeDef, List, &Enum);
        }

        if (FAILED(hr))
            goto Exit;
        *phEnum = Enum;
    }

    hr = MdEnumFetch(Enum, cMax, rTypeDefs, pcTypeDefs);

Exit:
    MdEnumDestroyIfEmpty(phEnum);
    return hr;
}

STDMETHODIMP
MdScope::EnumInterfaceImpls(
    _Inout_ HCORENUM *phEnum,
    _In_ mdTypeDef td,
    _Out_writes_opt_(cMax) mdInterfaceImpl *rImpls,
    _In_ ULONG cMax,
    _Out_opt_ ULONG *pcImpls)
{
    return EnumKeyed(phEnum, mdtInterfaceImpl, MdInterfaceImpl, 0, RidFromToken(td), rImpls, cMax, pcImpls);
}

STDMETHODIMP
MdScope::EnumTypeRefs(
    _Inout_ HCORENUM *phEnum,
    _Out_writes_opt_(cMax) mdTypeRef *rTypeRefs,
    _In_ ULONG cMax,
    _Out_opt_ ULONG *pcTypeRefs)
{
    return EnumAll(phEnum, MdTypeRef, rTypeRefs, cMax, pcTypeRefs);
}

STDMETHODIMP
MdScope::FindTypeDefByName(
    _In_ LPCWSTR szTypeDef,
    _In_ mdToken tkEnclosingClass,
    _Out_ mdTypeDef *ptd)
{
    PCSTR Namespace;
    PCSTR Name;
    PSTR FullName;
    HRESULT hr;

    if (!szTypeDef)
        return E_INVALIDARG;

    FullName = MdToUtf8(szTypeDef);
    if (!FullName)
        return E_OUTOFMEMORY;

    *ptd = mdtTypeDef;
    MdSplitName(FullName, &Namespace, &Name);
    hr = m_Image.FindTypeDef(Namespace, Name, tkEnclosingClass, ptd);
    MdFree(FullName);
    return hr;
}

STDMETHODIMP
MdScope::GetScopeProps(
    _Out_writes_opt_(cchName) LPWSTR szName,
    _In_ ULONG cchName,
    _Out_opt_ ULONG *pchName,
    _Out_opt_ GUID *pmvid)
{
    const BYTE *Row;
    HRESULT hr;

    hr = m_Image.GetRow(MdModule, 1, &Row);
    if (FAILED(hr))
        return hr;

    if (pmvid)
    {
        const GUID *Mvid;

        hr = m_Image.GetGuid(m_Image.Column(MdModule, Row, 2), &Mvid);
        if (FAILED(hr))
            return hr;
        *pmvid = *Mvid;
    }

    if (szName || pchName)
    {
        PCSTR Name;

        hr = m_Image.RowString(MdModule, Row, 1, &Name);
        if (SUCCEEDED(hr))
            hr = MdCopyName(Name, szName, cchName, pchName);
    }

    return hr;
}

STDMETHODIMP
MdScope::GetModuleFromScope(
    _Out_ mdModule *pmd)
{
    *pmd = TokenFromRid(1, mdtModule);
    return S_OK;
}

STDMETHODIMP
MdScope::GetTypeDefProps(
    _In_ mdTypeDef td,
    _Out_writes_opt_(cchTypeDef) LPWSTR szTypeDef,
    _In_ ULONG cchTypeDef,
    _Out_opt_ ULONG *pchTypeDef,
    _Out_opt_ DWORD *pdwTypeDefFlags,
    _Out_opt_ mdToken *ptkExtends)
{
    const BYTE *Row;
    HRESULT hr;
    HRESULT NameResult = S_OK;

    if (TypeFromToken(td) != mdtTypeDef)
        return S_FALSE;

    if (td == mdtTypeDef)
    {
        if (pdwTypeDefFlags)
            *pdwTypeDefFlags = 0;
        if (ptkExtends)
            *ptkExtends = mdtTypeRef;
        if (pchTypeDef)
            *pchTypeDef = 1;
        if (szTypeDef && cchTypeDef)
            *szTypeDef = 0;
        return S_OK;
    }

    hr = m_Image.GetRow(MdTypeDef, RidFromToken(td), &Row);
    if (FAILED(hr))
        return hr;

    if (szTypeDef || pchTypeDef)
    {
        PCSTR Name;
        PCSTR Namespace;

        hr = m_Image.RowString(MdTypeDef, Row, TYPEDEF_NAME, &Name);
        if (SUCCEEDED(hr))
            hr = m_Image.RowString(MdTypeDef, Row, TYPEDEF_NAMESPACE, &Namespace);
        if (FAILED(hr))
            return hr;

        NameResult = MdCopyFullName(Namespace, Name, szTypeDef, cchTypeDef, pchTypeDef);
        if (FAILED(NameResult))
            return NameResult;
    }

    if (pdwTypeDefFlags)
        *pdwTypeDefFlags = m_Image.Column(MdTypeDef, Row, TYPEDEF_FLAGS);

    if (ptkExtends)
    {
        mdToken Extends = m_Image.Decode(MdcTypeDefOrRef, m_Image.Column(MdTypeDef, Row, TYPEDEF_EXTENDS), mdtTypeRef);

        *ptkExtends = RidFromToken(Extends) ? Extends : mdtTypeRef;
    }

    return NameResult;
}

STDMETHODIMP
MdScope::GetInterfaceImplProps(
    _In_ mdInterfaceImpl iiImpl,
    _Out_opt_ mdTypeDef *pClass,
    _Out_opt_ mdToken *ptkIface)
{
    const BYTE *Row;
    HRESULT hr;

    hr = m_Image.GetRow(MdInterfaceImpl, RidFromToken(iiImpl), &Row);
    if (FAILED(hr))
        return hr;

    if (pClass)
        *pClass = TokenFromRid(m_Image.Column(MdInterfaceImpl, Row, 0), mdtTypeDef);
    if (ptkIface)
        *ptkIface = m_Image.Decode(MdcTypeDefOrRef, m_Image.Column(MdInterfaceImpl, Row, 1), mdtTypeDef);
    return S_OK;
}

STDMETHODIMP
MdScope::GetTypeRefProps(
    _In_ mdTypeRef tr,
    _Out_opt_ mdToken *ptkResolutionScope,
    _Out_writes_opt_(cchName) LPWSTR szName,
    _In_ ULONG cchName,
    _Out_opt_ ULONG *pchName)
{
    const BYTE *Row;
    HRESULT hr;

    if (TypeFromToken(tr) != mdtTypeRef)
        return S_FALSE;

    if (tr == mdtTypeRef)
    {
        if (ptkResolutionScope)
            *ptkResolutionScope = 0;
        if (pchName)
            *pchName = 1;
        if (szName && cchName)
            *szName = 0;
        return S_OK;
    }

    hr = m_Image.GetRow(MdTypeRef, RidFromToken(tr), &Row);
    if (FAILED(hr))
        return hr;

    if (ptkResolutionScope)
        *ptkResolutionScope = m_Image.Decode(MdcResolutionScope, m_Image.Column(MdTypeRef, Row, 0), 0);

    if (szName || pchName)
    {
        PCSTR Name;
        PCSTR Namespace;

        hr = m_Image.RowString(MdTypeRef, Row, 1, &Name);
        if (SUCCEEDED(hr))
            hr = m_Image.RowString(MdTypeRef, Row, 2, &Namespace);
        if (SUCCEEDED(hr))
            hr = MdCopyFullName(Namespace, Name, szName, cchName, pchName);
    }

    return hr;
}

STDMETHODIMP
MdScope::ResolveTypeRef(
    _In_ mdTypeRef tr,
    _In_ REFIID riid,
    _Outptr_ IUnknown **ppIScope,
    _Out_ mdTypeDef *ptd)
{
    return E_NOTIMPL;
}

/* Methods or fields of a type, optionally by name, skipping deleted entries when the image has any */
HRESULT
MdScope::EnumChildren(
    _Inout_ HCORENUM *Enum,
    _In_ mdTypeDef Type,
    _In_ ULONG ListColumn,
    _In_ ULONG ChildTable,
    _In_ BOOL ByName,
    _In_opt_ PCSTR Name,
    _In_ ULONG NameColumn,
    _In_ USHORT DeletedFlag,
    _Out_writes_opt_(Max) mdToken *Tokens,
    _In_ ULONG Max,
    _Out_opt_ ULONG *Fetched)
{
    ULONG TokenType = (ChildTable == MdMethod) ? mdtMethodDef : mdtFieldDef;
    ULONG FlagsColumn = (ChildTable == MdMethod) ? METHOD_FLAGS : 0;
    PMD_ENUM Current = (PMD_ENUM)*Enum;
    HRESULT hr = S_OK;

    if (!Current)
    {
        MdTokenList List;
        ULONG Start;
        ULONG End;
        ULONG Position;
        BOOL CheckDeleted = !ByName && DeletedFlag && m_Image.HasDeletedNames();

        hr = m_Image.ListRange(MdTypeDef, ListColumn, ChildTable, RidFromToken(MdTypeOrModule(Type)), &Start, &End);
        if (FAILED(hr))
            goto Exit;

        if (!ByName && !CheckDeleted && !m_Image.HasPointerTable(ChildTable))
        {
            hr = MdEnumCreateRange(TokenType, Start, End, &Current);
        }
        else
        {
            for (Position = Start; Position < End; Position++)
            {
                const BYTE *Row;
                PCSTR RowName;
                ULONG Rid;

                hr = m_Image.ListItem(ChildTable, Position, &Rid);
                if (FAILED(hr))
                    goto Exit;

                if (Name || CheckDeleted)
                {
                    hr = m_Image.GetRow(ChildTable, Rid, &Row);
                    if (SUCCEEDED(hr))
                        hr = m_Image.RowString(ChildTable, Row, NameColumn, &RowName);
                    if (FAILED(hr))
                        goto Exit;

                    if (Name && strcmp(RowName, Name))
                        continue;
                    if (CheckDeleted &&
                        (m_Image.Column(ChildTable, Row, FlagsColumn) & DeletedFlag) &&
                        !strncmp(RowName, "_Deleted", 8))
                    {
                        continue;
                    }
                }

                hr = List.Append(TokenType | Rid);
                if (FAILED(hr))
                    goto Exit;
            }
            hr = MdEnumCreateList(TokenType, List, &Current);
        }

        if (FAILED(hr))
            goto Exit;
        *Enum = Current;
    }

    hr = MdEnumFetch(Current, Max, Tokens, Fetched);

Exit:
    MdEnumDestroyIfEmpty(Enum);
    return hr;
}

STDMETHODIMP
MdScope::EnumMembers(
    _Inout_ HCORENUM *phEnum,
    _In_ mdTypeDef cl,
    _Out_writes_opt_(cMax) mdToken *rMembers,
    _In_ ULONG cMax,
    _Out_opt_ ULONG *pcTokens)
{
    return EnumMembersWithName(phEnum, cl, NULL, rMembers, cMax, pcTokens);
}

STDMETHODIMP
MdScope::EnumMembersWithName(
    _Inout_ HCORENUM *phEnum,
    _In_ mdTypeDef cl,
    _In_opt_ LPCWSTR szName,
    _Out_writes_opt_(cMax) mdToken *rMembers,
    _In_ ULONG cMax,
    _Out_opt_ ULONG *pcTokens)
{
    PMD_ENUM Enum = (PMD_ENUM)*phEnum;
    PSTR Name = NULL;
    HRESULT hr = S_OK;

    if (!Enum)
    {
        static const ULONG Tables[2] = { MdMethod, MdField };
        static const ULONG Columns[2][2] = { { TYPEDEF_METHODS, METHOD_NAME }, { TYPEDEF_FIELDS, 1 } };
        MdTokenList List;
        ULONG Kind;

        if (szName)
        {
            Name = MdToUtf8(szName);
            if (!Name)
            {
                hr = E_OUTOFMEMORY;
                goto Exit;
            }
        }

        /* Methods come first, then fields */
        for (Kind = 0; Kind < 2; Kind++)
        {
            ULONG Start;
            ULONG End;
            ULONG Position;

            hr = m_Image.ListRange(MdTypeDef, Columns[Kind][0], Tables[Kind], RidFromToken(MdTypeOrModule(cl)), &Start, &End);
            if (FAILED(hr))
                goto Exit;

            for (Position = Start; Position < End; Position++)
            {
                ULONG Rid;

                hr = m_Image.ListItem(Tables[Kind], Position, &Rid);
                if (FAILED(hr))
                    goto Exit;

                if (Name)
                {
                    const BYTE *Row;
                    PCSTR RowName;

                    hr = m_Image.GetRow(Tables[Kind], Rid, &Row);
                    if (SUCCEEDED(hr))
                        hr = m_Image.RowString(Tables[Kind], Row, Columns[Kind][1], &RowName);
                    if (FAILED(hr))
                        goto Exit;
                    if (strcmp(RowName, Name))
                        continue;
                }

                hr = List.Append((Tables[Kind] << 24) | Rid);
                if (FAILED(hr))
                    goto Exit;
            }
        }

        hr = MdEnumCreateList(mdtMethodDef, List, &Enum);
        if (FAILED(hr))
            goto Exit;
        *phEnum = Enum;
    }

    hr = MdEnumFetch(Enum, cMax, rMembers, pcTokens);

Exit:
    MdFree(Name);
    MdEnumDestroyIfEmpty(phEnum);
    return hr;
}

STDMETHODIMP
MdScope::EnumMethods(
    _Inout_ HCORENUM *phEnum,
    _In_ mdTypeDef cl,
    _Out_writes_opt_(cMax) mdMethodDef *rMethods,
    _In_ ULONG cMax,
    _Out_opt_ ULONG *pcTokens)
{
    return EnumChildren(phEnum, cl, TYPEDEF_METHODS, MdMethod, FALSE, NULL, METHOD_NAME, MD_METHOD_RT_SPECIAL_NAME, rMethods, cMax, pcTokens);
}

STDMETHODIMP
MdScope::EnumMethodsWithName(
    _Inout_ HCORENUM *phEnum,
    _In_ mdTypeDef cl,
    _In_opt_ LPCWSTR szName,
    _Out_writes_opt_(cMax) mdMethodDef *rMethods,
    _In_ ULONG cMax,
    _Out_opt_ ULONG *pcTokens)
{
    PSTR Name = NULL;
    HRESULT hr;

    if (!*phEnum && szName)
    {
        Name = MdToUtf8(szName);
        if (!Name)
            return E_OUTOFMEMORY;
    }

    hr = EnumChildren(phEnum, cl, TYPEDEF_METHODS, MdMethod, TRUE, Name, METHOD_NAME, 0, rMethods, cMax, pcTokens);
    MdFree(Name);
    return hr;
}

STDMETHODIMP
MdScope::EnumFields(
    _Inout_ HCORENUM *phEnum,
    _In_ mdTypeDef cl,
    _Out_writes_opt_(cMax) mdFieldDef *rFields,
    _In_ ULONG cMax,
    _Out_opt_ ULONG *pcTokens)
{
    return EnumChildren(phEnum, cl, TYPEDEF_FIELDS, MdField, FALSE, NULL, 1, MD_FIELD_RT_SPECIAL_NAME, rFields, cMax, pcTokens);
}

STDMETHODIMP
MdScope::EnumFieldsWithName(
    _Inout_ HCORENUM *phEnum,
    _In_ mdTypeDef cl,
    _In_opt_ LPCWSTR szName,
    _Out_writes_opt_(cMax) mdFieldDef *rFields,
    _In_ ULONG cMax,
    _Out_opt_ ULONG *pcTokens)
{
    PSTR Name = NULL;
    HRESULT hr;

    if (!*phEnum && szName)
    {
        Name = MdToUtf8(szName);
        if (!Name)
            return E_OUTOFMEMORY;
    }

    hr = EnumChildren(phEnum, cl, TYPEDEF_FIELDS, MdField, TRUE, Name, 1, 0, rFields, cMax, pcTokens);
    MdFree(Name);
    return hr;
}

STDMETHODIMP
MdScope::EnumParams(
    _Inout_ HCORENUM *phEnum,
    _In_ mdMethodDef mb,
    _Out_writes_opt_(cMax) mdParamDef *rParams,
    _In_ ULONG cMax,
    _Out_opt_ ULONG *pcTokens)
{
    PMD_ENUM Enum = (PMD_ENUM)*phEnum;
    HRESULT hr = S_OK;

    if (!Enum)
    {
        ULONG Start;
        ULONG End;

        hr = m_Image.ListRange(MdMethod, METHOD_PARAMS, MdParam, RidFromToken(mb), &Start, &End);
        if (FAILED(hr))
            goto Exit;

        if (!m_Image.HasPointerTable(MdParam))
        {
            hr = MdEnumCreateRange(mdtParamDef, Start, End, &Enum);
        }
        else
        {
            MdTokenList List;
            ULONG Position;

            for (Position = Start; Position < End; Position++)
            {
                ULONG Rid;

                hr = m_Image.ListItem(MdParam, Position, &Rid);
                if (SUCCEEDED(hr))
                    hr = List.Append(TokenFromRid(Rid, mdtParamDef));
                if (FAILED(hr))
                    goto Exit;
            }
            hr = MdEnumCreateList(mdtParamDef, List, &Enum);
        }

        if (FAILED(hr))
            goto Exit;
        *phEnum = Enum;
    }

    hr = MdEnumFetch(Enum, cMax, rParams, pcTokens);

Exit:
    MdEnumDestroyIfEmpty(phEnum);
    return hr;
}

STDMETHODIMP
MdScope::EnumMemberRefs(
    _Inout_ HCORENUM *phEnum,
    _In_ mdToken tkParent,
    _Out_writes_opt_(cMax) mdMemberRef *rMemberRefs,
    _In_ ULONG cMax,
    _Out_opt_ ULONG *pcTokens)
{
    PMD_ENUM Enum = (PMD_ENUM)*phEnum;
    HRESULT hr = S_OK;

    if (!Enum)
    {
        mdToken Parent = MdTypeOrModule(tkParent);
        MdTokenList List;
        ULONG Rid;

        for (Rid = 1; Rid <= m_Image.Rows(MdMemberRef); Rid++)
        {
            const BYTE *Row;

            hr = m_Image.GetRow(MdMemberRef, Rid, &Row);
            if (FAILED(hr))
                goto Exit;
            if (m_Image.Decode(MdcMemberRefParent, m_Image.Column(MdMemberRef, Row, 0), mdtTypeDef) != Parent)
                continue;
            hr = List.Append(TokenFromRid(Rid, mdtMemberRef));
            if (FAILED(hr))
                goto Exit;
        }

        hr = MdEnumCreateList(mdtMemberRef, List, &Enum);
        if (FAILED(hr))
            goto Exit;
        *phEnum = Enum;
    }

    hr = MdEnumFetch(Enum, cMax, rMemberRefs, pcTokens);

Exit:
    MdEnumDestroyIfEmpty(phEnum);
    return hr;
}

STDMETHODIMP
MdScope::EnumMethodImpls(
    _Inout_ HCORENUM *phEnum,
    _In_ mdTypeDef td,
    _Out_writes_opt_(cMax) mdToken *rMethodBody,
    _Out_writes_opt_(cMax) mdToken *rMethodDecl,
    _In_ ULONG cMax,
    _Out_opt_ ULONG *pcTokens)
{
    PMD_ENUM Enum = (PMD_ENUM)*phEnum;
    HRESULT hr = S_OK;
    ULONG Count;
    ULONG Index;

    if (!Enum)
    {
        MdTokenList Rows;
        MdTokenList List;

        hr = m_Image.FindRows(MdMethodImpl, 0, RidFromToken(td), Rows);
        for (Index = 0; SUCCEEDED(hr) && Index < Rows.Count(); Index++)
        {
            const BYTE *Row;

            hr = m_Image.GetRow(MdMethodImpl, Rows.At(Index), &Row);
            if (SUCCEEDED(hr))
                hr = List.Append(m_Image.Decode(MdcMethodDefOrRef, m_Image.Column(MdMethodImpl, Row, 1), 0));
            if (SUCCEEDED(hr))
                hr = List.Append(m_Image.Decode(MdcMethodDefOrRef, m_Image.Column(MdMethodImpl, Row, 2), 0));
        }
        if (SUCCEEDED(hr))
            hr = MdEnumCreateList(MD_ENUM_METHOD_IMPL, List, &Enum);
        if (FAILED(hr))
            goto Exit;
        *phEnum = Enum;
    }

    /* The list holds body and declaration pairs */
    Count = (Enum->Current < Enum->End) ? Enum->End - Enum->Current : 0;
    if (Count > 2 * cMax)
        Count = 2 * cMax;
    for (Index = 0; Index < Count / 2; Index++)
    {
        rMethodBody[Index] = Enum->Tokens[Enum->Current++];
        rMethodDecl[Index] = Enum->Tokens[Enum->Current++];
    }
    if (pcTokens)
        *pcTokens = Count / 2;
    hr = Count ? S_OK : S_FALSE;

Exit:
    MdEnumDestroyIfEmpty(phEnum);
    return hr;
}

STDMETHODIMP
MdScope::EnumPermissionSets(
    _Inout_ HCORENUM *phEnum,
    _In_ mdToken tk,
    _In_ DWORD dwActions,
    _Out_writes_opt_(cMax) mdPermission *rPermission,
    _In_ ULONG cMax,
    _Out_opt_ ULONG *pcTokens)
{
    PMD_ENUM Enum = (PMD_ENUM)*phEnum;
    HRESULT hr = S_OK;

    if (!Enum)
    {
        ULONG Type = TypeFromToken(tk);
        BOOL MatchParent = FALSE;
        ULONG Start = 1;
        ULONG End = m_Image.Rows(MdDeclSecurity) + 1;

        if (tk && Type != mdtTypeDef && Type != mdtMethodDef && Type != mdtAssembly)
        {
            if (pcTokens)
                *pcTokens = 0;
            hr = S_FALSE;
            goto Exit;
        }

        if (RidFromToken(tk))
        {
            if (m_Image.IsSorted(MdDeclSecurity))
            {
                hr = m_Image.FindRange(MdDeclSecurity, 1, m_Image.Encode(MdcHasDeclSecurity, tk), &Start, &End);
                if (FAILED(hr))
                    goto Exit;
            }
            else
            {
                MatchParent = TRUE;
            }
        }

        if ((dwActions & 0x1F) || MatchParent || m_Image.HasDeletedNames())
        {
            MdTokenList List;
            ULONG Rid;

            for (Rid = Start; Rid < End; Rid++)
            {
                const BYTE *Row;
                mdToken Parent;

                hr = m_Image.GetRow(MdDeclSecurity, Rid, &Row);
                if (FAILED(hr))
                    goto Exit;

                Parent = m_Image.Decode(MdcHasDeclSecurity, m_Image.Column(MdDeclSecurity, Row, 1), mdtTypeDef);
                if (MatchParent && Parent != tk)
                    continue;
                if (!RidFromToken(Parent))
                    continue;
                if ((dwActions & 0x1F) && (DWORD)(LONG)(SHORT)m_Image.Column(MdDeclSecurity, Row, 0) != dwActions)
                    continue;

                hr = List.Append(TokenFromRid(Rid, mdtPermission));
                if (FAILED(hr))
                    goto Exit;
            }
            hr = MdEnumCreateList(mdtPermission, List, &Enum);
        }
        else
        {
            hr = MdEnumCreateRange(mdtPermission, Start, End, &Enum);
        }

        if (FAILED(hr))
            goto Exit;
        *phEnum = Enum;
    }

    hr = MdEnumFetch(Enum, cMax, rPermission, pcTokens);

Exit:
    MdEnumDestroyIfEmpty(phEnum);
    return hr;
}

/* Skips one type in a signature; returns bytes used or 0 when malformed */
static
ULONG
MdSigSkipType(
    _In_reads_bytes_(Size) const BYTE *Sig,
    _In_ ULONG Size)
{
    ULONG Used = 0;
    ULONG Value;
    ULONG Count;
    ULONG Step;
    BYTE Element;

    for (;;)
    {
        if (Used >= Size)
            return 0;
        Element = Sig[Used++];

        switch (Element)
        {
            case ELEMENT_TYPE_PTR:
            case ELEMENT_TYPE_BYREF:
            case ELEMENT_TYPE_SZARRAY:
            case ELEMENT_TYPE_PINNED:
                continue;

            case ELEMENT_TYPE_CMOD_REQD:
            case ELEMENT_TYPE_CMOD_OPT:
                Step = MdSigUncompress(Sig + Used, Size - Used, &Value);
                if (!Step)
                    return 0;
                Used += Step;
                continue;

            case ELEMENT_TYPE_VALUETYPE:
            case ELEMENT_TYPE_CLASS:
            case ELEMENT_TYPE_VAR:
            case ELEMENT_TYPE_MVAR:
                Step = MdSigUncompress(Sig + Used, Size - Used, &Value);
                return Step ? Used + Step : 0;

            case ELEMENT_TYPE_GENERICINST:
                Step = MdSigSkipType(Sig + Used, Size - Used);
                if (!Step)
                    return 0;
                Used += Step;
                Step = MdSigUncompress(Sig + Used, Size - Used, &Count);
                if (!Step)
                    return 0;
                Used += Step;
                while (Count--)
                {
                    Step = MdSigSkipType(Sig + Used, Size - Used);
                    if (!Step)
                        return 0;
                    Used += Step;
                }
                return Used;

            case ELEMENT_TYPE_ARRAY:
            {
                ULONG Rank;
                ULONG Index;

                Step = MdSigSkipType(Sig + Used, Size - Used);
                if (!Step)
                    return 0;
                Used += Step;
                Step = MdSigUncompress(Sig + Used, Size - Used, &Rank);
                if (!Step)
                    return 0;
                Used += Step;
                if (Rank == 0)
                    return Used;
                for (Index = 0; Index < 2; Index++)
                {
                    Step = MdSigUncompress(Sig + Used, Size - Used, &Count);
                    if (!Step)
                        return 0;
                    Used += Step;
                    while (Count--)
                    {
                        Step = MdSigUncompress(Sig + Used, Size - Used, &Value);
                        if (!Step)
                            return 0;
                        Used += Step;
                    }
                }
                return Used;
            }

            case ELEMENT_TYPE_FNPTR:
            {
                ULONG Params;

                if (Used >= Size)
                    return 0;
                Used++;
                Step = MdSigUncompress(Sig + Used, Size - Used, &Params);
                if (!Step)
                    return 0;
                Used += Step;
                for (Params++; Params; Params--)
                {
                    Step = MdSigSkipType(Sig + Used, Size - Used);
                    if (!Step)
                        return 0;
                    Used += Step;
                }
                return Used;
            }

            default:
                return Used;
        }
    }
}

/* Drops everything from the vararg sentinel on and fixes the argument count */
static
HRESULT
MdSigFixedPart(
    _In_reads_bytes_(Size) const BYTE *Sig,
    _In_ ULONG Size,
    _Outptr_ BYTE **Fixed,
    _Out_ ULONG *FixedSize)
{
    ULONG Used = 1;
    ULONG Params;
    ULONG Fixed1;
    ULONG Step;
    ULONG Count;
    ULONG ArgsStart;
    BYTE *Result;

    *Fixed = NULL;
    *FixedSize = 0;

    Step = MdSigUncompress(Sig + Used, Size - Used, &Params);
    if (!Step)
        return MD_E_BAD_SIGNATURE;
    Used += Step;
    ArgsStart = Used;

    Step = MdSigSkipType(Sig + Used, Size - Used);
    if (!Step)
        return MD_E_BAD_SIGNATURE;
    Used += Step;

    for (Count = 0; Count < Params; Count++)
    {
        if (Used < Size && Sig[Used] == ELEMENT_TYPE_SENTINEL)
            break;
        Step = MdSigSkipType(Sig + Used, Size - Used);
        if (!Step)
            return MD_E_BAD_SIGNATURE;
        Used += Step;
    }
    Fixed1 = Count;

    Result = (BYTE *)HeapAlloc(GetProcessHeap(), 0, Size + 4);
    if (!Result)
        return E_OUTOFMEMORY;

    /* Calling convention, new count, then the return type and fixed arguments */
    Result[0] = Sig[0];
    if (Fixed1 < 0x80)
    {
        Result[1] = (BYTE)Fixed1;
        Step = 1;
    }
    else if (Fixed1 < 0x4000)
    {
        Result[1] = (BYTE)(0x80 | (Fixed1 >> 8));
        Result[2] = (BYTE)Fixed1;
        Step = 2;
    }
    else
    {
        Result[1] = (BYTE)(0xC0 | (Fixed1 >> 24));
        Result[2] = (BYTE)(Fixed1 >> 16);
        Result[3] = (BYTE)(Fixed1 >> 8);
        Result[4] = (BYTE)Fixed1;
        Step = 4;
    }
    CopyMemory(Result + 1 + Step, Sig + ArgsStart, Used - ArgsStart);

    *Fixed = Result;
    *FixedSize = 1 + Step + Used - ArgsStart;
    return S_OK;
}

/* Windows indexes members by owner and name once a file has more than a handful of them */
BOOL
MdScope::UsesMemberIndex() const
{
    return m_Image.Rows(MdMethod) + m_Image.Rows(MdField) + 1 > 25;
}

/* The indexed lookup sees the newest entry first: fields from last to first, then methods likewise */
HRESULT
MdScope::FindMemberIndexed(
    _In_ mdTypeDef Type,
    _In_ PCSTR Name,
    _In_reads_bytes_opt_(SigSize) PCCOR_SIGNATURE Sig,
    _In_ ULONG SigSize,
    _Out_ mdToken *Member)
{
    static const ULONG Tables[2] = { MdField, MdMethod };
    static const ULONG Lists[2] = { TYPEDEF_FIELDS, TYPEDEF_METHODS };
    static const ULONG NameColumns[2] = { 1, METHOD_NAME };
    static const ULONG SigColumns[2] = { 2, METHOD_SIGNATURE };
    static const ULONG FlagColumns[2] = { 0, METHOD_FLAGS };
    ULONG Kind;
    HRESULT hr;

    if (RidFromToken(Type) == 0 || RidFromToken(Type) > m_Image.Rows(MdTypeDef))
        return MD_E_RECORD_NOTFOUND;

    for (Kind = 0; Kind < 2; Kind++)
    {
        ULONG Table = Tables[Kind];
        ULONG Start;
        ULONG End;
        ULONG Position;

        hr = m_Image.ListRange(MdTypeDef, Lists[Kind], Table, RidFromToken(Type), &Start, &End);
        if (FAILED(hr))
            return hr;

        for (Position = End; Position > Start; Position--)
        {
            const BYTE *Row;
            PCSTR RowName;
            ULONG Rid;

            hr = m_Image.ListItem(Table, Position - 1, &Rid);
            if (SUCCEEDED(hr))
                hr = m_Image.GetRow(Table, Rid, &Row);
            if (SUCCEEDED(hr))
                hr = m_Image.RowString(Table, Row, NameColumns[Kind], &RowName);
            if (FAILED(hr))
                return hr;

            if (!(m_Image.Column(Table, Row, FlagColumns[Kind]) & MD_MEMBER_ACCESS_MASK) || strcmp(RowName, Name))
                continue;

            if (Sig)
            {
                const BYTE *RowSig;
                ULONG RowSigSize;

                hr = m_Image.RowBlob(Table, Row, SigColumns[Kind], &RowSig, &RowSigSize);
                if (FAILED(hr))
                    return hr;
                if (!SigSize || RowSigSize != SigSize || memcmp(RowSig, Sig, SigSize))
                    continue;
            }

            *Member = (Table << 24) | Rid;
            return S_OK;
        }
    }

    return MD_E_RECORD_NOTFOUND;
}

HRESULT
MdScope::FindMethodUtf8(
    _In_ mdTypeDef Type,
    _In_ PCSTR Name,
    _In_reads_bytes_opt_(SigSize) PCCOR_SIGNATURE Sig,
    _In_ ULONG SigSize,
    _Out_ mdMethodDef *Method)
{
    BYTE *Fixed = NULL;
    ULONG Start;
    ULONG End;
    ULONG Position;
    HRESULT hr;

    if (SigSize && (Sig[0] & 0x0F) == MD_CALLCONV_VARARG)
    {
        hr = MdSigFixedPart(Sig, SigSize, &Fixed, &SigSize);
        if (FAILED(hr))
            return hr;
        Sig = Fixed;
    }

    *Method = mdtMethodDef;
    if (UsesMemberIndex())
    {
        hr = FindMemberIndexed(Type, Name, Sig, SigSize, Method);
        goto Exit;
    }

    hr = m_Image.ListRange(MdTypeDef, TYPEDEF_METHODS, MdMethod, RidFromToken(Type), &Start, &End);
    if (FAILED(hr))
        goto Exit;

    hr = MD_E_RECORD_NOTFOUND;
    for (Position = Start; Position < End; Position++)
    {
        const BYTE *Row;
        PCSTR RowName;
        ULONG Rid;
        HRESULT Step;

        Step = m_Image.ListItem(MdMethod, Position, &Rid);
        if (SUCCEEDED(Step) && Rid)
            Step = m_Image.GetRow(MdMethod, Rid, &Row);
        if (SUCCEEDED(Step) && Rid)
            Step = m_Image.RowString(MdMethod, Row, METHOD_NAME, &RowName);
        if (FAILED(Step))
        {
            hr = Step;
            goto Exit;
        }
        if (!Rid || strcmp(RowName, Name))
            continue;

        if (SigSize && Sig)
        {
            const BYTE *RowSig;
            ULONG RowSigSize;

            Step = m_Image.RowBlob(MdMethod, Row, METHOD_SIGNATURE, &RowSig, &RowSigSize);
            if (FAILED(Step))
            {
                hr = Step;
                goto Exit;
            }
            if (RowSigSize != SigSize || memcmp(RowSig, Sig, SigSize))
                continue;
        }

        /* Compiler-controlled members are never found by name */
        if (m_Image.Column(MdMethod, Row, METHOD_FLAGS) & MD_MEMBER_ACCESS_MASK)
        {
            *Method = TokenFromRid(Rid, mdtMethodDef);
            hr = S_OK;
            goto Exit;
        }
    }

Exit:
    MdFree(Fixed);
    return hr;
}

HRESULT
MdScope::FindFieldUtf8(
    _In_ mdTypeDef Type,
    _In_ PCSTR Name,
    _In_reads_bytes_opt_(SigSize) PCCOR_SIGNATURE Sig,
    _In_ ULONG SigSize,
    _Out_ mdFieldDef *Field)
{
    ULONG Start;
    ULONG End;
    ULONG Position;
    HRESULT hr;

    *Field = mdtFieldDef;
    if (UsesMemberIndex())
        return FindMemberIndexed(Type, Name, Sig, SigSize, Field);

    hr = m_Image.ListRange(MdTypeDef, TYPEDEF_FIELDS, MdField, RidFromToken(Type), &Start, &End);
    if (FAILED(hr))
        return hr;

    for (Position = Start; Position < End; Position++)
    {
        const BYTE *Row;
        PCSTR RowName;
        ULONG Rid;

        hr = m_Image.ListItem(MdField, Position, &Rid);
        if (FAILED(hr))
            return hr;
        if (!Rid)
            continue;

        hr = m_Image.GetRow(MdField, Rid, &Row);
        if (SUCCEEDED(hr))
            hr = m_Image.RowString(MdField, Row, 1, &RowName);
        if (FAILED(hr))
            return hr;
        if (strcmp(RowName, Name))
            continue;

        if (SigSize && Sig)
        {
            const BYTE *RowSig;
            ULONG RowSigSize;

            hr = m_Image.RowBlob(MdField, Row, 2, &RowSig, &RowSigSize);
            if (FAILED(hr))
                return hr;
            if (RowSigSize != SigSize || memcmp(RowSig, Sig, SigSize))
                continue;
        }

        if (m_Image.Column(MdField, Row, 0) & MD_MEMBER_ACCESS_MASK)
        {
            *Field = TokenFromRid(Rid, mdtFieldDef);
            return S_OK;
        }
    }

    *Field = mdtFieldDef;
    return MD_E_RECORD_NOTFOUND;
}

STDMETHODIMP
MdScope::FindMember(
    _In_ mdTypeDef td,
    _In_ LPCWSTR szName,
    _In_reads_bytes_opt_(cbSigBlob) PCCOR_SIGNATURE pvSigBlob,
    _In_ ULONG cbSigBlob,
    _Out_ mdToken *pmb)
{
    HRESULT hr = FindMethod(td, szName, pvSigBlob, cbSigBlob, pmb);

    if (hr == MD_E_RECORD_NOTFOUND)
        hr = FindField(td, szName, pvSigBlob, cbSigBlob, pmb);
    return hr;
}

STDMETHODIMP
MdScope::FindMethod(
    _In_ mdTypeDef td,
    _In_ LPCWSTR szName,
    _In_reads_bytes_opt_(cbSigBlob) PCCOR_SIGNATURE pvSigBlob,
    _In_ ULONG cbSigBlob,
    _Out_ mdMethodDef *pmb)
{
    PSTR Name;
    HRESULT hr;

    if (!szName)
        return E_INVALIDARG;

    Name = MdToUtf8(szName);
    if (!Name)
        return E_OUTOFMEMORY;

    hr = FindMethodUtf8(MdTypeOrModule(td), Name, pvSigBlob, cbSigBlob, pmb);
    MdFree(Name);
    return hr;
}

STDMETHODIMP
MdScope::FindField(
    _In_ mdTypeDef td,
    _In_ LPCWSTR szName,
    _In_reads_bytes_opt_(cbSigBlob) PCCOR_SIGNATURE pvSigBlob,
    _In_ ULONG cbSigBlob,
    _Out_ mdFieldDef *pmb)
{
    PSTR Name;
    HRESULT hr;

    if (!szName)
        return E_INVALIDARG;

    Name = MdToUtf8(szName);
    if (!Name)
        return E_OUTOFMEMORY;

    hr = FindFieldUtf8(MdTypeOrModule(td), Name, pvSigBlob, cbSigBlob, pmb);
    MdFree(Name);
    return hr;
}

STDMETHODIMP
MdScope::FindMemberRef(
    _In_ mdTypeRef td,
    _In_ LPCWSTR szName,
    _In_reads_bytes_opt_(cbSigBlob) PCCOR_SIGNATURE pvSigBlob,
    _In_ ULONG cbSigBlob,
    _Out_ mdMemberRef *pmr)
{
    PSTR Name;
    HRESULT hr = MD_E_RECORD_NOTFOUND;
    ULONG Rid;

    if (!szName || !pmr)
        return MD_E_RECORD_NOTFOUND;

    Name = MdToUtf8(szName);
    if (!Name)
        return E_OUTOFMEMORY;

    if (RidFromToken(td) == 0)
        td = MD_MODULE_TYPE;

    *pmr = mdtMemberRef;
    for (Rid = 1; Rid <= m_Image.Rows(MdMemberRef); Rid++)
    {
        const BYTE *Row;
        PCSTR RowName;

        hr = m_Image.GetRow(MdMemberRef, Rid, &Row);
        if (FAILED(hr))
            break;
        hr = MD_E_RECORD_NOTFOUND;

        if (m_Image.Decode(MdcMemberRefParent, m_Image.Column(MdMemberRef, Row, 0), mdtTypeDef) != td)
            continue;

        if (*Name)
        {
            hr = m_Image.RowString(MdMemberRef, Row, 1, &RowName);
            if (FAILED(hr))
                break;
            hr = MD_E_RECORD_NOTFOUND;
            if (strcmp(RowName, Name))
                continue;
        }

        if (cbSigBlob && pvSigBlob)
        {
            const BYTE *RowSig;
            ULONG RowSigSize;

            hr = m_Image.RowBlob(MdMemberRef, Row, 2, &RowSig, &RowSigSize);
            if (FAILED(hr))
                break;
            hr = MD_E_RECORD_NOTFOUND;
            if (RowSigSize != cbSigBlob || memcmp(RowSig, pvSigBlob, cbSigBlob))
                continue;
        }

        *pmr = TokenFromRid(Rid, mdtMemberRef);
        hr = S_OK;
        break;
    }

    MdFree(Name);
    return hr;
}

STDMETHODIMP
MdScope::GetMethodProps(
    _In_ mdMethodDef mb,
    _Out_opt_ mdTypeDef *pClass,
    _Out_writes_opt_(cchMethod) LPWSTR szMethod,
    _In_ ULONG cchMethod,
    _Out_opt_ ULONG *pchMethod,
    _Out_opt_ DWORD *pdwAttr,
    _Out_opt_ PCCOR_SIGNATURE *ppvSigBlob,
    _Out_opt_ ULONG *pcbSigBlob,
    _Out_opt_ ULONG *pulCodeRVA,
    _Out_opt_ DWORD *pdwImplFlags)
{
    const BYTE *Row;
    HRESULT hr;

    hr = m_Image.GetRow(MdMethod, RidFromToken(mb), &Row);
    if (FAILED(hr))
        return hr;

    if (pClass)
    {
        hr = m_Image.FindMethodParent(mb, pClass);
        if (FAILED(hr))
            return hr;
        if (*pClass == MD_MODULE_TYPE)
            *pClass = mdtTypeDef;
    }

    if (ppvSigBlob || pcbSigBlob)
    {
        const BYTE *Sig;
        ULONG SigSize;

        hr = m_Image.RowBlob(MdMethod, Row, METHOD_SIGNATURE, &Sig, &SigSize);
        if (FAILED(hr))
            return hr;
        if (ppvSigBlob)
            *ppvSigBlob = Sig;
        if (pcbSigBlob)
            *pcbSigBlob = SigSize;
    }

    if (pdwAttr)
        *pdwAttr = m_Image.Column(MdMethod, Row, METHOD_FLAGS);
    if (pulCodeRVA)
        *pulCodeRVA = m_Image.Column(MdMethod, Row, METHOD_RVA);
    if (pdwImplFlags)
        *pdwImplFlags = m_Image.Column(MdMethod, Row, METHOD_IMPLFLAGS);

    if (szMethod || pchMethod)
    {
        PCSTR Name;

        hr = m_Image.RowString(MdMethod, Row, METHOD_NAME, &Name);
        if (SUCCEEDED(hr))
            hr = MdCopyName(Name, szMethod, cchMethod, pchMethod);
    }

    return hr;
}

STDMETHODIMP
MdScope::GetMemberRefProps(
    _In_ mdMemberRef mr,
    _Out_opt_ mdToken *ptk,
    _Out_writes_opt_(cchMember) LPWSTR szMember,
    _In_ ULONG cchMember,
    _Out_opt_ ULONG *pchMember,
    _Out_opt_ PCCOR_SIGNATURE *ppvSigBlob,
    _Out_opt_ ULONG *pbSig)
{
    const BYTE *Row;
    HRESULT hr;

    hr = m_Image.GetRow(MdMemberRef, RidFromToken(mr), &Row);
    if (FAILED(hr))
        return hr;

    if (ptk)
    {
        *ptk = m_Image.Decode(MdcMemberRefParent, m_Image.Column(MdMemberRef, Row, 0), mdtTypeDef);
        if (*ptk == MD_MODULE_TYPE)
            *ptk = mdtTypeDef;
    }

    if (ppvSigBlob || pbSig)
    {
        const BYTE *Sig;
        ULONG SigSize;

        hr = m_Image.RowBlob(MdMemberRef, Row, 2, &Sig, &SigSize);
        if (FAILED(hr))
            return hr;
        if (ppvSigBlob)
            *ppvSigBlob = Sig;
        if (pbSig)
            *pbSig = SigSize;
    }

    if (szMember || pchMember)
    {
        PCSTR Name;

        hr = m_Image.RowString(MdMemberRef, Row, 1, &Name);
        if (SUCCEEDED(hr))
            hr = MdCopyName(Name, szMember, cchMember, pchMember);
    }

    return hr;
}

/* Properties or events of a type, through its PropertyMap or EventMap row */
HRESULT
MdScope::EnumMapped(
    _Inout_ HCORENUM *Enum,
    _In_ mdTypeDef Type,
    _In_ ULONG MapTable,
    _In_ ULONG ChildTable,
    _Out_writes_opt_(Max) mdToken *Tokens,
    _In_ ULONG Max,
    _Out_opt_ ULONG *Fetched)
{
    ULONG TokenType = ChildTable << 24;
    PMD_ENUM Current = (PMD_ENUM)*Enum;
    HRESULT hr = S_OK;

    if (!Current)
    {
        BOOL CheckDeleted = m_Image.HasDeletedNames();
        ULONG Start = 0;
        ULONG End = 0;
        ULONG Map;

        hr = m_Image.FindMapFor(MapTable, RidFromToken(Type), &Map);
        if (FAILED(hr))
            goto Exit;

        if (Map)
        {
            ULONG Limit = m_Image.Rows(ChildTable) + 1;

            hr = m_Image.ListRange(MapTable, 1, ChildTable, Map, &Start, &End);
            if (FAILED(hr))
                goto Exit;
            if (!Start)
                Start = 1;
            if (End > Limit)
                End = Limit;
            if (Start > End)
                Start = End;
        }

        if (m_Image.HasPointerTable(ChildTable) || CheckDeleted)
        {
            MdTokenList List;
            ULONG Position;

            for (Position = Start; Position < End; Position++)
            {
                ULONG Rid;

                hr = m_Image.ListItem(ChildTable, Position, &Rid);
                if (FAILED(hr))
                    goto Exit;

                if (CheckDeleted)
                {
                    const BYTE *Row;
                    PCSTR Name;

                    hr = m_Image.GetRow(ChildTable, Rid, &Row);
                    if (SUCCEEDED(hr))
                        hr = m_Image.RowString(ChildTable, Row, 1, &Name);
                    if (FAILED(hr))
                        goto Exit;
                    if ((m_Image.Column(ChildTable, Row, 0) & MD_PROPERTY_RT_SPECIAL_NAME) && !strncmp(Name, "_Deleted", 8))
                        continue;
                }

                hr = List.Append(TokenType | Rid);
                if (FAILED(hr))
                    goto Exit;
            }
            hr = MdEnumCreateList(TokenType, List, &Current);
        }
        else
        {
            hr = MdEnumCreateRange(TokenType, Start, End, &Current);
        }

        if (FAILED(hr))
            goto Exit;
        *Enum = Current;
    }

    hr = MdEnumFetch(Current, Max, Tokens, Fetched);

Exit:
    MdEnumDestroyIfEmpty(Enum);
    return hr;
}

STDMETHODIMP
MdScope::EnumProperties(
    _Inout_ HCORENUM *phEnum,
    _In_ mdTypeDef td,
    _Out_writes_opt_(cMax) mdProperty *rProperties,
    _In_ ULONG cMax,
    _Out_opt_ ULONG *pcProperties)
{
    if (RidFromToken(td) == 0)
    {
        if (pcProperties)
            *pcProperties = 0;
        MdEnumDestroyIfEmpty(phEnum);
        return S_FALSE;
    }

    return EnumMapped(phEnum, td, MdPropertyMap, MdProperty, rProperties, cMax, pcProperties);
}

STDMETHODIMP
MdScope::EnumEvents(
    _Inout_ HCORENUM *phEnum,
    _In_ mdTypeDef td,
    _Out_writes_opt_(cMax) mdEvent *rEvents,
    _In_ ULONG cMax,
    _Out_opt_ ULONG *pcEvents)
{
    return EnumMapped(phEnum, td, MdEventMap, MdEvent, rEvents, cMax, pcEvents);
}

STDMETHODIMP
MdScope::GetEventProps(
    _In_ mdEvent ev,
    _Out_opt_ mdTypeDef *pClass,
    _Out_writes_opt_(cchEvent) LPWSTR szEvent,
    _In_ ULONG cchEvent,
    _Out_opt_ ULONG *pchEvent,
    _Out_opt_ DWORD *pdwEventFlags,
    _Out_opt_ mdToken *ptkEventType,
    _Out_opt_ mdMethodDef *pmdAddOn,
    _Out_opt_ mdMethodDef *pmdRemoveOn,
    _Out_opt_ mdMethodDef *pmdFire,
    _Out_writes_opt_(cMax) mdMethodDef *rmdOtherMethod,
    _In_ ULONG cMax,
    _Out_opt_ ULONG *pcOtherMethod)
{
    MdTokenList Semantics;
    const BYTE *Row;
    ULONG Others = 0;
    ULONG Index;
    HRESULT hr;

    hr = m_Image.GetRow(MdEvent, RidFromToken(ev), &Row);
    if (FAILED(hr))
        return hr;

    if (pClass)
    {
        hr = m_Image.FindEventParent(ev, pClass);
        if (FAILED(hr))
            return hr;
    }

    if (pdwEventFlags)
        *pdwEventFlags = m_Image.Column(MdEvent, Row, 0);
    if (ptkEventType)
        *ptkEventType = m_Image.Decode(MdcTypeDefOrRef, m_Image.Column(MdEvent, Row, 2), mdtTypeDef);
    if (pmdAddOn)
        *pmdAddOn = mdtMethodDef;
    if (pmdRemoveOn)
        *pmdRemoveOn = mdtMethodDef;
    if (pmdFire)
        *pmdFire = mdtMethodDef;

    hr = m_Image.FindSemantics(ev, Semantics);
    if (FAILED(hr))
        return hr;

    for (Index = 0; Index < Semantics.Count(); Index++)
    {
        const BYTE *Semantic;
        mdMethodDef Method;

        hr = m_Image.GetRow(MdMethodSemantics, Semantics.At(Index), &Semantic);
        if (FAILED(hr))
            return hr;

        Method = TokenFromRid(m_Image.Column(MdMethodSemantics, Semantic, 1), mdtMethodDef);
        switch (m_Image.Column(MdMethodSemantics, Semantic, 0))
        {
            case MD_SEMANTIC_OTHER:
                if (Others < cMax)
                    rmdOtherMethod[Others] = Method;
                Others++;
                break;
            case MD_SEMANTIC_ADD_ON:
                if (pmdAddOn)
                    *pmdAddOn = Method;
                break;
            case MD_SEMANTIC_REMOVE_ON:
                if (pmdRemoveOn)
                    *pmdRemoveOn = Method;
                break;
            case MD_SEMANTIC_FIRE:
                if (pmdFire)
                    *pmdFire = Method;
                break;
        }
    }

    if (pcOtherMethod)
        *pcOtherMethod = Others;

    if (szEvent || pchEvent)
    {
        PCSTR Name;

        hr = m_Image.RowString(MdEvent, Row, 1, &Name);
        if (SUCCEEDED(hr))
            hr = MdCopyName(Name, szEvent, cchEvent, pchEvent);
    }

    return hr;
}

STDMETHODIMP
MdScope::EnumMethodSemantics(
    _Inout_ HCORENUM *phEnum,
    _In_ mdMethodDef mb,
    _Out_writes_opt_(cMax) mdToken *rEventProp,
    _In_ ULONG cMax,
    _Out_opt_ ULONG *pcEventProp)
{
    PMD_ENUM Enum = (PMD_ENUM)*phEnum;
    HRESULT hr = S_OK;

    if (!Enum)
    {
        MdTokenList List;
        ULONG Rid;

        for (Rid = 1; Rid <= m_Image.Rows(MdMethodSemantics); Rid++)
        {
            const BYTE *Row;

            hr = m_Image.GetRow(MdMethodSemantics, Rid, &Row);
            if (FAILED(hr))
                goto Exit;
            if (TokenFromRid(m_Image.Column(MdMethodSemantics, Row, 1), mdtMethodDef) != mb)
                continue;
            hr = List.Append(m_Image.Decode(MdcHasSemantic, m_Image.Column(MdMethodSemantics, Row, 2), 0));
            if (FAILED(hr))
                goto Exit;
        }

        hr = MdEnumCreateList(0xFFFFFFFF, List, &Enum);
        if (FAILED(hr))
            goto Exit;
        *phEnum = Enum;
    }

    hr = MdEnumFetch(Enum, cMax, rEventProp, pcEventProp);

Exit:
    MdEnumDestroyIfEmpty(phEnum);
    return hr;
}

STDMETHODIMP
MdScope::GetMethodSemantics(
    _In_ mdMethodDef mb,
    _In_ mdToken tkEventProp,
    _Out_ DWORD *pdwSemanticsFlags)
{
    MdTokenList Semantics;
    ULONG Index;
    HRESULT hr;

    *pdwSemanticsFlags = 0;
    hr = m_Image.FindSemantics(tkEventProp, Semantics);
    if (FAILED(hr))
        return hr;

    for (Index = 0; Index < Semantics.Count(); Index++)
    {
        const BYTE *Row;

        hr = m_Image.GetRow(MdMethodSemantics, Semantics.At(Index), &Row);
        if (FAILED(hr))
            return hr;
        if (TokenFromRid(m_Image.Column(MdMethodSemantics, Row, 1), mdtMethodDef) == mb)
        {
            *pdwSemanticsFlags = m_Image.Column(MdMethodSemantics, Row, 0);
            return S_OK;
        }
    }

    return MD_E_RECORD_NOTFOUND;
}

STDMETHODIMP
MdScope::GetClassLayout(
    _In_ mdTypeDef td,
    _Out_opt_ DWORD *pdwPackSize,
    _Out_writes_opt_(cMax) COR_FIELD_OFFSET *rFieldOffset,
    _In_ ULONG cMax,
    _Out_opt_ ULONG *pcFieldOffset,
    _Out_opt_ ULONG *pulClassSize)
{
    BOOL Found = FALSE;
    ULONG Layout;
    ULONG Count = 0;
    ULONG Start;
    ULONG End;
    ULONG Position;
    HRESULT hr;

    hr = m_Image.FindFirstRow(MdClassLayout, 2, RidFromToken(td), &Layout);
    if (FAILED(hr))
        return hr;

    if (Layout)
    {
        const BYTE *Row;

        hr = m_Image.GetRow(MdClassLayout, Layout, &Row);
        if (FAILED(hr))
            return hr;
        if (pdwPackSize)
            *pdwPackSize = m_Image.Column(MdClassLayout, Row, 0);
        if (pulClassSize)
            *pulClassSize = m_Image.Column(MdClassLayout, Row, 1);
        Found = TRUE;
    }
    else
    {
        if (pdwPackSize)
            *pdwPackSize = 0;
        if (pulClassSize)
            *pulClassSize = 0;
    }

    if (!rFieldOffset && !pcFieldOffset)
        return Found ? S_OK : MD_E_RECORD_NOTFOUND;

    hr = m_Image.ListRange(MdTypeDef, TYPEDEF_FIELDS, MdField, RidFromToken(td), &Start, &End);
    if (FAILED(hr))
        return hr;

    for (Position = Start; Position < End; Position++)
    {
        ULONG Rid;
        ULONG Offset = 0xFFFFFFFF;
        ULONG FieldLayout;

        hr = m_Image.ListItem(MdField, Position, &Rid);
        if (FAILED(hr))
            return hr;

        hr = m_Image.FindFirstRow(MdFieldLayout, 1, Rid, &FieldLayout);
        if (FAILED(hr))
            return hr;
        if (FieldLayout)
        {
            const BYTE *Row;

            hr = m_Image.GetRow(MdFieldLayout, FieldLayout, &Row);
            if (FAILED(hr))
                return hr;
            Offset = m_Image.Column(MdFieldLayout, Row, 0);
            Found = TRUE;
        }

        if (Count < cMax && rFieldOffset)
        {
            rFieldOffset[Count].ridOfField = TokenFromRid(Rid, mdtFieldDef);
            rFieldOffset[Count].ulOffset = Offset;
        }
        Count++;
    }

    if (!Found)
        return MD_E_RECORD_NOTFOUND;
    if (pcFieldOffset)
        *pcFieldOffset = Count;
    return S_OK;
}

STDMETHODIMP
MdScope::GetFieldMarshal(
    _In_ mdToken tk,
    _Out_ PCCOR_SIGNATURE *ppvNativeType,
    _Out_ ULONG *pcbNativeType)
{
    const BYTE *Row;
    ULONG Rid;
    HRESULT hr;

    hr = m_Image.FindFirstRow(MdFieldMarshal, 0, m_Image.Encode(MdcHasFieldMarshal, tk), &Rid);
    if (FAILED(hr))
        return hr;
    if (!Rid)
        return MD_E_RECORD_NOTFOUND;

    hr = m_Image.GetRow(MdFieldMarshal, Rid, &Row);
    if (FAILED(hr))
        return hr;
    return m_Image.RowBlob(MdFieldMarshal, Row, 1, ppvNativeType, pcbNativeType);
}

STDMETHODIMP
MdScope::GetRVA(
    _In_ mdToken tk,
    _Out_opt_ ULONG *pulCodeRVA,
    _Out_opt_ DWORD *pdwImplFlags)
{
    const BYTE *Row;
    ULONG Rid;
    HRESULT hr;

    if (TypeFromToken(tk) == mdtMethodDef)
    {
        if (tk == mdtMethodDef)
        {
            if (pulCodeRVA)
                *pulCodeRVA = 0;
            if (pdwImplFlags)
                *pdwImplFlags = 0;
            return S_OK;
        }

        hr = m_Image.GetRow(MdMethod, RidFromToken(tk), &Row);
        if (FAILED(hr))
            return hr;
        if (pulCodeRVA)
            *pulCodeRVA = m_Image.Column(MdMethod, Row, METHOD_RVA);
        if (pdwImplFlags)
            *pdwImplFlags = m_Image.Column(MdMethod, Row, METHOD_IMPLFLAGS);
        return S_OK;
    }

    hr = m_Image.FindFirstRow(MdFieldRva, 1, RidFromToken(tk), &Rid);
    if (FAILED(hr))
        return hr;
    if (!Rid)
    {
        if (pulCodeRVA)
            *pulCodeRVA = 0;
        return MD_E_RECORD_NOTFOUND;
    }

    hr = m_Image.GetRow(MdFieldRva, Rid, &Row);
    if (FAILED(hr))
        return hr;
    if (pulCodeRVA)
        *pulCodeRVA = m_Image.Column(MdFieldRva, Row, 0);
    if (pdwImplFlags)
        *pdwImplFlags = 0;
    return S_OK;
}

STDMETHODIMP
MdScope::GetPermissionSetProps(
    _In_ mdPermission pm,
    _Out_opt_ DWORD *pdwAction,
    _Out_opt_ const void **ppvPermission,
    _Out_opt_ ULONG *pcbPermission)
{
    const BYTE *Row;
    HRESULT hr;

    hr = m_Image.GetRow(MdDeclSecurity, RidFromToken(pm), &Row);
    if (FAILED(hr))
        return hr;

    if (pdwAction)
        *pdwAction = (DWORD)(LONG)(SHORT)m_Image.Column(MdDeclSecurity, Row, 0);
    if (ppvPermission)
    {
        const BYTE *Data;
        ULONG Size;

        hr = m_Image.RowBlob(MdDeclSecurity, Row, 2, &Data, &Size);
        *ppvPermission = Data;
        *pcbPermission = Size;
    }

    return hr;
}

STDMETHODIMP
MdScope::GetSigFromToken(
    _In_ mdSignature mdSig,
    _Out_ PCCOR_SIGNATURE *ppvSig,
    _Out_ ULONG *pcbSig)
{
    const BYTE *Row;
    HRESULT hr;

    hr = m_Image.GetRow(MdStandAloneSig, RidFromToken(mdSig), &Row);
    if (FAILED(hr))
        return hr;
    return m_Image.RowBlob(MdStandAloneSig, Row, 0, ppvSig, pcbSig);
}

STDMETHODIMP
MdScope::GetModuleRefProps(
    _In_ mdModuleRef mur,
    _Out_writes_opt_(cchName) LPWSTR szName,
    _In_ ULONG cchName,
    _Out_opt_ ULONG *pchName)
{
    const BYTE *Row;
    PCSTR Name;
    HRESULT hr;

    hr = m_Image.GetRow(MdModuleRef, RidFromToken(mur), &Row);
    if (FAILED(hr) || (!szName && !pchName))
        return hr;

    hr = m_Image.RowString(MdModuleRef, Row, 0, &Name);
    if (FAILED(hr))
        return hr;
    return MdCopyName(Name, szName, cchName, pchName);
}

STDMETHODIMP
MdScope::EnumModuleRefs(
    _Inout_ HCORENUM *phEnum,
    _Out_writes_opt_(cmax) mdModuleRef *rModuleRefs,
    _In_ ULONG cmax,
    _Out_opt_ ULONG *pcModuleRefs)
{
    return EnumAll(phEnum, MdModuleRef, rModuleRefs, cmax, pcModuleRefs);
}

STDMETHODIMP
MdScope::GetTypeSpecFromToken(
    _In_ mdTypeSpec typespec,
    _Out_ PCCOR_SIGNATURE *ppvSig,
    _Out_ ULONG *pcbSig)
{
    const BYTE *Row;
    HRESULT hr;

    hr = m_Image.GetRow(MdTypeSpec, RidFromToken(typespec), &Row);
    if (FAILED(hr))
        return hr;
    return m_Image.RowBlob(MdTypeSpec, Row, 0, ppvSig, pcbSig);
}

STDMETHODIMP
MdScope::GetNameFromToken(
    _In_ mdToken tk,
    _Out_ MDUTF8CSTR *pszUtf8NamePtr)
{
    ULONG Table = TypeFromToken(tk) >> 24;
    const BYTE *Row;
    ULONG Column;
    HRESULT hr;

    switch (Table)
    {
        case MdModule: Column = 1; break;
        case MdTypeRef: Column = 1; break;
        case MdTypeDef: Column = TYPEDEF_NAME; break;
        case MdField: Column = 1; break;
        case MdMethod: Column = METHOD_NAME; break;
        case MdParam: Column = 2; break;
        case MdMemberRef: Column = 1; break;
        case MdEvent: Column = 1; break;
        case MdProperty: Column = 1; break;
        case MdModuleRef: Column = 0; break;
        default: return E_INVALIDARG;
    }

    hr = m_Image.GetRow(Table, RidFromToken(tk), &Row);
    if (FAILED(hr))
        return hr;

    hr = m_Image.RowString(Table, Row, Column, pszUtf8NamePtr);
    if (FAILED(hr))
        *pszUtf8NamePtr = NULL;
    return hr;
}

STDMETHODIMP
MdScope::EnumUnresolvedMethods(
    _Inout_ HCORENUM *phEnum,
    _Out_writes_opt_(cMax) mdToken *rMethods,
    _In_ ULONG cMax,
    _Out_opt_ ULONG *pcTokens)
{
    return E_NOTIMPL;
}

STDMETHODIMP
MdScope::GetUserString(
    _In_ mdString stk,
    _Out_writes_opt_(cchString) LPWSTR szString,
    _In_ ULONG cchString,
    _Out_opt_ ULONG *pchString)
{
    const BYTE *Data;
    ULONG Size;
    ULONG Bytes;
    HRESULT hr;

    hr = m_Image.GetUserStringBlob(RidFromToken(stk), &Data, &Size);
    if (FAILED(hr))
        return hr;

    /* The blob is UTF-16 plus one trailing flag byte */
    if ((Size & 1) == 0)
        return MD_E_FILE_CORRUPT;

    Bytes = Size - 1;
    if (pchString)
        *pchString = Bytes / 2;

    if (szString && cchString)
    {
        ULONG Room = cchString * 2;

        CopyMemory(szString, Data, Bytes < Room ? Bytes : Room);
        if (Room < Bytes)
        {
            szString[cchString - 1] = 0;
            hr = MD_S_TRUNCATION;
        }
    }

    return hr;
}

STDMETHODIMP
MdScope::GetPinvokeMap(
    _In_ mdToken tk,
    _Out_opt_ DWORD *pdwMappingFlags,
    _Out_writes_opt_(cchImportName) LPWSTR szImportName,
    _In_ ULONG cchImportName,
    _Out_opt_ ULONG *pchImportName,
    _Out_opt_ mdModuleRef *pmrImportDLL)
{
    const BYTE *Row;
    ULONG Rid;
    HRESULT hr;

    hr = m_Image.FindFirstRow(MdImplMap, 1, m_Image.Encode(MdcMemberForwarded, tk), &Rid);
    if (FAILED(hr))
        return hr;
    if (!Rid)
        return MD_E_RECORD_NOTFOUND;

    hr = m_Image.GetRow(MdImplMap, Rid, &Row);
    if (FAILED(hr))
        return hr;

    if (pdwMappingFlags)
        *pdwMappingFlags = m_Image.Column(MdImplMap, Row, 0);
    if (pmrImportDLL)
        *pmrImportDLL = TokenFromRid(m_Image.Column(MdImplMap, Row, 3), mdtModuleRef);

    if (szImportName || pchImportName)
    {
        PCSTR Name;

        hr = m_Image.RowString(MdImplMap, Row, 2, &Name);
        if (SUCCEEDED(hr))
            hr = MdCopyName(Name, szImportName, cchImportName, pchImportName);
    }

    return hr;
}

STDMETHODIMP
MdScope::EnumSignatures(
    _Inout_ HCORENUM *phEnum,
    _Out_writes_opt_(cmax) mdSignature *rSignatures,
    _In_ ULONG cmax,
    _Out_opt_ ULONG *pcSignatures)
{
    return EnumAll(phEnum, MdStandAloneSig, rSignatures, cmax, pcSignatures);
}

STDMETHODIMP
MdScope::EnumTypeSpecs(
    _Inout_ HCORENUM *phEnum,
    _Out_writes_opt_(cmax) mdTypeSpec *rTypeSpecs,
    _In_ ULONG cmax,
    _Out_opt_ ULONG *pcTypeSpecs)
{
    return EnumAll(phEnum, MdTypeSpec, rTypeSpecs, cmax, pcTypeSpecs);
}

STDMETHODIMP
MdScope::EnumUserStrings(
    _Inout_ HCORENUM *phEnum,
    _Out_writes_opt_(cmax) mdString *rStrings,
    _In_ ULONG cmax,
    _Out_opt_ ULONG *pcStrings)
{
    PMD_ENUM Enum = (PMD_ENUM)*phEnum;
    HRESULT hr = S_OK;

    if (!Enum)
    {
        MdTokenList List;
        ULONG Offset = 0;

        /* Every non-empty entry of the heap, in heap order */
        while (m_Image.IsValidUserStringOffset(Offset))
        {
            ULONG Length;
            ULONG Used;

            hr = m_Image.UserStringEntry(Offset, &Length, &Used);
            if (FAILED(hr))
                goto Exit;

            if (Length)
            {
                hr = List.Append(TokenFromRid(Offset, mdtString));
                if (FAILED(hr))
                    goto Exit;
            }
            Offset += Used + Length;
        }

        hr = MdEnumCreateList(mdtString, List, &Enum);
        if (FAILED(hr))
            goto Exit;
        *phEnum = Enum;
    }

    hr = MdEnumFetch(Enum, cmax, rStrings, pcStrings);

Exit:
    MdEnumDestroyIfEmpty(phEnum);
    return hr;
}

STDMETHODIMP
MdScope::GetParamForMethodIndex(
    _In_ mdMethodDef md,
    _In_ ULONG ulParamSeq,
    _Out_ mdParamDef *ppd)
{
    ULONG Start;
    ULONG End;
    ULONG Position;
    HRESULT hr;

    hr = m_Image.ListRange(MdMethod, METHOD_PARAMS, MdParam, RidFromToken(md), &Start, &End);
    if (FAILED(hr))
        return hr;

    for (Position = Start; Position < End; Position++)
    {
        const BYTE *Row;
        ULONG Rid;

        hr = m_Image.ListItem(MdParam, Position, &Rid);
        if (SUCCEEDED(hr))
            hr = m_Image.GetRow(MdParam, Rid, &Row);
        if (FAILED(hr))
            return hr;

        if (m_Image.Column(MdParam, Row, 1) == ulParamSeq)
        {
            *ppd = TokenFromRid(Rid, mdtParamDef);
            return S_OK;
        }
    }

    return MD_E_RECORD_NOTFOUND;
}

STDMETHODIMP
MdScope::EnumCustomAttributes(
    _Inout_ HCORENUM *phEnum,
    _In_ mdToken tk,
    _In_ mdToken tkType,
    _Out_writes_opt_(cMax) mdCustomAttribute *rCustomAttributes,
    _In_ ULONG cMax,
    _Out_opt_ ULONG *pcCustomAttributes)
{
    PMD_ENUM Enum = (PMD_ENUM)*phEnum;
    HRESULT hr = S_OK;

    if (!Enum)
    {
        ULONG Start = 1;
        ULONG End = m_Image.Rows(MdCustomAttribute) + 1;
        BOOL MatchParent = FALSE;

        if (RidFromToken(tk) == 0)
        {
            hr = MdEnumCreateRange(mdtCustomAttribute, Start, End, &Enum);
        }
        else
        {
            if (m_Image.IsSorted(MdCustomAttribute))
            {
                hr = m_Image.FindRange(MdCustomAttribute, 0, m_Image.Encode(MdcHasCustomAttribute, tk), &Start, &End);
                if (FAILED(hr))
                    goto Exit;
            }
            else
            {
                MatchParent = TRUE;
            }

            if (!MatchParent && RidFromToken(tkType) == 0)
            {
                hr = MdEnumCreateRange(mdtCustomAttribute, Start, End, &Enum);
            }
            else
            {
                MdTokenList List;
                ULONG Rid;

                for (Rid = Start; Rid < End; Rid++)
                {
                    const BYTE *Row;

                    hr = m_Image.GetRow(MdCustomAttribute, Rid, &Row);
                    if (FAILED(hr))
                        goto Exit;
                    if (MatchParent &&
                        m_Image.Decode(MdcHasCustomAttribute, m_Image.Column(MdCustomAttribute, Row, 0), mdtMethodDef) != tk)
                    {
                        continue;
                    }
                    if (RidFromToken(tkType) &&
                        m_Image.Decode(MdcCustomAttributeType, m_Image.Column(MdCustomAttribute, Row, 1), 0) != tkType)
                    {
                        continue;
                    }
                    hr = List.Append(TokenFromRid(Rid, mdtCustomAttribute));
                    if (FAILED(hr))
                        goto Exit;
                }
                hr = MdEnumCreateList(mdtCustomAttribute, List, &Enum);
            }
        }

        if (FAILED(hr))
            goto Exit;
        *phEnum = Enum;
    }

    hr = MdEnumFetch(Enum, cMax, rCustomAttributes, pcCustomAttributes);

Exit:
    MdEnumDestroyIfEmpty(phEnum);
    return hr;
}

STDMETHODIMP
MdScope::GetCustomAttributeProps(
    _In_ mdCustomAttribute cv,
    _Out_opt_ mdToken *ptkObj,
    _Out_opt_ mdToken *ptkType,
    _Out_opt_ const void **ppBlob,
    _Out_opt_ ULONG *pcbSize)
{
    const BYTE *Row;
    HRESULT hr;

    hr = m_Image.GetRow(MdCustomAttribute, RidFromToken(cv), &Row);
    if (FAILED(hr))
        return hr;

    if (ptkObj)
        *ptkObj = m_Image.Decode(MdcHasCustomAttribute, m_Image.Column(MdCustomAttribute, Row, 0), mdtMethodDef);
    if (ptkType)
        *ptkType = m_Image.Decode(MdcCustomAttributeType, m_Image.Column(MdCustomAttribute, Row, 1), 0);
    if (ppBlob)
    {
        const BYTE *Data;
        ULONG Size;

        hr = m_Image.RowBlob(MdCustomAttribute, Row, 2, &Data, &Size);
        *ppBlob = Data;
        *pcbSize = Size;
    }

    return hr;
}

STDMETHODIMP
MdScope::FindTypeRef(
    _In_ mdToken tkResolutionScope,
    _In_ LPCWSTR szName,
    _Out_ mdTypeRef *ptr)
{
    PCSTR Namespace;
    PCSTR Name;
    PSTR FullName;
    HRESULT hr = MD_E_RECORD_NOTFOUND;
    ULONG Rid;

    FullName = MdToUtf8(szName);
    if (!FullName)
        return E_OUTOFMEMORY;

    MdSplitName(FullName, &Namespace, &Name);
    if (!Namespace)
        Namespace = "";

    *ptr = mdtTypeRef;
    for (Rid = 1; Rid <= m_Image.Rows(MdTypeRef); Rid++)
    {
        const BYTE *Row;
        PCSTR RowName;
        PCSTR RowNamespace;
        mdToken Scope;

        hr = m_Image.GetRow(MdTypeRef, Rid, &Row);
        if (FAILED(hr))
            break;
        hr = MD_E_RECORD_NOTFOUND;

        Scope = m_Image.Decode(MdcResolutionScope, m_Image.Column(MdTypeRef, Row, 0), 0);
        if (RidFromToken(Scope) ? Scope != tkResolutionScope : RidFromToken(tkResolutionScope) != 0)
            continue;

        hr = m_Image.RowString(MdTypeRef, Row, 2, &RowNamespace);
        if (SUCCEEDED(hr))
            hr = m_Image.RowString(MdTypeRef, Row, 1, &RowName);
        if (FAILED(hr))
            break;
        hr = MD_E_RECORD_NOTFOUND;

        if (strcmp(RowNamespace, Namespace) || strcmp(RowName, Name))
            continue;

        *ptr = TokenFromRid(Rid, mdtTypeRef);
        hr = S_OK;
        break;
    }

    MdFree(FullName);
    return hr;
}

STDMETHODIMP
MdScope::GetMemberProps(
    _In_ mdToken mb,
    _Out_opt_ mdTypeDef *pClass,
    _Out_writes_opt_(cchMember) LPWSTR szMember,
    _In_ ULONG cchMember,
    _Out_opt_ ULONG *pchMember,
    _Out_opt_ DWORD *pdwAttr,
    _Out_opt_ PCCOR_SIGNATURE *ppvSigBlob,
    _Out_opt_ ULONG *pcbSigBlob,
    _Out_opt_ ULONG *pulCodeRVA,
    _Out_opt_ DWORD *pdwImplFlags,
    _Out_opt_ DWORD *pdwCPlusTypeFlag,
    _Out_opt_ UVCP_CONSTANT *ppValue,
    _Out_opt_ ULONG *pcchValue)
{
    if (TypeFromToken(mb) == mdtMethodDef)
        return GetMethodProps(mb, pClass, szMember, cchMember, pchMember, pdwAttr, ppvSigBlob, pcbSigBlob, pulCodeRVA, pdwImplFlags);

    return GetFieldProps(mb, pClass, szMember, cchMember, pchMember, pdwAttr, ppvSigBlob, pcbSigBlob, pdwCPlusTypeFlag, ppValue, pcchValue);
}

/* Default value of a field, parameter or property; ELEMENT_TYPE_VOID when there is none */
HRESULT
MdScope::GetConstant(
    _In_ mdToken Parent,
    _Out_opt_ DWORD *Type,
    _Out_opt_ UVCP_CONSTANT *Value,
    _Out_opt_ ULONG *Chars)
{
    const BYTE *Row;
    ULONG Rid;
    DWORD ElementType;
    HRESULT hr;

    hr = m_Image.FindConstant(Parent, &Rid);
    if (FAILED(hr))
        return hr;

    if (Chars)
        *Chars = 0;

    if (!Rid)
    {
        if (Type)
            *Type = ELEMENT_TYPE_VOID;
        if (Value)
            *Value = NULL;
        return S_OK;
    }

    hr = m_Image.GetRow(MdConstant, Rid, &Row);
    if (FAILED(hr))
        return hr;

    ElementType = m_Image.Column(MdConstant, Row, 0);
    if (Type)
        *Type = ElementType;

    if (Value)
    {
        const BYTE *Data;
        ULONG Size;

        hr = m_Image.RowBlob(MdConstant, Row, 2, &Data, &Size);
        *Value = Data;
        if (FAILED(hr))
            return hr;
        if (Chars && ElementType == MD_ELEMENT_STRING)
            *Chars = Size / 2;
    }

    return S_OK;
}

STDMETHODIMP
MdScope::GetFieldProps(
    _In_ mdFieldDef mb,
    _Out_opt_ mdTypeDef *pClass,
    _Out_writes_opt_(cchField) LPWSTR szField,
    _In_ ULONG cchField,
    _Out_opt_ ULONG *pchField,
    _Out_opt_ DWORD *pdwAttr,
    _Out_opt_ PCCOR_SIGNATURE *ppvSigBlob,
    _Out_opt_ ULONG *pcbSigBlob,
    _Out_opt_ DWORD *pdwCPlusTypeFlag,
    _Out_opt_ UVCP_CONSTANT *ppValue,
    _Out_opt_ ULONG *pcchValue)
{
    const BYTE *Row;
    HRESULT hr;

    hr = m_Image.GetRow(MdField, RidFromToken(mb), &Row);
    if (FAILED(hr))
        return hr;

    if (pClass)
    {
        hr = m_Image.FindFieldParent(mb, pClass);
        if (FAILED(hr))
            return hr;
        if (*pClass == MD_MODULE_TYPE)
            *pClass = mdtTypeDef;
    }

    if (ppvSigBlob || pcbSigBlob)
    {
        const BYTE *Sig;
        ULONG SigSize;

        hr = m_Image.RowBlob(MdField, Row, 2, &Sig, &SigSize);
        if (FAILED(hr))
            return hr;
        if (ppvSigBlob)
            *ppvSigBlob = Sig;
        if (pcbSigBlob)
            *pcbSigBlob = SigSize;
    }

    if (pdwAttr)
        *pdwAttr = m_Image.Column(MdField, Row, 0);

    if (pdwCPlusTypeFlag || ppValue || pcchValue)
    {
        hr = GetConstant(mb, pdwCPlusTypeFlag, ppValue, pcchValue);
        if (FAILED(hr))
            return hr;
    }

    if (szField || pchField)
    {
        PCSTR Name;

        hr = m_Image.RowString(MdField, Row, 1, &Name);
        if (SUCCEEDED(hr))
            hr = MdCopyName(Name, szField, cchField, pchField);
    }

    return hr;
}

STDMETHODIMP
MdScope::GetPropertyProps(
    _In_ mdProperty prop,
    _Out_opt_ mdTypeDef *pClass,
    _Out_writes_opt_(cchProperty) LPWSTR szProperty,
    _In_ ULONG cchProperty,
    _Out_opt_ ULONG *pchProperty,
    _Out_opt_ DWORD *pdwPropFlags,
    _Out_opt_ PCCOR_SIGNATURE *ppvSig,
    _Out_opt_ ULONG *pbSig,
    _Out_opt_ DWORD *pdwCPlusTypeFlag,
    _Out_opt_ UVCP_CONSTANT *ppDefaultValue,
    _Out_opt_ ULONG *pcchDefaultValue,
    _Out_opt_ mdMethodDef *pmdSetter,
    _Out_opt_ mdMethodDef *pmdGetter,
    _Out_writes_opt_(cMax) mdMethodDef *rmdOtherMethod,
    _In_ ULONG cMax,
    _Out_opt_ ULONG *pcOtherMethod)
{
    MdTokenList Semantics;
    const BYTE *Row;
    ULONG Others = 0;
    ULONG Index;
    HRESULT hr;

    hr = m_Image.GetRow(MdProperty, RidFromToken(prop), &Row);
    if (FAILED(hr))
        return hr;

    if (pClass)
    {
        hr = m_Image.FindPropertyParent(prop, pClass);
        if (FAILED(hr))
            return hr;
    }

    if (pdwPropFlags)
        *pdwPropFlags = m_Image.Column(MdProperty, Row, 0);

    if (ppvSig || pbSig)
    {
        const BYTE *Sig;
        ULONG SigSize;

        hr = m_Image.RowBlob(MdProperty, Row, 2, &Sig, &SigSize);
        if (FAILED(hr))
            return hr;
        if (ppvSig)
            *ppvSig = Sig;
        if (pbSig)
            *pbSig = SigSize;
    }

    if (pdwCPlusTypeFlag || ppDefaultValue || pcchDefaultValue)
    {
        hr = GetConstant(prop, pdwCPlusTypeFlag, ppDefaultValue, pcchDefaultValue);
        if (FAILED(hr))
            return hr;
    }

    if (pmdSetter)
        *pmdSetter = mdtMethodDef;
    if (pmdGetter)
        *pmdGetter = mdtMethodDef;

    hr = m_Image.FindSemantics(prop, Semantics);
    if (FAILED(hr))
        return hr;

    for (Index = 0; Index < Semantics.Count(); Index++)
    {
        const BYTE *Semantic;
        mdMethodDef Method;

        hr = m_Image.GetRow(MdMethodSemantics, Semantics.At(Index), &Semantic);
        if (FAILED(hr))
            return hr;

        Method = TokenFromRid(m_Image.Column(MdMethodSemantics, Semantic, 1), mdtMethodDef);
        switch (m_Image.Column(MdMethodSemantics, Semantic, 0))
        {
            case MD_SEMANTIC_SETTER:
                if (pmdSetter)
                    *pmdSetter = Method;
                break;
            case MD_SEMANTIC_GETTER:
                if (pmdGetter)
                    *pmdGetter = Method;
                break;
            case MD_SEMANTIC_OTHER:
                if (Others < cMax)
                    rmdOtherMethod[Others] = Method;
                Others++;
                break;
        }
    }

    if (pcOtherMethod)
        *pcOtherMethod = Others;

    if (szProperty || pchProperty)
    {
        PCSTR Name;

        hr = m_Image.RowString(MdProperty, Row, 1, &Name);
        if (SUCCEEDED(hr))
            hr = MdCopyName(Name, szProperty, cchProperty, pchProperty);
    }

    return hr;
}

STDMETHODIMP
MdScope::GetParamProps(
    _In_ mdParamDef tk,
    _Out_opt_ mdMethodDef *pmd,
    _Out_opt_ ULONG *pulSequence,
    _Out_writes_opt_(cchName) LPWSTR szName,
    _In_ ULONG cchName,
    _Out_opt_ ULONG *pchName,
    _Out_opt_ DWORD *pdwAttr,
    _Out_opt_ DWORD *pdwCPlusTypeFlag,
    _Out_opt_ UVCP_CONSTANT *ppValue,
    _Out_opt_ ULONG *pcchValue)
{
    const BYTE *Row;
    HRESULT hr;

    hr = m_Image.GetRow(MdParam, RidFromToken(tk), &Row);
    if (FAILED(hr))
        return hr;

    if (pmd)
    {
        hr = m_Image.FindParamParent(tk, pmd);
        if (FAILED(hr))
            return hr;
    }

    if (pulSequence)
        *pulSequence = m_Image.Column(MdParam, Row, 1);
    if (pdwAttr)
        *pdwAttr = m_Image.Column(MdParam, Row, 0);

    if (pdwCPlusTypeFlag || ppValue || pcchValue)
    {
        hr = GetConstant(tk, pdwCPlusTypeFlag, ppValue, pcchValue);
        if (FAILED(hr))
            return hr;
    }

    if (szName || pchName)
    {
        PCSTR Name;

        hr = m_Image.RowString(MdParam, Row, 2, &Name);
        if (SUCCEEDED(hr))
            hr = MdCopyName(Name, szName, cchName, pchName);
    }

    return hr;
}

/* Namespace and name of the type an attribute constructor belongs to */
HRESULT
MdScope::GetAttributeTypeName(
    _In_ mdToken Type,
    _Out_ PCSTR *Namespace,
    _Out_ PCSTR *Name)
{
    const BYTE *Row;
    HRESULT hr;

    for (;;)
    {
        if (!m_Image.IsValidToken(Type))
            return MD_E_BAD_IMAGE;

        switch (TypeFromToken(Type))
        {
            case mdtTypeRef:
                hr = m_Image.GetRow(MdTypeRef, RidFromToken(Type), &Row);
                if (SUCCEEDED(hr))
                    hr = m_Image.RowString(MdTypeRef, Row, 1, Name);
                if (SUCCEEDED(hr))
                    hr = m_Image.RowString(MdTypeRef, Row, 2, Namespace);
                return hr;

            case mdtTypeDef:
                hr = m_Image.GetRow(MdTypeDef, RidFromToken(Type), &Row);
                if (SUCCEEDED(hr))
                    hr = m_Image.RowString(MdTypeDef, Row, TYPEDEF_NAME, Name);
                if (SUCCEEDED(hr))
                    hr = m_Image.RowString(MdTypeDef, Row, TYPEDEF_NAMESPACE, Namespace);
                return hr;

            case mdtMethodDef:
                hr = m_Image.FindMethodParent(Type, &Type);
                if (FAILED(hr))
                    return hr;
                break;

            case mdtMemberRef:
                hr = m_Image.GetRow(MdMemberRef, RidFromToken(Type), &Row);
                if (FAILED(hr))
                    return hr;
                Type = m_Image.Decode(MdcMemberRefParent, m_Image.Column(MdMemberRef, Row, 0), mdtTypeDef);
                break;

            default:
                return S_FALSE;
        }
    }
}

STDMETHODIMP
MdScope::GetCustomAttributeByName(
    _In_ mdToken tkObj,
    _In_ LPCWSTR szName,
    _Out_opt_ const void **ppData,
    _Out_opt_ ULONG *pcbData)
{
    ULONG Start = 1;
    ULONG End = m_Image.Rows(MdCustomAttribute) + 1;
    PSTR Wanted;
    HRESULT hr = S_FALSE;
    ULONG Rid;

    Wanted = MdToUtf8(szName);
    if (!Wanted)
        return E_OUTOFMEMORY;

    if (m_Image.IsSorted(MdCustomAttribute))
    {
        hr = m_Image.FindRange(MdCustomAttribute, 0, m_Image.Encode(MdcHasCustomAttribute, tkObj), &Start, &End);
        if (FAILED(hr))
            goto Exit;
        hr = S_FALSE;
    }

    for (Rid = Start; Rid < End; Rid++)
    {
        const BYTE *Row;
        PCSTR Namespace;
        PCSTR Name;
        SIZE_T Length;
        HRESULT Step;

        if (!m_Image.IsValidToken(tkObj))
        {
            hr = MD_E_BAD_IMAGE;
            break;
        }

        Step = m_Image.GetRow(MdCustomAttribute, Rid, &Row);
        if (FAILED(Step))
        {
            hr = Step;
            break;
        }
        if (m_Image.Decode(MdcHasCustomAttribute, m_Image.Column(MdCustomAttribute, Row, 0), mdtMethodDef) != tkObj)
            continue;

        Step = GetAttributeTypeName(m_Image.Decode(MdcCustomAttributeType, m_Image.Column(MdCustomAttribute, Row, 1), 0),
                                    &Namespace,
                                    &Name);
        if (FAILED(Step))
        {
            hr = Step;
            break;
        }
        if (Step != S_OK)
            continue;

        /* Compare "Namespace.Name" without building it */
        Length = strlen(Namespace);
        if (Length)
        {
            if (strncmp(Wanted, Namespace, Length) || Wanted[Length] != '.')
                continue;
            Length++;
        }
        if (strcmp(Wanted + Length, Name))
            continue;

        hr = S_OK;
        if (ppData || pcbData)
        {
            const void *Data;
            ULONG Size;
            const void **DataOut = ppData ? ppData : &Data;
            ULONG *SizeOut = pcbData ? pcbData : &Size;
            const BYTE *Blob;

            hr = m_Image.RowBlob(MdCustomAttribute, Row, 2, &Blob, SizeOut);
            *DataOut = Blob;
        }
        break;
    }

Exit:
    MdFree(Wanted);
    return hr;
}

STDMETHODIMP_(BOOL)
MdScope::IsValidToken(
    _In_ mdToken tk)
{
    if (TypeFromToken(tk) == mdtString)
        return m_Image.IsValidUserStringOffset(RidFromToken(tk));

    return m_Image.IsValidToken(tk);
}

STDMETHODIMP
MdScope::GetNestedClassProps(
    _In_ mdTypeDef tdNestedClass,
    _Out_ mdTypeDef *ptdEnclosingClass)
{
    const BYTE *Row;
    ULONG Rid;
    HRESULT hr;

    if (TypeFromToken(tdNestedClass) != mdtTypeDef)
        return MD_E_INVALID_TOKEN_TYPE;

    hr = m_Image.FindEnclosingClass(RidFromToken(tdNestedClass), &Rid);
    if (FAILED(hr))
        return hr;
    if (!Rid)
        return MD_E_RECORD_NOTFOUND;

    hr = m_Image.GetRow(MdNestedClass, Rid, &Row);
    if (FAILED(hr))
        return hr;

    *ptdEnclosingClass = TokenFromRid(m_Image.Column(MdNestedClass, Row, 1), mdtTypeDef);
    return S_OK;
}

STDMETHODIMP
MdScope::GetNativeCallConvFromSig(
    _In_reads_bytes_(cbSig) const void *pvSig,
    _In_ ULONG cbSig,
    _Out_ ULONG *pCallConv)
{
    *pCallConv = 0x100;
    return E_NOTIMPL;
}

STDMETHODIMP
MdScope::IsGlobal(
    _In_ mdToken pd,
    _Out_ int *pbGlobal)
{
    mdToken Parent = 0;
    HRESULT hr = S_OK;

    if (!IsValidToken(pd))
        return E_INVALIDARG;

    switch (TypeFromToken(pd))
    {
        case mdtTypeDef:
            *pbGlobal = (pd == MD_MODULE_TYPE);
            return S_OK;
        case mdtFieldDef:
            hr = m_Image.FindFieldParent(pd, &Parent);
            break;
        case mdtMethodDef:
            hr = m_Image.FindMethodParent(pd, &Parent);
            break;
        case mdtEvent:
            hr = m_Image.FindEventParent(pd, &Parent);
            break;
        case mdtProperty:
            hr = m_Image.FindPropertyParent(pd, &Parent);
            break;
        default:
            *pbGlobal = 0;
            return S_OK;
    }

    if (FAILED(hr))
        return hr;
    *pbGlobal = (Parent == MD_MODULE_TYPE);
    return S_OK;
}

BOOL
MdScope::HasGenerics() const
{
    return m_Image.SchemaMajor() >= 2 || (m_Image.SchemaMajor() == 1 && m_Image.SchemaMinor() == 1);
}

STDMETHODIMP
MdScope::EnumGenericParams(
    _Inout_ HCORENUM *phEnum,
    _In_ mdToken tk,
    _Out_writes_opt_(cMax) mdGenericParam *rGenericParams,
    _In_ ULONG cMax,
    _Out_opt_ ULONG *pcGenericParams)
{
    mdToken Owner;

    if (!HasGenerics())
    {
        if (pcGenericParams)
            *pcGenericParams = 0;
        MdEnumDestroyIfEmpty(phEnum);
        return S_FALSE;
    }

    Owner = TokenFromRid(RidFromToken(tk), TypeFromToken(tk) == mdtTypeDef ? mdtTypeDef : mdtMethodDef);
    return EnumKeyed(phEnum, mdtGenericParam, MdGenericParam, 2, m_Image.Encode(MdcTypeOrMethodDef, Owner), rGenericParams, cMax, pcGenericParams);
}

STDMETHODIMP
MdScope::GetGenericParamProps(
    _In_ mdGenericParam gp,
    _Out_opt_ ULONG *pulParamSeq,
    _Out_opt_ DWORD *pdwParamFlags,
    _Out_opt_ mdToken *ptOwner,
    _Out_opt_ DWORD *reserved,
    _Out_writes_opt_(cchName) LPWSTR wzname,
    _In_ ULONG cchName,
    _Out_opt_ ULONG *pchName)
{
    const BYTE *Row;
    HRESULT hr;

    if (!HasGenerics())
        return MD_E_INCOMPATIBLE;
    if (TypeFromToken(gp) != mdtGenericParam || RidFromToken(gp) == 0)
        return MD_E_BAD_INPUT_PARAMETER;

    hr = m_Image.GetRow(MdGenericParam, RidFromToken(gp), &Row);
    if (FAILED(hr))
        return hr;

    if (pulParamSeq)
        *pulParamSeq = m_Image.Column(MdGenericParam, Row, 0);
    if (pdwParamFlags)
        *pdwParamFlags = m_Image.Column(MdGenericParam, Row, 1);
    if (ptOwner)
        *ptOwner = m_Image.Decode(MdcTypeOrMethodDef, m_Image.Column(MdGenericParam, Row, 2), 0);

    if (pchName || wzname)
    {
        PCSTR Name;

        hr = m_Image.RowString(MdGenericParam, Row, 3, &Name);
        if (SUCCEEDED(hr))
            hr = MdCopyName(Name, wzname, cchName, pchName);
    }

    return hr;
}

STDMETHODIMP
MdScope::GetMethodSpecProps(
    _In_ mdMethodSpec mi,
    _Out_opt_ mdToken *tkParent,
    _Out_opt_ PCCOR_SIGNATURE *ppvSigBlob,
    _Out_opt_ ULONG *pcbSigBlob)
{
    const BYTE *Row;
    HRESULT hr;

    if (!HasGenerics())
        return MD_E_INCOMPATIBLE;

    hr = m_Image.GetRow(MdMethodSpec, RidFromToken(mi), &Row);
    if (FAILED(hr))
        return hr;

    if (tkParent)
        *tkParent = m_Image.Decode(MdcMethodDefOrRef, m_Image.Column(MdMethodSpec, Row, 0), 0);

    if (ppvSigBlob || pcbSigBlob)
    {
        const BYTE *Sig;
        ULONG SigSize;

        hr = m_Image.RowBlob(MdMethodSpec, Row, 1, &Sig, &SigSize);
        if (SUCCEEDED(hr))
        {
            if (ppvSigBlob)
                *ppvSigBlob = Sig;
            if (pcbSigBlob)
                *pcbSigBlob = SigSize;
        }
    }

    return hr;
}

STDMETHODIMP
MdScope::EnumGenericParamConstraints(
    _Inout_ HCORENUM *phEnum,
    _In_ mdGenericParam tk,
    _Out_writes_opt_(cMax) mdGenericParamConstraint *rGenericParamConstraints,
    _In_ ULONG cMax,
    _Out_opt_ ULONG *pcGenericParamConstraints)
{
    if (TypeFromToken(tk) != mdtGenericParam)
    {
        MdEnumDestroyIfEmpty(phEnum);
        return MD_E_BAD_INPUT_PARAMETER;
    }

    if (!HasGenerics())
    {
        if (pcGenericParamConstraints)
            *pcGenericParamConstraints = 0;
        MdEnumDestroyIfEmpty(phEnum);
        return S_FALSE;
    }

    return EnumKeyed(phEnum,
                     mdtGenericParamConstraint,
                     MdGenericParamConstraint,
                     0,
                     RidFromToken(tk),
                     rGenericParamConstraints,
                     cMax,
                     pcGenericParamConstraints);
}

STDMETHODIMP
MdScope::GetGenericParamConstraintProps(
    _In_ mdGenericParamConstraint gpc,
    _Out_opt_ mdGenericParam *ptGenericParam,
    _Out_opt_ mdToken *ptkConstraintType)
{
    const BYTE *Row;
    HRESULT hr;

    if (!HasGenerics())
        return MD_E_INCOMPATIBLE;
    if (TypeFromToken(gpc) != mdtGenericParamConstraint || RidFromToken(gpc) == 0)
        return MD_E_BAD_INPUT_PARAMETER;

    hr = m_Image.GetRow(MdGenericParamConstraint, RidFromToken(gpc), &Row);
    if (FAILED(hr))
        return hr;

    if (ptGenericParam)
        *ptGenericParam = TokenFromRid(m_Image.Column(MdGenericParamConstraint, Row, 0), mdtGenericParam);
    if (ptkConstraintType)
        *ptkConstraintType = m_Image.Decode(MdcTypeDefOrRef, m_Image.Column(MdGenericParamConstraint, Row, 1), mdtTypeDef);
    return S_OK;
}

STDMETHODIMP
MdScope::GetPEKind(
    _Out_opt_ DWORD *pdwPEKind,
    _Out_opt_ DWORD *pdwMachine)
{
    DWORD PeKind;
    DWORD Machine;
    HRESULT hr = m_Image.GetPeKind(&PeKind, &Machine);

    if (pdwPEKind)
        *pdwPEKind = PeKind;
    if (pdwMachine)
        *pdwMachine = Machine;
    return hr;
}

STDMETHODIMP
MdScope::GetVersionString(
    _Out_writes_opt_(ccBufSize) LPWSTR pwzBuf,
    _In_ DWORD ccBufSize,
    _Out_opt_ DWORD *pccBufSize)
{
    PCSTR Version = m_Image.VersionString();
    HRESULT hr = S_OK;
    int Written = 0;

    if (Version)
    {
        Written = MultiByteToWideChar(CP_UTF8, 0, Version, -1, pwzBuf, ccBufSize);
        if (!Written)
        {
            Written = MultiByteToWideChar(CP_UTF8, 0, Version, -1, pwzBuf, 0);
            if (ccBufSize)
                pwzBuf[ccBufSize - 1] = 0;
            hr = MD_S_TRUNCATION;
        }
    }
    else if (ccBufSize)
    {
        *pwzBuf = 0;
    }

    if (pccBufSize)
        *pccBufSize = Written;
    return hr;
}

STDMETHODIMP
MdScope::EnumMethodSpecs(
    _Inout_ HCORENUM *phEnum,
    _In_ mdToken tk,
    _Out_writes_opt_(cMax) mdMethodSpec *rMethodSpecs,
    _In_ ULONG cMax,
    _Out_opt_ ULONG *pcMethodSpecs)
{
    mdToken Method;

    if (!HasGenerics())
    {
        if (pcMethodSpecs)
            *pcMethodSpecs = 0;
        MdEnumDestroyIfEmpty(phEnum);
        return S_FALSE;
    }

    if (!*phEnum && RidFromToken(tk) == 0)
        return EnumAll(phEnum, MdMethodSpec, rMethodSpecs, cMax, pcMethodSpecs);

    Method = TokenFromRid(RidFromToken(tk), TypeFromToken(tk) == mdtMemberRef ? mdtMemberRef : mdtMethodDef);
    return EnumKeyed(phEnum, mdtMethodSpec, MdMethodSpec, 0, m_Image.Encode(MdcMethodDefOrRef, Method), rMethodSpecs, cMax, pcMethodSpecs);
}
