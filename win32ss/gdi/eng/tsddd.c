/*
 * PROJECT:     ReactOS Win32k subsystem
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Display driver of a session that has no terminal attached
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/*
 * A disconnected session still needs a desktop to draw on. This driver gives it one in memory:
 * an engine managed 32bpp surface, nothing hooked, the pointer drawn by GDI. It never touches
 * hardware. Win32k loads it by the name TSDDD instead of from an image.
 */

#include <win32k.h>
#define NDEBUG
#include <debug.h>

#define TSDDD_TAG           'dDsT'
#define TSDDD_WIDTH         1024
#define TSDDD_HEIGHT        768
#define TSDDD_BPP           32
#define TSDDD_FREQUENCY     60
#define TSDDD_DPI           96

typedef struct _TSDDD_PDEV
{
    HDEV hdev;
    HSURF hsurf;
    HPALETTE hpal;
    SIZEL Size;
} TSDDD_PDEV, *PTSDDD_PDEV;

static const LOGFONTW TsdddSystemFont =
{
    16, 7, 0, 0, FW_BOLD, 0, 0, 0, ANSI_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
    DEFAULT_QUALITY, VARIABLE_PITCH | FF_DONTCARE, L"System"
};

static const LOGFONTW TsdddAnsiVariableFont =
{
    12, 9, 0, 0, FW_NORMAL, 0, 0, 0, ANSI_CHARSET, OUT_DEFAULT_PRECIS, CLIP_STROKE_PRECIS,
    PROOF_QUALITY, VARIABLE_PITCH | FF_DONTCARE, L"MS Sans Serif"
};

static const LOGFONTW TsdddAnsiFixedFont =
{
    12, 9, 0, 0, FW_NORMAL, 0, 0, 0, ANSI_CHARSET, OUT_DEFAULT_PRECIS, CLIP_STROKE_PRECIS,
    PROOF_QUALITY, FIXED_PITCH | FF_DONTCARE, L"Courier"
};

static
VOID
TsdddFillMode(
    _Out_ PDEVMODEW pdm)
{
    RtlZeroMemory(pdm, sizeof(*pdm));
    RtlStringCbCopyW(pdm->dmDeviceName, sizeof(pdm->dmDeviceName), TSDDD_DRIVER_NAME);
    pdm->dmSpecVersion = DM_SPECVERSION;
    pdm->dmDriverVersion = DM_SPECVERSION;
    pdm->dmSize = sizeof(*pdm);
    pdm->dmFields = DM_BITSPERPEL | DM_PELSWIDTH | DM_PELSHEIGHT | DM_DISPLAYFREQUENCY | DM_DISPLAYFLAGS;
    pdm->dmBitsPerPel = TSDDD_BPP;
    pdm->dmPelsWidth = TSDDD_WIDTH;
    pdm->dmPelsHeight = TSDDD_HEIGHT;
    pdm->dmDisplayFrequency = TSDDD_FREQUENCY;
    pdm->dmLogPixels = TSDDD_DPI;
}

static
ULONG
APIENTRY
TsdddGetModes(
    _In_ HANDLE hDriver,
    _In_ ULONG cjSize,
    _Out_writes_bytes_opt_(cjSize) PDEVMODEW pdm)
{
    UNREFERENCED_PARAMETER(hDriver);

    if (pdm == NULL)
        return sizeof(*pdm);

    if (cjSize < sizeof(*pdm))
        return 0;

    TsdddFillMode(pdm);
    return sizeof(*pdm);
}

