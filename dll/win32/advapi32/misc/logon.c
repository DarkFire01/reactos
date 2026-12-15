/*
 * COPYRIGHT:   See COPYING in the top level directory
 * PROJECT:     ReactOS system libraries
 * FILE:        lib/advapi32/misc/logon.c
 * PURPOSE:     Logon functions
 * PROGRAMMER:  Eric Kohl
 */

#include <advapi32.h>
WINE_DEFAULT_DEBUG_CHANNEL(advapi);

/* FUNCTIONS ***************************************************************/

/**
 * @brief
 * Creates a default security descriptor that is going
 * to be used by both the newly created process and thread
 * by a call to CreateProcessAsUserA/W. This descriptor also
 * serves for the newly duplicated token object that is going
 * to be set for the token which acts as the main user.
 *
 * @param[in] TokenHandle
 * A handle to a token. The function will use this token to
 * query security details such as the owner and primary group
 * associated with the security context of this token. The
 * obtained information will then be assigned to the security
 * descriptor.
 *
 * @param[out] Sd
 * A pointer to an allocated security descriptor that is given
 * to the caller.
 *
 * @return
 * Return TRUE if the security descriptor has been successfully
 * created, FALSE otherwise.
 *
 * @remarks
 * When a process is created on behald of the user's security context
 * this user will be the owner and responsible for that process. Whatever
 * objects created or stuff done within the process space is at the
 * discretion of the user, that is, further objects created are in
 * charge by the user himself as is the owner of the process.
 *
 * !!!NOTE!!! -- On Windows the security descriptor is created by using
 * CreatePrivateObjectSecurity(Ex) API call. Whilst the way the security
 * descriptor is created in our end is not wrong per se, this function
 * serves a placeholder until CreatePrivateObjectSecurity is implemented.
 */
