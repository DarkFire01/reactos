/*
 * COPYRIGHT:        See COPYING in the top level directory
 * PROJECT:          ReactOS kernel
 * PURPOSE:          Support for meta devices
 * FILE:             win32ss/gdi/eng/mdevobj.c
 * PROGRAMER:        Hervé Poussineau
 */

#include <win32k.h>
#define NDEBUG
#include <debug.h>
DBG_DEFAULT_CHANNEL(EngMDev);

PMDEVOBJ gpmdev = NULL; /* FIXME: should be stored in gpDispInfo->pmdev */

VOID
MDEVOBJ_vEnable(
    _Inout_ PMDEVOBJ pmdev)
{
    ULONG i;

    for (i = 0; i < pmdev->cDev; i++)
    {
        PDEVOBJ_vEnableDisplay(pmdev->dev[i].ppdev);
    }
}

BOOL
MDEVOBJ_bDisable(
    _Inout_ PMDEVOBJ pmdev)
{
    BOOL bSuccess = TRUE;
    ULONG i, j;

    for (i = 0; i < pmdev->cDev; i++)
    {
        if (!PDEVOBJ_bDisableDisplay(pmdev->dev[i].ppdev))
        {
            bSuccess = FALSE;
            break;
        }
    }

    if (!bSuccess)
    {
        /* Failed to disable all PDEVs. Reenable those we have disabled */
        for (j = 0; j < i; j++)
        {
            PDEVOBJ_vEnableDisplay(pmdev->dev[j].ppdev);
        }
    }

    return bSuccess;
}

/* Bring-up aid: the first modes of a device, and the ones the size of the mode dxgkrnl gave it */
static
VOID
MDEVOBJ_vLogModes(
    _In_ PGRAPHICS_DEVICE pGraphicsDevice)
{
    PDEVMODEW pdm, pdmConfig = pGraphicsDevice->pdmDisplayConfig;
    ULONG i;

    for (i = 0; (i < pGraphicsDevice->cDevModes) && (pGraphicsDevice->pDevModeList != NULL); i++)
    {
        pdm = pGraphicsDevice->pDevModeList[i].pdm;
        if ((i >= 8) &&
            ((pdmConfig == NULL) ||
             (pdm->dmPelsWidth != pdmConfig->dmPelsWidth) ||
             (pdm->dmPelsHeight != pdmConfig->dmPelsHeight)))
        {
            continue;
        }

        DPRINT1("win32k:   mode %lu: %lux%lux%lu %lu Hz, flags 0x%lx, fields 0x%lx, %u+%u bytes\n",
                i, pdm->dmPelsWidth, pdm->dmPelsHeight, pdm->dmBitsPerPel,
                pdm->dmDisplayFrequency, pdm->dmDisplayFlags, pdm->dmFields,
                pdm->dmSize, pdm->dmDriverExtra);
    }
}

