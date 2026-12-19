/*
 * PROJECT:     Authentication Package DLL
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Security Account Manager (SAM) related functions
 * COPYRIGHT:   Copyright 2013 Eric Kohl <eric.kohl@reactos.org>
 */

#include "precomp.h"

#include "wine/debug.h"
WINE_DEFAULT_DEBUG_CHANNEL(msv1_0_sam);


static
NTSTATUS
GetAccountDomainSid(
    _In_ PRPC_SID *Sid)
{
    LSAPR_HANDLE PolicyHandle = NULL;
    PLSAPR_POLICY_INFORMATION PolicyInfo = NULL;
    ULONG Length = 0;
    NTSTATUS Status;

    Status = LsaIOpenPolicyTrusted(&PolicyHandle);
    if (!NT_SUCCESS(Status))
    {
        TRACE("LsaIOpenPolicyTrusted() failed (Status 0x%08lx)\n", Status);
        return Status;
    }

    Status = LsarQueryInformationPolicy(PolicyHandle,
                                        PolicyAccountDomainInformation,
                                        &PolicyInfo);
    if (!NT_SUCCESS(Status))
    {
        TRACE("LsarQueryInformationPolicy() failed (Status 0x%08lx)\n", Status);
        goto done;
    }

    Length = RtlLengthSid(PolicyInfo->PolicyAccountDomainInfo.Sid);

    *Sid = RtlAllocateHeap(RtlGetProcessHeap(), 0, Length);
    if (*Sid == NULL)
    {
        ERR("Failed to allocate SID\n");
        Status = STATUS_INSUFFICIENT_RESOURCES;
        goto done;
    }

    memcpy(*Sid, PolicyInfo->PolicyAccountDomainInfo.Sid, Length);

done:
    if (PolicyInfo != NULL)
        LsaIFree_LSAPR_POLICY_INFORMATION(PolicyAccountDomainInformation,
                                          PolicyInfo);

    if (PolicyHandle != NULL)
        LsarClose(&PolicyHandle);

    return Status;
}

/* NT hash of the empty password */
static const UCHAR MsvpBlankNtHash[NTLM_HASH_LENGTH] =
{
    0x31, 0xD6, 0xCF, 0xE0, 0xD1, 0x6A, 0xE9, 0x31,
    0xB7, 0x3C, 0x59, 0xD7, 0xE0, 0xC0, 0x89, 0xC0
};


static
BOOLEAN
MsvpLimitBlankPasswordUse(VOID)
{
    HKEY Key;
    DWORD Value = 1;
    DWORD Size = sizeof(Value);
    DWORD Type;

    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                      L"SYSTEM\\CurrentControlSet\\Control\\Lsa",
                      0,
                      KEY_QUERY_VALUE,
                      &Key) != ERROR_SUCCESS)
    {
        return TRUE;
    }

    if (RegQueryValueExW(Key, L"LimitBlankPasswordUse", NULL, &Type, (LPBYTE)&Value, &Size) != ERROR_SUCCESS ||
        Type != REG_DWORD)
    {
        Value = 1;
    }

    RegCloseKey(Key);
    return Value != 0;
}


/* Checks an NTLMv2 or LMv2 proof; the proof covers the server challenge and the client data */
static
BOOLEAN
MsvpCheckV2Proof(
    _In_reads_bytes_(NTLM_HASH_LENGTH) const UCHAR *NtHash,
    _In_ PUNICODE_STRING UserName,
    _In_ PUNICODE_STRING Domain,
    _In_reads_bytes_(MSV1_0_CHALLENGE_LENGTH) const UCHAR *ServerChallenge,
    _In_reads_bytes_(Length) const UCHAR *Response,
    _In_ ULONG Length,
    _Out_writes_bytes_(NTLM_HASH_LENGTH) PUCHAR SessionKey)
{
    NTLM_HMAC_MD5 Hmac;
    UCHAR ResponseKey[NTLM_HASH_LENGTH];
    UCHAR Proof[NTLM_HASH_LENGTH];
    BOOLEAN Match;

    if (!NT_SUCCESS(NtlmComputeResponseKeyV2(NtHash, UserName, Domain, ResponseKey)))
        return FALSE;

    NtlmHmacMd5Init(&Hmac, ResponseKey, sizeof(ResponseKey));
    NtlmHmacMd5Update(&Hmac, ServerChallenge, MSV1_0_CHALLENGE_LENGTH);
    NtlmHmacMd5Update(&Hmac, Response + NTLM_HASH_LENGTH, Length - NTLM_HASH_LENGTH);
    NtlmHmacMd5Final(&Hmac, Proof);

    Match = RtlEqualMemory(Proof, Response, sizeof(Proof));
    if (Match)
        NtlmHmacMd5(ResponseKey, sizeof(ResponseKey), Proof, sizeof(Proof), SessionKey);

    RtlSecureZeroMemory(ResponseKey, sizeof(ResponseKey));
    return Match;
}


