/*
 * COPYRIGHT:        See COPYING in the top level directory
 * PROJECT:          ReactOS Win32k subsystem
 * PURPOSE:          Initialization of GDI
 * FILE:             win32ss/gdi/ntgdi/init.c
 * PROGRAMER:
 */

#include <win32k.h>
DBG_DEFAULT_CHANNEL(UserMisc);

/* DPRINT1 for what session bring-up needs to show in release builds too */
#define NDEBUG
#include <debug.h>

USHORT gusLanguageID;

BOOL NTAPI GDI_CleanupForProcess(struct _EPROCESS *Process);
NTSTATUS NTAPI DlProcessCallout(_Inout_ PPROCESSINFO ppi, _In_ BOOLEAN Create);

NTSTATUS
GdiProcessCreate(PEPROCESS Process)
{
    PPROCESSINFO ppiCurrent = PsGetProcessWin32Process(Process);
    ASSERT(ppiCurrent);

    InitializeListHead(&ppiCurrent->PrivateFontListHead);
    InitializeListHead(&ppiCurrent->PrivateMemFontListHead);
    ppiCurrent->PrivateMemFontHandleCount = 0;
    ExInitializeFastMutex(&ppiCurrent->PrivateFontListLock);

    InitializeListHead(&ppiCurrent->GDIBrushAttrFreeList);
    InitializeListHead(&ppiCurrent->GDIDcAttrFreeList);

    /* Map the GDI handle table to user land */
    Process->Peb->GdiSharedHandleTable = GDI_MapHandleTable(Process);
    Process->Peb->GdiDCAttributeList = GDI_BATCH_LIMIT;

    /* Create pools for GDI object attributes */
    ppiCurrent->pPoolDcAttr = GdiPoolCreate(sizeof(DC_ATTR), 'acdG');
    ppiCurrent->pPoolBrushAttr = GdiPoolCreate(sizeof(BRUSH_ATTR), 'arbG');
    ppiCurrent->pPoolRgnAttr = GdiPoolCreate(sizeof(RGN_ATTR), 'agrG');
    ASSERT(ppiCurrent->pPoolDcAttr);
    ASSERT(ppiCurrent->pPoolBrushAttr);
    ASSERT(ppiCurrent->pPoolRgnAttr);

    /* Without its DXGPROCESS the process cannot become a GUI process, as on Windows */
    if (!NT_SUCCESS(DlProcessCallout(ppiCurrent, TRUE)))
        return STATUS_DLL_INIT_FAILED;

    return STATUS_SUCCESS;
}

NTSTATUS
GdiProcessDestroy(PEPROCESS Process)
{
    PPROCESSINFO ppiCurrent = PsGetProcessWin32Process(Process);
    ASSERT(ppiCurrent);
    ASSERT(ppiCurrent->peProcess == Process);

    IntGdiCleanupPrivateFontsForProcess();

    /* And GDI ones too */
    GDI_CleanupForProcess(Process);

    DlProcessCallout(ppiCurrent, FALSE);

    /* So we can now free the pools */
    GdiPoolDestroy(ppiCurrent->pPoolDcAttr);
    GdiPoolDestroy(ppiCurrent->pPoolBrushAttr);
    GdiPoolDestroy(ppiCurrent->pPoolRgnAttr);

    return STATUS_SUCCESS;
}


NTSTATUS
GdiThreadCreate(PETHREAD Thread)
{
    return STATUS_SUCCESS;
}

NTSTATUS
GdiThreadDestroy(PETHREAD Thread)
{
    return STATUS_SUCCESS;
}
extern BOOLEAN gbDxgkInitialized;
VOID NTAPI DlNotifySessionOpen(VOID);

BOOL
InitializeGreCSRSS(VOID)
{
    DxStartupDxgkInt();
    if (UserIsConsoleConnection() || gbDxgkInitialized)
        DlNotifySessionOpen();

    if (!UserIsConsoleConnection())
    {
        DPRINT1("win32k: remote session %lu dxgkrnl interface %u\n",
                PsGetCurrentProcessSessionId(), gbDxgkInitialized);
        goto Fonts;
    }

    /*
     * Start the legacy DirectDraw/D3D path (dxg.sys) unconditionally - it coexists with WDDM
     * rather than being replaced by it.
     *
     * Vista ships dxg.sys alongside dxgkrnl.sys, and its d3d9.dll statically imports d3d8thk.dll
     * (47 OsThunk* entry points) as well as gdi32's D3DKMT*: the runtime uses BOTH paths, and
     * OsThunk* reaches dxg.sys through NtGdiDd* and gpDxFuncs. Skipping dxg.sys therefore breaks
     * DirectDraw outright and stops Direct3DCreate9 before it makes its first D3DKMT call.
     */
    if (DxDdStartupDxGraphics(0, NULL, 0, NULL, NULL, gpepCSRSS) != STATUS_SUCCESS)
    {
       ERR("Unable to initialize DirectX graphics\n");
       return FALSE;
    }

Fonts:
    /* Get global language ID */
    gusLanguageID = UserGetLanguageID();

    /* Initialize FreeType library */
    if (!InitFontSupport())
    {
        ERR("Unable to initialize font support\n");
        return FALSE;
    }

    return TRUE;
}

/*
 * @implemented
 */
BOOL
APIENTRY
NtGdiInit(VOID)
{
    return TRUE;
}

/* EOF */
