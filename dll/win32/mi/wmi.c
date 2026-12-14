/*
 * PROJECT:     ReactOS Management Infrastructure API
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Local WMI backend for the WMIDCOM and WINRM protocols
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/* INCLUDES *******************************************************************/

#include "precomp.h"

WINE_DEFAULT_DEBUG_CHANNEL(mi);

/* TYPES **********************************************************************/

typedef struct _MIP_STRBUF
{
    PWSTR Data;
    SIZE_T Length;
    SIZE_T Capacity;
    BOOLEAN Failed;
} MIP_STRBUF, *PMIP_STRBUF;

typedef struct _MIP_OBJECT_PATH
{
    PWSTR Server;
    PWSTR Namespace;
    PWSTR ClassName;
    ULONG KeyCount;
    PWSTR *KeyNames;
    PWSTR *KeyValues;
    PBOOLEAN KeyQuoted;
} MIP_OBJECT_PATH, *PMIP_OBJECT_PATH;

typedef struct _MIP_WMI_PROPERTY
{
    BSTR Name;
    VARIANT Value;
    MI_Type Type;
    BOOLEAN Key;
} MIP_WMI_PROPERTY, *PMIP_WMI_PROPERTY;

static HRESULT MipObjectToInstance(_In_ IWbemClassObject *Object, _In_z_ PCWSTR Namespace, _In_ BOOLEAN KeysOnly, _In_opt_z_ PCWSTR ClassName, _Outptr_ MI_Instance **Instance);
static BOOLEAN MipBuildPath(_In_ const MI_Instance *Instance, _Inout_ PMIP_STRBUF Buffer);

/* STRING BUILDER *************************************************************/

static
VOID
MipBufAppend(
    _Inout_ PMIP_STRBUF Buffer,
    _In_reads_(Length) PCWSTR Text,
    _In_ SIZE_T Length)
{
    PWSTR Data;
    SIZE_T Capacity;

    if (Buffer->Failed)
        return;

    if (Buffer->Length + Length + 1 > Buffer->Capacity)
    {
        Capacity = max(Buffer->Capacity * 2, Buffer->Length + Length + 64);
        Data = MipReAlloc(Buffer->Data, Capacity * sizeof(WCHAR));
        if (!Data)
        {
            Buffer->Failed = TRUE;
            return;
        }
        Buffer->Data = Data;
        Buffer->Capacity = Capacity;
    }

    CopyMemory(Buffer->Data + Buffer->Length, Text, Length * sizeof(WCHAR));
    Buffer->Length += Length;
    Buffer->Data[Buffer->Length] = UNICODE_NULL;
}

static
VOID
MipBufAppendZ(
    _Inout_ PMIP_STRBUF Buffer,
    _In_z_ PCWSTR Text)
{
    MipBufAppend(Buffer, Text, wcslen(Text));
}

static
VOID
MipBufAppendQuoted(
    _Inout_ PMIP_STRBUF Buffer,
    _In_z_ PCWSTR Text)
{
    MipBufAppend(Buffer, L"\"", 1);
    for (; *Text; Text++)
    {
        if (*Text == L'"' || *Text == L'\\')
            MipBufAppend(Buffer, L"\\", 1);
        MipBufAppend(Buffer, Text, 1);
    }
    MipBufAppend(Buffer, L"\"", 1);
}

static
VOID
MipBufFree(
    _Inout_ PMIP_STRBUF Buffer)
{
    MipFree(Buffer->Data);
    ZeroMemory(Buffer, sizeof(*Buffer));
}

/* TYPE MAPPING ***************************************************************/

static
BOOLEAN
MipTypeFromCim(
    _In_ CIMTYPE CimType,
    _Out_ MI_Type *Type)
{
    MI_Type Base;

    switch (CimType & ~CIM_FLAG_ARRAY)
    {
        case CIM_SINT8:     Base = MI_SINT8; break;
        case CIM_UINT8:     Base = MI_UINT8; break;
        case CIM_SINT16:    Base = MI_SINT16; break;
        case CIM_UINT16:    Base = MI_UINT16; break;
        case CIM_SINT32:    Base = MI_SINT32; break;
        case CIM_UINT32:    Base = MI_UINT32; break;
        case CIM_SINT64:    Base = MI_SINT64; break;
        case CIM_UINT64:    Base = MI_UINT64; break;
        case CIM_REAL32:    Base = MI_REAL32; break;
        case CIM_REAL64:    Base = MI_REAL64; break;
        case CIM_BOOLEAN:   Base = MI_BOOLEAN; break;
        case CIM_STRING:    Base = MI_STRING; break;
        case CIM_DATETIME:  Base = MI_DATETIME; break;
        case CIM_REFERENCE: Base = MI_REFERENCE; break;
        case CIM_CHAR16:    Base = MI_CHAR16; break;
        case CIM_OBJECT:    Base = MI_INSTANCE; break;
        default:
            return FALSE;
    }

    *Type = (CimType & CIM_FLAG_ARRAY) ? (MI_Type)(Base | MI_ARRAY) : Base;
    return TRUE;
}

static
BOOLEAN
MipTypeFromVariant(
    _In_ VARTYPE VarType,
    _Out_ MI_Type *Type)
{
    MI_Type Base;

    switch (VarType & ~VT_ARRAY)
    {
        case VT_BOOL: Base = MI_BOOLEAN; break;
        case VT_UI1:  Base = MI_UINT8; break;
        case VT_I2:   Base = MI_SINT16; break;
        case VT_I4:   Base = MI_SINT32; break;
        case VT_R4:   Base = MI_REAL32; break;
        case VT_R8:   Base = MI_REAL64; break;
        case VT_BSTR: Base = MI_STRING; break;
        default:
            return FALSE;
    }

    *Type = (VarType & VT_ARRAY) ? (MI_Type)(Base | MI_ARRAY) : Base;
    return TRUE;
}

/* DATETIME *******************************************************************/

static
BOOLEAN
MipParseField(
    _In_reads_(Count) PCWSTR Text,
    _In_ ULONG Count,
    _Out_ MI_Uint32 *Value)
{
    ULONG Index;

    *Value = 0;
    for (Index = 0; Index < Count; Index++)
    {
        if (Text[Index] == L'*')
            continue;
        if (Text[Index] < L'0' || Text[Index] > L'9')
            return FALSE;
        *Value = *Value * 10 + (Text[Index] - L'0');
    }

    return TRUE;
}

/* CIM datetime text is yyyymmddHHMMSS.mmmmmmsUUU, an interval uses ':' as the sign */
static
BOOLEAN
MipDatetimeFromString(
    _In_z_ PCWSTR Text,
    _Out_ MI_Datetime *Datetime)
{
    MI_Uint32 Offset;

    ZeroMemory(Datetime, sizeof(*Datetime));

    if (wcslen(Text) != 25 || Text[14] != L'.')
        return FALSE;

    if (Text[21] == L':')
    {
        MI_Interval *Interval = &Datetime->u.interval;

        return MipParseField(Text, 8, &Interval->days) &&
               MipParseField(Text + 8, 2, &Interval->hours) &&
               MipParseField(Text + 10, 2, &Interval->minutes) &&
               MipParseField(Text + 12, 2, &Interval->seconds) &&
               MipParseField(Text + 15, 6, &Interval->microseconds);
    }

    if (Text[21] != L'+' && Text[21] != L'-')
        return FALSE;

    Datetime->isTimestamp = MI_TRUE;
    if (!MipParseField(Text, 4, &Datetime->u.timestamp.year) ||
        !MipParseField(Text + 4, 2, &Datetime->u.timestamp.month) ||
        !MipParseField(Text + 6, 2, &Datetime->u.timestamp.day) ||
        !MipParseField(Text + 8, 2, &Datetime->u.timestamp.hour) ||
        !MipParseField(Text + 10, 2, &Datetime->u.timestamp.minute) ||
        !MipParseField(Text + 12, 2, &Datetime->u.timestamp.second) ||
        !MipParseField(Text + 15, 6, &Datetime->u.timestamp.microseconds) ||
        !MipParseField(Text + 22, 3, &Offset))
    {
        return FALSE;
    }

    Datetime->u.timestamp.utc = (Text[21] == L'-') ? -(MI_Sint32)Offset : (MI_Sint32)Offset;
    return TRUE;
}

