/*
 * PROJECT:     ReactOS Management Infrastructure API
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Operation objects and result delivery
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/* INCLUDES *******************************************************************/

#include "precomp.h"

WINE_DEFAULT_DEBUG_CHANNEL(mi);

#define MIP_WBEM_E_CALL_CANCELLED ((HRESULT)0x80041032)

/* FUNCTIONS ******************************************************************/

static
PMIP_OPERATION
MipOperationFromHandle(
    _In_opt_ const MI_Operation *Handle)
{
    if (!Handle || Handle->reserved1 != MIP_HANDLE_TAG || !Handle->reserved2 || Handle->ft != &MipOperationFT)
        return NULL;

    return (PMIP_OPERATION)Handle->reserved2;
}

static
VOID
MipOperationFreePayload(
    _Inout_ PMIP_OPERATION Operation)
{
    MipInstanceDelete(Operation->SlotInstance);
    MipClassDelete(Operation->SlotClass);
    MipInstanceDelete(Operation->SlotErrorDetails);
    MipFree(Operation->SlotBookmark);
    MipFree(Operation->SlotMachineId);
    MipFree(Operation->SlotErrorMessage);

    Operation->SlotInstance = NULL;
    Operation->SlotClass = NULL;
    Operation->SlotErrorDetails = NULL;
    Operation->SlotBookmark = NULL;
    Operation->SlotMachineId = NULL;
    Operation->SlotErrorMessage = NULL;
}

VOID
MipOperationRelease(
    _In_ PMIP_OPERATION Operation)
{
    PMIP_SESSION Session;

    if (InterlockedDecrement(&Operation->RefCount))
        return;

    Session = Operation->Session;

    EnterCriticalSection(&Session->Lock);
    MipListRemove(&Operation->Link);
    if (!--Session->OperationCount)
        SetEvent(Session->IdleEvent);
    LeaveCriticalSection(&Session->Lock);

    MipOperationFreePayload(Operation);

    if (Operation->Inbound)
        Operation->Inbound->ft->Delete(Operation->Inbound);
    if (Operation->InboundParameters)
        Operation->InboundParameters->ft->Delete(Operation->InboundParameters);

    MipFree(Operation->Namespace);
    MipFree(Operation->ClassName);
    MipFree(Operation->MethodName);
    MipFree(Operation->Dialect);
    MipFree(Operation->Expression);
    MipFree(Operation->AssocClass);
    MipFree(Operation->ResultClass);
    MipFree(Operation->Role);
    MipFree(Operation->ResultRole);

    if (Operation->ReadyEvent)
        CloseHandle(Operation->ReadyEvent);
    if (Operation->ConsumedEvent)
        CloseHandle(Operation->ConsumedEvent);
    if (Operation->DoneEvent)
        CloseHandle(Operation->DoneEvent);

    DeleteCriticalSection(&Operation->Lock);
    MipFree(Operation);
    MipSessionRelease(Session);
}

