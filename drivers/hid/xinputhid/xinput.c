/*
 * PROJECT:     ReactOS Game Controller Stack
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     XInput requests served from HID pad state
 * COPYRIGHT:   Copyright 2026 Justin Miller <justinmiller100@gmail.com>
 */

#include "xinputhid.h"

#define NDEBUG
#include <debug.h>

/* TOKEN_GROUPS attribute of a group that counts for access checks */
#define XIH_GROUP_ENABLED  0x00000004

/* Valid SendAccessibleNexus duration range, milliseconds */
#define XIH_NEXUS_MAX_DURATION  500

#define XIH_UNFILTERED_REQUEST  4

/* Caps reported for every pad: all buttons, full triggers, 10 bit sticks */
static const UCHAR XihCapsImage[16] =
{
    0xFF, 0xF7, 0xFF, 0xFF, 0xC0, 0xFF, 0xC0, 0xFF,
    0xC0, 0xFF, 0xC0, 0xFF, 0x00, 0x00, 0x00, 0x00
};

static
USHORT
NTAPI
XihGetWord(
    _In_reads_(2) const UCHAR *Data)
{
    return (USHORT)(Data[0] | (Data[1] << 8));
}

static
VOID
NTAPI
XihSetWord(
    _Out_writes_(2) PUCHAR Data,
    _In_ USHORT Value)
{
    Data[0] = (UCHAR)Value;
    Data[1] = (UCHAR)(Value >> 8);
}

static
VOID
NTAPI
XihSetLong(
    _Out_writes_(4) PUCHAR Data,
    _In_ ULONG Value)
{
    RtlCopyMemory(Data, &Value, sizeof(Value));
}

static
ULONG
NTAPI
XihGetLong(
    _In_reads_(4) const UCHAR *Data)
{
    ULONG Value;

    RtlCopyMemory(&Value, Data, sizeof(Value));
    return Value;
}

static
ULONG
NTAPI
XihRequestor(
    _In_ WDFREQUEST Request)
{
    return IoGetRequestorProcessId(WdfRequestWdmGetIrp(Request));
}

/**
 * @brief
 * Returns the parent process ID of the caller, or 0 when unknown.
 */
ULONG
NTAPI
XihRequestorParent(
    _In_ WDFREQUEST Request)
{
    PEPROCESS Process = IoGetRequestorProcess(WdfRequestWdmGetIrp(Request));

    if (!Process)
        return 0;

    return HandleToUlong(PsGetProcessInheritedFromUniqueProcessId(Process));
}

/**
 * @brief
 * TRUE when the calling thread runs as LocalSystem or holds it as an enabled group.
 */
BOOLEAN
NTAPI
XihIsLocalSystem(VOID)
{
    SECURITY_SUBJECT_CONTEXT Subject;
    PTOKEN_GROUPS Groups;
    PTOKEN_USER User;
    PACCESS_TOKEN Token;
    BOOLEAN System = FALSE;
    ULONG Index;

    SeCaptureSubjectContext(&Subject);
    Token = SeQuerySubjectContextToken(&Subject);

    if (NT_SUCCESS(SeQueryInformationToken(Token, TokenUser, (PVOID *)&User)))
    {
        System = RtlEqualSid(User->User.Sid, SeExports->SeLocalSystemSid);
        ExFreePool(User);
    }

    if (!System && NT_SUCCESS(SeQueryInformationToken(Token, TokenGroups, (PVOID *)&Groups)))
    {
        for (Index = 0; !System && Index < Groups->GroupCount; Index++)
        {
            System = (Groups->Groups[Index].Attributes & XIH_GROUP_ENABLED) &&
                     RtlEqualSid(Groups->Groups[Index].Sid, SeExports->SeLocalSystemSid);
        }
        ExFreePool(Groups);
    }

    SeReleaseSubjectContext(&Subject);
    return System;
}

