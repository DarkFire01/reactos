/*
 * PROJECT:     ReactOS Remote Desktop Services
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Licensing core of the connection manager
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "termsrv.h"

#define NDEBUG
#include <debug.h>

/* Outcome of a licensing step, turned into a client error before it leaves */
#define TS_LS_OK                    0
#define TS_LS_NO_MEMORY             1
#define TS_LS_BAD_STATE             3
#define TS_LS_CLIENT_ENDED          10
#define TS_LS_CANT_FINISH           11
#define TS_LS_BAD_CLIENT_DATA       15
#define TS_LS_BAD_CLIENT_MESSAGE    24
#define TS_LS_NO_SERVER             27
#define TS_LS_BAD_LICENSE           31
#define TS_LS_HWID_MISMATCH         33
#define TS_LS_NO_LICENSE            34
#define TS_LS_CANT_UPGRADE          40
#define TS_LS_LICENSE_EXPIRED       54

/* Client name bytes the capabilities carry */
#define TS_LICENSE_CLIENT_NAME_SIZE 42

/* Error alert of a client that needs no license, MS-RDPELE 2.2.2.7 */
#define TS_LICENSE_ERROR_ALERT      0xFF
#define TS_LICENSE_STATUS_VALID     7
#define TS_LICENSE_NO_TRANSITION    2
#define TS_LICENSE_BLOB_ERROR       4

#include <pshpack1.h>
typedef struct _TS_LICENSE_ALERT
{
    BYTE MessageType;
    BYTE Flags;
    USHORT Size;
    ULONG ErrorCode;
    ULONG StateTransition;
    USHORT BlobType;
    USHORT BlobSize;
} TS_LICENSE_ALERT, *PTS_LICENSE_ALERT;
#include <poppack.h>

C_ASSERT(sizeof(TS_LICENSE_ALERT) == 16);
C_ASSERT(sizeof(WRDS_LICENSE_CAPABILITIES) == 64);

/* FUNCTIONS ****************************************************************/

static
ULONG
TsLicenseClientError(
    _In_ ULONG Status)
{
    switch (Status)
    {
        case TS_LS_OK:
            return ERRINFO_NONE;
        case TS_LS_NO_MEMORY:
            return ERRINFO_OUT_OF_MEMORY;
        case TS_LS_CLIENT_ENDED:
            return ERRINFO_LICENSE_CLIENT_ENDED_PROTOCOL;
        case TS_LS_CANT_FINISH:
            return ERRINFO_LICENSE_CANT_FINISH_PROTOCOL;
        case TS_LS_BAD_CLIENT_DATA:
        case TS_LS_BAD_CLIENT_MESSAGE:
            return ERRINFO_LICENSE_BAD_CLIENT_MSG;
        case TS_LS_NO_SERVER:
            return ERRINFO_LICENSE_NO_LICENSE_SERVER;
        case TS_LS_BAD_LICENSE:
            return ERRINFO_LICENSE_BAD_CLIENT_LICENSE;
        case TS_LS_HWID_MISMATCH:
            return ERRINFO_LICENSE_HWID_DOESNT_MATCH_LICENSE;
        case TS_LS_NO_LICENSE:
        case TS_LS_LICENSE_EXPIRED:
            return ERRINFO_LICENSE_NO_LICENSE;
        case TS_LS_CANT_UPGRADE:
            return ERRINFO_LICENSE_CANT_UPGRADE_LICENSE;
        default:
            return ERRINFO_LICENSE_INTERNAL;
    }
}

/**
 * @brief
 * One step of the built in policy, the one a workstation uses. It asks for
 * the client capabilities, answers with a valid client alert and completes.
 *
 * @return
 * The licensing status of the step, TS_LS_OK on success.
 */
