/*
 * PROJECT:     ReactOS Management Infrastructure API
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Owned class declarations
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/* INCLUDES *******************************************************************/

#include "precomp.h"

/* TYPES **********************************************************************/

typedef struct _MIP_QUALIFIER_BLOCK
{
    MI_Qualifier Qualifier;
    MI_Value Value;
} MIP_QUALIFIER_BLOCK, *PMIP_QUALIFIER_BLOCK;

typedef struct _MIP_PROPERTY_BLOCK
{
    MI_PropertyDecl Property;
    MI_Value Default;
} MIP_PROPERTY_BLOCK, *PMIP_PROPERTY_BLOCK;

/* FUNCTIONS ******************************************************************/

static
VOID
MipValueFromPointer(
    _Out_ MI_Value *Value,
    _In_ const VOID *Source,
    _In_ MI_Type Type)
{
    ZeroMemory(Value, sizeof(*Value));
    CopyMemory(Value, Source, MipTypeSize(Type));
}

static
VOID
MipQualifierFree(
    _In_opt_ const MI_Qualifier *Qualifier)
{
    PMIP_QUALIFIER_BLOCK Block = (PMIP_QUALIFIER_BLOCK)Qualifier;

    if (!Block)
        return;

    if (Block->Qualifier.value)
        MipValueFree(&Block->Value, (MI_Type)Block->Qualifier.type);
    MipFree((PVOID)Block->Qualifier.name);
    MipFree(Block);
}

static
MI_Qualifier *
MipQualifierCreate(
    _In_z_ PCWSTR Name,
    _In_ MI_Type Type,
    _In_ MI_Uint32 Flavor,
    _In_opt_ const MI_Value *Value)
{
    PMIP_QUALIFIER_BLOCK Block;

    Block = MipAlloc(sizeof(*Block));
    if (!Block)
        return NULL;

    Block->Qualifier.name = MipStrDup(Name);
    Block->Qualifier.type = Type;
    Block->Qualifier.flavor = Flavor;
    if (!Block->Qualifier.name)
    {
        MipFree(Block);
        return NULL;
    }

    if (Value)
    {
        if (MipValueCopy(&Block->Value, Value, Type) != MI_RESULT_OK)
        {
            MipFree((PVOID)Block->Qualifier.name);
            MipFree(Block);
            return NULL;
        }
        Block->Qualifier.value = &Block->Value;
    }

    return &Block->Qualifier;
}

VOID
MipQualifiersFree(
    _In_reads_opt_(Count) MI_Qualifier MI_CONST *MI_CONST *Qualifiers,
    _In_ MI_Uint32 Count)
{
    MI_Uint32 Index;

    if (!Qualifiers)
        return;

    for (Index = 0; Index < Count; Index++)
        MipQualifierFree(Qualifiers[Index]);
    MipFree((PVOID)Qualifiers);
}

MI_Qualifier **
MipQualifiersCopy(
    _In_reads_opt_(Count) MI_Qualifier MI_CONST *MI_CONST *Source,
    _In_ MI_Uint32 Count)
{
    MI_Qualifier **List;
    MI_Uint32 Index;
    MI_Value Value;

    if (!Source || !Count)
        return NULL;

    List = MipAlloc(sizeof(*List) * Count);
    if (!List)
        return NULL;

    for (Index = 0; Index < Count; Index++)
    {
        const MI_Qualifier *From = Source[Index];

        if (From->value)
            MipValueFromPointer(&Value, From->value, (MI_Type)From->type);

        List[Index] = MipQualifierCreate(From->name, (MI_Type)From->type, From->flavor,
                                         From->value ? &Value : NULL);
        if (!List[Index])
        {
            MipQualifiersFree((MI_Qualifier MI_CONST *MI_CONST *)List, Index);
            return NULL;
        }
    }

    return List;
}