static
PXIH_FILE
NTAPI
XihRequestFile(
    _In_ WDFREQUEST Request)
{
    WDFFILEOBJECT FileObject = WdfRequestGetFileObject(Request);

    return FileObject ? XihGetFile(FileObject) : NULL;
}

/** 0x80006000: revision, VID and PID */
static
VOID
NTAPI
XihGetInformation(
    _In_ PXIH_DEVICE Dev,
    _In_ WDFREQUEST Request)
{
    PUCHAR Out;
    NTSTATUS Status;

    Status = WdfRequestRetrieveOutputBuffer(Request, XIH_INFO_SIZE, (PVOID *)&Out, NULL);
    if (!NT_SUCCESS(Status))
    {
        WdfRequestComplete(Request, Status);
        return;
    }

    XihSetWord(&Out[0], XIH_REVISION);
    Out[2] = 1;
    Out[3] = 1;
    XihProbeCollection(Dev);
    XihSetLong(&Out[4], 0);
    XihSetWord(&Out[8], Dev->VendorId);
    XihSetWord(&Out[10], Dev->ProductId);
    WdfRequestCompleteWithInformation(Request, STATUS_SUCCESS, XIH_INFO_SIZE);
}

/** 0x8000E004: fixed caps, 24 bytes for 0x0101 or 36 bytes with identity for 0x0102 */
static
VOID
NTAPI
XihGetCapabilities(
    _In_ PXIH_DEVICE Dev,
    _In_ WDFREQUEST Request)
{
    PUCHAR In;
    PUCHAR Out;
    size_t InLength;
    size_t OutLength;
    NTSTATUS Status;

    Status = WdfRequestRetrieveInputBuffer(Request, 0, (PVOID *)&In, &InLength);
    if (NT_SUCCESS(Status))
        Status = WdfRequestRetrieveOutputBuffer(Request, 0, (PVOID *)&Out, &OutLength);
    if (!NT_SUCCESS(Status))
    {
        WdfRequestComplete(Request, Status);
        return;
    }

    if (InLength < 2 || OutLength < 2)
    {
        WdfRequestComplete(Request, STATUS_INVALID_PARAMETER);
        return;
    }

    switch (XihGetWord(In))
    {
        case 0x0101:
            if (InLength < 3 || OutLength < XIH_CAPS_0101_SIZE)
                break;

            XihSetWord(&Out[0], XIH_REVISION);
            Out[2] = 0;
            Out[3] = 1;
            RtlCopyMemory(&Out[4], XihCapsImage, sizeof(XihCapsImage));
            XihSetWord(&Out[20], 0);
            XihSetWord(&Out[22], 0xFFFF);
            WdfRequestCompleteWithInformation(Request, STATUS_SUCCESS, XIH_CAPS_0101_SIZE);
            return;

        case 0x0102:
            if (InLength < 3 || OutLength < XIH_CAPS_0102_SIZE)
                break;

            XihProbeCollection(Dev);
            XihSetWord(&Out[0], XIH_REVISION);
            Out[2] = 1;
            Out[3] = 1;
            XihSetWord(&Out[4], 0);
            if ((Dev->Battery & 0xE0000000) == 0x40000000)
            {
                XihSetWord(&Out[4], 2);
                Dev->Battery |= 0x40000000;
            }
            XihSetWord(&Out[6], Dev->VendorId);
            XihSetWord(&Out[8], Dev->ProductId);
            XihSetWord(&Out[10], Dev->Version);
            XihSetLong(&Out[12], 0);
            RtlCopyMemory(&Out[16], XihCapsImage, sizeof(XihCapsImage));
            XihSetWord(&Out[32], 0);
            XihSetWord(&Out[34], 0xFFFF);
            WdfRequestCompleteWithInformation(Request, STATUS_SUCCESS, XIH_CAPS_0102_SIZE);
            return;

        default:
            /* Windows leaves other versions pending forever */
            break;
    }

    WdfRequestComplete(Request, STATUS_INVALID_PARAMETER);
}

