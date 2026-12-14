/*
 * PROJECT:     ReactOS Management Infrastructure API
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Session objects and operation dispatch
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/* INCLUDES *******************************************************************/

#include "precomp.h"

WINE_DEFAULT_DEBUG_CHANNEL(mi);

/* GLOBALS ********************************************************************/

static const WCHAR MipSettingsKey[] = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Management Infrastructure";
static const WCHAR MipProtocolDcom[] = L"WMIDCOM";
static const WCHAR MipProtocolWinRm[] = L"WINRM";
static const WCHAR MipDefaultNamespace[] = L"root/cimv2";

typedef struct _MIP_CLOSE_WORK
{
    PMIP_SESSION Session;
    PVOID Context;
    void (MI_CALL *Callback)(void *Context);
} MIP_CLOSE_WORK, *PMIP_CLOSE_WORK;

/* FUNCTIONS ******************************************************************/

PMIP_SESSION
MipSessionFromHandle(
    _In_opt_ const MI_Session *Handle)
{
    PMIP_SESSION Session;

    if (!Handle || Handle->reserved1 != MIP_HANDLE_TAG || !Handle->reserved2 || Handle->ft != &MipSessionFT)
        return NULL;

    Session = (PMIP_SESSION)Handle->reserved2;
    return Session->Closed ? NULL : Session;
}

VOID
MipSessionRelease(
    _In_ PMIP_SESSION Session)
{
    PMIP_APPLICATION Application;

    if (InterlockedDecrement(&Session->RefCount))
        return;

    Application = Session->Application;
    EnterCriticalSection(&Application->Lock);
    MipListRemove(&Session->Link);
    LeaveCriticalSection(&Application->Lock);

    if (Session->IdleEvent)
        CloseHandle(Session->IdleEvent);
    DeleteCriticalSection(&Session->Lock);
    MipFree(Session->Destination);
    MipFree(Session);
    MipApplicationRelease(Application);
}

VOID
MipSessionCancelAll(
    _In_ PMIP_SESSION Session)
{
    PLIST_ENTRY Entry;

    EnterCriticalSection(&Session->Lock);
    for (Entry = Session->Operations.Flink; Entry != &Session->Operations; Entry = Entry->Flink)
        InterlockedExchange(&CONTAINING_RECORD(Entry, MIP_OPERATION, Link)->Cancelled, 1);
    LeaveCriticalSection(&Session->Lock);
}

static
BOOLEAN
MipIsLocalDestination(
    _In_opt_z_ PCWSTR Destination)
{
    WCHAR Name[MAX_COMPUTERNAME_LENGTH + 256];
    DWORD Size;

    if (!Destination || !*Destination)
        return TRUE;

    if (!_wcsicmp(Destination, L".") || !_wcsicmp(Destination, L"localhost") ||
        !_wcsicmp(Destination, L"127.0.0.1") || !_wcsicmp(Destination, L"::1"))
    {
        return TRUE;
    }

    Size = ARRAYSIZE(Name);
    if (GetComputerNameExW(ComputerNameNetBIOS, Name, &Size) && !_wcsicmp(Destination, Name))
        return TRUE;

    Size = ARRAYSIZE(Name);
    if (GetComputerNameExW(ComputerNameDnsHostname, Name, &Size) && !_wcsicmp(Destination, Name))
        return TRUE;

    Size = ARRAYSIZE(Name);
    if (GetComputerNameExW(ComputerNameDnsFullyQualified, Name, &Size) && !_wcsicmp(Destination, Name))
        return TRUE;

    return FALSE;
}

static
VOID
MipDefaultProtocol(
    _In_ BOOLEAN Local,
    _Out_writes_(Count) PWSTR Protocol,
    _In_ DWORD Count)
{
    DWORD Size = Count * sizeof(WCHAR);

    if (RegGetValueW(HKEY_LOCAL_MACHINE, MipSettingsKey,
                     Local ? L"DefaultLocalProtocol" : L"DefaultRemoteProtocol",
                     RRF_RT_REG_SZ, NULL, Protocol, &Size) == ERROR_SUCCESS && *Protocol)
    {
        return;
    }

    StringCchCopyW(Protocol, Count, Local ? MipProtocolDcom : MipProtocolWinRm);
}