static
VOID
MipDatetimeToString(
    _In_ const MI_Datetime *Datetime,
    _Out_writes_(Count) PWSTR Text,
    _In_ SIZE_T Count)
{
    const MI_Timestamp *Stamp = &Datetime->u.timestamp;
    const MI_Interval *Interval = &Datetime->u.interval;

    if (Datetime->isTimestamp)
    {
        StringCchPrintfW(Text, Count, L"%04u%02u%02u%02u%02u%02u.%06u%c%03d",
                         Stamp->year, Stamp->month, Stamp->day, Stamp->hour, Stamp->minute,
                         Stamp->second, Stamp->microseconds, Stamp->utc < 0 ? L'-' : L'+',
                         Stamp->utc < 0 ? -Stamp->utc : Stamp->utc);
    }
    else
    {
        StringCchPrintfW(Text, Count, L"%08u%02u%02u%02u.%06u:000",
                         Interval->days, Interval->hours, Interval->minutes,
                         Interval->seconds, Interval->microseconds);
    }
}

/* OBJECT PATHS ***************************************************************/

static
VOID
MipFreePath(
    _Inout_ PMIP_OBJECT_PATH Path)
{
    ULONG Index;

    for (Index = 0; Index < Path->KeyCount; Index++)
    {
        MipFree(Path->KeyNames[Index]);
        MipFree(Path->KeyValues[Index]);
    }

    MipFree(Path->KeyNames);
    MipFree(Path->KeyValues);
    MipFree(Path->KeyQuoted);
    MipFree(Path->Server);
    MipFree(Path->Namespace);
    MipFree(Path->ClassName);
    ZeroMemory(Path, sizeof(*Path));
}

static
PWSTR
MipDupRange(
    _In_reads_(Length) PCWSTR Start,
    _In_ SIZE_T Length)
{
    PWSTR Copy = MipAlloc((Length + 1) * sizeof(WCHAR));

    if (Copy)
        CopyMemory(Copy, Start, Length * sizeof(WCHAR));
    return Copy;
}

static
BOOLEAN
MipIsSeparator(
    _In_ WCHAR Char)
{
    return Char == L'\\' || Char == L'/';
}

/* Splits \\server\namespace:Class.Key="value",Key2=5 into its parts */
static
BOOLEAN
MipParsePath(
    _In_z_ PCWSTR Text,
    _Out_ PMIP_OBJECT_PATH Path)
{
    PCWSTR Walk = Text;
    PCWSTR Start;
    PCWSTR Colon;
    PCWSTR Stop;
    ULONG Slots = 1;
    MIP_STRBUF Value;

    ZeroMemory(Path, sizeof(*Path));

    if (MipIsSeparator(Walk[0]) && MipIsSeparator(Walk[1]))
    {
        Walk += 2;
        for (Start = Walk; *Walk && !MipIsSeparator(*Walk); Walk++);
        Path->Server = MipDupRange(Start, Walk - Start);
        if (*Walk)
            Walk++;
    }

    Colon = wcschr(Walk, L':');
    Stop = wcspbrk(Walk, L".=\"");
    if (Colon && (!Stop || Colon < Stop))
    {
        Path->Namespace = MipDupRange(Walk, Colon - Walk);
        Walk = Colon + 1;
    }

    for (Start = Walk; *Walk && *Walk != L'.' && *Walk != L'='; Walk++);
    Path->ClassName = MipDupRange(Start, Walk - Start);
    if (!Path->ClassName || !*Path->ClassName)
        goto Failure;

    if (*Walk != L'.')
        return TRUE;
    Walk++;

    for (Start = Walk; *Start; Start++)
    {
        if (*Start == L',')
            Slots++;
    }

    Path->KeyNames = MipAlloc(sizeof(PWSTR) * Slots);
    Path->KeyValues = MipAlloc(sizeof(PWSTR) * Slots);
    Path->KeyQuoted = MipAlloc(sizeof(BOOLEAN) * Slots);
    if (!Path->KeyNames || !Path->KeyValues || !Path->KeyQuoted)
        goto Failure;

    while (*Walk && Path->KeyCount < Slots)
    {
        for (Start = Walk; *Walk && *Walk != L'='; Walk++);
        if (*Walk != L'=')
            goto Failure;

        Path->KeyNames[Path->KeyCount] = MipDupRange(Start, Walk - Start);
        Walk++;

        ZeroMemory(&Value, sizeof(Value));
        if (*Walk == L'"')
        {
            Path->KeyQuoted[Path->KeyCount] = TRUE;
            for (Walk++; *Walk && *Walk != L'"'; Walk++)
            {
                if (*Walk == L'\\' && Walk[1])
                    Walk++;
                MipBufAppend(&Value, Walk, 1);
            }
            if (*Walk == L'"')
                Walk++;
            MipBufAppend(&Value, L"", 0);
        }
        else
        {
            for (Start = Walk; *Walk && *Walk != L','; Walk++);
            MipBufAppend(&Value, Start, Walk - Start);
            MipBufAppend(&Value, L"", 0);
        }

        Path->KeyValues[Path->KeyCount] = Value.Data;
        if (!Path->KeyNames[Path->KeyCount] || Value.Failed || !Value.Data)
        {
            MipFree(Value.Data);
            Path->KeyValues[Path->KeyCount] = NULL;
            Path->KeyCount++;
            goto Failure;
        }
        Path->KeyCount++;

        if (*Walk == L',')
            Walk++;
    }

    return TRUE;

Failure:
    MipFreePath(Path);
    return FALSE;
}

static
VOID
MipToMiNamespace(
    _Inout_z_ PWSTR Namespace)
{
    for (; *Namespace; Namespace++)
    {
        if (*Namespace == L'\\')
            *Namespace = L'/';
    }
}

/* A reference value becomes a key-only instance of the referenced class */
static
MI_Instance *
MipPathToInstance(
    _In_z_ PCWSTR Text,
    _In_z_ PCWSTR DefaultNamespace)
{
    MIP_OBJECT_PATH Path;
    MI_Instance *Instance;
    MI_Value Value;
    MI_Type Type;
    PWSTR End;
    ULONG Index;

    if (!MipParsePath(Text, &Path))
        return NULL;

    if (MipInstanceCreateDynamic(Path.ClassName, &Instance) != MI_RESULT_OK)
    {
        MipFreePath(&Path);
        return NULL;
    }

    if (Path.Namespace)
        MipToMiNamespace(Path.Namespace);
    Instance->ft->SetNameSpace(Instance, Path.Namespace ? Path.Namespace : DefaultNamespace);
    if (Path.Server)
        Instance->ft->SetServerName(Instance, Path.Server);

    for (Index = 0; Index < Path.KeyCount; Index++)
    {
        PWSTR Raw = Path.KeyValues[Index];

        ZeroMemory(&Value, sizeof(Value));
        Type = MI_STRING;
        Value.string = Raw;

        if (!Path.KeyQuoted[Index])
        {
            if (!_wcsicmp(Raw, L"TRUE") || !_wcsicmp(Raw, L"FALSE"))
            {
                Type = MI_BOOLEAN;
                Value.boolean = (towupper(Raw[0]) == L'T');
            }
            else if (*Raw == L'-')
            {
                Value.sint64 = _wcstoi64(Raw, &End, 10);
                if (!*End)
                    Type = MI_SINT64;
                else
                    Value.string = Raw;
            }
            else if (*Raw >= L'0' && *Raw <= L'9')
            {
                Value.uint64 = _wcstoui64(Raw, &End, 10);
                if (!*End)
                    Type = MI_UINT64;
                else
                    Value.string = Raw;
            }
        }

        Instance->ft->AddElement(Instance, Path.KeyNames[Index], &Value, Type, MI_FLAG_KEY);
    }

    MipFreePath(&Path);
    return Instance;
}

static
BOOLEAN
MipAppendPathValue(
    _Inout_ PMIP_STRBUF Buffer,
    _In_ const MI_Value *Value,
    _In_ MI_Type Type)
{
    WCHAR Number[64];

    switch (Type)
    {
        case MI_STRING:
            MipBufAppendQuoted(Buffer, Value->string);
            return TRUE;

        case MI_BOOLEAN:
            MipBufAppendZ(Buffer, Value->boolean ? L"TRUE" : L"FALSE");
            return TRUE;

        case MI_UINT8:  StringCchPrintfW(Number, ARRAYSIZE(Number), L"%u", Value->uint8); break;
        case MI_SINT8:  StringCchPrintfW(Number, ARRAYSIZE(Number), L"%d", Value->sint8); break;
        case MI_UINT16: StringCchPrintfW(Number, ARRAYSIZE(Number), L"%u", Value->uint16); break;
        case MI_SINT16: StringCchPrintfW(Number, ARRAYSIZE(Number), L"%d", Value->sint16); break;
        case MI_CHAR16: StringCchPrintfW(Number, ARRAYSIZE(Number), L"%u", Value->char16); break;
        case MI_UINT32: StringCchPrintfW(Number, ARRAYSIZE(Number), L"%u", Value->uint32); break;
        case MI_SINT32: StringCchPrintfW(Number, ARRAYSIZE(Number), L"%d", Value->sint32); break;
        case MI_UINT64: StringCchPrintfW(Number, ARRAYSIZE(Number), L"%I64u", Value->uint64); break;
        case MI_SINT64: StringCchPrintfW(Number, ARRAYSIZE(Number), L"%I64d", Value->sint64); break;
        case MI_REAL32: StringCchPrintfW(Number, ARRAYSIZE(Number), L"%.9g", (double)Value->real32); break;
        case MI_REAL64: StringCchPrintfW(Number, ARRAYSIZE(Number), L"%.17g", Value->real64); break;

        case MI_DATETIME:
            MipDatetimeToString(&Value->datetime, Number, ARRAYSIZE(Number));
            MipBufAppendQuoted(Buffer, Number);
            return TRUE;

        case MI_REFERENCE:
        {
            MIP_STRBUF Inner = { 0 };
            BOOLEAN Built = MipBuildPath(Value->reference, &Inner);

            if (Built && !Inner.Failed)
                MipBufAppendQuoted(Buffer, Inner.Data);
            MipBufFree(&Inner);
            return Built;
        }

        default:
            return FALSE;
    }

    MipBufAppendZ(Buffer, Number);
    return TRUE;
}

