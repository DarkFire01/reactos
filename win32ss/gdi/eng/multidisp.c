/*
* PROJECT:     ReactOS Win32k subsystem
* LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
* FILE:        win32ss/gdi/eng/multidisp.c
* PURPOSE:     Multi-Display driver
* PROGRAMMERS: Copyright 2021 Timo Kreuzer (timo.kreuzer@reactos.org)
*/

/*
 * The desktop PDEV of a desktop that spans several displays. Its surface covers the virtual
 * screen and keeps no bits of its own: every call is handed to the surface of each display it
 * touches, moved into that display's coordinates and clipped to it. A display whose driver does
 * not hook a call gets the Eng function on its own surface, the same as when it is alone.
 */

/* INCLUDES *******************************************************************/

#include <win32k.h>
#undef XFORMOBJ
#define NDEBUG
#include <debug.h>

/* What the meta surface hooks. Every call that can reach it has to be forwarded */
#define MULTI_SURFACE_HOOKS     (HOOK_BITBLT | HOOK_STRETCHBLT | HOOK_TEXTOUT | HOOK_PAINT |      \
                                 HOOK_STROKEPATH | HOOK_FILLPATH | HOOK_STROKEANDFILLPATH |       \
                                 HOOK_LINETO | HOOK_COPYBITS | HOOK_STRETCHBLTROP |               \
                                 HOOK_TRANSPARENTBLT | HOOK_ALPHABLEND | HOOK_GRADIENTFILL)

/* Capabilities that only make sense for a single physical display */
#define MULTI_SINGLE_DEVICE_CAPS (GCAPS_ASYNCCHANGE | GCAPS_ASYNCMOVE | GCAPS_PANNING)

#define MULTI_NO_DISPLAY        ((ULONG)-1)

typedef struct _MULTI_DISPLAY
{
    PPDEVOBJ ppdev;             /* Referenced for as long as the meta PDEV exists */
    RECTL rclDisplay;           /* Where the display sits on the meta surface */
} MULTI_DISPLAY, *PMULTI_DISPLAY;

typedef struct _MULTI_PDEV
{
    HDEV hdev;
    HSURF hsurf;
    SURFOBJ *pso;
    HPALETTE hpal;
    ULONG iBitmapFormat;
    RECTL rclVirtual;           /* The meta surface in desktop coordinates */
    ULONG iPointerDisplay;      /* The display showing the pointer */
    ULONG cDisplays;
    MULTI_DISPLAY aDisplays[ANYSIZE_ARRAY];
} MULTI_PDEV, *PMULTI_PDEV;

/* One display a drawing call lands on, with the clipping and offset it needs there */
typedef struct _MULTI_TARGET
{
    PMULTI_PDEV pmpdev;
    CLIPOBJ *pcoMeta;
    RECTL rclDraw;
    ULONG iNext;
    BOOL bClip;
    PPDEVOBJ ppdevLocked;

    PMULTI_DISPLAY pDisplay;
    SURFOBJ *pso;
    CLIPOBJ *pco;
    POINTL ptlOffset;           /* Added to meta coordinates gives display coordinates */
    RECTL rclVisible;           /* The part of rclDraw on this display, meta coordinates */
    XCLIPOBJ xco;
} MULTI_TARGET, *PMULTI_TARGET;

/* A pattern brush realized for the meta surface, while one display draws with it */
typedef struct _MULTI_BRUSH
{
    EBRUSHOBJ *pebo;
    SURFACE *psurfTrg;
    PVOID pvRbrush;
} MULTI_BRUSH, *PMULTI_BRUSH;

/* HELPERS ********************************************************************/

static
BOOL
MultiIsMetaSurface(
    _In_ SURFOBJ *pso)
{
    if ((pso->iType != STYPE_DEVICE) || (pso->hdev == NULL))
        return FALSE;

    if (!(GDIDEV(pso)->flFlags & PDEV_META_DEVICE))
        return FALSE;

    return (pso->dhsurf == (DHSURF)pso->dhpdev);
}

static
BOOL
MultiIsDisplayActive(
    _In_ PMULTI_DISPLAY pDisplay)
{
    if (pDisplay->ppdev->pSurface == NULL)
        return FALSE;

    return !(pDisplay->ppdev->flFlags & PDEV_DISABLED);
}

static
SURFOBJ*
MultiDisplaySurface(
    _In_ PMULTI_DISPLAY pDisplay)
{
    return &pDisplay->ppdev->pSurface->SurfObj;
}

static
VOID
MultiUnionRect(
    _Inout_ PRECTL prclDst,
    _In_ const RECTL *prcl)
{
    prclDst->left = min(prclDst->left, prcl->left);
    prclDst->top = min(prclDst->top, prcl->top);
    prclDst->right = max(prclDst->right, prcl->right);
    prclDst->bottom = max(prclDst->bottom, prcl->bottom);
}

/**
 * @brief Build the clipping a display gets: the caller's clip limited to a rectangle, moved into
 *        the display's coordinates.
 *
 * @return FALSE when nothing of the clip is left.
 */
static
BOOL
MultiClipInit(
    _Out_ XCLIPOBJ *pxco,
    _In_opt_ CLIPOBJ *pco,
    _In_ const RECTL *prclLimit,
    _In_ const POINTL *pptlOffset)
{
    RECTL arclLocal[ENUM_RECT_LIMIT];
    RECT_ENUM RectEnum;
    PRECTL prclList = arclLocal, prclNew;
    ULONG cRects = 0, cMax = ARRAYSIZE(arclLocal), i;
    RECTL rclBounds, rcl;
    BOOL bMore;

    RtlZeroMemory(pxco, sizeof(*pxco));
    IntEngInitClipObj(pxco);

    if ((pco == NULL) || (pco->iDComplexity != DC_COMPLEX))
    {
        rclBounds = *prclLimit;
        RECTL_vOffsetRect(&rclBounds, pptlOffset->x, pptlOffset->y);
        IntEngUpdateClipRegion(pxco, 1, &rclBounds, &rclBounds);
        return TRUE;
    }

    RECTL_vSetEmptyRect(&rclBounds);

    CLIPOBJ_cEnumStart(pco, FALSE, CT_RECTANGLES, CD_ANY, 0);
    do
    {
        RectEnum.c = 0;
        bMore = CLIPOBJ_bEnum(pco, sizeof(RectEnum), (PULONG)&RectEnum);

        for (i = 0; i < RectEnum.c; i++)
        {
            if (!RECTL_bIntersectRect(&rcl, &RectEnum.arcl[i], prclLimit))
                continue;

            if (cRects == cMax)
            {
                prclNew = ExAllocatePoolWithTag(PagedPool, 2 * cMax * sizeof(*prclNew), GDITAG_CLIPOBJ);
                if (prclNew == NULL)
                {
                    if (prclList != arclLocal)
                        ExFreePoolWithTag(prclList, GDITAG_CLIPOBJ);
                    return FALSE;
                }

                RtlCopyMemory(prclNew, prclList, cRects * sizeof(*prclNew));
                if (prclList != arclLocal)
                    ExFreePoolWithTag(prclList, GDITAG_CLIPOBJ);
                prclList = prclNew;
                cMax *= 2;
            }

            RECTL_vOffsetRect(&rcl, pptlOffset->x, pptlOffset->y);
            if (cRects == 0)
                rclBounds = rcl;
            else
                MultiUnionRect(&rclBounds, &rcl);

            prclList[cRects++] = rcl;
        }
    } while (bMore);

    if (cRects != 0)
        IntEngUpdateClipRegion(pxco, cRects, prclList, &rclBounds);

    if (prclList != arclLocal)
        ExFreePoolWithTag(prclList, GDITAG_CLIPOBJ);

    return (cRects != 0);
}

static
VOID
MultiTargetRelease(
    _Inout_ PMULTI_TARGET pmt)
{
    if (pmt->bClip)
    {
        IntEngFreeClipResources(&pmt->xco);
        pmt->bClip = FALSE;
    }

    if (pmt->ppdevLocked != NULL)
    {
        EngReleaseSemaphore(pmt->ppdevLocked->hsemDevLock);
        pmt->ppdevLocked = NULL;
    }
}

/**
 * @brief Start walking the displays a drawing call touches.
 *
 * @param prclDraw The area the call draws to in meta coordinates, NULL for all of it.
 */
static
VOID
MultiTargetInit(
    _Out_ PMULTI_TARGET pmt,
    _In_ PMULTI_PDEV pmpdev,
    _In_opt_ CLIPOBJ *pco,
    _In_opt_ const RECTL *prclDraw)
{
    RtlZeroMemory(pmt, sizeof(*pmt));
    pmt->pmpdev = pmpdev;
    pmt->pcoMeta = pco;

    if (prclDraw != NULL)
    {
        pmt->rclDraw = *prclDraw;
        RECTL_vMakeWellOrdered(&pmt->rclDraw);
    }
    else
    {
        RECTL_vSetRect(&pmt->rclDraw, 0, 0,
                       pmpdev->rclVirtual.right - pmpdev->rclVirtual.left,
                       pmpdev->rclVirtual.bottom - pmpdev->rclVirtual.top);
    }

    if ((pco != NULL) && (pco->iDComplexity != DC_TRIVIAL) &&
        !RECTL_bIntersectRect(&pmt->rclDraw, &pmt->rclDraw, &pco->rclBounds))
    {
        pmt->iNext = pmpdev->cDisplays;
    }
}

/**
 * @brief Move on to the next display the call lands on, with its device lock held.
 *
 * @return FALSE once every display was handed out.
 */