/** 0x8000E008: last LED pattern written through SetState */
static
VOID
NTAPI
XihGetLedState(
    _In_ PXIH_DEVICE Dev,
    _In_ WDFREQUEST Request)
{
    PUCHAR In;
    PUCHAR Out;
    NTSTATUS Status;

    Status = WdfRequestRetrieveInputBuffer(Request, 3, (PVOID *)&In, NULL);
    if (NT_SUCCESS(Status))
        Status = WdfRequestRetrieveOutputBuffer(Request, 3, (PVOID *)&Out, NULL);
    if (!NT_SUCCESS(Status))
    {
        WdfRequestComplete(Request, Status);
        return;
    }

    if (XihGetWord(In) > 0x0101)
    {
        WdfRequestComplete(Request, STATUS_INVALID_PARAMETER);
        return;
    }

    XihSetWord(&Out[0], XIH_REVISION);
    Out[2] = Dev->LedState;
    WdfRequestCompleteWithInformation(Request, STATUS_SUCCESS, 3);
}

/**
 * @brief
 * Decides what a caller may see of the current state.
 * @param Deliver   Receives the full image.
 * @param GuideOk   Guide and share bits are passed through.
 * @param Special   Chord and accessible nexus may force the guide bit.
 */
static
VOID
NTAPI
XihStatePolicy(
    _In_ ULONG Pid,
    _In_ ULONG Parent,
    _In_ BOOLEAN Background,
    _Out_ PBOOLEAN Deliver,
    _Out_ PBOOLEAN GuideOk,
    _Out_ PBOOLEAN Special)
{
    ULONG Focus = XihGlobals.FocusPid;
    ULONG Nexus = XihGlobals.NexusPid;
    BOOLEAN Exclusive = (XihGlobals.InputFlags & XIH_POLICY_EXCLUSIVE) != 0;
    BOOLEAN Locked = XihGlobals.DeviceLocked;
    BOOLEAN Owner = (Focus == Pid) || (Parent && Parent == Focus);

    if (!XihGlobals.FocusEnabled)
    {
        if (Exclusive)
        {
            *Deliver = Owner;
            *GuideOk = TRUE;
            *Special = FALSE;
        }
        else if (Locked)
        {
            *Deliver = *GuideOk = *Special = Owner;
        }
        else
        {
            *Deliver = TRUE;
            *GuideOk = TRUE;
            *Special = Owner || Background;
        }
        return;
    }

    *GuideOk = Nexus ? (Pid == Nexus) : TRUE;
    if (Exclusive)
    {
        *Deliver = Owner;
        *Special = FALSE;
        return;
    }

    *Deliver = Owner || (Background && !Locked);
    *Special = (Nexus && Pid == Nexus) ? FALSE : *Deliver;
}

static
VOID
NTAPI
XihGetState0101(
    _In_ PXIH_DEVICE Dev,
    _In_ WDFREQUEST Request,
    _Out_writes_(XIH_STATE_0101_SIZE) PUCHAR Out)
{
    PXIH_FILE File = XihRequestFile(Request);
    BOOLEAN Background = File ? File->Background : FALSE;
    ULONG Pid = XihRequestor(Request);
    ULONG Parent = XihRequestorParent(Request);
    PUCHAR Image = XIH_IMAGE(Dev);
    BOOLEAN Deliver;
    BOOLEAN GuideOk;
    BOOLEAN Special;
    ULONG Packet;

    XihSetWord(&Out[0], XIH_REVISION);
    Out[2] = 1;
    Out[3] = 0;
    Out[4] = 0xFF;
    RtlZeroMemory(&Out[5], XIH_IMAGE_SIZE);

    XihStartInput(Dev);
    XihStatePolicy(Pid, Parent, Background, &Deliver, &GuideOk, &Special);

    WdfSpinLockAcquire(Dev->Lock);

    Packet = XihGetLong(Image);
    if (Deliver || GuideOk || Special)
    {
        /* Keep the real counter ahead of any masked one handed out */
        if (Packet <= Dev->MaskedPacket)
        {
            Packet = Dev->MaskedPacket + 1;
            XihSetLong(Image, Packet);
        }

        if (Deliver)
            RtlCopyMemory(&Out[5], Image, XIH_IMAGE_SIZE);
        else
            XihSetLong(&Out[5], Packet);

        if (GuideOk)
        {
            if (Dev->Pad.Extra & XIH_EXTRA_GUIDE)
                Out[12] |= XIH_XUSB_GUIDE >> 8;
            if (Dev->Pad.Extra & XIH_EXTRA_SHARE)
                Out[28] |= 1;
        }

        if (Special &&
            (Dev->Pad.ChordMatched || Dev->AccessibleNexusPid == Pid ||
             (Dev->AccessibleNexusPid && Background)))
        {
            Out[12] |= XIH_XUSB_GUIDE >> 8;
        }
    }
    else
    {
        if (Dev->MaskedPacket <= Packet)
            Dev->MaskedPacket = Packet + 1;
        XihSetLong(&Out[5], Dev->MaskedPacket);
    }

    WdfSpinLockRelease(Dev->Lock);
    WdfRequestCompleteWithInformation(Request, STATUS_SUCCESS, XIH_STATE_0101_SIZE);
}

