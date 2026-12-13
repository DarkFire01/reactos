/*
 * PROJECT:     ReactOS Win32k subsystem
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Effective, angular and raw DPI of a monitor
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include <win32k.h>
DBG_DEFAULT_CHANNEL(UserMonitor);

/* MONITOR_DPI_TYPE */
#define MONITOR_DPI_EFFECTIVE   0
#define MONITOR_DPI_ANGULAR     1
#define MONITOR_DPI_RAW         2

/* Monitor device flags a usable monitor has */
#define MONITOR_DEVICE_ACTIVE   0x1
#define MONITOR_DEVICE_ATTACHED 0x2

#define EDID_BASE_LENGTH        128
#define EDID_MAX_WIDTH_CM       0x15
#define EDID_MAX_HEIGHT_CM      0x16
#define EDID_FIRST_TIMING       0x36

/* What a thread's DPI awareness makes of monitor DPI */
typedef enum _MONITOR_DPI_VIEW
{
    MonitorDpiUnaware,
    MonitorDpiSystem,
    MonitorDpiPerMonitor
} MONITOR_DPI_VIEW;

static
MONITOR_DPI_VIEW
UserMonitorDpiView(
    _In_ PTHREADINFO pti)
{
    switch (UserGetThreadDpiAwareness(pti))
    {
        case USER_DPI_PER_MONITOR_AWARE:
        case USER_DPI_PER_MONITOR_AWARE_V2:
            return MonitorDpiPerMonitor;
        case USER_DPI_SYSTEM_AWARE:
            return MonitorDpiSystem;
        default:
            return MonitorDpiUnaware;
    }
}

/**
 * @brief
 * Reads the image size an EDID gives, in millimeters. The first detailed timing
 * has it to the millimeter, the base block only to the centimeter.
 */
static
BOOLEAN
UserEdidImageSize(
    _In_reads_bytes_(Length) const UCHAR *Edid,
    _In_ ULONG Length,
    _Out_ PULONG WidthMm,
    _Out_ PULONG HeightMm)
{
    static const UCHAR Header[8] = { 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00 };
    const UCHAR *Timing;
    ULONG Width;
    ULONG Height;

    *WidthMm = 0;
    *HeightMm = 0;

    if (Length < EDID_BASE_LENGTH || RtlCompareMemory(Edid, Header, sizeof(Header)) != sizeof(Header))
        return FALSE;

    /* A detailed timing has a nonzero pixel clock, a display descriptor does not */
    Timing = &Edid[EDID_FIRST_TIMING];
    if (Timing[0] || Timing[1])
    {
        Width = Timing[12] | ((ULONG)(Timing[14] & 0xF0) << 4);
        Height = Timing[13] | ((ULONG)(Timing[14] & 0x0F) << 8);
        if (Width && Height)
        {
            *WidthMm = Width;
            *HeightMm = Height;
            return TRUE;
        }
    }

    if (Edid[EDID_MAX_WIDTH_CM] && Edid[EDID_MAX_HEIGHT_CM])
    {
        *WidthMm = Edid[EDID_MAX_WIDTH_CM] * 10;
        *HeightMm = Edid[EDID_MAX_HEIGHT_CM] * 10;
        return TRUE;
    }

    return FALSE;
}

/**
 * @brief
 * Gets the physical size of the first active monitor on a graphics device from
 * the EDID its monitor device keeps.
 *
 * @return
 * STATUS_NOT_FOUND when no monitor device answered, STATUS_UNSUCCESSFUL when
 * one did but gave no size.
 */
static
NTSTATUS
UserGetMonitorPhysicalSize(
    _In_ PGRAPHICS_DEVICE GraphicsDevice,
    _Out_ PULONG WidthMm,
    _Out_ PULONG HeightMm)
{
    UNICODE_STRING ValueName = RTL_CONSTANT_STRING(L"EDID");
    PKEY_VALUE_PARTIAL_INFORMATION Value;
    ULONG ValueSize = FIELD_OFFSET(KEY_VALUE_PARTIAL_INFORMATION, Data) + 256;
    BOOLEAN Answered = FALSE;
    HANDLE Key;
    ULONG Length;
    ULONG Index;
    NTSTATUS Status;

    *WidthMm = 0;
    *HeightMm = 0;

    if (!GraphicsDevice || !GraphicsDevice->pvMonDev)
        return STATUS_NOT_FOUND;

    Value = ExAllocatePoolWithTag(PagedPool, ValueSize, USERTAG_MONITORRECTS);
    if (!Value)
        return STATUS_NO_MEMORY;

    for (Index = 0; Index < GraphicsDevice->dwMonCnt; Index++)
    {
        PVIDEO_MONITOR_DEVICE Monitor = &GraphicsDevice->pvMonDev[Index];

        if (!(Monitor->flag & MONITOR_DEVICE_ACTIVE) || !(Monitor->flag & MONITOR_DEVICE_ATTACHED) || !Monitor->pdo)
            continue;

        Status = IoOpenDeviceRegistryKey(Monitor->pdo, PLUGPLAY_REGKEY_DEVICE, KEY_READ, &Key);
        if (!NT_SUCCESS(Status))
            continue;

        Status = ZwQueryValueKey(Key, &ValueName, KeyValuePartialInformation, Value, ValueSize, &Length);
        ZwClose(Key);
        if (!NT_SUCCESS(Status) || Value->Type != REG_BINARY)
            continue;

        Answered = TRUE;
        if (UserEdidImageSize(Value->Data, Value->DataLength, WidthMm, HeightMm))
        {
            ExFreePoolWithTag(Value, USERTAG_MONITORRECTS);
            return STATUS_SUCCESS;
        }
    }

    ExFreePoolWithTag(Value, USERTAG_MONITORRECTS);
    return Answered ? STATUS_UNSUCCESSFUL : STATUS_NOT_FOUND;
}

