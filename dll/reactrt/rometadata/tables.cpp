/*
 * PROJECT:     ReactOS Runtime Metadata
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     IMetaDataTables and IMetaDataTables2, the raw table and heap view
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "precomp.h"

static const GUID MdTablesZeroGuid = { 0 };

STDMETHODIMP
MdScope::GetStringHeapSize(
    _Out_ ULONG *pcbStrings)
{
    *pcbStrings = m_Image.StringHeapSize();
    return S_OK;
}

STDMETHODIMP
MdScope::GetBlobHeapSize(
    _Out_ ULONG *pcbBlobs)
{
    *pcbBlobs = m_Image.BlobHeapSize();
    return S_OK;
}

STDMETHODIMP
MdScope::GetGuidHeapSize(
    _Out_ ULONG *pcbGuids)
{
    *pcbGuids = m_Image.GuidHeapSize();
    return S_OK;
}

STDMETHODIMP
MdScope::GetUserStringHeapSize(
    _Out_ ULONG *pcbBlobs)
{
    *pcbBlobs = m_Image.UserStringHeapSize();
    return S_OK;
}

STDMETHODIMP
MdScope::GetNumTables(
    _Out_ ULONG *pcTables)
{
    *pcTables = MdTableCount;
    return S_OK;
}

STDMETHODIMP
MdScope::GetTableIndex(
    _In_ ULONG token,
    _Out_ ULONG *pixTbl)
{
    ULONG Type = TypeFromToken(token);

    *pixTbl = (Type < mdtString) ? (Type >> 24) : 0xFFFFFFFF;
    return S_OK;
}

STDMETHODIMP
MdScope::GetTableInfo(
    _In_ ULONG ixTbl,
    _Out_opt_ ULONG *pcbRow,
    _Out_opt_ ULONG *pcRows,
    _Out_opt_ ULONG *pcCols,
    _Out_opt_ ULONG *piKey,
    _Out_opt_ const char **ppName)
{
    if (ixTbl >= MdTableCount)
        return E_INVALIDARG;

    if (pcbRow)
        *pcbRow = m_Image.Table(ixTbl).RowSize;
    if (pcRows)
        *pcRows = m_Image.Rows(ixTbl);
    if (pcCols)
        *pcCols = MdTableDefs[ixTbl].ColumnCount;
    if (piKey)
        *piKey = (MdTableDefs[ixTbl].Key == MD_NO_KEY) ? 0xFFFFFFFF : MdTableDefs[ixTbl].Key;
    if (ppName)
        *ppName = MdTableDefs[ixTbl].Name;
    return S_OK;
}

STDMETHODIMP
MdScope::GetColumnInfo(
    _In_ ULONG ixTbl,
    _In_ ULONG ixCol,
    _Out_opt_ ULONG *poCol,
    _Out_opt_ ULONG *pcbCol,
    _Out_opt_ ULONG *pType,
    _Out_opt_ const char **ppName)
{
    if (ixTbl >= MdTableCount || ixCol >= MdTableDefs[ixTbl].ColumnCount)
        return E_INVALIDARG;

    if (poCol)
        *poCol = m_Image.Table(ixTbl).Columns[ixCol].Offset;
    if (pcbCol)
        *pcbCol = m_Image.Table(ixTbl).Columns[ixCol].Size;
    if (pType)
        *pType = m_Image.Table(ixTbl).Columns[ixCol].Type;
    if (ppName)
        *ppName = MdTableDefs[ixTbl].Columns[ixCol].Name;
    return S_OK;
}

STDMETHODIMP
MdScope::GetCodedTokenInfo(
    _In_ ULONG ixCdTkn,
    _Out_opt_ ULONG *pcTokens,
    _Out_opt_ ULONG **ppTokens,
    _Out_opt_ const char **ppName)
{
    if (ixCdTkn >= MdcCount)
        return E_INVALIDARG;

    if (pcTokens)
        *pcTokens = MdCodedDefs[ixCdTkn].Count;
    if (ppTokens)
        *ppTokens = (ULONG *)MdCodedDefs[ixCdTkn].Tokens;
    if (ppName)
        *ppName = MdCodedDefs[ixCdTkn].Name;
    return S_OK;
}

STDMETHODIMP
MdScope::GetRow(
    _In_ ULONG ixTbl,
    _In_ ULONG rid,
    _Outptr_ void **ppRow)
{
    const BYTE *Row;
    HRESULT hr;

    if (ixTbl >= MdTableCount || rid == 0 || rid > m_Image.Rows(ixTbl))
        return E_INVALIDARG;

    hr = m_Image.GetRow(ixTbl, rid, &Row);
    *ppRow = (void *)Row;
    return hr;
}

STDMETHODIMP
MdScope::GetColumn(
    _In_ ULONG ixTbl,
    _In_ ULONG ixCol,
    _In_ ULONG rid,
    _Out_ ULONG *pVal)
{
    const BYTE *Row;
    HRESULT hr;

    if (ixTbl >= MdTableCount ||
        ixCol >= MdTableDefs[ixTbl].ColumnCount ||
        rid == 0 ||
        rid > m_Image.Rows(ixTbl))
    {
        return E_INVALIDARG;
    }

    hr = m_Image.GetRow(ixTbl, rid, &Row);
    if (SUCCEEDED(hr))
        *pVal = m_Image.ColumnToken(ixTbl, Row, ixCol);
    return hr;
}

STDMETHODIMP
MdScope::GetString(
    _In_ ULONG ixString,
    _Out_ const char **ppString)
{
    return m_Image.GetString(ixString, ppString);
}

STDMETHODIMP
MdScope::GetBlob(
    _In_ ULONG ixBlob,
    _Out_ ULONG *pcbData,
    _Out_ const void **ppData)
{
    const BYTE *Data;
    HRESULT hr;

    hr = m_Image.GetBlob(ixBlob, &Data, pcbData);
    *ppData = Data;
    return hr;
}

STDMETHODIMP
MdScope::GetGuid(
    _In_ ULONG ixGuid,
    _Out_ const GUID **ppGUID)
{
    if (ixGuid == 0)
    {
        *ppGUID = &MdTablesZeroGuid;
        return S_OK;
    }

    return m_Image.GetGuid(ixGuid, ppGUID);
}

STDMETHODIMP
MdScope::GetUserString(
    _In_ ULONG ixUserString,
    _Out_ ULONG *pcbData,
    _Out_ const void **ppData)
{
    const BYTE *Data;
    HRESULT hr;

    hr = m_Image.GetUserStringBlob(ixUserString, &Data, pcbData);
    *ppData = Data;
    return hr;
}

STDMETHODIMP
MdScope::GetNextString(
    _In_ ULONG ixString,
    _Out_ ULONG *pNext)
{
    PCSTR String;
    ULONG Next;

    if (FAILED(m_Image.GetString(ixString, &String)))
    {
        *pNext = 0;
        return S_FALSE;
    }

    Next = ixString + (ULONG)strlen(String) + 1;
    if (!m_Image.IsValidStringOffset(Next))
    {
        *pNext = 0;
        return S_FALSE;
    }

    *pNext = Next;
    return S_OK;
}

STDMETHODIMP
MdScope::GetNextBlob(
    _In_ ULONG ixBlob,
    _Out_ ULONG *pNext)
{
    ULONG Length;
    ULONG Used;
    ULONG Next;

    if (FAILED(m_Image.BlobEntry(ixBlob, &Length, &Used)))
    {
        *pNext = 0;
        return S_FALSE;
    }

    Next = ixBlob + Used + Length;
    if (!m_Image.IsValidBlobOffset(Next))
    {
        *pNext = 0;
        return S_FALSE;
    }

    *pNext = Next;
    return S_OK;
}

STDMETHODIMP
MdScope::GetNextGuid(
    _In_ ULONG ixGuid,
    _Out_ ULONG *pNext)
{
    if (ixGuid == 0xFFFFFFFF || !m_Image.IsValidGuidIndex(ixGuid + 1))
    {
        *pNext = 0;
        return S_FALSE;
    }

    *pNext = ixGuid + 1;
    return S_OK;
}

STDMETHODIMP
MdScope::GetNextUserString(
    _In_ ULONG ixUserString,
    _Out_ ULONG *pNext)
{
    ULONG Length;
    ULONG Used;
    ULONG Next;

    if (FAILED(m_Image.UserStringEntry(ixUserString, &Length, &Used)))
    {
        *pNext = 0;
        return S_FALSE;
    }

    Next = ixUserString + Used + Length;
    if (!m_Image.IsValidUserStringOffset(Next))
    {
        *pNext = 0;
        return S_FALSE;
    }

    *pNext = Next;
    return S_OK;
}

STDMETHODIMP
MdScope::GetMetaDataStorage(
    _Out_ const void **ppvMd,
    _Out_ ULONG *pcbMd)
{
    *ppvMd = m_Image.MetadataRoot();
    *pcbMd = m_Image.MetadataSize();
    return S_OK;
}

STDMETHODIMP
MdScope::GetMetaDataStreamInfo(
    _In_ ULONG ix,
    _Out_ const char **ppchName,
    _Out_ const void **ppv,
    _Out_ ULONG *pcb)
{
    if (ix >= m_Image.StreamCount())
        return S_FALSE;

    *ppchName = m_Image.Stream(ix).Name;
    *ppv = m_Image.Stream(ix).Data;
    *pcb = m_Image.Stream(ix).Size;
    return S_OK;
}
