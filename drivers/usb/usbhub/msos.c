/*
 * PROJECT:     ReactOS USB Hub Driver
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     Microsoft OS 1.0 descriptors and the compatible IDs they add
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "usbhub.h"

#define NDEBUG
#include <debug.h>

/* String descriptor index the MS OS 1.0 signature lives at */
#define USBH_MSOS_STRING_INDEX          0xEE

/* Feature descriptor wIndex of the extended compat ID descriptor */
#define USBH_MSOS_EXT_COMPAT_INDEX      0x0004
#define USBH_MSOS_EXT_COMPAT_VERSION    0x0100

/* bFlags of the MS OS string: the device has a container ID descriptor */
#define USBH_MSOS_FLAG_CONTAINER_ID     0x02

#define USBH_MSOS_ID_LENGTH             8

#include <pshpack1.h>

typedef struct _USBH_MSOS_STRING_DESCRIPTOR
{
    UCHAR bLength;
    UCHAR bDescriptorType;
    WCHAR qwSignature[7];
    UCHAR bMS_VendorCode;
    UCHAR bFlags;
} USBH_MSOS_STRING_DESCRIPTOR, *PUSBH_MSOS_STRING_DESCRIPTOR;

typedef struct _USBH_MSOS_EXT_COMPAT_HEADER
{
    ULONG dwLength;
    USHORT bcdVersion;
    USHORT wIndex;
    UCHAR bCount;
    UCHAR Reserved[7];
} USBH_MSOS_EXT_COMPAT_HEADER, *PUSBH_MSOS_EXT_COMPAT_HEADER;

typedef struct _USBH_MSOS_EXT_COMPAT_FUNCTION
{
    UCHAR bFirstInterfaceNumber;
    UCHAR Reserved1;
    UCHAR CompatibleID[USBH_MSOS_ID_LENGTH];
    UCHAR SubCompatibleID[USBH_MSOS_ID_LENGTH];
    UCHAR Reserved2[6];
} USBH_MSOS_EXT_COMPAT_FUNCTION, *PUSBH_MSOS_EXT_COMPAT_FUNCTION;

#include <poppack.h>

C_ASSERT(sizeof(USBH_MSOS_STRING_DESCRIPTOR) == 18);
C_ASSERT(sizeof(USBH_MSOS_EXT_COMPAT_HEADER) == 16);
C_ASSERT(sizeof(USBH_MSOS_EXT_COMPAT_FUNCTION) == 24);

/* Interface map states used while validating the extended compat ID */
#define USBH_MSOS_IFACE_NONE            0
#define USBH_MSOS_IFACE_FUNCTION        1
#define USBH_MSOS_IFACE_IAD_MEMBER      2
#define USBH_MSOS_IFACE_CLAIMED         3

static ULONG USBH_MsOsMode = USBHUB_MSOS_MODE_DEFAULT;

static const WCHAR USBH_MsOsSignature[] = L"MSFT100";

