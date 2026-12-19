/*
 * PROJECT:     ReactOS Schannel
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     InitializeSecurityContext, AcceptSecurityContext and control tokens
 */

#include "schanp.h"

#define NDEBUG
#include <debug.h>

typedef struct _SCHAN_TOKEN_IO
{
    PSecBuffer InToken;
    PSecBuffer InExtra;
    PSecBuffer OutToken;
    PSecBuffer OutAlert;
    PSecBuffer AppProtocols;
} SCHAN_TOKEN_IO, *PSCHAN_TOKEN_IO;

static
VOID
SchanParseTokenBuffers(
    _In_opt_ PSecBufferDesc Input,
    _Inout_opt_ PSecBufferDesc Output,
    _In_ BOOLEAN Allocate,
    _Out_ PSCHAN_TOKEN_IO Io)
{
    PSecBuffer Empty = NULL;
    ULONG i, TokenIndex = 0;

    ZeroMemory(Io, sizeof(*Io));

    if (Input && Input->pBuffers)
    {
        for (i = 0; i < Input->cBuffers; i++)
        {
            if (Input->pBuffers[i].BufferType == SECBUFFER_TOKEN)
            {
                Io->InToken = &Input->pBuffers[i];
                TokenIndex = i;
                break;
            }
        }

        for (i = 0; i < Input->cBuffers; i++)
        {
            if (Input->pBuffers[i].BufferType == SECBUFFER_APPLICATION_PROTOCOLS)
            {
                Io->AppProtocols = &Input->pBuffers[i];
                break;
            }
        }

        /* The first empty buffer behind the token reports extra or missing bytes */
        if (Io->InToken)
        {
            for (i = TokenIndex + 1; i < Input->cBuffers; i++)
            {
                if (Input->pBuffers[i].BufferType == SECBUFFER_EMPTY)
                {
                    Io->InExtra = &Input->pBuffers[i];
                    break;
                }
            }
        }
    }

    if (Output && Output->pBuffers)
    {
        for (i = 0; i < Output->cBuffers; i++)
        {
            PSecBuffer Buffer = &Output->pBuffers[i];

            if (Buffer->BufferType == SECBUFFER_TOKEN && !Io->OutToken)
                Io->OutToken = Buffer;
            else if (Buffer->BufferType == SECBUFFER_ALERT && !Io->OutAlert)
                Io->OutAlert = Buffer;
            else if (Buffer->BufferType == SECBUFFER_EMPTY && !Empty)
                Empty = Buffer;
        }

        /* An explicit token takes precedence over an empty allocation slot. */
        if (Allocate && !Io->OutToken && Empty)
        {
            Empty->BufferType = SECBUFFER_TOKEN;
            Io->OutToken = Empty;
        }
    }
}

static
SECURITY_STATUS
SchanDeliverToken(
    _Inout_ PSCHAN_CTX Ctx,
    _In_ PSCHAN_TOKEN_IO Io,
    _In_ BOOLEAN Allocate)
{
    PVOID Data;

    if (!Io->OutToken)
    {
        if (Ctx->Output.Length)
            return SEC_E_INVALID_TOKEN;
        return SEC_E_OK;
    }

    if (Allocate)
    {
        Io->OutToken->pvBuffer = NULL;
        Io->OutToken->cbBuffer = 0;
        if (!Ctx->Output.Length)
            return SEC_E_OK;

        Data = SchanAlloc(Ctx->Output.Length);
        if (!Data)
            return SEC_E_INSUFFICIENT_MEMORY;
        CopyMemory(Data, Ctx->Output.Data, Ctx->Output.Length);
        Io->OutToken->pvBuffer = Data;
        Io->OutToken->cbBuffer = (ULONG)Ctx->Output.Length;
    }
    else
    {
        if (Ctx->Output.Length > Io->OutToken->cbBuffer || (Ctx->Output.Length && !Io->OutToken->pvBuffer))
            return SEC_E_BUFFER_TOO_SMALL;
        if (Ctx->Output.Length)
            CopyMemory(Io->OutToken->pvBuffer, Ctx->Output.Data, Ctx->Output.Length);
        Io->OutToken->cbBuffer = (ULONG)Ctx->Output.Length;
    }

    Ctx->Output.Length = 0;
    return SEC_E_OK;
}