static
BOOL
MultiTargetNext(
    _Inout_ PMULTI_TARGET pmt)
{
    PMULTI_DISPLAY pDisplay;

    MultiTargetRelease(pmt);

    for (; pmt->iNext < pmt->pmpdev->cDisplays; pmt->iNext++)
    {
        pDisplay = &pmt->pmpdev->aDisplays[pmt->iNext];
        if (!MultiIsDisplayActive(pDisplay))
            continue;

        if (!RECTL_bIntersectRect(&pmt->rclVisible, &pmt->rclDraw, &pDisplay->rclDisplay))
            continue;

        pmt->ptlOffset.x = -pDisplay->rclDisplay.left;
        pmt->ptlOffset.y = -pDisplay->rclDisplay.top;

        if (!MultiClipInit(&pmt->xco, pmt->pcoMeta, &pmt->rclVisible, &pmt->ptlOffset))
            continue;

        pmt->bClip = TRUE;
        pmt->pco = (CLIPOBJ *)&pmt->xco;
        pmt->pDisplay = pDisplay;
        pmt->pso = MultiDisplaySurface(pDisplay);

        EngAcquireSemaphore(pDisplay->ppdev->hsemDevLock);
        pmt->ppdevLocked = pDisplay->ppdev;

        pmt->iNext++;
        return TRUE;
    }

    return FALSE;
}

static
VOID
MultiOffsetPoint(
    _Out_ PPOINTL pptlDst,
    _In_opt_ const POINTL *pptlSrc,
    _In_ const POINTL *pptlOffset)
{
    if (pptlSrc == NULL)
    {
        pptlDst->x = pptlOffset->x;
        pptlDst->y = pptlOffset->y;
        return;
    }

    pptlDst->x = pptlSrc->x + pptlOffset->x;
    pptlDst->y = pptlSrc->y + pptlOffset->y;
}

/**
 * @brief Let a display realize a pattern brush for itself. The brush stays realized for the meta
 *        surface; what the display realizes is dropped again in MultiBrushRestore.
 */
static
VOID
MultiBrushSelect(
    _Out_ PMULTI_BRUSH pmb,
    _Inout_opt_ BRUSHOBJ *pbo,
    _In_ SURFOBJ *pso)
{
    pmb->pebo = NULL;

    if ((pbo == NULL) || (pbo->iSolidColor != 0xFFFFFFFF))
        return;

    pmb->pebo = CONTAINING_RECORD(pbo, EBRUSHOBJ, BrushObject);
    pmb->psurfTrg = pmb->pebo->psurfTrg;
    pmb->pvRbrush = pbo->pvRbrush;

    pmb->pebo->psurfTrg = CONTAINING_RECORD(pso, SURFACE, SurfObj);
    pbo->pvRbrush = NULL;
}

static
VOID
MultiBrushRestore(
    _Inout_ PMULTI_BRUSH pmb)
{
    BRUSHOBJ *pbo;

    if (pmb->pebo == NULL)
        return;

    pbo = &pmb->pebo->BrushObject;
    if (pbo->pvRbrush != NULL)
        EngFreeMem(pbo->pvRbrush);

    pbo->pvRbrush = pmb->pvRbrush;
    pmb->pebo->psurfTrg = pmb->psurfTrg;
    pmb->pebo = NULL;
}

/** @brief SRCCOPY into a display, the way GDI copies to that display on its own. */
static
BOOL
MultiCopyToDisplay(
    _Inout_ SURFOBJ *psoDisplay,
    _In_ SURFOBJ *psoSrc,
    _In_opt_ CLIPOBJ *pco,
    _In_opt_ XLATEOBJ *pxlo,
    _In_ RECTL *prclTrg,
    _In_ POINTL *pptlSrc)
{
    SURFACE *psurf = CONTAINING_RECORD(psoDisplay, SURFACE, SurfObj);

    if ((psurf->flags & HOOK_COPYBITS) && (GDIDEVFUNCS(psoDisplay).CopyBits != NULL))
        return GDIDEVFUNCS(psoDisplay).CopyBits(psoDisplay, psoSrc, pco, pxlo, prclTrg, pptlSrc);

    return IntEngBitBlt(psoDisplay, psoSrc, NULL, pco, pxlo, prclTrg, pptlSrc,
                        NULL, NULL, NULL, ROP4_SRCCOPY);
}

/** @brief SRCCOPY out of a display into a bitmap, or within the same display. */
static
BOOL
MultiCopyFromDisplay(
    _Inout_ SURFOBJ *psoTrg,
    _In_ SURFOBJ *psoDisplay,
    _In_opt_ CLIPOBJ *pco,
    _In_opt_ XLATEOBJ *pxlo,
    _In_ RECTL *prclTrg,
    _In_ POINTL *pptlSrc)
{
    SURFACE *psurf = CONTAINING_RECORD(psoDisplay, SURFACE, SurfObj);

    if ((psurf->flags & HOOK_COPYBITS) && (GDIDEVFUNCS(psoDisplay).CopyBits != NULL))
        return GDIDEVFUNCS(psoDisplay).CopyBits(psoTrg, psoDisplay, pco, pxlo, prclTrg, pptlSrc);

    return IntEngBitBlt(psoTrg, psoDisplay, NULL, pco, pxlo, prclTrg, pptlSrc,
                        NULL, NULL, NULL, ROP4_SRCCOPY);
}

/**
 * @brief Copy part of the meta surface into a new bitmap in its format, for calls that read the
 *        screen in a way no single display can serve. Area no display covers stays black.
 *
 * @param prclSrc Well ordered, meta coordinates.
 */
static
SURFOBJ*
MultiSnapshot(
    _In_ PMULTI_PDEV pmpdev,
    _In_ const RECTL *prclSrc)
{
    PMULTI_DISPLAY pDisplay;
    SURFOBJ *psoTemp, *psoDisplay;
    HBITMAP hbm;
    SIZEL sizl;
    RECTL rcl, rclTrg;
    POINTL ptlSrc;
    ULONG i;

    sizl.cx = prclSrc->right - prclSrc->left;
    sizl.cy = prclSrc->bottom - prclSrc->top;
    if ((sizl.cx <= 0) || (sizl.cy <= 0))
        return NULL;

    hbm = EngCreateBitmap(sizl,
                          WIDTH_BYTES_ALIGN32(sizl.cx, BitsPerFormat(pmpdev->iBitmapFormat)),
                          pmpdev->iBitmapFormat,
                          BMF_TOPDOWN,
                          NULL);
    if (hbm == NULL)
    {
        DPRINT1("MultiSnapshot: no %ldx%ld bitmap\n", sizl.cx, sizl.cy);
        return NULL;
    }

    psoTemp = EngLockSurface((HSURF)hbm);
    if (psoTemp == NULL)
    {
        EngDeleteSurface((HSURF)hbm);
        return NULL;
    }

    /* The bits are the meta surface's, so the translation GDI built for it still applies */
    SURFACE_vSetPalette(CONTAINING_RECORD(psoTemp, SURFACE, SurfObj),
                        CONTAINING_RECORD(pmpdev->pso, SURFACE, SurfObj)->ppal);

    for (i = 0; i < pmpdev->cDisplays; i++)
    {
        pDisplay = &pmpdev->aDisplays[i];
        if (!MultiIsDisplayActive(pDisplay))
            continue;

        if (!RECTL_bIntersectRect(&rcl, prclSrc, &pDisplay->rclDisplay))
            continue;

        rclTrg = rcl;
        RECTL_vOffsetRect(&rclTrg, -prclSrc->left, -prclSrc->top);
        ptlSrc.x = rcl.left - pDisplay->rclDisplay.left;
        ptlSrc.y = rcl.top - pDisplay->rclDisplay.top;

        psoDisplay = MultiDisplaySurface(pDisplay);
        EngAcquireSemaphore(pDisplay->ppdev->hsemDevLock);
        MultiCopyFromDisplay(psoTemp, psoDisplay, NULL, NULL, &rclTrg, &ptlSrc);
        EngReleaseSemaphore(pDisplay->ppdev->hsemDevLock);
    }

    return psoTemp;
}

static
VOID
MultiSnapshotFree(
    _In_ SURFOBJ *psoTemp)
{
    HSURF hsurf = psoTemp->hsurf;

    EngUnlockSurface(psoTemp);
    EngDeleteSurface(hsurf);
}

/**
 * @brief Turn a source rectangle on the meta surface into one in a snapshot of it, so a stretching
 *        call can read the screen. The rectangle keeps its orientation.
 *
 * @return The snapshot, NULL when the source is not the meta surface or no snapshot could be made.
 */
static
SURFOBJ*
MultiSnapshotSource(
    _In_ PMULTI_PDEV pmpdev,
    _In_opt_ SURFOBJ *psoSrc,
    _In_ const RECTL *prclSrc,
    _Out_ PRECTL prclSnapshot)
{
    SURFOBJ *psoTemp;
    RECTL rcl;

    *prclSnapshot = *prclSrc;

    if ((psoSrc == NULL) || !MultiIsMetaSurface(psoSrc))
        return NULL;

    rcl = *prclSrc;
    RECTL_vMakeWellOrdered(&rcl);

    psoTemp = MultiSnapshot(pmpdev, &rcl);
    if (psoTemp != NULL)
        RECTL_vOffsetRect(prclSnapshot, -rcl.left, -rcl.top);

    return psoTemp;
}

/* BLITS **********************************************************************/