/**
 * @brief Validates the challenge response of a network logon against the SAM hashes.
 *
 * Fills in the user and LAN Manager session keys on success.
 */
static
NTSTATUS
MsvpCheckNetworkResponse(
    _Inout_ PLSA_SAM_PWD_DATA PwdData,
    _In_ PSAMPR_USER_INFO_BUFFER UserInfo)
{
    PMSV1_0_LM20_LOGON LogonInfo = PwdData->LogonInfo;
    PSTRING NtResponse = &LogonInfo->CaseSensitiveChallengeResponse;
    PSTRING LmResponse = &LogonInfo->CaseInsensitiveChallengeResponse;
    UNICODE_STRING EmptyDomain = {0, 0, NULL};
    PUNICODE_STRING Domains[2];
    UCHAR NtHash[NTLM_HASH_LENGTH];
    UCHAR LmHash[NTLM_HASH_LENGTH];
    UCHAR SessionKey[NTLM_HASH_LENGTH];
    UCHAR BaseKey[NTLM_HASH_LENGTH];
    UCHAR Challenge[MSV1_0_CHALLENGE_LENGTH];
    UCHAR Expected[24];
    UCHAR Digest[16];
    NTLM_MD5 Md5;
    BOOLEAN HasLm = FALSE;
    BOOLEAN Valid = FALSE;
    ULONG Index;

    Domains[0] = &LogonInfo->LogonDomainName;
    Domains[1] = &EmptyDomain;

    if (UserInfo->All.NtPasswordPresent && UserInfo->All.NtOwfPassword.Length >= NTLM_HASH_LENGTH)
        RtlCopyMemory(NtHash, UserInfo->All.NtOwfPassword.Buffer, sizeof(NtHash));
    else
        RtlCopyMemory(NtHash, MsvpBlankNtHash, sizeof(NtHash));

    if (UserInfo->All.LmPasswordPresent && UserInfo->All.LmOwfPassword.Length >= NTLM_HASH_LENGTH)
    {
        RtlCopyMemory(LmHash, UserInfo->All.LmOwfPassword.Buffer, sizeof(LmHash));
        HasLm = TRUE;
    }

    RtlZeroMemory(SessionKey, sizeof(SessionKey));

    if (NtResponse->Length > 24)
    {
        /* NTLMv2: the client blob follows the 16 byte proof */
        if (NtResponse->Length >= NTLM_HASH_LENGTH + sizeof(NTLM_CLIENT_BLOB))
        {
            for (Index = 0; Index < ARRAYSIZE(Domains) && !Valid; Index++)
            {
                if (Index != 0 && Domains[0]->Length == 0)
                    break;

                Valid = MsvpCheckV2Proof(NtHash,
                                         &LogonInfo->UserName,
                                         Domains[Index],
                                         LogonInfo->ChallengeToClient,
                                         (PUCHAR)NtResponse->Buffer,
                                         NtResponse->Length,
                                         SessionKey);
            }
        }
    }
    else if (NtResponse->Length == 24)
    {
        RtlCopyMemory(Challenge, LogonInfo->ChallengeToClient, sizeof(Challenge));

        /* Extended session security mixes the client challenge in */
        if ((LogonInfo->ParameterControl & MSV1_0_USE_CLIENT_CHALLENGE) &&
            LmResponse->Length >= MSV1_0_CHALLENGE_LENGTH)
        {
            NtlmMd5Init(&Md5);
            NtlmMd5Update(&Md5, LogonInfo->ChallengeToClient, MSV1_0_CHALLENGE_LENGTH);
            NtlmMd5Update(&Md5, LmResponse->Buffer, MSV1_0_CHALLENGE_LENGTH);
            NtlmMd5Final(&Md5, Digest);
            RtlCopyMemory(Challenge, Digest, sizeof(Challenge));
        }

        if (NT_SUCCESS(SystemFunction008(Challenge, NtHash, Expected)) &&
            RtlEqualMemory(Expected, NtResponse->Buffer, sizeof(Expected)))
        {
            Valid = TRUE;
            NtlmMd4(NtHash, sizeof(NtHash), BaseKey);

            if (!RtlEqualMemory(Challenge, LogonInfo->ChallengeToClient, sizeof(Challenge)))
            {
                NTLM_HMAC_MD5 Hmac;

                NtlmHmacMd5Init(&Hmac, BaseKey, sizeof(BaseKey));
                NtlmHmacMd5Update(&Hmac, LogonInfo->ChallengeToClient, MSV1_0_CHALLENGE_LENGTH);
                NtlmHmacMd5Update(&Hmac, LmResponse->Buffer, MSV1_0_CHALLENGE_LENGTH);
                NtlmHmacMd5Final(&Hmac, SessionKey);
            }
            else
            {
                RtlCopyMemory(SessionKey, BaseKey, sizeof(SessionKey));
            }

            if (HasLm)
                RtlCopyMemory(&PwdData->LanmanSessionKey, LmHash, sizeof(PwdData->LanmanSessionKey));
        }
    }
    else if (NtResponse->Length == 0 && LmResponse->Length == 24)
    {
        /* LMv2 alone */
        for (Index = 0; Index < ARRAYSIZE(Domains) && !Valid; Index++)
        {
            if (Index != 0 && Domains[0]->Length == 0)
                break;

            Valid = MsvpCheckV2Proof(NtHash,
                                     &LogonInfo->UserName,
                                     Domains[Index],
                                     LogonInfo->ChallengeToClient,
                                     (PUCHAR)LmResponse->Buffer,
                                     LmResponse->Length,
                                     SessionKey);
        }
    }

    RtlSecureZeroMemory(LmHash, sizeof(LmHash));
    RtlSecureZeroMemory(BaseKey, sizeof(BaseKey));

    if (!Valid)
    {
        RtlSecureZeroMemory(NtHash, sizeof(NtHash));
        return STATUS_WRONG_PASSWORD;
    }

    RtlCopyMemory(&PwdData->UserSessionKey, SessionKey, sizeof(PwdData->UserSessionKey));
    PwdData->LogonType = NetLogonNtKey;
    RtlSecureZeroMemory(SessionKey, sizeof(SessionKey));

    /* Blank passwords are for console logons only */
    Valid = RtlEqualMemory(NtHash, MsvpBlankNtHash, sizeof(NtHash));
    RtlSecureZeroMemory(NtHash, sizeof(NtHash));
    if (Valid && MsvpLimitBlankPasswordUse())
        return STATUS_ACCOUNT_RESTRICTION;

    return STATUS_SUCCESS;
}


