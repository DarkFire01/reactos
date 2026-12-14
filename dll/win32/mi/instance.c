/*
 * PROJECT:     ReactOS Management Infrastructure API
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     MI_Instance implementation
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/* INCLUDES *******************************************************************/

#include "precomp.h"

/* Flags a caller may not pass to AddElement and SetElementAt */
#define MIP_ADD_ELEMENT_REJECT  0x1DCF0F80
#define MIP_SET_ELEMENT_REJECT  0x1DFFFFFF
#define MIP_SET_ELEMENT_KEEP    0xE2000000

/* FUNCTIONS ******************************************************************/

static
PMIP_INSTANCE
MipInstanceFromPublic(
    _In_opt_ const MI_Instance *Instance)
{
    if (!Instance || Instance->ft != &MipInstanceFT || !((PMIP_INSTANCE)Instance)->ClassDecl)
        return NULL;

    return (PMIP_INSTANCE)Instance;
}

static
VOID
MipElementClear(
    _Inout_ PMIP_ELEMENT Element,
    _In_ MI_Type Type)
{
    if (Element->Exists && !Element->Borrowed)
        MipValueFree(&Element->Value, Type);

    ZeroMemory(&Element->Value, sizeof(Element->Value));
    Element->Exists = MI_FALSE;
    Element->Borrowed = MI_FALSE;
}

static
MI_Result
MipInstanceReserve(
    _Inout_ PMIP_INSTANCE Instance,
    _In_ MI_Uint32 Count)
{
    PMIP_ELEMENT Elements;
    MI_Uint32 Capacity;

    if (Count <= Instance->Capacity)
        return MI_RESULT_OK;

    Capacity = max(Count, Instance->Capacity * 2);
    Capacity = max(Capacity, 8);

    Elements = MipReAlloc(Instance->Elements, sizeof(*Elements) * Capacity);
    if (!Elements)
        return MI_RESULT_SERVER_LIMITS_EXCEEDED;

    ZeroMemory(Elements + Instance->Capacity, sizeof(*Elements) * (Capacity - Instance->Capacity));
    Instance->Elements = Elements;
    Instance->Capacity = Capacity;
    return MI_RESULT_OK;
}

MI_Result
MipInstanceCreate(
    _In_ PMIP_CLASSDECL Decl,
    _In_ BOOLEAN Dynamic,
    _In_opt_z_ PCWSTR Namespace,
    _In_opt_z_ PCWSTR ServerName,
    _Outptr_ MI_Instance **Instance)
{
    PMIP_INSTANCE NewInstance;
    MI_Uint32 Index;
    MI_Value Default;

    *Instance = NULL;

    NewInstance = MipAlloc(sizeof(*NewInstance));
    if (!NewInstance)
        return MI_RESULT_SERVER_LIMITS_EXCEEDED;

    NewInstance->Public.ft = &MipInstanceFT;
    NewInstance->Public.classDecl = &Decl->Decl;
    NewInstance->ClassDecl = Decl;
    NewInstance->Dynamic = Dynamic;
    MipDeclAddRef(Decl);

    if (Namespace)
        NewInstance->Public.nameSpace = MipStrDup(Namespace);
    if (ServerName)
        NewInstance->Public.serverName = MipStrDup(ServerName);

    if ((Namespace && !NewInstance->Public.nameSpace) ||
        (ServerName && !NewInstance->Public.serverName) ||
        MipInstanceReserve(NewInstance, Decl->Decl.numProperties) != MI_RESULT_OK)
    {
        MipInstanceDelete(&NewInstance->Public);
        return MI_RESULT_SERVER_LIMITS_EXCEEDED;
    }

    /* Declared defaults start out present but unmodified */
    for (Index = 0; Index < Decl->Decl.numProperties; Index++)
    {
        const MI_PropertyDecl *Property = Decl->Decl.properties[Index];

        if (!Property->value)
            continue;

        ZeroMemory(&Default, sizeof(Default));
        CopyMemory(&Default, Property->value, MipTypeSize((MI_Type)Property->type));
        if (MipValueCopy(&NewInstance->Elements[Index].Value, &Default, (MI_Type)Property->type) == MI_RESULT_OK)
            NewInstance->Elements[Index].Exists = MI_TRUE;
    }

    *Instance = &NewInstance->Public;
    return MI_RESULT_OK;
}

