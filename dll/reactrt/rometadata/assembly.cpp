/*
 * PROJECT:     ReactOS Runtime Metadata
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     IMetaDataAssemblyImport on an opened scope
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "precomp.h"

/* Version numbers and locale; processor and OS lists are always empty */
static
HRESULT
MdFillAssemblyMetadata(
    _In_ const MdImage &Image,
    _In_ ULONG Table,
    _In_ const BYTE *Row,
    _In_ ULONG FirstVersionColumn,
    _In_ ULONG LocaleColumn,
    _Inout_ ASSEMBLYMETADATA *Metadata)
{
    PCSTR Locale;
    HRESULT hr;

    Metadata->usMajorVersion = (USHORT)Image.Column(Table, Row, FirstVersionColumn);
    Metadata->usMinorVersion = (USHORT)Image.Column(Table, Row, FirstVersionColumn + 1);
    Metadata->usBuildNumber = (USHORT)Image.Column(Table, Row, FirstVersionColumn + 2);
    Metadata->usRevisionNumber = (USHORT)Image.Column(Table, Row, FirstVersionColumn + 3);

    hr = Image.RowString(Table, Row, LocaleColumn, &Locale);
    if (SUCCEEDED(hr))
        hr = MdCopyName(Locale, Metadata->szLocale, Metadata->cbLocale, &Metadata->cbLocale);
    if (FAILED(hr))
        return hr;

    Metadata->ulProcessor = 0;
    Metadata->ulOS = 0;
    return hr;
}

STDMETHODIMP
MdScope::GetAssemblyProps(
    _In_ mdAssembly mda,
    _Out_opt_ const void **ppbPublicKey,
    _Out_opt_ ULONG *pcbPublicKey,
    _Out_opt_ ULONG *pulHashAlgId,
    _Out_writes_opt_(cchName) LPWSTR szName,
    _In_ ULONG cchName,
    _Out_opt_ ULONG *pchName,
    _Inout_opt_ ASSEMBLYMETADATA *pMetaData,
    _Out_opt_ DWORD *pdwAssemblyFlags)
{
    const BYTE *Row;
    HRESULT hr;

    hr = m_Image.GetRow(MdAssembly, RidFromToken(mda), &Row);
    if (FAILED(hr))
        return hr;

    if (ppbPublicKey)
    {
        const BYTE *Key;

        hr = m_Image.RowBlob(MdAssembly, Row, 6, &Key, pcbPublicKey);
        *ppbPublicKey = Key;
        if (FAILED(hr))
            return hr;
    }

    if (pulHashAlgId)
        *pulHashAlgId = m_Image.Column(MdAssembly, Row, 0);

    if (pMetaData)
    {
        hr = MdFillAssemblyMetadata(m_Image, MdAssembly, Row, 1, 8, pMetaData);
        if (FAILED(hr))
            return hr;
    }

    if (pdwAssemblyFlags)
    {
        *pdwAssemblyFlags = m_Image.Column(MdAssembly, Row, 5);
        if (ppbPublicKey && pcbPublicKey && *pcbPublicKey)
            *pdwAssemblyFlags |= MD_ASSEMBLY_PUBLIC_KEY;
    }

    if (szName || pchName)
    {
        PCSTR Name;

        hr = m_Image.RowString(MdAssembly, Row, 7, &Name);
        if (SUCCEEDED(hr))
            hr = MdCopyName(Name, szName, cchName, pchName);
    }

    return hr;
}