static
VOID
SchanDeliverAlert(
    _In_ PSCHAN_CTX Ctx,
    _In_ PSCHAN_TOKEN_IO Io)
{
    PBYTE Data;

    if (!Io->OutAlert || !Ctx->AlertNumber)
        return;

    if (Io->OutAlert->pvBuffer && Io->OutAlert->cbBuffer >= 2)
    {
        Data = Io->OutAlert->pvBuffer;
        Data[0] = Ctx->AlertLevel;
        Data[1] = Ctx->AlertNumber;
        Io->OutAlert->cbBuffer = 2;
    }
}

static
ULONG
SchanContextFlags(
    _In_ PSCHAN_CTX Ctx)
{
    ULONG Flags = ISC_RET_REPLAY_DETECT | ISC_RET_SEQUENCE_DETECT | ISC_RET_CONFIDENTIALITY;

    if (Ctx->Server)
    {
        if (Ctx->ReqFlags & ASC_REQ_ALLOCATE_MEMORY)
            Flags |= ASC_RET_ALLOCATED_MEMORY;
        if (Ctx->ReqFlags & ASC_REQ_EXTENDED_ERROR)
            Flags |= ASC_RET_EXTENDED_ERROR;
        if (Ctx->ReqFlags & ASC_REQ_CONNECTION)
            Flags |= ASC_RET_CONNECTION;
        else
            Flags |= ASC_RET_STREAM;
        if (Ctx->PeerSentCert)
            Flags |= ASC_RET_MUTUAL_AUTH;
        return Flags;
    }

    if (Ctx->ReqFlags & ISC_REQ_ALLOCATE_MEMORY)
        Flags |= ISC_RET_ALLOCATED_MEMORY;
    if (Ctx->ReqFlags & ISC_REQ_EXTENDED_ERROR)
        Flags |= ISC_RET_EXTENDED_ERROR;
    if (Ctx->ReqFlags & ISC_REQ_CONNECTION)
        Flags |= ISC_RET_CONNECTION;
    else
        Flags |= ISC_RET_STREAM;
    if (Ctx->ReqFlags & ISC_REQ_MANUAL_CRED_VALIDATION)
        Flags |= ISC_RET_MANUAL_CRED_VALIDATION;
    if (Ctx->ReqFlags & ISC_REQ_USE_SUPPLIED_CREDS)
        Flags |= ISC_RET_USED_SUPPLIED_CREDS;
    return Flags;
}

static
PSCHAN_CTX
SchanCtxCreate(
    _In_ PSCHAN_CRED Cred,
    _In_ BOOLEAN Server,
    _In_ ULONG ReqFlags)
{
    PSCHAN_CTX Ctx = SchanAlloc(sizeof(*Ctx));

    if (!Ctx)
        return NULL;

    if (!InitializeCriticalSectionAndSpinCount(&Ctx->Lock, 0))
    {
        SchanFree(Ctx);
        return NULL;
    }

    Ctx->Header.RefCount = 1;
    Ctx->Header.Type = SCHAN_HANDLE_CTX;
    Ctx->Server = Server;
    Ctx->ReqFlags = ReqFlags;
    Ctx->Protocols = Cred->Protocols;
    Ctx->Cred = Cred;
    InterlockedIncrement(&Cred->Header.RefCount);
    return Ctx;
}

VOID
SchanCtxDestroy(
    _In_ PSCHAN_CTX Ctx)
{
    SchanHandshakeCleanup(Ctx);
    SchanFree(Ctx->TargetName);
    if (Ctx->Cred)
        SchanObjectRelease(&Ctx->Cred->Header);
    DeleteCriticalSection(&Ctx->Lock);
    SecureZeroMemory(Ctx, sizeof(*Ctx));
    SchanFree(Ctx);
}

/* Emits close_notify or an application alert queued by ApplyControlToken */
static
SECURITY_STATUS
SchanFlushControl(
    _Inout_ PSCHAN_CTX Ctx)
{
    SECURITY_STATUS Status = SEC_E_OK;

    if (Ctx->ShutdownPending)
    {
        Ctx->ShutdownPending = FALSE;
        Status = SchanQueueAlert(Ctx, TLS_ALERT_LEVEL_WARNING, TLS1_ALERT_CLOSE_NOTIFY);
        Ctx->State = SchanStateClosed;
    }
    else if (Ctx->AlertPending)
    {
        Ctx->AlertPending = FALSE;
        Status = SchanQueueAlert(Ctx, Ctx->AlertLevel, Ctx->AlertNumber);
        if (Ctx->AlertLevel == TLS_ALERT_LEVEL_FATAL)
            Ctx->State = SchanStateFailed;
    }
    return Status;
}