MI_Result
MipQualifierAppend(
    _Inout_ MI_Qualifier ***Qualifiers,
    _Inout_ MI_Uint32 *Count,
    _In_z_ PCWSTR Name,
    _In_ MI_Type Type,
    _In_ MI_Uint32 Flavor,
    _In_ const MI_Value *Value)
{
    MI_Qualifier **List;
    MI_Qualifier *Qualifier;

    Qualifier = MipQualifierCreate(Name, Type, Flavor, Value);
    if (!Qualifier)
        return MI_RESULT_SERVER_LIMITS_EXCEEDED;

    List = MipReAlloc(*Qualifiers, sizeof(*List) * (*Count + 1));
    if (!List)
    {
        MipQualifierFree(Qualifier);
        return MI_RESULT_SERVER_LIMITS_EXCEEDED;
    }

    List[(*Count)++] = Qualifier;
    *Qualifiers = List;
    return MI_RESULT_OK;
}

static
VOID
MipPropertyFree(
    _In_opt_ const MI_PropertyDecl *Property)
{
    PMIP_PROPERTY_BLOCK Block = (PMIP_PROPERTY_BLOCK)Property;

    if (!Block)
        return;

    if (Block->Property.value)
        MipValueFree(&Block->Default, (MI_Type)Block->Property.type);
    MipQualifiersFree(Block->Property.qualifiers, Block->Property.numQualifiers);
    MipFree((PVOID)Block->Property.name);
    MipFree((PVOID)Block->Property.className);
    MipFree((PVOID)Block->Property.origin);
    MipFree((PVOID)Block->Property.propagator);
    MipFree(Block);
}

static
MI_PropertyDecl *
MipPropertyClone(
    _In_ const MI_PropertyDecl *Source)
{
    PMIP_PROPERTY_BLOCK Block;
    MI_Value Value;

    Block = MipAlloc(sizeof(*Block));
    if (!Block)
        return NULL;

    Block->Property.flags = Source->flags;
    Block->Property.code = Source->code;
    Block->Property.type = Source->type;
    Block->Property.subscript = Source->subscript;
    Block->Property.offset = Source->offset;
    Block->Property.name = MipStrDup(Source->name);
    Block->Property.className = MipStrDup(Source->className);
    Block->Property.origin = MipStrDup(Source->origin);
    Block->Property.propagator = MipStrDup(Source->propagator);
    Block->Property.qualifiers = (MI_Qualifier MI_CONST *MI_CONST *)MipQualifiersCopy(Source->qualifiers, Source->numQualifiers);
    Block->Property.numQualifiers = Block->Property.qualifiers ? Source->numQualifiers : 0;

    if (Source->value)
    {
        MipValueFromPointer(&Value, Source->value, (MI_Type)Source->type);
        if (MipValueCopy(&Block->Default, &Value, (MI_Type)Source->type) == MI_RESULT_OK)
            Block->Property.value = &Block->Default;
    }

    if (!Block->Property.name ||
        (Source->className && !Block->Property.className) ||
        (Source->numQualifiers && Source->qualifiers && !Block->Property.qualifiers))
    {
        MipPropertyFree(&Block->Property);
        return NULL;
    }

    return &Block->Property;
}

static
VOID
MipParameterFree(
    _In_opt_ const MI_ParameterDecl *Parameter)
{
    if (!Parameter)
        return;

    MipQualifiersFree(Parameter->qualifiers, Parameter->numQualifiers);
    MipFree((PVOID)Parameter->name);
    MipFree((PVOID)Parameter->className);
    MipFree((PVOID)Parameter);
}

static
MI_ParameterDecl *
MipParameterClone(
    _In_ const MI_ParameterDecl *Source)
{
    MI_ParameterDecl *Parameter;

    Parameter = MipAlloc(sizeof(*Parameter));
    if (!Parameter)
        return NULL;

    *Parameter = *Source;
    Parameter->name = MipStrDup(Source->name);
    Parameter->className = MipStrDup(Source->className);
    Parameter->qualifiers = (MI_Qualifier MI_CONST *MI_CONST *)MipQualifiersCopy(Source->qualifiers, Source->numQualifiers);
    Parameter->numQualifiers = Parameter->qualifiers ? Source->numQualifiers : 0;

    if (!Parameter->name || (Source->className && !Parameter->className))
    {
        MipParameterFree(Parameter);
        return NULL;
    }

    return Parameter;
}

static
VOID
MipMethodFree(
    _In_opt_ const MI_MethodDecl *Method)
{
    MI_Uint32 Index;

    if (!Method)
        return;

    if (Method->parameters)
    {
        for (Index = 0; Index < Method->numParameters; Index++)
            MipParameterFree(Method->parameters[Index]);
        MipFree((PVOID)Method->parameters);
    }

    MipQualifiersFree(Method->qualifiers, Method->numQualifiers);
    MipFree((PVOID)Method->name);
    MipFree((PVOID)Method->origin);
    MipFree((PVOID)Method->propagator);
    MipFree((PVOID)Method);
}

