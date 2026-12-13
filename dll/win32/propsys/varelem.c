/*
 * PROJECT:     ReactOS Property System
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     VARIANT and PROPVARIANT element and conversion helpers
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "precomp.h"
#include <winreg.h>
#include <propvarutil.h>

#define VT_MODIFIER_MASK (VT_VECTOR | VT_ARRAY | VT_BYREF | VT_RESERVED)

/* Scalar types that count as exactly one element */
static
BOOL
VarIsSingleElementType(
    _In_ VARTYPE Type)
{
    switch (Type)
    {
        case VT_I2:
        case VT_I4:
        case VT_R4:
        case VT_R8:
        case VT_CY:
        case VT_DATE:
        case VT_BSTR:
        case VT_DISPATCH:
        case VT_ERROR:
        case VT_BOOL:
        case VT_VARIANT:
        case VT_UNKNOWN:
        case VT_DECIMAL:
        case VT_I1:
        case VT_UI1:
        case VT_UI2:
        case VT_UI4:
        case VT_I8:
        case VT_UI8:
        case VT_INT:
        case VT_UINT:
        case VT_LPSTR:
        case VT_LPWSTR:
        case VT_FILETIME:
        case VT_BLOB:
        case VT_STREAM:
        case VT_STORAGE:
        case VT_STREAMED_OBJECT:
        case VT_STORED_OBJECT:
        case VT_CF:
        case VT_CLSID:
        case VT_VERSIONED_STREAM:
        case VT_BSTR_BLOB:
            return TRUE;
    }
    return FALSE;
}

/* Byte size of one vector element for the types copied as raw memory */
static
ULONG
VarFixedElementSize(
    _In_ VARTYPE Type)
{
    switch (Type)
    {
        case VT_I1:
        case VT_UI1:
            return 1;
        case VT_I2:
        case VT_UI2:
        case VT_BOOL:
            return 2;
        case VT_I4:
        case VT_UI4:
        case VT_R4:
            return 4;
        case VT_R8:
        case VT_DATE:
        case VT_I8:
        case VT_UI8:
        case VT_FILETIME:
            return 8;
    }
    return 0;
}

static
ULONG
VarSafeArrayLength(
    _In_opt_ SAFEARRAY *Array)
{
    LONG Lower = 0;
    LONG Upper = 0;

    if (SafeArrayGetDim(Array) != 1)
        return 0;
    if (FAILED(SafeArrayGetLBound(Array, 1, &Lower)) || FAILED(SafeArrayGetUBound(Array, 1, &Upper)))
        return 0;
    return (Upper < Lower) ? 0 : (ULONG)(Upper - Lower + 1);
}

static
HRESULT
VarDupString(
    _In_opt_ PCWSTR Source,
    _Outptr_ PWSTR *Copy)
{
    SIZE_T Bytes;

    if (!Source)
        Source = L"";

    Bytes = (wcslen(Source) + 1) * sizeof(WCHAR);
    *Copy = CoTaskMemAlloc(Bytes);
    if (!*Copy)
        return E_OUTOFMEMORY;

    CopyMemory(*Copy, Source, Bytes);
    return S_OK;
}

ULONG
WINAPI
PropVariantGetElementCount(
    _In_ REFPROPVARIANT Value)
{
    VARTYPE Type = Value->vt;

    if (!(Type & VT_MODIFIER_MASK))
        return VarIsSingleElementType(Type) ? 1 : 0;

    if (Type & VT_BYREF)
        return 1;
    if (Type & VT_VECTOR)
        return Value->caub.cElems;
    if (Type & VT_ARRAY)
        return VarSafeArrayLength(Value->parray);
    return 0;
}

