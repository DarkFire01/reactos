/*
 * PROJECT:     ReactOS NT User-Mode DLL
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Device family and package identity queries
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/* INCLUDES *******************************************************************/

#include <ntdll.h>
#include <ndk/setypes.h>
#include <ndk/sefuncs.h>

#define NDEBUG
#include <debug.h>

/* DATA ***********************************************************************/

/* Room the package strings get, whatever size the caller passes */
#define RTLP_PACKAGE_STRING_BYTES   2048

/* Room for WIN://SYSAPPID and WIN://PKG with their values */
#define RTLP_PACKAGE_CLAIMS_BYTES   816

#ifndef DEVICEFAMILYINFOENUM_DESKTOP
#define DEVICEFAMILYINFOENUM_DESKTOP 0x00000003
#endif

#ifndef DEVICEFAMILYDEVICEFORM_UNKNOWN
#define DEVICEFAMILYDEVICEFORM_UNKNOWN 0x00000000
#endif

/* Index of each value in the WIN://SYSAPPID attribute */
#define RTLP_SYSAPPID_FULL_NAME     0
#define RTLP_SYSAPPID_APP_ID        1
#define RTLP_SYSAPPID_DYNAMIC_ID    3

/* PRIVATE FUNCTIONS **********************************************************/

/**
 * @brief Reads a REG_DWORD value from a key below HKLM.
 *
 * @return FALSE when the key or the value is missing or not a DWORD.
 */
static
BOOLEAN
RtlpReadMachineDword(
    _In_ PCWSTR KeyPath,
    _In_ PCWSTR ValueName,
    _Out_ PULONG Value)
{
    UCHAR Buffer[FIELD_OFFSET(KEY_VALUE_PARTIAL_INFORMATION, Data) + sizeof(ULONG)];
    PKEY_VALUE_PARTIAL_INFORMATION Info = (PKEY_VALUE_PARTIAL_INFORMATION)Buffer;
    OBJECT_ATTRIBUTES ObjectAttributes;
    UNICODE_STRING KeyName, Name;
    HANDLE Key;
    ULONG Length;
    NTSTATUS Status;

    RtlInitUnicodeString(&KeyName, KeyPath);
    RtlInitUnicodeString(&Name, ValueName);
    InitializeObjectAttributes(&ObjectAttributes, &KeyName, OBJ_CASE_INSENSITIVE, NULL, NULL);

    Status = NtOpenKey(&Key, KEY_READ, &ObjectAttributes);
    if (!NT_SUCCESS(Status))
        return FALSE;

    Status = NtQueryValueKey(Key, &Name, KeyValuePartialInformation, Info, sizeof(Buffer), &Length);
    NtClose(Key);

    if (!NT_SUCCESS(Status) || (Info->Type != REG_DWORD) || (Info->DataLength != sizeof(ULONG)))
        return FALSE;

    RtlCopyMemory(Value, Info->Data, sizeof(ULONG));
    return TRUE;
}

/**
 * @brief Swaps a token pseudo handle for a real one the kernel accepts.
 */
static
NTSTATUS
RtlpOpenQueryToken(
    _In_ HANDLE Token,
    _Out_ PHANDLE Real)
{
    NTSTATUS Status;

    *Real = Token;
    if (Token == NtCurrentProcessToken())
        return NtOpenProcessToken(NtCurrentProcess(), TOKEN_QUERY, Real);

    if ((Token != NtCurrentThreadToken()) && (Token != NtCurrentThreadEffectiveToken()))
        return STATUS_SUCCESS;

    /* The effective token falls back to the process when the thread has none */
    Status = NtOpenThreadToken(NtCurrentThread(), TOKEN_QUERY, TRUE, Real);
    if ((Status == STATUS_NO_TOKEN) && (Token == NtCurrentThreadEffectiveToken()))
        Status = NtOpenProcessToken(NtCurrentProcess(), TOKEN_QUERY, Real);

    if (!NT_SUCCESS(Status))
        *Real = NULL;

    return Status;
}

/**
 * @brief Tells whether a token carries a security attribute, whatever its value.
 */
static
BOOLEAN
RtlpTokenHasAttribute(
    _In_ HANDLE Token,
    _In_ PUNICODE_STRING Name)
{
    ULONG Needed = 0;

    return NtQuerySecurityAttributesToken(Token, Name, 1, NULL, 0, &Needed) == STATUS_BUFFER_TOO_SMALL;
}

/**
 * @brief
 * Copies a package string into a caller buffer of RTLP_PACKAGE_STRING_BYTES.
 *
 * @param[out] Size
 * Receives the bytes written with the terminator, only on success.
 *
 * @return
 * STATUS_BUFFER_OVERFLOW when the string was cut to fit.
 */