static
VOID
NTAPI
XihGetState0100(
    _In_ PXIH_DEVICE Dev,
    _In_ WDFREQUEST Request,
    _Out_writes_(XIH_STATE_0100_SIZE) PUCHAR Out)
{
    PXIH_FILE File = XihRequestFile(Request);
    BOOLEAN Background = File ? File->Background : FALSE;
    ULONG Pid = XihRequestor(Request);
    BOOLEAN Focused = (XihGlobals.FocusPid == Pid);
    BOOLEAN Deliver;
    ULONG Packet;

    RtlZeroMemory(Out, XIH_STATE_0100_SIZE);
    Out[0] = 1;
    Out[2] = 0xFF;

    XihStartInput(Dev);

    if (XihGlobals.InputFlags & XIH_POLICY_EXCLUSIVE)
        Deliver = Focused;
    else if (XihGlobals.FocusEnabled)
        Deliver = Focused || (Background && !XihGlobals.DeviceLocked);
    else
        Deliver = Focused || !XihGlobals.DeviceLocked;

    WdfSpinLockAcquire(Dev->Lock);

    Packet = XihGetLong(Dev->LegacyImage);
    if (Deliver)
    {
        if (Packet <= Dev->MaskedPacket)
            XihSetLong(Dev->LegacyImage, Dev->MaskedPacket + 1);
        RtlCopyMemory(&Out[3], Dev->LegacyImage, XIH_LEGACY_IMAGE_SIZE);
    }
    else
    {
        if (Dev->MaskedPacket <= Packet)
            Dev->MaskedPacket = Packet + 1;
        XihSetLong(&Out[3], Dev->MaskedPacket);
    }

    WdfSpinLockRelease(Dev->Lock);
    WdfRequestCompleteWithInformation(Request, STATUS_SUCCESS, XIH_STATE_0100_SIZE);
}

/** 0x8000E00C: 20 byte state for version 0x0100, 29 bytes for 0x0101 */
static
VOID
NTAPI
XihGetState(
    _In_ PXIH_DEVICE Dev,
    _In_ WDFREQUEST Request)
{
    USHORT Version = 0x0100;
    size_t InLength;
    size_t OutLength;
    NTSTATUS Status;
    PUCHAR In;
    PUCHAR Out;

    Status = WdfRequestRetrieveInputBuffer(Request, 1, (PVOID *)&In, &InLength);
    if (NT_SUCCESS(Status))
    {
        Status = WdfRequestRetrieveOutputBuffer(Request, XIH_STATE_0100_SIZE,
                                                (PVOID *)&Out, &OutLength);
    }
    if (!NT_SUCCESS(Status))
    {
        WdfRequestComplete(Request, Status);
        return;
    }

    if (InLength >= 2)
    {
        Version = XihGetWord(In);
        if (Version > 0x0101)
        {
            WdfRequestComplete(Request, STATUS_INVALID_PARAMETER);
            return;
        }

        /* Windows answers a short buffer with success and no data */
        if (OutLength < XIH_STATE_0101_SIZE)
        {
            WdfRequestComplete(Request, STATUS_SUCCESS);
            return;
        }
    }

    if (Version == 0x0101)
        XihGetState0101(Dev, Request, Out);
    else if (Version == 0x0100)
        XihGetState0100(Dev, Request, Out);
    else
        WdfRequestComplete(Request, STATUS_INVALID_PARAMETER);
}