static
BOOL
CreateDefaultProcessSecurityCommon(
    _In_ HANDLE TokenHandle,
    _Out_ PSECURITY_DESCRIPTOR *Sd)
{
    NTSTATUS Status;
    BOOL Success;
    PACL Dacl;
    PTOKEN_OWNER OwnerOfToken;
    PTOKEN_PRIMARY_GROUP PrimaryGroupOfToken;
    SECURITY_DESCRIPTOR AbsoluteSd;
    ULONG DaclSize, TokenOwnerSize, PrimaryGroupSize, RelativeSDSize = 0;
    PSID OwnerSid = NULL, SystemSid = NULL, PrimaryGroupSid = NULL;
    PSECURITY_DESCRIPTOR RelativeSD = NULL;
    static SID_IDENTIFIER_AUTHORITY NtAuthority = {SECURITY_NT_AUTHORITY};

    /*
     * Since we do not know how much space
     * is needed to allocate the buffer to
     * hold the token owner, first we must
     * query the exact size.
     */
    Status = NtQueryInformationToken(TokenHandle,
                                     TokenOwner,
                                     NULL,
                                     0,
                                     &TokenOwnerSize);
    if (Status != STATUS_BUFFER_TOO_SMALL)
    {
        ERR("CreateDefaultProcessSecurityCommon(): Unexpected status code returned, must be STATUS_BUFFER_TOO_SMALL (Status 0x%08lx)\n", Status);
        return FALSE;
    }

    /* We have the required space size, allocate the buffer now */
    OwnerOfToken = RtlAllocateHeap(RtlGetProcessHeap(),
                                   HEAP_ZERO_MEMORY,
                                   TokenOwnerSize);
    if (OwnerOfToken == NULL)
    {
        ERR("CreateDefaultProcessSecurityCommon(): Failed to allocate buffer for token owner\n");
        return FALSE;
    }

    /* Now query the token owner */
    Status = NtQueryInformationToken(TokenHandle,
                                     TokenOwner,
                                     OwnerOfToken,
                                     TokenOwnerSize,
                                     &TokenOwnerSize);
    if (!NT_SUCCESS(Status))
    {
        ERR("CreateDefaultProcessSecurityCommon(): Failed to query the token owner (Status 0x%08lx)\n", Status);
        Success = FALSE;
        goto Quit;
    }

    /* Do the same process but for the primary group now */
    Status = NtQueryInformationToken(TokenHandle,
                                     TokenPrimaryGroup,
                                     NULL,
                                     0,
                                     &PrimaryGroupSize);
    if (Status != STATUS_BUFFER_TOO_SMALL)
    {
        ERR("CreateDefaultProcessSecurityCommon(): Unexpected status code returned, must be STATUS_BUFFER_TOO_SMALL (Status 0x%08lx)\n", Status);
        Success = FALSE;
        goto Quit;
    }

    /* Allocate the buffer */
    PrimaryGroupOfToken = RtlAllocateHeap(RtlGetProcessHeap(),
                                          HEAP_ZERO_MEMORY,
                                          PrimaryGroupSize);
    if (PrimaryGroupOfToken == NULL)
    {
        ERR("CreateDefaultProcessSecurityCommon(): Failed to allocate buffer for primary group token\n");
        Success = FALSE;
        goto Quit;
    }

    /* Query the primary group now */
    Status = NtQueryInformationToken(TokenHandle,
                                     TokenPrimaryGroup,
                                     PrimaryGroupOfToken,
                                     PrimaryGroupSize,
                                     &PrimaryGroupSize);
    if (!NT_SUCCESS(Status))
    {
        ERR("CreateDefaultProcessSecurityCommon(): Failed to query the token owner (Status 0x%08lx)\n", Status);
        Success = FALSE;
        goto Quit;
    }

    /* Create the SYSTEM SID */
    if (!AllocateAndInitializeSid(&NtAuthority,
                                  1,
                                  SECURITY_LOCAL_SYSTEM_RID,
                                  0, 0, 0, 0, 0, 0, 0,
                                  &SystemSid))
    {
        ERR("CreateDefaultProcessSecurityCommon(): Failed to create Local System SID (error %lu)\n", GetLastError());
        Success = FALSE;
        goto Quit;
    }

    /* Cache the token owner and primary group SID */
    OwnerSid = OwnerOfToken->Owner;
    PrimaryGroupSid = PrimaryGroupOfToken->PrimaryGroup;

    /* Set up the DACL size */
    DaclSize = sizeof(ACL) +
               sizeof(ACCESS_ALLOWED_ACE) + GetLengthSid(OwnerSid) +
               sizeof(ACCESS_ALLOWED_ACE) + GetLengthSid(SystemSid);

    /* Allocate buffer for the DACL */
    Dacl = RtlAllocateHeap(RtlGetProcessHeap(),
                           HEAP_ZERO_MEMORY,
                           DaclSize);
    if (Dacl == NULL)
    {
        ERR("CreateDefaultProcessSecurityCommon(): Failed to allocate buffer for DACL\n");
        Success = FALSE;
        goto Quit;
    }

    /* Initialize the DACL */
    if (!InitializeAcl(Dacl, DaclSize, ACL_REVISION))
    {
        ERR("CreateDefaultProcessSecurityCommon(): Failed to initialize DACL (error %lu)\n", GetLastError());
        Success = FALSE;
        goto Quit;
    }

    /* Give full powers to the owner */
    if (!AddAccessAllowedAce(Dacl,
                             ACL_REVISION,
                             GENERIC_ALL,
                             OwnerSid))
    {
        ERR("CreateDefaultProcessSecurityCommon(): Failed to set up ACE for owner (error %lu)\n", GetLastError());
        Success = FALSE;
        goto Quit;
    }

    /* Give full powers to SYSTEM as well */
    if (!AddAccessAllowedAce(Dacl,
                             ACL_REVISION,
                             GENERIC_ALL,
                             SystemSid))
    {
        ERR("CreateDefaultProcessSecurityCommon(): Failed to set up ACE for SYSTEM (error %lu)\n", GetLastError());
        Success = FALSE;
        goto Quit;
    }

    /* Initialize the descriptor in absolute format */
    if (!InitializeSecurityDescriptor(&AbsoluteSd, SECURITY_DESCRIPTOR_REVISION))
    {
        ERR("CreateDefaultProcessSecurityCommon(): Failed to initialize absolute security descriptor (error %lu)\n", GetLastError());
        Success = FALSE;
        goto Quit;
    }

    /* Set the DACL to the security descriptor */
    if (!SetSecurityDescriptorDacl(&AbsoluteSd, TRUE, Dacl, FALSE))
    {
        ERR("CreateDefaultProcessSecurityCommon(): Failed to set up DACL to absolute security descriptor (error %lu)\n", GetLastError());
        Success = FALSE;
        goto Quit;
    }

    /* Set the owner for this descriptor */
    if (!SetSecurityDescriptorOwner(&AbsoluteSd, OwnerSid, FALSE))
    {
        ERR("CreateDefaultProcessSecurityCommon(): Failed to set up owner to absolute security descriptor (error %lu)\n", GetLastError());
        Success = FALSE;
        goto Quit;
    }

    /* Set the primary group for this descriptor */
    if (!SetSecurityDescriptorGroup(&AbsoluteSd, PrimaryGroupSid, FALSE))
    {
        ERR("CreateDefaultProcessSecurityCommon(): Failed to set up group to absolute security descriptor (error %lu)\n", GetLastError());
        Success = FALSE;
        goto Quit;
    }

    /*
     * Determine the exact size space of the absolute
     * descriptor so that we can allocate a buffer
     * to hold the descriptor in a converted self
     * relative format.
     */
    if (MakeSelfRelativeSD(&AbsoluteSd, NULL, &RelativeSDSize) ||
        (GetLastError() != ERROR_INSUFFICIENT_BUFFER))
    {
        ERR("CreateDefaultProcessSecurityCommon(): error %lu, expected ERROR_INSUFFICIENT_BUFFER\n", GetLastError());
        Success = FALSE;
        goto Quit;
    }

    /* Allocate the buffer */
    RelativeSD = RtlAllocateHeap(RtlGetProcessHeap(),
                                 HEAP_ZERO_MEMORY,
                                 RelativeSDSize);
    if (RelativeSD == NULL)
    {
        ERR("CreateDefaultProcessSecurityCommon(): Failed to allocate relative SD\n");
        Success = FALSE;
        goto Quit;
    }

    /* Convert to a self relative format now */
    if (!MakeSelfRelativeSD(&AbsoluteSd, RelativeSD, &RelativeSDSize))
    {
        ERR("CreateDefaultProcessSecurityCommon(): Failed to allocate relative SD (error %lu)\n", GetLastError());
        RtlFreeHeap(RtlGetProcessHeap(), 0, RelativeSD);
        Success = FALSE;
        goto Quit;
    }

    /* Success, give the descriptor to the caller */
    *Sd = RelativeSD;
    Success = TRUE;

Quit:
    /* Free all the stuff we have allocated */
    if (OwnerOfToken != NULL)
        RtlFreeHeap(RtlGetProcessHeap(), 0, OwnerOfToken);

    if (PrimaryGroupOfToken != NULL)
        RtlFreeHeap(RtlGetProcessHeap(), 0, PrimaryGroupOfToken);

    if (SystemSid != NULL)
        FreeSid(SystemSid);

    if (Dacl != NULL)
        RtlFreeHeap(RtlGetProcessHeap(), 0, Dacl);

    return Success;
}


/**
 * @brief
 * Changes the object security information of a process
 * and thread that belongs to the process with new security
 * data, basically by replacing the previous security descriptor
 * with a new one.
 *
 * @param[in] ProcessHandle
 * A handle to a valid process of which security information is
 * to be changed by setting up a new security descriptor.
 *
 * @param[in] ThreadHandle
 * A handle to a valid thread of which security information is
 * to be changed by setting up a new security descriptor.
 *
 * @param[in] ProcessSecurity
 * A pointer to a security descriptor that is for the process.
 *
 * @param[in] ThreadSecurity
 * A pointer to a security descriptor that is for the thread.
 *
 * @return
 * Return TRUE if new security information has been set, FALSE
 * otherwise.
 */
static
BOOL
InsertProcessSecurityCommon(
    _In_ HANDLE ProcessHandle,
    _In_ HANDLE ThreadHandle,
    _In_ PSECURITY_DESCRIPTOR ProcessSecurity,
    _In_ PSECURITY_DESCRIPTOR ThreadSecurity)
{
    /* Set new security data for the process */
    if (!SetKernelObjectSecurity(ProcessHandle,
                                 DACL_SECURITY_INFORMATION | OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION,
                                 ProcessSecurity))
    {
        ERR("InsertProcessSecurityCommon(): Failed to set security for process (error %lu)\n", GetLastError());
        return FALSE;
    }

    /* Set new security data for the thread */
    if (!SetKernelObjectSecurity(ThreadHandle,
                                 DACL_SECURITY_INFORMATION | OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION,
                                 ThreadSecurity))
    {
        ERR("InsertProcessSecurityCommon(): Failed to set security for thread (error %lu)\n", GetLastError());
        return FALSE;
    }

    return TRUE;
}