MI_Result
MipInstanceCreateDynamic(
    _In_z_ PCWSTR ClassName,
    _Outptr_ MI_Instance **Instance)
{
    PMIP_CLASSDECL Decl;
    MI_Result Result;

    *Instance = NULL;

    Decl = MipDeclCreate(ClassName, MI_FLAG_CLASS);
    if (!Decl)
        return MI_RESULT_SERVER_LIMITS_EXCEEDED;

    Result = MipInstanceCreate(Decl, TRUE, NULL, NULL, Instance);
    MipDeclRelease(Decl);
    return Result;
}

static
VOID
MipInstanceDestroyContents(
    _Inout_ PMIP_INSTANCE Instance)
{
    MI_Uint32 Index;

    if (Instance->ClassDecl && Instance->Elements)
    {
        for (Index = 0; Index < Instance->ClassDecl->Decl.numProperties; Index++)
            MipElementClear(&Instance->Elements[Index], (MI_Type)Instance->ClassDecl->Decl.properties[Index]->type);
    }

    MipFree(Instance->Elements);
    MipFree((PVOID)Instance->Public.nameSpace);
    MipFree((PVOID)Instance->Public.serverName);
    MipDeclRelease(Instance->ClassDecl);

    Instance->Elements = NULL;
    Instance->Capacity = 0;
    Instance->ClassDecl = NULL;
    Instance->Public.classDecl = NULL;
    Instance->Public.nameSpace = NULL;
    Instance->Public.serverName = NULL;
}

MI_Result
MipInstanceDelete(
    _In_opt_ MI_Instance *Instance)
{
    PMIP_INSTANCE Self = (PMIP_INSTANCE)Instance;

    if (!Self || Self->Public.ft != &MipInstanceFT)
        return MI_RESULT_INVALID_PARAMETER;

    MipInstanceDestroyContents(Self);
    Self->Public.ft = NULL;
    MipFree(Self);
    return MI_RESULT_OK;
}

static
MI_Result
MI_CALL
MipInstanceClone(
    _In_ const MI_Instance *Instance,
    _Outptr_ MI_Instance **NewInstance)
{
    PMIP_INSTANCE Self = MipInstanceFromPublic(Instance);
    PMIP_INSTANCE Copy;
    PMIP_CLASSDECL Decl;
    MI_Instance *Created;
    MI_Uint32 Index;
    MI_Result Result;

    if (!Self || !NewInstance || !Self->ClassDecl)
        return MI_RESULT_INVALID_PARAMETER;

    *NewInstance = NULL;

    if (Self->Dynamic)
    {
        Decl = MipDeclClone(&Self->ClassDecl->Decl);
        if (!Decl)
            return MI_RESULT_SERVER_LIMITS_EXCEEDED;
    }
    else
    {
        Decl = Self->ClassDecl;
        MipDeclAddRef(Decl);
    }

    Result = MipInstanceCreate(Decl, Self->Dynamic, Self->Public.nameSpace, Self->Public.serverName, &Created);
    MipDeclRelease(Decl);
    if (Result != MI_RESULT_OK)
        return Result;

    Copy = (PMIP_INSTANCE)Created;
    for (Index = 0; Index < Decl->Decl.numProperties; Index++)
    {
        MI_Type Type = (MI_Type)Decl->Decl.properties[Index]->type;

        MipElementClear(&Copy->Elements[Index], Type);
        Copy->Elements[Index].Modified = Self->Elements[Index].Modified;

        if (!Self->Elements[Index].Exists)
            continue;

        Result = MipValueCopy(&Copy->Elements[Index].Value, &Self->Elements[Index].Value, Type);
        if (Result != MI_RESULT_OK)
        {
            MipInstanceDelete(Created);
            return Result;
        }
        Copy->Elements[Index].Exists = MI_TRUE;
    }

    *NewInstance = Created;
    return MI_RESULT_OK;
}

static
MI_Result
MI_CALL
MipInstanceDestruct(
    _Inout_ MI_Instance *Instance)
{
    PMIP_INSTANCE Self = MipInstanceFromPublic(Instance);

    if (!Self)
        return MI_RESULT_INVALID_PARAMETER;

    MipInstanceDestroyContents(Self);
    return MI_RESULT_OK;
}

static
MI_Result
MI_CALL
MipInstanceDeleteEntry(
    _Inout_ MI_Instance *Instance)
{
    return MipInstanceDelete(Instance);
}