MI_Result
MI_CALL
MipApplicationNewSession(
    _In_ MI_Application *ApplicationHandle,
    _In_opt_z_ const MI_Char *Protocol,
    _In_opt_z_ const MI_Char *Destination,
    _In_opt_ MI_DestinationOptions *Options,
    _In_opt_ MI_SessionCallbacks *Callbacks,
    _Outptr_opt_result_maybenull_ MI_Instance **ExtendedError,
    _Out_ MI_Session *Handle)
{
    PMIP_APPLICATION Application;
    PMIP_SESSION Session;
    WCHAR Resolved[64];
    BOOLEAN Local;

    if (ExtendedError)
        *ExtendedError = NULL;

    Application = MipApplicationFromHandle(ApplicationHandle);
    if (!Application || !Handle)
        return MI_RESULT_INVALID_PARAMETER;

    ZeroMemory(Handle, sizeof(*Handle));

    Local = MipIsLocalDestination(Destination);
    if (!Protocol)
    {
        MipDefaultProtocol(Local, Resolved, ARRAYSIZE(Resolved));
        Protocol = Resolved;
    }

    /* Both protocols are served by the in process WMI provider */
    if (_wcsicmp(Protocol, MipProtocolDcom) && _wcsicmp(Protocol, MipProtocolWinRm))
    {
        WARN("Protocol %S has no handler\n", Protocol);
        return MI_RESULT_NOT_FOUND;
    }

    Session = MipAlloc(sizeof(*Session));
    if (!Session)
        return MI_RESULT_SERVER_LIMITS_EXCEEDED;

    Session->RefCount = 1;
    Session->Remote = !Local;
    Session->IdleEvent = CreateEventW(NULL, TRUE, TRUE, NULL);
    InitializeCriticalSection(&Session->Lock);
    MipListInit(&Session->Operations);
    MipListInit(&Session->Link);

    if (Callbacks)
        Session->Callbacks = *Callbacks;

    if (Destination && *Destination)
        Session->Destination = MipStrDup(Destination);

    if (!Session->IdleEvent || (Destination && *Destination && !Session->Destination))
    {
        if (Session->IdleEvent)
            CloseHandle(Session->IdleEvent);
        DeleteCriticalSection(&Session->Lock);
        MipFree(Session->Destination);
        MipFree(Session);
        return MI_RESULT_SERVER_LIMITS_EXCEEDED;
    }

    InterlockedIncrement(&Application->RefCount);
    Session->Application = Application;

    EnterCriticalSection(&Application->Lock);
    MipListInsertTail(&Application->Sessions, &Session->Link);
    LeaveCriticalSection(&Application->Lock);

    Handle->reserved1 = MIP_HANDLE_TAG;
    Handle->reserved2 = (ptrdiff_t)Session;
    Handle->ft = &MipSessionFT;
    return MI_RESULT_OK;
}

static
DWORD
WINAPI
MipSessionCloseWorker(
    _In_ LPVOID Context)
{
    PMIP_CLOSE_WORK Work = Context;

    WaitForSingleObject(Work->Session->IdleEvent, INFINITE);
    Work->Callback(Work->Context);
    MipSessionRelease(Work->Session);
    MipFree(Work);
    return 0;
}

static
MI_Result
MI_CALL
MipSessionClose(
    _Inout_ MI_Session *Handle,
    _In_opt_ void *CompletionContext,
    _In_opt_ void (MI_CALL *CompletionCallback)(void *CompletionContext))
{
    PMIP_SESSION Session = MipSessionFromHandle(Handle);
    PMIP_CLOSE_WORK Work;

    if (!Session || InterlockedExchange(&Session->Closed, 1))
        return MI_RESULT_INVALID_PARAMETER;

    MipSessionCancelAll(Session);
    ZeroMemory(Handle, sizeof(*Handle));

    if (CompletionCallback)
    {
        Work = MipAlloc(sizeof(*Work));
        if (Work)
        {
            Work->Session = Session;
            Work->Context = CompletionContext;
            Work->Callback = CompletionCallback;
            if (QueueUserWorkItem(MipSessionCloseWorker, Work, WT_EXECUTELONGFUNCTION))
                return MI_RESULT_OK;
            MipFree(Work);
        }
    }

    /* Every operation must be closed before the session goes away */
    WaitForSingleObject(Session->IdleEvent, INFINITE);
    if (CompletionCallback)
        CompletionCallback(CompletionContext);
    MipSessionRelease(Session);
    return MI_RESULT_OK;
}