STDMETHODIMP
MdScope::GetAssemblyRefProps(
    _In_ mdAssemblyRef mdar,
    _Out_opt_ const void **ppbPublicKeyOrToken,
    _Out_opt_ ULONG *pcbPublicKeyOrToken,
    _Out_writes_opt_(cchName) LPWSTR szName,
    _In_ ULONG cchName,
    _Out_opt_ ULONG *pchName,
    _Inout_opt_ ASSEMBLYMETADATA *pMetaData,
    _Out_opt_ const void **ppbHashValue,
    _Out_opt_ ULONG *pcbHashValue,
    _Out_opt_ DWORD *pdwAssemblyRefFlags)
{
    const BYTE *Row;
    HRESULT hr;

    hr = m_Image.GetRow(MdAssemblyRef, RidFromToken(mdar), &Row);
    if (FAILED(hr))
        return hr;

    if (ppbPublicKeyOrToken)
    {
        const BYTE *Key;

        hr = m_Image.RowBlob(MdAssemblyRef, Row, 5, &Key, pcbPublicKeyOrToken);
        *ppbPublicKeyOrToken = Key;
        if (FAILED(hr))
            return hr;
    }

    if (pMetaData)
    {
        hr = MdFillAssemblyMetadata(m_Image, MdAssemblyRef, Row, 0, 7, pMetaData);
        if (FAILED(hr))
            return hr;
    }

    if (ppbHashValue)
    {
        const BYTE *Hash;

        hr = m_Image.RowBlob(MdAssemblyRef, Row, 8, &Hash, pcbHashValue);
        *ppbHashValue = Hash;
        if (FAILED(hr))
            return hr;
    }

    if (pdwAssemblyRefFlags)
        *pdwAssemblyRefFlags = m_Image.Column(MdAssemblyRef, Row, 4);

    if (szName || pchName)
    {
        PCSTR Name;

        hr = m_Image.RowString(MdAssemblyRef, Row, 6, &Name);
        if (SUCCEEDED(hr))
            hr = MdCopyName(Name, szName, cchName, pchName);
    }

    return hr;
}

STDMETHODIMP
MdScope::GetFileProps(
    _In_ mdFile mdf,
    _Out_writes_opt_(cchName) LPWSTR szName,
    _In_ ULONG cchName,
    _Out_opt_ ULONG *pchName,
    _Out_opt_ const void **ppbHashValue,
    _Out_opt_ ULONG *pcbHashValue,
    _Out_opt_ DWORD *pdwFileFlags)
{
    const BYTE *Row;
    HRESULT hr;

    hr = m_Image.GetRow(MdFile, RidFromToken(mdf), &Row);
    if (FAILED(hr))
        return hr;

    if (ppbHashValue)
    {
        const BYTE *Hash;

        hr = m_Image.RowBlob(MdFile, Row, 2, &Hash, pcbHashValue);
        *ppbHashValue = Hash;
        if (FAILED(hr))
            return hr;
    }

    if (pdwFileFlags)
        *pdwFileFlags = m_Image.Column(MdFile, Row, 0);

    if (szName || pchName)
    {
        PCSTR Name;

        hr = m_Image.RowString(MdFile, Row, 1, &Name);
        if (SUCCEEDED(hr))
            hr = MdCopyName(Name, szName, cchName, pchName);
    }

    return hr;
}

STDMETHODIMP
MdScope::GetExportedTypeProps(
    _In_ mdExportedType mdct,
    _Out_writes_opt_(cchName) LPWSTR szName,
    _In_ ULONG cchName,
    _Out_opt_ ULONG *pchName,
    _Out_opt_ mdToken *ptkImplementation,
    _Out_opt_ mdTypeDef *ptkTypeDef,
    _Out_opt_ DWORD *pdwExportedTypeFlags)
{
    const BYTE *Row;
    HRESULT hr;
    HRESULT NameResult = S_OK;

    hr = m_Image.GetRow(MdExportedType, RidFromToken(mdct), &Row);
    if (FAILED(hr))
        return hr;

    if (szName || pchName)
    {
        PCSTR Name = NULL;
        PCSTR Namespace = NULL;

        hr = m_Image.RowString(MdExportedType, Row, 2, &Name);
        if (SUCCEEDED(hr))
            hr = m_Image.RowString(MdExportedType, Row, 3, &Namespace);
        if (FAILED(hr))
            return hr;

        NameResult = MdCopyFullName(Namespace, Name, szName, cchName, pchName);
        if (FAILED(NameResult))
            return NameResult;
    }

    if (ptkImplementation)
        *ptkImplementation = m_Image.Decode(MdcImplementation, m_Image.Column(MdExportedType, Row, 4), mdtFile);
    if (ptkTypeDef)
        *ptkTypeDef = m_Image.Column(MdExportedType, Row, 1);
    if (pdwExportedTypeFlags)
        *pdwExportedTypeFlags = m_Image.Column(MdExportedType, Row, 0);
    return NameResult;
}