/* Exported by kernel32 for advapi32, as on Windows */
BOOL
WINAPI
CreateProcessInternalW(
    _In_opt_ HANDLE hUserToken,
    _In_opt_ LPCWSTR lpApplicationName,
    _Inout_opt_ LPWSTR lpCommandLine,
    _In_opt_ LPSECURITY_ATTRIBUTES lpProcessAttributes,
    _In_opt_ LPSECURITY_ATTRIBUTES lpThreadAttributes,
    _In_ BOOL bInheritHandles,
    _In_ DWORD dwCreationFlags,
    _In_opt_ LPVOID lpEnvironment,
    _In_opt_ LPCWSTR lpCurrentDirectory,
    _In_ LPSTARTUPINFOW lpStartupInfo,
    _Out_ LPPROCESS_INFORMATION lpProcessInformation,
    _Out_opt_ PHANDLE hNewToken);

BOOL
WINAPI
CreateProcessInternalA(
    _In_opt_ HANDLE hUserToken,
    _In_opt_ LPCSTR lpApplicationName,
    _Inout_opt_ LPSTR lpCommandLine,
    _In_opt_ LPSECURITY_ATTRIBUTES lpProcessAttributes,
    _In_opt_ LPSECURITY_ATTRIBUTES lpThreadAttributes,
    _In_ BOOL bInheritHandles,
    _In_ DWORD dwCreationFlags,
    _In_opt_ LPVOID lpEnvironment,
    _In_opt_ LPCSTR lpCurrentDirectory,
    _In_ LPSTARTUPINFOA lpStartupInfo,
    _Out_ LPPROCESS_INFORMATION lpProcessInformation,
    _Out_opt_ PHANDLE hNewToken);

/**
 * @brief
 * Finishes a process kernel32 created from the caller's token. kernel32 hands
 * back a token only when it already put one in the process: an AppContainer
 * token it derived from hToken, which stays, or a Safer token, which is then
 * assigned in place of hToken.
 */
static
BOOL
FinishProcessWithNewTokenCommon(
    _In_ HANDLE NewToken,
    _In_ DWORD dwCreationFlags,
    _In_opt_ LPSECURITY_ATTRIBUTES lpProcessAttributes,
    _In_opt_ LPSECURITY_ATTRIBUTES lpThreadAttributes,
    _Inout_ LPPROCESS_INFORMATION lpProcessInformation);

/**
 * @brief
 * Sets a primary token to the newly created process.
 * The primary token that gets assigned to is a token
 * whose security context is associated with the logged
 * in user. For futher documentation information, see
 * Remarks.
 *
 * @param[in] ImpersonateAsSelf
 * If set to TRUE, the function will act on behalf of
 * the calling process by impersonating its security context.
 * Generally the caller will disable impersonation and attempt
 * to act on behalf of the said main process as a first tentative
 * to acquire the needed privilege in order to assign a token
 * to the process. If set to FALSE, the function won't act on behalf
 * of the calling process.
 *
 * @param[in] ProcessHandle
 * A handle to the newly created process. The function will use it
 * as a mean to assign the primary token to this process.
 *
 * @param[in] ThreadHandle
 * A handle to the newly and primary created thread associated with
 * the process.
 *
 * @param[in] DuplicatedTokenHandle
 * A handle to a duplicated access token. This token represents as a primary
 * one, initially duplicated in form as a primary type from an impersonation
 * type.
 *
 * @return
 * STATUS_SUCCESS is returned if token assignment to process succeeded, otherwise
 * a failure NTSTATUS code is returned. A potential failure status code is
 * STATUS_ACCESS_DENIED which means the caller doesn't have enough rights
 * to grant access for primary token assignment to process.
 *
 * @remarks
 * This function acts like an internal helper for CreateProcessAsUserCommon (and as
 * such for CreateProcessAsUserW/A as well) as once a process is created, the
 * function is tasked to assign the security context of the logged in user to
 * that process. However, the rate of success of inserting the token into the
 * process ultimately depends on the caller.
 *
 * The caller will either succeed or fail at acquiring SE_ASSIGNPRIMARYTOKEN_PRIVILEGE
 * privilege depending on the security context of the user. If it's allowed, the caller
 * would generally acquire such privilege immediately but if not, the caller will attempt
 * to do a second try.
 */
static
NTSTATUS
InsertTokenToProcessCommon(
    _In_ BOOL ImpersonateAsSelf,
    _In_ HANDLE ProcessHandle,
    _In_ HANDLE ThreadHandle,
    _In_ HANDLE DuplicatedTokenHandle)
{
    NTSTATUS Status;
    PROCESS_ACCESS_TOKEN AccessToken;
    BOOLEAN PrivilegeSet;
    BOOLEAN HavePrivilege;

    /*
     * Assume the SE_ASSIGNPRIMARYTOKEN_PRIVILEGE
     * privilege hasn't been set.
     */
    PrivilegeSet = FALSE;

    /*
     * The caller asked that we must impersonate as
     * ourselves, that is, we'll be going to impersonate
     * the security context of the calling process. If
     * self impersonation fails then the caller has
     * to do a "rinse and repeat" approach.
     */
    if (ImpersonateAsSelf)
    {
        Status = RtlImpersonateSelf(SecurityImpersonation);
        if (!NT_SUCCESS(Status))
        {
            ERR("RtlImpersonateSelf(SecurityImpersonation) failed, Status 0x%08x\n", Status);
            return Status;
        }
    }

    /*
     * Attempt to acquire the process primary token assignment privilege
     * in case we actually need it.
     * The call will either succeed or fail when the caller has (or has not)
     * enough rights.
     * The last situation may not be dramatic for us. Indeed it may happen
     * that the user-provided token is a restricted version of the caller's
     * primary token (aka. a "child" token), or both tokens inherit (i.e. are
     * children, and are together "siblings") from a common parent token.
     * In this case the NT kernel allows us to assign the token to the child
     * process without the need for the assignment privilege, which is fine.
     * On the contrary, if the user-provided token is completely arbitrary,
     * then the NT kernel will enforce the presence of the assignment privilege:
     * because we failed (by assumption) to assign the privilege, the process
     * token assignment will fail as required. It is then the job of the
     * caller to manually acquire the necessary privileges.
     */
    Status = RtlAdjustPrivilege(SE_ASSIGNPRIMARYTOKEN_PRIVILEGE,
                                TRUE, TRUE, &PrivilegeSet);
    HavePrivilege = NT_SUCCESS(Status);
    if (!HavePrivilege)
    {
        ERR("RtlAdjustPrivilege(SE_ASSIGNPRIMARYTOKEN_PRIVILEGE) failed, Status 0x%08lx, "
            "attempting to continue without it...\n", Status);
    }

    /*
     * Assign the duplicated token and thread
     * handle to the structure so that we'll
     * use it to assign the primary token
     * to process.
     */
    AccessToken.Token = DuplicatedTokenHandle;
    AccessToken.Thread = ThreadHandle;

    /* Set the new process token */
    Status = NtSetInformationProcess(ProcessHandle,
                                     ProcessAccessToken,
                                     (PVOID)&AccessToken,
                                     sizeof(AccessToken));

    /* Restore the privilege */
    if (HavePrivilege)
    {
        RtlAdjustPrivilege(SE_ASSIGNPRIMARYTOKEN_PRIVILEGE,
                           PrivilegeSet, TRUE, &PrivilegeSet);
    }

    /*
     * Check again if the caller wanted to impersonate
     * as self. If that is the case we must revert this
     * impersonation back.
     */
    if (ImpersonateAsSelf)
    {
        RevertToSelf();
    }

    /*
     * Finally, check if we actually succeeded on assigning
     * a primary token to the process. If we failed, oh well,
     * asta la vista baby e arrivederci. The caller has to do
     * a rinse and repeat approach.
     */
    if (!NT_SUCCESS(Status))
    {
        ERR("Failed to assign primary token to the process (Status 0x%08lx)\n", Status);
        return Status;
    }

    return STATUS_SUCCESS;
}