/* Builds Class.Key=value[,...] from the key properties, Class=@ when there are none */
static
BOOLEAN
MipBuildPath(
    _In_ const MI_Instance *Instance,
    _Inout_ PMIP_STRBUF Buffer)
{
    const MI_Char *ClassName;
    const MI_Char *Name;
    MI_Uint32 Count;
    MI_Uint32 Index;
    MI_Uint32 Flags;
    MI_Value Value;
    MI_Type Type;
    BOOLEAN First = TRUE;

    if (!Instance || !Instance->ft ||
        Instance->ft->GetClassName(Instance, &ClassName) != MI_RESULT_OK || !ClassName ||
        Instance->ft->GetElementCount(Instance, &Count) != MI_RESULT_OK)
    {
        return FALSE;
    }

    MipBufAppendZ(Buffer, ClassName);

    for (Index = 0; Index < Count; Index++)
    {
        if (Instance->ft->GetElementAt(Instance, Index, &Name, &Value, &Type, &Flags) != MI_RESULT_OK)
            return FALSE;
        if (!(Flags & MI_FLAG_KEY) || (Flags & MI_FLAG_NULL))
            continue;

        MipBufAppend(Buffer, First ? L"." : L",", 1);
        MipBufAppendZ(Buffer, Name);
        MipBufAppend(Buffer, L"=", 1);
        if (!MipAppendPathValue(Buffer, &Value, Type))
            return FALSE;
        First = FALSE;
    }

    if (First)
        MipBufAppendZ(Buffer, L"=@");

    return !Buffer->Failed;
}

/* VARIANT TO MI **************************************************************/

static
BOOLEAN
MipVariantToInteger(
    _In_ const VARIANT *Variant,
    _Out_ LONGLONG *Value)
{
    switch (V_VT(Variant))
    {
        case VT_I1:   *Value = V_I1(Variant); return TRUE;
        case VT_UI1:  *Value = V_UI1(Variant); return TRUE;
        case VT_I2:   *Value = V_I2(Variant); return TRUE;
        case VT_UI2:  *Value = V_UI2(Variant); return TRUE;
        case VT_I4:   *Value = V_I4(Variant); return TRUE;
        case VT_UI4:  *Value = V_UI4(Variant); return TRUE;
        case VT_INT:  *Value = V_INT(Variant); return TRUE;
        case VT_UINT: *Value = V_UINT(Variant); return TRUE;
        case VT_I8:   *Value = V_I8(Variant); return TRUE;
        case VT_UI8:  *Value = (LONGLONG)V_UI8(Variant); return TRUE;
        case VT_BOOL: *Value = (V_BOOL(Variant) != VARIANT_FALSE); return TRUE;
        case VT_R4:   *Value = (LONGLONG)V_R4(Variant); return TRUE;
        case VT_R8:   *Value = (LONGLONG)V_R8(Variant); return TRUE;

        case VT_BSTR:
            if (!V_BSTR(Variant))
                return FALSE;
            *Value = (V_BSTR(Variant)[0] == L'-') ? _wcstoi64(V_BSTR(Variant), NULL, 10) :
                                                    (LONGLONG)_wcstoui64(V_BSTR(Variant), NULL, 10);
            return TRUE;

        default:
            return FALSE;
    }
}

static
BOOLEAN
MipScalarFromVariant(
    _In_ VARIANT *Variant,
    _In_ MI_Type Type,
    _In_z_ PCWSTR Namespace,
    _Out_ PVOID Storage)
{
    MI_Value *Value = Storage;
    LONGLONG Integer;
    VARIANT Converted;
    IWbemClassObject *Object;
    MI_Instance *Instance;

    if (V_VT(Variant) == VT_NULL || V_VT(Variant) == VT_EMPTY)
        return FALSE;

    switch (Type)
    {
        case MI_BOOLEAN:
        case MI_UINT8:
        case MI_SINT8:
        case MI_UINT16:
        case MI_SINT16:
        case MI_UINT32:
        case MI_SINT32:
        case MI_UINT64:
        case MI_SINT64:
        case MI_CHAR16:
            if (!MipVariantToInteger(Variant, &Integer))
            {
                if (Type != MI_CHAR16 || V_VT(Variant) != VT_BSTR || !V_BSTR(Variant))
                    return FALSE;
                Integer = V_BSTR(Variant)[0];
            }

            switch (Type)
            {
                case MI_BOOLEAN: Value->boolean = (Integer != 0); break;
                case MI_UINT8:   Value->uint8 = (MI_Uint8)Integer; break;
                case MI_SINT8:   Value->sint8 = (MI_Sint8)Integer; break;
                case MI_UINT16:  Value->uint16 = (MI_Uint16)Integer; break;
                case MI_SINT16:  Value->sint16 = (MI_Sint16)Integer; break;
                case MI_CHAR16:  Value->char16 = (MI_Char16)Integer; break;
                case MI_UINT32:  Value->uint32 = (MI_Uint32)Integer; break;
                case MI_SINT32:  Value->sint32 = (MI_Sint32)Integer; break;
                case MI_UINT64:  Value->uint64 = (MI_Uint64)Integer; break;
                default:         Value->sint64 = Integer; break;
            }
            return TRUE;

        case MI_REAL32:
        case MI_REAL64:
            VariantInit(&Converted);
            if (FAILED(VariantChangeType(&Converted, Variant, 0, VT_R8)))
                return FALSE;
            if (Type == MI_REAL32)
                Value->real32 = (MI_Real32)V_R8(&Converted);
            else
                Value->real64 = V_R8(&Converted);
            return TRUE;

        case MI_DATETIME:
            if (V_VT(Variant) != VT_BSTR || !V_BSTR(Variant))
                return FALSE;
            return MipDatetimeFromString(V_BSTR(Variant), &Value->datetime);

        case MI_STRING:
            if (V_VT(Variant) == VT_BSTR)
            {
                Value->string = MipStrDup(V_BSTR(Variant) ? V_BSTR(Variant) : L"");
                return Value->string != NULL;
            }

            VariantInit(&Converted);
            if (FAILED(VariantChangeType(&Converted, Variant, 0, VT_BSTR)))
                return FALSE;
            Value->string = MipStrDup(V_BSTR(&Converted) ? V_BSTR(&Converted) : L"");
            VariantClear(&Converted);
            return Value->string != NULL;

        case MI_REFERENCE:
            if (V_VT(Variant) != VT_BSTR || !V_BSTR(Variant))
                return FALSE;
            Value->reference = MipPathToInstance(V_BSTR(Variant), Namespace);
            return Value->reference != NULL;

        case MI_INSTANCE:
            if ((V_VT(Variant) != VT_UNKNOWN && V_VT(Variant) != VT_DISPATCH) || !V_UNKNOWN(Variant))
                return FALSE;
            if (FAILED(IUnknown_QueryInterface(V_UNKNOWN(Variant), &IID_IWbemClassObject, (void **)&Object)))
                return FALSE;
            Instance = NULL;
            MipObjectToInstance(Object, Namespace, FALSE, NULL, &Instance);
            IWbemClassObject_Release(Object);
            Value->instance = Instance;
            return Instance != NULL;

        default:
            return FALSE;
    }
}