/** 0x8000A010: rumble and LED, extended form carries trigger motors */
static
VOID
NTAPI
XihSetState(
    _In_ PXIH_DEVICE Dev,
    _In_ WDFREQUEST Request)
{
    ULONG Pid;
    ULONG Parent;
    size_t Length;
    NTSTATUS Status;
    BOOLEAN Allowed;
    BOOLEAN Extended = FALSE;
    PUCHAR In;

    Status = WdfRequestRetrieveInputBuffer(Request, 5, (PVOID *)&In, &Length);
    if (!NT_SUCCESS(Status))
    {
        WdfRequestComplete(Request, Status);
        return;
    }

    if (Length >= 7)
    {
        if (XihGetWord(&In[5]) != 0x0101 || Length < 9)
        {
            WdfRequestComplete(Request, STATUS_INVALID_PARAMETER);
            return;
        }
        Extended = TRUE;
    }

    if (In[4] & 0x02)
    {
        Pid = XihRequestor(Request);
        Parent = XihRequestorParent(Request);

        Allowed = !(XihGlobals.InputFlags & XIH_POLICY_EXCLUSIVE) ||
                  Pid == XihGlobals.FocusPid ||
                  (XihGlobals.AdminPid && Pid == XihGlobals.AdminPid) ||
                  (Parent && Parent == XihGlobals.FocusPid) ||
                  (XihGlobals.NexusPid && Pid == XihGlobals.NexusPid);

        if (Allowed)
        {
            XihRumble(Dev, In[2], In[3], Extended ? In[7] : 0, Extended ? In[8] : 0);
        }
    }

    if (In[4] & 0x01)
        Dev->LedState = In[1];

    WdfRequestComplete(Request, STATUS_SUCCESS);
}

/** 0x8000E018: battery report for version 0x0102 */
static
VOID
NTAPI
XihGetBattery(
    _In_ PXIH_DEVICE Dev,
    _In_ WDFREQUEST Request)
{
    size_t InLength;
    size_t OutLength;
    NTSTATUS Status;
    ULONG Level;
    PUCHAR In;
    PUCHAR Out;

    Status = WdfRequestRetrieveInputBuffer(Request, 4, (PVOID *)&In, &InLength);
    if (NT_SUCCESS(Status))
        Status = WdfRequestRetrieveOutputBuffer(Request, 4, (PVOID *)&Out, &OutLength);
    if (!NT_SUCCESS(Status))
    {
        WdfRequestComplete(Request, Status);
        return;
    }

    if (XihGetWord(In) != 0x0102)
    {
        WdfRequestComplete(Request, STATUS_INVALID_PARAMETER);
        return;
    }

    XihSetLong(Out, XIH_REVISION);

    /* Only the gamepad itself (type 0) has a battery here */
    if (!In[3] && (Dev->Battery & 0xC0))
    {
        if ((Dev->Battery & 0xE0000000) != 0x40000000)
        {
            Out[2] = 1;
            Out[3] = 3;
        }

        Level = Dev->Battery & 0x0C;
        if (Level)
        {
            Out[2] = (Level == 0x04) ? 2 : (Level == 0x08) ? 3 : 0xFF;
            Out[3] = (UCHAR)(Dev->Battery & 0x03);
        }
    }

    WdfRequestCompleteWithInformation(Request, STATUS_SUCCESS, 4);
}

