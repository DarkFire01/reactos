/*
 * PROJECT:     ReactOS Property System
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Typed IPropertyBag read and write helpers
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "precomp.h"
#include <winreg.h>
#include <shlwapi.h>
#include <strsafe.h>
#include <propvarutil.h>

HRESULT
WINAPI
VariantToBuffer(
    _In_ const VARIANT *Value,
    _Out_writes_bytes_(Size) VOID *Buffer,
    _In_ UINT Size);

/* Composite properties store each member under "<name><suffix>" */
typedef struct _PSBAG_MEMBER_NAME
{
    WCHAR Text[MAX_PATH];
    PWSTR Suffix;
    size_t SuffixRoom;
} PSBAG_MEMBER_NAME, *PPSBAG_MEMBER_NAME;

static
HRESULT
PsBagMemberNameInit(
    _Out_ PPSBAG_MEMBER_NAME Name,
    _In_ PCWSTR Base,
    _In_ size_t RoomNeeded)
{
    size_t Length;

    StringCchCopyW(Name->Text, ARRAYSIZE(Name->Text), Base);
    Length = wcslen(Name->Text);
    Name->SuffixRoom = ARRAYSIZE(Name->Text) - Length;
    Name->Suffix = Name->Text + Length;

    return (Name->SuffixRoom < RoomNeeded) ? E_FAIL : S_OK;
}

static
PCWSTR
PsBagMemberName(
    _Inout_ PPSBAG_MEMBER_NAME Name,
    _In_ PCWSTR Suffix)
{
    StringCchCopyW(Name->Suffix, Name->SuffixRoom, Suffix);
    return Name->Text;
}

/* String values parse as integers first so hex text is accepted */
static
BOOL
PsBagIntegerParseType(
    _In_ VARTYPE Wanted,
    _Out_ VARTYPE *Parsed)
{
    switch (Wanted)
    {
        case VT_I1:
        case VT_I2:
        case VT_I4:
        case VT_INT:
            *Parsed = VT_INT;
            return TRUE;

        case VT_UI1:
        case VT_UI2:
        case VT_UI4:
        case VT_UINT:
            *Parsed = VT_UINT;
            return TRUE;
    }
    *Parsed = VT_EMPTY;
    return FALSE;
}

static
HRESULT
PsBagCoerce(
    _Inout_ VARIANT *Value,
    _In_ VARTYPE Wanted)
{
    VARIANT Original;
    VARIANT Number;
    const VARIANT *Source;
    VARTYPE NumberType;
    int Parsed = 0;
    HRESULT hr;

    if (Wanted == VT_EMPTY || V_VT(Value) == Wanted)
        return S_OK;

    Original = *Value;
    Source = &Original;

    if (V_VT(&Original) == VT_BSTR &&
        PsBagIntegerParseType(Wanted, &NumberType) &&
        StrToIntExW(V_BSTR(&Original) ? V_BSTR(&Original) : L"", STIF_SUPPORT_HEX, &Parsed))
    {
        ZeroMemory(&Number, sizeof(Number));
        V_VT(&Number) = NumberType;
        V_INT(&Number) = Parsed;
        Source = &Number;
    }

    VariantInit(Value);
    hr = VariantChangeType(Value, Source, 0, Wanted);
    VariantClear(&Original);
    return hr;
}

HRESULT
WINAPI
PSPropertyBag_ReadType(
    _In_ IPropertyBag *Bag,
    _In_ PCWSTR Name,
    _Out_ VARIANT *Value,
    _In_ VARTYPE Type)
{
    HRESULT hr;

    VariantInit(Value);
    V_VT(Value) = Type;

    hr = IPropertyBag_Read(Bag, Name, Value, NULL);
    if (FAILED(hr))
    {
        VariantInit(Value);
        return hr;
    }
    return PsBagCoerce(Value, Type);
}

HRESULT
WINAPI
PSPropertyBag_ReadBSTR(
    _In_ IPropertyBag *Bag,
    _In_ PCWSTR Name,
    _Outptr_result_maybenull_ BSTR *Value)
{
    VARIANT Var;
    HRESULT hr;

    if (!Bag || !Name || !Value)
        return E_INVALIDARG;

    hr = PSPropertyBag_ReadType(Bag, Name, &Var, VT_BSTR);
    *Value = SUCCEEDED(hr) ? V_BSTR(&Var) : NULL;
    return hr;
}