/** @brief A blit onto the meta surface from a bitmap, a snapshot or no source at all. */
static
BOOL
MultiBltToScreen(
    _In_ PMULTI_PDEV pmpdev,
    _In_opt_ SURFOBJ *psoSrc,
    _In_opt_ SURFOBJ *psoMask,
    _In_opt_ CLIPOBJ *pco,
    _In_opt_ XLATEOBJ *pxlo,
    _In_ RECTL *prclTrg,
    _In_opt_ POINTL *pptlSrc,
    _In_opt_ POINTL *pptlMask,
    _In_opt_ BRUSHOBJ *pbo,
    _In_opt_ POINTL *pptlBrush,
    _In_ ROP4 rop4)
{
    MULTI_TARGET mt;
    MULTI_BRUSH mb;
    RECTL rclTrg;
    POINTL ptlSrc = {0, 0}, ptlMask = {0, 0}, ptlBrush, ptlShift;
    BOOL bResult = TRUE, bFlipped;

    bFlipped = (prclTrg->left > prclTrg->right) || (prclTrg->top > prclTrg->bottom);

    MultiTargetInit(&mt, pmpdev, pco, prclTrg);
    while (MultiTargetNext(&mt))
    {
        /* A mirrored blit keeps its rectangle whole, the clip keeps it on the display */
        if (bFlipped)
        {
            rclTrg = *prclTrg;
            ptlShift.x = 0;
            ptlShift.y = 0;
        }
        else
        {
            rclTrg = mt.rclVisible;
            ptlShift.x = rclTrg.left - prclTrg->left;
            ptlShift.y = rclTrg.top - prclTrg->top;
        }

        if (pptlSrc != NULL)
            MultiOffsetPoint(&ptlSrc, pptlSrc, &ptlShift);
        if (pptlMask != NULL)
            MultiOffsetPoint(&ptlMask, pptlMask, &ptlShift);

        RECTL_vOffsetRect(&rclTrg, mt.ptlOffset.x, mt.ptlOffset.y);
        MultiOffsetPoint(&ptlBrush, pptlBrush, &mt.ptlOffset);

        MultiBrushSelect(&mb, pbo, mt.pso);

        if ((rop4 == ROP4_SRCCOPY) && (psoSrc != NULL) && (psoMask == NULL))
        {
            bResult &= MultiCopyToDisplay(mt.pso, psoSrc, mt.pco, pxlo, &rclTrg, &ptlSrc);
        }
        else
        {
            bResult &= IntEngBitBlt(mt.pso,
                                    psoSrc,
                                    psoMask,
                                    mt.pco,
                                    pxlo,
                                    &rclTrg,
                                    (psoSrc != NULL) ? &ptlSrc : NULL,
                                    (pptlMask != NULL) ? &ptlMask : NULL,
                                    pbo,
                                    &ptlBrush,
                                    rop4);
        }

        MultiBrushRestore(&mb);
    }
    MultiTargetRelease(&mt);

    return bResult;
}

/** @brief A blit from the meta surface into a bitmap. */
static
BOOL
MultiBltFromScreen(
    _Inout_ SURFOBJ *psoTrg,
    _In_ SURFOBJ *psoSrc,
    _In_opt_ SURFOBJ *psoMask,
    _In_opt_ CLIPOBJ *pco,
    _In_opt_ XLATEOBJ *pxlo,
    _In_ RECTL *prclTrg,
    _In_ POINTL *pptlSrc,
    _In_opt_ POINTL *pptlMask,
    _In_opt_ BRUSHOBJ *pbo,
    _In_opt_ POINTL *pptlBrush,
    _In_ ROP4 rop4)
{
    PMULTI_PDEV pmpdev = (PMULTI_PDEV)psoSrc->dhpdev;
    PMULTI_DISPLAY pDisplay;
    SURFOBJ *psoDisplay, *psoTemp;
    RECTL rclSrc, rcl, rclTrg;
    POINTL ptlSrc, ptlMask = {0, 0}, ptlZero = {0, 0};
    BOOL bResult = TRUE;
    ULONG i;

    rclSrc.left = pptlSrc->x;
    rclSrc.top = pptlSrc->y;
    rclSrc.right = rclSrc.left + abs(prclTrg->right - prclTrg->left);
    rclSrc.bottom = rclSrc.top + abs(prclTrg->bottom - prclTrg->top);

    /* A mirrored copy reads the whole source first */
    if ((prclTrg->left > prclTrg->right) || (prclTrg->top > prclTrg->bottom))
    {
        psoTemp = MultiSnapshot(pmpdev, &rclSrc);
        if (psoTemp == NULL)
            return FALSE;

        bResult = IntEngBitBlt(psoTrg, psoTemp, psoMask, pco, pxlo, prclTrg, &ptlZero,
                               pptlMask, pbo, pptlBrush, rop4);
        MultiSnapshotFree(psoTemp);
        return bResult;
    }

    for (i = 0; i < pmpdev->cDisplays; i++)
    {
        pDisplay = &pmpdev->aDisplays[i];
        if (!MultiIsDisplayActive(pDisplay))
            continue;

        if (!RECTL_bIntersectRect(&rcl, &rclSrc, &pDisplay->rclDisplay))
            continue;

        rclTrg.left = prclTrg->left + (rcl.left - rclSrc.left);
        rclTrg.top = prclTrg->top + (rcl.top - rclSrc.top);
        rclTrg.right = rclTrg.left + (rcl.right - rcl.left);
        rclTrg.bottom = rclTrg.top + (rcl.bottom - rcl.top);

        if ((pco != NULL) && (pco->iDComplexity != DC_TRIVIAL) &&
            !RECTL_bIntersectRect(&rclTrg, &rclTrg, &pco->rclBounds))
        {
            continue;
        }

        /* Clipping may have moved the target, the source follows it */
        ptlSrc.x = rclSrc.left + (rclTrg.left - prclTrg->left) - pDisplay->rclDisplay.left;
        ptlSrc.y = rclSrc.top + (rclTrg.top - prclTrg->top) - pDisplay->rclDisplay.top;
        if (pptlMask != NULL)
        {
            ptlMask.x = pptlMask->x + (rclTrg.left - prclTrg->left);
            ptlMask.y = pptlMask->y + (rclTrg.top - prclTrg->top);
        }

        psoDisplay = MultiDisplaySurface(pDisplay);
        EngAcquireSemaphore(pDisplay->ppdev->hsemDevLock);

        if ((rop4 == ROP4_SRCCOPY) && (psoMask == NULL))
        {
            bResult &= MultiCopyFromDisplay(psoTrg, psoDisplay, pco, pxlo, &rclTrg, &ptlSrc);
        }
        else
        {
            bResult &= IntEngBitBlt(psoTrg, psoDisplay, psoMask, pco, pxlo, &rclTrg, &ptlSrc,
                                    (pptlMask != NULL) ? &ptlMask : NULL, pbo, pptlBrush, rop4);
        }

        EngReleaseSemaphore(pDisplay->ppdev->hsemDevLock);
    }

    return bResult;
}

/**
 * @brief Does a screen to screen blit read any display other than the one it writes? Such a blit
 *        is done through a snapshot, so it reads everything before it writes anything.
 */
static
BOOL
MultiIsCrossDisplayBlt(
    _In_ PMULTI_PDEV pmpdev,
    _In_opt_ CLIPOBJ *pco,
    _In_ const RECTL *prclTrg,
    _In_ const POINTL *pptlSrc)
{
    RECTL rclTrg, rclSrc, rcl;
    LONG dx, dy;
    ULONG i, j;

    dx = pptlSrc->x - prclTrg->left;
    dy = pptlSrc->y - prclTrg->top;

    rclTrg = *prclTrg;
    if ((pco != NULL) && (pco->iDComplexity != DC_TRIVIAL) &&
        !RECTL_bIntersectRect(&rclTrg, &rclTrg, &pco->rclBounds))
    {
        return FALSE;
    }

    for (i = 0; i < pmpdev->cDisplays; i++)
    {
        if (!RECTL_bIntersectRect(&rclSrc, &rclTrg, &pmpdev->aDisplays[i].rclDisplay))
            continue;

        RECTL_vOffsetRect(&rclSrc, dx, dy);

        for (j = 0; j < pmpdev->cDisplays; j++)
        {
            if ((j != i) && RECTL_bIntersectRect(&rcl, &rclSrc, &pmpdev->aDisplays[j].rclDisplay))
                return TRUE;
        }
    }

    return FALSE;
}

