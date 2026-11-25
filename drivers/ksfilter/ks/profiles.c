/*
 * PROJECT:     ReactOS Kernel Streaming
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Camera device profiles published on a filter factory interface
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/* INCLUDES *******************************************************************/

#include "precomp.h"

#define NDEBUG
#include <debug.h>

/* GLOBALS ********************************************************************/

const GUID PINNAME_VIDEO_CAPTURE = {0xFB6C4281L, 0x0353, 0x11D1, {0x90, 0x5F, 0x00, 0x00, 0xC0, 0xCC, 0x16, 0xBA}};
const GUID PINNAME_VIDEO_PREVIEW = {0xFB6C4282L, 0x0353, 0x11D1, {0x90, 0x5F, 0x00, 0x00, 0xC0, 0xCC, 0x16, 0xBA}};
const GUID PINNAME_IMAGE         = {0x38A0CD98L, 0xD49B, 0x4CE8, {0xB4, 0x8A, 0x34, 0x46, 0x67, 0xA1, 0x78, 0x30}};

/* Interface property Media Foundation reads the published profiles from */
static const DEVPROPKEY DEVPKEY_DeviceInterface_CameraProfiles =
    {{0xD92721E8L, 0x4E96, 0x4490, {0x84, 0x7D, 0x2D, 0x06, 0x9A, 0x49, 0x37, 0x1C}}, 3};

/* Media Foundation parses these records at fixed sizes */
C_ASSERT(sizeof(KSPPROFILE_BLOB_HEADER) == 8);
C_ASSERT(sizeof(KSPPROFILE_RECORD) == 24);
C_ASSERT(sizeof(KSPPROFILE_PIN_RECORD) == 16);
C_ASSERT(sizeof(KSPPROFILE_CONCURRENCY_RECORD) == 24);
C_ASSERT(sizeof(KSCAMERA_PROFILE_MEDIAINFO) == 40);

/* FUNCTIONS ******************************************************************/

static
NTSTATUS
KspSetProfilesProperty(
    _In_ PUNICODE_STRING SymbolicLink,
    _In_ ULONG Size,
    _In_reads_bytes_opt_(Size) PVOID Data)
{
    return IoSetDeviceInterfacePropertyData(SymbolicLink,
                                            &DEVPKEY_DeviceInterface_CameraProfiles,
                                            0,
                                            PLUGPLAY_PROPERTY_PERSISTENT,
                                            DEVPROP_TYPE_BINARY,
                                            Size,
                                            Data);
}

static
KSPPROFILE_PIN_KIND
KspGetProfilePinKind(
    _In_ const GUID *PinCategory)
{
    if (IsEqualGUIDAligned(PinCategory, &PINNAME_VIDEO_PREVIEW))
        return KspProfilePinPreview;

    if (IsEqualGUIDAligned(PinCategory, &PINNAME_VIDEO_CAPTURE))
        return KspProfilePinCapture;

    if (IsEqualGUIDAligned(PinCategory, &PINNAME_IMAGE))
        return KspProfilePinImage;

    return KspProfilePinOther;
}

/**
 * @brief Returns the bytes a profile takes once written out with its pins and media infos.
 */
static
ULONG
KspGetProfileRecordSize(
    _In_ const KSCAMERA_PROFILE_INFO *Info)
{
    ULONG Size;
    ULONG PinIndex;

    Size = (ULONG)sizeof(KSPPROFILE_RECORD) + Info->PinCount * (ULONG)sizeof(KSPPROFILE_PIN_RECORD);
    for (PinIndex = 0; PinIndex < Info->PinCount; PinIndex++)
        Size += Info->Pins[PinIndex].MediaInfoCount * (ULONG)sizeof(KSCAMERA_PROFILE_MEDIAINFO);

    return Size;
}

/**
 * @brief Writes a profile record followed by a record per pin, each followed by its media infos.
 * @param[out] BytesWritten Bytes used in the buffer, also when it ran out partway.
 */
