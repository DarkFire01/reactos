/*
 * PROJECT:     ReactOS Win32k subsystem
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Display auto rotation preferences and state
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include <win32k.h>
DBG_DEFAULT_CHANNEL(UserMisc);

/* Bits of ORIENTATION_PREFERENCE no caller may set */
#define ROTATION_PREFERENCE_INVALID 0x3FFFFFF0

/* AR_STATE bits */
#define ROTATION_STATE_DISABLED     0x01
#define ROTATION_STATE_NO_SENSOR    0x10

static
ULONG
UserQueryRotationSetting(
    _In_ PCWSTR Name,
    _In_ ULONG Default)
{
    UNICODE_STRING KeyName = RTL_CONSTANT_STRING(L"\\Registry\\Machine\\Software\\Microsoft\\Windows\\CurrentVersion\\AutoRotation");
    UCHAR Buffer[FIELD_OFFSET(KEY_VALUE_PARTIAL_INFORMATION, Data) + sizeof(ULONG)];
    PKEY_VALUE_PARTIAL_INFORMATION Value = (PKEY_VALUE_PARTIAL_INFORMATION)Buffer;
    OBJECT_ATTRIBUTES Attributes;
    UNICODE_STRING ValueName;
    HANDLE Key;
    ULONG Length;
    ULONG Result = Default;

    InitializeObjectAttributes(&Attributes, &KeyName, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (!NT_SUCCESS(ZwOpenKey(&Key, KEY_READ, &Attributes)))
        return Default;

    RtlInitUnicodeString(&ValueName, Name);
    if (NT_SUCCESS(ZwQueryValueKey(Key, &ValueName, KeyValuePartialInformation, Value, sizeof(Buffer), &Length)) &&
        Value->Type == REG_DWORD && Value->DataLength == sizeof(ULONG))
    {
        Result = *(PULONG)Value->Data;
    }

    ZwClose(Key);
    return Result;
}

/**
 * @brief
 * Gets the orientation preference of the calling process.
 */
BOOL
APIENTRY
NtUserGetDisplayAutoRotationPreferences(
    _Out_ PULONG pOrientation)
{
    PPROCESSINFO ppi;
    ULONG Preference;
    BOOL Ret = TRUE;

    UserEnterShared();

    ppi = PsGetCurrentProcessWin32Process();
    Preference = ppi ? ppi->AutoRotationPreference : 0;

    _SEH2_TRY
    {
        ProbeForWrite(pOrientation, sizeof(*pOrientation), sizeof(ULONG));
        *pOrientation = Preference;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastNtError(_SEH2_GetExceptionCode());
        Ret = FALSE;
    }
    _SEH2_END;

    UserLeave();
    return Ret;
}

/**
 * @brief
 * Sets the orientation preference of the calling process. It stays with the
 * process; with no rotation manager nothing reorients the display for it.
 */
BOOL
APIENTRY
NtUserSetDisplayAutoRotationPreferences(
    _In_ ULONG Orientation)
{
    PPROCESSINFO ppi;
    BOOL Ret = FALSE;

    UserEnterExclusive();

    ppi = PsGetCurrentProcessWin32Process();
    if (Orientation & ROTATION_PREFERENCE_INVALID)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
    }
    else if (ppi)
    {
        ppi->AutoRotationPreference = Orientation;
        Ret = TRUE;
    }

    UserLeave();
    return Ret;
}

/**
 * @brief
 * Reports whether the display rotates with the device, from the auto rotation
 * settings and whether an orientation sensor is present.
 */
BOOL
APIENTRY
NtUserGetAutoRotationState(
    _Out_ PULONG pState)
{
    ULONG State = 0;
    BOOL Ret = FALSE;

    UserEnterExclusive();

    if (!pState)
    {
        EngSetLastError(ERROR_INVALID_PARAMETER);
        goto Leave;
    }

    if (!UserQueryRotationSetting(L"Enable", 1))
        State |= ROTATION_STATE_DISABLED;
    if (UserQueryRotationSetting(L"SensorPresent", 0) != 1)
        State |= ROTATION_STATE_NO_SENSOR;

    _SEH2_TRY
    {
        ProbeForWrite(pState, sizeof(*pState), sizeof(ULONG));
        *pState = State;
        Ret = TRUE;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastNtError(_SEH2_GetExceptionCode());
    }
    _SEH2_END;

Leave:
    UserLeave();
    return Ret;
}

/* EOF */
