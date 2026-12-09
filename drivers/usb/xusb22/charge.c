/*
 * PROJECT:     ReactOS Game Controller Stack
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Play & Charge cable pairing
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "xusb22.h"

#define NDEBUG
#include <debug.h>

/* Shows up as "Xchg" in pool dumps */
#define XUSB_CHARGE_TAG  'gchX'

/* Work id and period of the pairing state machine, in work ticks */
#define XUSB_CHARGE_WORK    1
#define XUSB_CHARGE_PERIOD  100

/* Vendor requests of the cable */
#define XUSB_CHARGE_ID_REQUEST    0xC0
#define XUSB_CHARGE_BIND_REQUEST  0x41

/* Rounds the cable gets to bring its controller up after a bind */
#define XUSB_CHARGE_PATIENCE  10

typedef enum _XUSB_CHARGE_STATE
{
    XusbChargeStateQueryId,
    XusbChargeStateWaitId,
    XusbChargeStateFindBind,
    XusbChargeStateBinding,
    XusbChargeStateWaitPad,
    XusbChargeStatePaired
} XUSB_CHARGE_STATE;

/** The Play & Charge cable of a bus. Sent transfers hold a reference. */
typedef struct _XUSB_CHARGE
{
    LONG References;
    PXUSB_BUS Bus;
    XUSB_CHARGE_STATE State;
    BOOLEAN IdValid;
    BOOLEAN IdPending;
    BOOLEAN BindPending;
    UCHAR Patience;
    ULONG Id;
    UCHAR Bind[XUSB_BIND_SIZE];
    PXUSB_PAD Pad;
} XUSB_CHARGE, *PXUSB_CHARGE;

static
VOID
NTAPI
XusbChargeRelease(
    _In_ PXUSB_CHARGE Charge)
{
    if (InterlockedDecrement(&Charge->References) == 0)
        ExFreePoolWithTag(Charge, XUSB_CHARGE_TAG);
}

static
VOID
NTAPI
XusbChargeIdDone(
    _In_ PVOID Owner,
    _In_ ULONG Cookie,
    _In_ NTSTATUS Status,
    _In_reads_bytes_(Length) PUCHAR Data,
    _In_ ULONG Length)
{
    PXUSB_CHARGE Charge = Owner;

    UNREFERENCED_PARAMETER(Cookie);

    if (!NT_ERROR(Status) && Length >= XUSB_ID_SIZE)
    {
        Charge->Id = Data[0] | (Data[1] << 8) | (Data[2] << 16) | ((ULONG)Data[3] << 24);
        Charge->IdValid = TRUE;
    }

    Charge->IdPending = FALSE;
    XusbChargeRelease(Charge);
}

static
VOID
NTAPI
XusbChargeBindDone(
    _In_ PVOID Owner,
    _In_ ULONG Cookie,
    _In_ NTSTATUS Status,
    _In_reads_bytes_(Length) PUCHAR Data,
    _In_ ULONG Length)
{
    PXUSB_CHARGE Charge = Owner;

    UNREFERENCED_PARAMETER(Cookie);
    UNREFERENCED_PARAMETER(Status);
    UNREFERENCED_PARAMETER(Data);
    UNREFERENCED_PARAMETER(Length);

    Charge->BindPending = FALSE;
    XusbChargeRelease(Charge);
}

static
BOOLEAN
NTAPI
XusbChargeQueryId(
    _In_ PXUSB_CHARGE Charge)
{
    NTSTATUS Status;

    InterlockedIncrement(&Charge->References);
    Charge->IdPending = TRUE;

    Status = XusbSendControl(Charge->Bus,
                             XUSB_VENDOR_DEVICE_IN,
                             XUSB_CHARGE_ID_REQUEST,
                             0,
                             0,
                             XUSB_ID_SIZE,
                             XusbChargeIdDone,
                             Charge,
                             0);
    if (NT_SUCCESS(Status))
        return TRUE;

    Charge->IdPending = FALSE;
    XusbChargeRelease(Charge);
    return FALSE;
}

static
BOOLEAN
NTAPI
XusbChargeSendBind(
    _In_ PXUSB_CHARGE Charge)
{
    NTSTATUS Status;

    InterlockedIncrement(&Charge->References);
    Charge->BindPending = TRUE;

    Status = XusbSendControlOut(Charge->Bus,
                                XUSB_CHARGE_BIND_REQUEST,
                                0x0001,
                                0,
                                Charge->Bind,
                                sizeof(Charge->Bind),
                                XusbChargeBindDone,
                                Charge,
                                0);
    if (NT_SUCCESS(Status))
        return TRUE;

    Charge->BindPending = FALSE;
    XusbChargeRelease(Charge);
    return FALSE;
}

/**
 * @brief
 * Takes the binding record of the receivers in bus order until one has a valid one.
 */
