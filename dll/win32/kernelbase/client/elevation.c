/*
 * PROJECT:     ReactOS Win32 Base API
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     User Account Control run level checks for process creation
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/* INCLUDES *******************************************************************/

#include <k32.h>
#include <ndk/sefuncs.h>

#define NDEBUG
#include <debug.h>

/* Run levels handed out by BaseCheckElevation, UI access adds 16 */
#define BASEP_RUN_AS_INVOKER        0
#define BASEP_RUN_HIGHEST_AVAILABLE 1
#define BASEP_RUN_REQUIRE_ADMIN     2
#define BASEP_RUN_UI_ACCESS         16

/* What LUA knows about a caller, UI access adds 16 */
#define BASEP_USER_ELEVATED         0
#define BASEP_USER_SPLIT_LIMITED    1
#define BASEP_USER_STANDARD         2

/* Where a run level came from */
#define BASEP_REASON_NONE           0
#define BASEP_REASON_MANIFEST       2
#define BASEP_REASON_DEFAULT        6

/* Flags bits used here */
#define BASEP_ELEVATION_CHECK_CALLER  0x1
#define BASEP_ELEVATION_UAC_ACTIVE    0x2
#define BASEP_ELEVATION_INSTALLER     0x4
#define BASEP_ELEVATION_VIRTUALIZE    0x8

/* PRIVATE FUNCTIONS **********************************************************/

/**
 * @brief Classifies the owner of a token the way the shell and AppInfo do.
 *
 * @param[in] TokenHandle
 * Token opened with TOKEN_QUERY.
 *
 * @param[out] UserType
 * BASEP_USER_ELEVATED, BASEP_USER_SPLIT_LIMITED or BASEP_USER_STANDARD, plus 16
 * when the token has UI access.
 */
static
NTSTATUS
BasepGetLuaUserType(
    _In_ HANDLE TokenHandle,
    _Out_ PULONG UserType)
{
    ULONG ElevationType = TokenElevationTypeDefault;
    TOKEN_ELEVATION Elevation = {0};
    ULONG UiAccess = 0;
    ULONG Length;
    NTSTATUS Status;

    *UserType = BASEP_USER_STANDARD;

    Status = NtQueryInformationToken(TokenHandle,
                                     TokenElevationType,
                                     &ElevationType,
                                     sizeof(ElevationType),
                                     &Length);
    if (!NT_SUCCESS(Status))
        return Status;

    switch (ElevationType)
    {
        case TokenElevationTypeFull:
            *UserType = BASEP_USER_ELEVATED;
            break;

        case TokenElevationTypeLimited:
            *UserType = BASEP_USER_SPLIT_LIMITED;
            break;

        default:
            Status = NtQueryInformationToken(TokenHandle,
                                             TokenElevation,
                                             &Elevation,
                                             sizeof(Elevation),
                                             &Length);
            if (!NT_SUCCESS(Status))
                return Status;

            if (Elevation.TokenIsElevated)
                *UserType = BASEP_USER_ELEVATED;
            break;
    }

    Status = NtQueryInformationToken(TokenHandle,
                                     TokenUIAccess,
                                     &UiAccess,
                                     sizeof(UiAccess),
                                     &Length);
    if (NT_SUCCESS(Status) && UiAccess)
        *UserType += BASEP_RUN_UI_ACCESS;

    return Status;
}

/**
 * @brief Decides whether a caller of a given kind must elevate to start an image.
 *
 * @param[in] UserType
 * Result of BasepGetLuaUserType.
 *
 * @param[in] RunLevel
 * Run level the image asks for.
 *
 * @return TRUE when the image needs a token the caller does not have.
 */
static
BOOLEAN
BasepNeedsElevation(
    _In_ ULONG UserType,
    _In_ ULONG RunLevel)
{
    BOOLEAN WantsUiAccess = (RunLevel >= BASEP_RUN_UI_ACCESS);
    BOOLEAN HasUiAccess = (UserType >= BASEP_RUN_UI_ACCESS);
    BOOLEAN Needed;
    ULONG Level = RunLevel & ~BASEP_RUN_UI_ACCESS;

    switch (UserType & ~BASEP_RUN_UI_ACCESS)
    {
        case BASEP_USER_SPLIT_LIMITED:
            Needed = (Level == BASEP_RUN_HIGHEST_AVAILABLE || Level == BASEP_RUN_REQUIRE_ADMIN);
            break;

        case BASEP_USER_STANDARD:
            Needed = (Level == BASEP_RUN_REQUIRE_ADMIN);
            break;

        default:
            Needed = FALSE;
            break;
    }

    if (WantsUiAccess && !HasUiAccess)
        Needed = TRUE;

    return Needed;
}

/**
 * @brief Reads requestedExecutionLevel from the manifest embedded in an image.
 *
 * @param[in] ExePath
 * Win32 path of the image.
 *
 * @param[out] RunLevelInfo
 * Receives the run level. It stays unspecified when the image has no usable manifest.
 */