static
MI_Result
MI_CALL
MipSessionGetApplication(
    _In_ MI_Session *Handle,
    _Out_ MI_Application *Application)
{
    PMIP_SESSION Session;

    if (!Application)
        return MI_RESULT_INVALID_PARAMETER;

    ZeroMemory(Application, sizeof(*Application));

    Session = MipSessionFromHandle(Handle);
    if (!Session || Session->Application->Closed)
        return MI_RESULT_INVALID_PARAMETER;

    Application->reserved1 = MIP_HANDLE_TAG;
    Application->reserved2 = (ptrdiff_t)Session->Application;
    Application->ft = &MipApplicationFT;
    return MI_RESULT_OK;
}

static
MIP_RESULT_KIND
MipKindOfType(
    _In_ MIP_OPERATION_TYPE Type)
{
    if (Type == MipOpGetClass || Type == MipOpEnumerateClasses)
        return MipResultClass;
    if (Type == MipOpSubscribe)
        return MipResultIndication;
    return MipResultInstance;
}

/* Common front half of every session operation */
static
PMIP_OPERATION
MipSessionBegin(
    _In_ MI_Session *Handle,
    _In_ MIP_OPERATION_TYPE Type,
    _In_ MI_Uint32 Flags,
    _In_opt_z_ const MI_Char *Namespace,
    _In_ BOOLEAN ArgumentsValid,
    _In_opt_ MI_OperationCallbacks *Callbacks,
    _Out_ MI_Operation *Operation)
{
    PMIP_SESSION Session = MipSessionFromHandle(Handle);
    PMIP_OPERATION NewOperation;
    PWSTR Walk;

    if (!Session || !ArgumentsValid)
    {
        MipOperationSetupFailure(MipKindOfType(Type), MI_RESULT_INVALID_PARAMETER, Callbacks, Handle, Operation);
        return NULL;
    }

    NewOperation = MipOperationCreate(Session, Type, Flags, Callbacks);
    if (!NewOperation)
    {
        MipOperationSetupFailure(MipKindOfType(Type), MI_RESULT_SERVER_LIMITS_EXCEEDED, Callbacks, Handle, Operation);
        return NULL;
    }

    NewOperation->Namespace = MipStrDup((Namespace && *Namespace) ? Namespace : MipDefaultNamespace);
    if (!NewOperation->Namespace)
    {
        MipOperationRelease(NewOperation);
        MipOperationSetupFailure(MipKindOfType(Type), MI_RESULT_SERVER_LIMITS_EXCEEDED, Callbacks, Handle, Operation);
        return NULL;
    }

    for (Walk = NewOperation->Namespace; *Walk; Walk++)
    {
        if (*Walk == L'\\')
            *Walk = L'/';
    }

    return NewOperation;
}

static
BOOLEAN
MipCopyString(
    _Out_ PWSTR *Target,
    _In_opt_z_ PCWSTR Source)
{
    *Target = NULL;
    if (!Source)
        return TRUE;

    *Target = MipStrDup(Source);
    return *Target != NULL;
}

static
BOOLEAN
MipCopyInstance(
    _Out_ MI_Instance **Target,
    _In_opt_ const MI_Instance *Source)
{
    *Target = NULL;
    if (!Source)
        return TRUE;

    if (!Source->ft || !Source->ft->Clone)
        return FALSE;

    return Source->ft->Clone(Source, Target) == MI_RESULT_OK;
}

/* Back half, either starts the worker or turns the operation into a failure */
static
VOID
MipSessionFinish(
    _In_ MI_Session *SessionHandle,
    _Inout_ PMIP_OPERATION NewOperation,
    _In_ BOOLEAN Copied,
    _In_opt_ MI_OperationCallbacks *Callbacks,
    _Out_ MI_Operation *Operation)
{
    MIP_RESULT_KIND Kind;

    if (!Copied)
    {
        Kind = NewOperation->Kind;
        MipOperationRelease(NewOperation);
        MipOperationSetupFailure(Kind, MI_RESULT_SERVER_LIMITS_EXCEEDED, Callbacks, SessionHandle, Operation);
        return;
    }

    MipOperationStart(NewOperation, Operation);
}

static
VOID
MipSessionInstanceOperation(
    _In_ MIP_OPERATION_TYPE Type,
    _In_ MI_Session *Handle,
    _In_ MI_Uint32 Flags,
    _In_opt_z_ const MI_Char *Namespace,
    _In_opt_ const MI_Instance *Inbound,
    _In_opt_ MI_OperationCallbacks *Callbacks,
    _Out_ MI_Operation *Operation)
{
    PMIP_OPERATION NewOperation;

    if (!Operation)
        return;

    NewOperation = MipSessionBegin(Handle, Type, Flags, Namespace, Inbound != NULL, Callbacks, Operation);
    if (!NewOperation)
        return;

    MipSessionFinish(Handle, NewOperation, MipCopyInstance(&NewOperation->Inbound, Inbound), Callbacks, Operation);
}