static
NTSTATUS
KspWriteProfileRecord(
    _In_opt_ const KSCAMERA_PROFILE_INFO *Info,
    _Out_writes_bytes_opt_(BufferSize) PUCHAR Buffer,
    _In_ ULONG BufferSize,
    _Out_opt_ PULONG BytesWritten)
{
    const KSCAMERA_PROFILE_PININFO *Pin;
    KSPPROFILE_PIN_RECORD PinRecord;
    KSPPROFILE_RECORD Record;
    ULONG MediaIndex;
    ULONG PinIndex;
    ULONG Remaining;
    NTSTATUS Status;

    if (BytesWritten)
        *BytesWritten = 0;

    Remaining = BufferSize;
    Status = STATUS_SUCCESS;

    if (Info == NULL || Buffer == NULL || BufferSize < sizeof(Record) || (LONG)BufferSize < 0)
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Done;
    }

    Record.ProfileId = Info->ProfileId;
    Record.Index = Info->Index;
    Record.PinCount = Info->PinCount;
    RtlCopyMemory(Buffer, &Record, sizeof(Record));
    Buffer += sizeof(Record);
    Remaining -= (ULONG)sizeof(Record);

    for (PinIndex = 0; PinIndex < Info->PinCount; PinIndex++)
    {
        Pin = &Info->Pins[PinIndex];

        if (Remaining < sizeof(PinRecord))
        {
            Status = STATUS_INVALID_PARAMETER;
            goto Done;
        }

        PinRecord.SensorType = Pin->ProfileSensorType;
        PinRecord.PinKind = KspGetProfilePinKind(&Pin->PinCategory);
        PinRecord.PinIndex = Pin->PinIndex;
        PinRecord.MediaInfoCount = Pin->MediaInfoCount;
        RtlCopyMemory(Buffer, &PinRecord, sizeof(PinRecord));
        Buffer += sizeof(PinRecord);
        Remaining -= (ULONG)sizeof(PinRecord);

        for (MediaIndex = 0; MediaIndex < Pin->MediaInfoCount; MediaIndex++)
        {
            if (Remaining < sizeof(KSCAMERA_PROFILE_MEDIAINFO))
            {
                Status = STATUS_INVALID_PARAMETER;
                goto Done;
            }

            RtlCopyMemory(Buffer, &Pin->MediaInfos[MediaIndex], sizeof(KSCAMERA_PROFILE_MEDIAINFO));
            Buffer += sizeof(KSCAMERA_PROFILE_MEDIAINFO);
            Remaining -= (ULONG)sizeof(KSCAMERA_PROFILE_MEDIAINFO);
        }
    }

Done:
    if (BytesWritten)
        *BytesWritten = BufferSize - Remaining;

    return Status;
}

/**
 * @brief Writes a concurrency record followed by the profiles that can run together with it.
 * @param[out] BytesWritten Bytes used in the buffer, also when it ran out partway.
 */
static
NTSTATUS
KspWriteConcurrencyRecord(
    _In_opt_ const KSCAMERA_PROFILE_CONCURRENCYINFO *Concurrency,
    _Out_writes_bytes_opt_(BufferSize) PUCHAR Buffer,
    _In_ ULONG BufferSize,
    _Out_opt_ PULONG BytesWritten)
{
    KSPPROFILE_CONCURRENCY_RECORD Record;
    ULONG ProfileIndex;
    ULONG Remaining;
    ULONG Written;
    NTSTATUS Status;

    if (BytesWritten)
        *BytesWritten = 0;

    Remaining = BufferSize;
    Status = STATUS_SUCCESS;

    if (Concurrency == NULL || Buffer == NULL || BufferSize < sizeof(Record) || (LONG)BufferSize < 0)
    {
        Status = STATUS_INVALID_PARAMETER;
        goto Done;
    }

    Record.ReferenceGuid = Concurrency->ReferenceGuid;
    Record.Reserved = Concurrency->Reserved;
    Record.ProfileCount = Concurrency->ProfileCount;
    RtlCopyMemory(Buffer, &Record, sizeof(Record));
    Buffer += sizeof(Record);
    Remaining -= (ULONG)sizeof(Record);

    for (ProfileIndex = 0; ProfileIndex < Concurrency->ProfileCount; ProfileIndex++)
    {
        Status = KspWriteProfileRecord(&Concurrency->Profiles[ProfileIndex], Buffer, Remaining, &Written);
        if (!NT_SUCCESS(Status))
            break;

        Buffer += Written;
        Remaining -= Written;
    }

Done:
    if (BytesWritten)
        *BytesWritten = BufferSize - Remaining;

    return Status;
}

