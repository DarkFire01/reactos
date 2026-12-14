/*
 * PROJECT:     ReactOS Management Infrastructure API
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     MI_Value storage helpers
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/* INCLUDES *******************************************************************/

#include "precomp.h"

/* FUNCTIONS ******************************************************************/

BOOLEAN
MipIsArrayType(
    _In_ MI_Type Type)
{
    return (Type & MI_ARRAY) != 0;
}

MI_Uint32
MipTypeSize(
    _In_ MI_Type Type)
{
    if (MipIsArrayType(Type))
        return sizeof(MI_Array);

    switch (Type)
    {
        case MI_BOOLEAN:
        case MI_UINT8:
        case MI_SINT8:
            return 1;

        case MI_UINT16:
        case MI_SINT16:
        case MI_CHAR16:
            return 2;

        case MI_UINT32:
        case MI_SINT32:
        case MI_REAL32:
            return 4;

        case MI_UINT64:
        case MI_SINT64:
        case MI_REAL64:
            return 8;

        case MI_DATETIME:
            return sizeof(MI_Datetime);

        case MI_STRING:
        case MI_REFERENCE:
        case MI_INSTANCE:
            return sizeof(PVOID);

        default:
            return 0;
    }
}

static
MI_Result
MipCopyScalar(
    _Out_ PVOID Target,
    _In_ const VOID *Source,
    _In_ MI_Type Type)
{
    switch (Type)
    {
        case MI_STRING:
        {
            PCWSTR String = *(PCWSTR const *)Source;
            PWSTR *Out = (PWSTR *)Target;

            *Out = NULL;
            if (!String)
                return MI_RESULT_OK;

            *Out = MipStrDup(String);
            return *Out ? MI_RESULT_OK : MI_RESULT_SERVER_LIMITS_EXCEEDED;
        }

        case MI_REFERENCE:
        case MI_INSTANCE:
        {
            const MI_Instance *Instance = *(const MI_Instance * const *)Source;
            MI_Instance **Out = (MI_Instance **)Target;

            *Out = NULL;
            if (!Instance)
                return MI_RESULT_OK;
            if (!Instance->ft || !Instance->ft->Clone)
                return MI_RESULT_INVALID_PARAMETER;

            return Instance->ft->Clone(Instance, Out);
        }

        default:
            CopyMemory(Target, Source, MipTypeSize(Type));
            return MI_RESULT_OK;
    }
}

static
VOID
MipFreeScalar(
    _Inout_ PVOID Storage,
    _In_ MI_Type Type)
{
    switch (Type)
    {
        case MI_STRING:
            MipFree(*(PWSTR *)Storage);
            *(PWSTR *)Storage = NULL;
            break;

        case MI_REFERENCE:
        case MI_INSTANCE:
        {
            MI_Instance *Instance = *(MI_Instance **)Storage;

            if (Instance && Instance->ft && Instance->ft->Delete)
                Instance->ft->Delete(Instance);
            *(MI_Instance **)Storage = NULL;
            break;
        }

        default:
            break;
    }
}

MI_Result
MipValueCopy(
    _Out_ MI_Value *Target,
    _In_ const MI_Value *Source,
    _In_ MI_Type Type)
{
    MI_Type ElementType;
    MI_Uint32 ElementSize;
    MI_Uint32 Index;
    PUCHAR Data;
    MI_Result Result;

    ZeroMemory(Target, sizeof(*Target));

    if (!MipIsArrayType(Type))
        return MipCopyScalar(Target, Source, Type);

    ElementType = (MI_Type)(Type & ~MI_ARRAY);
    ElementSize = MipTypeSize(ElementType);
    Target->array.size = Source->array.size;

    if (!Source->array.size || !Source->array.data)
    {
        Target->array.size = 0;
        return MI_RESULT_OK;
    }

    Data = MipAlloc((SIZE_T)ElementSize * Source->array.size);
    if (!Data)
        return MI_RESULT_SERVER_LIMITS_EXCEEDED;

    for (Index = 0; Index < Source->array.size; Index++)
    {
        Result = MipCopyScalar(Data + (SIZE_T)Index * ElementSize,
                               (const UCHAR *)Source->array.data + (SIZE_T)Index * ElementSize,
                               ElementType);
        if (Result != MI_RESULT_OK)
        {
            while (Index--)
                MipFreeScalar(Data + (SIZE_T)Index * ElementSize, ElementType);
            MipFree(Data);
            Target->array.size = 0;
            return Result;
        }
    }

    Target->array.data = Data;
    return MI_RESULT_OK;
}

VOID
MipValueFree(
    _Inout_ MI_Value *Value,
    _In_ MI_Type Type)
{
    MI_Type ElementType;
    MI_Uint32 ElementSize;
    MI_Uint32 Index;

    if (!MipIsArrayType(Type))
    {
        MipFreeScalar(Value, Type);
        return;
    }

    ElementType = (MI_Type)(Type & ~MI_ARRAY);
    ElementSize = MipTypeSize(ElementType);

    if (Value->array.data)
    {
        for (Index = 0; Index < Value->array.size; Index++)
            MipFreeScalar((PUCHAR)Value->array.data + (SIZE_T)Index * ElementSize, ElementType);
        MipFree(Value->array.data);
    }

    Value->array.data = NULL;
    Value->array.size = 0;
}

MI_Uint32
MipFeatureCode(
    _In_z_ PCWSTR Name)
{
    SIZE_T Length = wcslen(Name);

    if (!Length)
        return 0;

    return ((MI_Uint32)towlower(Name[0]) << 16) |
           ((MI_Uint32)towlower(Name[Length - 1]) << 8) |
           (MI_Uint32)Length;
}

static
BOOLEAN
MipIsNameStart(
    _In_ WCHAR Char)
{
    return (Char >= L'A' && Char <= L'Z') ||
           (Char >= L'a' && Char <= L'z') ||
           Char == L'_';
}

BOOLEAN
MipIsLegalName(
    _In_z_ PCWSTR Name)
{
    if (!MipIsNameStart(*Name))
        return FALSE;

    for (Name++; *Name; Name++)
    {
        if (!MipIsNameStart(*Name) && !(*Name >= L'0' && *Name <= L'9'))
            return FALSE;
    }

    return TRUE;
}