/** @brief A blit from the meta surface onto itself. */
static
BOOL
MultiBltScreenToScreen(
    _In_ PMULTI_PDEV pmpdev,
    _In_opt_ SURFOBJ *psoMask,
    _In_opt_ CLIPOBJ *pco,
    _In_opt_ XLATEOBJ *pxlo,
    _In_ RECTL *prclTrg,
    _In_ POINTL *pptlSrc,
    _In_opt_ POINTL *pptlMask,
    _In_opt_ BRUSHOBJ *pbo,
    _In_opt_ POINTL *pptlBrush,
    _In_ ROP4 rop4)
{
    MULTI_TARGET mt;
    MULTI_BRUSH mb;
    SURFOBJ *psoTemp;
    RECTL rclSrc, rclTrg;
    POINTL ptlSrc, ptlMask = {0, 0}, ptlBrush, ptlZero = {0, 0};
    BOOL bResult = TRUE;

    if ((prclTrg->left > prclTrg->right) || (prclTrg->top > prclTrg->bottom) ||
        MultiIsCrossDisplayBlt(pmpdev, pco, prclTrg, pptlSrc))
    {
        rclSrc.left = pptlSrc->x;
        rclSrc.top = pptlSrc->y;
        rclSrc.right = rclSrc.left + abs(prclTrg->right - prclTrg->left);
        rclSrc.bottom = rclSrc.top + abs(prclTrg->bottom - prclTrg->top);

        psoTemp = MultiSnapshot(pmpdev, &rclSrc);
        if (psoTemp == NULL)
            return FALSE;

        bResult = MultiBltToScreen(pmpdev, psoTemp, psoMask, pco, pxlo, prclTrg, &ptlZero,
                                   pptlMask, pbo, pptlBrush, rop4);
        MultiSnapshotFree(psoTemp);
        return bResult;
    }

    /* Every display copies within itself, and the display driver handles the overlap */
    MultiTargetInit(&mt, pmpdev, pco, prclTrg);
    while (MultiTargetNext(&mt))
    {
        rclTrg = mt.rclVisible;
        ptlSrc.x = pptlSrc->x + (rclTrg.left - prclTrg->left) + mt.ptlOffset.x;
        ptlSrc.y = pptlSrc->y + (rclTrg.top - prclTrg->top) + mt.ptlOffset.y;
        if (pptlMask != NULL)
        {
            ptlMask.x = pptlMask->x + (rclTrg.left - prclTrg->left);
            ptlMask.y = pptlMask->y + (rclTrg.top - prclTrg->top);
        }

        RECTL_vOffsetRect(&rclTrg, mt.ptlOffset.x, mt.ptlOffset.y);
        MultiOffsetPoint(&ptlBrush, pptlBrush, &mt.ptlOffset);

        MultiBrushSelect(&mb, pbo, mt.pso);

        if ((rop4 == ROP4_SRCCOPY) && (psoMask == NULL))
        {
            bResult &= MultiCopyFromDisplay(mt.pso, mt.pso, mt.pco, pxlo, &rclTrg, &ptlSrc);
        }
        else
        {
            bResult &= IntEngBitBlt(mt.pso, mt.pso, psoMask, mt.pco, pxlo, &rclTrg, &ptlSrc,
                                    (pptlMask != NULL) ? &ptlMask : NULL, pbo, &ptlBrush, rop4);
        }

        MultiBrushRestore(&mb);
    }
    MultiTargetRelease(&mt);

    return bResult;
}

BOOL
APIENTRY
MultiBitBlt(
    _Inout_ SURFOBJ *psoTrg,
    _In_opt_ SURFOBJ *psoSrc,
    _In_opt_ SURFOBJ *psoMask,
    _In_ CLIPOBJ *pco,
    _In_opt_ XLATEOBJ *pxlo,
    _In_ RECTL *prclTrg,
    _In_opt_ POINTL *pptlSrc,
    _In_opt_ POINTL *pptlMask,
    _In_opt_ BRUSHOBJ *pbo,
    _In_opt_ POINTL *pptlBrush,
    _In_ ROP4 rop4)
{
    BOOL bSrcMeta;

    if (!ROP4_USES_SOURCE(rop4))
        psoSrc = NULL;

    bSrcMeta = (psoSrc != NULL) && (pptlSrc != NULL) && MultiIsMetaSurface(psoSrc);

    if (!MultiIsMetaSurface(psoTrg))
    {
        if (!bSrcMeta)
            return FALSE;

        return MultiBltFromScreen(psoTrg, psoSrc, psoMask, pco, pxlo, prclTrg, pptlSrc,
                                  pptlMask, pbo, pptlBrush, rop4);
    }

    if (bSrcMeta)
    {
        return MultiBltScreenToScreen((PMULTI_PDEV)psoTrg->dhpdev, psoMask, pco, pxlo, prclTrg,
                                      pptlSrc, pptlMask, pbo, pptlBrush, rop4);
    }

    return MultiBltToScreen((PMULTI_PDEV)psoTrg->dhpdev, psoSrc, psoMask, pco, pxlo, prclTrg,
                            pptlSrc, pptlMask, pbo, pptlBrush, rop4);
}

BOOL
APIENTRY
MultiCopyBits(
    _Inout_ SURFOBJ *psoTrg,
    _In_opt_ SURFOBJ *psoSrc,
    _In_ CLIPOBJ *pco,
    _In_opt_ XLATEOBJ *pxlo,
    _In_ RECTL *prclTrg,
    _In_opt_ POINTL *pptlSrc)
{
    return MultiBitBlt(psoTrg, psoSrc, NULL, pco, pxlo, prclTrg, pptlSrc,
                       NULL, NULL, NULL, ROP4_SRCCOPY);
}

BOOL
APIENTRY
MultiStretchBltROP(
    _Inout_ SURFOBJ *psoDest,
    _In_opt_ SURFOBJ *psoSrc,
    _In_opt_ SURFOBJ *psoMask,
    _In_opt_ CLIPOBJ *pco,
    _In_opt_ XLATEOBJ *pxlo,
    _In_opt_ COLORADJUSTMENT *pca,
    _In_opt_ POINTL *pptlHTOrg,
    _In_ RECTL *prclDest,
    _In_ RECTL *prclSrc,
    _In_opt_ POINTL *pptlMask,
    _In_ ULONG iMode,
    _In_opt_ BRUSHOBJ *pbo,
    _In_ DWORD rop4)
{
    PMULTI_PDEV pmpdev;
    MULTI_TARGET mt;
    MULTI_BRUSH mb;
    SURFOBJ *psoTemp;
    RECTL rclSrc, rclSrcCall, rclDest;
    POINTL ptlHTOrg;
    BOOL bResult = TRUE;

    UNREFERENCED_PARAMETER(iMode);

    if (!MultiIsMetaSurface(psoDest))
        return FALSE;

    pmpdev = (PMULTI_PDEV)psoDest->dhpdev;

    psoTemp = NULL;
    rclSrc = *prclSrc;
    if (ROP4_USES_SOURCE(rop4))
    {
        psoTemp = MultiSnapshotSource(pmpdev, psoSrc, prclSrc, &rclSrc);
        if (psoTemp != NULL)
            psoSrc = psoTemp;
        else if ((psoSrc != NULL) && MultiIsMetaSurface(psoSrc))
            return FALSE;
    }

    MultiTargetInit(&mt, pmpdev, pco, prclDest);
    while (MultiTargetNext(&mt))
    {
        rclDest = *prclDest;
        RECTL_vOffsetRect(&rclDest, mt.ptlOffset.x, mt.ptlOffset.y);
        rclSrcCall = rclSrc;
        MultiOffsetPoint(&ptlHTOrg, pptlHTOrg, &mt.ptlOffset);

        MultiBrushSelect(&mb, pbo, mt.pso);
        bResult &= IntEngStretchBlt(mt.pso,
                                    psoSrc,
                                    psoMask,
                                    mt.pco,
                                    pxlo,
                                    pca,
                                    &rclDest,
                                    &rclSrcCall,
                                    pptlMask,
                                    pbo,
                                    &ptlHTOrg,
                                    rop4);
        MultiBrushRestore(&mb);
    }
    MultiTargetRelease(&mt);

    if (psoTemp != NULL)
        MultiSnapshotFree(psoTemp);

    return bResult;
}

BOOL
APIENTRY
MultiStretchBlt(
    _Inout_ SURFOBJ *psoDest,
    _In_opt_ SURFOBJ *psoSrc,
    _In_opt_ SURFOBJ *psoMask,
    _In_opt_ CLIPOBJ *pco,
    _In_opt_ XLATEOBJ *pxlo,
    _In_opt_ COLORADJUSTMENT *pca,
    _In_opt_ POINTL *pptlHTOrg,
    _In_ RECTL *prclDest,
    _In_ RECTL *prclSrc,
    _In_opt_ POINTL *pptlMask,
    _In_ ULONG iMode)
{
    return MultiStretchBltROP(psoDest, psoSrc, psoMask, pco, pxlo, pca, pptlHTOrg, prclDest,
                              prclSrc, pptlMask, iMode, NULL,
                              (psoMask != NULL) ? ROP4_MASK : ROP4_SRCCOPY);
}

BOOL
APIENTRY
MultiAlphaBlend(
    _Inout_ SURFOBJ *psoDest,
    _In_ SURFOBJ *psoSrc,
    _In_ CLIPOBJ *pco,
    _In_opt_ XLATEOBJ *pxlo,
    _In_ RECTL *prclDest,
    _In_ RECTL *prclSrc,
    _In_ BLENDOBJ *pBlendObj)
{
    PMULTI_PDEV pmpdev;
    MULTI_TARGET mt;
    SURFOBJ *psoTemp;
    RECTL rclSrc, rclSrcCall, rclDest;
    BOOL bResult = TRUE;

    if (!MultiIsMetaSurface(psoDest))
        return FALSE;

    pmpdev = (PMULTI_PDEV)psoDest->dhpdev;

    psoTemp = MultiSnapshotSource(pmpdev, psoSrc, prclSrc, &rclSrc);
    if (psoTemp != NULL)
        psoSrc = psoTemp;
    else if (MultiIsMetaSurface(psoSrc))
        return FALSE;

    MultiTargetInit(&mt, pmpdev, pco, prclDest);
    while (MultiTargetNext(&mt))
    {
        rclDest = *prclDest;
        RECTL_vOffsetRect(&rclDest, mt.ptlOffset.x, mt.ptlOffset.y);
        rclSrcCall = rclSrc;

        bResult &= IntEngAlphaBlend(mt.pso, psoSrc, mt.pco, pxlo, &rclDest, &rclSrcCall, pBlendObj);
    }
    MultiTargetRelease(&mt);

    if (psoTemp != NULL)
        MultiSnapshotFree(psoTemp);

    return bResult;
}