HRESULT
WINAPI
PropVariantGetStringElem(
    _In_ REFPROPVARIANT Value,
    _In_ ULONG Index,
    _Outptr_ PWSTR *String)
{
    VARTYPE Base = Value->vt & ~(VT_VECTOR | VT_ARRAY);
    BSTR Element = NULL;
    HRESULT hr;

    *String = NULL;

    if (Value->vt == VT_LPWSTR || Value->vt == VT_BSTR)
        return Index ? E_INVALIDARG : VarDupString(Value->pwszVal, String);

    if (Value->vt & VT_VECTOR)
    {
        if (Base == VT_LPWSTR && Index < Value->calpwstr.cElems)
            return VarDupString(Value->calpwstr.pElems[Index], String);
        if (Base == VT_BSTR && Index < Value->cabstr.cElems)
            return VarDupString(Value->cabstr.pElems[Index], String);
        if (Base == VT_LPWSTR || Base == VT_BSTR)
            return E_INVALIDARG;
    }

    if (!(Value->vt & VT_ARRAY) || Base != VT_BSTR)
        return E_INVALIDARG;
    if (Index >= VarSafeArrayLength(Value->parray))
        return E_INVALIDARG;

    hr = SafeArrayGetElement(Value->parray, (LONG *)&Index, &Element);
    if (SUCCEEDED(hr))
    {
        hr = VarDupString(Element, String);
        SysFreeString(Element);
    }
    return hr;
}

static
BOOL
VarIsAcceptedPropVariant(
    _In_ REFPROPVARIANT Value)
{
    VARTYPE Modifiers = Value->vt & VT_MODIFIER_MASK;
    VARTYPE Base = Value->vt & VT_TYPEMASK;

    if (Modifiers & VT_RESERVED)
        return FALSE;
    if (Modifiers && (Modifiers & (Modifiers - 1)))
        return FALSE;
    if (!Modifiers && (Base == VT_EMPTY || Base == VT_NULL))
        return TRUE;
    return VarIsSingleElementType(Base);
}

/* Element of a VT_ARRAY PROPVARIANT; text elements come back as VT_LPWSTR */
static
HRESULT
VarArrayElement(
    _In_ REFPROPVARIANT Value,
    _In_ ULONG Index,
    _Out_ PROPVARIANT *Element)
{
    VARTYPE Base = Value->vt & VT_TYPEMASK;
    SAFEARRAY *Array = Value->parray;
    ULONG Size;

    if (Base == VT_BSTR)
    {
        BSTR Text = NULL;
        HRESULT hr = SafeArrayGetElement(Array, (LONG *)&Index, &Text);

        if (SUCCEEDED(hr))
        {
            hr = VarDupString(Text, &Element->pwszVal);
            if (SUCCEEDED(hr))
                Element->vt = VT_LPWSTR;
            SysFreeString(Text);
        }
        return hr;
    }

    if (Base == VT_FILETIME)
        return E_INVALIDARG;

    Size = VarFixedElementSize(Base);
    if (!Size)
        return E_INVALIDARG;
    if (!Array)
        return E_INVALIDARG;

    Element->vt = Base;
    CopyMemory(&Element->bVal, (BYTE *)Array->pvData + (SIZE_T)Index * Size, Size);
    return S_OK;
}

HRESULT
WINAPI
InitPropVariantFromPropVariantVectorElem(
    _In_ REFPROPVARIANT Value,
    _In_ ULONG Index,
    _Out_ PROPVARIANT *Element)
{
    VARTYPE Base = Value->vt & ~(VT_VECTOR | VT_ARRAY);
    ULONG Size;

    PropVariantInit(Element);

    if (!VarIsAcceptedPropVariant(Value) || Index >= PropVariantGetElementCount(Value))
        return E_INVALIDARG;

    if (Value->vt & VT_ARRAY)
        return VarArrayElement(Value, Index, Element);

    if (!(Value->vt & VT_VECTOR))
    {
        if (Value->vt == VT_BSTR || Value->vt == VT_LPSTR)
            return PropVariantChangeType(Element, Value, 0, VT_LPWSTR);
        return PropVariantCopy(Element, Value);
    }

    switch (Base)
    {
        case VT_LPWSTR:
        {
            HRESULT hr;

            if (!Value->calpwstr.pElems[Index])
                return E_INVALIDARG;
            hr = VarDupString(Value->calpwstr.pElems[Index], &Element->pwszVal);
            if (SUCCEEDED(hr))
                Element->vt = VT_LPWSTR;
            return hr;
        }

        case VT_BSTR:
        {
            HRESULT hr;

            if (!Value->cabstr.pElems[Index])
                return E_INVALIDARG;
            hr = VarDupString(Value->cabstr.pElems[Index], &Element->pwszVal);
            if (SUCCEEDED(hr))
                Element->vt = VT_LPWSTR;
            return hr;
        }

        case VT_LPSTR:
        {
            PROPVARIANT Narrow;

            PropVariantInit(&Narrow);
            Narrow.vt = VT_LPSTR;
            Narrow.pszVal = Value->calpstr.pElems[Index];
            return PropVariantChangeType(Element, &Narrow, 0, VT_LPWSTR);
        }

        case VT_VARIANT:
            return PropVariantCopy(Element, &Value->capropvar.pElems[Index]);

        case VT_CLSID:
            return InitPropVariantFromCLSID(&Value->cauuid.pElems[Index], Element);

        case VT_CY:
        case VT_ERROR:
            return E_INVALIDARG;
    }

    Size = VarFixedElementSize(Base);
    if (!Size)
        return E_INVALIDARG;

    Element->vt = Base;
    CopyMemory(&Element->bVal, Value->caub.pElems + (SIZE_T)Index * Size, Size);
    return S_OK;
}