/** 0x8000E3FC: extended information blocks; type 2 carries the identity */
static
VOID
NTAPI
XihGetInformationEx(
    _In_ PXIH_DEVICE Dev,
    _In_ WDFREQUEST Request)
{
    NTSTATUS Status;
    ULONG Index;
    PUCHAR In;
    PUCHAR Out;

    Status = WdfRequestRetrieveInputBuffer(Request, XIH_INFO_EX_REQUEST, (PVOID *)&In, NULL);
    if (NT_SUCCESS(Status))
        Status = WdfRequestRetrieveOutputBuffer(Request, XIH_INFO_EX_SIZE, (PVOID *)&Out, NULL);
    if (!NT_SUCCESS(Status))
    {
        WdfRequestComplete(Request, Status);
        return;
    }

    if (XihGetWord(In) != 0x0104)
    {
        WdfRequestComplete(Request, STATUS_INVALID_PARAMETER);
        return;
    }

    Out[2] = 0;
    switch (In[2])
    {
        case 0:
            for (Index = 0; Index < 16; Index++)
            {
                Out[5 + Index * 27] = 0;
                Out[5 + Index * 27 + 19] = 0;
            }
            XihSetWord(&Out[3], 432);
            break;

        case 1:
            for (Index = 0; Index < 16; Index++)
                RtlZeroMemory(&Out[5 + Index * 59], 3);
            XihSetWord(&Out[3], 944);
            break;

        case 2:
            Out[29] = 0;
            XihProbeCollection(Dev);
            XihSetWord(&Out[23], Dev->VendorId);
            XihSetWord(&Out[25], Dev->ProductId);
            XihSetWord(&Out[27], Dev->Version);
            XihSetWord(&Out[3], 32);
            break;

        default:
            XihSetWord(&Out[3], 0);
            Out[2] = 1;
            break;
    }

    WdfRequestCompleteWithInformation(Request, STATUS_SUCCESS, XIH_INFO_EX_SIZE);
}

/** 0x8000E3AC: input change wait, answered at once when the caller's focus mode already holds */
static
VOID
NTAPI
XihWaitForInput(
    _In_ PXIH_DEVICE Dev,
    _In_ WDFREQUEST Request)
{
    PXIH_REQUEST Context;
    size_t InLength;
    size_t OutLength;
    NTSTATUS Status;
    ULONG Pid;
    PUCHAR In;
    PUCHAR Out;

    Status = WdfRequestRetrieveInputBuffer(Request, 1, (PVOID *)&In, &InLength);
    if (NT_SUCCESS(Status))
        Status = WdfRequestRetrieveOutputBuffer(Request, 2, (PVOID *)&Out, &OutLength);
    if (!NT_SUCCESS(Status))
        goto Complete;

    /* Windows completes malformed waits with success and no data */
    if (InLength < 4 || XihGetWord(In) != 0x0102 || OutLength < XIH_WAIT_SIZE)
        goto Complete;

    Context = XihGetRequest(Request);
    if (!Context)
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Complete;
    }

    Pid = XihRequestor(Request);
    Context->Pid = Pid;
    Context->ParentPid = XihRequestorParent(Request);
    Context->Request = Request;
    Context->XboxApp = FALSE;
    InitializeListHead(&Context->Link);

    RtlZeroMemory(Out, XIH_WAIT_SIZE);

    if (!XihGlobals.AdminPid || XihGlobals.AdminPid != Pid)
    {
        if ((XihGlobals.FocusPid == Pid && In[3] == 2) ||
            (XihGlobals.FocusPid != Pid && In[3] == 3))
        {
            XihSetWord(&Out[0], XIH_REVISION);
            Out[2] = (XihGlobals.FocusPid == Pid) ? 3 : 2;
            Out[4] = 0xFF;
            WdfRequestSetInformation(Request, XIH_WAIT_SIZE);
            goto Complete;
        }
    }

    WdfSpinLockAcquire(Dev->Lock);
    Status = WdfRequestForwardToIoQueue(Request, Dev->Waits);
    WdfSpinLockRelease(Dev->Lock);
    if (!NT_ERROR(Status))
        return;

    Status = STATUS_CANCELLED;

