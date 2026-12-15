/*
 * PROJECT:     Local Security Authority Server DLL
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Security package manager definitions
 */

#pragma once

#include <lsasspi.h>

typedef struct _LSAP_SECURITY_PACKAGE
{
    LIST_ENTRY Entry;
    ULONG Id;
    PSECPKG_FUNCTION_TABLE Table;
    SecPkgInfoW Info;
    WCHAR DllName[MAX_PATH];
} LSAP_SECURITY_PACKAGE, *PLSAP_SECURITY_PACKAGE;

extern LSA_SECPKG_FUNCTION_TABLE LsapSecpkgFunctions;

PLSAP_SECURITY_PACKAGE
LsapFindSecurityPackageById(
    _In_ ULONG PackageId);

PLSAP_SECURITY_PACKAGE
LsapFindSecurityPackageByName(
    _In_ PCWSTR Name);

/* spnego.c */
#define NEG_PACKAGE_NAME L"Negotiate"

extern SECPKG_FUNCTION_TABLE NegFunctionTable;

BOOLEAN
NegDetachMechContext(
    _In_ LSA_SEC_HANDLE ContextHandle,
    _Out_ PULONG MechPackageId,
    _Out_ PLSA_SEC_HANDLE MechContextHandle);