static
MI_Result
MI_CALL
MipInstanceIsA(
    _In_ const MI_Instance *Instance,
    _In_ const MI_ClassDecl *ClassDecl,
    _Out_ MI_Boolean *Flag)
{
    const MI_ClassDecl *Walk;

    if (!Instance || !Instance->classDecl || !ClassDecl || !ClassDecl->name || !Flag)
        return MI_RESULT_INVALID_PARAMETER;

    *Flag = MI_FALSE;
    for (Walk = Instance->classDecl; Walk; Walk = Walk->superClassDecl)
    {
        if (Walk->name && !_wcsicmp(Walk->name, ClassDecl->name))
        {
            *Flag = MI_TRUE;
            return MI_RESULT_OK;
        }

        if (!Walk->superClassDecl && Walk->superClass && !_wcsicmp(Walk->superClass, ClassDecl->name))
        {
            *Flag = MI_TRUE;
            return MI_RESULT_OK;
        }
    }

    return MI_RESULT_OK;
}

static
MI_Result
MI_CALL
MipInstanceGetClassName(
    _In_ const MI_Instance *Instance,
    _Outptr_result_maybenull_z_ const MI_Char **ClassName)
{
    if (!Instance || !Instance->classDecl || !ClassName)
        return MI_RESULT_INVALID_PARAMETER;

    *ClassName = Instance->classDecl->name;
    return MI_RESULT_OK;
}

static
MI_Result
MipReplaceString(
    _Inout_ const MI_Char **Field,
    _In_opt_z_ const MI_Char *Value)
{
    PWSTR Copy = NULL;

    if (Value)
    {
        Copy = MipStrDup(Value);
        if (!Copy)
            return MI_RESULT_SERVER_LIMITS_EXCEEDED;
    }

    MipFree((PVOID)*Field);
    *Field = Copy;
    return MI_RESULT_OK;
}

static
MI_Result
MI_CALL
MipInstanceSetNameSpace(
    _Inout_ MI_Instance *Instance,
    _In_opt_z_ const MI_Char *Namespace)
{
    if (!MipInstanceFromPublic(Instance))
        return MI_RESULT_INVALID_PARAMETER;

    return MipReplaceString(&Instance->nameSpace, Namespace);
}

static
MI_Result
MI_CALL
MipInstanceGetNameSpace(
    _In_ const MI_Instance *Instance,
    _Outptr_result_maybenull_z_ const MI_Char **Namespace)
{
    if (!Instance || !Namespace)
        return MI_RESULT_INVALID_PARAMETER;

    *Namespace = Instance->nameSpace;
    return MI_RESULT_OK;
}

static
MI_Result
MI_CALL
MipInstanceGetElementCount(
    _In_ const MI_Instance *Instance,
    _Out_ MI_Uint32 *Count)
{
    if (!Instance || !Instance->classDecl || !Count)
        return MI_RESULT_INVALID_PARAMETER;

    *Count = Instance->classDecl->numProperties;
    return MI_RESULT_OK;
}

static
MI_Result
MI_CALL
MipInstanceSetElementAt(
    _Inout_ MI_Instance *Instance,
    _In_ MI_Uint32 Index,
    _In_opt_ const MI_Value *Value,
    _In_ MI_Type Type,
    _In_ MI_Uint32 Flags)
{
    PMIP_INSTANCE Self = MipInstanceFromPublic(Instance);
    PMIP_ELEMENT Element;
    MI_Value Copy;
    MI_Result Result;
    BOOLEAN Missing;

    if (!Self || (Flags & MIP_SET_ELEMENT_REJECT))
        return MI_RESULT_INVALID_PARAMETER;

    if (Index >= Self->ClassDecl->Decl.numProperties)
        return MI_RESULT_FAILED;

    if ((MI_Type)Self->ClassDecl->Decl.properties[Index]->type != Type)
        return MI_RESULT_TYPE_MISMATCH;

    Element = &Self->Elements[Index];

    Missing = (Flags & MI_FLAG_NULL) || !Value;
    if (!Missing && (Type == MI_STRING || Type == MI_INSTANCE || Type == MI_REFERENCE))
        Missing = (Value->string == NULL);

    if (Missing)
    {
        MipElementClear(Element, Type);
        Element->Modified = !(Flags & MI_FLAG_NOT_MODIFIED);
        return MI_RESULT_OK;
    }

    if (Flags & (MI_FLAG_BORROW | MI_FLAG_ADOPT))
    {
        Copy = *Value;
    }
    else
    {
        Result = MipValueCopy(&Copy, Value, Type);
        if (Result != MI_RESULT_OK)
            return Result;
    }

    MipElementClear(Element, Type);
    Element->Value = Copy;
    Element->Exists = MI_TRUE;
    Element->Borrowed = (Flags & MI_FLAG_BORROW) ? MI_TRUE : MI_FALSE;
    Element->Modified = !(Flags & MI_FLAG_NOT_MODIFIED);
    return MI_RESULT_OK;
}

