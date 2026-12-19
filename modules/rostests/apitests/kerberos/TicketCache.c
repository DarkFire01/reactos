/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Kerberos LsaCallAuthenticationPackage messages without a KDC
 */

#include <apitest.h>
#define WIN32_NO_STATUS
#include <windef.h>
#include <winbase.h>
#undef WIN32_NO_STATUS
#include <ntstatus.h>
#include <ntsecapi.h>

#ifndef NT_SUCCESS
#define NT_SUCCESS(Status) (((NTSTATUS)(Status)) >= 0)
#endif

static HANDLE LsaHandle;
static ULONG PackageId;

static
NTSTATUS
CallPackage(
    _In_reads_bytes_(Length) PVOID Request,
    _In_ ULONG Length,
    _Outptr_result_maybenull_ PVOID *Response,
    _Out_ PULONG ResponseLength,
    _Out_ PNTSTATUS ProtocolStatus)
{
    *Response = NULL;
    *ResponseLength = 0;
    *ProtocolStatus = STATUS_UNSUCCESSFUL;

    return LsaCallAuthenticationPackage(LsaHandle,
                                        PackageId,
                                        Request,
                                        Length,
                                        Response,
                                        ResponseLength,
                                        ProtocolStatus);
}


static
VOID
TestQueryCacheEx3(VOID)
{
    KERB_QUERY_TKT_CACHE_REQUEST Request;
    PKERB_QUERY_TKT_CACHE_EX3_RESPONSE Response;
    ULONG Length;
    NTSTATUS SubStatus;
    NTSTATUS Status;

    RtlZeroMemory(&Request, sizeof(Request));
    Request.MessageType = KerbQueryTicketCacheEx3Message;

    Status = CallPackage(&Request, sizeof(Request), (PVOID *)&Response, &Length, &SubStatus);
    ok(Status == STATUS_SUCCESS, "Ex3 call returned 0x%lx\n", Status);
    ok(SubStatus == STATUS_SUCCESS || SubStatus == STATUS_NO_SUCH_LOGON_SESSION,
       "Ex3 protocol status 0x%lx\n", SubStatus);

    if (NT_SUCCESS(SubStatus) && Response != NULL)
    {
        ok(Response->MessageType == KerbQueryTicketCacheEx3Message,
           "Ex3 MessageType %d\n", Response->MessageType);
        ok(Length >= (ULONG)FIELD_OFFSET(KERB_QUERY_TKT_CACHE_EX3_RESPONSE, Tickets),
           "Ex3 length %lu\n", Length);
    }

    if (Response != NULL)
        LsaFreeReturnBuffer(Response);

    /* Another session needs TCB */
    Request.LogonId.LowPart = 0x3e7;
    Status = CallPackage(&Request, sizeof(Request), (PVOID *)&Response, &Length, &SubStatus);
    ok(Status == STATUS_SUCCESS, "Ex3 system call returned 0x%lx\n", Status);
    ok(SubStatus == STATUS_PRIVILEGE_NOT_HELD, "Ex3 system protocol status 0x%lx\n", SubStatus);
    if (Response != NULL)
        LsaFreeReturnBuffer(Response);

    /* Too short */
    Status = CallPackage(&Request, sizeof(ULONG) * 2, (PVOID *)&Response, &Length, &SubStatus);
    ok(Status == STATUS_SUCCESS, "Ex3 short call returned 0x%lx\n", Status);
    ok(SubStatus == STATUS_INVALID_PARAMETER, "Ex3 short protocol status 0x%lx\n", SubStatus);
    if (Response != NULL)
        LsaFreeReturnBuffer(Response);
}