PMDEVOBJ
MDEVOBJ_Create(
    _In_opt_ PUNICODE_STRING pustrDeviceName,
    _In_opt_ PDEVMODEW pdm)
{
    PMDEVOBJ pmdev = NULL;
    PPDEVOBJ ppdev;
    PGRAPHICS_DEVICE pGraphicsDevice;
    DEVMODEW dmDefault;
    PDEVMODEW localPdm;
    ULONG iDevNum = 0;
    ULONG dwAccelerationLevel = 0;
    BOOLEAN bDisplayConfig;

    TRACE("MDEVOBJ_Create('%wZ' '%dx%dx%d (%d Hz)')\n",
        pustrDeviceName,
        pdm ? pdm->dmPelsWidth : 0,
        pdm ? pdm->dmPelsHeight : 0,
        pdm ? pdm->dmBitsPerPel : 0,
        pdm ? pdm->dmDisplayFrequency : 0);

    pmdev = ExAllocatePoolZero(PagedPool, sizeof(MDEVOBJ) + sizeof(MDEVDISPLAY), GDITAG_MDEV);
    if (!pmdev)
    {
        ERR("Failed to allocate memory for MDEV\n");
        return NULL;
    }

    pmdev->cDev = 0;

    /*
     * With a display configuration applied, the desktop is the sources it turned on, each in the
     * mode dxgkrnl gave it, primary first.
     */
    bDisplayConfig = !pustrDeviceName && !pdm && EngpIsDisplayConfigApplied();

    while (TRUE)
    {
        /* Get the right graphics devices: either the specified one, or all of them (one after one) */
        if (pustrDeviceName)
            pGraphicsDevice = (iDevNum == 0) ? EngpFindGraphicsDevice(pustrDeviceName, 0) : NULL;
        else
            pGraphicsDevice = EngpFindGraphicsDevice(NULL, iDevNum);
        iDevNum++;

        if (!pGraphicsDevice)
        {
            TRACE("Done enumeration of graphic devices (DeviceName '%wZ' iDevNum %d)\n", pustrDeviceName, iDevNum);
            break;
        }

        if (!pdm)
        {
            /* No settings requested. Provide nothing and LDEVOBJ_bProbeAndCaptureDevmode
             * will read default settings from registry */
            RtlZeroMemory(&dmDefault, sizeof(dmDefault));
            dmDefault.dmSize = sizeof(dmDefault);
        }

        if (bDisplayConfig && (pGraphicsDevice->pdmDisplayConfig == NULL))
        {
            TRACE("'%S' has no path in the display configuration\n", pGraphicsDevice->szWinDeviceName);
            continue;
        }

        dwAccelerationLevel = EngpGetDisplayDriverAccelerationLevel(pGraphicsDevice);

        /* Get or create a PDEV for these settings */
        if (bDisplayConfig)
        {
            /* The mode is dxgkrnl's, but the driver still gets the device's mode list when it enables */
            if (!LDEVOBJ_bBuildDevmodeList(pGraphicsDevice))
                DPRINT1("win32k: '%S' has no mode list\n", pGraphicsDevice->szWinDeviceName);
            MDEVOBJ_vLogModes(pGraphicsDevice);

            ppdev = PDEVOBJ_Create(pGraphicsDevice,
                                   pGraphicsDevice->pdmDisplayConfig,
                                   dwAccelerationLevel,
                                   LDEV_DEVICE_DISPLAY);
            DPRINT1("win32k: '%S' (%lu modes) -> PDEV %p\n",
                    pGraphicsDevice->szWinDeviceName, pGraphicsDevice->cDevModes, ppdev);
        }
        else if (LDEVOBJ_bProbeAndCaptureDevmode(pGraphicsDevice, pdm ? pdm : &dmDefault, &localPdm, !pdm))
        {
            ppdev = PDEVOBJ_Create(pGraphicsDevice, localPdm, dwAccelerationLevel, LDEV_DEVICE_DISPLAY);
        }
        else
        {
            ppdev = NULL;
        }

        if (ppdev)
        {
            /* Great. We have a found a matching PDEV. Store it in MDEV */
            if (pmdev->cDev >= 1)
            {
                /* We have to reallocate MDEV to add space for the new display */
                PMDEVOBJ pmdevBigger = ExAllocatePoolZero(PagedPool, sizeof(MDEVOBJ) + (pmdev->cDev + 1) * sizeof(MDEVDISPLAY), GDITAG_MDEV);
                if (!pmdevBigger)
                {
                    WARN("Failed to allocate memory for MDEV. Skipping display '%S'\n", pGraphicsDevice->szWinDeviceName);
                    PDEVOBJ_vRelease(ppdev);
                    continue;
                }
                else
                {
                    /* Copy existing data */
                    RtlCopyMemory(pmdevBigger, pmdev, sizeof(MDEVOBJ) + pmdev->cDev * sizeof(MDEVDISPLAY));
                    ExFreePoolWithTag(pmdev, GDITAG_MDEV);
                    pmdev = pmdevBigger;
                }
            }

            /* The reference PDEVOBJ_Create returned is the one the MDEV keeps */
            TRACE("Adding '%S' to MDEV %p\n", pGraphicsDevice->szWinDeviceName, pmdev);
            pmdev->dev[pmdev->cDev].ppdev = ppdev;
            pmdev->cDev++;
        }
        else
        {
            WARN("Failed to add '%S' to MDEV %p\n", pGraphicsDevice->szWinDeviceName, pmdev);
        }
    }

    if (pmdev->cDev == 0)
    {
        DPRINT1("win32k: no display device could be enabled\n");
        MDEVOBJ_vDestroy(pmdev);
        return NULL;
    }

    TRACE("Returning new MDEV %p with %d devices\n", pmdev, pmdev->cDev);
    return pmdev;
}