/**
 * @brief
 * Internal function that serves as a helper for
 * CreateProcessAsUserW/A routines on creating
 * a process within the context of the logged in
 * user.
 *
 * @param[in] hToken
 * A handle to an access token that is associated
 * with the logged in user. If the caller does not
 * submit a token, the helper will immediately quit
 * and return success, and the newly created process
 * will be created upon using the default security
 * context.
 *
 * @param[in] dwCreationFlags
 * Bit masks containing the creation process flags.
 * The function uses this parameter to determine
 * if the process wasn't created in a suspended way
 * and if not the function will resume the main thread.
 *
 * @param[in] lpProcessAttributes
 * A pointer to process attributes. This function uses
 * this parameter to gather the security descriptor,
 * if ever present. If it is, this descriptor takes
 * precedence over the default one when setting
 * new security information to the process.
 *
 * @param[in] lpThreadAttributes
 * A pointer to thread attributes. This function uses
 * this parameter to gather the security descriptor,
 * if ever present. If it is, this descriptor takes
 * precedence over the default one when setting
 * new security information to the thread.
 *
 * @param[in,out] lpProcessInformation
 * A pointer to a structure that contains process creation
 * information data. Such pointer contains the process
 * and thread handles and whatnot.
 *
 * @return
 * Returns TRUE if the helper has successfully assigned
 * the newly created process the user's security context
 * to that process, otherwise FALSE is returned.
 *
 * @remarks
 * In order for the helper function to assign the primary
 * token to the process, it has to do a "rinse and repeat"
 * approach. That is, the helper will stop the impersonation
 * and attempt to assign the token to process by acting
 * on behalf of the main process' security context. If that
 * fails, the function will do a second attempt by doing this
 * but with impersonation enabled instead.
 */