PMIP_OPERATION
MipOperationCreate(
    _In_ PMIP_SESSION Session,
    _In_ MIP_OPERATION_TYPE Type,
    _In_ MI_Uint32 Flags,
    _In_opt_ MI_OperationCallbacks *Callbacks)
{
    PMIP_OPERATION Operation;

    Operation = MipAlloc(sizeof(*Operation));
    if (!Operation)
        return NULL;

    Operation->RefCount = 1;
    Operation->Session = Session;
    Operation->Type = Type;
    Operation->Flags = Flags;
    InitializeCriticalSection(&Operation->Lock);

    if (Type == MipOpGetClass || Type == MipOpEnumerateClasses)
        Operation->Kind = MipResultClass;
    else if (Type == MipOpSubscribe)
        Operation->Kind = MipResultIndication;
    else
        Operation->Kind = MipResultInstance;

    /* Results go to callbacks only when the matching result callback is present */
    if (Callbacks)
    {
        Operation->Callbacks = *Callbacks;
        if (Operation->Kind == MipResultClass)
            Operation->Async = (Callbacks->classResult != NULL);
        else if (Operation->Kind == MipResultIndication)
            Operation->Async = (Callbacks->indicationResult != NULL);
        else
            Operation->Async = (Callbacks->instanceResult != NULL);
    }

    Operation->ReadyEvent = CreateEventW(NULL, FALSE, FALSE, NULL);
    Operation->ConsumedEvent = CreateEventW(NULL, FALSE, FALSE, NULL);
    Operation->DoneEvent = CreateEventW(NULL, TRUE, FALSE, NULL);

    InterlockedIncrement(&Session->RefCount);
    EnterCriticalSection(&Session->Lock);
    MipListInsertTail(&Session->Operations, &Operation->Link);
    if (!Session->OperationCount++)
        ResetEvent(Session->IdleEvent);
    LeaveCriticalSection(&Session->Lock);

    if (!Operation->ReadyEvent || !Operation->ConsumedEvent || !Operation->DoneEvent)
    {
        MipOperationRelease(Operation);
        return NULL;
    }

    return Operation;
}

BOOLEAN
MipOperationIsCancelled(
    _In_ PMIP_OPERATION Operation)
{
    return Operation->Cancelled || Operation->Closed;
}

static
MI_Result
MI_CALL
MipOperationAcknowledge(
    _In_ MI_Operation *Handle)
{
    PMIP_OPERATION Operation = MipOperationFromHandle(Handle);

    if (!Operation)
        return MI_RESULT_INVALID_PARAMETER;

    SetEvent(Operation->ConsumedEvent);
    return MI_RESULT_OK;
}

static
VOID
MipOperationInvokeCallback(
    _Inout_ PMIP_OPERATION Operation)
{
    MI_Result (MI_CALL *Acknowledge)(MI_Operation *) = NULL;
    MI_OperationCallbacks *Callbacks = &Operation->Callbacks;

    if (Operation->Flags & MI_OPERATIONFLAGS_MANUAL_ACK_RESULTS)
        Acknowledge = MipOperationAcknowledge;

    switch (Operation->Kind)
    {
        case MipResultClass:
            Callbacks->classResult(&Operation->Handle, Callbacks->callbackContext, Operation->SlotClass,
                                   Operation->SlotMore, Operation->SlotResult, Operation->SlotErrorMessage,
                                   Operation->SlotErrorDetails, Acknowledge);
            break;

        case MipResultIndication:
            Callbacks->indicationResult(&Operation->Handle, Callbacks->callbackContext, Operation->SlotInstance,
                                        Operation->SlotBookmark, Operation->SlotMachineId, Operation->SlotMore,
                                        Operation->SlotResult, Operation->SlotErrorMessage,
                                        Operation->SlotErrorDetails, Acknowledge);
            break;

        default:
            Callbacks->instanceResult(&Operation->Handle, Callbacks->callbackContext, Operation->SlotInstance,
                                      Operation->SlotMore, Operation->SlotResult, Operation->SlotErrorMessage,
                                      Operation->SlotErrorDetails, Acknowledge);
            break;
    }

    if (Acknowledge && !Operation->Closed)
        WaitForSingleObject(Operation->ConsumedEvent, INFINITE);
}