static
NTSTATUS
MsvpCheckPassword(
    _In_ PLSA_SAM_PWD_DATA UserPwdData,
    _In_ PSAMPR_USER_INFO_BUFFER UserInfo)
{
    ENCRYPTED_NT_OWF_PASSWORD UserNtPassword;
    ENCRYPTED_LM_OWF_PASSWORD UserLmPassword;
    BOOLEAN UserLmPasswordPresent = FALSE;
    BOOLEAN UserNtPasswordPresent = FALSE;
    OEM_STRING LmPwdString;
    CHAR LmPwdBuffer[15];
    NTSTATUS Status;

    TRACE("(%p %p)\n", UserPwdData, UserInfo);

    if (UserPwdData->IsNetwork)
        return MsvpCheckNetworkResponse(UserPwdData, UserInfo);

    /* Calculate the LM password and hash for the users password */
    LmPwdString.Length = 15;
    LmPwdString.MaximumLength = 15;
    LmPwdString.Buffer = LmPwdBuffer;
    ZeroMemory(LmPwdString.Buffer, LmPwdString.MaximumLength);

    Status = RtlUpcaseUnicodeStringToOemString(&LmPwdString,
                                               UserPwdData->PlainPwd,
                                               FALSE);
    if (NT_SUCCESS(Status))
    {
        /* Calculate the LM hash value of the users password */
        Status = SystemFunction006(LmPwdString.Buffer,
                                   (LPSTR)&UserLmPassword);
        if (NT_SUCCESS(Status))
        {
            UserLmPasswordPresent = TRUE;
        }
    }

    /* Calculate the NT hash of the users password */
    Status = SystemFunction007(UserPwdData->PlainPwd,
                               (LPBYTE)&UserNtPassword);
    if (NT_SUCCESS(Status))
    {
        UserNtPasswordPresent = TRUE;
    }

    Status = STATUS_WRONG_PASSWORD;

    /* Succeed, if no password has been set */
    if (UserInfo->All.NtPasswordPresent == FALSE &&
        UserInfo->All.LmPasswordPresent == FALSE)
    {
        TRACE("No password check!\n");
        Status = STATUS_SUCCESS;
        goto done;
    }

    /* Succeed, if NT password matches */
    if (UserNtPasswordPresent && UserInfo->All.NtPasswordPresent)
    {
        TRACE("Check NT password hashes:\n");
        if (RtlEqualMemory(&UserNtPassword,
                           UserInfo->All.NtOwfPassword.Buffer,
                           sizeof(ENCRYPTED_NT_OWF_PASSWORD)))
        {
            TRACE("  success!\n");
            Status = STATUS_SUCCESS;
            goto done;
        }

        TRACE("  failed!\n");
    }

    /* Succeed, if LM password matches */
    if (UserLmPasswordPresent && UserInfo->All.LmPasswordPresent)
    {
        TRACE("Check LM password hashes:\n");
        if (RtlEqualMemory(&UserLmPassword,
                           UserInfo->All.LmOwfPassword.Buffer,
                           sizeof(ENCRYPTED_LM_OWF_PASSWORD)))
        {
            TRACE("  success!\n");
            Status = STATUS_SUCCESS;
            goto done;
        }
        TRACE("  failed!\n");
    }

done:
    return Status;
}


