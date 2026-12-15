/*
 * PROJECT:     ReactOS Runtime Library
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     User Account Control helpers
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/* INCLUDES *****************************************************************/

#include <rtl.h>
#define NDEBUG
#include <debug.h>

/* Shared data bit that turns off the classic elevation model reporting */
#define RTLP_SHARED_ADMIN_PROTECTION 0x1000

/* Local account that is a member of Administrators (S-1-5-114) */
#define RTLP_LOCAL_ACCOUNT_AND_ADMIN_RID 114

/* PUBLIC FUNCTIONS *********************************************************/

/**
 * @brief Tells whether a group grants rights that UAC takes away from a filtered token.
 *
 * @param[in] Group
 * The group to look at. Deny-only and integrity entries never count.
 *
 * @return TRUE when the last subauthority names a privileged group.
 */
BOOLEAN
NTAPI
RtlIsElevatedRid(
    _In_ PSID_AND_ATTRIBUTES Group)
{
    UCHAR Count;
    ULONG FirstRid;

    if (Group == NULL)
        return FALSE;

    if (Group->Attributes & (SE_GROUP_USE_FOR_DENY_ONLY | SE_GROUP_INTEGRITY))
        return FALSE;

    Count = *RtlSubAuthorityCountSid(Group->Sid);
    if (Count == 0)
        return FALSE;

    /* Service and virtual account SIDs live in the 80 to 111 range */
    FirstRid = *RtlSubAuthoritySid(Group->Sid, 0);
    if (FirstRid >= SECURITY_SERVICE_ID_BASE_RID && FirstRid < SECURITY_SERVICE_ID_BASE_RID + 32)
        return FALSE;

    switch (*RtlSubAuthoritySid(Group->Sid, Count - 1))
    {
        case DOMAIN_ALIAS_RID_ADMINS:
        case DOMAIN_ALIAS_RID_POWER_USERS:
        case DOMAIN_ALIAS_RID_ACCOUNT_OPS:
        case DOMAIN_ALIAS_RID_SYSTEM_OPS:
        case DOMAIN_ALIAS_RID_PRINT_OPS:
        case DOMAIN_ALIAS_RID_BACKUP_OPS:
        case DOMAIN_ALIAS_RID_RAS_SERVERS:
        case DOMAIN_ALIAS_RID_PREW2KCOMPACCESS:
        case DOMAIN_ALIAS_RID_NETWORK_CONFIGURATION_OPS:
        case DOMAIN_ALIAS_RID_CRYPTO_OPERATORS:
        case DOMAIN_GROUP_RID_ADMINS:
        case DOMAIN_GROUP_RID_CONTROLLERS:
        case DOMAIN_GROUP_RID_CERT_ADMINS:
        case DOMAIN_GROUP_RID_SCHEMA_ADMINS:
        case DOMAIN_GROUP_RID_ENTERPRISE_ADMINS:
        case DOMAIN_GROUP_RID_POLICY_ADMINS:
        case DOMAIN_GROUP_RID_READONLY_CONTROLLERS:
        case DOMAIN_GROUP_RID_ENTERPRISE_READONLY_DOMAIN_CONTROLLERS:
        case RTLP_LOCAL_ACCOUNT_AND_ADMIN_RID:
            return TRUE;

        default:
            return FALSE;
    }
}

/**
 * @brief Reports the UAC switches the kernel published at boot.
 *
 * @param[out] Flags
 * Receives ELEVATION_UAC_ENABLED, ELEVATION_VIRTUALIZATION_ENABLED and
 * ELEVATION_INSTALLER_DETECTION_ENABLED bits.
 */
NTSTATUS
NTAPI
RtlQueryElevationFlags(
    _Out_ PULONG Flags)
{
    ULONG Shared = SharedUserData->SharedDataFlags;
    ULONG Result = 0;

    if (SharedUserData->DbgElevationEnabled)
        Result |= 0x1;
    if (SharedUserData->DbgVirtEnabled)
        Result |= 0x2;
    if (SharedUserData->DbgInstallerDetectEnabled)
        Result |= 0x4;

    Result |= (Shared & RTLP_SHARED_ADMIN_PROTECTION) ? 0x10 : 0x8;

    *Flags = Result;
    return STATUS_SUCCESS;
}