STDMETHODIMP
MdScope::GetManifestResourceProps(
    _In_ mdManifestResource mdmr,
    _Out_writes_opt_(cchName) LPWSTR szName,
    _In_ ULONG cchName,
    _Out_opt_ ULONG *pchName,
    _Out_opt_ mdToken *ptkImplementation,
    _Out_opt_ DWORD *pdwOffset,
    _Out_opt_ DWORD *pdwResourceFlags)
{
    const BYTE *Row;
    HRESULT hr;

    hr = m_Image.GetRow(MdManifestResource, RidFromToken(mdmr), &Row);
    if (FAILED(hr))
        return hr;

    if (ptkImplementation)
        *ptkImplementation = m_Image.Decode(MdcImplementation, m_Image.Column(MdManifestResource, Row, 3), mdtFile);
    if (pdwOffset)
        *pdwOffset = m_Image.Column(MdManifestResource, Row, 0);
    if (pdwResourceFlags)
        *pdwResourceFlags = m_Image.Column(MdManifestResource, Row, 1);

    if (szName || pchName)
    {
        PCSTR Name;

        hr = m_Image.RowString(MdManifestResource, Row, 2, &Name);
        if (SUCCEEDED(hr))
            hr = MdCopyName(Name, szName, cchName, pchName);
    }

    return hr;
}

STDMETHODIMP
MdScope::EnumAssemblyRefs(
    _Inout_ HCORENUM *phEnum,
    _Out_writes_opt_(cMax) mdAssemblyRef *rAssemblyRefs,
    _In_ ULONG cMax,
    _Out_opt_ ULONG *pcTokens)
{
    return EnumAll(phEnum, MdAssemblyRef, rAssemblyRefs, cMax, pcTokens);
}

STDMETHODIMP
MdScope::EnumFiles(
    _Inout_ HCORENUM *phEnum,
    _Out_writes_opt_(cMax) mdFile *rFiles,
    _In_ ULONG cMax,
    _Out_opt_ ULONG *pcTokens)
{
    return EnumAll(phEnum, MdFile, rFiles, cMax, pcTokens);
}

STDMETHODIMP
MdScope::EnumExportedTypes(
    _Inout_ HCORENUM *phEnum,
    _Out_writes_opt_(cMax) mdExportedType *rExportedTypes,
    _In_ ULONG cMax,
    _Out_opt_ ULONG *pcTokens)
{
    PMD_ENUM Enum = (PMD_ENUM)*phEnum;
    HRESULT hr = S_OK;

    if (Enum || !m_Image.HasDeletedNames())
        return EnumAll(phEnum, MdExportedType, rExportedTypes, cMax, pcTokens);

    {
        MdTokenList List;
        ULONG Rid;

        for (Rid = 1; Rid <= m_Image.Rows(MdExportedType); Rid++)
        {
            const BYTE *Row;
            PCSTR Name = NULL;

            hr = m_Image.GetRow(MdExportedType, Rid, &Row);
            if (SUCCEEDED(hr))
                hr = m_Image.RowString(MdExportedType, Row, 2, &Name);
            if (FAILED(hr))
                goto Exit;
            if (!strncmp(Name, "_Deleted", 8))
                continue;
            hr = List.Append(TokenFromRid(Rid, mdtExportedType));
            if (FAILED(hr))
                goto Exit;
        }

        hr = MdEnumCreateList(mdtExportedType, List, &Enum);
        if (FAILED(hr))
            goto Exit;
        *phEnum = Enum;
    }

    hr = MdEnumFetch(Enum, cMax, rExportedTypes, pcTokens);

Exit:
    MdEnumDestroyIfEmpty(phEnum);
    return hr;
}

STDMETHODIMP
MdScope::EnumManifestResources(
    _Inout_ HCORENUM *phEnum,
    _Out_writes_opt_(cMax) mdManifestResource *rManifestResources,
    _In_ ULONG cMax,
    _Out_opt_ ULONG *pcTokens)
{
    return EnumAll(phEnum, MdManifestResource, rManifestResources, cMax, pcTokens);
}