static
NTSTATUS
NTAPI
USBH_MsOsQueryMode(
    _In_z_ PWSTR ValueName,
    _In_ ULONG ValueType,
    _In_reads_bytes_opt_(ValueLength) PVOID ValueData,
    _In_ ULONG ValueLength,
    _In_opt_ PVOID Context,
    _In_opt_ PVOID EntryContext)
{
    UNREFERENCED_PARAMETER(ValueName);
    UNREFERENCED_PARAMETER(Context);

    if (ValueType == REG_DWORD && ValueLength >= sizeof(ULONG) && ValueData && EntryContext)
        *(PULONG)EntryContext = *(PULONG)ValueData;

    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
USBH_MsOsCreateFlagsKey(VOID)
{
    NTSTATUS Status;

    Status = RtlCheckRegistryKey(RTL_REGISTRY_CONTROL, L"usbflags");
    if (!NT_SUCCESS(Status))
        Status = RtlCreateRegistryKey(RTL_REGISTRY_CONTROL, L"usbflags");

    return Status;
}

VOID
NTAPI
USBH_MsOsInitialize(
    _In_ PUNICODE_STRING RegistryPath)
{
    RTL_QUERY_REGISTRY_TABLE QueryTable[2];
    UNICODE_STRING HubgPath;
    ULONG Mode = USBHUB_MSOS_MODE_DEFAULT;

    HubgPath.Length = 0;
    HubgPath.MaximumLength = RegistryPath->Length + sizeof(L"\\hubg");
    HubgPath.Buffer = ExAllocatePoolWithTag(PagedPool, HubgPath.MaximumLength, USB_HUB_TAG);

    if (HubgPath.Buffer)
    {
        RtlCopyUnicodeString(&HubgPath, RegistryPath);

        if (NT_SUCCESS(RtlAppendUnicodeToString(&HubgPath, L"\\hubg")))
        {
            RtlZeroMemory(QueryTable, sizeof(QueryTable));
            QueryTable[0].QueryRoutine = USBH_MsOsQueryMode;
            QueryTable[0].Name = L"MsOsDescriptorMode";
            QueryTable[0].EntryContext = &Mode;

            RtlQueryRegistryValues(RTL_REGISTRY_ABSOLUTE,
                                   HubgPath.Buffer,
                                   QueryTable,
                                   NULL,
                                   NULL);
        }

        ExFreePoolWithTag(HubgPath.Buffer, USB_HUB_TAG);
    }

    USBH_MsOsMode = Mode;

    if (!NT_SUCCESS(USBH_MsOsCreateFlagsKey()))
        USBH_MsOsMode = USBHUB_MSOS_MODE_DISABLED;

    DPRINT("USBH_MsOsInitialize: MsOsDescriptorMode %lu\n", USBH_MsOsMode);
}

/* usbflags\VVVVPPPPRRRR relative to RTL_REGISTRY_CONTROL */
static
VOID
NTAPI
USBH_MsOsFlagsPath(
    _In_ PUSBHUB_PORT_PDO_EXTENSION PortExtension,
    _Out_writes_(PathCount) PWCHAR Path,
    _In_ size_t PathCount)
{
    RtlStringCchPrintfW(Path,
                        PathCount,
                        L"usbflags\\%04X%04X%04X",
                        PortExtension->DeviceDescriptor.idVendor,
                        PortExtension->DeviceDescriptor.idProduct,
                        PortExtension->DeviceDescriptor.bcdDevice);
}

static
NTSTATUS
NTAPI
USBH_MsOsQueryVendorCode(
    _In_z_ PWSTR ValueName,
    _In_ ULONG ValueType,
    _In_reads_bytes_opt_(ValueLength) PVOID ValueData,
    _In_ ULONG ValueLength,
    _In_opt_ PVOID Context,
    _In_opt_ PVOID EntryContext)
{
    PUSBHUB_PORT_PDO_EXTENSION PortExtension = Context;
    PUCHAR Record = ValueData;

    UNREFERENCED_PARAMETER(ValueName);
    UNREFERENCED_PARAMETER(EntryContext);

    if (ValueType != REG_BINARY || ValueLength < 2 || !Record || !PortExtension)
        return STATUS_SUCCESS;

    /* A cached answer, valid or not, replaces the device query */
    PortExtension->MsOsFlags &= ~USBHUB_MSOS_FLAG_QUERY;

    if (Record[0])
    {
        PortExtension->MsOsFlags |= USBHUB_MSOS_FLAG_VENDOR_CODE;
        PortExtension->MsOsVendorCode = Record[1];
    }
    else
    {
        PortExtension->MsOsFlags &= ~USBHUB_MSOS_FLAG_VENDOR_CODE;
    }

    return STATUS_SUCCESS;
}

static
NTSTATUS
NTAPI
USBH_MsOsQuerySkipContainerId(
    _In_z_ PWSTR ValueName,
    _In_ ULONG ValueType,
    _In_reads_bytes_opt_(ValueLength) PVOID ValueData,
    _In_ ULONG ValueLength,
    _In_opt_ PVOID Context,
    _In_opt_ PVOID EntryContext)
{
    PUSBHUB_PORT_PDO_EXTENSION PortExtension = Context;

    UNREFERENCED_PARAMETER(ValueName);
    UNREFERENCED_PARAMETER(EntryContext);

    if (ValueType != REG_BINARY || ValueLength < 1 || !ValueData || !PortExtension)
        return STATUS_SUCCESS;

    if (*(PUCHAR)ValueData)
        PortExtension->MsOsFlags |= USBHUB_MSOS_FLAG_SKIP_CONTAINER_ID;

    return STATUS_SUCCESS;
}

static
VOID
NTAPI
USBH_MsOsReadFlags(
    _In_ PUSBHUB_PORT_PDO_EXTENSION PortExtension,
    _In_z_ PCWSTR FlagsPath)
{
    RTL_QUERY_REGISTRY_TABLE QueryTable[3];

    RtlZeroMemory(QueryTable, sizeof(QueryTable));

    QueryTable[0].QueryRoutine = USBH_MsOsQueryVendorCode;
    QueryTable[0].Name = L"osvc";

    QueryTable[1].QueryRoutine = USBH_MsOsQuerySkipContainerId;
    QueryTable[1].Name = L"SkipContainerIdQuery";

    RtlQueryRegistryValues(RTL_REGISTRY_CONTROL,
                           FlagsPath,
                           QueryTable,
                           PortExtension,
                           NULL);
}

static
NTSTATUS
NTAPI
USBH_MsOsRequestString(
    _In_ PUSBHUB_PORT_PDO_EXTENSION PortExtension,
    _Out_ PUSBH_MSOS_STRING_DESCRIPTOR Descriptor,
    _Out_ PULONG Transferred,
    _Out_ USBD_STATUS *UsbdStatus)
{
    struct _URB_CONTROL_DESCRIPTOR_REQUEST *Urb;
    NTSTATUS Status;

    *Transferred = 0;
    *UsbdStatus = USBD_STATUS_SUCCESS;

    Urb = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Urb), USB_HUB_TAG);
    if (!Urb)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlZeroMemory(Urb, sizeof(*Urb));

    Urb->Hdr.Function = URB_FUNCTION_GET_DESCRIPTOR_FROM_DEVICE;
    Urb->Hdr.Length = sizeof(*Urb);
    Urb->TransferBuffer = Descriptor;
    Urb->TransferBufferLength = sizeof(*Descriptor);
    Urb->Index = USBH_MSOS_STRING_INDEX;
    Urb->DescriptorType = USB_STRING_DESCRIPTOR_TYPE;
    Urb->LanguageId = 0;

    Status = USBH_SyncSubmitUrb(PortExtension->Common.SelfDevice, (PURB)Urb);

    *Transferred = Urb->TransferBufferLength;
    *UsbdStatus = Urb->Hdr.Status;

    ExFreePoolWithTag(Urb, USB_HUB_TAG);
    return Status;
}