/**
 * @brief
 * Computes the raw DPI of a monitor from its physical size and the pixels of
 * its panel, then turns it back to the orientation of the current mode.
 */
static
BOOLEAN
UserGetRawMonitorDpi(
    _In_ PPDEVOBJ Pdev,
    _Out_ PUINT DpiX,
    _Out_ PUINT DpiY)
{
    ULONG WidthMm;
    ULONG HeightMm;
    ULONG PixelsX = Pdev->gdiinfo.ulHorzRes;
    ULONG PixelsY = Pdev->gdiinfo.ulVertRes;
    BOOLEAN Rotated = FALSE;
    ULONG Swap;

    *DpiX = 0;
    *DpiY = 0;

    if (!NT_SUCCESS(UserGetMonitorPhysicalSize(Pdev->pGraphicsDevice, &WidthMm, &HeightMm)))
        return FALSE;

    if (Pdev->pdmwDev && (Pdev->pdmwDev->dmFields & DM_DISPLAYORIENTATION))
    {
        Rotated = (Pdev->pdmwDev->dmDisplayOrientation == DMDO_90 ||
                   Pdev->pdmwDev->dmDisplayOrientation == DMDO_270);
    }

    if (Rotated)
    {
        Swap = PixelsX;
        PixelsX = PixelsY;
        PixelsY = Swap;
    }

    /* 25.4 millimeters to the inch */
    *DpiX = (254 * PixelsX) / (10 * WidthMm);
    *DpiY = (254 * PixelsY) / (10 * HeightMm);

    if (Rotated)
    {
        Swap = *DpiX;
        *DpiX = *DpiY;
        *DpiY = Swap;
    }

    return (*DpiX != 0 && *DpiY != 0);
}

/**
 * @brief
 * Gets the DPI of a monitor as the calling thread sees it.
 *
 * @param[in] hMonitor
 * The monitor.
 *
 * @param[in] Type
 * MDT_EFFECTIVE_DPI, MDT_ANGULAR_DPI or MDT_RAW_DPI.
 *
 * @param[out] pDpiX
 * Receives the horizontal DPI.
 *
 * @param[out] pDpiY
 * Receives the vertical DPI.
 *
 * @return
 * FALSE with ERROR_INVALID_HANDLE for a bad monitor, or with ERROR_NOT_SUPPORTED
 * when a raw DPI was asked of a monitor whose physical size is unknown.
 */
BOOL
APIENTRY
NtUserGetDpiForMonitor(
    _In_ HMONITOR hMonitor,
    _In_ UINT Type,
    _Out_ PUINT pDpiX,
    _Out_ PUINT pDpiY)
{
    PMONITOR Monitor;
    PPDEVOBJ Pdev;
    MONITOR_DPI_VIEW View;
    UINT MonitorDpi;
    UINT CallerDpi;
    UINT DpiX = 0;
    UINT DpiY = 0;
    BOOL Ret = FALSE;

    UserEnterShared();

    Monitor = UserGetMonitorObject(hMonitor);
    Pdev = Monitor ? (PPDEVOBJ)Monitor->hDev : NULL;
    if (!Pdev)
    {
        EngSetLastError(ERROR_INVALID_HANDLE);
        goto Leave;
    }

    /* One logical DPI covers every monitor */
    MonitorDpi = gpsi->dmLogPixels ? gpsi->dmLogPixels : USER_DEFAULT_SCREEN_DPI;
    View = UserMonitorDpiView(PsGetCurrentThreadWin32Thread());
    CallerDpi = (View == MonitorDpiUnaware) ? USER_DEFAULT_SCREEN_DPI : MonitorDpi;

    Ret = TRUE;
    switch (Type)
    {
        case MONITOR_DPI_EFFECTIVE:
            DpiX = DpiY = (View == MonitorDpiPerMonitor) ? MonitorDpi : CallerDpi;
            break;

        case MONITOR_DPI_ANGULAR:
            /* Without a viewing distance the angular DPI is the reference one */
            DpiX = DpiY = USER_DEFAULT_SCREEN_DPI;
            if (View != MonitorDpiPerMonitor)
            {
                DpiX = EngMulDiv(DpiX, CallerDpi, MonitorDpi);
                DpiY = EngMulDiv(DpiY, CallerDpi, MonitorDpi);
            }
            break;

        case MONITOR_DPI_RAW:
            if (!UserGetRawMonitorDpi(Pdev, &DpiX, &DpiY))
            {
                DpiX = DpiY = 0;
                EngSetLastError(ERROR_NOT_SUPPORTED);
                Ret = FALSE;
                break;
            }
            if (View != MonitorDpiPerMonitor)
            {
                DpiX = EngMulDiv(DpiX, CallerDpi, MonitorDpi);
                DpiY = EngMulDiv(DpiY, CallerDpi, MonitorDpi);
            }
            break;

        default:
            EngSetLastError(ERROR_BAD_ARGUMENTS);
            Ret = FALSE;
            goto Leave;
    }

    _SEH2_TRY
    {
        ProbeForWrite(pDpiX, sizeof(*pDpiX), sizeof(UINT));
        ProbeForWrite(pDpiY, sizeof(*pDpiY), sizeof(UINT));
        *pDpiX = DpiX;
        *pDpiY = DpiY;
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        SetLastNtError(_SEH2_GetExceptionCode());
        Ret = FALSE;
    }
    _SEH2_END;

Leave:
    UserLeave();
    return Ret;
}

/* EOF */