static
DHPDEV
APIENTRY
TsdddEnablePDEV(
    _In_ PDEVMODEW pdm,
    _In_opt_ LPWSTR pwszLogAddress,
    _In_ ULONG cPat,
    _Out_writes_opt_(cPat) HSURF *phsurfPatterns,
    _In_ ULONG cjCaps,
    _Out_writes_bytes_(cjCaps) PULONG pdevcaps,
    _In_ ULONG cjDevInfo,
    _Out_writes_bytes_(cjDevInfo) PDEVINFO pdi,
    _In_ HDEV hdev,
    _In_opt_ LPWSTR pwszDeviceName,
    _In_ HANDLE hDriver)
{
    PGDIINFO pGdiInfo = (PGDIINFO)pdevcaps;
    PTSDDD_PDEV pPDev;

    UNREFERENCED_PARAMETER(pwszLogAddress);
    UNREFERENCED_PARAMETER(cPat);
    UNREFERENCED_PARAMETER(phsurfPatterns);
    UNREFERENCED_PARAMETER(hdev);
    UNREFERENCED_PARAMETER(pwszDeviceName);
    UNREFERENCED_PARAMETER(hDriver);

    if ((cjCaps < sizeof(GDIINFO)) || (cjDevInfo < sizeof(DEVINFO)))
        return NULL;

    /* Only the mode this driver lists is accepted */
    if ((pdm->dmPelsWidth != TSDDD_WIDTH) ||
        (pdm->dmPelsHeight != TSDDD_HEIGHT) ||
        (pdm->dmBitsPerPel != TSDDD_BPP))
    {
        DPRINT1("TSDDD: mode %lux%lux%lu is not supported\n",
                pdm->dmPelsWidth, pdm->dmPelsHeight, pdm->dmBitsPerPel);
        return NULL;
    }

    pPDev = EngAllocMem(FL_ZERO_MEMORY, sizeof(*pPDev), TSDDD_TAG);
    if (pPDev == NULL)
        return NULL;

    pPDev->Size.cx = TSDDD_WIDTH;
    pPDev->Size.cy = TSDDD_HEIGHT;
    pPDev->hpal = EngCreatePalette(PAL_BITFIELDS, 0, NULL, 0x00FF0000, 0x0000FF00, 0x000000FF);
    if (pPDev->hpal == NULL)
    {
        EngFreeMem(pPDev);
        return NULL;
    }

    RtlZeroMemory(pGdiInfo, sizeof(*pGdiInfo));
    pGdiInfo->ulVersion = GDI_DRIVER_VERSION;
    pGdiInfo->ulTechnology = DT_RASDISPLAY;
    pGdiInfo->ulHorzSize = (TSDDD_WIDTH * 254) / (TSDDD_DPI * 10);
    pGdiInfo->ulVertSize = (TSDDD_HEIGHT * 254) / (TSDDD_DPI * 10);
    pGdiInfo->ulHorzRes = TSDDD_WIDTH;
    pGdiInfo->ulVertRes = TSDDD_HEIGHT;
    pGdiInfo->ulPanningHorzRes = TSDDD_WIDTH;
    pGdiInfo->ulPanningVertRes = TSDDD_HEIGHT;
    pGdiInfo->cBitsPixel = TSDDD_BPP;
    pGdiInfo->cPlanes = 1;
    pGdiInfo->ulNumColors = (ULONG)-1;
    pGdiInfo->ulVRefresh = TSDDD_FREQUENCY;
    pGdiInfo->ulBltAlignment = 1;
    pGdiInfo->ulLogPixelsX = TSDDD_DPI;
    pGdiInfo->ulLogPixelsY = TSDDD_DPI;
    pGdiInfo->flTextCaps = TC_RA_ABLE;
    pGdiInfo->ulDACRed = 8;
    pGdiInfo->ulDACGreen = 8;
    pGdiInfo->ulDACBlue = 8;
    pGdiInfo->ulAspectX = 0x24;
    pGdiInfo->ulAspectY = 0x24;
    pGdiInfo->ulAspectXY = 0x33;
    pGdiInfo->xStyleStep = 1;
    pGdiInfo->yStyleStep = 1;
    pGdiInfo->denStyleStep = 3;
    pGdiInfo->ulPrimaryOrder = PRIMARY_ORDER_CBA;
    pGdiInfo->ulHTPatternSize = HT_PATSIZE_4x4_M;
    pGdiInfo->ulHTOutputFormat = HT_FORMAT_32BPP;
    pGdiInfo->flHTFlags = HT_FLAG_ADDITIVE_PRIMS;

    /* sRGB primaries, the way a display without its own color data reports them */
    pGdiInfo->ciDevice.Red.x = 6400;
    pGdiInfo->ciDevice.Red.y = 3300;
    pGdiInfo->ciDevice.Green.x = 3000;
    pGdiInfo->ciDevice.Green.y = 6000;
    pGdiInfo->ciDevice.Blue.x = 1500;
    pGdiInfo->ciDevice.Blue.y = 600;
    pGdiInfo->ciDevice.AlignmentWhite.x = 3127;
    pGdiInfo->ciDevice.AlignmentWhite.y = 3290;
    pGdiInfo->ciDevice.RedGamma = 20000;
    pGdiInfo->ciDevice.GreenGamma = 20000;
    pGdiInfo->ciDevice.BlueGamma = 20000;

    RtlZeroMemory(pdi, sizeof(*pdi));
    pdi->lfDefaultFont = TsdddSystemFont;
    pdi->lfAnsiVarFont = TsdddAnsiVariableFont;
    pdi->lfAnsiFixFont = TsdddAnsiFixedFont;
    pdi->iDitherFormat = BMF_32BPP;
    pdi->hpalDefault = pPDev->hpal;

    return (DHPDEV)pPDev;
}