static
BOOLEAN
SchanIsFatal(
    _In_ SECURITY_STATUS Status)
{
    return FAILED(Status) && Status != SEC_E_INCOMPLETE_MESSAGE;
}

/* Shared tail of both handshake entry points */
static
SECURITY_STATUS
SchanStepContext(
    _Inout_ PSCHAN_CTX Ctx,
    _In_ PSCHAN_TOKEN_IO Io,
    _In_ BOOLEAN Allocate,
    _In_ BOOLEAN Starting)
{
    SECURITY_STATUS Status, Deliver;
    SIZE_T Consumed = 0, Needed = 0, InSize = 0;

    if (Io->AppProtocols)
    {
        Status = SchanSetAppProtocols(Ctx, Io->AppProtocols);
        if (Status != SEC_E_OK)
            return Status;
    }

    if (Ctx->ShutdownPending || Ctx->AlertPending)
    {
        Status = SchanFlushControl(Ctx);
    }
    else if (Ctx->State == SchanStateClientWaitCreds)
    {
        Status = SchanClientResume(Ctx);
        if (Status == SEC_E_OK && Ctx->State != SchanStateConnected)
            Status = SEC_I_CONTINUE_NEEDED;
    }
    else if (Io->InToken && Io->InToken->cbBuffer)
    {
        if (!Io->InToken->pvBuffer)
            return SEC_E_INVALID_TOKEN;

        InSize = Io->InToken->cbBuffer;
        Status = SchanHandshakeInput(Ctx, Io->InToken->pvBuffer, InSize, &Consumed, &Needed);
        if (Status == SEC_E_INCOMPLETE_MESSAGE && Consumed)
            Status = (Ctx->State == SchanStateConnected) ? SEC_E_OK : SEC_I_CONTINUE_NEEDED;
    }
    else if (Starting && !Ctx->Server)
    {
        Status = SchanHandshakeStart(Ctx);
        if (Status == SEC_E_OK)
            Status = SEC_I_CONTINUE_NEEDED;
    }
    else if (Ctx->State == SchanStateConnected)
    {
        Status = SEC_E_OK;
    }
    else
    {
        Needed = SCHAN_RECORD_HEADER;
        Status = SEC_E_INCOMPLETE_MESSAGE;
    }

    if (Status == SEC_E_INCOMPLETE_MESSAGE)
    {
        if (Io->InExtra)
        {
            Io->InExtra->BufferType = SECBUFFER_MISSING;
            Io->InExtra->pvBuffer = NULL;
            Io->InExtra->cbBuffer = (ULONG)Needed;
        }
        if (Io->OutToken && Allocate)
        {
            Io->OutToken->pvBuffer = NULL;
            Io->OutToken->cbBuffer = 0;
        }
        else if (Io->OutToken)
        {
            Io->OutToken->cbBuffer = 0;
        }
        return Status;
    }

    if (SchanIsFatal(Status))
    {
        SchanDeliverAlert(Ctx, Io);

        /* Allocated tokens are dropped on failure, caller buffers keep the alert */
        if (Io->OutToken && Allocate)
        {
            Io->OutToken->pvBuffer = NULL;
            Io->OutToken->cbBuffer = 0;
        }
        else if (Io->OutToken && SchanDeliverToken(Ctx, Io, FALSE) != SEC_E_OK)
        {
            Io->OutToken->cbBuffer = 0;
        }
        Ctx->Output.Length = 0;
        return Status;
    }

    Deliver = SchanDeliverToken(Ctx, Io, Allocate);
    if (Deliver != SEC_E_OK)
        return Deliver;

    if (Io->InExtra && Consumed < InSize)
    {
        Io->InExtra->BufferType = SECBUFFER_EXTRA;
        Io->InExtra->pvBuffer = NULL;
        Io->InExtra->cbBuffer = (ULONG)(InSize - Consumed);
    }

    return Status;
}

static
VOID
SchanReportExpiry(
    _In_ PSCHAN_CTX Ctx,
    _Out_opt_ PTimeStamp Expiry)
{
    if (!Expiry)
        return;
    Expiry->LowPart = Ctx->Cred->Expiry.LowPart;
    Expiry->HighPart = Ctx->Cred->Expiry.HighPart;
}