VOID
MDEVOBJ_vDestroy(
    _Inout_ PMDEVOBJ pmdev)
{
    ULONG i;

    for (i = 0; i < pmdev->cDev; i++)
    {
        PDEVOBJ_vRelease(pmdev->dev[i].ppdev);
    }

    if ((pmdev->cDev > 1) && (pmdev->ppdevGlobal != NULL))
        PDEVOBJ_vRelease(pmdev->ppdevGlobal);

    ExFreePoolWithTag(pmdev, GDITAG_MDEV);
}

/** @brief The rectangle of a display on the desktop. */
static
VOID
MDEVOBJ_vGetDisplayRect(
    _In_ PPDEVOBJ ppdev,
    _Out_ PRECTL prcl)
{
    SIZEL sizl;

    PDEVOBJ_sizl(ppdev, &sizl);
    prcl->left = ppdev->ptlOrigion.x;
    prcl->top = ppdev->ptlOrigion.y;
    prcl->right = prcl->left + sizl.cx;
    prcl->bottom = prcl->top + sizl.cy;
}

/**
 * @brief
 * Puts the displays of an MDEV on the desktop. The primary comes first and sits at the origin,
 * the others where their mode places them relative to it. A display without a place of its own,
 * or one that would overlap another or lie left of or above the primary, goes to the right of
 * the ones placed before it, top aligned.
 */
VOID
MDEVOBJ_vLayout(
    _Inout_ PMDEVOBJ pmdev)
{
    PPDEVOBJ ppdev;
    PDEVMODEW pdm;
    RECTL rcl, rclOther, rclDesktop;
    POINTL ptlPrimary = {0, 0};
    BOOL bPlace;
    ULONG i, j;

    if (pmdev->cDev == 0)
        return;

    /* The primary leads, the global PDEV takes its capabilities from the first display */
    for (i = 1; i < pmdev->cDev; i++)
    {
        ppdev = pmdev->dev[i].ppdev;
        if ((ppdev->pGraphicsDevice != NULL) &&
            (ppdev->pGraphicsDevice->StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE))
        {
            pmdev->dev[i].ppdev = pmdev->dev[0].ppdev;
            pmdev->dev[0].ppdev = ppdev;
            break;
        }
    }

    pdm = pmdev->dev[0].ppdev->pdmwDev;
    if ((pdm != NULL) && (pdm->dmFields & DM_POSITION))
    {
        ptlPrimary.x = pdm->dmPosition.x;
        ptlPrimary.y = pdm->dmPosition.y;
    }

    pmdev->dev[0].ppdev->ptlOrigion.x = 0;
    pmdev->dev[0].ppdev->ptlOrigion.y = 0;
    MDEVOBJ_vGetDisplayRect(pmdev->dev[0].ppdev, &rclDesktop);

    for (i = 1; i < pmdev->cDev; i++)
    {
        ppdev = pmdev->dev[i].ppdev;
        pdm = ppdev->pdmwDev;

        bPlace = (pdm == NULL) || !(pdm->dmFields & DM_POSITION);
        if (!bPlace)
        {
            ppdev->ptlOrigion.x = pdm->dmPosition.x - ptlPrimary.x;
            ppdev->ptlOrigion.y = pdm->dmPosition.y - ptlPrimary.y;
            bPlace = (ppdev->ptlOrigion.x < 0) || (ppdev->ptlOrigion.y < 0);
        }

        if (!bPlace)
        {
            MDEVOBJ_vGetDisplayRect(ppdev, &rcl);
            for (j = 0; (j < i) && !bPlace; j++)
            {
                MDEVOBJ_vGetDisplayRect(pmdev->dev[j].ppdev, &rclOther);
                bPlace = RECTL_bIntersectRect(&rclOther, &rclOther, &rcl);
            }
        }

        if (bPlace)
        {
            ppdev->ptlOrigion.x = rclDesktop.right;
            ppdev->ptlOrigion.y = 0;
        }

        MDEVOBJ_vGetDisplayRect(ppdev, &rcl);
        rclDesktop.left = min(rclDesktop.left, rcl.left);
        rclDesktop.top = min(rclDesktop.top, rcl.top);
        rclDesktop.right = max(rclDesktop.right, rcl.right);
        rclDesktop.bottom = max(rclDesktop.bottom, rcl.bottom);
    }

    for (i = 0; i < pmdev->cDev; i++)
    {
        ppdev = pmdev->dev[i].ppdev;
        DPRINT1("win32k: display %lu '%S' at (%ld,%ld)\n", i,
                (ppdev->pGraphicsDevice != NULL) ? ppdev->pGraphicsDevice->szWinDeviceName : L"",
                ppdev->ptlOrigion.x, ppdev->ptlOrigion.y);
    }
}