static
VOID
TestPurge(VOID)
{
    KERB_PURGE_TKT_CACHE_EX_REQUEST Request;
    PVOID Response;
    ULONG Length;
    NTSTATUS SubStatus;
    NTSTATUS Status;

    RtlZeroMemory(&Request, sizeof(Request));
    Request.MessageType = KerbPurgeTicketCacheExMessage;
    Request.Flags = KERB_PURGE_ALL_TICKETS;

    Status = CallPackage(&Request, sizeof(Request), &Response, &Length, &SubStatus);
    ok(Status == STATUS_SUCCESS, "PurgeEx call returned 0x%lx\n", Status);
    ok(SubStatus == STATUS_SUCCESS || SubStatus == STATUS_NO_SUCH_LOGON_SESSION,
       "PurgeEx protocol status 0x%lx\n", SubStatus);
    if (Response != NULL)
        LsaFreeReturnBuffer(Response);
}


static
VOID
TestBindingCache(VOID)
{
    KERB_QUERY_BINDING_CACHE_REQUEST Request;
    PKERB_QUERY_BINDING_CACHE_RESPONSE Response;
    ULONG Length;
    NTSTATUS SubStatus;
    NTSTATUS Status;

    Request.MessageType = KerbQueryBindingCacheMessage;

    Status = CallPackage(&Request, sizeof(Request), (PVOID *)&Response, &Length, &SubStatus);
    ok(Status == STATUS_SUCCESS, "QueryBinding call returned 0x%lx\n", Status);
    ok(SubStatus == STATUS_SUCCESS, "QueryBinding protocol status 0x%lx\n", SubStatus);

    if (NT_SUCCESS(SubStatus) && Response != NULL)
    {
        ok(Response->MessageType == KerbQueryBindingCacheMessage,
           "QueryBinding MessageType %d\n", Response->MessageType);
    }

    if (Response != NULL)
        LsaFreeReturnBuffer(Response);
}


static
VOID
TestBadMessages(VOID)
{
    PVOID Response;
    ULONG Length;
    ULONG Message;
    UCHAR Small[2] = { 0 };
    NTSTATUS SubStatus;
    NTSTATUS Status;

    Message = 0x1000;
    Status = CallPackage(&Message, sizeof(Message), &Response, &Length, &SubStatus);
    ok(Status == STATUS_INVALID_PARAMETER, "Unknown message returned 0x%lx\n", Status);
    if (Response != NULL)
        LsaFreeReturnBuffer(Response);

    Status = CallPackage(Small, sizeof(Small), &Response, &Length, &SubStatus);
    ok(Status == STATUS_INVALID_PARAMETER, "Short message returned 0x%lx\n", Status);
    if (Response != NULL)
        LsaFreeReturnBuffer(Response);

    /* Machine password changes are not allowed to untrusted callers */
    Message = KerbChangeMachinePasswordMessage;
    Status = CallPackage(&Message, sizeof(Message), &Response, &Length, &SubStatus);
    ok(Status == STATUS_ACCESS_DENIED, "ChangeMachinePassword returned 0x%lx\n", Status);
    if (Response != NULL)
        LsaFreeReturnBuffer(Response);
}


START_TEST(TicketCache)
{
    LSA_STRING Name;
    NTSTATUS Status;

    Status = LsaConnectUntrusted(&LsaHandle);
    ok(Status == STATUS_SUCCESS, "LsaConnectUntrusted returned 0x%lx\n", Status);
    if (!NT_SUCCESS(Status))
        return;

    Name.Buffer = MICROSOFT_KERBEROS_NAME_A;
    Name.Length = (USHORT)strlen(Name.Buffer);
    Name.MaximumLength = Name.Length + 1;

    Status = LsaLookupAuthenticationPackage(LsaHandle, &Name, &PackageId);
    ok(Status == STATUS_SUCCESS, "LsaLookupAuthenticationPackage returned 0x%lx\n", Status);
    if (NT_SUCCESS(Status))
    {
        TestQueryCacheEx3();
        TestPurge();
        TestBindingCache();
        TestBadMessages();
    }

    LsaDeregisterLogonProcess(LsaHandle);
}