static
BOOLEAN
MipValueFromVariant(
    _In_ VARIANT *Variant,
    _In_ MI_Type Type,
    _In_z_ PCWSTR Namespace,
    _Out_ MI_Value *Value)
{
    MI_Type ElementType = (MI_Type)(Type & ~MI_ARRAY);
    MI_Uint32 ElementSize = MipTypeSize(ElementType);
    SAFEARRAY *Array;
    VARTYPE VarType;
    LONG Lower;
    LONG Upper;
    LONG Index;
    MI_Uint32 Count;
    PUCHAR Data;
    VARIANT Element;

    ZeroMemory(Value, sizeof(*Value));

    if (!MipIsArrayType(Type))
        return MipScalarFromVariant(Variant, Type, Namespace, Value);

    if (!(V_VT(Variant) & VT_ARRAY) || !V_ARRAY(Variant))
        return FALSE;

    Array = V_ARRAY(Variant);
    if (FAILED(SafeArrayGetVartype(Array, &VarType)) ||
        FAILED(SafeArrayGetLBound(Array, 1, &Lower)) ||
        FAILED(SafeArrayGetUBound(Array, 1, &Upper)))
    {
        return FALSE;
    }

    Count = (Upper >= Lower) ? (MI_Uint32)(Upper - Lower + 1) : 0;
    Value->array.size = Count;
    if (!Count)
        return TRUE;

    Data = MipAlloc((SIZE_T)ElementSize * Count);
    if (!Data)
        return FALSE;

    for (Index = Lower; Index <= Upper; Index++)
    {
        VariantInit(&Element);
        if (VarType == VT_VARIANT)
        {
            if (FAILED(SafeArrayGetElement(Array, &Index, &Element)))
                continue;
        }
        else
        {
            if (FAILED(SafeArrayGetElement(Array, &Index, &V_UI1(&Element))))
                continue;
            V_VT(&Element) = VarType;
        }

        MipScalarFromVariant(&Element, ElementType, Namespace, Data + (SIZE_T)(Index - Lower) * ElementSize);
        VariantClear(&Element);
    }

    Value->array.data = Data;
    return TRUE;
}

/* MI TO VARIANT **************************************************************/

static
HRESULT
MipScalarToVariant(
    _In_ const VOID *Storage,
    _In_ MI_Type Type,
    _Out_ VARIANT *Variant)
{
    const MI_Value *Value = Storage;
    WCHAR Text[64];
    MIP_STRBUF Path = { 0 };

    VariantInit(Variant);

    switch (Type)
    {
        case MI_BOOLEAN:
            V_VT(Variant) = VT_BOOL;
            V_BOOL(Variant) = Value->boolean ? VARIANT_TRUE : VARIANT_FALSE;
            return S_OK;

        case MI_UINT8:
            V_VT(Variant) = VT_UI1;
            V_UI1(Variant) = Value->uint8;
            return S_OK;

        case MI_SINT8:
            V_VT(Variant) = VT_I2;
            V_I2(Variant) = Value->sint8;
            return S_OK;

        case MI_SINT16:
            V_VT(Variant) = VT_I2;
            V_I2(Variant) = Value->sint16;
            return S_OK;

        case MI_CHAR16:
            V_VT(Variant) = VT_I2;
            V_I2(Variant) = (SHORT)Value->char16;
            return S_OK;

        case MI_UINT16:
            V_VT(Variant) = VT_I4;
            V_I4(Variant) = Value->uint16;
            return S_OK;

        case MI_UINT32:
        case MI_SINT32:
            V_VT(Variant) = VT_I4;
            V_I4(Variant) = Value->sint32;
            return S_OK;

        case MI_REAL32:
            V_VT(Variant) = VT_R4;
            V_R4(Variant) = Value->real32;
            return S_OK;

        case MI_REAL64:
            V_VT(Variant) = VT_R8;
            V_R8(Variant) = Value->real64;
            return S_OK;

        case MI_UINT64:
        case MI_SINT64:
            StringCchPrintfW(Text, ARRAYSIZE(Text), (Type == MI_UINT64) ? L"%I64u" : L"%I64d", Value->uint64);
            break;

        case MI_DATETIME:
            MipDatetimeToString(&Value->datetime, Text, ARRAYSIZE(Text));
            break;

        case MI_STRING:
            V_VT(Variant) = VT_BSTR;
            V_BSTR(Variant) = SysAllocString(Value->string ? Value->string : L"");
            return V_BSTR(Variant) ? S_OK : E_OUTOFMEMORY;

        case MI_REFERENCE:
            if (!MipBuildPath(Value->reference, &Path))
            {
                MipBufFree(&Path);
                return WBEM_E_INVALID_PARAMETER;
            }
            V_VT(Variant) = VT_BSTR;
            V_BSTR(Variant) = SysAllocString(Path.Data);
            MipBufFree(&Path);
            return V_BSTR(Variant) ? S_OK : E_OUTOFMEMORY;

        default:
            FIXME("MI type %d has no WMI conversion\n", Type);
            return WBEM_E_TYPE_MISMATCH;
    }

    V_VT(Variant) = VT_BSTR;
    V_BSTR(Variant) = SysAllocString(Text);
    return V_BSTR(Variant) ? S_OK : E_OUTOFMEMORY;
}

static
VARTYPE
MipVarTypeOf(
    _In_ MI_Type Type)
{
    switch (Type)
    {
        case MI_BOOLEAN: return VT_BOOL;
        case MI_UINT8:   return VT_UI1;
        case MI_SINT8:
        case MI_SINT16:
        case MI_CHAR16:  return VT_I2;
        case MI_UINT16:
        case MI_UINT32:
        case MI_SINT32:  return VT_I4;
        case MI_REAL32:  return VT_R4;
        case MI_REAL64:  return VT_R8;
        case MI_INSTANCE: return VT_EMPTY;
        default:         return VT_BSTR;
    }
}

static
HRESULT
MipValueToVariant(
    _In_ const MI_Value *Value,
    _In_ MI_Type Type,
    _Out_ VARIANT *Variant)
{
    MI_Type ElementType = (MI_Type)(Type & ~MI_ARRAY);
    MI_Uint32 ElementSize = MipTypeSize(ElementType);
    VARTYPE ElementVarType = MipVarTypeOf(ElementType);
    SAFEARRAY *Array;
    VARIANT Element;
    LONG Index;
    HRESULT Status = S_OK;

    if (!MipIsArrayType(Type))
        return MipScalarToVariant(Value, Type, Variant);

    VariantInit(Variant);
    if (ElementVarType == VT_EMPTY)
        return WBEM_E_TYPE_MISMATCH;

    Array = SafeArrayCreateVector(ElementVarType, 0, Value->array.size);
    if (!Array)
        return E_OUTOFMEMORY;

    for (Index = 0; Index < (LONG)Value->array.size; Index++)
    {
        Status = MipScalarToVariant((const UCHAR *)Value->array.data + (SIZE_T)Index * ElementSize, ElementType, &Element);
        if (FAILED(Status))
            break;

        if (V_VT(&Element) == VT_BSTR)
            Status = SafeArrayPutElement(Array, &Index, V_BSTR(&Element));
        else
            Status = SafeArrayPutElement(Array, &Index, &V_UI1(&Element));
        VariantClear(&Element);
        if (FAILED(Status))
            break;
    }

    if (FAILED(Status))
    {
        SafeArrayDestroy(Array);
        return Status;
    }

    V_VT(Variant) = VT_ARRAY | ElementVarType;
    V_ARRAY(Variant) = Array;
    return S_OK;
}

/* OBJECT CONVERSION **********************************************************/

/* IWbemServices::PutInstance write modes */
#define MIP_WBEM_UPDATE_ONLY 0x1
#define MIP_WBEM_CREATE_ONLY 0x2

static
PWSTR
MipGetSystemString(
    _In_ IWbemClassObject *Object,
    _In_z_ PCWSTR Name)
{
    VARIANT Value;
    PWSTR Result = NULL;

    VariantInit(&Value);
    if (SUCCEEDED(IWbemClassObject_Get(Object, Name, 0, &Value, NULL, NULL)) &&
        V_VT(&Value) == VT_BSTR && V_BSTR(&Value) && *V_BSTR(&Value))
    {
        Result = MipStrDup(V_BSTR(&Value));
    }

    VariantClear(&Value);
    return Result;
}

static
VOID
MipFreeProperties(
    _Inout_updates_opt_(Count) PMIP_WMI_PROPERTY Properties,
    _In_ ULONG Count)
{
    ULONG Index;

    if (!Properties)
        return;

    for (Index = 0; Index < Count; Index++)
    {
        SysFreeString(Properties[Index].Name);
        VariantClear(&Properties[Index].Value);
    }

    MipFree(Properties);
}

