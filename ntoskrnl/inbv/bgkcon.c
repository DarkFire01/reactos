/*
 * PROJECT:     ReactOS Kernel
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Boot graphics console used by the console driver
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/* INCLUDES ******************************************************************/

#include <ntoskrnl.h>
#define NDEBUG
#include <debug.h>

/*
 * The console calls go to a display provider that registers with the boot
 * graphics library. No such provider exists here, so every call fails the way
 * Windows fails them while no provider is registered.
 */

/* FUNCTIONS *****************************************************************/

/**
 * @brief Gets the geometry of the boot graphics console.
 *
 * @param[out] ConsoleState
 * Receives the display and font size.
 *
 * @return STATUS_UNSUCCESSFUL, no console provider is registered.
 */
NTSTATUS
NTAPI
BgkGetConsoleState(
    _Out_ PVOID ConsoleState)
{
    UNREFERENCED_PARAMETER(ConsoleState);
    return STATUS_UNSUCCESSFUL;
}

/**
 * @brief Draws one character cell on the boot graphics console.
 * @return STATUS_UNSUCCESSFUL, no console provider is registered.
 */
NTSTATUS
NTAPI
BgkDisplayCharacter(
    _In_ USHORT Character,
    _In_ ULONG Column,
    _In_ ULONG Row,
    _In_ ULONG TextColor,
    _In_ ULONG BackColor)
{
    UNREFERENCED_PARAMETER(Character);
    UNREFERENCED_PARAMETER(Column);
    UNREFERENCED_PARAMETER(Row);
    UNREFERENCED_PARAMETER(TextColor);
    UNREFERENCED_PARAMETER(BackColor);
    return STATUS_UNSUCCESSFUL;
}

/**
 * @brief Moves the cursor of the boot graphics console. A height of 0 hides it.
 * @return STATUS_UNSUCCESSFUL, no console provider is registered.
 */
NTSTATUS
NTAPI
BgkSetCursor(
    _In_ ULONG Column,
    _In_ ULONG Row,
    _In_ ULONG Height)
{
    UNREFERENCED_PARAMETER(Column);
    UNREFERENCED_PARAMETER(Row);
    UNREFERENCED_PARAMETER(Height);
    return STATUS_UNSUCCESSFUL;
}
