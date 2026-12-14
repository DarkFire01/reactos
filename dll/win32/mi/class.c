/*
 * PROJECT:     ReactOS Management Infrastructure API
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     MI_Class, qualifier set and parameter set implementation
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/* INCLUDES *******************************************************************/

#include "precomp.h"

/* FUNCTIONS ******************************************************************/

static
VOID
MipFillQualifierSet(
    _Out_ MI_QualifierSet *Set,
    _In_reads_opt_(Count) MI_Qualifier MI_CONST *MI_CONST *Qualifiers,
    _In_ MI_Uint32 Count)
{
    Set->reserved1 = Qualifiers ? Count : 0;
    Set->reserved2 = (ptrdiff_t)Qualifiers;
    Set->ft = &MipQualifierSetFT;
}

static
VOID
MipFillParameterSet(
    _Out_ MI_ParameterSet *Set,
    _In_ const MI_MethodDecl *Method)
{
    Set->reserved1 = Method->parameters ? Method->numParameters : 0;
    Set->reserved2 = (ptrdiff_t)Method->parameters;
    Set->ft = &MipParameterSetFT;
}

static
VOID
MipValueFromDecl(
    _Out_ MI_Value *Value,
    _In_ const VOID *Source,
    _In_ MI_Type Type)
{
    ZeroMemory(Value, sizeof(*Value));
    CopyMemory(Value, Source, MipTypeSize(Type));
}

/* Qualifier set ************************************************************/

static
MI_Result
MI_CALL
MipQualifierSetGetCount(
    _In_ const MI_QualifierSet *Set,
    _Out_ MI_Uint32 *Count)
{
    if (!Set || !Count)
        return MI_RESULT_INVALID_PARAMETER;

    *Count = (MI_Uint32)Set->reserved1;
    return MI_RESULT_OK;
}

static
MI_Result
MI_CALL
MipQualifierSetGetAt(
    _In_ const MI_QualifierSet *Set,
    _In_ MI_Uint32 Index,
    _Outptr_result_z_ const MI_Char **Name,
    _Out_ MI_Type *Type,
    _Out_ MI_Uint32 *Flags,
    _Out_ MI_Value *Value)
{
    const MI_Qualifier *Qualifier;

    if (!Set || !Name || !Type || !Flags || !Value)
        return MI_RESULT_INVALID_PARAMETER;

    if (Index >= Set->reserved1)
        return MI_RESULT_NOT_FOUND;

    Qualifier = ((MI_Qualifier MI_CONST *MI_CONST *)Set->reserved2)[Index];
    *Name = Qualifier->name;
    *Type = (MI_Type)Qualifier->type;
    *Flags = Qualifier->flavor;

    if (Qualifier->value)
        MipValueFromDecl(Value, Qualifier->value, (MI_Type)Qualifier->type);
    else
        ZeroMemory(Value, sizeof(*Value));

    return MI_RESULT_OK;
}

static
MI_Result
MI_CALL
MipQualifierSetGet(
    _In_ const MI_QualifierSet *Set,
    _In_z_ const MI_Char *Name,
    _Out_ MI_Type *Type,
    _Out_ MI_Uint32 *Flags,
    _Out_ MI_Value *Value,
    _Out_opt_ MI_Uint32 *Index)
{
    MI_Qualifier MI_CONST *MI_CONST *List;
    MI_Uint32 Position;

    if (!Set || !Name || !Type || !Flags || !Value)
        return MI_RESULT_INVALID_PARAMETER;

    List = (MI_Qualifier MI_CONST *MI_CONST *)Set->reserved2;
    for (Position = 0; Position < Set->reserved1; Position++)
    {
        if (_wcsicmp(List[Position]->name, Name))
            continue;

        if (Index)
            *Index = Position;
        return MipQualifierSetGetAt(Set, Position, &Name, Type, Flags, Value);
    }

    return MI_RESULT_NOT_FOUND;
}