/* Reads the non-system properties and their values in declaration order */
static
HRESULT
MipReadProperties(
    _In_ IWbemClassObject *Object,
    _Outptr_result_buffer_maybenull_(*Count) PMIP_WMI_PROPERTY *Properties,
    _Out_ PULONG Count)
{
    PMIP_WMI_PROPERTY List = NULL;
    PMIP_WMI_PROPERTY Grown;
    ULONG Capacity = 0;
    ULONG Used = 0;
    BSTR Name;
    VARIANT Value;
    CIMTYPE CimType;
    MI_Type Type;
    HRESULT Status;

    *Properties = NULL;
    *Count = 0;

    Status = IWbemClassObject_BeginEnumeration(Object, WBEM_FLAG_NONSYSTEM_ONLY);
    if (FAILED(Status))
        return Status;

    for (;;)
    {
        Name = NULL;
        VariantInit(&Value);
        Status = IWbemClassObject_Next(Object, 0, &Name, &Value, &CimType, NULL);
        if (Status != S_OK)
        {
            if (SUCCEEDED(Status))
                Status = S_OK;
            break;
        }

        if (!MipTypeFromCim(CimType, &Type))
        {
            SysFreeString(Name);
            VariantClear(&Value);
            continue;
        }

        if (Used == Capacity)
        {
            Capacity = Capacity ? Capacity * 2 : 16;
            Grown = MipReAlloc(List, sizeof(*List) * Capacity);
            if (!Grown)
            {
                SysFreeString(Name);
                VariantClear(&Value);
                Status = E_OUTOFMEMORY;
                break;
            }
            List = Grown;
        }

        List[Used].Name = Name;
        List[Used].Value = Value;
        List[Used].Type = Type;
        List[Used].Key = FALSE;
        Used++;
    }

    IWbemClassObject_EndEnumeration(Object);

    if (FAILED(Status))
    {
        MipFreeProperties(List, Used);
        return Status;
    }

    *Properties = List;
    *Count = Used;
    return S_OK;
}

static
HRESULT
MipObjectToInstance(
    _In_ IWbemClassObject *Object,
    _In_z_ PCWSTR Namespace,
    _In_ BOOLEAN KeysOnly,
    _In_opt_z_ PCWSTR ClassName,
    _Outptr_ MI_Instance **Instance)
{
    PMIP_WMI_PROPERTY Properties = NULL;
    ULONG Count = 0;
    ULONG Index;
    ULONG Key;
    PWSTR ObjectClass = NULL;
    PWSTR SuperClass;
    PWSTR Server;
    PWSTR RelPath;
    MIP_OBJECT_PATH Path;
    PMIP_CLASSDECL Decl = NULL;
    MI_Instance *Created = NULL;
    MI_Uint32 Slot = 0;
    MI_Value Value;
    HRESULT Status;

    *Instance = NULL;

    if (!ClassName)
    {
        ObjectClass = MipGetSystemString(Object, L"__CLASS");
        if (!ObjectClass)
            return WBEM_E_INVALID_OBJECT;
        ClassName = ObjectClass;
    }

    SuperClass = MipGetSystemString(Object, L"__SUPERCLASS");
    Server = MipGetSystemString(Object, L"__SERVER");
    RelPath = MipGetSystemString(Object, L"__RELPATH");

    Status = MipReadProperties(Object, &Properties, &Count);
    if (FAILED(Status))
        goto Cleanup;

    /* Keys are the properties named in the relative path */
    if (RelPath && MipParsePath(RelPath, &Path))
    {
        for (Key = 0; Key < Path.KeyCount; Key++)
        {
            for (Index = 0; Index < Count; Index++)
            {
                if (!_wcsicmp(Properties[Index].Name, Path.KeyNames[Key]))
                    Properties[Index].Key = TRUE;
            }
        }
        MipFreePath(&Path);
    }

    Status = E_OUTOFMEMORY;
    Decl = MipDeclCreate(ClassName, MI_FLAG_CLASS);
    if (!Decl || MipDeclSetSuperClass(Decl, SuperClass, NULL) != MI_RESULT_OK)
        goto Cleanup;

    for (Index = 0; Index < Count; Index++)
    {
        if (KeysOnly && !Properties[Index].Key)
            continue;

        if (MipDeclAddProperty(Decl,
                               Properties[Index].Name,
                               Properties[Index].Type,
                               MI_FLAG_PROPERTY | (Properties[Index].Key ? MI_FLAG_KEY : 0),
                               NULL) != MI_RESULT_OK)
        {
            goto Cleanup;
        }
    }

    if (MipInstanceCreate(Decl, FALSE, Namespace, Server, &Created) != MI_RESULT_OK)
        goto Cleanup;

    /* Values from the server start out unmodified */
    for (Index = 0; Index < Count; Index++)
    {
        if (KeysOnly && !Properties[Index].Key)
            continue;

        if (MipValueFromVariant(&Properties[Index].Value, Properties[Index].Type, Namespace, &Value) &&
            Created->ft->SetElementAt(Created,
                                      Slot,
                                      &Value,
                                      Properties[Index].Type,
                                      MI_FLAG_ADOPT | MI_FLAG_NOT_MODIFIED) != MI_RESULT_OK)
        {
            MipValueFree(&Value, Properties[Index].Type);
        }
        Slot++;
    }

    *Instance = Created;
    Status = S_OK;

Cleanup:
    MipDeclRelease(Decl);
    MipFreeProperties(Properties, Count);
    MipFree(ObjectClass);
    MipFree(SuperClass);
    MipFree(Server);
    MipFree(RelPath);
    return Status;
}

static
MI_Uint32
MipFlavorToFlags(
    _In_ LONG Flavor)
{
    MI_Uint32 Flags;

    Flags = (Flavor & WBEM_FLAVOR_FLAG_PROPAGATE_TO_DERIVED_CLASS) ? MI_FLAG_TOSUBCLASS : MI_FLAG_RESTRICTED;
    Flags |= (Flavor & WBEM_FLAVOR_NOT_OVERRIDABLE) ? MI_FLAG_DISABLEOVERRIDE : MI_FLAG_ENABLEOVERRIDE;
    if (Flavor & WBEM_FLAVOR_AMENDED)
        Flags |= MI_FLAG_TRANSLATABLE;

    return Flags;
}

static
MI_Uint32
MipQualifierFeature(
    _In_z_ PCWSTR Name)
{
    static const struct
    {
        PCWSTR Name;
        MI_Uint32 Flag;
    } Features[] =
    {
        { L"key", MI_FLAG_KEY },
        { L"abstract", MI_FLAG_ABSTRACT },
        { L"association", MI_FLAG_ASSOCIATION },
        { L"indication", MI_FLAG_INDICATION },
        { L"required", MI_FLAG_REQUIRED },
        { L"static", MI_FLAG_STATIC },
        { L"in", MI_FLAG_IN },
        { L"out", MI_FLAG_OUT },
    };
    ULONG Index;

    for (Index = 0; Index < ARRAYSIZE(Features); Index++)
    {
        if (!_wcsicmp(Name, Features[Index].Name))
            return Features[Index].Flag;
    }

    return 0;
}

/* Copies a WMI qualifier set, folding boolean feature qualifiers into Flags */
static
VOID
MipReadQualifiers(
    _In_ IWbemQualifierSet *Set,
    _Inout_ MI_Qualifier MI_CONST *MI_CONST **Target,
    _Inout_ MI_Uint32 *Count,
    _Inout_ MI_Uint32 *Flags,
    _Inout_opt_ MI_CONST MI_Char **ReferenceClass)
{
    MI_Qualifier **Qualifiers = (MI_Qualifier **)*Target;
    SAFEARRAY *Names = NULL;
    LONG Lower = 0;
    LONG Upper = -1;
    LONG Index;
    BSTR Name;
    VARIANT Value;
    LONG Flavor;
    MI_Type Type;
    MI_Value Converted;
    PCWSTR Text;

    if (FAILED(IWbemQualifierSet_GetNames(Set, 0, &Names)) || !Names)
        return;

    if (FAILED(SafeArrayGetLBound(Names, 1, &Lower)) || FAILED(SafeArrayGetUBound(Names, 1, &Upper)))
        Upper = Lower - 1;

    for (Index = Lower; Index <= Upper; Index++)
    {
        Name = NULL;
        if (FAILED(SafeArrayGetElement(Names, &Index, &Name)) || !Name)
            continue;

        VariantInit(&Value);
        Flavor = 0;
        if (SUCCEEDED(IWbemQualifierSet_Get(Set, Name, 0, &Value, &Flavor)) &&
            MipTypeFromVariant(V_VT(&Value), &Type) &&
            MipValueFromVariant(&Value, Type, L"", &Converted))
        {
            MipQualifierAppend(&Qualifiers, Count, Name, Type, MipFlavorToFlags(Flavor), &Converted);

            if (Type == MI_BOOLEAN && Converted.boolean)
                *Flags |= MipQualifierFeature(Name);

            if (Type == MI_STRING && ReferenceClass && !*ReferenceClass && !_wcsicmp(Name, L"CIMTYPE"))
            {
                Text = Converted.string;
                if (!_wcsnicmp(Text, L"ref:", 4) && Text[4])
                    *ReferenceClass = MipStrDup(Text + 4);
                else if (!_wcsnicmp(Text, L"object:", 7) && Text[7])
                    *ReferenceClass = MipStrDup(Text + 7);
            }

            MipValueFree(&Converted, Type);
        }

        VariantClear(&Value);
        SysFreeString(Name);
    }

    *Target = (MI_Qualifier MI_CONST *MI_CONST *)Qualifiers;
    SafeArrayDestroy(Names);
}