VOID
MipOperationPost(
    _Inout_ PMIP_OPERATION Operation,
    _In_opt_ MI_Instance *Instance,
    _In_opt_ MI_Class *Class,
    _In_opt_z_ PCWSTR Bookmark,
    _In_ MI_Boolean More,
    _In_ MI_Result Result,
    _In_opt_ MI_Instance *ErrorDetails)
{
    MI_Value Message;
    MI_Type Type;

    if (Operation->FinalPosted || Operation->Closed || (More && Operation->Cancelled))
    {
        MipInstanceDelete(Instance);
        MipClassDelete(Class);
        MipInstanceDelete(ErrorDetails);
        return;
    }

    /* A cancelled operation always ends with the cancellation error */
    if (!More && Operation->Cancelled && Result == MI_RESULT_OK)
    {
        MipInstanceDelete(Instance);
        MipClassDelete(Class);
        MipInstanceDelete(ErrorDetails);
        Instance = NULL;
        Class = NULL;
        ErrorDetails = NULL;
        Result = MipResultFromHresult(MIP_WBEM_E_CALL_CANCELLED);
        MipCimErrorFromErrorCode((MI_Uint32)MIP_WBEM_E_CALL_CANCELLED, MI_RESULT_TYPE_HRESULT, NULL, &ErrorDetails);
    }

    EnterCriticalSection(&Operation->Lock);
    Operation->SlotInstance = Instance;
    Operation->SlotClass = Class;
    Operation->SlotBookmark = MipStrDup(Bookmark);
    Operation->SlotMore = More;
    Operation->SlotResult = Result;
    Operation->SlotErrorDetails = ErrorDetails;
    Operation->SlotErrorMessage = NULL;

    if (ErrorDetails &&
        ErrorDetails->ft->GetElement(ErrorDetails, L"Message", &Message, &Type, NULL, NULL) == MI_RESULT_OK &&
        Type == MI_STRING)
    {
        Operation->SlotErrorMessage = MipStrDup(Message.string);
    }

    if (!More)
    {
        Operation->FinalPosted = TRUE;
        Operation->FinalResult = Result;
    }

    Operation->SlotFull = TRUE;
    LeaveCriticalSection(&Operation->Lock);

    if (Operation->Async)
    {
        MipOperationInvokeCallback(Operation);
    }
    else
    {
        SetEvent(Operation->ReadyEvent);
        WaitForSingleObject(Operation->ConsumedEvent, INFINITE);
    }

    EnterCriticalSection(&Operation->Lock);
    Operation->SlotFull = FALSE;
    MipOperationFreePayload(Operation);
    LeaveCriticalSection(&Operation->Lock);
}

VOID
MipOperationPostHresult(
    _Inout_ PMIP_OPERATION Operation,
    _In_ HRESULT Status)
{
    MI_Instance *Error = NULL;

    MipCimErrorFromErrorCode((MI_Uint32)Status, MI_RESULT_TYPE_HRESULT, NULL, &Error);
    MipOperationPost(Operation, NULL, NULL, NULL, MI_FALSE, MipResultFromHresult(Status), Error);
}

static
DWORD
WINAPI
MipOperationWorker(
    _In_ LPVOID Context)
{
    PMIP_OPERATION Operation = Context;
    HRESULT Status;

    Status = CoInitializeEx(NULL, COINIT_MULTITHREADED);

    if (Operation->Flags & MI_OPERATIONFLAGS_REPORT_OPERATION_STARTED)
        MipOperationPost(Operation, NULL, NULL, NULL, MI_TRUE, MI_RESULT_OK, NULL);

    MipWmiExecute(Operation);

    /* Every operation reports exactly one final result */
    if (!Operation->FinalPosted)
        MipOperationPost(Operation, NULL, NULL, NULL, MI_FALSE, MI_RESULT_FAILED, NULL);

    if (SUCCEEDED(Status))
        CoUninitialize();

    Operation->Finished = TRUE;
    SetEvent(Operation->DoneEvent);
    MipOperationRelease(Operation);

    FreeLibraryAndExitThread(MipModule, 0);
}

