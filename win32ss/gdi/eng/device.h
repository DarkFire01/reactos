
#pragma once

#define TAG_GDEV 'gdev'

VOID
NTAPI
PDEVOBJ_vRefreshModeList(
    PPDEVOBJ ppdev);

VOID
APIENTRY
EngFileWrite(
    _In_ PFILE_OBJECT pFileObject,
    _In_reads_(nLength) PVOID lpBuffer,
    _In_ SIZE_T nLength,
    _Out_ PSIZE_T lpBytesWritten);

NTSTATUS
NTAPI
EngpUpdateMonitorDevices(
    _In_ PGRAPHICS_DEVICE pGraphicsDevice);

PGRAPHICS_DEVICE
NTAPI
EngpFindGraphicsDevice(
    _In_opt_ PUNICODE_STRING pustrDevice,
    _In_ ULONG iDevNum);

PGRAPHICS_DEVICE
NTAPI
EngpFindGraphicsDeviceByHandle(
    _In_ HANDLE hDevObj);

BOOLEAN
NTAPI
EngpQueryDeviceDescription(
    _In_ HANDLE hKey,
    _In_ BOOLEAN bDriverKey,
    _Out_writes_bytes_(cbDescription) PWSTR pwszDescription,
    _In_ ULONG cbDescription);

BOOLEAN
NTAPI
EngpGetPruneFlag(
    _In_ PGRAPHICS_DEVICE pGraphicsDevice);

PGRAPHICS_DEVICE
NTAPI
EngpFindGraphicsDeviceByNtName(
    _In_ PCUNICODE_STRING pustrNtDeviceName);

PGRAPHICS_DEVICE
NTAPI
EngpFindGraphicsDeviceBySource(
    _In_ const LUID *pAdapterLuid,
    _In_ ULONG VidPnSourceId,
    _Out_writes_bytes_(cbWinDeviceName) PWSTR pszWinDeviceName,
    _In_ SIZE_T cbWinDeviceName);

/* One active path of the display configuration dxgkrnl applied */
typedef struct _ENGP_DISPLAY_PATH
{
    LUID AdapterLuid;
    ULONG VidPnSourceId;
    PDEVMODEW pdm;
} ENGP_DISPLAY_PATH, *PENGP_DISPLAY_PATH;

NTSTATUS
NTAPI
EngpSetDisplayConfig(
    _In_ ULONG cPaths,
    _In_reads_(cPaths) const ENGP_DISPLAY_PATH *pPaths,
    _In_ BOOLEAN bSaved);

BOOLEAN
NTAPI
EngpGetSavedDisplayMode(
    _In_ PGRAPHICS_DEVICE pGraphicsDevice,
    _Out_ PDEVMODEW pdm);

BOOLEAN
NTAPI
EngpIsDisplayConfigApplied(VOID);

VOID
NTAPI
EngpBumpDisplayUniqueness(VOID);

NTSTATUS
NTAPI
EngpInitDisplayCounters(VOID);

VOID
NTAPI
EngpFreeDisplayCounters(VOID);

BOOLEAN
NTAPI
EngpMarkGraphicsDevicesRemoved(
    _In_ PVOID PhysDisp);

VOID
NTAPI
EngpCleanupGraphicsDevices(
    _In_ PVOID PhysDisp);

PGRAPHICS_DEVICE
NTAPI
EngpRegisterGraphicsDevice(
    _In_ PUNICODE_STRING pustrDeviceName,
    _In_ PUNICODE_STRING pustrDiplayDrivers,
    _In_ PUNICODE_STRING pustrDescription,
    _Out_opt_ PNTSTATUS pOpenStatus);

NTSTATUS
EngpUpdateGraphicsDeviceList(VOID);

VOID
NTAPI
EngpCleanupDisconnectedGraphicsDevice(VOID);

BOOLEAN
NTAPI
EngpRescanGraphicsDevices(VOID);

BOOLEAN
NTAPI
EngpHasUnreadyGraphicsDevices(VOID);

/* Turns the output of every display device on or off */
VOID
NTAPI
EngpSetDisplayPowerState(
    _In_ BOOLEAN PowerOn);

/* Read configuration of a graphics card from registry:
 * - pGraphicsDevice: instance of the graphics card
 * - pdm: on output, contains the values read in registry
 * Return value: a STATUS_* value
 * Assume that pdm has already been zero-filled.
 * Note that dmFields is not updated. */
NTSTATUS
EngpGetDisplayDriverParameters(
    _In_ PGRAPHICS_DEVICE pGraphicsDevice,
    _Out_ PDEVMODEW pdm);

/* Read acceleration level of a graphics card from registry
 * - pGraphicsDevice: instance of the graphics card
 * - Return value: acceleration level stored in registry */
DWORD
EngpGetDisplayDriverAccelerationLevel(
    _In_ PGRAPHICS_DEVICE pGraphicsDevice);

CODE_SEG("INIT")
NTSTATUS
NTAPI
InitDeviceImpl(VOID);

