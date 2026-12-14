/*
 * PROJECT:     ReactOS Management Infrastructure API
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Private definitions
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#define COBJMACROS
#define _MI_BUILDING_MI_DLL

#include <windows.h>
#include <objbase.h>
#include <oleauto.h>
#include <wbemcli.h>
#include <strsafe.h>
#include <wchar.h>
#include <stdlib.h>
#include <mi.h>

#include <wine/debug.h>

/* Handle tag stored in reserved1 of the application, session and operation handles */
#define MIP_HANDLE_TAG 1

/* Result kinds an operation produces */
typedef enum _MIP_RESULT_KIND
{
    MipResultInstance = 0,
    MipResultClass = 1,
    MipResultIndication = 2
} MIP_RESULT_KIND;

/* Work an operation performs on its worker thread */
typedef enum _MIP_OPERATION_TYPE
{
    MipOpGetInstance,
    MipOpModifyInstance,
    MipOpCreateInstance,
    MipOpDeleteInstance,
    MipOpInvoke,
    MipOpEnumerateInstances,
    MipOpQueryInstances,
    MipOpAssociatorInstances,
    MipOpReferenceInstances,
    MipOpSubscribe,
    MipOpGetClass,
    MipOpEnumerateClasses,
    MipOpTestConnection
} MIP_OPERATION_TYPE;

/* Class declaration that this module owns, the public part must stay first */
typedef struct _MIP_CLASSDECL
{
    MI_ClassDecl Decl;
    LONG RefCount;
    MI_Uint32 PropertyCapacity;
    struct _MIP_CLASSDECL *Parent;
} MIP_CLASSDECL, *PMIP_CLASSDECL;

typedef struct _MIP_ELEMENT
{
    MI_Value Value;
    MI_Boolean Exists;
    MI_Boolean Modified;
    MI_Boolean Borrowed;
} MIP_ELEMENT, *PMIP_ELEMENT;

typedef struct _MIP_INSTANCE
{
    MI_Instance Public;
    PMIP_CLASSDECL ClassDecl;
    BOOLEAN Dynamic;
    MI_Uint32 Capacity;
    PMIP_ELEMENT Elements;
} MIP_INSTANCE, *PMIP_INSTANCE;

typedef struct _MIP_CLASS
{
    MI_Class Public;
    PMIP_CLASSDECL ClassDecl;
} MIP_CLASS, *PMIP_CLASS;

typedef struct _MIP_APPLICATION
{
    LONG RefCount;
    LONG Closed;
    PWSTR ApplicationId;
    CRITICAL_SECTION Lock;
    LIST_ENTRY Sessions;
} MIP_APPLICATION, *PMIP_APPLICATION;

typedef struct _MIP_SESSION
{
    LONG RefCount;
    LONG Closed;
    PMIP_APPLICATION Application;
    LIST_ENTRY Link;
    PWSTR Destination;
    BOOLEAN Remote;
    CRITICAL_SECTION Lock;
    LIST_ENTRY Operations;
    ULONG OperationCount;
    HANDLE IdleEvent;
    MI_SessionCallbacks Callbacks;
} MIP_SESSION, *PMIP_SESSION;

typedef struct _MIP_OPERATION
{
    LONG RefCount;
    PMIP_SESSION Session;
    LIST_ENTRY Link;
    MIP_OPERATION_TYPE Type;
    MIP_RESULT_KIND Kind;
    MI_Uint32 Flags;
    BOOLEAN Async;
    MI_OperationCallbacks Callbacks;
    MI_Operation Handle;
    DWORD ThreadId;
    CRITICAL_SECTION Lock;
    HANDLE ReadyEvent;
    HANDLE ConsumedEvent;
    HANDLE DoneEvent;
    LONG Cancelled;
    LONG Closed;
    BOOLEAN SlotFull;
    BOOLEAN FinalPosted;
    BOOLEAN FinalTaken;
    BOOLEAN HandedOut;
    BOOLEAN Finished;
    MI_Result FinalResult;

    /* Result currently handed to the consumer */
    MI_Instance *SlotInstance;
    MI_Class *SlotClass;
    PWSTR SlotBookmark;
    PWSTR SlotMachineId;
    MI_Boolean SlotMore;
    MI_Result SlotResult;
    PWSTR SlotErrorMessage;
    MI_Instance *SlotErrorDetails;

    /* Parameters */
    PWSTR Namespace;
    PWSTR ClassName;
    PWSTR MethodName;
    PWSTR Dialect;
    PWSTR Expression;
    PWSTR AssocClass;
    PWSTR ResultClass;
    PWSTR Role;
    PWSTR ResultRole;
    MI_Boolean KeysOnly;
    MI_Instance *Inbound;
    MI_Instance *InboundParameters;
} MIP_OPERATION, *PMIP_OPERATION;