static
HRESULT
MipAddSignature(
    _Inout_ MI_MethodDecl *Method,
    _In_opt_ IWbemClassObject *Signature,
    _In_ MI_Uint32 Direction)
{
    PMIP_WMI_PROPERTY Properties;
    ULONG Count;
    ULONG Index;
    MI_Uint32 Existing;
    HRESULT Status;

    if (!Signature)
        return S_OK;

    Status = MipReadProperties(Signature, &Properties, &Count);
    if (FAILED(Status))
        return Status;

    for (Index = 0; Index < Count; Index++)
    {
        if (!_wcsicmp(Properties[Index].Name, L"ReturnValue"))
            continue;

        /* A parameter that is both in and out shows up in both signatures */
        for (Existing = 1; Existing < Method->numParameters; Existing++)
        {
            if (!_wcsicmp(Method->parameters[Existing]->name, Properties[Index].Name))
                break;
        }

        if (Existing < Method->numParameters)
        {
            ((MI_ParameterDecl *)Method->parameters[Existing])->flags |= Direction;
            continue;
        }

        if (MipMethodAddParameter(Method,
                                  Properties[Index].Name,
                                  Properties[Index].Type,
                                  MI_FLAG_PARAMETER | Direction,
                                  NULL) != MI_RESULT_OK)
        {
            Status = E_OUTOFMEMORY;
            break;
        }
    }

    MipFreeProperties(Properties, Count);
    return Status;
}

static
HRESULT
MipReadMethods(
    _In_ IWbemClassObject *Object,
    _Inout_ PMIP_CLASSDECL Decl)
{
    IWbemClassObject *InSignature;
    IWbemClassObject *OutSignature;
    MI_MethodDecl *Method;
    CIMTYPE CimType;
    MI_Type ReturnType;
    BSTR Name;
    HRESULT Status;

    if (FAILED(IWbemClassObject_BeginMethodEnumeration(Object, 0)))
        return S_OK;

    for (;;)
    {
        Name = NULL;
        InSignature = NULL;
        OutSignature = NULL;
        Status = IWbemClassObject_NextMethod(Object, 0, &Name, &InSignature, &OutSignature);
        if (Status != S_OK)
        {
            Status = S_OK;
            break;
        }

        /* Parameter zero carries the return type */
        ReturnType = MI_UINT32;
        if (OutSignature &&
            SUCCEEDED(IWbemClassObject_Get(OutSignature, L"ReturnValue", 0, NULL, &CimType, NULL)))
        {
            MipTypeFromCim(CimType, &ReturnType);
        }

        Status = E_OUTOFMEMORY;
        if (MipDeclAddMethod(Decl, Name, &Method) == MI_RESULT_OK &&
            MipMethodAddParameter(Method, L"MIReturn", ReturnType, MI_FLAG_PARAMETER | MI_FLAG_OUT, NULL) == MI_RESULT_OK)
        {
            Method->returnType = ReturnType;
            Status = MipAddSignature(Method, InSignature, MI_FLAG_IN);
            if (SUCCEEDED(Status))
                Status = MipAddSignature(Method, OutSignature, MI_FLAG_OUT);
        }

        if (InSignature)
            IWbemClassObject_Release(InSignature);
        if (OutSignature)
            IWbemClassObject_Release(OutSignature);
        SysFreeString(Name);

        if (FAILED(Status))
            break;
    }

    IWbemClassObject_EndMethodEnumeration(Object);
    return Status;
}

static
HRESULT
MipObjectToClass(
    _In_ IWbemClassObject *Object,
    _In_z_ PCWSTR Namespace,
    _In_ BOOLEAN NamesOnly,
    _Outptr_ MI_Class **Class)
{
    PMIP_WMI_PROPERTY Properties = NULL;
    ULONG Count = 0;
    ULONG Index;
    PWSTR ClassName;
    PWSTR SuperClass;
    PWSTR Server;
    PMIP_CLASSDECL Decl = NULL;
    IWbemQualifierSet *Set;
    MI_PropertyDecl *Property;
    HRESULT Status = E_OUTOFMEMORY;

    *Class = NULL;

    ClassName = MipGetSystemString(Object, L"__CLASS");
    SuperClass = MipGetSystemString(Object, L"__SUPERCLASS");
    Server = MipGetSystemString(Object, L"__SERVER");
    if (!ClassName)
    {
        Status = WBEM_E_INVALID_OBJECT;
        goto Cleanup;
    }

    Decl = MipDeclCreate(ClassName, MI_FLAG_CLASS);
    if (!Decl || MipDeclSetSuperClass(Decl, SuperClass, NULL) != MI_RESULT_OK)
        goto Cleanup;

    if (!NamesOnly)
    {
        if (SUCCEEDED(IWbemClassObject_GetQualifierSet(Object, &Set)))
        {
            MipReadQualifiers(Set, &Decl->Decl.qualifiers, &Decl->Decl.numQualifiers, &Decl->Decl.flags, NULL);
            Decl->Decl.flags &= ~(MI_FLAG_KEY | MI_FLAG_REQUIRED | MI_FLAG_STATIC | MI_FLAG_IN | MI_FLAG_OUT);
            IWbemQualifierSet_Release(Set);
        }

        Status = MipReadProperties(Object, &Properties, &Count);
        if (FAILED(Status))
            goto Cleanup;

        Status = E_OUTOFMEMORY;
        for (Index = 0; Index < Count; Index++)
        {
            if (MipDeclAddProperty(Decl, Properties[Index].Name, Properties[Index].Type, MI_FLAG_PROPERTY, &Property) != MI_RESULT_OK)
                goto Cleanup;

            Property->origin = MipStrDup(ClassName);
            Property->propagator = MipStrDup(ClassName);

            if (SUCCEEDED(IWbemClassObject_GetPropertyQualifierSet(Object, Properties[Index].Name, &Set)))
            {
                MipReadQualifiers(Set, &Property->qualifiers, &Property->numQualifiers, &Property->flags, &Property->className);
                Property->flags &= ~(MI_FLAG_ABSTRACT | MI_FLAG_ASSOCIATION | MI_FLAG_INDICATION | MI_FLAG_IN | MI_FLAG_OUT);
                IWbemQualifierSet_Release(Set);
            }
        }

        Status = MipReadMethods(Object, Decl);
        if (FAILED(Status))
            goto Cleanup;
    }

    Status = (MipClassCreate(Decl, Namespace, Server, Class) == MI_RESULT_OK) ? S_OK : E_OUTOFMEMORY;

Cleanup:
    MipDeclRelease(Decl);
    MipFreeProperties(Properties, Count);
    MipFree(ClassName);
    MipFree(SuperClass);
    MipFree(Server);
    return Status;
}

/* Copies the elements of an MI instance into a WMI object */
static
HRESULT
MipPutElements(
    _In_ const MI_Instance *Instance,
    _Inout_ IWbemClassObject *Object,
    _In_ BOOLEAN ModifiedOnly)
{
    const MI_Char *Name;
    MI_Uint32 Count;
    MI_Uint32 Index;
    MI_Uint32 Flags;
    MI_Value Value;
    MI_Type Type;
    VARIANT Variant;
    BOOLEAN Skip;
    HRESULT Status;

    if (Instance->ft->GetElementCount(Instance, &Count) != MI_RESULT_OK)
        return WBEM_E_INVALID_PARAMETER;

    for (Index = 0; Index < Count; Index++)
    {
        if (Instance->ft->GetElementAt(Instance, Index, &Name, &Value, &Type, &Flags) != MI_RESULT_OK)
            return WBEM_E_INVALID_PARAMETER;

        Skip = (Flags & MI_FLAG_NULL) || (ModifiedOnly && (Flags & MI_FLAG_NOT_MODIFIED));
        if (Skip)
            continue;

        Status = MipValueToVariant(&Value, Type, &Variant);
        if (FAILED(Status))
            return Status;

        Status = IWbemClassObject_Put(Object, Name, 0, &Variant, 0);
        VariantClear(&Variant);
        if (FAILED(Status))
            return Status;
    }

    return S_OK;
}

/* OPERATIONS *****************************************************************/