static
BOOL
CreateProcessAsUserCommon(
    _In_opt_ HANDLE hToken,
    _In_ DWORD dwCreationFlags,
    _In_opt_ LPSECURITY_ATTRIBUTES lpProcessAttributes,
    _In_opt_ LPSECURITY_ATTRIBUTES lpThreadAttributes,
    _Inout_ LPPROCESS_INFORMATION lpProcessInformation)
{
    NTSTATUS Status = STATUS_SUCCESS, StatusOnExit;
    BOOL Success;
    OBJECT_ATTRIBUTES ObjectAttributes;
    PSECURITY_DESCRIPTOR DefaultSd = NULL, ProcessSd, ThreadSd;
    HANDLE hTokenDup = NULL;
    HANDLE OriginalImpersonationToken = NULL;
    HANDLE NullToken = NULL;

    if (hToken != NULL)
    {
        /*
         * Impersonation tokens are accepted too, the primary duplicate made
         * below fails for identification level ones.
         */

        /*
         * Open the original token of the calling thread
         * and halt the impersonation for the moment
         * being. The opened thread token will be cached
         * so that we will restore it back when we're done.
         */
        Status = NtOpenThreadToken(NtCurrentThread(),
                                   TOKEN_QUERY | TOKEN_IMPERSONATE,
                                   TRUE,
                                   &OriginalImpersonationToken);
        if (!NT_SUCCESS(Status))
        {
            /* We failed? Does this thread have a token at least? */
            OriginalImpersonationToken = NULL;
            if (Status != STATUS_NO_TOKEN)
            {
                /*
                 * OK so this thread has a token but we
                 * could not open it for whatever reason.
                 * Bail out then.
                 */
                ERR("Failed to open thread token with 0x%08lx\n", Status);
                Success = FALSE;
                goto Quit;
            }
        }
        else
        {
            /* We succeeded, stop the impersonation for now */
            Status = NtSetInformationThread(NtCurrentThread(),
                                            ThreadImpersonationToken,
                                            &NullToken,
                                            sizeof(NullToken));
            if (!NT_SUCCESS(Status))
            {
                ERR("Failed to stop impersonation with 0x%08lx\n", Status);
                Success = FALSE;
                goto Quit;
            }
        }

        /*
         * Create a security descriptor that will be common for the
         * newly created process on behalf of the context user.
         */
        if (!CreateDefaultProcessSecurityCommon(hToken, &DefaultSd))
        {
            ERR("Failed to create common security descriptor for the token for new process\n");
            Success = FALSE;
            goto Quit;
        }

        /*
         * Duplicate the token for this new process. This token
         * object will get a default security descriptor that we
         * have created ourselves in ADVAPI32.
         */
        InitializeObjectAttributes(&ObjectAttributes,
                                   NULL,
                                   0,
                                   NULL,
                                   DefaultSd);
        Status = NtDuplicateToken(hToken,
                                  0,
                                  &ObjectAttributes,
                                  FALSE,
                                  TokenPrimary,
                                  &hTokenDup);
        if (!NT_SUCCESS(Status))
        {
            ERR("NtDuplicateToken() failed, Status 0x%08x\n", Status);
            Success = FALSE;
            goto Quit;
        }

        /*
         * Now it's time to set the primary token into
         * the process. On the first try, do it by
         * impersonating the security context of the
         * calling process (impersonate as self).
         */
        Status = InsertTokenToProcessCommon(TRUE,
                                            lpProcessInformation->hProcess,
                                            lpProcessInformation->hThread,
                                            hTokenDup);
        if (!NT_SUCCESS(Status))
        {
            /*
             * OK, we failed. Our second (and last try) is to not
             * impersonate as self but instead we will try by setting
             * the original impersonation (thread) token and set the
             * primary token to the process through this way. This is
             * what we call -- the "rinse and repeat" approach.
             */
            Status = NtSetInformationThread(NtCurrentThread(),
                                            ThreadImpersonationToken,
                                            &OriginalImpersonationToken,
                                            sizeof(OriginalImpersonationToken));
            if (!NT_SUCCESS(Status))
            {
                ERR("Failed to restore impersonation token for setting process token, Status 0x%08lx\n", Status);
                NtClose(hTokenDup);
                Success = FALSE;
                goto Quit;
            }

            /* Retry again */
            Status = InsertTokenToProcessCommon(FALSE,
                                                lpProcessInformation->hProcess,
                                                lpProcessInformation->hThread,
                                                hTokenDup);
            if (!NT_SUCCESS(Status))
            {
                /* Even the second try failed, bail out... */
                ERR("Failed to insert the primary token into process, Status 0x%08lx\n", Status);
                NtClose(hTokenDup);
                Success = FALSE;
                goto Quit;
            }

            /* All good, now stop impersonation */
            Status = NtSetInformationThread(NtCurrentThread(),
                                            ThreadImpersonationToken,
                                            &NullToken,
                                            sizeof(NullToken));
            if (!NT_SUCCESS(Status))
            {
                ERR("Failed to unset impersonationg token after setting process token, Status 0x%08lx\n", Status);
                NtClose(hTokenDup);
                Success = FALSE;
                goto Quit;
            }
        }

        /*
         * FIXME: As we have successfully set up a primary token to
         * the newly created process, we must set up as well a definite
         * limit of quota charges for this process on the context of
         * this user.
         */

        /*
         * As we have successfully set the token into the process now
         * it is time that we set up new security information for both
         * the process and its thread as well, that is, these securable
         * objects will grant a security descriptor. The security descriptors
         * provided by the caller take precedence so we should use theirs
         * if possible in this case. Otherwise both the process and thread
         * will receive the default security descriptor that we have created
         * ourselves.
         *
         * BEAR IN MIND!!! AT THE MOMENT when these securable objects get new
         * security information, the process (and the thread) can't be opened
         * by the creator anymore as the new owner will take in charge of
         * the process and future objects that are going to be created within
         * the process. For further information in regard of the documentation
         * see https://docs.microsoft.com/en-us/windows/win32/api/processthreadsapi/nf-processthreadsapi-createprocessasuserw.
         */
        if (lpProcessAttributes && lpProcessAttributes->lpSecurityDescriptor)
        {
            ProcessSd = lpProcessAttributes->lpSecurityDescriptor;
        }
        else
        {
            ProcessSd = DefaultSd;
        }

        if (lpThreadAttributes && lpThreadAttributes->lpSecurityDescriptor)
        {
            ThreadSd = lpThreadAttributes->lpSecurityDescriptor;
        }
        else
        {
            ThreadSd = DefaultSd;
        }

        /* Set new security info to the process and thread now */
        if (!InsertProcessSecurityCommon(lpProcessInformation->hProcess,
                                         lpProcessInformation->hThread,
                                         ProcessSd,
                                         ThreadSd))
        {
            ERR("Failed to set new security information for process and thread\n");
            NtClose(hTokenDup);
            Success = FALSE;
            goto Quit;
        }

        /* Close the duplicated token */
        NtClose(hTokenDup);
        Success = TRUE;
    }

    /*
     * If the caller did not supply a token then just declare
     * ourselves as job done. The newly created process will use
     * the default security context at this point anyway.
     */
    TRACE("No token supplied, the process will use default security context\n");
    Success = TRUE;

Quit:
    /*
     * If we successfully opened the thread token before
     * and stopped the impersonation then we have to assign
     * its original token back and close that token we have
     * referenced it.
     */
    if (OriginalImpersonationToken != NULL)
    {
        StatusOnExit = NtSetInformationThread(NtCurrentThread(),
                                              ThreadImpersonationToken,
                                              &OriginalImpersonationToken,
                                              sizeof(OriginalImpersonationToken));

        /*
         * We really must assert ourselves that we successfully
         * set the original token back, otherwise if we fail
         * then something is seriously going wrong....
         * The status code is cached in a separate status
         * variable because we would not want to tamper
         * with the original status code that could have been
         * returned by someone else above in this function code.
         */
        ASSERT(NT_SUCCESS(StatusOnExit));

        /* De-reference it */
        NtClose(OriginalImpersonationToken);
    }

    /* Terminate the process and set the last error status */
    if (!NT_SUCCESS(Status))
    {
        TerminateProcess(lpProcessInformation->hProcess, Status);
        SetLastError(RtlNtStatusToDosError(Status));
    }

    /* Resume the main thread */
    if (!(dwCreationFlags & CREATE_SUSPENDED))
    {
        ResumeThread(lpProcessInformation->hThread);
    }

    /* Free the security descriptor from memory */
    if (DefaultSd != NULL)
    {
        RtlFreeHeap(RtlGetProcessHeap(), 0, DefaultSd);
    }

    return Success;
}