const MI_QualifierSetFT MipQualifierSetFT =
{
    MipQualifierSetGetCount,
    MipQualifierSetGetAt,
    MipQualifierSetGet
};

/* Parameter set, entry zero describes the return value ***********************/

static
MI_Result
MI_CALL
MipParameterSetGetReturnType(
    _In_ const MI_ParameterSet *Set,
    _Out_ MI_Type *ReturnType,
    _Out_ MI_QualifierSet *QualifierSet)
{
    const MI_ParameterDecl *Return;

    if (!Set || !ReturnType || !QualifierSet)
        return MI_RESULT_INVALID_PARAMETER;

    if (!Set->reserved1)
        return MI_RESULT_NOT_FOUND;

    Return = ((MI_ParameterDecl MI_CONST *MI_CONST *)Set->reserved2)[0];
    *ReturnType = (MI_Type)Return->type;
    MipFillQualifierSet(QualifierSet, Return->qualifiers, Return->numQualifiers);
    return MI_RESULT_OK;
}

static
MI_Result
MI_CALL
MipParameterSetGetCount(
    _In_ const MI_ParameterSet *Set,
    _Out_ MI_Uint32 *Count)
{
    if (!Set || !Count)
        return MI_RESULT_INVALID_PARAMETER;

    *Count = Set->reserved1 ? (MI_Uint32)Set->reserved1 - 1 : 0;
    return MI_RESULT_OK;
}

static
MI_Result
MipParameterSetGetEntry(
    _In_ const MI_ParameterSet *Set,
    _In_ MI_Uint32 Entry,
    _Outptr_result_z_ const MI_Char **Name,
    _Out_ MI_Type *Type,
    _Outptr_opt_result_maybenull_z_ MI_Char **ReferenceClass,
    _Out_ MI_QualifierSet *QualifierSet)
{
    const MI_ParameterDecl *Parameter;

    if (!Set || !Name || !Type || !QualifierSet)
        return MI_RESULT_INVALID_PARAMETER;

    if (Entry >= Set->reserved1)
        return MI_RESULT_NOT_FOUND;

    Parameter = ((MI_ParameterDecl MI_CONST *MI_CONST *)Set->reserved2)[Entry];
    *Name = Parameter->name;
    *Type = (MI_Type)Parameter->type;
    MipFillQualifierSet(QualifierSet, Parameter->qualifiers, Parameter->numQualifiers);
    if (ReferenceClass)
        *ReferenceClass = (MI_Char *)Parameter->className;

    return MI_RESULT_OK;
}

static
MI_Result
MI_CALL
MipParameterSetGetAt(
    _In_ const MI_ParameterSet *Set,
    _In_ MI_Uint32 Index,
    _Outptr_result_z_ const MI_Char **Name,
    _Out_ MI_Type *Type,
    _Outptr_result_maybenull_z_ MI_Char **ReferenceClass,
    _Out_ MI_QualifierSet *QualifierSet)
{
    return MipParameterSetGetEntry(Set, Index + 1, Name, Type, ReferenceClass, QualifierSet);
}

static
MI_Result
MI_CALL
MipParameterSetGet(
    _In_ const MI_ParameterSet *Set,
    _In_z_ const MI_Char *Name,
    _Out_ MI_Type *Type,
    _Outptr_result_maybenull_z_ MI_Char **ReferenceClass,
    _Out_ MI_QualifierSet *QualifierSet,
    _Out_ MI_Uint32 *Index)
{
    MI_ParameterDecl MI_CONST *MI_CONST *List;
    const MI_Char *Found;
    MI_Uint32 Entry;

    if (!Set || !Name || !Type || !QualifierSet || !Index)
        return MI_RESULT_INVALID_PARAMETER;

    List = (MI_ParameterDecl MI_CONST *MI_CONST *)Set->reserved2;
    for (Entry = 1; Entry < Set->reserved1; Entry++)
    {
        if (_wcsicmp(List[Entry]->name, Name))
            continue;

        *Index = Entry - 1;
        return MipParameterSetGetEntry(Set, Entry, &Found, Type, ReferenceClass, QualifierSet);
    }

    return MI_RESULT_NOT_FOUND;
}