static
MI_Result
MI_CALL
MipInstanceAddElement(
    _Inout_ MI_Instance *Instance,
    _In_z_ const MI_Char *Name,
    _In_opt_ const MI_Value *Value,
    _In_ MI_Type Type,
    _In_ MI_Uint32 Flags)
{
    PMIP_INSTANCE Self = MipInstanceFromPublic(Instance);
    PMIP_CLASSDECL Decl;
    MI_Result Result;

    if ((Flags & MIP_ADD_ELEMENT_REJECT) || !Self || !Name)
        return MI_RESULT_INVALID_PARAMETER;

    if (!Self->Dynamic)
        return MI_RESULT_FAILED;

    if (!MipIsLegalName(Name) || (MI_Uint32)Type > MI_INSTANCEA)
        return MI_RESULT_INVALID_PARAMETER;

    Decl = Self->ClassDecl;
    if (MipDeclFindProperty(&Decl->Decl, Name) != (MI_Uint32)-1)
        return MI_RESULT_ALREADY_EXISTS;

    Result = MipInstanceReserve(Self, Decl->Decl.numProperties + 1);
    if (Result != MI_RESULT_OK)
        return Result;

    Result = MipDeclAddProperty(Decl, Name, Type, Flags & MIP_SET_ELEMENT_REJECT, NULL);
    if (Result != MI_RESULT_OK)
        return Result;

    ZeroMemory(&Self->Elements[Decl->Decl.numProperties - 1], sizeof(MIP_ELEMENT));

    return MipInstanceSetElementAt(Instance,
                                   Decl->Decl.numProperties - 1,
                                   Value,
                                   Type,
                                   Flags & MIP_SET_ELEMENT_KEEP);
}

static
MI_Result
MI_CALL
MipInstanceSetElement(
    _Inout_ MI_Instance *Instance,
    _In_z_ const MI_Char *Name,
    _In_opt_ const MI_Value *Value,
    _In_ MI_Type Type,
    _In_ MI_Uint32 Flags)
{
    MI_Uint32 Index;

    if (!MipInstanceFromPublic(Instance) || !Name)
        return MI_RESULT_INVALID_PARAMETER;

    Index = MipDeclFindProperty(Instance->classDecl, Name);
    if (Index == (MI_Uint32)-1)
        return MI_RESULT_NO_SUCH_PROPERTY;

    return MipInstanceSetElementAt(Instance, Index, Value, Type, Flags);
}

static
MI_Result
MI_CALL
MipInstanceGetElementAt(
    _In_ const MI_Instance *Instance,
    _In_ MI_Uint32 Index,
    _Outptr_result_z_ const MI_Char **Name,
    _Out_opt_ MI_Value *Value,
    _Out_opt_ MI_Type *Type,
    _Out_opt_ MI_Uint32 *Flags)
{
    PMIP_INSTANCE Self = MipInstanceFromPublic(Instance);
    const MI_PropertyDecl *Property;
    PMIP_ELEMENT Element;
    MI_Uint32 Reported;

    if (!Self)
        return MI_RESULT_INVALID_PARAMETER;

    if (Index >= Self->ClassDecl->Decl.numProperties)
        return MI_RESULT_INVALID_PARAMETER;

    Property = Self->ClassDecl->Decl.properties[Index];
    Element = &Self->Elements[Index];

    if (Name)
        *Name = Property->name;
    if (Type)
        *Type = (MI_Type)Property->type;

    if (Value)
    {
        if (Element->Exists)
            *Value = Element->Value;
        else
            ZeroMemory(Value, sizeof(*Value));
    }

    if (Flags)
    {
        Reported = Property->flags & ~(MI_FLAG_NULL | MI_FLAG_NOT_MODIFIED);
        if (!Element->Exists)
            Reported |= MI_FLAG_NULL;
        if (!Element->Modified)
            Reported |= MI_FLAG_NOT_MODIFIED;
        *Flags = Reported;
    }

    return MI_RESULT_OK;
}