BOOL
APIENTRY
MultiTransparentBlt(
    _Inout_ SURFOBJ *psoDst,
    _In_ SURFOBJ *psoSrc,
    _In_ CLIPOBJ *pco,
    _In_opt_ XLATEOBJ *pxlo,
    _In_ RECTL *prclDst,
    _In_ RECTL *prclSrc,
    _In_ ULONG iTransColor,
    _In_ ULONG ulReserved)
{
    PMULTI_PDEV pmpdev;
    MULTI_TARGET mt;
    SURFOBJ *psoTemp;
    RECTL rclSrc, rclSrcCall, rclDst;
    BOOL bResult = TRUE;

    if (!MultiIsMetaSurface(psoDst))
        return FALSE;

    pmpdev = (PMULTI_PDEV)psoDst->dhpdev;

    psoTemp = MultiSnapshotSource(pmpdev, psoSrc, prclSrc, &rclSrc);
    if (psoTemp != NULL)
        psoSrc = psoTemp;
    else if (MultiIsMetaSurface(psoSrc))
        return FALSE;

    MultiTargetInit(&mt, pmpdev, pco, prclDst);
    while (MultiTargetNext(&mt))
    {
        rclDst = *prclDst;
        RECTL_vOffsetRect(&rclDst, mt.ptlOffset.x, mt.ptlOffset.y);
        rclSrcCall = rclSrc;

        bResult &= IntEngTransparentBlt(mt.pso, psoSrc, mt.pco, pxlo, &rclDst, &rclSrcCall,
                                        iTransColor, ulReserved);
    }
    MultiTargetRelease(&mt);

    if (psoTemp != NULL)
        MultiSnapshotFree(psoTemp);

    return bResult;
}

/* FILLS AND LINES ************************************************************/

BOOL
APIENTRY
MultiGradientFill(
    _Inout_ SURFOBJ *pso,
    _In_ CLIPOBJ *pco,
    _In_opt_ XLATEOBJ *pxlo,
    _In_reads_(nVertex) TRIVERTEX *pVertex,
    _In_ ULONG nVertex,
    _In_ PVOID pMesh,
    _In_ ULONG nMesh,
    _In_ RECTL *prclExtents,
    _In_ POINTL *pptlDitherOrg,
    _In_ ULONG ulMode)
{
    PMULTI_PDEV pmpdev = (PMULTI_PDEV)pso->dhpdev;
    MULTI_TARGET mt;
    TRIVERTEX *pVertexDisplay;
    RECTL rclExtents;
    POINTL ptlDitherOrg;
    BOOL bResult = TRUE;
    ULONG i;

    if (nVertex == 0)
        return TRUE;

    pVertexDisplay = ExAllocatePoolWithTag(PagedPool, nVertex * sizeof(*pVertexDisplay), GDITAG_TEMP);
    if (pVertexDisplay == NULL)
        return FALSE;

    MultiTargetInit(&mt, pmpdev, pco, prclExtents);
    while (MultiTargetNext(&mt))
    {
        for (i = 0; i < nVertex; i++)
        {
            pVertexDisplay[i] = pVertex[i];
            pVertexDisplay[i].x += mt.ptlOffset.x;
            pVertexDisplay[i].y += mt.ptlOffset.y;
        }

        rclExtents = *prclExtents;
        RECTL_vOffsetRect(&rclExtents, mt.ptlOffset.x, mt.ptlOffset.y);
        MultiOffsetPoint(&ptlDitherOrg, pptlDitherOrg, &mt.ptlOffset);

        bResult &= IntEngGradientFill(mt.pso, mt.pco, pxlo, pVertexDisplay, nVertex, pMesh, nMesh,
                                      &rclExtents, &ptlDitherOrg, ulMode);
    }
    MultiTargetRelease(&mt);

    ExFreePoolWithTag(pVertexDisplay, GDITAG_TEMP);
    return bResult;
}

BOOL
APIENTRY
MultiLineTo(
    _Inout_ SURFOBJ *pso,
    _In_ CLIPOBJ *pco,
    _In_ BRUSHOBJ *pbo,
    _In_ LONG x1,
    _In_ LONG y1,
    _In_ LONG x2,
    _In_ LONG y2,
    _In_opt_ RECTL *prclBounds,
    _In_ MIX mix)
{
    PMULTI_PDEV pmpdev = (PMULTI_PDEV)pso->dhpdev;
    MULTI_TARGET mt;
    MULTI_BRUSH mb;
    RECTL rclDraw, rclBounds;
    BOOL bResult = TRUE;

    rclDraw.left = min(x1, x2);
    rclDraw.top = min(y1, y2);
    rclDraw.right = max(x1, x2) + 1;
    rclDraw.bottom = max(y1, y2) + 1;

    MultiTargetInit(&mt, pmpdev, pco, &rclDraw);
    while (MultiTargetNext(&mt))
    {
        rclBounds = (prclBounds != NULL) ? *prclBounds : rclDraw;
        RECTL_vOffsetRect(&rclBounds, mt.ptlOffset.x, mt.ptlOffset.y);

        MultiBrushSelect(&mb, pbo, mt.pso);
        bResult &= IntEngLineTo(mt.pso,
                                mt.pco,
                                pbo,
                                x1 + mt.ptlOffset.x,
                                y1 + mt.ptlOffset.y,
                                x2 + mt.ptlOffset.x,
                                y2 + mt.ptlOffset.y,
                                &rclBounds,
                                mix);
        MultiBrushRestore(&mb);
    }
    MultiTargetRelease(&mt);

    return bResult;
}

BOOL
APIENTRY
MultiPaint(
    _Inout_ SURFOBJ *pso,
    _In_ CLIPOBJ *pco,
    _In_ BRUSHOBJ *pbo,
    _In_ POINTL *pptlBrushOrg,
    _In_ MIX mix)
{
    PMULTI_PDEV pmpdev = (PMULTI_PDEV)pso->dhpdev;
    MULTI_TARGET mt;
    MULTI_BRUSH mb;
    POINTL ptlBrushOrg;
    BOOL bResult = TRUE;

    MultiTargetInit(&mt, pmpdev, pco, NULL);
    while (MultiTargetNext(&mt))
    {
        MultiOffsetPoint(&ptlBrushOrg, pptlBrushOrg, &mt.ptlOffset);

        MultiBrushSelect(&mb, pbo, mt.pso);
        bResult &= IntEngPaint(mt.pso, mt.pco, pbo, &ptlBrushOrg, mix);
        MultiBrushRestore(&mb);
    }
    MultiTargetRelease(&mt);

    return bResult;
}

/** @brief Move every point of a path, which GDI built and owns for the length of the call. */
static
VOID
MultiOffsetPath(
    _Inout_ PATHOBJ *ppo,
    _In_ LONG dx,
    _In_ LONG dy)
{
    PEPATHOBJ pepo = (PEPATHOBJ)ppo;
    PEXTPATHDATA ppd;
    FIX fxX = dx * 16, fxY = dy * 16;
    ULONG i;

    if ((pepo == NULL) || (pepo->pPath == NULL))
        return;

    for (ppd = pepo->pPath->ppdFirst; ppd != NULL; ppd = ppd->ppdNext)
    {
        for (i = 0; i < ppd->pd.count; i++)
        {
            ppd->pd.pptfx[i].x += fxX;
            ppd->pd.pptfx[i].y += fxY;
        }
    }
}

BOOL
APIENTRY
MultiStrokePath(
    _Inout_ SURFOBJ *pso,
    _In_ PATHOBJ *ppo,
    _In_ CLIPOBJ *pco,
    _In_opt_ XFORMOBJ *pxo,
    _In_ BRUSHOBJ *pbo,
    _In_ POINTL *pptlBrushOrg,
    _In_ LINEATTRS *plineattrs,
    _In_ MIX mix)
{
    PMULTI_PDEV pmpdev = (PMULTI_PDEV)pso->dhpdev;
    MULTI_TARGET mt;
    MULTI_BRUSH mb;
    SURFACE *psurf;
    POINTL ptlBrushOrg;
    BOOL bResult = TRUE;

    MultiTargetInit(&mt, pmpdev, pco, NULL);
    while (MultiTargetNext(&mt))
    {
        psurf = CONTAINING_RECORD(mt.pso, SURFACE, SurfObj);
        MultiOffsetPoint(&ptlBrushOrg, pptlBrushOrg, &mt.ptlOffset);
        MultiOffsetPath(ppo, mt.ptlOffset.x, mt.ptlOffset.y);
        MultiBrushSelect(&mb, pbo, mt.pso);

        if ((psurf->flags & HOOK_STROKEPATH) && (GDIDEVFUNCS(mt.pso).StrokePath != NULL))
        {
            bResult &= GDIDEVFUNCS(mt.pso).StrokePath(mt.pso, ppo, mt.pco, pxo, pbo,
                                                      &ptlBrushOrg, plineattrs, mix);
        }
        else
        {
            bResult &= EngStrokePath(mt.pso, ppo, mt.pco, pxo, pbo, &ptlBrushOrg, plineattrs, mix);
        }

        MultiBrushRestore(&mb);
        MultiOffsetPath(ppo, -mt.ptlOffset.x, -mt.ptlOffset.y);
    }
    MultiTargetRelease(&mt);

    return bResult;
}