const MI_ParameterSetFT MipParameterSetFT =
{
    MipParameterSetGetReturnType,
    MipParameterSetGetCount,
    MipParameterSetGetAt,
    MipParameterSetGet
};

/* Class ********************************************************************/

static
PMIP_CLASS
MipClassFromPublic(
    _In_opt_ const MI_Class *Class)
{
    if (!Class || Class->ft != &MipClassFT || !((PMIP_CLASS)Class)->ClassDecl)
        return NULL;

    return (PMIP_CLASS)Class;
}

MI_Result
MipClassCreate(
    _In_ PMIP_CLASSDECL Decl,
    _In_opt_z_ PCWSTR Namespace,
    _In_opt_z_ PCWSTR ServerName,
    _Outptr_ MI_Class **Class)
{
    PMIP_CLASS NewClass;

    *Class = NULL;

    NewClass = MipAlloc(sizeof(*NewClass));
    if (!NewClass)
        return MI_RESULT_SERVER_LIMITS_EXCEEDED;

    NewClass->Public.ft = &MipClassFT;
    NewClass->Public.classDecl = &Decl->Decl;
    NewClass->ClassDecl = Decl;
    MipDeclAddRef(Decl);

    if (Namespace)
        NewClass->Public.namespaceName = MipStrDup(Namespace);
    if (ServerName)
        NewClass->Public.serverName = MipStrDup(ServerName);

    if ((Namespace && !NewClass->Public.namespaceName) ||
        (ServerName && !NewClass->Public.serverName))
    {
        MipClassDelete(&NewClass->Public);
        return MI_RESULT_SERVER_LIMITS_EXCEEDED;
    }

    *Class = &NewClass->Public;
    return MI_RESULT_OK;
}

MI_Result
MipClassDelete(
    _In_opt_ MI_Class *Class)
{
    PMIP_CLASS Self = MipClassFromPublic(Class);

    if (!Self)
        return MI_RESULT_INVALID_PARAMETER;

    MipFree((PVOID)Self->Public.namespaceName);
    MipFree((PVOID)Self->Public.serverName);
    MipDeclRelease(Self->ClassDecl);
    Self->ClassDecl = NULL;
    Self->Public.ft = NULL;
    MipFree(Self);
    return MI_RESULT_OK;
}

static
MI_Result
MI_CALL
MipClassGetClassName(
    _In_ const MI_Class *Class,
    _Outptr_result_maybenull_z_ const MI_Char **ClassName)
{
    if (!Class || !Class->classDecl || !ClassName)
        return MI_RESULT_INVALID_PARAMETER;

    *ClassName = Class->classDecl->name;
    return MI_RESULT_OK;
}

static
MI_Result
MI_CALL
MipClassGetNameSpace(
    _In_ const MI_Class *Class,
    _Outptr_result_maybenull_z_ const MI_Char **Namespace)
{
    if (!Class || !Namespace)
        return MI_RESULT_INVALID_PARAMETER;

    *Namespace = Class->namespaceName;
    return MI_RESULT_OK;
}

static
MI_Result
MI_CALL
MipClassGetServerName(
    _In_ const MI_Class *Class,
    _Outptr_result_maybenull_z_ const MI_Char **ServerName)
{
    if (!Class || !ServerName)
        return MI_RESULT_INVALID_PARAMETER;

    *ServerName = Class->serverName;
    return MI_RESULT_OK;
}

static
MI_Result
MI_CALL
MipClassGetElementCount(
    _In_ const MI_Class *Class,
    _Out_ MI_Uint32 *Count)
{
    if (!Class || !Class->classDecl || !Count)
        return MI_RESULT_INVALID_PARAMETER;

    *Count = Class->classDecl->numProperties;
    return MI_RESULT_OK;
}