static
VOID
MI_CALL
MipSessionGetInstance(
    _In_ MI_Session *Handle,
    _In_ MI_Uint32 Flags,
    _In_opt_ MI_OperationOptions *Options,
    _In_opt_z_ const MI_Char *Namespace,
    _In_ const MI_Instance *Inbound,
    _In_opt_ MI_OperationCallbacks *Callbacks,
    _Out_ MI_Operation *Operation)
{
    MipSessionInstanceOperation(MipOpGetInstance, Handle, Flags, Namespace, Inbound, Callbacks, Operation);
}

static
VOID
MI_CALL
MipSessionModifyInstance(
    _In_ MI_Session *Handle,
    _In_ MI_Uint32 Flags,
    _In_opt_ MI_OperationOptions *Options,
    _In_opt_z_ const MI_Char *Namespace,
    _In_ const MI_Instance *Inbound,
    _In_opt_ MI_OperationCallbacks *Callbacks,
    _Out_ MI_Operation *Operation)
{
    MipSessionInstanceOperation(MipOpModifyInstance, Handle, Flags, Namespace, Inbound, Callbacks, Operation);
}

static
VOID
MI_CALL
MipSessionCreateInstance(
    _In_ MI_Session *Handle,
    _In_ MI_Uint32 Flags,
    _In_opt_ MI_OperationOptions *Options,
    _In_opt_z_ const MI_Char *Namespace,
    _In_ const MI_Instance *Inbound,
    _In_opt_ MI_OperationCallbacks *Callbacks,
    _Out_ MI_Operation *Operation)
{
    MipSessionInstanceOperation(MipOpCreateInstance, Handle, Flags, Namespace, Inbound, Callbacks, Operation);
}

static
VOID
MI_CALL
MipSessionDeleteInstance(
    _In_ MI_Session *Handle,
    _In_ MI_Uint32 Flags,
    _In_opt_ MI_OperationOptions *Options,
    _In_opt_z_ const MI_Char *Namespace,
    _In_ const MI_Instance *Inbound,
    _In_opt_ MI_OperationCallbacks *Callbacks,
    _Out_ MI_Operation *Operation)
{
    MipSessionInstanceOperation(MipOpDeleteInstance, Handle, Flags, Namespace, Inbound, Callbacks, Operation);
}

static
VOID
MI_CALL
MipSessionInvoke(
    _In_ MI_Session *Handle,
    _In_ MI_Uint32 Flags,
    _In_opt_ MI_OperationOptions *Options,
    _In_opt_z_ const MI_Char *Namespace,
    _In_opt_z_ const MI_Char *ClassName,
    _In_z_ const MI_Char *MethodName,
    _In_opt_ const MI_Instance *Inbound,
    _In_opt_ const MI_Instance *Parameters,
    _In_opt_ MI_OperationCallbacks *Callbacks,
    _Out_ MI_Operation *Operation)
{
    PMIP_OPERATION NewOperation;
    BOOLEAN Copied;

    if (!Operation)
        return;

    NewOperation = MipSessionBegin(Handle, MipOpInvoke, Flags, Namespace,
                                   MethodName && (ClassName || Inbound), Callbacks, Operation);
    if (!NewOperation)
        return;

    Copied = MipCopyString(&NewOperation->ClassName, ClassName) &&
             MipCopyString(&NewOperation->MethodName, MethodName) &&
             MipCopyInstance(&NewOperation->Inbound, Inbound) &&
             MipCopyInstance(&NewOperation->InboundParameters, Parameters);

    MipSessionFinish(Handle, NewOperation, Copied, Callbacks, Operation);
}

static
VOID
MI_CALL
MipSessionEnumerateInstances(
    _In_ MI_Session *Handle,
    _In_ MI_Uint32 Flags,
    _In_opt_ MI_OperationOptions *Options,
    _In_opt_z_ const MI_Char *Namespace,
    _In_z_ const MI_Char *ClassName,
    _In_ MI_Boolean KeysOnly,
    _In_opt_ MI_OperationCallbacks *Callbacks,
    _Out_ MI_Operation *Operation)
{
    PMIP_OPERATION NewOperation;

    if (!Operation)
        return;

    NewOperation = MipSessionBegin(Handle, MipOpEnumerateInstances, Flags, Namespace,
                                   ClassName != NULL, Callbacks, Operation);
    if (!NewOperation)
        return;

    NewOperation->KeysOnly = KeysOnly;
    MipSessionFinish(Handle, NewOperation, MipCopyString(&NewOperation->ClassName, ClassName), Callbacks, Operation);
}