static
VOID
KspEmptyDeviceProfiles(
    _Inout_ PKSPDEVICE_PROFILES Profiles)
{
    PKSPDEVICE_PROFILE_ENTRY ProfileEntry;
    PLIST_ENTRY Entry;

    while (!IsListEmpty(&Profiles->ProfileList))
    {
        Entry = RemoveHeadList(&Profiles->ProfileList);
        ProfileEntry = CONTAINING_RECORD(Entry, KSPDEVICE_PROFILE_ENTRY, Entry);

        if (ProfileEntry->Data)
            FreeItem(ProfileEntry->Data);

        FreeItem(ProfileEntry);
    }

    Profiles->ProfileCount = 0;
    Profiles->ProfileType = KSDEVICE_PROFILE_TYPE_UNKNOWN;
}

PKSPDEVICE_PROFILES
NTAPI
KspCreateDeviceProfiles(VOID)
{
    PKSPDEVICE_PROFILES Profiles;

    Profiles = AllocateItem(NonPagedPool, sizeof(*Profiles));
    if (Profiles)
        InitializeListHead(&Profiles->ProfileList);

    return Profiles;
}

VOID
NTAPI
KspFreeDeviceProfiles(
    _In_opt_ PKSPDEVICE_PROFILES Profiles)
{
    if (!Profiles)
        return;

    KspEmptyDeviceProfiles(Profiles);
    FreeItem(Profiles);
}

/**
 * @brief Binds the profiles to the camera interface they are persisted on and drops any published so far.
 * @param ReferenceGuid The factory reference guid, it has to be set.
 */
NTSTATUS
NTAPI
KspResetDeviceProfiles(
    _Inout_ PKSPDEVICE_PROFILES Profiles,
    _In_opt_ PUNICODE_STRING SymbolicLink,
    _In_ const GUID *ReferenceGuid)
{
    if (SymbolicLink == NULL || IsEqualGUIDAligned(ReferenceGuid, &GUID_NULL))
        return STATUS_INVALID_PARAMETER;

    Profiles->SymbolicLink = SymbolicLink;
    KspEmptyDeviceProfiles(Profiles);
    return STATUS_SUCCESS;
}

/**
 * @brief Flattens a camera profile and its concurrency groups and queues it for the next persist.
 */