static
ULONG
TsDefaultPolicyStep(
    _Inout_ PTS_LICENSE_EXCHANGE Exchange)
{
    PWRDS_LICENSE_CAPABILITIES Capabilities;
    PTS_LICENSE_ALERT Alert;
    PULONG Complete;

    switch (Exchange->State)
    {
        case TsLicenseBegin:
            Capabilities = (PWRDS_LICENSE_CAPABILITIES)CoTaskMemAlloc(sizeof(*Capabilities));
            if (!Capabilities)
                return TS_LS_NO_MEMORY;

            ZeroMemory(Capabilities, sizeof(*Capabilities));
            Capabilities->cbClientName = TS_LICENSE_CLIENT_NAME_SIZE;
            Exchange->ClientData = (PBYTE)Capabilities;
            Exchange->ClientDataSize = sizeof(*Capabilities);
            Exchange->State = TsLicenseQueryCapabilities;
            return TS_LS_OK;

        case TsLicenseCapabilitiesObtained:
            if (Exchange->ClientDataSize != sizeof(*Capabilities))
                return TS_LS_BAD_CLIENT_DATA;

            Alert = (PTS_LICENSE_ALERT)CoTaskMemAlloc(sizeof(*Alert));
            if (!Alert)
                return TS_LS_NO_MEMORY;

            Capabilities = (PWRDS_LICENSE_CAPABILITIES)Exchange->ClientData;
            Alert->MessageType = TS_LICENSE_ERROR_ALERT;
            Alert->Flags = (BYTE)Capabilities->ProtocolVer;
            Alert->Size = sizeof(*Alert);
            Alert->ErrorCode = TS_LICENSE_STATUS_VALID;
            Alert->StateTransition = TS_LICENSE_NO_TRANSITION;
            Alert->BlobType = TS_LICENSE_BLOB_ERROR;
            Alert->BlobSize = 0;

            CoTaskMemFree(Exchange->ClientData);
            Exchange->ClientData = NULL;
            Exchange->ClientDataSize = 0;
            Exchange->Response = (PBYTE)Alert;
            Exchange->ResponseSize = sizeof(*Alert);
            Exchange->State = TsLicenseSendLicense;
            return TS_LS_OK;

        case TsLicenseLicenseSent:
            Complete = (PULONG)CoTaskMemAlloc(sizeof(*Complete));
            if (!Complete)
                return TS_LS_NO_MEMORY;

            *Complete = TS_LICENSE_COMPLETE_VALID;
            Exchange->Response = (PBYTE)Complete;
            Exchange->ResponseSize = sizeof(*Complete);
            Exchange->State = TsLicenseComplete;
            return TS_LS_OK;

        default:
            return TS_LS_BAD_STATE;
    }
}

/**
 * @brief
 * Runs the licensing policy for the current state. On return ClientError
 * holds what the client is told, zero when the step went fine.
 */
HRESULT
TsLicenseStep(
    _Inout_ PTS_LICENSE_EXCHANGE Exchange)
{
    ULONG Status;

    Status = TsDefaultPolicyStep(Exchange);
    Exchange->ClientError = TsLicenseClientError(Status);

    if (Status != TS_LS_OK)
    {
        DPRINT1("termsrv: licensing step %lu failed with status %lu\n", (ULONG)Exchange->State, Status);
        return E_FAIL;
    }

    return S_OK;
}

/* The state the exchange moves to once the protocol did its part */
TS_LICENSE_STATE
TsLicenseNextState(
    _In_ TS_LICENSE_STATE State)
{
    switch (State)
    {
        case TsLicenseQueryCapabilities:
            return TsLicenseCapabilitiesObtained;
        case TsLicenseSendLicense:
            return TsLicenseLicenseSent;
        case TsLicenseRequestLicense:
            return TsLicenseLicenseObtained;
        case TsLicenseComplete:
            return TsLicenseComplete;
        default:
            return TsLicenseInvalid;
    }
}

VOID
TsLicenseFreeExchange(
    _Inout_ PTS_LICENSE_EXCHANGE Exchange)
{
    if (Exchange->ClientData)
        CoTaskMemFree(Exchange->ClientData);
    if (Exchange->Response)
        CoTaskMemFree(Exchange->Response);

    Exchange->ClientData = NULL;
    Exchange->ClientDataSize = 0;
    Exchange->Response = NULL;
    Exchange->ResponseSize = 0;
}