/* Vendor IN request, device recipient, as the MS OS feature descriptors use */
static
NTSTATUS
NTAPI
USBH_MsOsRequestFeature(
    _In_ PUSBHUB_PORT_PDO_EXTENSION PortExtension,
    _In_ USHORT FeatureIndex,
    _Out_writes_bytes_(BufferLength) PVOID Buffer,
    _In_ ULONG BufferLength,
    _Out_ PULONG Transferred)
{
    struct _URB_CONTROL_VENDOR_OR_CLASS_REQUEST *Urb;
    NTSTATUS Status;

    *Transferred = 0;

    Urb = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Urb), USB_HUB_TAG);
    if (!Urb)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlZeroMemory(Urb, sizeof(*Urb));

    Urb->Hdr.Function = URB_FUNCTION_VENDOR_DEVICE;
    Urb->Hdr.Length = sizeof(*Urb);
    Urb->TransferFlags = USBD_TRANSFER_DIRECTION_IN | USBD_SHORT_TRANSFER_OK;
    Urb->TransferBuffer = Buffer;
    Urb->TransferBufferLength = BufferLength;
    Urb->Request = PortExtension->MsOsVendorCode;
    Urb->Value = 0;
    Urb->Index = FeatureIndex;

    Status = USBH_SyncSubmitUrb(PortExtension->Common.SelfDevice, (PURB)Urb);

    if (NT_SUCCESS(Status))
        *Transferred = Urb->TransferBufferLength;

    ExFreePoolWithTag(Urb, USB_HUB_TAG);
    return Status;
}

/**
 * @brief Reads the MS OS string descriptor and caches the answer in usbflags.
 * @return STATUS_NOT_SUPPORTED when the device has none or was not asked.
 */