static
MI_Result
MI_CALL
MipClassGetElementAt(
    _In_ const MI_Class *Class,
    _In_ MI_Uint32 Index,
    _Outptr_result_z_ const MI_Char **Name,
    _Out_opt_ MI_Value *Value,
    _Out_opt_ MI_Boolean *ValueExists,
    _Out_opt_ MI_Type *Type,
    _Outptr_opt_result_maybenull_z_ MI_Char **ReferenceClass,
    _Out_opt_ MI_QualifierSet *QualifierSet,
    _Out_opt_ MI_Uint32 *Flags)
{
    const MI_PropertyDecl *Property;

    if (!Class || !Class->classDecl || !Name)
        return MI_RESULT_INVALID_PARAMETER;

    if (Index >= Class->classDecl->numProperties)
        return MI_RESULT_NO_SUCH_PROPERTY;

    Property = Class->classDecl->properties[Index];
    *Name = Property->name;

    if (Type)
        *Type = (MI_Type)Property->type;
    if (Flags)
        *Flags = Property->flags;
    if (ReferenceClass)
        *ReferenceClass = (MI_Char *)Property->className;
    if (QualifierSet)
        MipFillQualifierSet(QualifierSet, Property->qualifiers, Property->numQualifiers);
    if (ValueExists)
        *ValueExists = Property->value ? MI_TRUE : MI_FALSE;

    if (Value)
    {
        if (Property->value)
            MipValueFromDecl(Value, Property->value, (MI_Type)Property->type);
        else
            ZeroMemory(Value, sizeof(*Value));
    }

    return MI_RESULT_OK;
}

static
MI_Result
MI_CALL
MipClassGetElement(
    _In_ const MI_Class *Class,
    _In_z_ const MI_Char *Name,
    _Out_opt_ MI_Value *Value,
    _Out_opt_ MI_Boolean *ValueExists,
    _Out_opt_ MI_Type *Type,
    _Outptr_opt_result_maybenull_z_ MI_Char **ReferenceClass,
    _Out_opt_ MI_QualifierSet *QualifierSet,
    _Out_opt_ MI_Uint32 *Flags,
    _Out_opt_ MI_Uint32 *Index)
{
    const MI_Char *Found;
    MI_Uint32 Position;

    if (!Class || !Class->classDecl || !Name)
        return MI_RESULT_INVALID_PARAMETER;

    Position = MipDeclFindProperty(Class->classDecl, Name);
    if (Position == (MI_Uint32)-1)
        return MI_RESULT_NO_SUCH_PROPERTY;

    if (Index)
        *Index = Position;

    return MipClassGetElementAt(Class, Position, &Found, Value, ValueExists, Type,
                                ReferenceClass, QualifierSet, Flags);
}

static
MI_Result
MI_CALL
MipClassGetClassQualifierSet(
    _In_ const MI_Class *Class,
    _Out_opt_ MI_QualifierSet *QualifierSet)
{
    if (!Class || !Class->classDecl || !QualifierSet)
        return MI_RESULT_INVALID_PARAMETER;

    MipFillQualifierSet(QualifierSet, Class->classDecl->qualifiers, Class->classDecl->numQualifiers);
    return MI_RESULT_OK;
}

static
MI_Result
MI_CALL
MipClassGetMethodCount(
    _In_ const MI_Class *Class,
    _Out_ MI_Uint32 *Count)
{
    if (!Class || !Class->classDecl || !Count)
        return MI_RESULT_INVALID_PARAMETER;

    *Count = Class->classDecl->numMethods;
    return MI_RESULT_OK;
}