VOID
MipOperationStart(
    _Inout_ PMIP_OPERATION Operation,
    _Out_ MI_Operation *Handle)
{
    HMODULE Pin;
    HANDLE Thread;

    Operation->Handle.reserved1 = MIP_HANDLE_TAG;
    Operation->Handle.reserved2 = (ptrdiff_t)Operation;
    Operation->Handle.ft = &MipOperationFT;
    *Handle = Operation->Handle;

    /* The worker holds its own references to the operation and this module */
    InterlockedIncrement(&Operation->RefCount);
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (PCWSTR)MipOperationWorker, &Pin))
        Pin = NULL;

    Thread = CreateThread(NULL, 0, MipOperationWorker, Operation, CREATE_SUSPENDED, &Operation->ThreadId);
    if (Thread)
    {
        ResumeThread(Thread);
        CloseHandle(Thread);
        return;
    }

    ERR("Unable to start the operation worker, error %lu\n", GetLastError());
    if (Pin)
        FreeLibrary(Pin);

    /* Fall back to a failed operation that still delivers its final result */
    Operation->FinalPosted = TRUE;
    Operation->FinalResult = MI_RESULT_SERVER_LIMITS_EXCEEDED;
    Operation->Finished = TRUE;
    SetEvent(Operation->DoneEvent);

    if (Operation->Async)
    {
        MI_OperationCallbacks *Callbacks = &Operation->Callbacks;

        if (Operation->Kind == MipResultClass)
            Callbacks->classResult(&Operation->Handle, Callbacks->callbackContext, NULL, MI_FALSE,
                                   MI_RESULT_SERVER_LIMITS_EXCEEDED, NULL, NULL, NULL);
        else if (Operation->Kind == MipResultIndication)
            Callbacks->indicationResult(&Operation->Handle, Callbacks->callbackContext, NULL, NULL, NULL,
                                        MI_FALSE, MI_RESULT_SERVER_LIMITS_EXCEEDED, NULL, NULL, NULL);
        else
            Callbacks->instanceResult(&Operation->Handle, Callbacks->callbackContext, NULL, MI_FALSE,
                                      MI_RESULT_SERVER_LIMITS_EXCEEDED, NULL, NULL, NULL);
    }

    MipOperationRelease(Operation);
}

/* Failure operations *******************************************************/

static
MI_Result
MI_CALL
MipFailedClose(
    _Inout_ MI_Operation *Handle)
{
    if (Handle)
        ZeroMemory(Handle, sizeof(*Handle));
    return MI_RESULT_OK;
}

static
MI_Result
MI_CALL
MipFailedCancel(
    _Inout_ MI_Operation *Handle,
    _In_ MI_CancellationReason Reason)
{
    return MI_RESULT_FAILED;
}

static
MI_Result
MI_CALL
MipFailedGetSession(
    _In_ MI_Operation *Handle,
    _Out_ MI_Session *Session)
{
    if (Handle && Session)
    {
        Session->reserved1 = Handle->reserved1;
        Session->reserved2 = Handle->reserved2;
        Session->ft = &MipSessionFT;
    }

    return MI_RESULT_FAILED;
}

static
MI_Result
MipFailedResult(
    _In_ MI_Result Code,
    _Out_opt_ MI_Boolean *MoreResults,
    _Out_opt_ MI_Result *Result,
    _Outptr_opt_result_maybenull_z_ const MI_Char **ErrorMessage,
    _Outptr_opt_result_maybenull_ const MI_Instance **Details)
{
    if (MoreResults)
        *MoreResults = MI_FALSE;
    if (Result)
        *Result = Code;
    if (ErrorMessage)
        *ErrorMessage = NULL;
    if (Details)
        *Details = NULL;

    return MI_RESULT_OK;
}