static
VOID
MI_CALL
MipSessionQueryInstances(
    _In_ MI_Session *Handle,
    _In_ MI_Uint32 Flags,
    _In_opt_ MI_OperationOptions *Options,
    _In_opt_z_ const MI_Char *Namespace,
    _In_opt_z_ const MI_Char *Dialect,
    _In_z_ const MI_Char *Expression,
    _In_opt_ MI_OperationCallbacks *Callbacks,
    _Out_ MI_Operation *Operation)
{
    PMIP_OPERATION NewOperation;
    BOOLEAN Copied;

    if (!Operation)
        return;

    NewOperation = MipSessionBegin(Handle, MipOpQueryInstances, Flags, Namespace,
                                   Expression != NULL, Callbacks, Operation);
    if (!NewOperation)
        return;

    Copied = MipCopyString(&NewOperation->Dialect, Dialect) &&
             MipCopyString(&NewOperation->Expression, Expression);

    MipSessionFinish(Handle, NewOperation, Copied, Callbacks, Operation);
}

static
VOID
MI_CALL
MipSessionAssociatorInstances(
    _In_ MI_Session *Handle,
    _In_ MI_Uint32 Flags,
    _In_opt_ MI_OperationOptions *Options,
    _In_opt_z_ const MI_Char *Namespace,
    _In_ const MI_Instance *InstanceKeys,
    _In_opt_z_ const MI_Char *AssocClass,
    _In_opt_z_ const MI_Char *ResultClass,
    _In_opt_z_ const MI_Char *Role,
    _In_opt_z_ const MI_Char *ResultRole,
    _In_ MI_Boolean KeysOnly,
    _In_opt_ MI_OperationCallbacks *Callbacks,
    _Out_ MI_Operation *Operation)
{
    PMIP_OPERATION NewOperation;
    BOOLEAN Copied;

    if (!Operation)
        return;

    NewOperation = MipSessionBegin(Handle, MipOpAssociatorInstances, Flags, Namespace,
                                   InstanceKeys != NULL, Callbacks, Operation);
    if (!NewOperation)
        return;

    NewOperation->KeysOnly = KeysOnly;
    Copied = MipCopyInstance(&NewOperation->Inbound, InstanceKeys) &&
             MipCopyString(&NewOperation->AssocClass, AssocClass) &&
             MipCopyString(&NewOperation->ResultClass, ResultClass) &&
             MipCopyString(&NewOperation->Role, Role) &&
             MipCopyString(&NewOperation->ResultRole, ResultRole);

    MipSessionFinish(Handle, NewOperation, Copied, Callbacks, Operation);
}

static
VOID
MI_CALL
MipSessionReferenceInstances(
    _In_ MI_Session *Handle,
    _In_ MI_Uint32 Flags,
    _In_opt_ MI_OperationOptions *Options,
    _In_opt_z_ const MI_Char *Namespace,
    _In_ const MI_Instance *InstanceKeys,
    _In_opt_z_ const MI_Char *ResultClass,
    _In_opt_z_ const MI_Char *Role,
    _In_ MI_Boolean KeysOnly,
    _In_opt_ MI_OperationCallbacks *Callbacks,
    _Out_ MI_Operation *Operation)
{
    PMIP_OPERATION NewOperation;
    BOOLEAN Copied;

    if (!Operation)
        return;

    NewOperation = MipSessionBegin(Handle, MipOpReferenceInstances, Flags, Namespace,
                                   InstanceKeys != NULL, Callbacks, Operation);
    if (!NewOperation)
        return;

    NewOperation->KeysOnly = KeysOnly;
    Copied = MipCopyInstance(&NewOperation->Inbound, InstanceKeys) &&
             MipCopyString(&NewOperation->ResultClass, ResultClass) &&
             MipCopyString(&NewOperation->Role, Role);

    MipSessionFinish(Handle, NewOperation, Copied, Callbacks, Operation);
}