HRESULT
WINAPI
PSPropertyBag_ReadStrAlloc(
    _In_ IPropertyBag *Bag,
    _In_ PCWSTR Name,
    _Outptr_result_maybenull_ PWSTR *Value)
{
    BSTR Text = NULL;
    HRESULT hr;

    *Value = NULL;
    hr = PSPropertyBag_ReadBSTR(Bag, Name, &Text);
    if (FAILED(hr))
        return hr;

    hr = SHStrDupW(Text, Value);
    SysFreeString(Text);
    return hr;
}

HRESULT
WINAPI
PSPropertyBag_ReadStr(
    _In_ IPropertyBag *Bag,
    _In_ PCWSTR Name,
    _Out_writes_(Count) PWSTR Value,
    _In_ int Count)
{
    VARIANT Var;

    if (!Bag || !Name || !Value)
        return E_INVALIDARG;

    *Value = UNICODE_NULL;
    if (FAILED(PSPropertyBag_ReadType(Bag, Name, &Var, VT_BSTR)))
        return E_FAIL;

    StringCchCopyW(Value, Count, V_BSTR(&Var) ? V_BSTR(&Var) : L"");
    VariantClear(&Var);
    return S_OK;
}

HRESULT
WINAPI
PSPropertyBag_ReadBOOL(
    _In_ IPropertyBag *Bag,
    _In_ PCWSTR Name,
    _Out_ BOOL *Value)
{
    VARIANT Var;
    HRESULT hr;

    if (!Bag || !Name || !Value)
        return E_INVALIDARG;

    hr = PSPropertyBag_ReadType(Bag, Name, &Var, VT_BOOL);
    if (SUCCEEDED(hr))
        *Value = (V_BOOL(&Var) == VARIANT_TRUE);
    return hr;
}

HRESULT
WINAPI
PSPropertyBag_ReadDWORD(
    _In_ IPropertyBag *Bag,
    _In_ PCWSTR Name,
    _Out_ DWORD *Value)
{
    VARIANT Var;
    HRESULT hr;

    if (!Bag || !Name || !Value)
        return E_INVALIDARG;

    hr = PSPropertyBag_ReadType(Bag, Name, &Var, VT_UI4);
    if (SUCCEEDED(hr))
        *Value = V_UI4(&Var);
    return hr;
}

/* Also exported as PSPropertyBag_ReadLONG */
HRESULT
WINAPI
PSPropertyBag_ReadInt(
    _In_ IPropertyBag *Bag,
    _In_ PCWSTR Name,
    _Out_ LONG *Value)
{
    VARIANT Var;
    HRESULT hr;

    if (!Bag || !Name || !Value)
        return E_INVALIDARG;

    hr = PSPropertyBag_ReadType(Bag, Name, &Var, VT_I4);
    if (SUCCEEDED(hr))
        *Value = V_I4(&Var);
    return hr;
}

/* Windows stores SHORT values as VT_UI2 */
HRESULT
WINAPI
PSPropertyBag_ReadSHORT(
    _In_ IPropertyBag *Bag,
    _In_ PCWSTR Name,
    _Out_ SHORT *Value)
{
    VARIANT Var;
    HRESULT hr;

    if (!Bag || !Name || !Value)
        return E_INVALIDARG;

    hr = PSPropertyBag_ReadType(Bag, Name, &Var, VT_UI2);
    if (SUCCEEDED(hr))
        *Value = (SHORT)V_UI2(&Var);
    return hr;
}

HRESULT
WINAPI
PSPropertyBag_ReadULONGLONG(
    _In_ IPropertyBag *Bag,
    _In_ PCWSTR Name,
    _Out_ ULONGLONG *Value)
{
    VARIANT Var;
    HRESULT hr;

    if (!Bag || !Name || !Value)
        return E_INVALIDARG;

    hr = PSPropertyBag_ReadType(Bag, Name, &Var, VT_UI8);
    if (SUCCEEDED(hr))
        *Value = V_UI8(&Var);
    return hr;
}

HRESULT
WINAPI
PSPropertyBag_ReadUnknown(
    _In_ IPropertyBag *Bag,
    _In_ PCWSTR Name,
    _In_ REFIID Iid,
    _Outptr_ void **Object)
{
    VARIANT Var;
    HRESULT hr;

    if (!Bag || !Name || !Object)
        return E_INVALIDARG;

    hr = PSPropertyBag_ReadType(Bag, Name, &Var, VT_UNKNOWN);
    if (FAILED(hr))
        return hr;

    hr = V_UNKNOWN(&Var) ? IUnknown_QueryInterface(V_UNKNOWN(&Var), Iid, Object) : E_FAIL;
    VariantClear(&Var);
    return hr;
}