NTSTATUS
NTAPI
USBH_MsOsGetDescriptor(
    _In_ PUSBHUB_PORT_PDO_EXTENSION PortExtension)
{
    PUSBH_MSOS_STRING_DESCRIPTOR Descriptor;
    WCHAR FlagsPath[32];
    UCHAR Record[2];
    ULONG SkipContainerId;
    ULONG Hang;
    ULONG Transferred;
    USBD_STATUS UsbdStatus;
    NTSTATUS Status;

    PortExtension->MsOsFlags = USBHUB_MSOS_FLAG_QUERY;
    PortExtension->MsOsVendorCode = 0;
    PortExtension->MsOsHasCompatibleId = FALSE;

    USBH_MsOsFlagsPath(PortExtension, FlagsPath, RTL_NUMBER_OF(FlagsPath));
    USBH_MsOsReadFlags(PortExtension, FlagsPath);

    if (USBH_MsOsMode == USBHUB_MSOS_MODE_DISABLED)
        return STATUS_NOT_SUPPORTED;

    if (!NT_SUCCESS(USBH_MsOsCreateFlagsKey()))
    {
        USBH_MsOsMode = USBHUB_MSOS_MODE_DISABLED;
        return STATUS_NOT_SUPPORTED;
    }

    Descriptor = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Descriptor), USB_HUB_TAG);
    if (!Descriptor)
        return STATUS_INSUFFICIENT_RESOURCES;

    RtlZeroMemory(Descriptor, sizeof(*Descriptor));

    /* Mode 1 ignores the cache and asks the device every time */
    if (USBH_MsOsMode == USBHUB_MSOS_MODE_ALWAYS_QUERY)
    {
        PortExtension->MsOsFlags &= ~USBHUB_MSOS_FLAG_VENDOR_CODE;
        PortExtension->MsOsFlags |= USBHUB_MSOS_FLAG_QUERY;
    }

    if (!(PortExtension->MsOsFlags & USBHUB_MSOS_FLAG_QUERY))
    {
        Status = STATUS_NOT_SUPPORTED;
        goto Exit;
    }

    if (PortExtension->MsOsFlags & USBHUB_MSOS_FLAG_VENDOR_CODE)
    {
        Status = STATUS_SUCCESS;
        goto Exit;
    }

    Status = USBH_MsOsRequestString(PortExtension, Descriptor, &Transferred, &UsbdStatus);

    /* The hub cancels a request that runs past its timeout */
    if (UsbdStatus == USBD_STATUS_TIMEOUT || Status == STATUS_CANCELLED)
    {
        Hang = 1;
        RtlWriteRegistryValue(RTL_REGISTRY_CONTROL,
                              FlagsPath,
                              L"MSOSDescriptorHang",
                              REG_DWORD,
                              &Hang,
                              sizeof(Hang));
    }

    PortExtension->MsOsFlags &= ~USBHUB_MSOS_FLAG_QUERY;

    if (NT_SUCCESS(Status) &&
        Transferred == sizeof(*Descriptor) &&
        RtlCompareMemory(Descriptor->qwSignature,
                         USBH_MsOsSignature,
                         sizeof(Descriptor->qwSignature)) == sizeof(Descriptor->qwSignature))
    {
        PortExtension->MsOsVendorCode = Descriptor->bMS_VendorCode;
        PortExtension->MsOsFlags |= USBHUB_MSOS_FLAG_VENDOR_CODE;
        Record[0] = 1;
        Record[1] = Descriptor->bMS_VendorCode;
    }
    else
    {
        DPRINT("USBH_MsOsGetDescriptor: no MS OS descriptor, Status %lX, Length %lu\n",
               Status,
               Transferred);

        PortExtension->MsOsFlags &= ~USBHUB_MSOS_FLAG_VENDOR_CODE;
        Status = STATUS_NOT_SUPPORTED;
        Record[0] = 0;
        Record[1] = 0;
    }

    RtlWriteRegistryValue(RTL_REGISTRY_CONTROL,
                          FlagsPath,
                          L"osvc",
                          REG_BINARY,
                          Record,
                          sizeof(Record));

    SkipContainerId = !(Descriptor->bFlags & USBH_MSOS_FLAG_CONTAINER_ID);

    if (SkipContainerId)
        PortExtension->MsOsFlags |= USBHUB_MSOS_FLAG_SKIP_CONTAINER_ID;
    else
        PortExtension->MsOsFlags &= ~USBHUB_MSOS_FLAG_SKIP_CONTAINER_ID;

    RtlWriteRegistryValue(RTL_REGISTRY_CONTROL,
                          FlagsPath,
                          L"SkipContainerIdQuery",
                          REG_BINARY,
                          &SkipContainerId,
                          sizeof(SkipContainerId));