HRESULT
WINAPI
PropVariantToUInt32Vector(
    _In_ REFPROPVARIANT Value,
    _Out_writes_to_(Capacity, *Count) ULONG *Buffer,
    _In_ ULONG Capacity,
    _Out_ ULONG *Count)
{
    VARTYPE Base = Value->vt & ~(VT_VECTOR | VT_ARRAY);
    ULONG Length;
    void *Data = NULL;
    HRESULT hr;

    *Count = 0;
    if (Base != VT_UI4)
        return E_INVALIDARG;

    if (Value->vt & VT_VECTOR)
    {
        if (Value->caul.cElems > Capacity)
            return TYPE_E_BUFFERTOOSMALL;

        CopyMemory(Buffer, Value->caul.pElems, Value->caul.cElems * sizeof(*Buffer));
        *Count = Value->caul.cElems;
        return S_OK;
    }

    if (!(Value->vt & VT_ARRAY))
        return E_INVALIDARG;

    if (SafeArrayGetDim(Value->parray) != 1)
        return TYPE_E_TYPEMISMATCH;

    Length = VarSafeArrayLength(Value->parray);
    if (Length > Capacity)
        return TYPE_E_BUFFERTOOSMALL;

    hr = SafeArrayAccessData(Value->parray, &Data);
    if (FAILED(hr))
        return hr;

    CopyMemory(Buffer, Data, Length * sizeof(*Buffer));
    SafeArrayUnaccessData(Value->parray);
    *Count = Length;
    return S_OK;
}

BOOL
WINAPI
PropVariantToBooleanWithDefault(
    _In_ REFPROPVARIANT Value,
    _In_ BOOL Default)
{
    BOOL Result = FALSE;

    if (Value->vt == VT_EMPTY || FAILED(PropVariantToBoolean(Value, &Result)))
        return Default;
    return Result;
}

LONG
WINAPI
PropVariantToInt32WithDefault(
    _In_ REFPROPVARIANT Value,
    _In_ LONG Default)
{
    PROPVARIANT Converted;

    switch (Value->vt)
    {
        case VT_EMPTY:
            return Default;
        case VT_I2:
            return Value->iVal;
        case VT_I4:
            return Value->lVal;
        case VT_UI2:
            return Value->uiVal;
    }

    PropVariantInit(&Converted);
    if (FAILED(PropVariantChangeType(&Converted, Value, 0, VT_I4)))
        return Default;

    Default = Converted.lVal;
    PropVariantClear(&Converted);
    return Default;
}

HRESULT
WINAPI
VariantToBoolean(
    _In_ REFVARIANT Value,
    _Out_ BOOL *Result)
{
    PROPVARIANT Converted;
    HRESULT hr;

    *Result = FALSE;
    if (V_VT(Value) == VT_BOOL)
    {
        *Result = (V_BOOL(Value) == VARIANT_TRUE);
        return S_OK;
    }

    PropVariantInit(&Converted);
    hr = VariantToPropVariant(Value, &Converted);
    if (SUCCEEDED(hr))
    {
        hr = PropVariantToBoolean(&Converted, Result);
        PropVariantClear(&Converted);
    }
    return hr;
}

BOOL
WINAPI
VariantToBooleanWithDefault(
    _In_ REFVARIANT Value,
    _In_ BOOL Default)
{
    BOOL Result = FALSE;

    if (V_VT(Value) == VT_EMPTY || FAILED(VariantToBoolean(Value, &Result)))
        return Default;
    return Result;
}