static
VOID
MI_CALL
MipSessionSubscribe(
    _In_ MI_Session *Handle,
    _In_ MI_Uint32 Flags,
    _In_opt_ MI_OperationOptions *Options,
    _In_opt_z_ const MI_Char *Namespace,
    _In_opt_z_ const MI_Char *Dialect,
    _In_z_ const MI_Char *Expression,
    _In_opt_ const MI_SubscriptionDeliveryOptions *DeliveryOptions,
    _In_opt_ MI_OperationCallbacks *Callbacks,
    _Out_ MI_Operation *Operation)
{
    PMIP_OPERATION NewOperation;
    BOOLEAN Copied;

    if (!Operation)
        return;

    NewOperation = MipSessionBegin(Handle, MipOpSubscribe, Flags, Namespace,
                                   Expression != NULL, Callbacks, Operation);
    if (!NewOperation)
        return;

    Copied = MipCopyString(&NewOperation->Dialect, Dialect) &&
             MipCopyString(&NewOperation->Expression, Expression);

    MipSessionFinish(Handle, NewOperation, Copied, Callbacks, Operation);
}

static
VOID
MI_CALL
MipSessionGetClass(
    _In_ MI_Session *Handle,
    _In_ MI_Uint32 Flags,
    _In_opt_ MI_OperationOptions *Options,
    _In_opt_z_ const MI_Char *Namespace,
    _In_z_ const MI_Char *ClassName,
    _In_opt_ MI_OperationCallbacks *Callbacks,
    _Out_ MI_Operation *Operation)
{
    PMIP_OPERATION NewOperation;

    if (!Operation)
        return;

    NewOperation = MipSessionBegin(Handle, MipOpGetClass, Flags, Namespace,
                                   ClassName != NULL, Callbacks, Operation);
    if (!NewOperation)
        return;

    MipSessionFinish(Handle, NewOperation, MipCopyString(&NewOperation->ClassName, ClassName), Callbacks, Operation);
}

static
VOID
MI_CALL
MipSessionEnumerateClasses(
    _In_ MI_Session *Handle,
    _In_ MI_Uint32 Flags,
    _In_opt_ MI_OperationOptions *Options,
    _In_opt_z_ const MI_Char *Namespace,
    _In_opt_z_ const MI_Char *ClassName,
    _In_ MI_Boolean ClassNamesOnly,
    _In_opt_ MI_OperationCallbacks *Callbacks,
    _Out_ MI_Operation *Operation)
{
    PMIP_OPERATION NewOperation;

    if (!Operation)
        return;

    NewOperation = MipSessionBegin(Handle, MipOpEnumerateClasses, Flags, Namespace, TRUE, Callbacks, Operation);
    if (!NewOperation)
        return;

    NewOperation->KeysOnly = ClassNamesOnly;
    MipSessionFinish(Handle, NewOperation, MipCopyString(&NewOperation->ClassName, ClassName), Callbacks, Operation);
}

static
VOID
MI_CALL
MipSessionTestConnection(
    _In_ MI_Session *Handle,
    _In_ MI_Uint32 Flags,
    _In_opt_ MI_OperationCallbacks *Callbacks,
    _Out_ MI_Operation *Operation)
{
    PMIP_OPERATION NewOperation;

    if (!Operation)
        return;

    NewOperation = MipSessionBegin(Handle, MipOpTestConnection, Flags, NULL, TRUE, Callbacks, Operation);
    if (!NewOperation)
        return;

    MipSessionFinish(Handle, NewOperation, TRUE, Callbacks, Operation);
}

const MI_SessionFT MipSessionFT =
{
    MipSessionClose,
    MipSessionGetApplication,
    MipSessionGetInstance,
    MipSessionModifyInstance,
    MipSessionCreateInstance,
    MipSessionDeleteInstance,
    MipSessionInvoke,
    MipSessionEnumerateInstances,
    MipSessionQueryInstances,
    MipSessionAssociatorInstances,
    MipSessionReferenceInstances,
    MipSessionSubscribe,
    MipSessionGetClass,
    MipSessionEnumerateClasses,
    MipSessionTestConnection
};

/* The table published through mi_clientFT_V1 leaves TestConnection empty, as the host does */
const MI_SessionFT MipClientSessionFT =
{
    MipSessionClose,
    MipSessionGetApplication,
    MipSessionGetInstance,
    MipSessionModifyInstance,
    MipSessionCreateInstance,
    MipSessionDeleteInstance,
    MipSessionInvoke,
    MipSessionEnumerateInstances,
    MipSessionQueryInstances,
    MipSessionAssociatorInstances,
    MipSessionReferenceInstances,
    MipSessionSubscribe,
    MipSessionGetClass,
    MipSessionEnumerateClasses,
    NULL
};