Exit:
    ExFreePoolWithTag(Descriptor, USB_HUB_TAG);
    return Status;
}

/* Upper case letters, digits and underscore, NUL padded with no gaps */
static
BOOLEAN
NTAPI
USBH_MsOsIsIdValid(
    _In_reads_(USBH_MSOS_ID_LENGTH) const UCHAR *Id)
{
    BOOLEAN Padding = FALSE;
    ULONG Index;
    UCHAR Char;

    for (Index = 0; Index < USBH_MSOS_ID_LENGTH; Index += 1)
    {
        Char = Id[Index];

        if (Char == 0)
        {
            Padding = TRUE;
            continue;
        }

        if (Padding)
            return FALSE;

        if (!((Char >= '0' && Char <= '9') ||
              (Char >= 'A' && Char <= 'Z') ||
              Char == '_'))
        {
            return FALSE;
        }
    }

    return TRUE;
}

/**
 * @brief Checks the extended compat ID descriptor against the configuration.
 *
 * Each function section must start at an interface that begins a function,
 * either the first interface of an IAD or a standalone interface.
 */
static
BOOLEAN
NTAPI
USBH_MsOsIsCompatibleIdValid(
    _In_reads_bytes_(Length) PUSBH_MSOS_EXT_COMPAT_HEADER Header,
    _In_ ULONG Length,
    _In_ PUSB_CONFIGURATION_DESCRIPTOR ConfigDescriptor)
{
    UCHAR InterfaceMap[256];
    PUCHAR Cursor;
    PUCHAR End;
    PUSB_INTERFACE_ASSOCIATION_DESCRIPTOR Association;
    PUSB_INTERFACE_DESCRIPTOR Interface;
    PUSBH_MSOS_EXT_COMPAT_FUNCTION Function;
    LONG LooseInterfaces;
    ULONG Associations = 0;
    ULONG Functions;
    ULONG Member;
    ULONG Offset;
    ULONG Sections = 0;

    if (Length < sizeof(*Header))
        return FALSE;

    if (ConfigDescriptor->wTotalLength < sizeof(*ConfigDescriptor))
        return FALSE;

    RtlZeroMemory(InterfaceMap, sizeof(InterfaceMap));

    LooseInterfaces = ConfigDescriptor->bNumInterfaces;
    Cursor = (PUCHAR)ConfigDescriptor + sizeof(*ConfigDescriptor);
    End = (PUCHAR)ConfigDescriptor + ConfigDescriptor->wTotalLength;

    while (Cursor < End)
    {
        if (Cursor + Cursor[0] > End)
            return FALSE;

        if (End - Cursor < 2)
            break;

        if (Cursor[1] == USB_INTERFACE_ASSOCIATION_DESCRIPTOR_TYPE && End - Cursor >= 4)
        {
            Association = (PUSB_INTERFACE_ASSOCIATION_DESCRIPTOR)Cursor;
            InterfaceMap[Association->bFirstInterface] = USBH_MSOS_IFACE_FUNCTION;

            for (Member = 1; Member < Association->bInterfaceCount; Member += 1)
            {
                if (Association->bFirstInterface + Member >= RTL_NUMBER_OF(InterfaceMap))
                    return FALSE;

                InterfaceMap[Association->bFirstInterface + Member] = USBH_MSOS_IFACE_IAD_MEMBER;
            }

            Associations += 1;
            LooseInterfaces -= Association->bInterfaceCount;
        }
        else if (Cursor[1] == USB_INTERFACE_DESCRIPTOR_TYPE && End - Cursor >= 3)
        {
            Interface = (PUSB_INTERFACE_DESCRIPTOR)Cursor;

            if (InterfaceMap[Interface->bInterfaceNumber] == USBH_MSOS_IFACE_NONE)
                InterfaceMap[Interface->bInterfaceNumber] = USBH_MSOS_IFACE_FUNCTION;
        }

        if (Cursor[0] == 0)
            break;

        Cursor += Cursor[0];
    }

    Functions = (ULONG)(LooseInterfaces + (LONG)Associations);

    if (Header->dwLength < sizeof(*Header) ||
        Header->dwLength - sizeof(*Header) > 256 * sizeof(*Function) ||
        Header->dwLength > Length ||
        Header->wIndex != USBH_MSOS_EXT_COMPAT_INDEX ||
        Header->bCount > Functions ||
        Header->dwLength < sizeof(*Header) + Header->bCount * sizeof(*Function))
    {
        return FALSE;
    }

    for (Offset = sizeof(*Header); Offset < Header->dwLength; Offset += sizeof(*Function))
    {
        if (Header->dwLength - Offset < sizeof(*Function))
            return FALSE;

        Function = (PUSBH_MSOS_EXT_COMPAT_FUNCTION)((PUCHAR)Header + Offset);

        /* A single function device may name any interface */
        if (Functions > 1 &&
            InterfaceMap[Function->bFirstInterfaceNumber] != USBH_MSOS_IFACE_FUNCTION)
        {
            return FALSE;
        }

        InterfaceMap[Function->bFirstInterfaceNumber] = USBH_MSOS_IFACE_CLAIMED;

        if (!USBH_MsOsIsIdValid(Function->CompatibleID) ||
            !USBH_MsOsIsIdValid(Function->SubCompatibleID))
        {
            return FALSE;
        }

        Sections += 1;
    }

    return Sections == Header->bCount;
}