FORCEINLINE
VOID
MipListInit(
    _Out_ PLIST_ENTRY Head)
{
    Head->Flink = Head;
    Head->Blink = Head;
}

FORCEINLINE
VOID
MipListInsertTail(
    _Inout_ PLIST_ENTRY Head,
    _Out_ PLIST_ENTRY Entry)
{
    Entry->Flink = Head;
    Entry->Blink = Head->Blink;
    Head->Blink->Flink = Entry;
    Head->Blink = Entry;
}

FORCEINLINE
VOID
MipListRemove(
    _Inout_ PLIST_ENTRY Entry)
{
    Entry->Blink->Flink = Entry->Flink;
    Entry->Flink->Blink = Entry->Blink;
    Entry->Flink = Entry;
    Entry->Blink = Entry;
}

/* Function tables */
extern const MI_ApplicationFT MipApplicationFT;
extern const MI_SessionFT MipSessionFT;
extern const MI_SessionFT MipClientSessionFT;
extern const MI_OperationFT MipOperationFT;
extern const MI_InstanceFT MipInstanceFT;
extern const MI_ClassFT MipClassFT;
extern const MI_QualifierSetFT MipQualifierSetFT;
extern const MI_ParameterSetFT MipParameterSetFT;
extern const MI_HostedProviderFT MipHostedProviderFT;
extern const MI_SerializerFT MipSerializerFT;
extern const MI_DeserializerFT MipDeserializerFT;
extern const MI_DestinationOptionsFT MipDestinationOptionsFT;
extern const MI_OperationOptionsFT MipOperationOptionsFT;
extern const MI_SubscriptionDeliveryOptionsFT MipSubscriptionOptionsFT;
extern const MI_UtilitiesFT MipUtilitiesFT;

extern HINSTANCE MipModule;

/* main.c */
PVOID MipAlloc(_In_ SIZE_T Size);
PVOID MipReAlloc(_In_opt_ PVOID Block, _In_ SIZE_T Size);
VOID MipFree(_In_opt_ PVOID Block);
PWSTR MipStrDup(_In_opt_z_ PCWSTR String);
VOID MipApplicationRelease(_In_ PMIP_APPLICATION Application);
PMIP_APPLICATION MipApplicationFromHandle(_In_opt_ const MI_Application *Handle);

/* value.c */
MI_Uint32 MipTypeSize(_In_ MI_Type Type);
BOOLEAN MipIsArrayType(_In_ MI_Type Type);
MI_Result MipValueCopy(_Out_ MI_Value *Target, _In_ const MI_Value *Source, _In_ MI_Type Type);
VOID MipValueFree(_Inout_ MI_Value *Value, _In_ MI_Type Type);
MI_Uint32 MipFeatureCode(_In_z_ PCWSTR Name);
BOOLEAN MipIsLegalName(_In_z_ PCWSTR Name);

/* decl.c */
PMIP_CLASSDECL MipDeclCreate(_In_z_ PCWSTR ClassName, _In_ MI_Uint32 Flags);
PMIP_CLASSDECL MipDeclClone(_In_ const MI_ClassDecl *Source);
VOID MipDeclAddRef(_In_ PMIP_CLASSDECL Decl);
VOID MipDeclRelease(_In_opt_ PMIP_CLASSDECL Decl);
MI_Result MipDeclAddProperty(_Inout_ PMIP_CLASSDECL Decl, _In_z_ PCWSTR Name, _In_ MI_Type Type, _In_ MI_Uint32 Flags, _Out_opt_ MI_PropertyDecl **Property);
MI_Result MipDeclSetSuperClass(_Inout_ PMIP_CLASSDECL Decl, _In_opt_z_ PCWSTR SuperClass, _In_opt_ PMIP_CLASSDECL Parent);
MI_Qualifier **MipQualifiersCopy(_In_reads_opt_(Count) MI_Qualifier MI_CONST *MI_CONST *Source, _In_ MI_Uint32 Count);
VOID MipQualifiersFree(_In_reads_opt_(Count) MI_Qualifier MI_CONST *MI_CONST *Qualifiers, _In_ MI_Uint32 Count);
MI_Result MipQualifierAppend(_Inout_ MI_Qualifier ***Qualifiers, _Inout_ MI_Uint32 *Count, _In_z_ PCWSTR Name, _In_ MI_Type Type, _In_ MI_Uint32 Flavor, _In_ const MI_Value *Value);
MI_Uint32 MipDeclFindProperty(_In_ const MI_ClassDecl *Decl, _In_z_ PCWSTR Name);
MI_Result MipDeclAddMethod(_Inout_ PMIP_CLASSDECL Decl, _In_z_ PCWSTR Name, _Outptr_ MI_MethodDecl **Method);
MI_Result MipMethodAddParameter(_Inout_ MI_MethodDecl *Method, _In_z_ PCWSTR Name, _In_ MI_Type Type, _In_ MI_Uint32 Flags, _Outptr_opt_ MI_ParameterDecl **Parameter);