static
VOID
BasepQueryManifestRunLevel(
    _In_ PCWSTR ExePath,
    _Out_ PACTIVATION_CONTEXT_RUN_LEVEL_INFORMATION RunLevelInfo)
{
    ACTCTXW Context;
    HANDLE ContextHandle;
    SIZE_T Written = 0;

    RtlZeroMemory(RunLevelInfo, sizeof(*RunLevelInfo));

    RtlZeroMemory(&Context, sizeof(Context));
    Context.cbSize = sizeof(Context);
    Context.dwFlags = ACTCTX_FLAG_RESOURCE_NAME_VALID;
    Context.lpSource = ExePath;
    Context.lpResourceName = MAKEINTRESOURCEW(1);

    /* No manifest, or one that cannot be read, leaves the level unspecified */
    ContextHandle = CreateActCtxW(&Context);
    if (ContextHandle == INVALID_HANDLE_VALUE)
        return;

    if (!QueryActCtxW(QUERY_ACTCTX_FLAG_NO_ADDREF,
                      ContextHandle,
                      NULL,
                      RunlevelInformationInActivationContext,
                      RunLevelInfo,
                      sizeof(*RunLevelInfo),
                      &Written))
    {
        RtlZeroMemory(RunLevelInfo, sizeof(*RunLevelInfo));
    }

    ReleaseActCtx(ContextHandle);
}

/* PUBLIC FUNCTIONS ***********************************************************/

/**
 * @brief Works out the run level of an image and whether the caller must elevate to start it.
 *
 * @param[in] ProcessHandle
 * Process whose token stands for the caller when TokenHandle is NULL.
 *
 * @param[in] FileHandle
 * Image file, unused until installer detection exists.
 *
 * @param[in] ExePath
 * Win32 path of the image.
 *
 * @param[in,out] Flags
 * BASEP_ELEVATION_CHECK_CALLER asks for the caller check. UAC state bits are added.
 *
 * @param[in] CompatFlags
 * Application compatibility run level overrides.
 *
 * @param[in] RunLevelInfo
 * Manifest run level when the caller already has it, otherwise it is read from ExePath.
 *
 * @param[in] InstallerData
 * Installer detection data, unused.
 *
 * @param[in] InstallerFlags
 * Installer detection hints, unused.
 *
 * @param[in] TokenHandle
 * Token of the caller, or NULL.
 *
 * @param[out] RunLevel
 * Run level the image needs.
 *
 * @param[out] Reason
 * Where the run level came from.
 *
 * @return STATUS_ELEVATION_REQUIRED when the caller check fails.
 */