/**
 * @brief Reads the extended compat ID descriptor of a single function device.
 *
 * Only the first function section feeds the compatible IDs. Failures leave
 * the device without MS_COMP IDs and do not fail enumeration.
 */
VOID
NTAPI
USBH_MsOsGetCompatibleId(
    _In_ PUSBHUB_PORT_PDO_EXTENSION PortExtension,
    _In_ PUSB_CONFIGURATION_DESCRIPTOR ConfigDescriptor)
{
    PUSBH_MSOS_EXT_COMPAT_HEADER Header;
    PUSBH_MSOS_EXT_COMPAT_HEADER Descriptor = NULL;
    PUSBH_MSOS_EXT_COMPAT_FUNCTION Function;
    ULONG Transferred;
    ULONG Length;
    NTSTATUS Status;

    PortExtension->MsOsHasCompatibleId = FALSE;

    if (!(PortExtension->MsOsFlags & USBHUB_MSOS_FLAG_VENDOR_CODE))
        return;

    Header = ExAllocatePoolWithTag(NonPagedPool, sizeof(*Header), USB_HUB_TAG);
    if (!Header)
        return;

    RtlZeroMemory(Header, sizeof(*Header));

    Status = USBH_MsOsRequestFeature(PortExtension,
                                     USBH_MSOS_EXT_COMPAT_INDEX,
                                     Header,
                                     sizeof(*Header),
                                     &Transferred);
    if (!NT_SUCCESS(Status))
    {
        DPRINT("USBH_MsOsGetCompatibleId: header request failed %lX\n", Status);
        goto Exit;
    }

    if (Transferred != sizeof(*Header) ||
        Header->bcdVersion != USBH_MSOS_EXT_COMPAT_VERSION ||
        Header->wIndex != USBH_MSOS_EXT_COMPAT_INDEX ||
        Header->bCount == 0 ||
        Header->dwLength != sizeof(*Header) + Header->bCount * sizeof(*Function))
    {
        DPRINT("USBH_MsOsGetCompatibleId: bad header\n");
        goto Exit;
    }

    Length = Header->dwLength;

    Descriptor = ExAllocatePoolWithTag(NonPagedPool, Length, USB_HUB_TAG);
    if (!Descriptor)
        goto Exit;

    Status = USBH_MsOsRequestFeature(PortExtension,
                                     USBH_MSOS_EXT_COMPAT_INDEX,
                                     Descriptor,
                                     Length,
                                     &Transferred);
    if (!NT_SUCCESS(Status))
    {
        DPRINT("USBH_MsOsGetCompatibleId: descriptor request failed %lX\n", Status);
        goto Exit;
    }

    if (Transferred != Length ||
        RtlCompareMemory(Header, Descriptor, sizeof(*Header)) != sizeof(*Header))
    {
        DPRINT("USBH_MsOsGetCompatibleId: descriptor changed between reads\n");
        goto Exit;
    }

    if (!USBH_MsOsIsCompatibleIdValid(Descriptor, Transferred, ConfigDescriptor))
    {
        DPRINT("USBH_MsOsGetCompatibleId: descriptor does not match the configuration\n");
        goto Exit;
    }

    Function = (PUSBH_MSOS_EXT_COMPAT_FUNCTION)(Descriptor + 1);

    RtlCopyMemory(PortExtension->MsOsCompatibleId,
                  Function->CompatibleID,
                  sizeof(PortExtension->MsOsCompatibleId));

    RtlCopyMemory(PortExtension->MsOsSubCompatibleId,
                  Function->SubCompatibleID,
                  sizeof(PortExtension->MsOsSubCompatibleId));

    PortExtension->MsOsHasCompatibleId = TRUE;

Exit:
    if (Descriptor)
        ExFreePoolWithTag(Descriptor, USB_HUB_TAG);

    ExFreePoolWithTag(Header, USB_HUB_TAG);
}