static
SECURITY_STATUS
SchanInitializeContext(
    _In_opt_ PCredHandle Credential,
    _In_opt_ PCtxtHandle Context,
    _In_opt_z_ PCWSTR TargetName,
    _In_ ULONG ContextReq,
    _In_opt_ PSecBufferDesc Input,
    _Inout_opt_ PCtxtHandle NewContext,
    _Inout_opt_ PSecBufferDesc Output,
    _Out_ PULONG ContextAttr,
    _Out_opt_ PTimeStamp Expiry)
{
    SCHAN_TOKEN_IO Io;
    PSCHAN_CRED Cred;
    PSCHAN_CTX Ctx;
    SECURITY_STATUS Status;
    BOOLEAN Allocate = (ContextReq & ISC_REQ_ALLOCATE_MEMORY) != 0;

    SchanParseTokenBuffers(Input, Output, Allocate, &Io);
    if (ContextAttr)
        *ContextAttr = 0;

    if (!Context)
    {
        Cred = (PSCHAN_CRED)SchanHandleReference(Credential, SCHAN_HANDLE_CRED);
        if (!Cred)
            return SEC_E_INVALID_HANDLE;
        if (Cred->Use != SECPKG_CRED_OUTBOUND)
        {
            SchanObjectRelease(&Cred->Header);
            return SEC_E_NO_CREDENTIALS;
        }
        if (!NewContext)
        {
            SchanObjectRelease(&Cred->Header);
            return SEC_E_INVALID_HANDLE;
        }

        Ctx = SchanCtxCreate(Cred, FALSE, ContextReq);
        SchanObjectRelease(&Cred->Header);
        if (!Ctx)
            return SEC_E_INSUFFICIENT_MEMORY;

        if (TargetName && *TargetName)
        {
            Ctx->TargetName = SchanAlloc((wcslen(TargetName) + 1) * sizeof(WCHAR));
            if (Ctx->TargetName)
                wcscpy(Ctx->TargetName, TargetName);
        }

        Status = SchanStepContext(Ctx, &Io, Allocate, TRUE);
        if (FAILED(Status))
        {
            SchanCtxDestroy(Ctx);
            return Status;
        }

        if (!SchanHandleInsert(&Ctx->Header, NewContext))
        {
            if (Io.OutToken && Allocate)
            {
                SchanFree(Io.OutToken->pvBuffer);
                Io.OutToken->pvBuffer = NULL;
                Io.OutToken->cbBuffer = 0;
            }
            SchanCtxDestroy(Ctx);
            return SEC_E_INSUFFICIENT_MEMORY;
        }

        if (ContextAttr)
            *ContextAttr = SchanContextFlags(Ctx);
        SchanReportExpiry(Ctx, Expiry);
        return Status;
    }

    Ctx = (PSCHAN_CTX)SchanHandleReference(Context, SCHAN_HANDLE_CTX);
    if (!Ctx || Ctx->Server)
    {
        if (Ctx)
            SchanObjectRelease(&Ctx->Header);
        return SEC_E_INVALID_HANDLE;
    }

    EnterCriticalSection(&Ctx->Lock);
    Ctx->ReqFlags = ContextReq;

    /* After SEC_I_INCOMPLETE_CREDENTIALS the caller may hand over a credential with a certificate */
    if (Ctx->State == SchanStateClientWaitCreds && Credential)
    {
        Cred = (PSCHAN_CRED)SchanHandleReference(Credential, SCHAN_HANDLE_CRED);
        if (Cred && Cred != Ctx->Cred && Cred->Use == SECPKG_CRED_OUTBOUND)
        {
            SchanObjectRelease(&Ctx->Cred->Header);
            Ctx->Cred = Cred;
        }
        else if (Cred)
        {
            SchanObjectRelease(&Cred->Header);
        }
    }

    Status = SchanStepContext(Ctx, &Io, Allocate, FALSE);
    if (ContextAttr)
        *ContextAttr = SchanContextFlags(Ctx);
    SchanReportExpiry(Ctx, Expiry);
    LeaveCriticalSection(&Ctx->Lock);

    if (NewContext && NewContext != Context)
        *NewContext = *Context;

    SchanObjectRelease(&Ctx->Header);
    return Status;
}

SECURITY_STATUS
SEC_ENTRY
SchanInitializeSecurityContextW(
    _In_opt_ PCredHandle Credential,
    _In_opt_ PCtxtHandle Context,
    _In_opt_ SEC_WCHAR *TargetName,
    _In_ ULONG ContextReq,
    _In_ ULONG Reserved1,
    _In_ ULONG TargetDataRep,
    _In_opt_ PSecBufferDesc Input,
    _In_ ULONG Reserved2,
    _Inout_opt_ PCtxtHandle NewContext,
    _Inout_opt_ PSecBufferDesc Output,
    _Out_ PULONG ContextAttr,
    _Out_opt_ PTimeStamp Expiry)
{
    UNREFERENCED_PARAMETER(Reserved1);
    UNREFERENCED_PARAMETER(TargetDataRep);
    UNREFERENCED_PARAMETER(Reserved2);

    return SchanInitializeContext(Credential, Context, TargetName, ContextReq, Input,
                                  NewContext, Output, ContextAttr, Expiry);
}