BOOL
APIENTRY
MultiFillPath(
    _Inout_ SURFOBJ *pso,
    _In_ PATHOBJ *ppo,
    _In_ CLIPOBJ *pco,
    _In_ BRUSHOBJ *pbo,
    _In_ POINTL *pptlBrushOrg,
    _In_ MIX mix,
    _In_ FLONG flOptions)
{
    PMULTI_PDEV pmpdev = (PMULTI_PDEV)pso->dhpdev;
    MULTI_TARGET mt;
    MULTI_BRUSH mb;
    SURFACE *psurf;
    POINTL ptlBrushOrg;
    BOOL bResult = TRUE;

    MultiTargetInit(&mt, pmpdev, pco, NULL);
    while (MultiTargetNext(&mt))
    {
        psurf = CONTAINING_RECORD(mt.pso, SURFACE, SurfObj);
        MultiOffsetPoint(&ptlBrushOrg, pptlBrushOrg, &mt.ptlOffset);
        MultiOffsetPath(ppo, mt.ptlOffset.x, mt.ptlOffset.y);
        MultiBrushSelect(&mb, pbo, mt.pso);

        if ((psurf->flags & HOOK_FILLPATH) && (GDIDEVFUNCS(mt.pso).FillPath != NULL))
        {
            bResult &= GDIDEVFUNCS(mt.pso).FillPath(mt.pso, ppo, mt.pco, pbo, &ptlBrushOrg,
                                                    mix, flOptions);
        }
        else
        {
            bResult &= EngFillPath(mt.pso, ppo, mt.pco, pbo, &ptlBrushOrg, mix, flOptions);
        }

        MultiBrushRestore(&mb);
        MultiOffsetPath(ppo, -mt.ptlOffset.x, -mt.ptlOffset.y);
    }
    MultiTargetRelease(&mt);

    return bResult;
}

BOOL
APIENTRY
MultiStrokeAndFillPath(
    _Inout_ SURFOBJ *pso,
    _Inout_ PATHOBJ *ppo,
    _In_ CLIPOBJ *pco,
    _In_opt_ XFORMOBJ *pxo,
    _In_ BRUSHOBJ *pboStroke,
    _In_ LINEATTRS *plineattrs,
    _In_ BRUSHOBJ *pboFill,
    _In_ POINTL *pptlBrushOrg,
    _In_ MIX mixFill,
    _In_ FLONG flOptions)
{
    PMULTI_PDEV pmpdev = (PMULTI_PDEV)pso->dhpdev;
    MULTI_TARGET mt;
    MULTI_BRUSH mbStroke, mbFill;
    SURFACE *psurf;
    POINTL ptlBrushOrg;
    BOOL bResult = TRUE;

    MultiTargetInit(&mt, pmpdev, pco, NULL);
    while (MultiTargetNext(&mt))
    {
        psurf = CONTAINING_RECORD(mt.pso, SURFACE, SurfObj);
        MultiOffsetPoint(&ptlBrushOrg, pptlBrushOrg, &mt.ptlOffset);
        MultiOffsetPath(ppo, mt.ptlOffset.x, mt.ptlOffset.y);
        MultiBrushSelect(&mbStroke, pboStroke, mt.pso);
        MultiBrushSelect(&mbFill, pboFill, mt.pso);

        if ((psurf->flags & HOOK_STROKEANDFILLPATH) && (GDIDEVFUNCS(mt.pso).StrokeAndFillPath != NULL))
        {
            bResult &= GDIDEVFUNCS(mt.pso).StrokeAndFillPath(mt.pso, ppo, mt.pco, pxo, pboStroke,
                                                             plineattrs, pboFill, &ptlBrushOrg,
                                                             mixFill, flOptions);
        }
        else
        {
            bResult &= EngStrokeAndFillPath(mt.pso, ppo, mt.pco, pxo, pboStroke, plineattrs,
                                            pboFill, &ptlBrushOrg, mixFill, flOptions);
        }

        MultiBrushRestore(&mbFill);
        MultiBrushRestore(&mbStroke);
        MultiOffsetPath(ppo, -mt.ptlOffset.x, -mt.ptlOffset.y);
    }
    MultiTargetRelease(&mt);

    return bResult;
}

/* TEXT ***********************************************************************/

/** @brief Move a string's glyph positions and background, which GDI owns for the length of the call. */
static
VOID
MultiOffsetString(
    _Inout_ STROBJ *pstro,
    _In_ LONG dx,
    _In_ LONG dy)
{
    PSTRGDI pStrGdi = (PSTRGDI)pstro;
    ULONG i;

    RECTL_vOffsetRect(&pstro->rclBkGround, dx, dy);

    if (pStrGdi->pgpos == NULL)
        return;

    for (i = 0; i < pstro->cGlyphs; i++)
    {
        pStrGdi->pgpos[i].ptl.x += dx;
        pStrGdi->pgpos[i].ptl.y += dy;
    }
}

BOOL
APIENTRY
MultiTextOut(
    _Inout_ SURFOBJ *pso,
    _Inout_ STROBJ *pstro,
    _In_ FONTOBJ *pfo,
    _In_ CLIPOBJ *pco,
    _In_opt_ RECTL *prclExtra,
    _In_opt_ RECTL *prclOpaque,
    _In_ BRUSHOBJ *pboFore,
    _In_ BRUSHOBJ *pboOpaque,
    _In_ POINTL *pptlOrg,
    _In_ MIX mix)
{
    PMULTI_PDEV pmpdev = (PMULTI_PDEV)pso->dhpdev;
    MULTI_TARGET mt;
    MULTI_BRUSH mbFore, mbOpaque;
    SURFACE *psurf;
    RECTL rclDraw, rclOpaque;
    RECTL arclExtra[4];
    POINTL ptlOrg;
    ULONG cExtra = 0, i;
    BOOL bResult = TRUE;

    rclDraw = pstro->rclBkGround;
    if (prclOpaque != NULL)
        MultiUnionRect(&rclDraw, prclOpaque);

    /* The extra rectangles end with an empty one */
    if (prclExtra != NULL)
    {
        while ((cExtra < ARRAYSIZE(arclExtra) - 1) &&
               ((prclExtra[cExtra].left != prclExtra[cExtra].right) ||
                (prclExtra[cExtra].top != prclExtra[cExtra].bottom)))
        {
            MultiUnionRect(&rclDraw, &prclExtra[cExtra]);
            cExtra++;
        }
    }

    MultiTargetInit(&mt, pmpdev, pco, &rclDraw);
    while (MultiTargetNext(&mt))
    {
        psurf = CONTAINING_RECORD(mt.pso, SURFACE, SurfObj);

        for (i = 0; i < cExtra; i++)
        {
            arclExtra[i] = prclExtra[i];
            RECTL_vOffsetRect(&arclExtra[i], mt.ptlOffset.x, mt.ptlOffset.y);
        }
        RtlZeroMemory(&arclExtra[cExtra], sizeof(arclExtra[cExtra]));

        if (prclOpaque != NULL)
        {
            rclOpaque = *prclOpaque;
            RECTL_vOffsetRect(&rclOpaque, mt.ptlOffset.x, mt.ptlOffset.y);
        }

        MultiOffsetPoint(&ptlOrg, pptlOrg, &mt.ptlOffset);
        MultiOffsetString(pstro, mt.ptlOffset.x, mt.ptlOffset.y);
        MultiBrushSelect(&mbFore, pboFore, mt.pso);
        MultiBrushSelect(&mbOpaque, pboOpaque, mt.pso);

        if ((psurf->flags & HOOK_TEXTOUT) && (GDIDEVFUNCS(mt.pso).TextOut != NULL))
        {
            bResult &= GDIDEVFUNCS(mt.pso).TextOut(mt.pso, pstro, pfo, mt.pco,
                                                   (prclExtra != NULL) ? arclExtra : NULL,
                                                   (prclOpaque != NULL) ? &rclOpaque : NULL,
                                                   pboFore, pboOpaque, &ptlOrg, mix);
        }
        else
        {
            bResult &= EngTextOut(mt.pso, pstro, pfo, mt.pco,
                                  (prclExtra != NULL) ? arclExtra : NULL,
                                  (prclOpaque != NULL) ? &rclOpaque : NULL,
                                  pboFore, pboOpaque, &ptlOrg, mix);
        }

        MultiBrushRestore(&mbOpaque);
        MultiBrushRestore(&mbFore);
        MultiOffsetString(pstro, -mt.ptlOffset.x, -mt.ptlOffset.y);
    }
    MultiTargetRelease(&mt);

    return bResult;
}

/* POINTER ********************************************************************/

/** @brief The display a point of the meta surface is on, MULTI_NO_DISPLAY in a gap. */
static
ULONG
MultiDisplayFromPoint(
    _In_ PMULTI_PDEV pmpdev,
    _In_ LONG x,
    _In_ LONG y)
{
    ULONG i;

    for (i = 0; i < pmpdev->cDisplays; i++)
    {
        if ((x >= pmpdev->aDisplays[i].rclDisplay.left) &&
            (x < pmpdev->aDisplays[i].rclDisplay.right) &&
            (y >= pmpdev->aDisplays[i].rclDisplay.top) &&
            (y < pmpdev->aDisplays[i].rclDisplay.bottom))
        {
            return i;
        }
    }

    return MULTI_NO_DISPLAY;
}

static
VOID
MultiHidePointer(
    _In_ PMULTI_PDEV pmpdev)
{
    PMULTI_DISPLAY pDisplay;

    if (pmpdev->iPointerDisplay == MULTI_NO_DISPLAY)
        return;

    pDisplay = &pmpdev->aDisplays[pmpdev->iPointerDisplay];
    pmpdev->iPointerDisplay = MULTI_NO_DISPLAY;

    if (!MultiIsDisplayActive(pDisplay) || (pDisplay->ppdev->pfn.MovePointer == NULL))
        return;

    EngAcquireSemaphore(pDisplay->ppdev->hsemDevLock);
    pDisplay->ppdev->pfn.MovePointer(MultiDisplaySurface(pDisplay), -1, -1, NULL);
    EngReleaseSemaphore(pDisplay->ppdev->hsemDevLock);
}

/**
 * @brief Give every display the pointer shape, shown only on the one under the hot spot. Each
 *        display has to take it in hardware; otherwise GDI draws the pointer on the meta surface.
 */