static
NTSTATUS
RtlpCopyPackageString(
    _In_ PCUNICODE_STRING Source,
    _Out_writes_bytes_(RTLP_PACKAGE_STRING_BYTES) PWSTR Destination,
    _Out_ PSIZE_T Size)
{
    const SIZE_T Room = RTLP_PACKAGE_STRING_BYTES / sizeof(WCHAR) - 1;
    SIZE_T Chars = Source->Length / sizeof(WCHAR);
    NTSTATUS Status = STATUS_SUCCESS;

    if (Chars > Room)
    {
        Chars = Room;
        Status = STATUS_BUFFER_OVERFLOW;
    }

    RtlCopyMemory(Destination, Source->Buffer, Chars * sizeof(WCHAR));
    Destination[Chars] = UNICODE_NULL;

    if (NT_SUCCESS(Status))
        *Size = (Chars + 1) * sizeof(WCHAR);

    return Status;
}

/* PUBLIC FUNCTIONS ***********************************************************/

/**
 * @brief
 * Reports the system version, device family and device form.
 *
 * @param[out] UapInfo
 * Receives major, minor, build and update revision, 16 bits each from the top.
 *
 * @param[out] DeviceFamily
 * Receives the Kernel-OneCore-DeviceFamilyID license value, desktop when it is not set.
 *
 * @param[out] DeviceForm
 * Receives the OEM device form, unknown when it is not set.
 */
VOID
NTAPI
RtlGetDeviceFamilyInfoEnum(
    _Out_opt_ PULONGLONG UapInfo,
    _Out_opt_ PULONG DeviceFamily,
    _Out_opt_ PULONG DeviceForm)
{
    if (UapInfo)
    {
        RTL_OSVERSIONINFOW Version;
        ULONG Revision;
        ULONGLONG Packed;

        if (!RtlpReadMachineDword(L"\\Registry\\Machine\\Software\\Microsoft\\Windows NT\\CurrentVersion",
                                  L"UBR",
                                  &Revision))
        {
            Revision = 0;
        }

        RtlZeroMemory(&Version, sizeof(Version));
        Version.dwOSVersionInfoSize = sizeof(Version);
        RtlGetVersion(&Version);

        Packed = (ULONGLONG)Version.dwMajorVersion << 48;
        Packed += (ULONGLONG)Version.dwMinorVersion << 32;
        Packed += (ULONGLONG)Version.dwBuildNumber << 16;
        Packed += Revision;
        *UapInfo = Packed;
    }

    if (DeviceFamily)
    {
        UNICODE_STRING Name = RTL_CONSTANT_STRING(L"Kernel-OneCore-DeviceFamilyID");
        ULONG Family = DEVICEFAMILYINFOENUM_DESKTOP;
        ULONG Type = 0, Length = 0;

        /* The value stays untouched when no license sets it */
        NtQueryLicenseValue(&Name, &Type, &Family, sizeof(Family), &Length);
        *DeviceFamily = Family;
    }

    if (DeviceForm)
    {
        ULONG Form;

        if (!RtlpReadMachineDword(L"\\Registry\\Machine\\Software\\Microsoft\\Windows NT\\CurrentVersion\\OEM",
                                  L"DeviceForm",
                                  &Form))
        {
            Form = DEVICEFAMILYDEVICEFORM_UNKNOWN;
        }

        *DeviceForm = Form;
    }
}

/**
 * @brief Tells whether the edition lets several users run sessions at once.
 */
BOOLEAN
NTAPI
RtlIsMultiSessionSku(VOID)
{
    return (BOOLEAN)SharedUserData->DbgMultiSessionSku;
}

/**
 * @brief
 * Reads the package identity of a token from its WIN://SYSAPPID and WIN://PKG
 * security attributes.
 *
 * @param[out] PackageFullName
 * Receives the package full name. It needs @p PackageSize, and either both or
 * neither are given.
 *
 * @param[out] AppId
 * Receives the application id within the package.
 *
 * @param[out] DynamicId
 * Receives the dynamic id, zero for a token without one.
 *
 * @param[out] PkgClaim
 * Receives the WIN://PKG value, zero for a token without it.
 *
 * @param[out] AttributesPresent
 * Receives RTL_PKG_ATTRIBUTE_* flags for the attributes the token has.
 *
 * @return
 * STATUS_NOT_FOUND for a token without package identity,
 * STATUS_ATTRIBUTE_NOT_PRESENT when an application id is asked for and the token has none.
 *
 * @remarks
 * Each string may take up to 2048 bytes, the sizes passed in are not checked.
 */