HRESULT
WINAPI
VariantToInt32(
    _In_ REFVARIANT Value,
    _Out_ LONG *Result)
{
    PROPVARIANT Converted;
    HRESULT hr;

    *Result = 0;
    switch (V_VT(Value))
    {
        case VT_I2:
            *Result = V_I2(Value);
            return S_OK;
        case VT_I4:
            *Result = V_I4(Value);
            return S_OK;
        case VT_UI2:
            *Result = V_UI2(Value);
            return S_OK;
    }

    PropVariantInit(&Converted);
    hr = VariantToPropVariant(Value, &Converted);
    if (SUCCEEDED(hr))
    {
        hr = PropVariantToInt32(&Converted, Result);
        PropVariantClear(&Converted);
    }
    return hr;
}

LONG
WINAPI
VariantToInt32WithDefault(
    _In_ REFVARIANT Value,
    _In_ LONG Default)
{
    LONG Result = 0;

    if (V_VT(Value) == VT_EMPTY || FAILED(VariantToInt32(Value, &Result)))
        return Default;
    return Result;
}

HRESULT
WINAPI
VariantToUInt32(
    _In_ REFVARIANT Value,
    _Out_ ULONG *Result)
{
    PROPVARIANT Converted;
    HRESULT hr;

    *Result = 0;
    switch (V_VT(Value))
    {
        case VT_UI2:
            *Result = V_UI2(Value);
            return S_OK;
        case VT_UI4:
            *Result = V_UI4(Value);
            return S_OK;
    }

    PropVariantInit(&Converted);
    hr = VariantToPropVariant(Value, &Converted);
    if (SUCCEEDED(hr))
    {
        hr = PropVariantToUInt32(&Converted, Result);
        PropVariantClear(&Converted);
    }
    return hr;
}

ULONG
WINAPI
VariantToUInt32WithDefault(
    _In_ REFVARIANT Value,
    _In_ ULONG Default)
{
    ULONG Result = 0;

    if (V_VT(Value) == VT_EMPTY || FAILED(VariantToUInt32(Value, &Result)))
        return Default;
    return Result;
}

/* Only a one dimensional VT_ARRAY | VT_UI1 holding at least Size bytes converts */
HRESULT
WINAPI
VariantToBuffer(
    _In_ REFVARIANT Value,
    _Out_writes_bytes_(Size) VOID *Buffer,
    _In_ UINT Size)
{
    SAFEARRAY *Array;

    if (V_VT(Value) != (VT_ARRAY | VT_UI1))
        return E_INVALIDARG;

    Array = V_ARRAY(Value);
    if (SafeArrayGetDim(Array) != 1)
        return TYPE_E_TYPEMISMATCH;
    if (VarSafeArrayLength(Array) < Size)
        return E_FAIL;
    if (!Array)
        return E_INVALIDARG;

    CopyMemory(Buffer, Array->pvData, Size);
    return S_OK;
}

/* Loads a string table entry into a VT_BSTR without going through LoadString's language pick */
HRESULT
WINAPI
InitVariantFromResource(
    _In_ HINSTANCE Instance,
    _In_ UINT Id,
    _Out_ VARIANT *Value)
{
    PCWSTR Text = L"";
    UINT Length = 0;
    HRSRC Block;
    HGLOBAL Loaded;
    const WCHAR *Entry = NULL;
    UINT Skip;

    V_VT(Value) = VT_BSTR;

    Block = FindResourceExW(Instance, (PCWSTR)RT_STRING, MAKEINTRESOURCEW((Id >> 4) + 1), 0);
    Loaded = Block ? LoadResource(Instance, Block) : NULL;
    if (Loaded)
        Entry = LockResource(Loaded);

    if (Entry)
    {
        /* Each block holds 16 counted strings */
        for (Skip = 0; Skip < (Id & 0xF); Skip++)
            Entry += *Entry + 1;

        Length = *Entry;
        if (Length)
            Text = Entry + 1;
    }
    else
    {
        HRESULT hr = HRESULT_FROM_WIN32(GetLastError());

        if (FAILED(hr))
        {
            ZeroMemory(Value, sizeof(*Value));
            return hr;
        }
    }

    V_BSTR(Value) = SysAllocStringLen(Text, Length);
    if (!V_BSTR(Value))
    {
        ZeroMemory(Value, sizeof(*Value));
        return E_OUTOFMEMORY;
    }
    return S_OK;
}
