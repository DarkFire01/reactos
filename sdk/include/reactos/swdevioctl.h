/*
 * PROJECT:     ReactOS PnP Manager
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Requests cfgmgr32 sends the kernel to create and drive software devices
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#ifndef _REACTOS_SWDEVIOCTL_H_
#define _REACTOS_SWDEVIOCTL_H_

/*
 * One open of SWDEV_API_DEVICE_NAME owns at most one software device. Closing the last handle
 * removes a device whose lifetime is SWDeviceLifetimeHandle.
 */
#define SWDEV_API_DEVICE_NAME       L"\\Device\\DeviceApi\\SwDevice"

#define SWDEV_API_FILE_DEVICE       0x00008100

/* In: SWDEV_CREATE_REQUEST. Out: the instance path, completes once PnP enumerated the device */
#define IOCTL_SWDEV_CREATE \
    CTL_CODE(SWDEV_API_FILE_DEVICE, 0x801, METHOD_BUFFERED, FILE_ANY_ACCESS)

/* In: ULONG SW_DEVICE_LIFETIME */
#define IOCTL_SWDEV_SET_LIFETIME \
    CTL_CODE(SWDEV_API_FILE_DEVICE, 0x802, METHOD_BUFFERED, FILE_ANY_ACCESS)

/* Out: ULONG SW_DEVICE_LIFETIME */
#define IOCTL_SWDEV_GET_LIFETIME \
    CTL_CODE(SWDEV_API_FILE_DEVICE, 0x803, METHOD_BUFFERED, FILE_ANY_ACCESS)

/* In: SWDEV_INTERFACE_REQUEST. Out: the symbolic link, "\??\..." */
#define IOCTL_SWDEV_INTERFACE_REGISTER \
    CTL_CODE(SWDEV_API_FILE_DEVICE, 0x804, METHOD_BUFFERED, FILE_ANY_ACCESS)

/* In: SWDEV_INTERFACE_REQUEST, Enabled and the link name only */
#define IOCTL_SWDEV_INTERFACE_SET_STATE \
    CTL_CODE(SWDEV_API_FILE_DEVICE, 0x805, METHOD_BUFFERED, FILE_ANY_ACCESS)

/* In: SWDEV_PROPERTY_REQUEST */
#define IOCTL_SWDEV_PROPERTY_SET \
    CTL_CODE(SWDEV_API_FILE_DEVICE, 0x806, METHOD_BUFFERED, FILE_ANY_ACCESS)

/* In: SWDEV_INTERFACE_REQUEST, the link name and properties only */
#define IOCTL_SWDEV_INTERFACE_PROPERTY_SET \
    CTL_CODE(SWDEV_API_FILE_DEVICE, 0x807, METHOD_BUFFERED, FILE_ANY_ACCESS)

/* Longest instance path a create returns, in characters with the NUL */
#define SWDEV_MAX_INSTANCE_PATH     (4 + 200 + 1 + 200 + 1)

/* Largest request user mode may send, ids and properties included */
#define SWDEV_MAX_REQUEST_BYTES     0x100000

/*
 * Strings and data follow the fixed part of each request. Offsets count bytes from the start
 * of the request, 0 means absent. Strings end with a NUL, string lists with two.
 */
typedef struct _SWDEV_PROPERTY_ENTRY
{
    DEVPROPKEY Key;
    ULONG Store;
    ULONG LocaleOffset;
    DEVPROPTYPE Type;
    ULONG DataOffset;
    ULONG DataSize;
} SWDEV_PROPERTY_ENTRY, *PSWDEV_PROPERTY_ENTRY;

typedef struct _SWDEV_CREATE_REQUEST
{
    ULONG Size;
    ULONG CapabilityFlags;
    ULONG EnumeratorOffset;
    ULONG ParentOffset;
    ULONG InstanceIdOffset;
    ULONG HardwareIdsOffset;
    ULONG CompatibleIdsOffset;
    ULONG DescriptionOffset;
    ULONG LocationOffset;
    ULONG HasContainerId;
    GUID ContainerId;
    ULONG SecurityDescriptorOffset;
    ULONG SecurityDescriptorSize;
    ULONG PropertyCount;
    ULONG PropertiesOffset;
} SWDEV_CREATE_REQUEST, *PSWDEV_CREATE_REQUEST;

typedef struct _SWDEV_INTERFACE_REQUEST
{
    ULONG Size;
    GUID InterfaceClass;
    ULONG Enabled;
    ULONG ReferenceOffset;
    ULONG LinkOffset;
    ULONG PropertyCount;
    ULONG PropertiesOffset;
} SWDEV_INTERFACE_REQUEST, *PSWDEV_INTERFACE_REQUEST;

typedef struct _SWDEV_PROPERTY_REQUEST
{
    ULONG Size;
    ULONG PropertyCount;
    ULONG PropertiesOffset;
} SWDEV_PROPERTY_REQUEST, *PSWDEV_PROPERTY_REQUEST;

#endif /* _REACTOS_SWDEVIOCTL_H_ */