Complete:
    WdfRequestCompleteWithPriorityBoost(Request, Status, IO_KEYBOARD_INCREMENT);
}

/** 0x80006380: share button support, always reported */
static
VOID
NTAPI
XihShareButton(
    _In_ WDFREQUEST Request)
{
    PULONG Out;
    NTSTATUS Status;

    Status = WdfRequestRetrieveOutputBuffer(Request, sizeof(*Out), (PVOID *)&Out, NULL);
    if (NT_SUCCESS(Status))
    {
        *Out = 0;
        WdfRequestSetInformation(Request, sizeof(*Out));
    }

    WdfRequestComplete(Request, Status);
}

/** 0x8000A38C: accessible nexus request, checked and accepted */
static
VOID
NTAPI
XihSendNexus(
    _In_ WDFREQUEST Request)
{
    NTSTATUS Status;
    PUCHAR In;

    Status = WdfRequestRetrieveInputBuffer(Request, 12, (PVOID *)&In, NULL);
    if (NT_SUCCESS(Status))
    {
        if (!XihGetLong(&In[4]) ||
            !XihGetLong(&In[8]) || XihGetLong(&In[8]) > XIH_NEXUS_MAX_DURATION)
        {
            Status = STATUS_INVALID_PARAMETER;
        }
    }

    WdfRequestComplete(Request, Status);
}

/**
 * @brief
 * Hands the current image to one pending unfiltered request per process.
 * Called with the device lock held.
 */
VOID
NTAPI
XihCompleteUnfiltered(
    _In_ PXIH_DEVICE Dev)
{
    PXIH_UNFILTERED Entry;
    PLIST_ENTRY Link;
    WDFREQUEST Request;
    PUCHAR Out;

    for (Link = Dev->Unfiltered.Flink; Link != &Dev->Unfiltered; Link = Link->Flink)
    {
        Entry = CONTAINING_RECORD(Link, XIH_UNFILTERED, Link);
        Request = NULL;
        if (!NT_SUCCESS(WdfIoQueueRetrieveNextRequest(Entry->Queue, &Request)) || !Request)
            continue;

        if (NT_SUCCESS(WdfRequestRetrieveOutputBuffer(Request, XIH_IMAGE_SIZE,
                                                      (PVOID *)&Out, NULL)))
        {
            RtlCopyMemory(Out, XIH_IMAGE(Dev), XIH_IMAGE_SIZE);
        }
        WdfRequestCompleteWithInformation(Request, STATUS_SUCCESS, XIH_IMAGE_SIZE);
    }
}