#define MIP_DEFINE_FAILED_FT(Suffix, Code)                                                    \
static MI_Result MI_CALL MipFailedGetInstance##Suffix(                                        \
    _In_ MI_Operation *Handle, _Outptr_result_maybenull_ const MI_Instance **Instance,         \
    _Out_opt_ MI_Boolean *More, _Out_opt_ MI_Result *Result,                                  \
    _Outptr_opt_result_maybenull_z_ const MI_Char **Message,                                  \
    _Outptr_opt_result_maybenull_ const MI_Instance **Details)                                \
{                                                                                             \
    if (Instance)                                                                             \
        *Instance = NULL;                                                                     \
    return MipFailedResult(Code, More, Result, Message, Details);                             \
}                                                                                             \
static MI_Result MI_CALL MipFailedGetIndication##Suffix(                                      \
    _In_ MI_Operation *Handle, _Outptr_result_maybenull_ const MI_Instance **Instance,         \
    _Outptr_opt_result_maybenull_z_ const MI_Char **Bookmark,                                 \
    _Outptr_opt_result_maybenull_z_ const MI_Char **MachineId,                                \
    _Out_opt_ MI_Boolean *More, _Out_opt_ MI_Result *Result,                                  \
    _Outptr_opt_result_maybenull_z_ const MI_Char **Message,                                  \
    _Outptr_opt_result_maybenull_ const MI_Instance **Details)                                \
{                                                                                             \
    if (Instance)                                                                             \
        *Instance = NULL;                                                                     \
    if (Bookmark)                                                                             \
        *Bookmark = NULL;                                                                     \
    if (MachineId)                                                                            \
        *MachineId = NULL;                                                                    \
    return MipFailedResult(Code, More, Result, Message, Details);                             \
}                                                                                             \
static MI_Result MI_CALL MipFailedGetClass##Suffix(                                           \
    _In_ MI_Operation *Handle, _Outptr_result_maybenull_ const MI_Class **Class,              \
    _Out_opt_ MI_Boolean *More, _Out_opt_ MI_Result *Result,                                  \
    _Outptr_opt_result_maybenull_z_ const MI_Char **Message,                                  \
    _Outptr_opt_result_maybenull_ const MI_Instance **Details)                                \
{                                                                                             \
    if (Class)                                                                                \
        *Class = NULL;                                                                        \
    return MipFailedResult(Code, More, Result, Message, Details);                             \
}                                                                                             \
static const MI_OperationFT MipFailedFT##Suffix =                                             \
{                                                                                             \
    MipFailedClose,                                                                           \
    MipFailedCancel,                                                                          \
    MipFailedGetSession,                                                                      \
    MipFailedGetInstance##Suffix,                                                             \
    MipFailedGetIndication##Suffix,                                                           \
    MipFailedGetClass##Suffix                                                                 \
};

MIP_DEFINE_FAILED_FT(Failed, MI_RESULT_FAILED)
MIP_DEFINE_FAILED_FT(AccessDenied, MI_RESULT_ACCESS_DENIED)
MIP_DEFINE_FAILED_FT(InvalidParameter, MI_RESULT_INVALID_PARAMETER)
MIP_DEFINE_FAILED_FT(NotSupported, MI_RESULT_NOT_SUPPORTED)
MIP_DEFINE_FAILED_FT(OutOfMemory, MI_RESULT_SERVER_LIMITS_EXCEEDED)

VOID
MipOperationSetupFailure(
    _In_ MIP_RESULT_KIND Kind,
    _In_ MI_Result Result,
    _In_opt_ MI_OperationCallbacks *Callbacks,
    _In_opt_ const MI_Session *Session,
    _Out_ MI_Operation *Operation)
{
    switch (Result)
    {
        case MI_RESULT_ACCESS_DENIED:
            Operation->ft = &MipFailedFTAccessDenied;
            break;
        case MI_RESULT_INVALID_PARAMETER:
            Operation->ft = &MipFailedFTInvalidParameter;
            break;
        case MI_RESULT_NOT_SUPPORTED:
            Operation->ft = &MipFailedFTNotSupported;
            break;
        case MI_RESULT_SERVER_LIMITS_EXCEEDED:
            Operation->ft = &MipFailedFTOutOfMemory;
            break;
        default:
            Operation->ft = &MipFailedFTFailed;
            break;
    }

    Operation->reserved1 = Session ? Session->reserved1 : 0;
    Operation->reserved2 = Session ? Session->reserved2 : 0;

    if (!Callbacks)
        return;

    if (Kind == MipResultInstance && Callbacks->instanceResult)
        Callbacks->instanceResult(Operation, Callbacks->callbackContext, NULL, MI_FALSE, Result, NULL, NULL, NULL);
    else if (Kind == MipResultClass && Callbacks->classResult)
        Callbacks->classResult(Operation, Callbacks->callbackContext, NULL, MI_FALSE, Result, NULL, NULL, NULL);
    else if (Kind == MipResultIndication && Callbacks->indicationResult)
        Callbacks->indicationResult(Operation, Callbacks->callbackContext, NULL, NULL, NULL, MI_FALSE, Result, NULL, NULL, NULL);
}