ULONG
APIENTRY
MultiSetPointerShape(
    _In_ SURFOBJ *pso,
    _In_opt_ SURFOBJ *psoMask,
    _In_opt_ SURFOBJ *psoColor,
    _In_ XLATEOBJ *pxlo,
    _In_ LONG xHot,
    _In_ LONG yHot,
    _In_ LONG x,
    _In_ LONG y,
    _In_ RECTL *prcl,
    _In_ FLONG fl)
{
    PMULTI_PDEV pmpdev = (PMULTI_PDEV)pso->dhpdev;
    PMULTI_DISPLAY pDisplay;
    RECTL rclDisplay;
    ULONG iDisplay, i, ulResult;
    LONG xDisplay, yDisplay;
    BOOL bAccepted = TRUE;

    iDisplay = (x == -1) ? MULTI_NO_DISPLAY : MultiDisplayFromPoint(pmpdev, x, y);

    for (i = 0; (i < pmpdev->cDisplays) && bAccepted; i++)
    {
        pDisplay = &pmpdev->aDisplays[i];
        if (!MultiIsDisplayActive(pDisplay))
            continue;

        if ((pDisplay->ppdev->pfn.SetPointerShape == NULL) || (pDisplay->ppdev->pfn.MovePointer == NULL))
        {
            bAccepted = FALSE;
            break;
        }

        xDisplay = (i == iDisplay) ? x - pDisplay->rclDisplay.left : -1;
        yDisplay = (i == iDisplay) ? y - pDisplay->rclDisplay.top : -1;

        EngAcquireSemaphore(pDisplay->ppdev->hsemDevLock);
        ulResult = pDisplay->ppdev->pfn.SetPointerShape(MultiDisplaySurface(pDisplay),
                                                        psoMask,
                                                        psoColor,
                                                        pxlo,
                                                        xHot,
                                                        yHot,
                                                        xDisplay,
                                                        yDisplay,
                                                        &rclDisplay,
                                                        fl);
        EngReleaseSemaphore(pDisplay->ppdev->hsemDevLock);

        if (ulResult != SPS_ACCEPT_NOEXCLUDE)
            bAccepted = FALSE;
    }

    if (!bAccepted)
    {
        /* The ones that took it hide it again, GDI draws the pointer itself now */
        for (i = 0; i < pmpdev->cDisplays; i++)
        {
            pDisplay = &pmpdev->aDisplays[i];
            if (!MultiIsDisplayActive(pDisplay) || (pDisplay->ppdev->pfn.MovePointer == NULL))
                continue;

            EngAcquireSemaphore(pDisplay->ppdev->hsemDevLock);
            pDisplay->ppdev->pfn.MovePointer(MultiDisplaySurface(pDisplay), -1, -1, NULL);
            EngReleaseSemaphore(pDisplay->ppdev->hsemDevLock);
        }

        pmpdev->iPointerDisplay = MULTI_NO_DISPLAY;
        return SPS_DECLINE;
    }

    pmpdev->iPointerDisplay = iDisplay;

    /* Nothing GDI draws has to stay clear of a pointer the hardware shows */
    if (prcl != NULL)
        prcl->left = prcl->top = prcl->right = prcl->bottom = -1;

    return SPS_ACCEPT_NOEXCLUDE;
}

VOID
APIENTRY
MultiMovePointer(
    _In_ SURFOBJ *pso,
    _In_ LONG x,
    _In_ LONG y,
    _In_opt_ RECTL *prcl)
{
    PMULTI_PDEV pmpdev = (PMULTI_PDEV)pso->dhpdev;
    PMULTI_DISPLAY pDisplay;
    ULONG iDisplay;

    if (prcl != NULL)
        prcl->left = prcl->top = prcl->right = prcl->bottom = -1;

    iDisplay = (x == -1) ? MULTI_NO_DISPLAY : MultiDisplayFromPoint(pmpdev, x, y);

    /* Leaving a display takes the pointer off it */
    if (iDisplay != pmpdev->iPointerDisplay)
        MultiHidePointer(pmpdev);

    if (iDisplay == MULTI_NO_DISPLAY)
        return;

    pDisplay = &pmpdev->aDisplays[iDisplay];
    if (!MultiIsDisplayActive(pDisplay) || (pDisplay->ppdev->pfn.MovePointer == NULL))
        return;

    EngAcquireSemaphore(pDisplay->ppdev->hsemDevLock);
    pDisplay->ppdev->pfn.MovePointer(MultiDisplaySurface(pDisplay),
                                     x - pDisplay->rclDisplay.left,
                                     y - pDisplay->rclDisplay.top,
                                     NULL);
    EngReleaseSemaphore(pDisplay->ppdev->hsemDevLock);
    pmpdev->iPointerDisplay = iDisplay;
}

/* PALETTE ********************************************************************/

BOOL
APIENTRY
MultiSetPalette(
    _In_ DHPDEV dhpdev,
    _In_ PALOBJ *ppalo,
    _In_ FLONG fl,
    _In_ ULONG iStart,
    _In_ ULONG cColors)
{
    PMULTI_PDEV pmpdev = (PMULTI_PDEV)dhpdev;
    PPDEVOBJ ppdev;
    BOOL bResult = TRUE;
    ULONG i;

    for (i = 0; i < pmpdev->cDisplays; i++)
    {
        ppdev = pmpdev->aDisplays[i].ppdev;
        if (!(ppdev->devinfo.flGraphicsCaps & GCAPS_PALMANAGED) || (ppdev->pfn.SetPalette == NULL))
            continue;

        bResult &= ppdev->pfn.SetPalette(ppdev->dhpdev, ppalo, fl, iStart, cColors);
    }

    return bResult;
}

/** @brief Can a display draw the meta surface's pixels as they are? */
static
BOOL
MultiIsDisplayCompatible(
    _In_ PPDEVOBJ ppdevPrimary,
    _In_ PPDEVOBJ ppdev)
{
    PPALETTE ppal1 = ppdevPrimary->ppalSurf;
    PPALETTE ppal2 = ppdev->ppalSurf;
    FLONG flMode = PAL_INDEXED | PAL_BITFIELDS | PAL_RGB | PAL_BGR;

    if ((ppdev->pSurface == NULL) || (ppdevPrimary->pSurface == NULL))
        return FALSE;

    if (ppdev->pSurface->SurfObj.iBitmapFormat != ppdevPrimary->pSurface->SurfObj.iBitmapFormat)
        return FALSE;

    if ((ppal1 == NULL) || (ppal2 == NULL))
        return (ppal1 == ppal2);

    if ((ppal1->flFlags & flMode) != (ppal2->flFlags & flMode))
        return FALSE;

    if (ppal1->flFlags & PAL_BITFIELDS)
    {
        return (ppal1->RedMask == ppal2->RedMask) &&
               (ppal1->GreenMask == ppal2->GreenMask) &&
               (ppal1->BlueMask == ppal2->BlueMask);
    }

    return TRUE;
}

/** @brief A palette for the meta surface like the primary display's. */
static
HPALETTE
MultiCreatePalette(
    _In_ PPDEVOBJ ppdevPrimary)
{
    PPALETTE ppal = ppdevPrimary->ppalSurf;
    FLONG flMode;

    if (ppal == NULL)
        return NULL;

    flMode = ppal->flFlags & (PAL_INDEXED | PAL_BITFIELDS | PAL_RGB | PAL_BGR);
    if (flMode & PAL_INDEXED)
        return EngCreatePalette(PAL_INDEXED, ppal->NumColors, (PULONG)ppal->IndexedColors, 0, 0, 0);

    if (flMode & PAL_BITFIELDS)
        return EngCreatePalette(PAL_BITFIELDS, 0, NULL, ppal->RedMask, ppal->GreenMask, ppal->BlueMask);

    return EngCreatePalette(flMode, 0, NULL, 0, 0, 0);
}

/* PDEV AND SURFACE ***********************************************************/

static
VOID
MultiFreePDEV(
    _In_ PMULTI_PDEV pmpdev)
{
    ULONG i;

    for (i = 0; i < pmpdev->cDisplays; i++)
    {
        if (pmpdev->aDisplays[i].ppdev != NULL)
            PDEVOBJ_vRelease(pmpdev->aDisplays[i].ppdev);
    }

    if (pmpdev->hpal != NULL)
        EngDeletePalette(pmpdev->hpal);

    EngFreeMem(pmpdev);
}

/**
 * @brief Set up the meta PDEV over the displays of an MDEV, which GDI passes instead of a DEVMODE.
 *        The first display is the primary, the PDEVs already sit where the layout put them.
 */