static
MI_Result
MI_CALL
MipClassGetMethodAt(
    _In_ const MI_Class *Class,
    _In_ MI_Uint32 Index,
    _Outptr_result_z_ const MI_Char **Name,
    _Out_opt_ MI_QualifierSet *QualifierSet,
    _Out_opt_ MI_ParameterSet *ParameterSet)
{
    const MI_MethodDecl *Method;

    if (!Class || !Class->classDecl || !Name)
        return MI_RESULT_INVALID_PARAMETER;

    if (Index >= Class->classDecl->numMethods)
        return MI_RESULT_METHOD_NOT_FOUND;

    Method = Class->classDecl->methods[Index];
    *Name = Method->name;
    if (QualifierSet)
        MipFillQualifierSet(QualifierSet, Method->qualifiers, Method->numQualifiers);
    if (ParameterSet)
        MipFillParameterSet(ParameterSet, Method);

    return MI_RESULT_OK;
}

static
MI_Result
MI_CALL
MipClassGetMethod(
    _In_ const MI_Class *Class,
    _In_z_ const MI_Char *Name,
    _Out_opt_ MI_QualifierSet *QualifierSet,
    _Out_opt_ MI_ParameterSet *ParameterSet,
    _Out_opt_ MI_Uint32 *Index)
{
    const MI_Char *Found;
    MI_Uint32 Position;

    if (!Class || !Class->classDecl || !Name)
        return MI_RESULT_INVALID_PARAMETER;

    for (Position = 0; Position < Class->classDecl->numMethods; Position++)
    {
        if (_wcsicmp(Class->classDecl->methods[Position]->name, Name))
            continue;

        if (Index)
            *Index = Position;
        return MipClassGetMethodAt(Class, Position, &Found, QualifierSet, ParameterSet);
    }

    return MI_RESULT_METHOD_NOT_FOUND;
}

static
MI_Result
MI_CALL
MipClassGetParentClassName(
    _In_ const MI_Class *Class,
    _Outptr_result_maybenull_z_ const MI_Char **Name)
{
    if (!Class || !Name)
        return MI_RESULT_INVALID_PARAMETER;

    *Name = Class->classDecl->superClass;
    return *Name ? MI_RESULT_OK : MI_RESULT_INVALID_SUPERCLASS;
}

static
MI_Result
MI_CALL
MipClassGetParentClass(
    _In_ const MI_Class *Class,
    _Outptr_ MI_Class **ParentClass)
{
    PMIP_CLASS Self = MipClassFromPublic(Class);

    if (!Class || !ParentClass)
        return MI_RESULT_INVALID_PARAMETER;

    if (!Class->classDecl->superClassDecl)
        return MI_RESULT_INVALID_SUPERCLASS;

    if (!Self || !Self->ClassDecl->Parent)
        return MI_RESULT_INVALID_PARAMETER;

    return MipClassCreate(Self->ClassDecl->Parent, Class->namespaceName, Class->serverName, ParentClass);
}

static
MI_Result
MI_CALL
MipClassDeleteEntry(
    _Inout_ MI_Class *Class)
{
    return MipClassDelete(Class);
}

static
MI_Result
MI_CALL
MipClassClone(
    _In_ const MI_Class *Class,
    _Outptr_ MI_Class **NewClass)
{
    PMIP_CLASS Self = MipClassFromPublic(Class);

    if (!Self || !NewClass)
        return MI_RESULT_INVALID_PARAMETER;

    return MipClassCreate(Self->ClassDecl, Class->namespaceName, Class->serverName, NewClass);
}

const MI_ClassFT MipClassFT =
{
    MipClassGetClassName,
    MipClassGetNameSpace,
    MipClassGetServerName,
    MipClassGetElementCount,
    MipClassGetElement,
    MipClassGetElementAt,
    MipClassGetClassQualifierSet,
    MipClassGetMethodCount,
    MipClassGetMethodAt,
    MipClassGetMethod,
    MipClassGetParentClassName,
    MipClassGetParentClass,
    MipClassDeleteEntry,
    MipClassClone
};