static
bool
MsvpCheckLogonHours(
    _In_ PSAMPR_LOGON_HOURS LogonHours,
    _In_ LARGE_INTEGER LogonTime)
{
#if 0
    LARGE_INTEGER LocalLogonTime;
    TIME_FIELDS TimeFields;
    USHORT MinutesPerUnit, Offset;
    bool bFound;

    FIXME("MsvpCheckLogonHours(%p %llx)\n", LogonHours, LogonTime);

    if (LogonHours->UnitsPerWeek == 0 || LogonHours->LogonHours == NULL)
    {
        FIXME("No logon hours!\n");
        return true;
    }

    RtlSystemTimeToLocalTime(&LogonTime, &LocalLogonTime);
    RtlTimeToTimeFields(&LocalLogonTime, &TimeFields);

    FIXME("UnitsPerWeek: %u\n", LogonHours->UnitsPerWeek);
    MinutesPerUnit = 10080 / LogonHours->UnitsPerWeek;

    Offset = ((TimeFields.Weekday * 24 + TimeFields.Hour) * 60 + TimeFields.Minute) / MinutesPerUnit;
    FIXME("Offset: %us\n", Offset);

    bFound = (bool)(LogonHours->LogonHours[Offset / 8] & (1 << (Offset % 8)));
    FIXME("Logon permitted: %s\n", bFound ? "Yes" : "No");

    return bFound;
#endif
    return true;
}


static
bool
MsvpCheckWorkstations(
    _In_ PRPC_UNICODE_STRING WorkStations,
    _In_ PWSTR ComputerName)
{
    PWSTR pStart, pEnd;
    bool bFound = false;

    TRACE("MsvpCheckWorkstations(%p %S)\n", WorkStations, ComputerName);

    if (WorkStations->Length == 0 || WorkStations->Buffer == NULL)
    {
        TRACE("No workstations!\n");
        return true;
    }

    TRACE("Workstations: %wZ\n", WorkStations);

    pStart = WorkStations->Buffer;
    for (;;)
    {
        pEnd = wcschr(pStart, L',');
        if (pEnd != NULL)
            *pEnd = UNICODE_NULL;

        TRACE("Comparing '%S' and '%S'\n", ComputerName, pStart);
        if (_wcsicmp(ComputerName, pStart) == 0)
        {
            bFound = true;
            if (pEnd != NULL)
                *pEnd = L',';
            break;
        }

        if (pEnd == NULL)
            break;

        *pEnd = L',';
        pStart = pEnd + 1;
    }

    TRACE("Found allowed workstation: %s\n", (bFound) ? "Yes" : "No");

    return bFound;
}