HRESULT
WINAPI
PSPropertyBag_ReadStream(
    _In_ IPropertyBag *Bag,
    _In_ PCWSTR Name,
    _Outptr_ IStream **Value)
{
    if (!Bag || !Name || !Value)
        return E_INVALIDARG;

    return PSPropertyBag_ReadUnknown(Bag, Name, &IID_IStream, (void **)Value);
}

/* GUIDs are stored as "{...}" text or as a VT_ARRAY | VT_UI1 buffer */
HRESULT
WINAPI
PSPropertyBag_ReadGUID(
    _In_ IPropertyBag *Bag,
    _In_ PCWSTR Name,
    _Out_ GUID *Value)
{
    VARIANT Var;
    HRESULT hr;

    if (!Bag || !Name || !Value)
        return E_INVALIDARG;

    VariantInit(&Var);
    hr = IPropertyBag_Read(Bag, Name, &Var, NULL);
    if (FAILED(hr))
    {
        VariantInit(&Var);
        return hr;
    }

    if (V_VT(&Var) == VT_BSTR)
    {
        PCWSTR Text = V_BSTR(&Var) ? V_BSTR(&Var) : L"";

        hr = E_FAIL;
        if (wcslen(Text) == 38 && SUCCEEDED(IIDFromString(Text, Value)))
            hr = S_OK;
    }
    else
    {
        hr = VariantToBuffer(&Var, Value, sizeof(*Value));
    }

    VariantClear(&Var);
    return hr;
}

HRESULT
WINAPI
PSPropertyBag_ReadPropertyKey(
    _In_ IPropertyBag *Bag,
    _In_ PCWSTR Name,
    _Out_ PROPERTYKEY *Value)
{
    WCHAR Member[MAX_PATH];
    GUID FormatId = { 0 };
    DWORD PropertyId = 0;
    HRESULT hr;

    ZeroMemory(Value, sizeof(*Value));

    hr = StringCchPrintfW(Member, ARRAYSIZE(Member), L"%s:FMTID", Name);
    if (SUCCEEDED(hr))
        hr = PSPropertyBag_ReadGUID(Bag, Member, &FormatId);
    if (SUCCEEDED(hr))
        hr = StringCchPrintfW(Member, ARRAYSIZE(Member), L"%s:PID", Name);
    if (SUCCEEDED(hr))
        hr = PSPropertyBag_ReadDWORD(Bag, Member, &PropertyId);
    if (SUCCEEDED(hr))
    {
        Value->fmtid = FormatId;
        Value->pid = PropertyId;
    }
    return hr;
}

static
HRESULT
PsBagReadLongs(
    _In_ IPropertyBag *Bag,
    _In_ PCWSTR Name,
    _In_reads_(Count) const PCWSTR *Suffixes,
    _Out_writes_(Count) LONG **Values,
    _In_ ULONG Count,
    _In_ size_t RoomNeeded)
{
    PSBAG_MEMBER_NAME Member;
    HRESULT hr;
    ULONG Index;

    hr = PsBagMemberNameInit(&Member, Name, RoomNeeded);
    for (Index = 0; SUCCEEDED(hr) && Index < Count; Index++)
        hr = PSPropertyBag_ReadInt(Bag, PsBagMemberName(&Member, Suffixes[Index]), Values[Index]);
    return hr;
}

HRESULT
WINAPI
PSPropertyBag_ReadPOINTL(
    _In_ IPropertyBag *Bag,
    _In_ PCWSTR Name,
    _Out_ POINTL *Value)
{
    static const PCWSTR Suffixes[] = { L".x", L".y" };
    LONG *Members[2];

    if (!Bag || !Name || !Value)
        return E_INVALIDARG;

    Members[0] = &Value->x;
    Members[1] = &Value->y;
    return PsBagReadLongs(Bag, Name, Suffixes, Members, ARRAYSIZE(Members), 3);
}

HRESULT
WINAPI
PSPropertyBag_ReadPOINTS(
    _In_ IPropertyBag *Bag,
    _In_ PCWSTR Name,
    _Out_ POINTS *Value)
{
    POINTL Point = { 0, 0 };
    HRESULT hr;

    if (!Bag || !Name || !Value)
        return E_INVALIDARG;

    hr = PSPropertyBag_ReadPOINTL(Bag, Name, &Point);
    if (SUCCEEDED(hr))
    {
        Value->x = (SHORT)Point.x;
        Value->y = (SHORT)Point.y;
    }
    return hr;
}