/* Operation function table *************************************************/

static
MI_Result
MI_CALL
MipOperationCancel(
    _Inout_ MI_Operation *Handle,
    _In_ MI_CancellationReason Reason)
{
    PMIP_OPERATION Operation = MipOperationFromHandle(Handle);

    if (!Operation)
        return MI_RESULT_INVALID_PARAMETER;

    InterlockedExchange(&Operation->Cancelled, 1);
    return MI_RESULT_OK;
}

static
MI_Result
MI_CALL
MipOperationClose(
    _Inout_ MI_Operation *Handle)
{
    PMIP_OPERATION Operation = MipOperationFromHandle(Handle);

    if (!Operation || InterlockedExchange(&Operation->Closed, 1))
        return MI_RESULT_INVALID_PARAMETER;

    InterlockedExchange(&Operation->Cancelled, 1);
    SetEvent(Operation->ConsumedEvent);

    /* Called from inside a result callback the worker finishes on its own */
    if (GetCurrentThreadId() != Operation->ThreadId)
        WaitForSingleObject(Operation->DoneEvent, INFINITE);

    ZeroMemory(Handle, sizeof(*Handle));
    MipOperationRelease(Operation);
    return MI_RESULT_OK;
}

static
MI_Result
MI_CALL
MipOperationGetSession(
    _In_ MI_Operation *Handle,
    _Out_ MI_Session *Session)
{
    PMIP_OPERATION Operation = MipOperationFromHandle(Handle);

    if (!Session)
        return MI_RESULT_INVALID_PARAMETER;

    ZeroMemory(Session, sizeof(*Session));
    if (!Operation)
        return MI_RESULT_INVALID_PARAMETER;

    Session->reserved1 = MIP_HANDLE_TAG;
    Session->reserved2 = (ptrdiff_t)Operation->Session;
    Session->ft = &MipSessionFT;
    return MI_RESULT_OK;
}