static
MI_MethodDecl *
MipMethodClone(
    _In_ const MI_MethodDecl *Source)
{
    MI_MethodDecl *Method;
    MI_ParameterDecl **Parameters = NULL;
    MI_Uint32 Index;

    Method = MipAlloc(sizeof(*Method));
    if (!Method)
        return NULL;

    *Method = *Source;
    Method->parameters = NULL;
    Method->numParameters = 0;
    Method->schema = NULL;
    Method->function = NULL;
    Method->name = MipStrDup(Source->name);
    Method->origin = MipStrDup(Source->origin);
    Method->propagator = MipStrDup(Source->propagator);
    Method->qualifiers = (MI_Qualifier MI_CONST *MI_CONST *)MipQualifiersCopy(Source->qualifiers, Source->numQualifiers);
    Method->numQualifiers = Method->qualifiers ? Source->numQualifiers : 0;

    if (!Method->name)
        goto Failure;

    if (Source->numParameters && Source->parameters)
    {
        Parameters = MipAlloc(sizeof(*Parameters) * Source->numParameters);
        if (!Parameters)
            goto Failure;

        Method->parameters = (MI_ParameterDecl MI_CONST *MI_CONST *)Parameters;
        for (Index = 0; Index < Source->numParameters; Index++)
        {
            Parameters[Index] = MipParameterClone(Source->parameters[Index]);
            if (!Parameters[Index])
                goto Failure;
            Method->numParameters++;
        }
    }

    return Method;

Failure:
    MipMethodFree(Method);
    return NULL;
}

PMIP_CLASSDECL
MipDeclCreate(
    _In_z_ PCWSTR ClassName,
    _In_ MI_Uint32 Flags)
{
    PMIP_CLASSDECL Decl;

    Decl = MipAlloc(sizeof(*Decl));
    if (!Decl)
        return NULL;

    Decl->RefCount = 1;
    Decl->Decl.flags = Flags;
    Decl->Decl.code = MipFeatureCode(ClassName);
    Decl->Decl.size = sizeof(MIP_INSTANCE);
    Decl->Decl.name = MipStrDup(ClassName);
    if (!Decl->Decl.name)
    {
        MipFree(Decl);
        return NULL;
    }

    return Decl;
}

static
VOID
MipDeclDestroy(
    _In_ PMIP_CLASSDECL Decl)
{
    MI_Uint32 Index;

    if (Decl->Decl.properties)
    {
        for (Index = 0; Index < Decl->Decl.numProperties; Index++)
            MipPropertyFree(Decl->Decl.properties[Index]);
        MipFree((PVOID)Decl->Decl.properties);
    }

    if (Decl->Decl.methods)
    {
        for (Index = 0; Index < Decl->Decl.numMethods; Index++)
            MipMethodFree(Decl->Decl.methods[Index]);
        MipFree((PVOID)Decl->Decl.methods);
    }

    MipQualifiersFree(Decl->Decl.qualifiers, Decl->Decl.numQualifiers);
    MipFree((PVOID)Decl->Decl.name);
    MipFree((PVOID)Decl->Decl.superClass);
    MipDeclRelease(Decl->Parent);
    MipFree(Decl);
}

VOID
MipDeclAddRef(
    _In_ PMIP_CLASSDECL Decl)
{
    InterlockedIncrement(&Decl->RefCount);
}

VOID
MipDeclRelease(
    _In_opt_ PMIP_CLASSDECL Decl)
{
    if (Decl && !InterlockedDecrement(&Decl->RefCount))
        MipDeclDestroy(Decl);
}