HRESULT
WINAPI
PSPropertyBag_ReadRECTL(
    _In_ IPropertyBag *Bag,
    _In_ PCWSTR Name,
    _Out_ RECTL *Value)
{
    static const PCWSTR Suffixes[] = { L".left", L".top", L".right", L".bottom" };
    LONG *Members[4];

    if (!Bag || !Name || !Value)
        return E_INVALIDARG;

    Members[0] = &Value->left;
    Members[1] = &Value->top;
    Members[2] = &Value->right;
    Members[3] = &Value->bottom;
    return PsBagReadLongs(Bag, Name, Suffixes, Members, ARRAYSIZE(Members), 8);
}

static
HRESULT
PsBagWriteVariant(
    _In_opt_ IPropertyBag *Bag,
    _In_opt_ PCWSTR Name,
    _In_ VARIANT *Value)
{
    if (!Bag || !Name)
        return E_INVALIDARG;

    return IPropertyBag_Write(Bag, Name, Value);
}

HRESULT
WINAPI
PSPropertyBag_Delete(
    _In_ IPropertyBag *Bag,
    _In_ PCWSTR Name)
{
    VARIANT Var;

    ZeroMemory(&Var, sizeof(Var));
    return PsBagWriteVariant(Bag, Name, &Var);
}

HRESULT
WINAPI
PSPropertyBag_WriteBSTR(
    _In_ IPropertyBag *Bag,
    _In_ PCWSTR Name,
    _In_ BSTR Value)
{
    VARIANT Var;

    ZeroMemory(&Var, sizeof(Var));
    V_VT(&Var) = VT_BSTR;
    V_BSTR(&Var) = Value;
    return PsBagWriteVariant(Bag, Name, &Var);
}

HRESULT
WINAPI
PSPropertyBag_WriteStr(
    _In_ IPropertyBag *Bag,
    _In_ PCWSTR Name,
    _In_ PCWSTR Value)
{
    BSTR Copy;
    HRESULT hr;

    if (!Value)
        return E_INVALIDARG;

    Copy = SysAllocString(Value);
    if (!Copy)
        return E_OUTOFMEMORY;

    hr = PSPropertyBag_WriteBSTR(Bag, Name, Copy);
    SysFreeString(Copy);
    return hr;
}

HRESULT
WINAPI
PSPropertyBag_WriteBOOL(
    _In_ IPropertyBag *Bag,
    _In_ PCWSTR Name,
    _In_ BOOL Value)
{
    VARIANT Var;

    ZeroMemory(&Var, sizeof(Var));
    V_VT(&Var) = VT_BOOL;
    V_BOOL(&Var) = Value ? VARIANT_TRUE : VARIANT_FALSE;
    return PsBagWriteVariant(Bag, Name, &Var);
}

HRESULT
WINAPI
PSPropertyBag_WriteDWORD(
    _In_ IPropertyBag *Bag,
    _In_ PCWSTR Name,
    _In_ DWORD Value)
{
    VARIANT Var;

    ZeroMemory(&Var, sizeof(Var));
    V_VT(&Var) = VT_UI4;
    V_UI4(&Var) = Value;
    return PsBagWriteVariant(Bag, Name, &Var);
}

/* Also exported as PSPropertyBag_WriteLONG */
HRESULT
WINAPI
PSPropertyBag_WriteInt(
    _In_ IPropertyBag *Bag,
    _In_ PCWSTR Name,
    _In_ LONG Value)
{
    VARIANT Var;

    ZeroMemory(&Var, sizeof(Var));
    V_VT(&Var) = VT_I4;
    V_I4(&Var) = Value;
    return PsBagWriteVariant(Bag, Name, &Var);
}

HRESULT
WINAPI
PSPropertyBag_WriteSHORT(
    _In_ IPropertyBag *Bag,
    _In_ PCWSTR Name,
    _In_ SHORT Value)
{
    VARIANT Var;

    ZeroMemory(&Var, sizeof(Var));
    V_VT(&Var) = VT_UI2;
    V_UI2(&Var) = (USHORT)Value;
    return PsBagWriteVariant(Bag, Name, &Var);
}

HRESULT
WINAPI
PSPropertyBag_WriteULONGLONG(
    _In_ IPropertyBag *Bag,
    _In_ PCWSTR Name,
    _In_ ULONGLONG Value)
{
    VARIANT Var;

    ZeroMemory(&Var, sizeof(Var));
    V_VT(&Var) = VT_UI8;
    V_UI8(&Var) = Value;
    return PsBagWriteVariant(Bag, Name, &Var);
}