static
VOID
APIENTRY
TsdddCompletePDEV(
    _In_ DHPDEV dhpdev,
    _In_ HDEV hdev)
{
    ((PTSDDD_PDEV)dhpdev)->hdev = hdev;
}

static
VOID
APIENTRY
TsdddDisablePDEV(
    _In_ DHPDEV dhpdev)
{
    PTSDDD_PDEV pPDev = (PTSDDD_PDEV)dhpdev;

    if (pPDev->hpal != NULL)
        EngDeletePalette(pPDev->hpal);

    EngFreeMem(pPDev);
}

static
HSURF
APIENTRY
TsdddEnableSurface(
    _In_ DHPDEV dhpdev)
{
    PTSDDD_PDEV pPDev = (PTSDDD_PDEV)dhpdev;
    HSURF hsurf;

    hsurf = (HSURF)EngCreateBitmap(pPDev->Size,
                                   pPDev->Size.cx * (TSDDD_BPP / 8),
                                   BMF_32BPP,
                                   BMF_TOPDOWN,
                                   NULL);
    if (hsurf == NULL)
    {
        DPRINT1("TSDDD: no memory for a %ldx%ld surface\n", pPDev->Size.cx, pPDev->Size.cy);
        return NULL;
    }

    /* Nothing is hooked, GDI draws every call into the bitmap itself */
    if (!EngAssociateSurface(hsurf, pPDev->hdev, 0))
    {
        EngDeleteSurface(hsurf);
        return NULL;
    }

    pPDev->hsurf = hsurf;
    return hsurf;
}

static
VOID
APIENTRY
TsdddDisableSurface(
    _In_ DHPDEV dhpdev)
{
    PTSDDD_PDEV pPDev = (PTSDDD_PDEV)dhpdev;

    if (pPDev->hsurf != NULL)
    {
        EngDeleteSurface(pPDev->hsurf);
        pPDev->hsurf = NULL;
    }
}

static
BOOL
APIENTRY
TsdddAssertMode(
    _In_ DHPDEV dhpdev,
    _In_ BOOL bEnable)
{
    UNREFERENCED_PARAMETER(dhpdev);
    UNREFERENCED_PARAMETER(bEnable);

    return TRUE;
}

static DRVFN gTsdddFunctions[] =
{
    { INDEX_DrvEnablePDEV,      (PFN)TsdddEnablePDEV },
    { INDEX_DrvCompletePDEV,    (PFN)TsdddCompletePDEV },
    { INDEX_DrvDisablePDEV,     (PFN)TsdddDisablePDEV },
    { INDEX_DrvEnableSurface,   (PFN)TsdddEnableSurface },
    { INDEX_DrvDisableSurface,  (PFN)TsdddDisableSurface },
    { INDEX_DrvAssertMode,      (PFN)TsdddAssertMode },
    { INDEX_DrvGetModes,        (PFN)TsdddGetModes },
};

/**
 * @brief DrvEnableDriver of the disconnect display driver.
 */
BOOL
APIENTRY
TsdddEnableDriver(
    _In_ ULONG iEngineVersion,
    _In_ ULONG cj,
    _Inout_updates_bytes_(cj) PDRVENABLEDATA pded)
{
    UNREFERENCED_PARAMETER(iEngineVersion);

    if (cj < sizeof(*pded))
        return FALSE;

    pded->pdrvfn = gTsdddFunctions;
    pded->c = RTL_NUMBER_OF(gTsdddFunctions);
    pded->iDriverVersion = DDI_DRIVER_VERSION_NT5;
    return TRUE;
}