static
HRESULT
MipWmiConnect(
    _In_ PMIP_OPERATION Operation,
    _Outptr_ IWbemServices **Services)
{
    MIP_STRBUF Resource = { 0 };
    IWbemLocator *Locator;
    BSTR Path = NULL;
    PWSTR Walk;
    HRESULT Status;

    *Services = NULL;

    if (Operation->Session->Remote && Operation->Session->Destination)
    {
        MipBufAppendZ(&Resource, L"\\\\");
        MipBufAppendZ(&Resource, Operation->Session->Destination);
        MipBufAppendZ(&Resource, L"\\");
    }
    MipBufAppendZ(&Resource, Operation->Namespace);

    if (!Resource.Failed)
    {
        for (Walk = Resource.Data; *Walk; Walk++)
        {
            if (*Walk == L'/')
                *Walk = L'\\';
        }
        Path = SysAllocString(Resource.Data);
    }
    MipBufFree(&Resource);

    if (!Path)
        return E_OUTOFMEMORY;

    Status = CoCreateInstance(&CLSID_WbemLocator, NULL, CLSCTX_INPROC_SERVER, &IID_IWbemLocator, (void **)&Locator);
    if (SUCCEEDED(Status))
    {
        Status = IWbemLocator_ConnectServer(Locator, Path, NULL, NULL, NULL, 0, NULL, NULL, Services);
        IWbemLocator_Release(Locator);
    }

    SysFreeString(Path);
    return Status;
}

static
BOOLEAN
MipIsWql(
    _In_opt_z_ PCWSTR Dialect)
{
    return !Dialect || !*Dialect || !_wcsicmp(Dialect, L"WQL");
}

/* Delivers every object of an enumerator, then the final result */
static
HRESULT
MipDrainEnumerator(
    _Inout_ PMIP_OPERATION Operation,
    _In_ IEnumWbemClassObject *Enumerator,
    _In_ ULONG Timeout)
{
    IWbemClassObject *Object;
    MI_Instance *Instance;
    MI_Class *Class;
    ULONG Returned;
    HRESULT Status = S_OK;

    while (!MipOperationIsCancelled(Operation))
    {
        Object = NULL;
        Returned = 0;
        Status = IEnumWbemClassObject_Next(Enumerator, Timeout, 1, &Object, &Returned);
        if (Status == WBEM_S_TIMEDOUT)
            continue;
        if (FAILED(Status))
            return Status;
        if (!Returned || !Object)
            break;

        Instance = NULL;
        Class = NULL;
        if (Operation->Kind == MipResultClass)
            Status = MipObjectToClass(Object, Operation->Namespace, Operation->KeysOnly, &Class);
        else
            Status = MipObjectToInstance(Object, Operation->Namespace, Operation->KeysOnly, NULL, &Instance);
        IWbemClassObject_Release(Object);
        if (FAILED(Status))
            return Status;

        MipOperationPost(Operation, Instance, Class, NULL, MI_TRUE, MI_RESULT_OK, NULL);
    }

    MipOperationPost(Operation, NULL, NULL, NULL, MI_FALSE, MI_RESULT_OK, NULL);
    return S_OK;
}

static
HRESULT
MipExecQuery(
    _Inout_ PMIP_OPERATION Operation,
    _In_ IWbemServices *Services,
    _In_opt_z_ PCWSTR Query,
    _In_ BOOLEAN Notification)
{
    IEnumWbemClassObject *Enumerator = NULL;
    BSTR Language;
    BSTR Text;
    HRESULT Status;

    if (!Query)
        return WBEM_E_INVALID_QUERY;

    Language = SysAllocString(L"WQL");
    Text = SysAllocString(Query);
    if (!Language || !Text)
        Status = E_OUTOFMEMORY;
    else if (Notification)
        Status = IWbemServices_ExecNotificationQuery(Services,
                                                     Language,
                                                     Text,
                                                     WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY,
                                                     NULL,
                                                     &Enumerator);
    else
        Status = IWbemServices_ExecQuery(Services,
                                         Language,
                                         Text,
                                         WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY,
                                         NULL,
                                         &Enumerator);

    SysFreeString(Language);
    SysFreeString(Text);

    if (SUCCEEDED(Status))
    {
        /* Indications wake up periodically so a cancel request is noticed */
        Status = MipDrainEnumerator(Operation, Enumerator, Notification ? 1000 : WBEM_INFINITE);
        IEnumWbemClassObject_Release(Enumerator);
    }

    return Status;
}

static
HRESULT
MipGetObjectByPath(
    _In_ IWbemServices *Services,
    _In_opt_z_ PCWSTR Path,
    _Outptr_ IWbemClassObject **Object)
{
    BSTR Text;
    HRESULT Status;

    *Object = NULL;
    if (!Path)
        return WBEM_E_INVALID_PARAMETER;

    Text = SysAllocString(Path);
    if (!Text)
        return E_OUTOFMEMORY;

    Status = IWbemServices_GetObject(Services, Text, 0, NULL, Object, NULL);
    SysFreeString(Text);
    return Status;
}

static
HRESULT
MipInboundPath(
    _In_ PMIP_OPERATION Operation,
    _Out_ BSTR *Path)
{
    MIP_STRBUF Buffer = { 0 };

    *Path = NULL;
    if (MipBuildPath(Operation->Inbound, &Buffer))
        *Path = SysAllocString(Buffer.Data);
    else if (!Buffer.Failed)
    {
        MipBufFree(&Buffer);
        return WBEM_E_INVALID_PARAMETER;
    }

    MipBufFree(&Buffer);
    return *Path ? S_OK : E_OUTOFMEMORY;
}

static
HRESULT
MipRunGetInstance(
    _Inout_ PMIP_OPERATION Operation,
    _In_ IWbemServices *Services)
{
    IWbemClassObject *Object;
    MI_Instance *Instance;
    BSTR Path;
    HRESULT Status;

    Status = MipInboundPath(Operation, &Path);
    if (FAILED(Status))
        return Status;

    Status = MipGetObjectByPath(Services, Path, &Object);
    SysFreeString(Path);
    if (FAILED(Status))
        return Status;

    Status = MipObjectToInstance(Object, Operation->Namespace, FALSE, NULL, &Instance);
    IWbemClassObject_Release(Object);
    if (SUCCEEDED(Status))
        MipOperationPost(Operation, Instance, NULL, NULL, MI_FALSE, MI_RESULT_OK, NULL);

    return Status;
}

static
HRESULT
MipRunPutInstance(
    _Inout_ PMIP_OPERATION Operation,
    _In_ IWbemServices *Services,
    _In_ BOOLEAN Create)
{
    IWbemClassObject *Source = NULL;
    IWbemClassObject *Object = NULL;
    const MI_Char *ClassName = NULL;
    MI_Instance *Result = NULL;
    BSTR Path;
    HRESULT Status;

    if (Create)
    {
        Operation->Inbound->ft->GetClassName(Operation->Inbound, &ClassName);
        Status = MipGetObjectByPath(Services, ClassName, &Source);
        if (SUCCEEDED(Status))
            Status = IWbemClassObject_SpawnInstance(Source, 0, &Object);
    }
    else
    {
        Status = MipInboundPath(Operation, &Path);
        if (SUCCEEDED(Status))
        {
            Status = MipGetObjectByPath(Services, Path, &Object);
            SysFreeString(Path);
        }
    }

    if (SUCCEEDED(Status))
        Status = MipPutElements(Operation->Inbound, Object, !Create);

    if (SUCCEEDED(Status))
        Status = IWbemServices_PutInstance(Services,
                                           Object,
                                           Create ? MIP_WBEM_CREATE_ONLY : MIP_WBEM_UPDATE_ONLY,
                                           NULL,
                                           NULL);

    if (Object)
        IWbemClassObject_Release(Object);
    if (Source)
        IWbemClassObject_Release(Source);

    if (SUCCEEDED(Status))
    {
        Operation->Inbound->ft->Clone(Operation->Inbound, &Result);
        MipOperationPost(Operation, Result, NULL, NULL, MI_FALSE, MI_RESULT_OK, NULL);
    }

    return Status;
}

static
HRESULT
MipRunDeleteInstance(
    _Inout_ PMIP_OPERATION Operation,
    _In_ IWbemServices *Services)
{
    BSTR Path;
    HRESULT Status;

    Status = MipInboundPath(Operation, &Path);
    if (FAILED(Status))
        return Status;

    Status = IWbemServices_DeleteInstance(Services, Path, 0, NULL, NULL);
    SysFreeString(Path);

    if (SUCCEEDED(Status))
        MipOperationPost(Operation, NULL, NULL, NULL, MI_FALSE, MI_RESULT_OK, NULL);

    return Status;
}