/** 0x8000E388: unfiltered image for LocalSystem, now or on the next change */
static
VOID
NTAPI
XihGetUnfiltered(
    _In_ PXIH_DEVICE Dev,
    _In_ WDFREQUEST Request)
{
    WDF_OBJECT_ATTRIBUTES Attributes;
    WDF_IO_QUEUE_CONFIG Config;
    PXIH_UNFILTERED Entry = NULL;
    PLIST_ENTRY Link;
    NTSTATUS Status;
    ULONG Pid;
    PUCHAR In;
    PUCHAR Out;

    Status = WdfRequestRetrieveInputBuffer(Request, XIH_UNFILTERED_REQUEST, (PVOID *)&In, NULL);
    if (NT_SUCCESS(Status))
        Status = WdfRequestRetrieveOutputBuffer(Request, XIH_IMAGE_SIZE, (PVOID *)&Out, NULL);
    if (!NT_SUCCESS(Status))
        goto Complete;

    if (XihGetWord(In) != XIH_REVISION)
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Complete;
    }

    if (In[3])
    {
        WdfSpinLockAcquire(Dev->Lock);
        RtlCopyMemory(Out, XIH_IMAGE(Dev), XIH_IMAGE_SIZE);
        WdfSpinLockRelease(Dev->Lock);
        WdfRequestSetInformation(Request, XIH_IMAGE_SIZE);
        goto Complete;
    }

    Pid = XihRequestor(Request);
    WdfSpinLockAcquire(Dev->Lock);

    for (Link = Dev->Unfiltered.Flink; Link != &Dev->Unfiltered; Link = Link->Flink)
    {
        if (CONTAINING_RECORD(Link, XIH_UNFILTERED, Link)->Pid == Pid)
        {
            Entry = CONTAINING_RECORD(Link, XIH_UNFILTERED, Link);
            break;
        }
    }

    if (!Entry)
    {
        Entry = ExAllocatePoolWithTag(NonPagedPoolNx, sizeof(*Entry), XIH_POOL_TAG);
        if (!Entry)
            goto Cancel;

        WDF_IO_QUEUE_CONFIG_INIT(&Config, WdfIoQueueDispatchManual);
        WDF_OBJECT_ATTRIBUTES_INIT(&Attributes);
        Attributes.EvtCleanupCallback = XihEvtQueueCleanup;
        Status = WdfIoQueueCreate(Dev->Device, &Config, &Attributes, &Entry->Queue);
        if (NT_ERROR(Status))
        {
            ExFreePoolWithTag(Entry, XIH_POOL_TAG);
            goto Cancel;
        }

        Entry->Pid = Pid;
        InsertTailList(&Dev->Unfiltered, &Entry->Link);
    }

    if (NT_ERROR(WdfRequestForwardToIoQueue(Request, Entry->Queue)))
        goto Cancel;

    WdfSpinLockRelease(Dev->Lock);
    return;

Cancel:
    WdfSpinLockRelease(Dev->Lock);
    Status = STATUS_CANCELLED;

Complete:
    WdfRequestCompleteWithPriorityBoost(Request, Status, IO_KEYBOARD_INCREMENT);
}

/**
 * @brief
 * Routes an XInput IOCTL. Codes the GIP rooted pad has no use for are refused.
 */
VOID
NTAPI
XihDispatchXInput(
    _In_ PXIH_DEVICE Dev,
    _In_ WDFREQUEST Request,
    _In_ ULONG IoControlCode)
{
    switch (IoControlCode)
    {
        case XIH_IOCTL_GET_INFORMATION:
            XihGetInformation(Dev, Request);
            break;
        case XIH_IOCTL_GET_CAPABILITIES:
            XihGetCapabilities(Dev, Request);
            break;
        case XIH_IOCTL_GET_LED_STATE:
            XihGetLedState(Dev, Request);
            break;
        case XIH_IOCTL_GET_STATE:
            XihGetState(Dev, Request);
            break;
        case XIH_IOCTL_SET_STATE:
            XihSetState(Dev, Request);
            break;
        case XIH_IOCTL_GET_BATTERY:
            XihGetBattery(Dev, Request);
            break;
        case XIH_IOCTL_GET_INFORMATION_EX:
            XihGetInformationEx(Dev, Request);
            break;
        case XIH_IOCTL_WAIT_INPUT:
            XihWaitForInput(Dev, Request);
            break;
        case XIH_IOCTL_SHARE_BUTTON:
            XihShareButton(Request);
            break;
        case XIH_IOCTL_SEND_NEXUS:
            XihSendNexus(Request);
            break;
        case XIH_IOCTL_UNFILTERED:
            XihGetUnfiltered(Dev, Request);
            break;
        case XIH_IOCTL_SYSTEM_BUTTON:
            /* System button waits need a nexus listener, which does not exist yet */
            WdfRequestComplete(Request, XihIsLocalSystem() ? STATUS_INVALID_DEVICE_REQUEST :
                                                             STATUS_ACCESS_DENIED);
            break;
        default:
            WdfRequestComplete(Request, STATUS_INVALID_DEVICE_REQUEST);
            break;
    }
}