PMIP_CLASSDECL
MipDeclClone(
    _In_ const MI_ClassDecl *Source)
{
    PMIP_CLASSDECL Decl;
    MI_PropertyDecl **Properties;
    MI_MethodDecl **Methods;
    MI_Uint32 Index;

    Decl = MipDeclCreate(Source->name ? Source->name : L"", Source->flags);
    if (!Decl)
        return NULL;

    Decl->Decl.code = Source->code;
    Decl->Decl.size = Source->size;
    Decl->Decl.qualifiers = (MI_Qualifier MI_CONST *MI_CONST *)MipQualifiersCopy(Source->qualifiers, Source->numQualifiers);
    Decl->Decl.numQualifiers = Decl->Decl.qualifiers ? Source->numQualifiers : 0;

    if (Source->numProperties && Source->properties)
    {
        Properties = MipAlloc(sizeof(*Properties) * Source->numProperties);
        if (!Properties)
            goto Failure;

        Decl->Decl.properties = (MI_PropertyDecl MI_CONST *MI_CONST *)Properties;
        Decl->PropertyCapacity = Source->numProperties;
        for (Index = 0; Index < Source->numProperties; Index++)
        {
            Properties[Index] = MipPropertyClone(Source->properties[Index]);
            if (!Properties[Index])
                goto Failure;
            Decl->Decl.numProperties++;
        }
    }

    if (Source->numMethods && Source->methods)
    {
        Methods = MipAlloc(sizeof(*Methods) * Source->numMethods);
        if (!Methods)
            goto Failure;

        Decl->Decl.methods = (MI_MethodDecl MI_CONST *MI_CONST *)Methods;
        for (Index = 0; Index < Source->numMethods; Index++)
        {
            Methods[Index] = MipMethodClone(Source->methods[Index]);
            if (!Methods[Index])
                goto Failure;
            Decl->Decl.numMethods++;
        }
    }

    if (Source->superClassDecl)
    {
        Decl->Parent = MipDeclClone(Source->superClassDecl);
        if (!Decl->Parent)
            goto Failure;
        Decl->Decl.superClassDecl = &Decl->Parent->Decl;
    }

    if (Source->superClass)
    {
        Decl->Decl.superClass = MipStrDup(Source->superClass);
        if (!Decl->Decl.superClass)
            goto Failure;
    }

    return Decl;

Failure:
    MipDeclDestroy(Decl);
    return NULL;
}

MI_Result
MipDeclAddProperty(
    _Inout_ PMIP_CLASSDECL Decl,
    _In_z_ PCWSTR Name,
    _In_ MI_Type Type,
    _In_ MI_Uint32 Flags,
    _Out_opt_ MI_PropertyDecl **Property)
{
    PMIP_PROPERTY_BLOCK Block;
    MI_PropertyDecl **Properties;
    MI_Uint32 Capacity;

    if (Property)
        *Property = NULL;

    if (Decl->Decl.numProperties == Decl->PropertyCapacity)
    {
        Capacity = Decl->PropertyCapacity ? Decl->PropertyCapacity * 2 : 8;
        Properties = MipReAlloc((PVOID)Decl->Decl.properties, sizeof(*Properties) * Capacity);
        if (!Properties)
            return MI_RESULT_SERVER_LIMITS_EXCEEDED;

        Decl->Decl.properties = (MI_PropertyDecl MI_CONST *MI_CONST *)Properties;
        Decl->PropertyCapacity = Capacity;
    }

    Block = MipAlloc(sizeof(*Block));
    if (!Block)
        return MI_RESULT_SERVER_LIMITS_EXCEEDED;

    Block->Property.name = MipStrDup(Name);
    if (!Block->Property.name)
    {
        MipFree(Block);
        return MI_RESULT_SERVER_LIMITS_EXCEEDED;
    }

    Block->Property.flags = Flags;
    Block->Property.code = MipFeatureCode(Name);
    Block->Property.type = Type;
    Block->Property.offset = Decl->Decl.numProperties;

    Properties = (MI_PropertyDecl **)Decl->Decl.properties;
    Properties[Decl->Decl.numProperties++] = &Block->Property;

    if (Property)
        *Property = &Block->Property;
    return MI_RESULT_OK;
}

MI_Result
MipDeclSetSuperClass(
    _Inout_ PMIP_CLASSDECL Decl,
    _In_opt_z_ PCWSTR SuperClass,
    _In_opt_ PMIP_CLASSDECL Parent)
{
    PWSTR Name = NULL;

    if (SuperClass && *SuperClass)
    {
        Name = MipStrDup(SuperClass);
        if (!Name)
            return MI_RESULT_SERVER_LIMITS_EXCEEDED;
    }

    MipFree((PVOID)Decl->Decl.superClass);
    Decl->Decl.superClass = Name;

    MipDeclRelease(Decl->Parent);
    Decl->Parent = Parent;
    Decl->Decl.superClassDecl = Parent ? &Parent->Decl : NULL;
    if (Parent)
        MipDeclAddRef(Parent);

    return MI_RESULT_OK;
}