SECURITY_STATUS
SEC_ENTRY
SchanInitializeSecurityContextA(
    _In_opt_ PCredHandle Credential,
    _In_opt_ PCtxtHandle Context,
    _In_opt_ SEC_CHAR *TargetName,
    _In_ ULONG ContextReq,
    _In_ ULONG Reserved1,
    _In_ ULONG TargetDataRep,
    _In_opt_ PSecBufferDesc Input,
    _In_ ULONG Reserved2,
    _Inout_opt_ PCtxtHandle NewContext,
    _Inout_opt_ PSecBufferDesc Output,
    _Out_ PULONG ContextAttr,
    _Out_opt_ PTimeStamp Expiry)
{
    PWSTR Target = NULL;
    SECURITY_STATUS Status;
    int Chars;

    UNREFERENCED_PARAMETER(Reserved1);
    UNREFERENCED_PARAMETER(TargetDataRep);
    UNREFERENCED_PARAMETER(Reserved2);

    if (TargetName)
    {
        Chars = MultiByteToWideChar(CP_ACP, 0, TargetName, -1, NULL, 0);
        Target = SchanAlloc(Chars * sizeof(WCHAR));
        if (!Target)
            return SEC_E_INSUFFICIENT_MEMORY;
        MultiByteToWideChar(CP_ACP, 0, TargetName, -1, Target, Chars);
    }

    Status = SchanInitializeContext(Credential, Context, Target, ContextReq, Input,
                                    NewContext, Output, ContextAttr, Expiry);
    SchanFree(Target);
    return Status;
}

SECURITY_STATUS
SEC_ENTRY
SchanAcceptSecurityContext(
    _In_opt_ PCredHandle Credential,
    _In_opt_ PCtxtHandle Context,
    _In_opt_ PSecBufferDesc Input,
    _In_ ULONG ContextReq,
    _In_ ULONG TargetDataRep,
    _Inout_opt_ PCtxtHandle NewContext,
    _Inout_opt_ PSecBufferDesc Output,
    _Out_ PULONG ContextAttr,
    _Out_opt_ PTimeStamp Expiry)
{
    SCHAN_TOKEN_IO Io;
    PSCHAN_CRED Cred;
    PSCHAN_CTX Ctx;
    SECURITY_STATUS Status;
    BOOLEAN Allocate = (ContextReq & ASC_REQ_ALLOCATE_MEMORY) != 0;

    UNREFERENCED_PARAMETER(TargetDataRep);

    SchanParseTokenBuffers(Input, Output, Allocate, &Io);
    if (ContextAttr)
        *ContextAttr = 0;

    if (!Context)
    {
        if (!Io.InToken)
            return SEC_E_INVALID_TOKEN;

        Cred = (PSCHAN_CRED)SchanHandleReference(Credential, SCHAN_HANDLE_CRED);
        if (!Cred)
            return SEC_E_INVALID_HANDLE;
        if (Cred->Use != SECPKG_CRED_INBOUND)
        {
            SchanObjectRelease(&Cred->Header);
            return SEC_E_NO_CREDENTIALS;
        }
        if (!NewContext)
        {
            SchanObjectRelease(&Cred->Header);
            return SEC_E_INVALID_HANDLE;
        }

        Ctx = SchanCtxCreate(Cred, TRUE, ContextReq);
        SchanObjectRelease(&Cred->Header);
        if (!Ctx)
            return SEC_E_INSUFFICIENT_MEMORY;

        SchanHandshakeStart(Ctx);

        /* A first call that fails or lacks data leaves no context behind */
        Status = SchanStepContext(Ctx, &Io, Allocate, TRUE);
        if (FAILED(Status))
        {
            SchanCtxDestroy(Ctx);
            return Status;
        }

        if (!SchanHandleInsert(&Ctx->Header, NewContext))
        {
            if (Io.OutToken && Allocate)
            {
                SchanFree(Io.OutToken->pvBuffer);
                Io.OutToken->pvBuffer = NULL;
                Io.OutToken->cbBuffer = 0;
            }
            SchanCtxDestroy(Ctx);
            return SEC_E_INSUFFICIENT_MEMORY;
        }

        if (ContextAttr)
            *ContextAttr = SchanContextFlags(Ctx);
        SchanReportExpiry(Ctx, Expiry);
        return Status;
    }

    Ctx = (PSCHAN_CTX)SchanHandleReference(Context, SCHAN_HANDLE_CTX);
    if (!Ctx || !Ctx->Server)
    {
        if (Ctx)
            SchanObjectRelease(&Ctx->Header);
        return SEC_E_INVALID_HANDLE;
    }

    EnterCriticalSection(&Ctx->Lock);
    Ctx->ReqFlags = ContextReq;

    /* After SEC_I_INCOMPLETE_CREDENTIALS the caller may hand over a credential with a certificate */
    if (Ctx->State == SchanStateClientWaitCreds && Credential)
    {
        Cred = (PSCHAN_CRED)SchanHandleReference(Credential, SCHAN_HANDLE_CRED);
        if (Cred && Cred != Ctx->Cred && Cred->Use == SECPKG_CRED_OUTBOUND)
        {
            SchanObjectRelease(&Ctx->Cred->Header);
            Ctx->Cred = Cred;
        }
        else if (Cred)
        {
            SchanObjectRelease(&Cred->Header);
        }
    }

    Status = SchanStepContext(Ctx, &Io, Allocate, FALSE);
    if (ContextAttr)
        *ContextAttr = SchanContextFlags(Ctx);
    SchanReportExpiry(Ctx, Expiry);
    LeaveCriticalSection(&Ctx->Lock);

    if (NewContext && NewContext != Context)
        *NewContext = *Context;

    SchanObjectRelease(&Ctx->Header);
    return Status;
}