static
NTSTATUS
SamValidateNormalUser(
    _In_ PUNICODE_STRING UserName,
    _In_ PLSA_SAM_PWD_DATA PwdData,
    _In_ PUNICODE_STRING ComputerName,
    _Out_ PRPC_SID* AccountDomainSidPtr,
    _Out_ SAMPR_HANDLE* UserHandlePtr,
    _Out_ PSAMPR_USER_INFO_BUFFER* UserInfoPtr,
    _Out_ PNTSTATUS SubStatus)
{
    NTSTATUS Status;
    SAMPR_HANDLE ServerHandle = NULL;
    SAMPR_HANDLE DomainHandle = NULL;
    PRPC_SID AccountDomainSid;
    RPC_UNICODE_STRING Names[1];
    SAMPR_HANDLE UserHandle = NULL;
    SAMPR_ULONG_ARRAY RelativeIds = {0, NULL};
    SAMPR_ULONG_ARRAY Use = {0, NULL};
    PSAMPR_USER_INFO_BUFFER UserInfo = NULL;
    LARGE_INTEGER LogonTime;

    /* Get the logon time */
    NtQuerySystemTime(&LogonTime);

    /* Get the account domain SID */
    Status = GetAccountDomainSid(&AccountDomainSid);
    if (!NT_SUCCESS(Status))
    {
        ERR("GetAccountDomainSid() failed (Status 0x%08lx)\n", Status);
        return Status;
    }

    /* Connect to the SAM server */
    Status = SamIConnect(NULL, &ServerHandle, SAM_SERVER_CONNECT | SAM_SERVER_LOOKUP_DOMAIN, TRUE);
    if (!NT_SUCCESS(Status))
    {
        TRACE("SamIConnect() failed (Status 0x%08lx)\n", Status);
        goto done;
    }

    /* Open the account domain */
    Status = SamrOpenDomain(ServerHandle, DOMAIN_LOOKUP, AccountDomainSid, &DomainHandle);
    if (!NT_SUCCESS(Status))
    {
        ERR("SamrOpenDomain failed (Status %08lx)\n", Status);
        goto done;
    }

    Names[0].Length = UserName->Length;
    Names[0].MaximumLength = UserName->MaximumLength;
    Names[0].Buffer = UserName->Buffer;

    /* Try to get the RID for the user name */
    Status = SamrLookupNamesInDomain(DomainHandle, 1, Names, &RelativeIds, &Use);
    if (!NT_SUCCESS(Status))
    {
        ERR("SamrLookupNamesInDomain(%wZ) failed (Status %08lx)\n", UserName, Status);
        Status = STATUS_NO_SUCH_USER;
        // FIXME: Try without domain?
        goto done;
    }

    /* Fail, if it is not a user account */
    if (Use.Element[0] != SidTypeUser)
    {
        ERR("Account is not a user account!\n");
        Status = STATUS_NO_SUCH_USER;
        goto done;
    }

    /* Open the user object */
    Status = SamrOpenUser(DomainHandle,
                          USER_READ_GENERAL | USER_READ_LOGON |
                          USER_READ_ACCOUNT | USER_READ_PREFERENCES, /* FIXME */
                          RelativeIds.Element[0],
                          &UserHandle);
    if (!NT_SUCCESS(Status))
    {
        ERR("SamrOpenUser failed (Status %08lx)\n", Status);
        goto done;
    }

    Status = SamrQueryInformationUser(UserHandle, UserAllInformation, &UserInfo);
    if (!NT_SUCCESS(Status))
    {
        ERR("SamrQueryInformationUser failed (Status %08lx)\n", Status);
        goto done;
    }

    TRACE("UserName: %wZ\n", &UserInfo->All.UserName);

    /* Check the password */
    if (!PwdData->IsS4U &&
        (PwdData->IsNetwork || (UserInfo->All.UserAccountControl & USER_PASSWORD_NOT_REQUIRED) == 0))
    {
        Status = MsvpCheckPassword(PwdData, UserInfo);
        if (!NT_SUCCESS(Status))
        {
            ERR("MsvpCheckPassword failed (Status %08lx)\n", Status);
            goto done;
        }
    }

    /* Check account restrictions for non-administrator accounts */
    if (RelativeIds.Element[0] != DOMAIN_USER_RID_ADMIN)
    {
        /* Check if the account has been disabled */
        if (UserInfo->All.UserAccountControl & USER_ACCOUNT_DISABLED)
        {
            ERR("Account disabled!\n");
            *SubStatus = STATUS_ACCOUNT_DISABLED;
            Status = STATUS_ACCOUNT_RESTRICTION;
            goto done;
        }

        /* Check if the account has been locked */
        if (UserInfo->All.UserAccountControl & USER_ACCOUNT_AUTO_LOCKED)
        {
            ERR("Account locked!\n");
            *SubStatus = STATUS_ACCOUNT_LOCKED_OUT;
            Status = STATUS_ACCOUNT_RESTRICTION;
            goto done;
        }

        /* Check if the account expired */
        if (LogonTime.QuadPart >= *(UINT64*)&UserInfo->All.AccountExpires)
        {
            ERR("Account expired!\n");
            *SubStatus = STATUS_ACCOUNT_EXPIRED;
            Status = STATUS_ACCOUNT_RESTRICTION;
            goto done;
        }

        /* Check if the password expired */
        if (!PwdData->IsS4U &&
            LogonTime.QuadPart >= *(UINT64*)&UserInfo->All.PasswordMustChange)
        {
            ERR("Password expired!\n");
            if (*(UINT64*)&UserInfo->All.PasswordLastSet == 0)
                *SubStatus = STATUS_PASSWORD_MUST_CHANGE;
            else
                *SubStatus = STATUS_PASSWORD_EXPIRED;

            Status = STATUS_ACCOUNT_RESTRICTION;
            goto done;
        }

        /* Check logon hours */
        if ((!PwdData->IsS4U || PwdData->S4UCheckLogonHours) &&
            !MsvpCheckLogonHours(&UserInfo->All.LogonHours, LogonTime))
        {
            ERR("Invalid logon hours!\n");
            *SubStatus = STATUS_INVALID_LOGON_HOURS;
            Status = STATUS_ACCOUNT_RESTRICTION;
            goto done;
        }

        /* Check workstations */
        if (!MsvpCheckWorkstations(&UserInfo->All.WorkStations, ComputerName->Buffer))
        {
            ERR("Invalid workstation!\n");
            *SubStatus = STATUS_INVALID_WORKSTATION;
            Status = STATUS_ACCOUNT_RESTRICTION;
            goto done;
        }
    }
done:
    if (NT_SUCCESS(Status))
    {
        *UserHandlePtr = UserHandle;
        *AccountDomainSidPtr = AccountDomainSid;
        *UserInfoPtr = UserInfo;
    }
    else
    {
        if (AccountDomainSid != NULL)
            RtlFreeHeap(RtlGetProcessHeap(), 0, AccountDomainSid);

        if (UserHandle != NULL)
            SamrCloseHandle(&UserHandle);

        SamIFree_SAMPR_USER_INFO_BUFFER(UserInfo,
                                        UserAllInformation);
    }

    SamIFree_SAMPR_ULONG_ARRAY(&RelativeIds);
    SamIFree_SAMPR_ULONG_ARRAY(&Use);

    if (DomainHandle != NULL)
        SamrCloseHandle(&DomainHandle);

    if (ServerHandle != NULL)
        SamrCloseHandle(&ServerHandle);

    return Status;
}


NTSTATUS
SamValidateUser(
    _In_ SECURITY_LOGON_TYPE LogonType,
    _In_ PUNICODE_STRING LogonUserName,
    _In_ PUNICODE_STRING LogonDomain,
    _In_ PLSA_SAM_PWD_DATA LogonPwdData,
    _In_ PUNICODE_STRING ComputerName,
    _Out_ PRPC_SID* AccountDomainSidPtr,
    _Out_ SAMPR_HANDLE* UserHandlePtr,
    _Out_ PSAMPR_USER_INFO_BUFFER* UserInfoPtr,
    _Out_ PNTSTATUS SubStatus)
{
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(LogonType);
    UNREFERENCED_PARAMETER(LogonDomain);

    *UserInfoPtr = NULL;
    *SubStatus = STATUS_SUCCESS;

    /* A workgroup machine checks every name against its own account domain */
    Status = SamValidateNormalUser(LogonUserName,
                                   LogonPwdData,
                                   ComputerName,
                                   AccountDomainSidPtr,
                                   UserHandlePtr,
                                   UserInfoPtr,
                                   SubStatus);
    if (!NT_SUCCESS(Status))
        ERR("SamValidateNormalUser() failed (Status 0x%08lx)\n", Status);

    return Status;
}