DHPDEV
APIENTRY
MultiEnablePDEV(
    _In_ DEVMODEW *pdm,
    _In_ LPWSTR pwszLogAddress,
    _In_ ULONG cPat,
    _In_reads_opt_(cPat) HSURF *phsurfPatterns,
    _In_ ULONG cjCaps,
    _Out_writes_bytes_(cjCaps) ULONG *pdevcaps,
    _In_ ULONG cjDevInfo,
    _Out_writes_bytes_(cjDevInfo) DEVINFO *pdi,
    _In_ HDEV hdev,
    _In_ LPWSTR pwszDeviceName,
    _In_ HANDLE hDriver)
{
    PMDEVOBJ pmdev = (PMDEVOBJ)pdm;
    PPDEVOBJ ppdevPrimary, ppdev, ppdevMeta = (PPDEVOBJ)hdev;
    PMULTI_PDEV pmpdev;
    RECTL rcl;
    FLONG flCaps = (FLONG)-1, flCaps2 = (FLONG)-1;
    ULONG i;

    UNREFERENCED_PARAMETER(pwszLogAddress);
    UNREFERENCED_PARAMETER(cPat);
    UNREFERENCED_PARAMETER(phsurfPatterns);
    UNREFERENCED_PARAMETER(pwszDeviceName);
    UNREFERENCED_PARAMETER(hDriver);

    if ((pmdev == NULL) || (pmdev->cDev == 0) || (ppdevMeta == NULL))
        return NULL;

    ppdevPrimary = pmdev->dev[0].ppdev;

    for (i = 0; i < pmdev->cDev; i++)
    {
        if (!MultiIsDisplayCompatible(ppdevPrimary, pmdev->dev[i].ppdev))
        {
            DPRINT1("win32k: display %lu does not draw in the primary's format, no desktop across them\n", i);
            return NULL;
        }
    }

    pmpdev = EngAllocMem(FL_ZERO_MEMORY,
                         FIELD_OFFSET(MULTI_PDEV, aDisplays[pmdev->cDev]),
                         GDITAG_PDEV);
    if (pmpdev == NULL)
        return NULL;

    pmpdev->iPointerDisplay = MULTI_NO_DISPLAY;
    pmpdev->iBitmapFormat = ppdevPrimary->pSurface->SurfObj.iBitmapFormat;

    for (i = 0; i < pmdev->cDev; i++)
    {
        ppdev = pmdev->dev[i].ppdev;

        rcl.left = ppdev->ptlOrigion.x;
        rcl.top = ppdev->ptlOrigion.y;
        rcl.right = rcl.left + ppdev->gdiinfo.ulHorzRes;
        rcl.bottom = rcl.top + ppdev->gdiinfo.ulVertRes;

        if (i == 0)
            pmpdev->rclVirtual = rcl;
        else
            MultiUnionRect(&pmpdev->rclVirtual, &rcl);

        PDEVOBJ_vReference(ppdev);
        pmpdev->aDisplays[i].ppdev = ppdev;
        pmpdev->aDisplays[i].rclDisplay = rcl;
        pmpdev->cDisplays++;

        flCaps &= ppdev->devinfo.flGraphicsCaps;
        flCaps2 &= ppdev->devinfo.flGraphicsCaps2;
    }

    for (i = 0; i < pmpdev->cDisplays; i++)
    {
        RECTL_vOffsetRect(&pmpdev->aDisplays[i].rclDisplay,
                          -pmpdev->rclVirtual.left,
                          -pmpdev->rclVirtual.top);
    }

    pmpdev->hpal = MultiCreatePalette(ppdevPrimary);
    if (pmpdev->hpal == NULL)
    {
        DPRINT1("win32k: no palette for the desktop across %lu displays\n", pmdev->cDev);
        MultiFreePDEV(pmpdev);
        return NULL;
    }

    /* The desktop reports the primary display, the surface covers all of them */
    RtlCopyMemory(pdevcaps, &ppdevPrimary->gdiinfo, min(cjCaps, sizeof(GDIINFO)));

    RtlCopyMemory(pdi, &ppdevPrimary->devinfo, min(cjDevInfo, sizeof(DEVINFO)));
    pdi->flGraphicsCaps = flCaps & ~MULTI_SINGLE_DEVICE_CAPS;
    if (ppdevPrimary->devinfo.flGraphicsCaps & GCAPS_PALMANAGED)
        pdi->flGraphicsCaps |= GCAPS_PALMANAGED | GCAPS_COLOR_DITHER;
    pdi->flGraphicsCaps2 = flCaps2;
    pdi->hpalDefault = pmpdev->hpal;

    ppdevMeta->ptlOrigion.x = pmpdev->rclVirtual.left;
    ppdevMeta->ptlOrigion.y = pmpdev->rclVirtual.top;
    ppdevMeta->szlMetaRes.cx = pmpdev->rclVirtual.right - pmpdev->rclVirtual.left;
    ppdevMeta->szlMetaRes.cy = pmpdev->rclVirtual.bottom - pmpdev->rclVirtual.top;

    DPRINT1("win32k: desktop across %lu displays, (%ld,%ld)-(%ld,%ld)\n",
            pmpdev->cDisplays, pmpdev->rclVirtual.left, pmpdev->rclVirtual.top,
            pmpdev->rclVirtual.right, pmpdev->rclVirtual.bottom);

    return (DHPDEV)pmpdev;
}

/**
 * @brief Tell the meta PDEV its HDEV. When it moves into the PDEV of a display it spans, that
 *        display now lives in the meta PDEV's old HDEV, so it is renamed along.
 */
VOID
APIENTRY
MultiCompletePDEV(
    _In_ DHPDEV dhpdev,
    _In_ HDEV hdev)
{
    PMULTI_PDEV pmpdev = (PMULTI_PDEV)dhpdev;
    PPDEVOBJ ppdevOld = (PPDEVOBJ)pmpdev->hdev;
    ULONG i;

    if ((ppdevOld != NULL) && (ppdevOld != (PPDEVOBJ)hdev))
    {
        for (i = 0; i < pmpdev->cDisplays; i++)
        {
            if (pmpdev->aDisplays[i].ppdev != (PPDEVOBJ)hdev)
                continue;

            PDEVOBJ_vReference(ppdevOld);
            pmpdev->aDisplays[i].ppdev = ppdevOld;
            PDEVOBJ_vRelease((PPDEVOBJ)hdev);
        }
    }

    pmpdev->hdev = hdev;
}

VOID
APIENTRY
MultiDisablePDEV(
    _In_ DHPDEV dhpdev)
{
    MultiFreePDEV((PMULTI_PDEV)dhpdev);
}

HSURF
APIENTRY
MultiEnableSurface(
    _In_ DHPDEV dhpdev)
{
    PMULTI_PDEV pmpdev = (PMULTI_PDEV)dhpdev;
    SIZEL sizl;

    sizl.cx = pmpdev->rclVirtual.right - pmpdev->rclVirtual.left;
    sizl.cy = pmpdev->rclVirtual.bottom - pmpdev->rclVirtual.top;

    pmpdev->hsurf = EngCreateDeviceSurface((DHSURF)pmpdev, sizl, pmpdev->iBitmapFormat);
    if (pmpdev->hsurf == NULL)
    {
        DPRINT1("win32k: no %ldx%ld meta surface\n", sizl.cx, sizl.cy);
        return NULL;
    }

    if (!EngAssociateSurface(pmpdev->hsurf, pmpdev->hdev, MULTI_SURFACE_HOOKS))
    {
        DPRINT1("win32k: EngAssociateSurface failed for the meta surface\n");
        EngDeleteSurface(pmpdev->hsurf);
        pmpdev->hsurf = NULL;
        return NULL;
    }

    pmpdev->pso = EngLockSurface(pmpdev->hsurf);
    if (pmpdev->pso == NULL)
    {
        EngDeleteSurface(pmpdev->hsurf);
        pmpdev->hsurf = NULL;
        return NULL;
    }

    return pmpdev->hsurf;
}

VOID
APIENTRY
MultiDisableSurface(
    _In_ DHPDEV dhpdev)
{
    PMULTI_PDEV pmpdev = (PMULTI_PDEV)dhpdev;

    if (pmpdev->pso != NULL)
    {
        EngUnlockSurface(pmpdev->pso);
        pmpdev->pso = NULL;
    }

    if (pmpdev->hsurf != NULL)
    {
        EngDeleteSurface(pmpdev->hsurf);
        pmpdev->hsurf = NULL;
    }
}

static DRVFN gadrvfnMulti[] =
{
    { INDEX_DrvEnablePDEV,          (PFN)MultiEnablePDEV        },
    { INDEX_DrvCompletePDEV,        (PFN)MultiCompletePDEV      },
    { INDEX_DrvDisablePDEV,         (PFN)MultiDisablePDEV       },
    { INDEX_DrvEnableSurface,       (PFN)MultiEnableSurface     },
    { INDEX_DrvDisableSurface,      (PFN)MultiDisableSurface    },
    { INDEX_DrvSetPalette,          (PFN)MultiSetPalette        },
    { INDEX_DrvSetPointerShape,     (PFN)MultiSetPointerShape   },
    { INDEX_DrvMovePointer,         (PFN)MultiMovePointer       },
    { INDEX_DrvBitBlt,              (PFN)MultiBitBlt            },
    { INDEX_DrvCopyBits,            (PFN)MultiCopyBits          },
    { INDEX_DrvStretchBlt,          (PFN)MultiStretchBlt        },
    { INDEX_DrvStretchBltROP,       (PFN)MultiStretchBltROP     },
    { INDEX_DrvAlphaBlend,          (PFN)MultiAlphaBlend        },
    { INDEX_DrvTransparentBlt,      (PFN)MultiTransparentBlt    },
    { INDEX_DrvGradientFill,        (PFN)MultiGradientFill      },
    { INDEX_DrvTextOut,             (PFN)MultiTextOut           },
    { INDEX_DrvStrokePath,          (PFN)MultiStrokePath        },
    { INDEX_DrvFillPath,            (PFN)MultiFillPath          },
    { INDEX_DrvStrokeAndFillPath,   (PFN)MultiStrokeAndFillPath },
    { INDEX_DrvLineTo,              (PFN)MultiLineTo            },
    { INDEX_DrvPaint,               (PFN)MultiPaint             },
};

BOOL
APIENTRY
MultiEnableDriver(
    _In_ ULONG iEngineVersion,
    _In_ ULONG cj,
    _Inout_bytecount_(cj) PDRVENABLEDATA pded)
{
    UNREFERENCED_PARAMETER(iEngineVersion);

    if (cj < sizeof(DRVENABLEDATA))
        return FALSE;

    pded->pdrvfn = gadrvfnMulti;
    pded->c = ARRAYSIZE(gadrvfnMulti);
    pded->iDriverVersion = GDI_DRIVER_VERSION;

    return TRUE;
}