static
MI_Result
MI_CALL
MipInstanceGetElement(
    _In_ const MI_Instance *Instance,
    _In_z_ const MI_Char *Name,
    _Out_opt_ MI_Value *Value,
    _Out_opt_ MI_Type *Type,
    _Out_opt_ MI_Uint32 *Flags,
    _Out_opt_ MI_Uint32 *Index)
{
    MI_Uint32 Found;

    if (!MipInstanceFromPublic(Instance) || !Name)
        return MI_RESULT_INVALID_PARAMETER;

    Found = MipDeclFindProperty(Instance->classDecl, Name);
    if (Found == (MI_Uint32)-1)
        return MI_RESULT_NO_SUCH_PROPERTY;

    if (Index)
        *Index = Found;

    return MipInstanceGetElementAt(Instance, Found, NULL, Value, Type, Flags);
}

static
MI_Result
MI_CALL
MipInstanceClearElementAt(
    _Inout_ MI_Instance *Instance,
    _In_ MI_Uint32 Index)
{
    PMIP_INSTANCE Self = MipInstanceFromPublic(Instance);

    if (!Self)
        return MI_RESULT_INVALID_PARAMETER;

    if (Index >= Self->ClassDecl->Decl.numProperties)
        return MI_RESULT_FAILED;

    MipElementClear(&Self->Elements[Index], (MI_Type)Self->ClassDecl->Decl.properties[Index]->type);
    Self->Elements[Index].Modified = MI_TRUE;
    return MI_RESULT_OK;
}

static
MI_Result
MI_CALL
MipInstanceClearElement(
    _Inout_ MI_Instance *Instance,
    _In_z_ const MI_Char *Name)
{
    MI_Uint32 Index;

    if (!MipInstanceFromPublic(Instance) || !Name)
        return MI_RESULT_INVALID_PARAMETER;

    Index = MipDeclFindProperty(Instance->classDecl, Name);
    if (Index == (MI_Uint32)-1)
        return MI_RESULT_NO_SUCH_PROPERTY;

    return MipInstanceClearElementAt(Instance, Index);
}

static
MI_Result
MI_CALL
MipInstanceGetServerName(
    _In_ const MI_Instance *Instance,
    _Outptr_result_maybenull_z_ const MI_Char **Name)
{
    if (!Instance || !Name)
        return MI_RESULT_INVALID_PARAMETER;

    *Name = Instance->serverName;
    return MI_RESULT_OK;
}

static
MI_Result
MI_CALL
MipInstanceSetServerName(
    _Inout_ MI_Instance *Instance,
    _In_opt_z_ const MI_Char *Name)
{
    if (!MipInstanceFromPublic(Instance))
        return MI_RESULT_INVALID_PARAMETER;

    return MipReplaceString(&Instance->serverName, Name);
}

static
MI_Result
MI_CALL
MipInstanceGetClass(
    _In_ const MI_Instance *Instance,
    _Outptr_ MI_Class **Class)
{
    PMIP_INSTANCE Self = MipInstanceFromPublic(Instance);
    PMIP_CLASSDECL Decl;
    MI_Result Result;

    if (!Self || !Class || !Self->ClassDecl)
        return MI_RESULT_INVALID_PARAMETER;

    *Class = NULL;

    /* A dynamic instance can still grow, so its class gets a snapshot */
    if (Self->Dynamic)
    {
        Decl = MipDeclClone(&Self->ClassDecl->Decl);
        if (!Decl)
            return MI_RESULT_SERVER_LIMITS_EXCEEDED;
    }
    else
    {
        Decl = Self->ClassDecl;
        MipDeclAddRef(Decl);
    }

    Result = MipClassCreate(Decl, Self->Public.nameSpace, Self->Public.serverName, Class);
    MipDeclRelease(Decl);
    return Result;
}

const MI_InstanceFT MipInstanceFT =
{
    MipInstanceClone,
    MipInstanceDestruct,
    MipInstanceDeleteEntry,
    MipInstanceIsA,
    MipInstanceGetClassName,
    MipInstanceSetNameSpace,
    MipInstanceGetNameSpace,
    MipInstanceGetElementCount,
    MipInstanceAddElement,
    MipInstanceSetElement,
    MipInstanceSetElementAt,
    MipInstanceGetElement,
    MipInstanceGetElementAt,
    MipInstanceClearElement,
    MipInstanceClearElementAt,
    MipInstanceGetServerName,
    MipInstanceSetServerName,
    MipInstanceGetClass
};
