/*
 * PROJECT:     ReactOS Management Infrastructure API
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Module entry, application object and client function table
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/* INCLUDES *******************************************************************/

#include "precomp.h"

WINE_DEFAULT_DEBUG_CHANNEL(mi);

/* GLOBALS ********************************************************************/

HINSTANCE MipModule;

/* FUNCTIONS ******************************************************************/

PVOID
MipAlloc(
    _In_ SIZE_T Size)
{
    return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Size ? Size : 1);
}

PVOID
MipReAlloc(
    _In_opt_ PVOID Block,
    _In_ SIZE_T Size)
{
    if (!Block)
        return MipAlloc(Size);

    return HeapReAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Block, Size ? Size : 1);
}

VOID
MipFree(
    _In_opt_ PVOID Block)
{
    if (Block)
        HeapFree(GetProcessHeap(), 0, Block);
}

PWSTR
MipStrDup(
    _In_opt_z_ PCWSTR String)
{
    PWSTR Copy;
    SIZE_T Size;

    if (!String)
        return NULL;

    Size = (wcslen(String) + 1) * sizeof(WCHAR);
    Copy = MipAlloc(Size);
    if (Copy)
        CopyMemory(Copy, String, Size);
    return Copy;
}

PMIP_APPLICATION
MipApplicationFromHandle(
    _In_opt_ const MI_Application *Handle)
{
    PMIP_APPLICATION Application;

    if (!Handle || Handle->reserved1 != MIP_HANDLE_TAG || !Handle->reserved2 || Handle->ft != &MipApplicationFT)
        return NULL;

    Application = (PMIP_APPLICATION)Handle->reserved2;
    return Application->Closed ? NULL : Application;
}

VOID
MipApplicationRelease(
    _In_ PMIP_APPLICATION Application)
{
    if (InterlockedDecrement(&Application->RefCount))
        return;

    DeleteCriticalSection(&Application->Lock);
    MipFree(Application->ApplicationId);
    MipFree(Application);
}

static
MI_Result
MI_CALL
MipApplicationClose(
    _Inout_ MI_Application *Handle)
{
    PMIP_APPLICATION Application;
    PLIST_ENTRY Entry;

    if (!Handle)
        return MI_RESULT_INVALID_PARAMETER;

    /* A handle left by a failed initialization only needs clearing */
    if (!Handle->reserved2)
    {
        ZeroMemory(Handle, sizeof(*Handle));
        return MI_RESULT_OK;
    }

    Application = MipApplicationFromHandle(Handle);
    if (!Application || InterlockedExchange(&Application->Closed, 1))
        return MI_RESULT_INVALID_PARAMETER;

    EnterCriticalSection(&Application->Lock);
    for (Entry = Application->Sessions.Flink; Entry != &Application->Sessions; Entry = Entry->Flink)
        MipSessionCancelAll(CONTAINING_RECORD(Entry, MIP_SESSION, Link));
    LeaveCriticalSection(&Application->Lock);

    ZeroMemory(Handle, sizeof(*Handle));
    MipApplicationRelease(Application);
    return MI_RESULT_OK;
}

static
MI_Result
MI_CALL
MipApplicationNewHostedProvider(
    _In_ MI_Application *Handle,
    _In_z_ const MI_Char *NamespaceName,
    _In_z_ const MI_Char *ProviderName,
    _In_ MI_MainFunction MiMain,
    _Outptr_opt_result_maybenull_ MI_Instance **ExtendedError,
    _Out_ MI_HostedProvider *Provider)
{
    if (ExtendedError)
        *ExtendedError = NULL;

    if (!MipApplicationFromHandle(Handle) || !NamespaceName || !ProviderName || !MiMain || !Provider)
        return MI_RESULT_INVALID_PARAMETER;

    ZeroMemory(Provider, sizeof(*Provider));
    FIXME("Hosted provider %S in %S is not supported\n", ProviderName, NamespaceName);
    return MI_RESULT_NOT_SUPPORTED;
}

static
MI_Result
MI_CALL
MipApplicationNewInstance(
    _In_ MI_Application *Handle,
    _In_z_ const MI_Char *ClassName,
    _In_opt_ const MI_ClassDecl *ClassRtti,
    _Outptr_ MI_Instance **Instance)
{
    PMIP_CLASSDECL Decl;
    MI_Result Result;

    if (!MipApplicationFromHandle(Handle) || !ClassName || !Instance)
        return MI_RESULT_INVALID_PARAMETER;

    *Instance = NULL;

    if (!ClassRtti)
    {
        if (!MipIsLegalName(ClassName))
            return MI_RESULT_INVALID_PARAMETER;
        return MipInstanceCreateDynamic(ClassName, Instance);
    }

    Decl = MipDeclClone(ClassRtti);
    if (!Decl)
        return MI_RESULT_SERVER_LIMITS_EXCEEDED;

    Result = MipInstanceCreate(Decl, FALSE, NULL, NULL, Instance);
    MipDeclRelease(Decl);
    return Result;
}