/**
 * @brief
 * The rectangle the desktop covers: the union of its displays, in desktop coordinates.
 */
VOID
MDEVOBJ_vGetDesktopRect(
    _In_ PMDEVOBJ pmdev,
    _Out_ PRECTL prcl)
{
    RECTL rcl;
    ULONG i;

    RECTL_vSetEmptyRect(prcl);

    for (i = 0; i < pmdev->cDev; i++)
    {
        MDEVOBJ_vGetDisplayRect(pmdev->dev[i].ppdev, &rcl);
        if (i == 0)
        {
            *prcl = rcl;
            continue;
        }

        prcl->left = min(prcl->left, rcl.left);
        prcl->top = min(prcl->top, rcl.top);
        prcl->right = max(prcl->right, rcl.right);
        prcl->bottom = max(prcl->bottom, rcl.bottom);
    }
}

/** @brief How many references an MDEV holds on a PDEV, one per display and one for its meta device. */
static
LONG
MDEVOBJ_lHolds(
    _In_ PMDEVOBJ pmdev,
    _In_ PPDEVOBJ ppdev)
{
    LONG lHolds = 0;
    ULONG i;

    for (i = 0; i < pmdev->cDev; i++)
    {
        if (pmdev->dev[i].ppdev == ppdev)
            lHolds++;
    }

    if ((pmdev->cDev > 1) && (pmdev->ppdevGlobal == ppdev))
        lHolds++;

    return lHolds;
}

static
VOID
MDEVOBJ_vExchangePdevs(
    _Inout_ PMDEVOBJ pmdev,
    _In_ PPDEVOBJ ppdev1,
    _In_ PPDEVOBJ ppdev2)
{
    ULONG i;

    for (i = 0; i < pmdev->cDev; i++)
    {
        if (pmdev->dev[i].ppdev == ppdev1)
            pmdev->dev[i].ppdev = ppdev2;
        else if (pmdev->dev[i].ppdev == ppdev2)
            pmdev->dev[i].ppdev = ppdev1;
    }

    if (pmdev->ppdevGlobal == ppdev1)
        pmdev->ppdevGlobal = ppdev2;
    else if (pmdev->ppdevGlobal == ppdev2)
        pmdev->ppdevGlobal = ppdev1;
}

/**
 * @brief
 * Moves the desktop from one MDEV to another, whether either spans one display or several. The
 * PDEV every DC holds stays the desktop's and takes over the driver instance of the new global
 * PDEV; that PDEV gets the old instance. Both MDEVs then name each driver instance by the PDEV
 * that now holds it, so the old MDEV can be destroyed with what the desktop left behind.
 */
VOID
MDEVOBJ_vSwitch(
    _Inout_ PMDEVOBJ pmdevOld,
    _Inout_ PMDEVOBJ pmdevNew)
{
    PPDEVOBJ ppdevLive = pmdevOld->ppdevGlobal;
    PPDEVOBJ ppdevNext = pmdevNew->ppdevGlobal;
    LONG lMove, i;

    ASSERT(ppdevLive != ppdevNext);

    /* What the MDEVs hold on one PDEV they hold on the other afterwards */
    lMove = MDEVOBJ_lHolds(pmdevOld, ppdevNext) + MDEVOBJ_lHolds(pmdevNew, ppdevNext) -
            MDEVOBJ_lHolds(pmdevOld, ppdevLive) - MDEVOBJ_lHolds(pmdevNew, ppdevLive);

    PDEVOBJ_vSwitchGraphicsDevice(ppdevLive, ppdevNext);

    MDEVOBJ_vExchangePdevs(pmdevOld, ppdevLive, ppdevNext);
    MDEVOBJ_vExchangePdevs(pmdevNew, ppdevLive, ppdevNext);

    /* Take the new references before dropping the old ones, so neither PDEV goes away here */
    for (i = 0; i < lMove; i++)
        PDEVOBJ_vReference(ppdevLive);
    for (i = 0; i < -lMove; i++)
        PDEVOBJ_vReference(ppdevNext);
    for (i = 0; i < lMove; i++)
        PDEVOBJ_vRelease(ppdevNext);
    for (i = 0; i < -lMove; i++)
        PDEVOBJ_vRelease(ppdevLive);
}