/* Also exported as PSPropertyBag_WriteStream */
HRESULT
WINAPI
PSPropertyBag_WriteUnknown(
    _In_ IPropertyBag *Bag,
    _In_ PCWSTR Name,
    _In_ IUnknown *Object)
{
    VARIANT Var;

    if (!Object)
        return E_INVALIDARG;

    ZeroMemory(&Var, sizeof(Var));
    V_VT(&Var) = VT_UNKNOWN;
    V_UNKNOWN(&Var) = Object;
    return PsBagWriteVariant(Bag, Name, &Var);
}

HRESULT
WINAPI
PSPropertyBag_WriteGUID(
    _In_ IPropertyBag *Bag,
    _In_ PCWSTR Name,
    _In_ const GUID *Value)
{
    VARIANT Var;
    HRESULT hr;

    if (!Bag || !Name || !Value)
        return E_INVALIDARG;

    ZeroMemory(&Var, sizeof(Var));
    hr = InitVariantFromGUIDAsString(Value, &Var);
    if (FAILED(hr))
        return hr;

    hr = IPropertyBag_Write(Bag, Name, &Var);
    VariantClear(&Var);
    return hr;
}

HRESULT
WINAPI
PSPropertyBag_WritePropertyKey(
    _In_ IPropertyBag *Bag,
    _In_ PCWSTR Name,
    _In_ const PROPERTYKEY *Value)
{
    WCHAR Member[MAX_PATH];
    HRESULT hr;

    hr = StringCchPrintfW(Member, ARRAYSIZE(Member), L"%s:FMTID", Name);
    if (SUCCEEDED(hr))
        hr = PSPropertyBag_WriteGUID(Bag, Member, &Value->fmtid);
    if (SUCCEEDED(hr))
        hr = StringCchPrintfW(Member, ARRAYSIZE(Member), L"%s:PID", Name);
    if (SUCCEEDED(hr))
        hr = PSPropertyBag_WriteDWORD(Bag, Member, Value->pid);
    return hr;
}

/* On failure the members already written are removed newest first until a delete succeeds */
static
HRESULT
PsBagWriteLongs(
    _In_ IPropertyBag *Bag,
    _In_ PCWSTR Name,
    _In_reads_(Count) const PCWSTR *Suffixes,
    _In_reads_(Count) const LONG *Values,
    _In_ ULONG Count,
    _In_ size_t RoomNeeded)
{
    PSBAG_MEMBER_NAME Member;
    HRESULT hr;
    ULONG Written;

    hr = PsBagMemberNameInit(&Member, Name, RoomNeeded);
    if (FAILED(hr))
        return hr;

    for (Written = 0; Written < Count; Written++)
    {
        hr = PSPropertyBag_WriteInt(Bag, PsBagMemberName(&Member, Suffixes[Written]), Values[Written]);
        if (FAILED(hr))
            break;
    }

    while (FAILED(hr) && Written > 0)
    {
        Written -= 1;
        hr = PSPropertyBag_Delete(Bag, PsBagMemberName(&Member, Suffixes[Written]));
    }

    return hr;
}

HRESULT
WINAPI
PSPropertyBag_WritePOINTL(
    _In_ IPropertyBag *Bag,
    _In_ PCWSTR Name,
    _In_ const POINTL *Value)
{
    static const PCWSTR Suffixes[] = { L".x", L".y" };
    LONG Members[2];

    if (!Bag || !Name || !Value)
        return E_INVALIDARG;

    Members[0] = Value->x;
    Members[1] = Value->y;
    return PsBagWriteLongs(Bag, Name, Suffixes, Members, ARRAYSIZE(Members), 3);
}

HRESULT
WINAPI
PSPropertyBag_WritePOINTS(
    _In_ IPropertyBag *Bag,
    _In_ PCWSTR Name,
    _In_ const POINTS *Value)
{
    POINTL Point;

    if (!Bag || !Name || !Value)
        return E_INVALIDARG;

    Point.x = Value->x;
    Point.y = Value->y;
    return PSPropertyBag_WritePOINTL(Bag, Name, &Point);
}

HRESULT
WINAPI
PSPropertyBag_WriteRECTL(
    _In_ IPropertyBag *Bag,
    _In_ PCWSTR Name,
    _In_ const RECTL *Value)
{
    static const PCWSTR Suffixes[] = { L".left", L".top", L".right", L".bottom" };
    LONG Members[4];

    if (!Bag || !Name || !Value)
        return E_INVALIDARG;

    Members[0] = Value->left;
    Members[1] = Value->top;
    Members[2] = Value->right;
    Members[3] = Value->bottom;
    return PsBagWriteLongs(Bag, Name, Suffixes, Members, ARRAYSIZE(Members), 8);
}