MI_Uint32
MipDeclFindProperty(
    _In_ const MI_ClassDecl *Decl,
    _In_z_ PCWSTR Name)
{
    MI_Uint32 Code = MipFeatureCode(Name);
    MI_Uint32 Index;

    for (Index = 0; Index < Decl->numProperties; Index++)
    {
        const MI_PropertyDecl *Property = Decl->properties[Index];

        if (Property->code == Code && !_wcsicmp(Property->name, Name))
            return Index;
    }

    /* Hand written declarations may carry a zero code */
    for (Index = 0; Index < Decl->numProperties; Index++)
    {
        if (!_wcsicmp(Decl->properties[Index]->name, Name))
            return Index;
    }

    return (MI_Uint32)-1;
}

MI_Result
MipDeclAddMethod(
    _Inout_ PMIP_CLASSDECL Decl,
    _In_z_ PCWSTR Name,
    _Outptr_ MI_MethodDecl **Method)
{
    MI_MethodDecl **Methods;
    MI_MethodDecl *NewMethod;

    *Method = NULL;

    NewMethod = MipAlloc(sizeof(*NewMethod));
    if (!NewMethod)
        return MI_RESULT_SERVER_LIMITS_EXCEEDED;

    NewMethod->flags = MI_FLAG_METHOD;
    NewMethod->code = MipFeatureCode(Name);
    NewMethod->name = MipStrDup(Name);
    NewMethod->origin = MipStrDup(Decl->Decl.name);
    NewMethod->propagator = MipStrDup(Decl->Decl.name);
    NewMethod->returnType = MI_UINT32;
    if (!NewMethod->name || !NewMethod->origin || !NewMethod->propagator)
    {
        MipMethodFree(NewMethod);
        return MI_RESULT_SERVER_LIMITS_EXCEEDED;
    }

    Methods = MipReAlloc((PVOID)Decl->Decl.methods, sizeof(*Methods) * (Decl->Decl.numMethods + 1));
    if (!Methods)
    {
        MipMethodFree(NewMethod);
        return MI_RESULT_SERVER_LIMITS_EXCEEDED;
    }

    Methods[Decl->Decl.numMethods++] = NewMethod;
    Decl->Decl.methods = (MI_MethodDecl MI_CONST *MI_CONST *)Methods;
    *Method = NewMethod;
    return MI_RESULT_OK;
}

MI_Result
MipMethodAddParameter(
    _Inout_ MI_MethodDecl *Method,
    _In_z_ PCWSTR Name,
    _In_ MI_Type Type,
    _In_ MI_Uint32 Flags,
    _Outptr_opt_ MI_ParameterDecl **Parameter)
{
    MI_ParameterDecl **Parameters;
    MI_ParameterDecl *NewParameter;

    if (Parameter)
        *Parameter = NULL;

    NewParameter = MipAlloc(sizeof(*NewParameter));
    if (!NewParameter)
        return MI_RESULT_SERVER_LIMITS_EXCEEDED;

    NewParameter->flags = Flags;
    NewParameter->code = MipFeatureCode(Name);
    NewParameter->type = Type;
    NewParameter->offset = Method->numParameters;
    NewParameter->name = MipStrDup(Name);
    if (!NewParameter->name)
    {
        MipFree(NewParameter);
        return MI_RESULT_SERVER_LIMITS_EXCEEDED;
    }

    Parameters = MipReAlloc((PVOID)Method->parameters, sizeof(*Parameters) * (Method->numParameters + 1));
    if (!Parameters)
    {
        MipParameterFree(NewParameter);
        return MI_RESULT_SERVER_LIMITS_EXCEEDED;
    }

    Parameters[Method->numParameters++] = NewParameter;
    Method->parameters = (MI_ParameterDecl MI_CONST *MI_CONST *)Parameters;
    if (Parameter)
        *Parameter = NewParameter;
    return MI_RESULT_OK;
}