static
VOID
NTAPI
USBH_MsOsWidenId(
    _In_reads_(USBH_MSOS_ID_LENGTH) const UCHAR *Id,
    _Out_writes_(USBH_MSOS_ID_LENGTH + 1) PWCHAR Text)
{
    ULONG Index;

    for (Index = 0; Index < USBH_MSOS_ID_LENGTH && Id[Index]; Index += 1)
        Text[Index] = Id[Index];

    Text[Index] = UNICODE_NULL;
}

static
VOID
NTAPI
USBH_MsOsAppendId(
    _Inout_ PWCHAR *Cursor,
    _Inout_ size_t *Remaining,
    _In_z_ PCWSTR CompatibleId,
    _In_opt_z_ PCWSTR SubCompatibleId)
{
    PWCHAR End;
    NTSTATUS Status;

    if (SubCompatibleId)
    {
        Status = RtlStringCbPrintfExW(*Cursor,
                                      *Remaining,
                                      &End,
                                      Remaining,
                                      0,
                                      L"USB\\MS_COMP_%s&MS_SUBCOMP_%s",
                                      CompatibleId,
                                      SubCompatibleId);
    }
    else
    {
        Status = RtlStringCbPrintfExW(*Cursor,
                                      *Remaining,
                                      &End,
                                      Remaining,
                                      0,
                                      L"USB\\MS_COMP_%s",
                                      CompatibleId);
    }

    if (!NT_SUCCESS(Status) || *Remaining < sizeof(UNICODE_NULL))
        return;

    *Cursor = End + 1;
    *Remaining -= sizeof(UNICODE_NULL);
}

/**
 * @brief Writes the MS OS IDs that lead the compatible ID list.
 *
 * USB\MS_COMP_<id>&MS_SUBCOMP_<sub> comes first when a sub ID exists, then
 * USB\MS_COMP_<id> when a compatible ID exists.
 */
VOID
NTAPI
USBH_MsOsAppendCompatibleIds(
    _In_ PUSBHUB_PORT_PDO_EXTENSION PortExtension,
    _Inout_ PWCHAR *Cursor,
    _Inout_ size_t *Remaining)
{
    WCHAR CompatibleId[USBH_MSOS_ID_LENGTH + 1];
    WCHAR SubCompatibleId[USBH_MSOS_ID_LENGTH + 1];

    if (!PortExtension->MsOsHasCompatibleId)
        return;

    USBH_MsOsWidenId(PortExtension->MsOsCompatibleId, CompatibleId);
    USBH_MsOsWidenId(PortExtension->MsOsSubCompatibleId, SubCompatibleId);

    /* Only the sub ID is checked here, so the compatible ID part can be empty */
    if (SubCompatibleId[0] != UNICODE_NULL)
        USBH_MsOsAppendId(Cursor, Remaining, CompatibleId, SubCompatibleId);

    if (CompatibleId[0] != UNICODE_NULL)
        USBH_MsOsAppendId(Cursor, Remaining, CompatibleId, NULL);
}