NTSTATUS
WINAPI
BaseCheckElevation(
    _In_ HANDLE ProcessHandle,
    _In_opt_ HANDLE FileHandle,
    _In_opt_ PCWSTR ExePath,
    _Inout_ PULONG Flags,
    _In_ ULONGLONG CompatFlags,
    _In_opt_ PACTIVATION_CONTEXT_RUN_LEVEL_INFORMATION RunLevelInfo,
    _In_opt_ PVOID InstallerData,
    _In_ ULONG InstallerFlags,
    _In_opt_ HANDLE TokenHandle,
    _Out_opt_ PULONG RunLevel,
    _Out_opt_ PULONG Reason)
{
    ACTIVATION_CONTEXT_RUN_LEVEL_INFORMATION ManifestLevel;
    ULONG ElevationFlags = 0;
    ULONG Level = BASEP_RUN_AS_INVOKER;
    ULONG Source = BASEP_REASON_DEFAULT;
    ULONG UserType = BASEP_USER_STANDARD;
    HANDLE CallerToken = TokenHandle;
    BOOLEAN HaveUserType = FALSE;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(FileHandle);
    UNREFERENCED_PARAMETER(InstallerData);
    UNREFERENCED_PARAMETER(InstallerFlags);

    Status = RtlQueryElevationFlags(&ElevationFlags);
    if (!NT_SUCCESS(Status) || !(ElevationFlags & 0x1))
        goto Done;

    *Flags |= BASEP_ELEVATION_UAC_ACTIVE;
    if (CompatFlags & 0x200000000ULL)
        *Flags |= BASEP_ELEVATION_VIRTUALIZE;

    if (CallerToken == NULL && (*Flags & BASEP_ELEVATION_CHECK_CALLER))
    {
        Status = NtOpenProcessToken(ProcessHandle, TOKEN_QUERY, &CallerToken);
        if (!NT_SUCCESS(Status))
        {
            CallerToken = NULL;
            goto Done;
        }
    }

    /* An elevated caller never needs a prompt, so its image is not inspected */
    if (CallerToken != NULL)
    {
        Status = BasepGetLuaUserType(CallerToken, &UserType);
        if (!NT_SUCCESS(Status))
            goto Done;
        HaveUserType = TRUE;
    }

    if (RunLevelInfo == NULL && ExePath != NULL &&
        !((*Flags & BASEP_ELEVATION_CHECK_CALLER) && HaveUserType && UserType == BASEP_USER_ELEVATED))
    {
        BasepQueryManifestRunLevel(ExePath, &ManifestLevel);
        RunLevelInfo = &ManifestLevel;
    }

    if (RunLevelInfo != NULL && RunLevelInfo->RunLevel != ACTCTX_RUN_LEVEL_UNSPECIFIED)
    {
        switch (RunLevelInfo->RunLevel)
        {
            case ACTCTX_RUN_LEVEL_HIGHEST_AVAILABLE:
                Level = BASEP_RUN_HIGHEST_AVAILABLE;
                break;

            case ACTCTX_RUN_LEVEL_REQUIRE_ADMIN:
                Level = BASEP_RUN_REQUIRE_ADMIN;
                break;

            default:
                Level = BASEP_RUN_AS_INVOKER;
                break;
        }

        if (RunLevelInfo->UiAccess)
            Level += BASEP_RUN_UI_ACCESS;

        /* A manifest turns off virtualization and installer detection */
        *Flags &= ~(BASEP_ELEVATION_UAC_ACTIVE | BASEP_ELEVATION_VIRTUALIZE);
        Source = BASEP_REASON_MANIFEST;
    }

    if (CompatFlags & 0x100000000ULL)
        *Flags &= ~BASEP_ELEVATION_UAC_ACTIVE;
    if ((CompatFlags & 0x400000000ULL) && Level == BASEP_RUN_AS_INVOKER)
        Level = BASEP_RUN_HIGHEST_AVAILABLE;

    if (!(*Flags & BASEP_ELEVATION_CHECK_CALLER) || Level == BASEP_RUN_AS_INVOKER || !HaveUserType)
        goto Done;

    if (BasepNeedsElevation(UserType, Level))
    {
        Status = STATUS_ELEVATION_REQUIRED;
        goto Done;
    }

    /* The caller already runs with what the image wants */
    if (UserType == BASEP_USER_ELEVATED ||
        UserType == BASEP_USER_SPLIT_LIMITED ||
        UserType >= BASEP_RUN_UI_ACCESS)
    {
        *Flags &= ~BASEP_ELEVATION_UAC_ACTIVE;
    }
    Level = BASEP_RUN_AS_INVOKER;

Done:
    if (CallerToken != NULL && CallerToken != TokenHandle)
        NtClose(CallerToken);
    if (RunLevel != NULL)
        *RunLevel = Level;
    if (Reason != NULL)
        *Reason = Source;

    return Status;
}

/**
 * @brief Reports whether UAC is on.
 *
 * @param[out] Enabled
 * TRUE when UAC is enabled.
 */
DWORD
WINAPI
CheckElevationEnabled(
    _Out_ PBOOL Enabled)
{
    ULONG ElevationFlags = 0;
    NTSTATUS Status;

    Status = RtlQueryElevationFlags(&ElevationFlags);
    if (NT_SUCCESS(Status))
        *Enabled = (ElevationFlags & 0x1) != 0;

    return RtlNtStatusToDosErrorNoTeb(Status);
}

/**
 * @brief Finds the run level of an image and whether a caller must elevate to start it.
 *
 * @param[in] ExePath
 * Win32 path of the image.
 *
 * @param[in,out] Flags
 * See BaseCheckElevation.
 *
 * @param[in] TokenHandle
 * Token of the caller, or NULL for the current process.
 *
 * @param[out] RunLevel
 * Run level the image needs.
 *
 * @param[out] Reason
 * Where the run level came from.
 *
 * @return A Win32 error code, ERROR_ELEVATION_REQUIRED when the caller must elevate.
 */
DWORD
WINAPI
CheckElevation(
    _In_ LPCWSTR ExePath,
    _Inout_ PDWORD Flags,
    _In_opt_ HANDLE TokenHandle,
    _Out_opt_ PDWORD RunLevel,
    _Out_opt_ PDWORD Reason)
{
    ACTIVATION_CONTEXT_RUN_LEVEL_INFORMATION ManifestLevel;
    HANDLE FileHandle;
    NTSTATUS Status;

    FileHandle = CreateFileW(ExePath,
                             GENERIC_READ,
                             FILE_SHARE_READ | FILE_SHARE_DELETE,
                             NULL,
                             OPEN_EXISTING,
                             FILE_ATTRIBUTE_NORMAL,
                             NULL);
    if (FileHandle == INVALID_HANDLE_VALUE)
        return GetLastError();

    BasepQueryManifestRunLevel(ExePath, &ManifestLevel);

    Status = BaseCheckElevation(NtCurrentProcess(),
                                FileHandle,
                                ExePath,
                                Flags,
                                0,
                                &ManifestLevel,
                                NULL,
                                0,
                                TokenHandle,
                                RunLevel,
                                Reason);

    CloseHandle(FileHandle);
    return NT_SUCCESS(Status) ? ERROR_SUCCESS : RtlNtStatusToDosErrorNoTeb(Status);
}