static
BOOL
FinishProcessWithNewTokenCommon(
    _In_ HANDLE NewToken,
    _In_ DWORD dwCreationFlags,
    _In_opt_ LPSECURITY_ATTRIBUTES lpProcessAttributes,
    _In_opt_ LPSECURITY_ATTRIBUTES lpThreadAttributes,
    _Inout_ LPPROCESS_INFORMATION lpProcessInformation)
{
    ULONG IsAppContainer = 0, ReturnLength;
    NTSTATUS Status;
    BOOL Success;

    Status = NtQueryInformationToken(NewToken, TokenIsAppContainer, &IsAppContainer,
                                     sizeof(IsAppContainer), &ReturnLength);
    if (!NT_SUCCESS(Status))
    {
        ERR("NtQueryInformationToken() failed, Status 0x%08x\n", Status);
        NtClose(NewToken);
        TerminateProcess(lpProcessInformation->hProcess, Status);
        SetLastError(RtlNtStatusToDosError(Status));
        return FALSE;
    }

    if (!IsAppContainer)
    {
        Success = CreateProcessAsUserCommon(NewToken, dwCreationFlags, lpProcessAttributes,
                                            lpThreadAttributes, lpProcessInformation);
        NtClose(NewToken);
        return Success;
    }

    NtClose(NewToken);

    /* The process keeps its AppContainer token; only the caller's descriptors are left to apply */
    if ((lpProcessAttributes && lpProcessAttributes->lpSecurityDescriptor &&
         !SetKernelObjectSecurity(lpProcessInformation->hProcess,
                                  DACL_SECURITY_INFORMATION | OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION,
                                  lpProcessAttributes->lpSecurityDescriptor)) ||
        (lpThreadAttributes && lpThreadAttributes->lpSecurityDescriptor &&
         !SetKernelObjectSecurity(lpProcessInformation->hThread,
                                  DACL_SECURITY_INFORMATION | OWNER_SECURITY_INFORMATION | GROUP_SECURITY_INFORMATION,
                                  lpThreadAttributes->lpSecurityDescriptor)))
    {
        ERR("Failed to set the caller's security on the AppContainer process (error %lu)\n", GetLastError());
        TerminateProcess(lpProcessInformation->hProcess, GetLastError());
        return FALSE;
    }

    if (!(dwCreationFlags & CREATE_SUSPENDED))
        ResumeThread(lpProcessInformation->hThread);
    return TRUE;
}


/*
 * @implemented
 */
BOOL
WINAPI
DECLSPEC_HOTPATCH
CreateProcessAsUserA(
    _In_opt_ HANDLE hToken,
    _In_opt_ LPCSTR lpApplicationName,
    _Inout_opt_ LPSTR lpCommandLine,
    _In_opt_ LPSECURITY_ATTRIBUTES lpProcessAttributes,
    _In_opt_ LPSECURITY_ATTRIBUTES lpThreadAttributes,
    _In_ BOOL bInheritHandles,
    _In_ DWORD dwCreationFlags,
    _In_opt_ LPVOID lpEnvironment,
    _In_opt_ LPCSTR lpCurrentDirectory,
    _In_ LPSTARTUPINFOA lpStartupInfo,
    _Out_ LPPROCESS_INFORMATION lpProcessInformation)
{
    HANDLE NewToken = NULL;

    TRACE("%p %s %s %p %p %d 0x%08x %p %s %p %p\n", hToken, debugstr_a(lpApplicationName),
        debugstr_a(lpCommandLine), lpProcessAttributes, lpThreadAttributes, bInheritHandles,
        dwCreationFlags, lpEnvironment, debugstr_a(lpCurrentDirectory), lpStartupInfo, lpProcessInformation);

    /* Create the process with a suspended main thread, from the caller's token */
    if (!CreateProcessInternalA(hToken,
                                lpApplicationName,
                                lpCommandLine,
                                lpProcessAttributes,
                                lpThreadAttributes,
                                bInheritHandles,
                                dwCreationFlags | CREATE_SUSPENDED,
                                lpEnvironment,
                                lpCurrentDirectory,
                                lpStartupInfo,
                                lpProcessInformation,
                                &NewToken))
    {
        ERR("CreateProcessInternalA failed, last error: %d\n", GetLastError());
        return FALSE;
    }

    /* kernel32 already put a token of its own in the process */
    if (NewToken)
    {
        return FinishProcessWithNewTokenCommon(NewToken,
                                               dwCreationFlags,
                                               lpProcessAttributes,
                                               lpThreadAttributes,
                                               lpProcessInformation);
    }

    /* Call the helper function */
    return CreateProcessAsUserCommon(hToken,
                                     dwCreationFlags,
                                     lpProcessAttributes,
                                     lpThreadAttributes,
                                     lpProcessInformation);
}


/*
 * @implemented
 */
BOOL
WINAPI
DECLSPEC_HOTPATCH
CreateProcessAsUserW(
    _In_opt_ HANDLE hToken,
    _In_opt_ LPCWSTR lpApplicationName,
    _Inout_opt_ LPWSTR lpCommandLine,
    _In_opt_ LPSECURITY_ATTRIBUTES lpProcessAttributes,
    _In_opt_ LPSECURITY_ATTRIBUTES lpThreadAttributes,
    _In_ BOOL bInheritHandles,
    _In_ DWORD dwCreationFlags,
    _In_opt_ LPVOID lpEnvironment,
    _In_opt_ LPCWSTR lpCurrentDirectory,
    _In_ LPSTARTUPINFOW lpStartupInfo,
    _Out_ LPPROCESS_INFORMATION lpProcessInformation)
{
    HANDLE NewToken = NULL;

    TRACE("%p %s %s %p %p %d 0x%08x %p %s %p %p\n", hToken, debugstr_w(lpApplicationName),
        debugstr_w(lpCommandLine), lpProcessAttributes, lpThreadAttributes, bInheritHandles,
        dwCreationFlags, lpEnvironment, debugstr_w(lpCurrentDirectory), lpStartupInfo, lpProcessInformation);

    /* Create the process with a suspended main thread, from the caller's token */
    if (!CreateProcessInternalW(hToken,
                                lpApplicationName,
                                lpCommandLine,
                                lpProcessAttributes,
                                lpThreadAttributes,
                                bInheritHandles,
                                dwCreationFlags | CREATE_SUSPENDED,
                                lpEnvironment,
                                lpCurrentDirectory,
                                lpStartupInfo,
                                lpProcessInformation,
                                &NewToken))
    {
        ERR("CreateProcessInternalW failed, last error: %d\n", GetLastError());
        return FALSE;
    }

    /* kernel32 already put a token of its own in the process */
    if (NewToken)
    {
        return FinishProcessWithNewTokenCommon(NewToken,
                                               dwCreationFlags,
                                               lpProcessAttributes,
                                               lpThreadAttributes,
                                               lpProcessInformation);
    }

    /* Call the helper function */
    return CreateProcessAsUserCommon(hToken,
                                     dwCreationFlags,
                                     lpProcessAttributes,
                                     lpThreadAttributes,
                                     lpProcessInformation);
}


/* Name MPR gives the logon notification and the MSV1_0 credential layout */
static const WCHAR LogonNotifyProvider[] = L"Windows NT Network Provider";
static const WCHAR LogonNotifyAuthType[] = L"MSV1_0:Interactive";
static const WCHAR LogonNotifyStation[] = L"SvcCtl";

typedef DWORD (WINAPI *PWNET_LOGON_NOTIFY)(LPCWSTR, PLUID, LPCWSTR, LPVOID,
                                           LPCWSTR, LPVOID, LPWSTR, LPVOID, LPWSTR *);