/* instance.c */
MI_Result MipInstanceCreate(_In_ PMIP_CLASSDECL Decl, _In_ BOOLEAN Dynamic, _In_opt_z_ PCWSTR Namespace, _In_opt_z_ PCWSTR ServerName, _Outptr_ MI_Instance **Instance);
MI_Result MipInstanceCreateDynamic(_In_z_ PCWSTR ClassName, _Outptr_ MI_Instance **Instance);
MI_Result MipInstanceDelete(_In_opt_ MI_Instance *Instance);

/* class.c */
MI_Result MipClassCreate(_In_ PMIP_CLASSDECL Decl, _In_opt_z_ PCWSTR Namespace, _In_opt_z_ PCWSTR ServerName, _Outptr_ MI_Class **Class);
MI_Result MipClassDelete(_In_opt_ MI_Class *Class);

/* error.c */
MI_Result MipResultFromHresult(_In_ HRESULT Status);
MI_Result MI_CALL MipCimErrorFromErrorCode(_In_ MI_Uint32 Error, _In_opt_z_ const MI_Char *ErrorType, _In_opt_z_ const MI_Char *ErrorMessage, _Outptr_ MI_Instance **CimError);
MI_ErrorCategory MI_CALL MipMapErrorToCategory(_In_opt_z_ MI_Char *ErrorType, _In_ MI_Uint32 Error);
VOID MipErrorCleanup(VOID);

/* options.c */
MI_Result MI_CALL MipDestinationOptionsCreate(_In_ MI_Application *Application, _Out_ MI_DestinationOptions *Options);
MI_Result MI_CALL MipOperationOptionsCreate(_In_ MI_Application *Application, _In_ MI_Boolean MustUnderstand, _Out_ MI_OperationOptions *Options);
MI_Result MI_CALL MipSubscriptionOptionsCreate(_In_ MI_Application *Application, _In_ MI_SubscriptionDeliveryType DeliveryType, _Out_ MI_SubscriptionDeliveryOptions *Options);

/* serial.c */
MI_Result MI_CALL MipSerializerCreate(_In_ MI_Application *Application, _In_ MI_Uint32 Flags, _In_ MI_Char *Format, _Out_ MI_Serializer *Serializer);
MI_Result MI_CALL MipDeserializerCreate(_In_ MI_Application *Application, _In_ MI_Uint32 Flags, _In_ MI_Char *Format, _Out_ MI_Deserializer *Deserializer);

/* session.c */
MI_Result MI_CALL MipApplicationNewSession(_In_ MI_Application *Application, _In_opt_z_ const MI_Char *Protocol, _In_opt_z_ const MI_Char *Destination, _In_opt_ MI_DestinationOptions *Options, _In_opt_ MI_SessionCallbacks *Callbacks, _Outptr_opt_result_maybenull_ MI_Instance **ExtendedError, _Out_ MI_Session *Session);
PMIP_SESSION MipSessionFromHandle(_In_opt_ const MI_Session *Handle);
VOID MipSessionRelease(_In_ PMIP_SESSION Session);
VOID MipSessionCancelAll(_In_ PMIP_SESSION Session);

/* operation.c */
VOID MipOperationSetupFailure(_In_ MIP_RESULT_KIND Kind, _In_ MI_Result Result, _In_opt_ MI_OperationCallbacks *Callbacks, _In_opt_ const MI_Session *Session, _Out_ MI_Operation *Operation);
PMIP_OPERATION MipOperationCreate(_In_ PMIP_SESSION Session, _In_ MIP_OPERATION_TYPE Type, _In_ MI_Uint32 Flags, _In_opt_ MI_OperationCallbacks *Callbacks);
VOID MipOperationStart(_Inout_ PMIP_OPERATION Operation, _Out_ MI_Operation *Handle);
VOID MipOperationRelease(_In_ PMIP_OPERATION Operation);
BOOLEAN MipOperationIsCancelled(_In_ PMIP_OPERATION Operation);
VOID MipOperationPost(_Inout_ PMIP_OPERATION Operation, _In_opt_ MI_Instance *Instance, _In_opt_ MI_Class *Class, _In_opt_z_ PCWSTR Bookmark, _In_ MI_Boolean More, _In_ MI_Result Result, _In_opt_ MI_Instance *ErrorDetails);
VOID MipOperationPostHresult(_Inout_ PMIP_OPERATION Operation, _In_ HRESULT Status);

/* wmi.c */
VOID MipWmiExecute(_Inout_ PMIP_OPERATION Operation);