STDMETHODIMP
MdScope::GetAssemblyFromScope(
    _Out_ mdAssembly *ptkAssembly)
{
    if (!m_Image.Rows(MdAssembly))
        return MD_E_RECORD_NOTFOUND;

    *ptkAssembly = TokenFromRid(1, mdtAssembly);
    return S_OK;
}

STDMETHODIMP
MdScope::FindExportedTypeByName(
    _In_ LPCWSTR szName,
    _In_ mdToken mdtExportedType,
    _Out_ mdExportedType *ptkExportedType)
{
    PCSTR Namespace;
    PCSTR Name;
    PSTR FullName;
    HRESULT hr = MD_E_RECORD_NOTFOUND;
    ULONG Rid;

    if (!szName)
        return E_INVALIDARG;

    FullName = MdToUtf8(szName);
    if (!FullName)
        return E_OUTOFMEMORY;

    MdSplitName(FullName, &Namespace, &Name);
    if (!Namespace)
        Namespace = "";

    *ptkExportedType = 0;
    for (Rid = 1; Rid <= m_Image.Rows(MdExportedType); Rid++)
    {
        const BYTE *Row;
        PCSTR RowName = NULL;
        PCSTR RowNamespace = NULL;
        mdToken Implementation;

        hr = m_Image.GetRow(MdExportedType, Rid, &Row);
        if (FAILED(hr))
            break;
        hr = MD_E_RECORD_NOTFOUND;

        /* Nested entries only match their enclosing entry; top level ones match no enclosing entry */
        Implementation = m_Image.Decode(MdcImplementation, m_Image.Column(MdExportedType, Row, 4), 0);
        if (TypeFromToken(Implementation) == mdtExportedType && RidFromToken(Implementation))
        {
            if (Implementation != mdtExportedType)
                continue;
        }
        else if (TypeFromToken(mdtExportedType) == mdtExportedType && RidFromToken(mdtExportedType))
        {
            continue;
        }

        hr = m_Image.RowString(MdExportedType, Row, 3, &RowNamespace);
        if (SUCCEEDED(hr))
            hr = m_Image.RowString(MdExportedType, Row, 2, &RowName);
        if (FAILED(hr))
            break;
        hr = MD_E_RECORD_NOTFOUND;

        if (strcmp(RowNamespace, Namespace) || strcmp(RowName, Name))
            continue;

        *ptkExportedType = TokenFromRid(Rid, mdtExportedType);
        hr = S_OK;
        break;
    }

    MdFree(FullName);
    return hr;
}

STDMETHODIMP
MdScope::FindManifestResourceByName(
    _In_ LPCWSTR szName,
    _Out_ mdManifestResource *ptkManifestResource)
{
    PSTR Name;
    HRESULT hr = MD_E_RECORD_NOTFOUND;
    ULONG Rid;

    if (!szName)
        return E_INVALIDARG;

    Name = MdToUtf8(szName);
    if (!Name)
        return E_OUTOFMEMORY;

    *ptkManifestResource = mdtManifestResource;
    for (Rid = 1; Rid <= m_Image.Rows(MdManifestResource); Rid++)
    {
        const BYTE *Row;
        PCSTR RowName = NULL;

        hr = m_Image.GetRow(MdManifestResource, Rid, &Row);
        if (SUCCEEDED(hr))
            hr = m_Image.RowString(MdManifestResource, Row, 2, &RowName);
        if (FAILED(hr))
            break;
        hr = MD_E_RECORD_NOTFOUND;

        if (!strcmp(RowName, Name))
        {
            *ptkManifestResource = TokenFromRid(Rid, mdtManifestResource);
            hr = S_OK;
            break;
        }
    }

    MdFree(Name);
    return hr;
}

STDMETHODIMP
MdScope::FindAssembliesByName(
    _In_opt_ LPCWSTR szAppBase,
    _In_opt_ LPCWSTR szPrivateBin,
    _In_ LPCWSTR szAssemblyName,
    _Out_writes_opt_(cMax) IUnknown **ppIUnk,
    _In_ ULONG cMax,
    _Out_opt_ ULONG *pcAssemblies)
{
    return E_NOTIMPL;
}