static
HRESULT
MipRunInvoke(
    _Inout_ PMIP_OPERATION Operation,
    _In_ IWbemServices *Services)
{
    IWbemClassObject *Class = NULL;
    IWbemClassObject *InSignature = NULL;
    IWbemClassObject *InParameters = NULL;
    IWbemClassObject *OutParameters = NULL;
    const MI_Char *ClassName = Operation->ClassName;
    MI_Instance *Result = NULL;
    BSTR Method = NULL;
    BSTR Target = NULL;
    HRESULT Status;

    if (!ClassName)
        Operation->Inbound->ft->GetClassName(Operation->Inbound, &ClassName);

    Status = MipGetObjectByPath(Services, ClassName, &Class);
    if (FAILED(Status))
        return Status;

    Status = IWbemClassObject_GetMethod(Class, Operation->MethodName, 0, &InSignature, NULL);
    if (Status == WBEM_E_NOT_FOUND)
        Status = WBEM_E_INVALID_METHOD;

    if (SUCCEEDED(Status) && InSignature)
        Status = IWbemClassObject_SpawnInstance(InSignature, 0, &InParameters);

    if (SUCCEEDED(Status) && InParameters && Operation->InboundParameters)
        Status = MipPutElements(Operation->InboundParameters, InParameters, FALSE);

    /* Static methods run against the class, the others against the instance path */
    if (SUCCEEDED(Status))
    {
        if (Operation->Inbound)
            Status = MipInboundPath(Operation, &Target);
        else
        {
            Target = SysAllocString(ClassName);
            if (!Target)
                Status = E_OUTOFMEMORY;
        }
    }

    if (SUCCEEDED(Status))
    {
        Method = SysAllocString(Operation->MethodName);
        if (!Method)
            Status = E_OUTOFMEMORY;
    }

    if (SUCCEEDED(Status))
        Status = IWbemServices_ExecMethod(Services, Target, Method, 0, NULL, InParameters, &OutParameters, NULL);

    if (SUCCEEDED(Status) && OutParameters)
        Status = MipObjectToInstance(OutParameters, Operation->Namespace, FALSE, L"__PARAMETERS", &Result);

    if (SUCCEEDED(Status))
        MipOperationPost(Operation, Result, NULL, NULL, MI_FALSE, MI_RESULT_OK, NULL);

    SysFreeString(Method);
    SysFreeString(Target);
    if (OutParameters)
        IWbemClassObject_Release(OutParameters);
    if (InParameters)
        IWbemClassObject_Release(InParameters);
    if (InSignature)
        IWbemClassObject_Release(InSignature);
    IWbemClassObject_Release(Class);
    return Status;
}

static
VOID
MipAppendClause(
    _Inout_ PMIP_STRBUF Query,
    _Inout_ PBOOLEAN Where,
    _In_z_ PCWSTR Keyword,
    _In_opt_z_ PCWSTR Value)
{
    if (!Value || !*Value)
        return;

    MipBufAppendZ(Query, *Where ? L" " : L" WHERE ");
    MipBufAppendZ(Query, Keyword);
    MipBufAppendZ(Query, L" = ");
    MipBufAppendZ(Query, Value);
    *Where = TRUE;
}

static
HRESULT
MipRunAssociation(
    _Inout_ PMIP_OPERATION Operation,
    _In_ IWbemServices *Services,
    _In_ BOOLEAN References)
{
    MIP_STRBUF Query = { 0 };
    BOOLEAN Where = FALSE;
    BSTR Path;
    HRESULT Status;

    Status = MipInboundPath(Operation, &Path);
    if (FAILED(Status))
        return Status;

    MipBufAppendZ(&Query, References ? L"REFERENCES OF {" : L"ASSOCIATORS OF {");
    MipBufAppendZ(&Query, Path);
    MipBufAppendZ(&Query, L"}");
    SysFreeString(Path);

    if (References)
    {
        MipAppendClause(&Query, &Where, L"ResultClass", Operation->ResultClass);
        MipAppendClause(&Query, &Where, L"Role", Operation->Role);
    }
    else
    {
        MipAppendClause(&Query, &Where, L"AssocClass", Operation->AssocClass);
        MipAppendClause(&Query, &Where, L"ResultClass", Operation->ResultClass);
        MipAppendClause(&Query, &Where, L"Role", Operation->Role);
        MipAppendClause(&Query, &Where, L"ResultRole", Operation->ResultRole);
    }

    if (Operation->KeysOnly)
        MipBufAppendZ(&Query, Where ? L" KeysOnly" : L" WHERE KeysOnly");

    Status = Query.Failed ? E_OUTOFMEMORY : MipExecQuery(Operation, Services, Query.Data, FALSE);
    MipBufFree(&Query);
    return Status;
}

static
HRESULT
MipRunGetClass(
    _Inout_ PMIP_OPERATION Operation,
    _In_ IWbemServices *Services)
{
    IWbemClassObject *Object;
    MI_Class *Class;
    HRESULT Status;

    Status = MipGetObjectByPath(Services, Operation->ClassName, &Object);
    if (FAILED(Status))
        return Status;

    Status = MipObjectToClass(Object, Operation->Namespace, FALSE, &Class);
    IWbemClassObject_Release(Object);
    if (SUCCEEDED(Status))
        MipOperationPost(Operation, NULL, Class, NULL, MI_FALSE, MI_RESULT_OK, NULL);

    return Status;
}

static
HRESULT
MipRunEnumerate(
    _Inout_ PMIP_OPERATION Operation,
    _In_ IWbemServices *Services)
{
    IEnumWbemClassObject *Enumerator;
    BSTR ClassName = NULL;
    HRESULT Status;

    if (Operation->ClassName && *Operation->ClassName)
    {
        ClassName = SysAllocString(Operation->ClassName);
        if (!ClassName)
            return E_OUTOFMEMORY;
    }

    /* Deep enumeration is the default for both calls */
    if (Operation->Kind == MipResultClass)
        Status = IWbemServices_CreateClassEnum(Services,
                                               ClassName,
                                               WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY,
                                               NULL,
                                               &Enumerator);
    else if (ClassName)
        Status = IWbemServices_CreateInstanceEnum(Services,
                                                  ClassName,
                                                  WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY,
                                                  NULL,
                                                  &Enumerator);
    else
        Status = WBEM_E_INVALID_CLASS;

    SysFreeString(ClassName);
    if (FAILED(Status))
        return Status;

    Status = MipDrainEnumerator(Operation, Enumerator, WBEM_INFINITE);
    IEnumWbemClassObject_Release(Enumerator);
    return Status;
}

VOID
MipWmiExecute(
    _Inout_ PMIP_OPERATION Operation)
{
    IWbemServices *Services;
    HRESULT Status;

    Status = MipWmiConnect(Operation, &Services);
    if (FAILED(Status))
    {
        MipOperationPostHresult(Operation, Status);
        return;
    }

    switch (Operation->Type)
    {
        case MipOpGetInstance:
            Status = MipRunGetInstance(Operation, Services);
            break;

        case MipOpModifyInstance:
            Status = MipRunPutInstance(Operation, Services, FALSE);
            break;

        case MipOpCreateInstance:
            Status = MipRunPutInstance(Operation, Services, TRUE);
            break;

        case MipOpDeleteInstance:
            Status = MipRunDeleteInstance(Operation, Services);
            break;

        case MipOpInvoke:
            Status = MipRunInvoke(Operation, Services);
            break;

        case MipOpEnumerateInstances:
        case MipOpEnumerateClasses:
            Status = MipRunEnumerate(Operation, Services);
            break;

        case MipOpQueryInstances:
            if (MipIsWql(Operation->Dialect))
                Status = MipExecQuery(Operation, Services, Operation->Expression, FALSE);
            else
                Status = WBEM_E_INVALID_QUERY_TYPE;
            break;

        case MipOpAssociatorInstances:
            Status = MipRunAssociation(Operation, Services, FALSE);
            break;

        case MipOpReferenceInstances:
            Status = MipRunAssociation(Operation, Services, TRUE);
            break;

        case MipOpSubscribe:
            if (MipIsWql(Operation->Dialect))
                Status = MipExecQuery(Operation, Services, Operation->Expression, TRUE);
            else
                Status = WBEM_E_INVALID_QUERY_TYPE;
            break;

        case MipOpGetClass:
            Status = MipRunGetClass(Operation, Services);
            break;

        case MipOpTestConnection:
            MipOperationPost(Operation, NULL, NULL, NULL, MI_FALSE, MI_RESULT_OK, NULL);
            Status = S_OK;
            break;

        default:
            Status = WBEM_E_NOT_SUPPORTED;
            break;
    }

    if (FAILED(Status))
        MipOperationPostHresult(Operation, Status);

    IWbemServices_Release(Services);
}
