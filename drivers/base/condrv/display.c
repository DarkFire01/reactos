/*
 * PROJECT:     ReactOS Console Driver
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Console output on the boot graphics display
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "condrvp.h"

#define NDEBUG
#include <debug.h>

/* Colors of the sixteen console attributes as 0xRRGGBB */
static const ULONG ConDrvConsoleColors[16] =
{
    0x000000, 0x000080, 0x008000, 0x008080,
    0x800000, 0x800080, 0x808000, 0xC0C0C0,
    0x808080, 0x0000FF, 0x00FF00, 0x00FFFF,
    0xFF0000, 0xFF00FF, 0xFFFF00, 0xFFFFFF
};

/**
 * @brief Handles \Display opens.
 *
 * Needs SeTcbPrivilege and a boot graphics console. Silos get no display.
 */
NTSTATUS
ConDrvOpenDisplay(
    _Inout_ PIRP Irp,
    _In_ ULONG Parameter)
{
    PACCESS_STATE AccessState;
    PRIVILEGE_SET Privileges;
    PCONDRV_DISPLAY Display;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(Parameter);

    if (PsIsCurrentThreadInServerSilo())
        return ConDrvFinishIrp(Irp, STATUS_NOT_SUPPORTED, 0);

    AccessState = IoGetCurrentIrpStackLocation(Irp)->Parameters.Create.SecurityContext->AccessState;

    Privileges.PrivilegeCount = 1;
    Privileges.Control = PRIVILEGE_SET_ALL_NECESSARY;
    Privileges.Privilege[0].Luid = SeExports->SeTcbPrivilege;
    Privileges.Privilege[0].Attributes = 0;

    if (!SePrivilegeCheck(&Privileges, &AccessState->SubjectSecurityContext, Irp->RequestorMode))
        return ConDrvFinishIrp(Irp, STATUS_PRIVILEGE_NOT_HELD, 0);

    /* The display geometry is read once and kept for every later open */
    KeEnterCriticalRegion();
    Status = RtlRunOnceBeginInitialize(&ConDrvGlobals.DisplayOnce, 0, NULL);
    if (Status == STATUS_PENDING)
    {
        Status = BgkGetConsoleState(&ConDrvGlobals.DisplayState);
        if (NT_SUCCESS(Status))
        {
            Status = RtlRunOnceComplete(&ConDrvGlobals.DisplayOnce, 0, NULL);
        }
        else
        {
            RtlRunOnceComplete(&ConDrvGlobals.DisplayOnce, RTL_RUN_ONCE_INIT_FAILED, NULL);
        }
    }
    KeLeaveCriticalRegion();

    if (!NT_SUCCESS(Status))
        return ConDrvFinishIrp(Irp, Status, 0);

    Display = ExAllocatePool2(POOL_FLAG_PAGED | POOL_FLAG_USE_QUOTA, sizeof(*Display), CONDRV_TAG_DISPLAY);
    if (Display == NULL)
        return ConDrvFinishIrp(Irp, STATUS_INSUFFICIENT_RESOURCES, 0);

    Display->Kind = ConDrvDisplayObject;
    IoGetCurrentIrpStackLocation(Irp)->FileObject->FsContext = Display;
    return ConDrvFinishIrp(Irp, STATUS_SUCCESS, 0);
}

NTSTATUS
ConDrvDisplayClose(
    _In_ PCONDRV_DISPLAY Display,
    _Inout_ PIRP Irp)
{
    ExFreePoolWithTag(Display, 0);
    return ConDrvFinishIrp(Irp, STATUS_SUCCESS, 0);
}

/**
 * @brief Copies an 8 byte size pair to the caller.
 */
static
NTSTATUS
ConDrvReturnSize(
    _In_ KPROCESSOR_MODE PreviousMode,
    _Out_writes_bytes_(Length) PVOID Buffer,
    _In_ ULONG Length,
    _In_ ULONG Width,
    _In_ ULONG Height,
    _Out_ PULONG_PTR Information)
{
    if (Length < sizeof(CD_IO_DISPLAY_SIZE))
        return STATUS_INVALID_BUFFER_SIZE;

    if (PreviousMode != KernelMode)
        ProbeForWrite(Buffer, Length, sizeof(ULONG));

    ((PCD_IO_DISPLAY_SIZE)Buffer)->Width = Width;
    ((PCD_IO_DISPLAY_SIZE)Buffer)->Height = Height;

    *Information = sizeof(CD_IO_DISPLAY_SIZE);
    return STATUS_SUCCESS;
}

/**
 * @brief Draws the cells of one row that changed and records them as drawn.
 */