/* Hands the next result to a synchronous consumer */
static
MI_Result
MipOperationPull(
    _In_ MI_Operation *Handle,
    _In_ MIP_RESULT_KIND Kind,
    _Out_opt_ MI_Instance **Instance,
    _Out_opt_ MI_Class **Class,
    _Outptr_opt_result_maybenull_z_ const MI_Char **Bookmark,
    _Out_opt_ MI_Boolean *MoreResults,
    _Out_opt_ MI_Result *Result,
    _Outptr_opt_result_maybenull_z_ const MI_Char **ErrorMessage,
    _Outptr_opt_result_maybenull_ const MI_Instance **Details)
{
    PMIP_OPERATION Operation = MipOperationFromHandle(Handle);
    BOOLEAN Release;

    if (MoreResults)
        *MoreResults = MI_FALSE;
    if (ErrorMessage)
        *ErrorMessage = NULL;
    if (Details)
        *Details = NULL;
    if (Bookmark)
        *Bookmark = NULL;

    if (!Operation || (!Instance && !Class) || Operation->Async || Operation->Kind != Kind)
    {
        if (Result)
            *Result = MI_RESULT_INVALID_PARAMETER;
        return MI_RESULT_INVALID_PARAMETER;
    }

    EnterCriticalSection(&Operation->Lock);

    if (Operation->FinalTaken || (Operation->Finished && !Operation->SlotFull))
    {
        if (Result)
            *Result = Operation->FinalResult;
        LeaveCriticalSection(&Operation->Lock);
        return MI_RESULT_OK;
    }

    /* The previous result stays valid until the consumer asks for the next one */
    Release = Operation->HandedOut;
    Operation->HandedOut = FALSE;
    LeaveCriticalSection(&Operation->Lock);

    if (Release)
        SetEvent(Operation->ConsumedEvent);

    WaitForSingleObject(Operation->ReadyEvent, INFINITE);

    EnterCriticalSection(&Operation->Lock);
    if (Instance)
        *Instance = Operation->SlotInstance;
    if (Class)
        *Class = Operation->SlotClass;
    if (Bookmark)
        *Bookmark = Operation->SlotBookmark;
    if (MoreResults)
        *MoreResults = Operation->SlotMore;
    if (Result)
        *Result = Operation->SlotResult;
    if (ErrorMessage)
        *ErrorMessage = Operation->SlotErrorMessage;
    if (Details)
        *Details = Operation->SlotErrorDetails;
    if (!Operation->SlotMore)
        Operation->FinalTaken = TRUE;
    Operation->HandedOut = TRUE;
    LeaveCriticalSection(&Operation->Lock);

    return MI_RESULT_OK;
}

static
MI_Result
MI_CALL
MipOperationGetInstance(
    _In_ MI_Operation *Handle,
    _Outptr_result_maybenull_ const MI_Instance **Instance,
    _Out_opt_ MI_Boolean *MoreResults,
    _Out_opt_ MI_Result *Result,
    _Outptr_opt_result_maybenull_z_ const MI_Char **ErrorMessage,
    _Outptr_opt_result_maybenull_ const MI_Instance **Details)
{
    if (Instance)
        *Instance = NULL;

    return MipOperationPull(Handle, MipResultInstance, (MI_Instance **)Instance, NULL, NULL,
                            MoreResults, Result, ErrorMessage, Details);
}

static
MI_Result
MI_CALL
MipOperationGetIndication(
    _In_ MI_Operation *Handle,
    _Outptr_result_maybenull_ const MI_Instance **Instance,
    _Outptr_opt_result_maybenull_z_ const MI_Char **Bookmark,
    _Outptr_opt_result_maybenull_z_ const MI_Char **MachineId,
    _Out_opt_ MI_Boolean *MoreResults,
    _Out_opt_ MI_Result *Result,
    _Outptr_opt_result_maybenull_z_ const MI_Char **ErrorMessage,
    _Outptr_opt_result_maybenull_ const MI_Instance **Details)
{
    if (Instance)
        *Instance = NULL;
    if (MachineId)
        *MachineId = NULL;

    return MipOperationPull(Handle, MipResultIndication, (MI_Instance **)Instance, NULL, Bookmark,
                            MoreResults, Result, ErrorMessage, Details);
}

static
MI_Result
MI_CALL
MipOperationGetClass(
    _In_ MI_Operation *Handle,
    _Outptr_result_maybenull_ const MI_Class **Class,
    _Out_opt_ MI_Boolean *MoreResults,
    _Out_opt_ MI_Result *Result,
    _Outptr_opt_result_maybenull_z_ const MI_Char **ErrorMessage,
    _Outptr_opt_result_maybenull_ const MI_Instance **Details)
{
    if (Class)
        *Class = NULL;

    return MipOperationPull(Handle, MipResultClass, NULL, (MI_Class **)Class, NULL,
                            MoreResults, Result, ErrorMessage, Details);
}

const MI_OperationFT MipOperationFT =
{
    MipOperationClose,
    MipOperationCancel,
    MipOperationGetSession,
    MipOperationGetInstance,
    MipOperationGetIndication,
    MipOperationGetClass
};