static PWNET_LOGON_NOTIFY LogonNotifyRoutine;
static LONG LogonNotifyLoaded;

static
PWNET_LOGON_NOTIFY
LogonGetMprNotify(VOID)
{
    HMODULE Mpr;

    if (InterlockedCompareExchange(&LogonNotifyLoaded, 1, 0) == 0)
    {
        Mpr = LoadLibraryExW(L"mpr.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (Mpr != NULL)
        {
            InterlockedExchangePointer((PVOID *)&LogonNotifyRoutine,
                                       (PVOID)GetProcAddress(Mpr, "WNetLogonNotify"));
        }
    }

    return LogonNotifyRoutine;
}

/**
 * @brief Returns the local account domain name in a buffer freed with LsaFreeMemory.
 */
static
BOOL
LogonGetAccountDomain(
    _Out_ PPOLICY_ACCOUNT_DOMAIN_INFO *DomainInfo)
{
    LSA_OBJECT_ATTRIBUTES ObjectAttributes;
    LSA_HANDLE PolicyHandle;
    NTSTATUS Status;

    RtlZeroMemory(&ObjectAttributes, sizeof(ObjectAttributes));

    Status = LsaOpenPolicy(NULL,
                           &ObjectAttributes,
                           POLICY_VIEW_LOCAL_INFORMATION,
                           &PolicyHandle);
    if (NT_SUCCESS(Status))
    {
        Status = LsaQueryInformationPolicy(PolicyHandle,
                                           PolicyAccountDomainInformation,
                                           (PVOID *)DomainInfo);
        LsaClose(PolicyHandle);
    }

    if (!NT_SUCCESS(Status))
    {
        SetLastError(RtlNtStatusToDosError(Status));
        return FALSE;
    }

    return TRUE;
}

/**
 * @brief Hands the new logon and its credentials to the network providers.
 */
static
VOID
LogonNotifyNetworkProviders(
    _In_ LPCWSTR UserName,
    _In_opt_ LPCWSTR Domain,
    _In_opt_ LPCWSTR Password,
    _In_ HANDLE Token)
{
    PPOLICY_ACCOUNT_DOMAIN_INFO DomainInfo = NULL;
    MSV1_0_INTERACTIVE_LOGON PreviousInfo;
    PMSV1_0_INTERACTIVE_LOGON LogonInfo;
    PWNET_LOGON_NOTIFY LogonNotify;
    TOKEN_STATISTICS Statistics;
    UNICODE_STRING UserString;
    UNICODE_STRING DomainString;
    UNICODE_STRING PasswordString;
    LPWSTR LogonScripts = NULL;
    LUID LocalServiceLuid = LOCALSERVICE_LUID;
    LUID NetworkServiceLuid = NETWORKSERVICE_LUID;
    DWORD Length;
    ULONG InfoLength;
    PUCHAR Cursor;

    if (!GetTokenInformation(Token, TokenStatistics, &Statistics, sizeof(Statistics), &Length))
        return;

    /* The service accounts carry no credentials worth passing on */
    if (RtlEqualLuid(&Statistics.AuthenticationId, &LocalServiceLuid) ||
        RtlEqualLuid(&Statistics.AuthenticationId, &NetworkServiceLuid))
    {
        return;
    }

    if (Domain != NULL && wcscmp(Domain, L".") == 0)
    {
        if (!LogonGetAccountDomain(&DomainInfo))
            return;

        DomainString = DomainInfo->DomainName;
    }
    else if (!NT_SUCCESS(RtlInitUnicodeStringEx(&DomainString, Domain)))
    {
        return;
    }

    if (!NT_SUCCESS(RtlInitUnicodeStringEx(&UserString, UserName)) ||
        !NT_SUCCESS(RtlInitUnicodeStringEx(&PasswordString, Password)))
    {
        goto done;
    }

    InfoLength = sizeof(*LogonInfo) + UserString.Length + DomainString.Length + PasswordString.Length;
    LogonInfo = RtlAllocateHeap(RtlGetProcessHeap(), HEAP_ZERO_MEMORY, InfoLength);
    if (LogonInfo == NULL)
        goto done;

    LogonInfo->MessageType = MsV1_0InteractiveLogon;
    Cursor = (PUCHAR)(LogonInfo + 1);

    LogonInfo->UserName.Buffer = (PWSTR)Cursor;
    LogonInfo->UserName.Length = UserString.Length;
    LogonInfo->UserName.MaximumLength = UserString.Length;
    RtlCopyMemory(Cursor, UserString.Buffer, UserString.Length);
    Cursor += UserString.Length;

    if (DomainString.Length != 0)
    {
        LogonInfo->LogonDomainName.Buffer = (PWSTR)Cursor;
        LogonInfo->LogonDomainName.Length = DomainString.Length;
        LogonInfo->LogonDomainName.MaximumLength = DomainString.Length;
        RtlCopyMemory(Cursor, DomainString.Buffer, DomainString.Length);
        Cursor += DomainString.Length;
    }

    if (PasswordString.Length != 0)
    {
        LogonInfo->Password.Buffer = (PWSTR)Cursor;
        LogonInfo->Password.Length = PasswordString.Length;
        LogonInfo->Password.MaximumLength = PasswordString.Length;
        RtlCopyMemory(Cursor, PasswordString.Buffer, PasswordString.Length);
    }

    LogonNotify = LogonGetMprNotify();
    if (LogonNotify != NULL)
    {
        PreviousInfo = *LogonInfo;
        if (LogonNotify(LogonNotifyProvider,
                        &Statistics.AuthenticationId,
                        LogonNotifyAuthType,
                        LogonInfo,
                        LogonNotifyAuthType,
                        &PreviousInfo,
                        (LPWSTR)LogonNotifyStation,
                        NULL,
                        &LogonScripts) == ERROR_SUCCESS &&
            LogonScripts != NULL)
        {
            LocalFree(LogonScripts);
        }
    }

    RtlSecureZeroMemory(LogonInfo, InfoLength);
    RtlFreeHeap(RtlGetProcessHeap(), 0, LogonInfo);

done:
    if (DomainInfo != NULL)
        LsaFreeMemory(DomainInfo);
}

static
BOOL
LogonUserCommonW(
    _In_ LPWSTR lpszUsername,
    _In_opt_ LPWSTR lpszDomain,
    _In_opt_ LPWSTR lpszPassword,
    _In_ DWORD dwLogonType,
    _In_ DWORD dwLogonProvider,
    _Out_opt_ PHANDLE phToken,
    _Out_opt_ PSID *ppLogonSid,
    _Out_opt_ PVOID *ppProfileBuffer,
    _Out_opt_ LPDWORD pdwProfileLength,
    _Out_opt_ PQUOTA_LIMITS pQuotaLimits)
{
    HANDLE Token = NULL;

    if (!LogonUserExExW(lpszUsername,
                        lpszDomain,
                        lpszPassword,
                        dwLogonType,
                        dwLogonProvider,
                        NULL,
                        &Token,
                        ppLogonSid,
                        ppProfileBuffer,
                        pdwProfileLength,
                        pQuotaLimits))
    {
        return FALSE;
    }

    /* Network, service and virtual logons are not reported to MPR */
    if (dwLogonProvider != LOGON32_PROVIDER_VIRTUAL &&
        dwLogonType != LOGON32_LOGON_NETWORK &&
        dwLogonType != LOGON32_LOGON_SERVICE)
    {
        LogonNotifyNetworkProviders(lpszUsername, lpszDomain, lpszPassword, Token);
    }

    if (phToken != NULL)
        *phToken = Token;
    else
        CloseHandle(Token);

    return TRUE;
}

static
BOOL
LogonUserCommonA(
    _In_ LPSTR lpszUsername,
    _In_opt_ LPSTR lpszDomain,
    _In_opt_ LPSTR lpszPassword,
    _In_ DWORD dwLogonType,
    _In_ DWORD dwLogonProvider,
    _Out_opt_ PHANDLE phToken,
    _Out_opt_ PSID *ppLogonSid,
    _Out_opt_ PVOID *ppProfileBuffer,
    _Out_opt_ LPDWORD pdwProfileLength,
    _Out_opt_ PQUOTA_LIMITS pQuotaLimits)
{
    UNICODE_STRING UserName = { 0 };
    UNICODE_STRING Domain = { 0 };
    UNICODE_STRING Password = { 0 };
    ANSI_STRING Source;
    NTSTATUS Status;
    BOOL Result = FALSE;

    RtlInitAnsiString(&Source, lpszUsername);
    Status = RtlAnsiStringToUnicodeString(&UserName, &Source, TRUE);
    if (NT_SUCCESS(Status))
    {
        RtlInitAnsiString(&Source, lpszDomain);
        Status = RtlAnsiStringToUnicodeString(&Domain, &Source, TRUE);
    }

    if (NT_SUCCESS(Status))
    {
        RtlInitAnsiString(&Source, lpszPassword);
        Status = RtlAnsiStringToUnicodeString(&Password, &Source, TRUE);
    }

    if (NT_SUCCESS(Status))
    {
        Result = LogonUserCommonW(UserName.Buffer,
                                  Domain.Buffer,
                                  Password.Buffer,
                                  dwLogonType,
                                  dwLogonProvider,
                                  phToken,
                                  ppLogonSid,
                                  ppProfileBuffer,
                                  pdwProfileLength,
                                  pQuotaLimits);
    }
    else
    {
        SetLastError(RtlNtStatusToDosError(Status));
    }

    if (UserName.Buffer != NULL)
        RtlFreeUnicodeString(&UserName);

    if (Domain.Buffer != NULL)
        RtlFreeUnicodeString(&Domain);

    if (Password.Buffer != NULL)
    {
        RtlSecureZeroMemory(Password.Buffer, Password.Length);
        RtlFreeUnicodeString(&Password);
    }

    return Result;
}


/*
 * @implemented
 */
BOOL
WINAPI
LogonUserA(
    _In_ LPSTR lpszUsername,
    _In_opt_ LPSTR lpszDomain,
    _In_opt_ LPSTR lpszPassword,
    _In_ DWORD dwLogonType,
    _In_ DWORD dwLogonProvider,
    _Out_opt_ PHANDLE phToken)
{
    *phToken = NULL;

    return LogonUserCommonA(lpszUsername,
                            lpszDomain,
                            lpszPassword,
                            dwLogonType,
                            dwLogonProvider,
                            phToken,
                            NULL,
                            NULL,
                            NULL,
                            NULL);
}


/*
 * @implemented
 */
BOOL
WINAPI
LogonUserExA(
    _In_ LPSTR lpszUsername,
    _In_opt_ LPSTR lpszDomain,
    _In_opt_ LPSTR lpszPassword,
    _In_ DWORD dwLogonType,
    _In_ DWORD dwLogonProvider,
    _Out_opt_ PHANDLE phToken,
    _Out_opt_ PSID *ppLogonSid,
    _Out_opt_ PVOID *ppProfileBuffer,
    _Out_opt_ LPDWORD pdwProfileLength,
    _Out_opt_ PQUOTA_LIMITS pQuotaLimits)
{
    return LogonUserCommonA(lpszUsername,
                            lpszDomain,
                            lpszPassword,
                            dwLogonType,
                            dwLogonProvider,
                            phToken,
                            ppLogonSid,
                            ppProfileBuffer,
                            pdwProfileLength,
                            pQuotaLimits);
}


/*
 * @implemented
 */
BOOL
WINAPI
LogonUserW(
    _In_ LPWSTR lpszUsername,
    _In_opt_ LPWSTR lpszDomain,
    _In_opt_ LPWSTR lpszPassword,
    _In_ DWORD dwLogonType,
    _In_ DWORD dwLogonProvider,
    _Out_opt_ PHANDLE phToken)
{
    *phToken = NULL;

    return LogonUserCommonW(lpszUsername,
                            lpszDomain,
                            lpszPassword,
                            dwLogonType,
                            dwLogonProvider,
                            phToken,
                            NULL,
                            NULL,
                            NULL,
                            NULL);
}


/*
 * @implemented
 */
BOOL
WINAPI
LogonUserExW(
    _In_ LPWSTR lpszUsername,
    _In_opt_ LPWSTR lpszDomain,
    _In_opt_ LPWSTR lpszPassword,
    _In_ DWORD dwLogonType,
    _In_ DWORD dwLogonProvider,
    _Out_opt_ PHANDLE phToken,
    _Out_opt_ PSID *ppLogonSid,
    _Out_opt_ PVOID *ppProfileBuffer,
    _Out_opt_ LPDWORD pdwProfileLength,
    _Out_opt_ PQUOTA_LIMITS pQuotaLimits)
{
    return LogonUserCommonW(lpszUsername,
                            lpszDomain,
                            lpszPassword,
                            dwLogonType,
                            dwLogonProvider,
                            phToken,
                            ppLogonSid,
                            ppProfileBuffer,
                            pdwProfileLength,
                            pQuotaLimits);
}

/* EOF */