NTSTATUS
NTAPI
RtlQueryPackageClaims(
    _In_ HANDLE TokenHandle,
    _Out_writes_bytes_to_opt_(*PackageSize, *PackageSize) PWSTR PackageFullName,
    _Inout_opt_ PSIZE_T PackageSize,
    _Out_writes_bytes_to_opt_(*AppIdSize, *AppIdSize) PWSTR AppId,
    _Inout_opt_ PSIZE_T AppIdSize,
    _Out_opt_ GUID *DynamicId,
    _Out_opt_ PPS_PKG_CLAIM PkgClaim,
    _Out_opt_ PULONG64 AttributesPresent)
{
    UNICODE_STRING Names[2] = { RTL_CONSTANT_STRING(L"WIN://SYSAPPID"), RTL_CONSTANT_STRING(L"WIN://PKG") };
    UNICODE_STRING SkuName = RTL_CONSTANT_STRING(L"WP://SKUID");
    UNICODE_STRING XboxName = RTL_CONSTANT_STRING(L"XBOX://LI");
    ULONG64 Buffer[RTLP_PACKAGE_CLAIMS_BYTES / sizeof(ULONG64)];
    PTOKEN_SECURITY_ATTRIBUTES_INFORMATION Info = (PTOKEN_SECURITY_ATTRIBUTES_INFORMATION)Buffer;
    PTOKEN_SECURITY_ATTRIBUTE_V1 Identity;
    ULONG Count, Needed = 0;
    BOOLEAN HasPackage;
    HANDLE Token;
    NTSTATUS Status;

    RtlZeroMemory(Buffer, sizeof(Buffer));
    if (AttributesPresent)
        *AttributesPresent = 0;

    Status = RtlpOpenQueryToken(TokenHandle, &Token);
    if (!NT_SUCCESS(Status))
        return Status;

    /* The package claim is only read when the caller wants it or its presence */
    Count = (PkgClaim || AttributesPresent) ? 2 : 1;
    HasPackage = (Count == 2);

    Status = NtQuerySecurityAttributesToken(Token, Names, Count, Info, sizeof(Buffer), &Needed);
    if ((Status == STATUS_NOT_FOUND) && HasPackage)
    {
        HasPackage = FALSE;
        Status = NtQuerySecurityAttributesToken(Token, Names, 1, Info, sizeof(Buffer), &Needed);
    }

    if (!NT_SUCCESS(Status))
        goto Quit;

    if (Info->AttributeCount == 0)
    {
        Status = STATUS_NOT_FOUND;
        goto Quit;
    }

    Identity = Info->Attribute.pAttributeV1;

    if (PkgClaim)
        *(PULONG64)PkgClaim = HasPackage ? Identity[1].Values.pUint64[0] : 0;

    if (AttributesPresent)
    {
        *AttributesPresent |= RTL_PKG_ATTRIBUTE_SYSAPPID;
        if (HasPackage)
            *AttributesPresent |= RTL_PKG_ATTRIBUTE_PKG;
        if (RtlpTokenHasAttribute(Token, &SkuName))
            *AttributesPresent |= RTL_PKG_ATTRIBUTE_SKUID;
        if (RtlpTokenHasAttribute(Token, &XboxName))
            *AttributesPresent |= RTL_PKG_ATTRIBUTE_XBOX_LI;
    }

    if (!PackageFullName != !PackageSize)
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Quit;
    }

    if (PackageFullName)
    {
        Status = RtlpCopyPackageString(&Identity->Values.pString[RTLP_SYSAPPID_FULL_NAME],
                                       PackageFullName,
                                       PackageSize);
        if (!NT_SUCCESS(Status))
            goto Quit;
    }

    if (AppId)
    {
        if (Identity->ValueCount <= RTLP_SYSAPPID_APP_ID)
        {
            Status = STATUS_ATTRIBUTE_NOT_PRESENT;
            goto Quit;
        }

        if (!AppIdSize)
        {
            Status = STATUS_INVALID_PARAMETER;
            goto Quit;
        }

        Status = RtlpCopyPackageString(&Identity->Values.pString[RTLP_SYSAPPID_APP_ID], AppId, AppIdSize);
        if (!NT_SUCCESS(Status))
            goto Quit;
    }

    if (DynamicId)
    {
        RtlZeroMemory(DynamicId, sizeof(*DynamicId));
        if (Identity->ValueCount > RTLP_SYSAPPID_DYNAMIC_ID)
            RtlGUIDFromString(&Identity->Values.pString[RTLP_SYSAPPID_DYNAMIC_ID], DynamicId);
    }

Quit:
    if (Token != TokenHandle)
        NtClose(Token);

    return Status;
}

/* EOF */