NTSTATUS
NTAPI
KspAddDeviceProfile(
    _Inout_ PKSPDEVICE_PROFILES Profiles,
    _In_opt_ PKSDEVICE_PROFILE_INFO Profile)
{
    PKSCAMERA_PROFILE_CONCURRENCYINFO Concurrency;
    PKSPDEVICE_PROFILE_ENTRY ProfileEntry;
    ULONG ConcurrencyCount;
    ULONG GroupIndex;
    ULONG ProfileIndex;
    ULONG Remaining;
    ULONG Written;
    ULONG Size;
    PUCHAR Cursor;
    NTSTATUS Status;

    if (Profile == NULL || Profiles->SymbolicLink == NULL)
        return STATUS_INVALID_PARAMETER;

    if (Profile->Type != KSDEVICE_PROFILE_TYPE_CAMERA || Profile->Size != sizeof(*Profile))
        return STATUS_INVALID_PARAMETER;

    /* The first profile fixes the type for the whole list */
    if (Profiles->ProfileType == KSDEVICE_PROFILE_TYPE_UNKNOWN)
        Profiles->ProfileType = KSDEVICE_PROFILE_TYPE_CAMERA;
    else if (Profiles->ProfileType != KSDEVICE_PROFILE_TYPE_CAMERA)
        return STATUS_INVALID_PARAMETER;

    if (Profile->Camera.Info.PinCount == 0)
        return STATUS_INVALID_PARAMETER;

    ConcurrencyCount = Profile->Camera.ConcurrencyCount;
    Concurrency = Profile->Camera.Concurrency;
    if (ConcurrencyCount != 0 && (Concurrency == NULL || Concurrency[0].ProfileCount == 0))
        return STATUS_INVALID_PARAMETER;

    /* The profile, the concurrency group count, then every group with its profiles */
    Size = KspGetProfileRecordSize(&Profile->Camera.Info) + (ULONG)sizeof(ULONG);
    for (GroupIndex = 0; GroupIndex < ConcurrencyCount; GroupIndex++)
    {
        Size += (ULONG)sizeof(KSPPROFILE_CONCURRENCY_RECORD);
        for (ProfileIndex = 0; ProfileIndex < Concurrency[GroupIndex].ProfileCount; ProfileIndex++)
            Size += KspGetProfileRecordSize(&Concurrency[GroupIndex].Profiles[ProfileIndex]);
    }

    ProfileEntry = AllocateItem(PagedPool, sizeof(*ProfileEntry));
    if (!ProfileEntry)
        return STATUS_INSUFFICIENT_RESOURCES;

    ProfileEntry->Data = AllocateItem(PagedPool, Size);
    if (!ProfileEntry->Data)
    {
        FreeItem(ProfileEntry);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    ProfileEntry->Type = Profile->Type;
    ProfileEntry->Size = Size;

    Cursor = ProfileEntry->Data;
    Remaining = Size;

    Status = KspWriteProfileRecord(&Profile->Camera.Info, Cursor, Remaining, &Written);
    if (NT_SUCCESS(Status))
    {
        Cursor += Written;
        Remaining -= Written;

        RtlCopyMemory(Cursor, &ConcurrencyCount, sizeof(ConcurrencyCount));
        Cursor += sizeof(ConcurrencyCount);
        Remaining -= (ULONG)sizeof(ConcurrencyCount);

        for (GroupIndex = 0; GroupIndex < ConcurrencyCount; GroupIndex++)
        {
            Status = KspWriteConcurrencyRecord(&Concurrency[GroupIndex], Cursor, Remaining, &Written);
            if (!NT_SUCCESS(Status))
                break;

            Cursor += Written;
            Remaining -= Written;
        }
    }

    if (!NT_SUCCESS(Status))
    {
        FreeItem(ProfileEntry->Data);
        FreeItem(ProfileEntry);
        return Status;
    }

    InsertTailList(&Profiles->ProfileList, &ProfileEntry->Entry);
    Profiles->ProfileCount++;
    return STATUS_SUCCESS;
}

/**
 * @brief Stores every queued profile in the camera profiles property, or removes it when none are queued.
 */
NTSTATUS
NTAPI
KspWriteDeviceProfiles(
    _In_ PKSPDEVICE_PROFILES Profiles)
{
    PKSPDEVICE_PROFILE_ENTRY ProfileEntry;
    KSPPROFILE_BLOB_HEADER Header;
    PLIST_ENTRY Entry;
    PUCHAR Blob;
    PUCHAR Cursor;
    ULONG Size;
    NTSTATUS Status;

    if (Profiles->SymbolicLink == NULL)
        return STATUS_INVALID_PARAMETER;

    if (IsListEmpty(&Profiles->ProfileList))
        return KspSetProfilesProperty(Profiles->SymbolicLink, 0, NULL);

    Size = (ULONG)sizeof(Header);
    for (Entry = Profiles->ProfileList.Flink; Entry != &Profiles->ProfileList; Entry = Entry->Flink)
    {
        ProfileEntry = CONTAINING_RECORD(Entry, KSPDEVICE_PROFILE_ENTRY, Entry);
        Size += ProfileEntry->Size;
    }

    Blob = AllocateItem(PagedPool, Size);
    if (!Blob)
        return STATUS_INSUFFICIENT_RESOURCES;

    Header.ProfileType = Profiles->ProfileType;
    Header.ProfileCount = Profiles->ProfileCount;
    RtlCopyMemory(Blob, &Header, sizeof(Header));

    Cursor = Blob + sizeof(Header);
    for (Entry = Profiles->ProfileList.Flink; Entry != &Profiles->ProfileList; Entry = Entry->Flink)
    {
        ProfileEntry = CONTAINING_RECORD(Entry, KSPDEVICE_PROFILE_ENTRY, Entry);
        RtlCopyMemory(Cursor, ProfileEntry->Data, ProfileEntry->Size);
        Cursor += ProfileEntry->Size;
    }

    Status = KspSetProfilesProperty(Profiles->SymbolicLink, Size, Blob);
    if (!NT_SUCCESS(Status))
        DPRINT1("Failed to persist %lu camera profiles, Status 0x%lx\n", Profiles->ProfileCount, Status);

    FreeItem(Blob);
    return Status;
}

/**
 * @brief Removes camera profiles an earlier start of the device left on the interface.
 */
VOID
NTAPI
KspClearDeviceProfiles(
    _In_ PUNICODE_STRING SymbolicLink)
{
    NTSTATUS Status;

    Status = KspSetProfilesProperty(SymbolicLink, 0, NULL);
    if (!NT_SUCCESS(Status))
        DPRINT("Clearing camera profiles of %wZ failed, Status 0x%lx\n", SymbolicLink, Status);
}

/* EOF */