SECURITY_STATUS
SEC_ENTRY
SchanDeleteSecurityContext(
    _In_ PCtxtHandle Context)
{
    PSCHAN_OBJECT Object;

    if (!Context)
        return SEC_E_INVALID_HANDLE;

    Object = SchanHandleRemove(Context, SCHAN_HANDLE_CTX);
    if (!Object)
        return SEC_E_INVALID_HANDLE;

    SchanObjectRelease(Object);
    return SEC_E_OK;
}

SECURITY_STATUS
SEC_ENTRY
SchanApplyControlToken(
    _In_ PCtxtHandle Context,
    _In_ PSecBufferDesc Input)
{
    PSCHAN_CTX Ctx;
    PSecBuffer Buffer;
    DWORD Kind;
    SECURITY_STATUS Status = SEC_E_OK;

    if (!Input || Input->cBuffers != 1 || !Input->pBuffers)
        return SEC_E_INVALID_TOKEN;

    Buffer = Input->pBuffers;
    if (Buffer->BufferType != SECBUFFER_TOKEN || !Buffer->pvBuffer)
        return SEC_E_INVALID_TOKEN;
    if (Buffer->cbBuffer < sizeof(DWORD))
        return SEC_E_UNSUPPORTED_FUNCTION;

    Ctx = (PSCHAN_CTX)SchanHandleReference(Context, SCHAN_HANDLE_CTX);
    if (!Ctx)
        return SEC_E_INVALID_HANDLE;

    Kind = *(PDWORD)Buffer->pvBuffer;

    EnterCriticalSection(&Ctx->Lock);
    switch (Kind)
    {
        case SCHANNEL_SHUTDOWN:
            Ctx->ShutdownPending = TRUE;
            break;

        case SCHANNEL_ALERT:
        {
            SCHANNEL_ALERT_TOKEN *Alert = Buffer->pvBuffer;

            if (Buffer->cbBuffer < sizeof(*Alert) ||
                (Alert->dwAlertType != TLS1_ALERT_WARNING && Alert->dwAlertType != TLS1_ALERT_FATAL) ||
                Alert->dwAlertNumber > 0xFF)
            {
                Status = SEC_E_INVALID_TOKEN;
                break;
            }
            Ctx->AlertPending = TRUE;
            Ctx->AlertLevel = (UCHAR)Alert->dwAlertType;
            Ctx->AlertNumber = (UCHAR)Alert->dwAlertNumber;
            break;
        }

        case SCHANNEL_SESSION:
            break;

        default:
            Status = SEC_E_UNSUPPORTED_FUNCTION;
            break;
    }
    LeaveCriticalSection(&Ctx->Lock);

    SchanObjectRelease(&Ctx->Header);
    return Status;
}