static
NTSTATUS
ConDrvDrawRow(
    _In_ KPROCESSOR_MODE PreviousMode,
    _In_reads_bytes_(Length) PVOID Buffer,
    _In_ ULONG Length)
{
    ULONG Width = ConDrvGlobals.DisplayState.Size.Width;
    CD_IO_ROW_INFORMATION Row;
    CD_IO_CHARACTER Cell;
    ULONG Column;

    if (Length < sizeof(Row))
        return STATUS_INVALID_BUFFER_SIZE;

    if (PreviousMode != KernelMode)
    {
        ProbeForRead(Buffer, sizeof(Row), sizeof(ULONG));
        Row = *(PCD_IO_ROW_INFORMATION)Buffer;
        ProbeForRead(Row.New, Width * sizeof(CD_IO_CHARACTER), sizeof(ULONG));
        ProbeForWrite(Row.Old, Width * sizeof(CD_IO_CHARACTER), sizeof(ULONG));
    }
    else
    {
        Row = *(PCD_IO_ROW_INFORMATION)Buffer;
    }

    if ((Row.Index < 0) || ((ULONG)Row.Index >= ConDrvGlobals.DisplayState.Size.Height))
        return STATUS_INVALID_PARAMETER;

    for (Column = 0; Column < Width; Column++)
    {
        Cell = Row.New[Column];
        if ((Cell.Character == Row.Old[Column].Character) && (Cell.Attribute == Row.Old[Column].Attribute))
            continue;

        BgkDisplayCharacter(Cell.Character,
                            Column,
                            (ULONG)Row.Index,
                            ConDrvConsoleColors[Cell.Attribute & 0xF],
                            ConDrvConsoleColors[(Cell.Attribute >> 4) & 0xF]);

        Row.Old[Column] = Cell;
    }

    return STATUS_SUCCESS;
}

/**
 * @brief Moves the boot graphics cursor, hiding it when it is not visible.
 */
static
NTSTATUS
ConDrvMoveCursor(
    _In_ KPROCESSOR_MODE PreviousMode,
    _In_reads_bytes_(Length) PVOID Buffer,
    _In_ ULONG Length)
{
    CD_IO_CURSOR_INFORMATION Cursor;

    if (Length < sizeof(Cursor))
        return STATUS_INVALID_BUFFER_SIZE;

    if (PreviousMode != KernelMode)
        ProbeForRead(Buffer, sizeof(Cursor), sizeof(ULONG));

    Cursor = *(PCD_IO_CURSOR_INFORMATION)Buffer;

    return BgkSetCursor(Cursor.Column, Cursor.Row, Cursor.IsVisible ? Cursor.Height : 0);
}

/**
 * @brief Display control requests. They never need an IRP.
 */
BOOLEAN
ConDrvDisplayFastIoctl(
    _In_ PCONDRV_DISPLAY Display,
    _In_opt_ PVOID InputBuffer,
    _In_ ULONG InputLength,
    _In_opt_ PVOID OutputBuffer,
    _In_ ULONG OutputLength,
    _In_ ULONG IoControlCode,
    _Out_ PIO_STATUS_BLOCK IoStatus)
{
    KPROCESSOR_MODE PreviousMode = ExGetPreviousMode();
    PCONDRV_DISPLAY_STATE State = &ConDrvGlobals.DisplayState;
    NTSTATUS Status;

    UNREFERENCED_PARAMETER(Display);

    IoStatus->Information = 0;

    _SEH2_TRY
    {
        switch (IoControlCode)
        {
            case IOCTL_CONDRV_GET_DISPLAY_SIZE:
                Status = ConDrvReturnSize(PreviousMode,
                                          OutputBuffer,
                                          OutputLength,
                                          State->Size.Width,
                                          State->Size.Height,
                                          &IoStatus->Information);
                break;

            case IOCTL_CONDRV_UPDATE_DISPLAY:
                Status = ConDrvDrawRow(PreviousMode, InputBuffer, InputLength);
                break;

            case IOCTL_CONDRV_SET_CURSOR:
                Status = ConDrvMoveCursor(PreviousMode, InputBuffer, InputLength);
                break;

            case IOCTL_CONDRV_GET_FONT_SIZE:
                Status = ConDrvReturnSize(PreviousMode,
                                          OutputBuffer,
                                          OutputLength,
                                          State->Font.Width,
                                          State->Font.Height,
                                          &IoStatus->Information);
                break;

            default:
                Status = STATUS_INVALID_DEVICE_REQUEST;
                break;
        }
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = _SEH2_GetExceptionCode();
    }
    _SEH2_END;

    IoStatus->Status = Status;
    return TRUE;
}