static
MI_Result
MI_CALL
MipApplicationNewInstanceFromClass(
    _In_ MI_Application *Handle,
    _In_z_ const MI_Char *ClassName,
    _In_opt_ const MI_Class *ClassObject,
    _Outptr_ MI_Instance **Instance)
{
    PMIP_CLASSDECL Decl;
    MI_Result Result;

    if (!MipApplicationFromHandle(Handle) || !ClassName || !Instance)
        return MI_RESULT_INVALID_PARAMETER;

    *Instance = NULL;

    if (!ClassObject)
    {
        if (!MipIsLegalName(ClassName))
            return MI_RESULT_INVALID_PARAMETER;
        return MipInstanceCreateDynamic(ClassName, Instance);
    }

    if (!ClassObject->classDecl)
        return MI_RESULT_INVALID_PARAMETER;

    if (ClassObject->ft == &MipClassFT)
    {
        Decl = ((PMIP_CLASS)ClassObject)->ClassDecl;
        MipDeclAddRef(Decl);
    }
    else
    {
        Decl = MipDeclClone(ClassObject->classDecl);
        if (!Decl)
            return MI_RESULT_SERVER_LIMITS_EXCEEDED;
    }

    Result = MipInstanceCreate(Decl, FALSE, ClassObject->namespaceName, ClassObject->serverName, Instance);
    MipDeclRelease(Decl);
    return Result;
}

static
MI_Result
MI_CALL
MipApplicationNewClass(
    _In_ MI_Application *Handle,
    _In_ const MI_ClassDecl *ClassDecl,
    _In_opt_z_ const MI_Char *NamespaceName,
    _In_opt_z_ const MI_Char *ServerName,
    _Outptr_ MI_Class **ClassObject)
{
    PMIP_CLASSDECL Decl;
    MI_Result Result;

    if (!MipApplicationFromHandle(Handle) || !ClassDecl || !ClassObject)
        return MI_RESULT_INVALID_PARAMETER;

    *ClassObject = NULL;

    Decl = MipDeclClone(ClassDecl);
    if (!Decl)
        return MI_RESULT_SERVER_LIMITS_EXCEEDED;

    Result = MipClassCreate(Decl, NamespaceName, ServerName, ClassObject);
    MipDeclRelease(Decl);
    return Result;
}

static
MI_Result
MI_CALL
MipApplicationNewDestinationOptions(
    _In_ MI_Application *Handle,
    _Out_ MI_DestinationOptions *Options)
{
    return MipDestinationOptionsCreate(Handle, Options);
}

static
MI_Result
MI_CALL
MipApplicationNewOperationOptions(
    _In_ MI_Application *Handle,
    _In_ MI_Boolean MustUnderstand,
    _Out_ MI_OperationOptions *Options)
{
    return MipOperationOptionsCreate(Handle, MustUnderstand, Options);
}

static
MI_Result
MI_CALL
MipApplicationNewSubscriptionOptions(
    _In_ MI_Application *Handle,
    _In_ MI_SubscriptionDeliveryType DeliveryType,
    _Out_ MI_SubscriptionDeliveryOptions *Options)
{
    return MipSubscriptionOptionsCreate(Handle, DeliveryType, Options);
}

const MI_ApplicationFT MipApplicationFT =
{
    MipApplicationClose,
    MipApplicationNewSession,
    MipApplicationNewHostedProvider,
    MipApplicationNewInstance,
    MipApplicationNewDestinationOptions,
    MipApplicationNewOperationOptions,
    MipApplicationNewSubscriptionOptions,
    MipSerializerCreate,
    MipDeserializerCreate,
    MipApplicationNewInstanceFromClass,
    MipApplicationNewClass
};

/* Handed out when initialization fails, it can only be closed */
static const MI_ApplicationFT MipApplicationFailedFT =
{
    MipApplicationClose
};

MI_Result
MI_MAIN_CALL
MI_Application_InitializeV1(
    _In_ MI_Uint32 Flags,
    _In_opt_z_ const MI_Char *ApplicationId,
    _Outptr_opt_result_maybenull_ MI_Instance **ExtendedError,
    _Out_ MI_Application *Handle)
{
    PMIP_APPLICATION Application;

    if (ExtendedError)
        *ExtendedError = NULL;

    if (!Handle)
        return MI_RESULT_INVALID_PARAMETER;

    ZeroMemory(Handle, sizeof(*Handle));

    if (Flags)
    {
        Handle->ft = &MipApplicationFailedFT;
        return MI_RESULT_INVALID_PARAMETER;
    }

    Application = MipAlloc(sizeof(*Application));
    if (!Application)
    {
        Handle->ft = &MipApplicationFailedFT;
        return MI_RESULT_FAILED;
    }

    Application->RefCount = 1;
    InitializeCriticalSection(&Application->Lock);
    MipListInit(&Application->Sessions);

    if (ApplicationId)
    {
        Application->ApplicationId = MipStrDup(ApplicationId);
        if (!Application->ApplicationId)
        {
            MipApplicationRelease(Application);
            Handle->ft = &MipApplicationFailedFT;
            return MI_RESULT_FAILED;
        }
    }

    Handle->reserved1 = MIP_HANDLE_TAG;
    Handle->reserved2 = (ptrdiff_t)Application;
    Handle->ft = &MipApplicationFT;
    return MI_RESULT_OK;
}

static const MI_ClientFT_V1 MipClientFT =
{
    &MipApplicationFT,
    &MipClientSessionFT,
    &MipOperationFT,
    &MipHostedProviderFT,
    &MipSerializerFT,
    &MipDeserializerFT,
    &MipSubscriptionOptionsFT,
    &MipDestinationOptionsFT,
    &MipOperationOptionsFT,
    &MipUtilitiesFT
};

const MI_ClientFT_V1 *mi_clientFT_V1 = &MipClientFT;

BOOL
WINAPI
DllMain(
    _In_ HINSTANCE Instance,
    _In_ DWORD Reason,
    _In_opt_ LPVOID Reserved)
{
    switch (Reason)
    {
        case DLL_PROCESS_ATTACH:
            MipModule = Instance;
            DisableThreadLibraryCalls(Instance);
            break;

        case DLL_PROCESS_DETACH:
            if (!Reserved)
                MipErrorCleanup();
            break;
    }

    return TRUE;
}
