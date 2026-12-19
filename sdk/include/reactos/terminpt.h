/*
 * PROJECT:     ReactOS Remote Desktop input
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Control interface of terminpt.sys shared with the RDP protocol stack
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#ifndef _REACTOS_TERMINPT_H_
#define _REACTOS_TERMINPT_H_

/*
 * The protocol stack creates the TS_INPT bus and its keyboard and mouse children as
 * software devices (SwDeviceCreate), then opens one control handle per child:
 *
 *   swprintf(Name, TERMINPT_CONTROL_PATH_FORMAT, SessionId, PdoName);
 *   CreateFileW(Name, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
 *               NULL, OPEN_EXISTING, 0, NULL);
 *
 * PdoName is DEVPKEY_Device_PDOName of the child, for example L"\\Device\\0000004a".
 * Only the TermService process may open the control device.
 */

/* User mode path of the control device, and of one child of one session */
#define TERMINPT_CONTROL_PATH           L"\\\\.\\TermInptCDO"
#define TERMINPT_CONTROL_PATH_FORMAT    L"\\\\.\\TermInptCDO\\%d%s"

/* Software device names, as the 26100 protocol stack passes them */
#define TERMINPT_ENUMERATOR_NAME        L"TS_INPT"
#define TERMINPT_BUS_PARENT             L"HTREE\\ROOT\\0"
#define TERMINPT_BUS_INSTANCE_ID        L"TERMINPUT_BUS"
#define TERMINPT_BUS_HARDWARE_ID        L"TS_BUS\\TS_INPT"
#define TERMINPT_BUS_COMPATIBLE_ID      L"TI_BUS_GENERIC"
#define TERMINPT_KEYBOARD_HARDWARE_ID   L"TS_INPT\\TS_KBD"
#define TERMINPT_MOUSE_HARDWARE_ID      L"TS_INPT\\TS_MOU"
#define TERMINPT_DEVICE_COMPATIBLE_ID   L"TI_COMPAT_DEVICE"

/* Capability flags the 26100 stack uses for the bus and for a child */
#define TERMINPT_BUS_CAPABILITIES       0x00000002 /* SWDeviceCapabilitiesSilentInstall */
#define TERMINPT_DEVICE_CAPABILITIES    0x0000000A /* SilentInstall | DriverRequired */

/*
 * IOCTL_TERMINPT_KEYBOARD_INPUT
 *   In:  KEYBOARD_INPUT_DATA[], length a multiple of sizeof(KEYBOARD_INPUT_DATA).
 *   Out: none. The data goes to kbdclass once win32k has the device open.
 *
 * IOCTL_TERMINPT_MOUSE_INPUT
 *   In:  MOUSE_INPUT_DATA[], length a multiple of sizeof(MOUSE_INPUT_DATA).
 *
 * IOCTL_TERMINPT_GET_WIN32K_HANDLE
 *   In:  none. Out: HANDLE (8 bytes on x64, the output length must be 8).
 *   A read handle to the kbdclass/mouclass device of the child, opened in the calling
 *   process. Only a caller in the services session gets it. The protocol stack hands it
 *   to win32k in the connect block (WIN32_REMOTE_CONNECT KeyboardChannel/MouseChannel).
 *
 * IOCTL_TERMINPT_WAIT_INDICATORS (keyboard only, use an overlapped handle)
 *   In:  none. Out: TERMINPT_INDICATORS, 12 bytes.
 *   Completes when the session sets new keyboard lights from injected input. One
 *   request may be pending at a time, a second one fails with STATUS_ALREADY_COMMITTED.
 */
#define IOCTL_TERMINPT_KEYBOARD_INPUT       CTL_CODE(FILE_DEVICE_TERMSRV, 0x201, METHOD_BUFFERED, FILE_WRITE_ACCESS) /* 0x388804 */
#define IOCTL_TERMINPT_MOUSE_INPUT          CTL_CODE(FILE_DEVICE_TERMSRV, 0x202, METHOD_BUFFERED, FILE_WRITE_ACCESS) /* 0x388808 */
#define IOCTL_TERMINPT_GET_WIN32K_HANDLE    CTL_CODE(FILE_DEVICE_TERMSRV, 0x203, METHOD_BUFFERED, FILE_WRITE_ACCESS) /* 0x38880C */
#define IOCTL_TERMINPT_WAIT_INDICATORS      CTL_CODE(FILE_DEVICE_TERMSRV, 0x204, METHOD_BUFFERED, FILE_WRITE_ACCESS) /* 0x388810 */

/* Keyboard lights reported back, laid out over a KEYBOARD_INPUT_DATA */
typedef struct _TERMINPT_INDICATORS
{
    USHORT UnitId;
    USHORT Reserved0;
    USHORT LedFlags;    /* KEYBOARD_CAPS_LOCK_ON, KEYBOARD_NUM_LOCK_ON, KEYBOARD_SCROLL_LOCK_ON, KEYBOARD_KANA_LOCK_ON */
    USHORT Reserved1;
    ULONG Reserved2;
} TERMINPT_INDICATORS, *PTERMINPT_INDICATORS;

C_ASSERT(sizeof(TERMINPT_INDICATORS) == 12);

/* Interface the protocol stack registers on the bus */
/* {128568F2-2CA5-4209-803E-45882E05059B} */
DEFINE_GUID(GUID_DEVINTERFACE_TERMINPT_BUS,
            0x128568f2, 0x2ca5, 0x4209, 0x80, 0x3e, 0x45, 0x88, 0x2e, 0x05, 0x05, 0x9b);

/*
 * Device properties the protocol stack sets on its software devices:
 *   PKEY_TERMINPT_MUID         DEVPROP_TYPE_GUID, on the bus and each child
 *   PKEY_TERMINPT_SESSION_DESC DEVPROP_TYPE_STRING_LIST, on each child
 *   DEVPKEY_Device_SessionId   DEVPROP_TYPE_UINT32, on each child, binds it to the session
 */
#define TERMINPT_MUID_FMTID         0x824ed685, 0xf9cc, 0x4bb0, 0xbe, 0xe3, 0xe1, 0x24, 0x56, 0x38, 0xb2, 0xb4
#define TERMINPT_MUID_PID           1001
#define TERMINPT_SESSION_DESC_FMTID 0x6845dee8, 0x762d, 0x44cd, 0x83, 0x91, 0x32, 0xc5, 0xe0, 0xa6, 0x31, 0x51
#define TERMINPT_SESSION_DESC_PID   1002

/* MUID value the 26100 stack stores on the bus */
/* {EF65F4D0-9395-4E2B-9DDE-72C4E84EBA2A} */
DEFINE_GUID(GUID_TERMINPT_BUS_MUID,
            0xef65f4d0, 0x9395, 0x4e2b, 0x9d, 0xde, 0x72, 0xc4, 0xe8, 0x4e, 0xba, 0x2a);

#endif /* _REACTOS_TERMINPT_H_ */