static
BOOLEAN
NTAPI
XusbChargeFindBind(
    _In_ PXUSB_CHARGE Charge)
{
    PXUSB_BUS Bus;
    ULONG Index;
    KIRQL Irql;

    for (Index = 0; Index < XUSB_MAX_BUSES; Index++)
    {
        KeAcquireSpinLock(&XusbGlobals.Lock, &Irql);
        Bus = XusbGlobals.Buses[Index];
        if (Bus != NULL)
            RtlCopyMemory(Charge->Bind, Bus->Bind, sizeof(Charge->Bind));
        KeReleaseSpinLock(&XusbGlobals.Lock, Irql);

        if (Bus != NULL && Bus->BindValid)
            return TRUE;
    }

    return FALSE;
}

static
VOID
NTAPI
XusbChargeStep(
    _In_ PXUSB_CHARGE Charge)
{
    switch (Charge->State)
    {
        case XusbChargeStateQueryId:
            Charge->State = XusbChargeStateWaitId;
            if (!XusbChargeQueryId(Charge))
                Charge->State = XusbChargeStateQueryId;
            break;

        case XusbChargeStateWaitId:
            if (Charge->IdValid)
                Charge->State = XusbChargeStateFindBind;
            else if (!Charge->IdPending)
                Charge->State = XusbChargeStateQueryId;
            break;

        case XusbChargeStateFindBind:
            if (!XusbChargeFindBind(Charge))
                break;

            Charge->State = XusbChargeStateBinding;
            if (!XusbChargeSendBind(Charge))
                Charge->State = XusbChargeStateFindBind;
            break;

        case XusbChargeStateBinding:
            if (!Charge->BindPending)
            {
                Charge->Patience = XUSB_CHARGE_PATIENCE;
                Charge->State = XusbChargeStateWaitPad;
            }
            break;

        case XusbChargeStateWaitPad:
            if (Charge->Pad != NULL)
            {
                Charge->State = XusbChargeStatePaired;
                break;
            }

            Charge->Patience -= 1;
            if (Charge->Patience == 0)
                Charge->State = XusbChargeStateFindBind;
            break;

        case XusbChargeStatePaired:
            if (Charge->Pad == NULL)
                Charge->State = XusbChargeStateFindBind;
            break;
    }
}

static
VOID
NTAPI
XusbChargeWork(
    _In_ PVOID Client,
    _In_ UCHAR Id)
{
    if (Id == XUSB_CHARGE_WORK)
        XusbChargeStep(Client);
}

NTSTATUS
NTAPI
XusbCreateCharge(
    _In_ PXUSB_BUS Bus)
{
    PXUSB_CHARGE Charge;

    Charge = ExAllocatePoolZero(NonPagedPoolNx, sizeof(*Charge), XUSB_CHARGE_TAG);
    if (Charge == NULL)
        return STATUS_INSUFFICIENT_RESOURCES;

    Charge->References = 1;
    Charge->Bus = Bus;
    Charge->State = XusbChargeStateQueryId;
    Bus->Charge = Charge;
    return STATUS_SUCCESS;
}

VOID
NTAPI
XusbDestroyCharge(
    _In_ PXUSB_BUS Bus)
{
    PXUSB_CHARGE Charge;
    KIRQL Irql;

    KeAcquireSpinLock(&XusbGlobals.Lock, &Irql);
    Charge = Bus->Charge;
    Bus->Charge = NULL;
    KeReleaseSpinLock(&XusbGlobals.Lock, Irql);

    if (Charge == NULL)
        return;

    XusbWorkRemove(&Bus->Work, Charge, XUSB_CHARGE_WORK);
    XusbChargeRelease(Charge);
}

VOID
NTAPI
XusbChargeD0Entry(
    _In_ PXUSB_BUS Bus)
{
    if (Bus->Charge != NULL)
        XusbWorkAdd(&Bus->Work, Bus->Charge, XusbChargeWork, XUSB_CHARGE_WORK, XUSB_CHARGE_PERIOD);
}

VOID
NTAPI
XusbChargeD0Exit(
    _In_ PXUSB_BUS Bus)
{
    if (Bus->Charge != NULL)
        XusbWorkRemove(&Bus->Work, Bus->Charge, XUSB_CHARGE_WORK);
}

/**
 * @brief
 * A pad came or went. The first cable whose ID matches the pad's records it.
 */
VOID
NTAPI
XusbNotifyJumped(
    _In_ PXUSB_PAD Pad,
    _In_ BOOLEAN Connected)
{
    PXUSB_CHARGE Charge;
    PXUSB_BUS Bus;
    ULONG Index;
    KIRQL Irql;

    KeAcquireSpinLock(&XusbGlobals.Lock, &Irql);
    for (Index = 0; Index < XUSB_MAX_BUSES; Index++)
    {
        Bus = XusbGlobals.Buses[Index];
        Charge = (Bus != NULL) ? Bus->Charge : NULL;
        if (Charge == NULL || !Charge->IdValid || Charge->Id != Pad->DeviceId)
            continue;

        Charge->Pad = Connected ? Pad : NULL;
        break;
    }
    KeReleaseSpinLock(&XusbGlobals.Lock, Irql);
}
