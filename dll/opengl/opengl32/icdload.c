/*
 * COPYRIGHT:            See COPYING in the top level directory
 * PROJECT:              ReactOS kernel
 * FILE:                 lib/opengl32/icdload.c
 * PURPOSE:              OpenGL32 lib, ICD dll loader
 */

#include "opengl32.h"

#include <winreg.h>
#include <d3dkmthk.h>
#include <strsafe.h>

WINE_DEFAULT_DEBUG_CHANNEL(opengl32);

/* based off https://gitlab.freedesktop.org/mesa/mesa/-/blob/main/src/gallium/frontends/wgl/gldrv.h */
typedef struct
{
    ULONG Version;                    /*!< Driver interface version */
    ULONG DriverVersion;              /*!< Driver version */
    WCHAR DriverName[MAX_PATH + 1];   /*!< Driver name */
} Drv_Opengl_Info, *pDrv_Opengl_Info;

#ifndef OPENGL_GETINFO_DRVNAME
#define OPENGL_GETINFO_DRVNAME 0
#endif

/* The ICD interface this loader speaks, which is the only one there has ever been */
#define OPENGL_ICD_INTERFACE_VERSION 2

/* The driver flags bit that says the ICD, not GDI, describes a DC's pixel formats */
#define OPENGL_ICD_PIXELFORMATS 0x1

/*
 * <d3dkmthk.h> hides the adapter type behind a DXGKDDI_INTERFACE_VERSION gate of WIN8
 * while the tree targets Vista, so the parts of it this file reads are spelled out,
 * the way gdi32_vista does for the structures it needs.
 */
#if (DXGKDDI_INTERFACE_VERSION < DXGKDDI_INTERFACE_VERSION_WIN8)

#define KMTQAITYPE_ADAPTERTYPE 15

typedef struct _D3DKMT_ADAPTERTYPE
{
    union
    {
        struct
        {
            UINT RenderSupported       : 1;
            UINT DisplaySupported      : 1;
            UINT SoftwareDevice        : 1;
            UINT PostDevice            : 1;
            UINT HybridDiscrete        : 1;
            UINT HybridIntegrated      : 1;
            UINT IndirectDisplayDevice : 1;
            UINT Reserved              : 25;
        };
        UINT Value;
    };
} D3DKMT_ADAPTERTYPE;

typedef struct _D3DKMT_ADAPTERINFO
{
    D3DKMT_HANDLE hAdapter;
    LUID          AdapterLuid;
    ULONG         NumOfSources;
    BOOL          bPrecisePresentRegionsPreferred;
} D3DKMT_ADAPTERINFO;

typedef struct _D3DKMT_ENUMADAPTERS2
{
    ULONG               NumAdapters;
    D3DKMT_ADAPTERINFO* pAdapters;
} D3DKMT_ENUMADAPTERS2;

NTSTATUS WINAPI D3DKMTEnumAdapters2(_Inout_ D3DKMT_ENUMADAPTERS2*);

#endif

typedef enum
{
    OGL_CD_NOT_QUERIED,
    OGL_CD_NONE,
    OGL_CD_ROSSWI,
    OGL_CD_CUSTOM_ICD
} CUSTOM_DRIVER_STATE;

static CRITICAL_SECTION icdload_cs = {NULL, -1, 0, 0, 0, 0};
static struct ICD_Data* ICD_Data_List = NULL;
static const WCHAR OpenGLDrivers_Key[] = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\OpenGLDrivers";
static const WCHAR CustomDrivers_Key[] = L"SOFTWARE\\ReactOS\\OpenGL";
static Drv_Opengl_Info CustomDrvInfo;
static CUSTOM_DRIVER_STATE CustomDriverState = OGL_CD_NOT_QUERIED;

/*
 * What a WDDM adapter answered the first time one did. Windows finds the installed
 * driver once per process (LoadAvailableDrivers) and every later lookup reads that back,
 * so the adapter is not opened again for each device context.
 */
static Drv_Opengl_Info WddmDrvInfo;
static ULONG WddmDrvFlags;
static BOOL WddmDrvFound = FALSE;

static void APIENTRY wglSetCurrentValue(PVOID value)
{
    IntSetCurrentICDPrivate(value);
}

static PVOID APIENTRY wglGetCurrentValue()
{
    return IntGetCurrentICDPrivate();
}

static DHGLRC APIENTRY wglGetDHGLRC(struct wgl_context* context)
{
    return context->dhglrc;
}

/*
 * The remaining callbacks an ICD is handed. The table is positional, so every one of
 * them has to be there even where the answer is "not available here": an ICD reads as
 * many entries as it knows about, whatever we claim to have passed.
 */

/* The DirectDraw surface behind the DC. Nothing here hands one out. */
static ULONG_PTR APIENTRY wglGetDdHandle(ULONG_PTR context)
{
    UNREFERENCED_PARAMETER(context);
    return 0;
}

/* What an ICD hands over when it presents through the compositor */
typedef struct _ICD_COMPOSED_PRESENT
{
    DWORD Type;                 /* 2, or 3 from an ICD that also names a format */
    DWORD Flags;                /* 1: wait for the compositor's frame */
    LUID AdapterLuid;
    ULONG_PTR Resource;         /* the ICD's own back buffer, given back to it */
    RECT UpdateRect;
} ICD_COMPOSED_PRESENT;

/* What DrvPresentBuffers is called with: the surface to draw into, or none to present itself */
typedef struct _ICD_PRESENT_TARGET
{
    HANDLE Surface;
    LUID AdapterLuid;
    ULONG64 UpdateId;
    ULONG_PTR Resource;
} ICD_PRESENT_TARGET;

typedef HRESULT (WINAPI *PFN_GET_WINDOW_SHARED_SURFACE)(HWND, LUID, HMONITOR, DWORD, UINT*, HANDLE*, ULONG64*);
typedef HRESULT (WINAPI *PFN_UPDATE_WINDOW_SHARED_SURFACE)(HWND, ULONG64, DWORD, HMONITOR, const RECT*);

static PFN_GET_WINDOW_SHARED_SURFACE pfnGetWindowSharedSurface;
static PFN_UPDATE_WINDOW_SHARED_SURFACE pfnUpdateWindowSharedSurface;
static INIT_ONCE SharedSurfaceInit = INIT_ONCE_STATIC_INIT;

static
BOOL
CALLBACK
IntLoadSharedSurfaceRoutines(
    _Inout_ PINIT_ONCE InitOnce,
    _In_opt_ PVOID Parameter,
    _Out_opt_ PVOID *Context)
{
    HMODULE hDwm;
    PFN_GET_WINDOW_SHARED_SURFACE GetSurface;
    PFN_UPDATE_WINDOW_SHARED_SURFACE UpdateSurface;

    UNREFERENCED_PARAMETER(InitOnce);
    UNREFERENCED_PARAMETER(Parameter);
    UNREFERENCED_PARAMETER(Context);

    hDwm = LoadLibraryW(L"dwmapi.dll");
    if (!hDwm)
        return FALSE;

    GetSurface = (PFN_GET_WINDOW_SHARED_SURFACE)GetProcAddress(hDwm, MAKEINTRESOURCEA(100));
    UpdateSurface = (PFN_UPDATE_WINDOW_SHARED_SURFACE)GetProcAddress(hDwm, MAKEINTRESOURCEA(101));
    if (!GetSurface || !UpdateSurface)
    {
        FreeLibrary(hDwm);
        return FALSE;
    }

    pfnGetWindowSharedSurface = GetSurface;
    pfnUpdateWindowSharedSurface = UpdateSurface;
    return TRUE;
}

/**
 * @brief The composed present: the ICD draws into the surface the DWM composes the window from.
 *
 * @param hdc The DC being presented.
 * @param present The ICD's ICD_COMPOSED_PRESENT.
 *
 * @return TRUE when the frame was handed on; without a compositor the ICD presents it itself.
 */
static
BOOL
APIENTRY
wglPresentBuffers(
    _In_ HDC hdc,
    _In_ PVOID present)
{
    const ICD_COMPOSED_PRESENT* Present = present;
    struct ICD_Data* data;
    ICD_PRESENT_TARGET Target;
    UINT Format = 88; /* DXGI_FORMAT_B8G8R8X8_UNORM */
    DWORD Flags;
    HWND hwnd;
    HRESULT hr;

    if (!Present || (Present->Type != 2 && Present->Type != 3) || Present->Flags > 1)
        return FALSE;

    data = IntGetIcdData(hdc);
    hwnd = WindowFromDC(hdc);
    if (!data || !data->DrvPresentBuffers || !hwnd ||
        !InitOnceExecuteOnce(&SharedSurfaceInit, IntLoadSharedSurfaceRoutines, NULL, NULL))
        return FALSE;

    Flags = Present->Flags;
    if (Present->Type == 3)
        Flags |= 0x10;

    ZeroMemory(&Target, sizeof(Target));
    Target.AdapterLuid = Present->AdapterLuid;
    Target.Resource = Present->Resource;
    hr = pfnGetWindowSharedSurface(hwnd, Present->AdapterLuid, NULL, Flags, &Format,
                                   &Target.Surface, &Target.UpdateId);

    /* Not composed, or composed through GDI: the ICD presents to the window as it would alone */
    if (FAILED(hr) || hr == DWM_S_GDI_REDIRECTION_SURFACE_BLT_VIA_GDI)
    {
        Target.Surface = NULL;
        if (FAILED(hr))
            Target.UpdateId = 0;
    }
    else if (!Target.Surface)
    {
        return TRUE;
    }

    if (!data->DrvPresentBuffers(hdc, &Target))
        return FALSE;

    if (Target.Surface)
    {
        const RECT *Update = Present->Type == 2 ? &Present->UpdateRect : NULL;
        pfnUpdateWindowSharedSurface(hwnd, Target.UpdateId, Present->Flags, NULL, Update);
    }
    return TRUE;
}

/* A present into the window's GDI redirection surface, which is not a GPU allocation here */
static
BOOL
APIENTRY
wglPresentToRedirectionSurface(
    _In_ HDC hdc,
    _In_ PVOID present)
{
    UNREFERENCED_PARAMETER(hdc);
    UNREFERENCED_PARAMETER(present);
    return FALSE;
}

static
BOOL
APIENTRY
wglSubmitPresentToRedirectionSurface(
    _In_ HDC hdc,
    _In_ PVOID present)
{
    UNREFERENCED_PARAMETER(hdc);
    UNREFERENCED_PARAMETER(present);
    return FALSE;
}

/* The adapter the ICD was loaded for, which it opens through D3DKMT */
static BOOL APIENTRY wglGetAdapterLuid(HDC hdc, LUID* pAdapterLuid)
{
    D3DKMT_OPENADAPTERFROMHDC OpenAdapter;
    D3DKMT_CLOSEADAPTER CloseAdapter;

    if (!pAdapterLuid)
        return FALSE;

    /* Asked while the ICD is still loading, so the adapter is reopened rather
       than read back from the ICD this call would otherwise have to load */
    ZeroMemory(&OpenAdapter, sizeof(OpenAdapter));
    OpenAdapter.hDc = hdc;

    if (!NT_SUCCESS(D3DKMTOpenAdapterFromHdc(&OpenAdapter)))
        return FALSE;

    *pAdapterLuid = OpenAdapter.AdapterLuid;

    ZeroMemory(&CloseAdapter, sizeof(CloseAdapter));
    CloseAdapter.hAdapter = OpenAdapter.hAdapter;
    D3DKMTCloseAdapter(&CloseAdapter);

    return TRUE;
}

/* Exclusive fullscreen, which needs a display path this stack does not drive yet */
static BOOL APIENTRY wglCheckFullscreenSupport(HDC hdc, PVOID request)
{
    UNREFERENCED_PARAMETER(hdc);
    UNREFERENCED_PARAMETER(request);
    return FALSE;
}

/* GDI entry points (win32k) */
extern INT APIENTRY GdiDescribePixelFormat(HDC hdc, INT ipfd, UINT cjpfd, PPIXELFORMATDESCRIPTOR ppfd);
extern BOOL APIENTRY GdiSetPixelFormat(HDC hdc, INT ipfd);
extern BOOL APIENTRY GdiSwapBuffers(HDC hdc);

/**
 * @brief Reads an adapter's type, which says what part it plays on a hybrid system.
 *
 * @param hAdapter The adapter to ask.
 * @param pType Receives the type bits.
 *
 * @return TRUE when the adapter answered.
 */
static BOOL IntGetAdapterType(D3DKMT_HANDLE hAdapter, D3DKMT_ADAPTERTYPE* pType)
{
    D3DKMT_QUERYADAPTERINFO QueryInfo;

    ZeroMemory(pType, sizeof(*pType));
    ZeroMemory(&QueryInfo, sizeof(QueryInfo));
    QueryInfo.hAdapter = hAdapter;
    QueryInfo.Type = KMTQAITYPE_ADAPTERTYPE;
    QueryInfo.pPrivateDriverData = pType;
    QueryInfo.PrivateDriverDataSize = sizeof(*pType);

    return NT_SUCCESS(D3DKMTQueryAdapterInfo(&QueryInfo));
}

/**
 * @brief Finds the adapter that renders for a display driven by another one.
 *
 * On a hybrid system the panel hangs off the integrated adapter, or off no adapter at
 * all when the display is indirect, while the OpenGL driver belongs to the discrete one.
 * Rendering has to follow the driver, so the display's adapter is swapped for its
 * partner here.
 *
 * @param DisplayType The type of the adapter the device context sits on.
 * @param phAdapter Receives the adapter to render with, left alone when there is none.
 *
 * @return TRUE when another adapter took over.
 */
static BOOL IntGetHybridRenderAdapter(D3DKMT_ADAPTERTYPE DisplayType, D3DKMT_HANDLE* phAdapter)
{
    D3DKMT_ENUMADAPTERS2 Enum;
    D3DKMT_CLOSEADAPTER CloseAdapter;
    D3DKMT_ADAPTERTYPE Type;
    ULONG Index, Chosen = 0;
    BOOL Found = FALSE;

    ZeroMemory(&Enum, sizeof(Enum));
    if (!NT_SUCCESS(D3DKMTEnumAdapters2(&Enum)) || (Enum.NumAdapters == 0))
        return FALSE;

    Enum.pAdapters = HeapAlloc(GetProcessHeap(), 0,
                               Enum.NumAdapters * sizeof(D3DKMT_ADAPTERINFO));
    if (!Enum.pAdapters)
        return FALSE;

    if (!NT_SUCCESS(D3DKMTEnumAdapters2(&Enum)))
    {
        HeapFree(GetProcessHeap(), 0, Enum.pAdapters);
        return FALSE;
    }

    for (Index = 0; Index < Enum.NumAdapters; Index++)
    {
        if (!IntGetAdapterType(Enum.pAdapters[Index].hAdapter, &Type))
            continue;

        /* An indirect display is driven by whichever adapter the firmware posted */
        if (DisplayType.IndirectDisplayDevice ? Type.PostDevice : Type.HybridDiscrete)
        {
            Chosen = Index;
            Found = TRUE;
            break;
        }
    }

    if (Found)
    {
        TRACE("Rendering on adapter %lu rather than the one driving the display.\n", Chosen);

        ZeroMemory(&CloseAdapter, sizeof(CloseAdapter));
        CloseAdapter.hAdapter = *phAdapter;
        D3DKMTCloseAdapter(&CloseAdapter);

        *phAdapter = Enum.pAdapters[Chosen].hAdapter;
        Enum.pAdapters[Chosen].hAdapter = 0;
    }

    /* Every adapter the enumeration opened and nobody kept */
    for (Index = 0; Index < Enum.NumAdapters; Index++)
    {
        if (Enum.pAdapters[Index].hAdapter == 0)
            continue;

        ZeroMemory(&CloseAdapter, sizeof(CloseAdapter));
        CloseAdapter.hAdapter = Enum.pAdapters[Index].hAdapter;
        D3DKMTCloseAdapter(&CloseAdapter);
    }

    HeapFree(GetProcessHeap(), 0, Enum.pAdapters);

    return Found;
}

/**
 * @brief Asks a WDDM adapter for the ICD it wants loaded.
 *
 * A WDDM driver does not answer the OPENGL_GETINFO escape and has no entry under
 * OpenGLDrivers. The adapter names its ICD outright, so the display is opened through
 * D3DKMT and asked, and the answer is a file name to load rather than something to
 * look up.
 *
 * @param hdc The device context whose display is asked.
 * @param DllName Receives the ICD file name.
 * @param cchDllName Its size, in characters.
 * @param pVersion Receives the driver interface version the ICD reports.
 * @param pFlags Receives the driver flags, which say whether the ICD owns the
 *        pixel formats of the DC.
 *
 * @return TRUE when a WDDM adapter named an ICD.
 */
static BOOL IntGetWddmIcd(HDC hdc, LPWSTR DllName, DWORD cchDllName, PULONG pVersion,
                          PULONG pFlags)
{
    D3DKMT_OPENADAPTERFROMHDC OpenAdapter;
    D3DKMT_QUERYADAPTERINFO QueryInfo;
    D3DKMT_CLOSEADAPTER CloseAdapter;
    D3DKMT_OPENGLINFO OpenGlInfo;
    D3DKMT_ADAPTERTYPE AdapterType;
    NTSTATUS Status;

    ZeroMemory(&OpenAdapter, sizeof(OpenAdapter));
    OpenAdapter.hDc = hdc;

    Status = D3DKMTOpenAdapterFromHdc(&OpenAdapter);
    if (!NT_SUCCESS(Status))
    {
        TRACE("No WDDM adapter behind this DC (0x%08lx).\n", Status);
        return FALSE;
    }

    /* The adapter driving the display is not always the one holding the OpenGL driver */
    if (IntGetAdapterType(OpenAdapter.hAdapter, &AdapterType) &&
        (AdapterType.HybridIntegrated || AdapterType.IndirectDisplayDevice))
    {
        IntGetHybridRenderAdapter(AdapterType, &OpenAdapter.hAdapter);
    }

    ZeroMemory(&OpenGlInfo, sizeof(OpenGlInfo));
    ZeroMemory(&QueryInfo, sizeof(QueryInfo));
    QueryInfo.hAdapter = OpenAdapter.hAdapter;
    QueryInfo.Type = KMTQAITYPE_UMOPENGLINFO;
    QueryInfo.pPrivateDriverData = &OpenGlInfo;
    QueryInfo.PrivateDriverDataSize = sizeof(OpenGlInfo);

    Status = D3DKMTQueryAdapterInfo(&QueryInfo);

    /* The file the adapter names is being replaced right now, so it is not to be loaded */
    if (NT_SUCCESS(Status))
    {
        ULONG UpdateInProgress = 0;

        ZeroMemory(&QueryInfo, sizeof(QueryInfo));
        QueryInfo.hAdapter = OpenAdapter.hAdapter;
        QueryInfo.Type = KMTQAITYPE_CHECKDRIVERUPDATESTATUS;
        QueryInfo.pPrivateDriverData = &UpdateInProgress;
        QueryInfo.PrivateDriverDataSize = sizeof(UpdateInProgress);

        if (NT_SUCCESS(D3DKMTQueryAdapterInfo(&QueryInfo)) && UpdateInProgress)
        {
            TRACE("The adapter's driver is being updated.\n");
            Status = STATUS_DEVICE_NOT_READY;
        }
    }

    ZeroMemory(&CloseAdapter, sizeof(CloseAdapter));
    CloseAdapter.hAdapter = OpenAdapter.hAdapter;
    D3DKMTCloseAdapter(&CloseAdapter);

    if (!NT_SUCCESS(Status))
    {
        TRACE("The adapter reports no OpenGL ICD (0x%08lx).\n", Status);
        return FALSE;
    }

    OpenGlInfo.UmdOpenGlIcdFileName[RTL_NUMBER_OF(OpenGlInfo.UmdOpenGlIcdFileName) - 1] = 0;
    if (OpenGlInfo.UmdOpenGlIcdFileName[0] == 0)
    {
        TRACE("The adapter named no OpenGL ICD.\n");
        return FALSE;
    }

    if (FAILED(StringCchCopyW(DllName, cchDllName, OpenGlInfo.UmdOpenGlIcdFileName)))
    {
        ERR("ICD name does not fit: %S.\n", OpenGlInfo.UmdOpenGlIcdFileName);
        return FALSE;
    }

    *pVersion = OpenGlInfo.Version;
    *pFlags = OpenGlInfo.Flags;
    TRACE("WDDM adapter wants ICD %S, version %lu, flags 0x%lx.\n",
          DllName, OpenGlInfo.Version, OpenGlInfo.Flags);

    return TRUE;
}

/* Retrieves the ICD data (driver version + relevant DLL entry points) for a device context */
struct ICD_Data* IntGetIcdData(HDC hdc)
{
    int ret;
    DWORD dwInput, dwValueType, Version, DriverVersion, Flags;
    Drv_Opengl_Info DrvInfo;
    pDrv_Opengl_Info pDrvInfo;
    struct ICD_Data* data;
    HKEY OglKey = NULL;
    HKEY DrvKey, CustomKey;
    WCHAR DllName[MAX_PATH];
    BOOL bWddmIcd = FALSE;
    ULONG WddmFlags = 0;

    BOOL (WINAPI *DrvValidateVersion)(DWORD);
    void (WINAPI *DrvSetCallbackProcs)(int nProcs, PROC* pProcs);

    /* The following code is ReactOS specific and allows us to easily load an arbitrary ICD:
     * It checks HKCU\Software\ReactOS\OpenGL for a custom ICD and will always load it
     * no matter what driver the DC is associated with. It can also force using the
     * built-in Software Implementation*/
    if(CustomDriverState == OGL_CD_NOT_QUERIED)
    {
        /* Only do this once so there's not any significant performance penalty */
        CustomDriverState = OGL_CD_NONE;
        memset(&CustomDrvInfo, 0, sizeof(Drv_Opengl_Info));

        ret = RegOpenKeyExW(HKEY_CURRENT_USER, CustomDrivers_Key, 0, KEY_READ, &CustomKey);
        if(ret != ERROR_SUCCESS)
            goto custom_end;

        dwInput = sizeof(CustomDrvInfo.DriverName);
        ret = RegQueryValueExW(CustomKey, L"", 0, &dwValueType, (LPBYTE)CustomDrvInfo.DriverName, &dwInput);
        RegCloseKey(CustomKey);

        if((ret != ERROR_SUCCESS) || (dwValueType != REG_SZ) || !wcslen(CustomDrvInfo.DriverName))
            goto custom_end;

        if(!_wcsicmp(CustomDrvInfo.DriverName, L"ReactOS Software Implementation"))
        {
            /* Always announce the fact that we're forcing ROSSWI */
            ERR("Forcing ReactOS Software Implementation\n");
            CustomDriverState = OGL_CD_ROSSWI;
            return NULL;
        }

        ret = RegOpenKeyExW(HKEY_LOCAL_MACHINE, OpenGLDrivers_Key, 0, KEY_READ, &OglKey);
        if(ret != ERROR_SUCCESS)
            goto custom_end;

        ret = RegOpenKeyExW(OglKey, CustomDrvInfo.DriverName, 0, KEY_READ, &OglKey);
        if(ret != ERROR_SUCCESS)
            goto custom_end;

        dwInput = sizeof(CustomDrvInfo.Version);
        ret = RegQueryValueExW(OglKey, L"Version", 0, &dwValueType, (LPBYTE)&CustomDrvInfo.Version, &dwInput);
        if((ret != ERROR_SUCCESS) || (dwValueType != REG_DWORD))
            goto custom_end;

        dwInput = sizeof(DriverVersion);
        ret = RegQueryValueExW(OglKey, L"DriverVersion", 0, &dwValueType, (LPBYTE)&CustomDrvInfo.DriverVersion, &dwInput);
        CustomDriverState = OGL_CD_CUSTOM_ICD;

        /* Always announce the fact that we're overriding the default driver */
        ERR("Overriding the default OGL ICD with %S\n", CustomDrvInfo.DriverName);

custom_end:
        if(OglKey)
            RegCloseKey(OglKey);
        RegCloseKey(CustomKey);
    }

    /* If there's a custom ICD or ROSSWI was requested use it, otherwise proceed as usual */
    if(CustomDriverState == OGL_CD_CUSTOM_ICD)
    {
        pDrvInfo = &CustomDrvInfo;
    }
    else if(CustomDriverState == OGL_CD_ROSSWI)
    {
        return NULL;
    }
    else if(WddmDrvFound)
    {
        /* Already asked an adapter once, and this is what it said */
        bWddmIcd = TRUE;
        DrvInfo = WddmDrvInfo;
        WddmFlags = WddmDrvFlags;
        pDrvInfo = &DrvInfo;
    }
    else if(IntGetWddmIcd(hdc, DllName, RTL_NUMBER_OF(DllName), &DrvInfo.DriverVersion, &WddmFlags))
    {
        /* The adapter named its ICD, so that name is also what identifies it here */
        bWddmIcd = TRUE;
        /*
         * What the adapter reports is the driver's own version, the one DrvValidateVersion
         * is asked about. The interface version is this loader's, and it is always 2.
         */
        DrvInfo.Version = OPENGL_ICD_INTERFACE_VERSION;
        StringCchCopyW(DrvInfo.DriverName, RTL_NUMBER_OF(DrvInfo.DriverName), DllName);
        pDrvInfo = &DrvInfo;

        WddmDrvInfo = DrvInfo;
        WddmDrvFlags = WddmFlags;
        WddmDrvFound = TRUE;
    }
    else
    {
        /* First, see if the driver supports this */
        dwInput = OPENGL_GETINFO;
        ret = ExtEscape(hdc, QUERYESCSUPPORT, sizeof(DWORD), (LPCSTR)&dwInput, 0, NULL);

        /* Driver doesn't support opengl */
        if(ret <= 0)
            return NULL;

        /* Query for the ICD DLL name and version */
        dwInput = OPENGL_GETINFO_DRVNAME;
        ret = ExtEscape(hdc, OPENGL_GETINFO, sizeof(DWORD), (LPCSTR)&dwInput, sizeof(DrvInfo), (LPSTR)&DrvInfo);

        if(ret <= 0)
        {
            ERR("Driver claims to support OPENGL_GETINFO escape code, but doesn't. ret: %X\n", ret);
            return NULL;
        }

        pDrvInfo = &DrvInfo;
    }

    /* Protect the list while we are loading*/
    EnterCriticalSection(&icdload_cs);

    /* Search for it in the list of already loaded modules */
    data = ICD_Data_List;
    while(data)
    {
        if(!_wcsicmp(data->DriverName, pDrvInfo->DriverName))
        {
            /* Found it */
            TRACE("Found already loaded %p.\n", data);
            LeaveCriticalSection(&icdload_cs);
            return data;
        }
        data = data->next;
    }

    /* A WDDM adapter already named the file, so there is nothing to look up */
    if(bWddmIcd)
    {
        Version = DrvInfo.Version;
        DriverVersion = DrvInfo.DriverVersion;
        Flags = WddmFlags;
        TRACE("DLL name is %S, Version %lx, Flags %lx.\n", DllName, Version, Flags);
        goto LoadIcd;
    }

    /* It was still not loaded, look for it in the registry */
    ret = RegOpenKeyExW(HKEY_LOCAL_MACHINE, OpenGLDrivers_Key, 0, KEY_READ, &OglKey);
    if(ret != ERROR_SUCCESS)
    {
        ERR("Failed to open the OpenGLDrivers key.\n");
        goto end;
    }
    ret = RegOpenKeyExW(OglKey, pDrvInfo->DriverName, 0, KEY_READ, &DrvKey);
    if(ret != ERROR_SUCCESS)
    {
        /* Some driver installer just provide the DLL name, like the Matrox G400 */
        TRACE("No driver subkey for %S, trying to get DLL name directly.\n", pDrvInfo->DriverName);
        dwInput = sizeof(DllName);
        ret = RegQueryValueExW(OglKey, pDrvInfo->DriverName, 0, &dwValueType, (LPBYTE)DllName, &dwInput);
        if((ret != ERROR_SUCCESS) || (dwValueType != REG_SZ))
        {
            ERR("Unable to get ICD DLL name!\n");
            RegCloseKey(OglKey);
            goto end;
        }
        Version = DriverVersion = Flags = 0;
        TRACE("DLL name is %S.\n", DllName);
    }
    else
    {
        /* The driver have a subkey for the ICD */
        TRACE("Querying details from registry for %S.\n", pDrvInfo->DriverName);
        dwInput = sizeof(DllName);
        ret = RegQueryValueExW(DrvKey, L"Dll", 0, &dwValueType, (LPBYTE)DllName, &dwInput);
        if((ret != ERROR_SUCCESS) || (dwValueType != REG_SZ))
        {
            ERR("Unable to get ICD DLL name!.\n");
            RegCloseKey(DrvKey);
            RegCloseKey(OglKey);
            goto end;
        }

        dwInput = sizeof(Version);
        ret = RegQueryValueExW(DrvKey, L"Version", 0, &dwValueType, (LPBYTE)&Version, &dwInput);
        if((ret != ERROR_SUCCESS) || (dwValueType != REG_DWORD))
        {
            WARN("No version in driver subkey\n");
        }
        else if(Version != pDrvInfo->Version)
        {
            ERR("Version mismatch between registry (%lu) and display driver (%lu).\n", Version, pDrvInfo->Version);
            RegCloseKey(DrvKey);
            RegCloseKey(OglKey);
            goto end;
        }

        dwInput = sizeof(DriverVersion);
        ret = RegQueryValueExW(DrvKey, L"DriverVersion", 0, &dwValueType, (LPBYTE)&DriverVersion, &dwInput);
        if((ret != ERROR_SUCCESS) || (dwValueType != REG_DWORD))
        {
            WARN("No driver version in driver subkey\n");
        }
        else if(DriverVersion != pDrvInfo->DriverVersion)
        {
            ERR("Driver version mismatch between registry (%lu) and display driver (%lu).\n", DriverVersion, pDrvInfo->DriverVersion);
            RegCloseKey(DrvKey);
            RegCloseKey(OglKey);
            goto end;
        }

        dwInput = sizeof(Flags);
        ret = RegQueryValueExW(DrvKey, L"Flags", 0, &dwValueType, (LPBYTE)&Flags, &dwInput);
        if((ret != ERROR_SUCCESS) || (dwValueType != REG_DWORD))
        {
            WARN("No driver version in driver subkey\n");
            Flags = 0;
        }

        /* We're done */
        RegCloseKey(DrvKey);
        TRACE("DLL name is %S, Version %lx, DriverVersion %lx, Flags %lx.\n", DllName, Version, DriverVersion, Flags);
    }
    /* No need for this anymore */
    RegCloseKey(OglKey);

LoadIcd:
    /* So far so good, allocate data */
    data = HeapAlloc(GetProcessHeap(), 0, sizeof(*data));
    if(!data)
    {
        ERR("Unable to allocate ICD data!\n");
        goto end;
    }

    /* Load the library */
    data->hModule = LoadLibraryW(DllName);
    if(!data->hModule)
    {
        ERR("Could not load the ICD DLL: %S.\n", DllName);
        HeapFree(GetProcessHeap(), 0, data);
        data = NULL;
        goto end;
    }

    /*
     * Validate version, if needed.
     * Some drivers (at least VBOX), initialize stuff upon this call.
     */
    DrvValidateVersion = (void*)GetProcAddress(data->hModule, "DrvValidateVersion");
    if(DrvValidateVersion)
    {
        if(!DrvValidateVersion(pDrvInfo->DriverVersion))
        {
            ERR("DrvValidateVersion failed!.\n");
            goto fail;
        }
    }

    /*
     * Pass the callbacks. The order is the contract, and an ICD reads the entries it
     * knows of rather than the count it was given, so all nine are passed.
     */
    DrvSetCallbackProcs = (void*)GetProcAddress(data->hModule, "DrvSetCallbackProcs");
    if(DrvSetCallbackProcs)
    {
        PROC callbacks[] = {
            (PROC)wglSetCurrentValue,
            (PROC)wglGetCurrentValue,
            (PROC)wglGetDHGLRC,
            (PROC)wglGetDdHandle,
            (PROC)wglPresentBuffers,
            (PROC)wglGetAdapterLuid,
            (PROC)wglCheckFullscreenSupport,
            (PROC)wglPresentToRedirectionSurface,
            (PROC)wglSubmitPresentToRedirectionSurface};
        DrvSetCallbackProcs(ARRAYSIZE(callbacks), callbacks);
    }

    /*
     * Get the DLL exports. Only a handful are the contract; the rest are offers, and a
     * WGL call that needs one an ICD does not serve fails on its own.
     */
#define DRV_LOAD(x) \
    data->x = (void*)GetProcAddress(data->hModule, #x)
    DRV_LOAD(DrvCopyContext);
    DRV_LOAD(DrvCreateContext);
    DRV_LOAD(DrvCreateLayerContext);
    DRV_LOAD(DrvDeleteContext);
    DRV_LOAD(DrvDescribeLayerPlane);
    DRV_LOAD(DrvDescribePixelFormat);
    DRV_LOAD(DrvGetLayerPaletteEntries);
    DRV_LOAD(DrvGetProcAddress);
    DRV_LOAD(DrvReleaseContext);
    DRV_LOAD(DrvRealizeLayerPalette);
    DRV_LOAD(DrvSetContext);
    DRV_LOAD(DrvSetLayerPaletteEntries);
    DRV_LOAD(DrvSetPixelFormat);
    DRV_LOAD(DrvShareLists);
    DRV_LOAD(DrvSwapBuffers);
    DRV_LOAD(DrvSwapLayerBuffers);
    DRV_LOAD(DrvSwapMultipleBuffers);
    DRV_LOAD(DrvPresentBuffers);
#undef DRV_LOAD

    /* A context has to be creatable, usable and destroyable, whatever else is missing */
    if(!data->DrvCreateContext && !data->DrvCreateLayerContext)
    {
        ERR("%S creates no context!\n", DllName);
        goto fail;
    }

    if(!data->DrvDeleteContext || !data->DrvSetContext || !data->DrvReleaseContext)
    {
        ERR("%S cannot make a context current!\n", DllName);
        goto fail;
    }

    /* A driver that owns the pixel formats of its DCs has to serve all three */
    if((Flags & OPENGL_ICD_PIXELFORMATS) &&
       (!data->DrvDescribePixelFormat || !data->DrvSetPixelFormat || !data->DrvSwapBuffers))
    {
        ERR("%S owns the pixel formats but does not serve them!\n", DllName);
        goto fail;
    }

    /*
     * Let's see if GDI should handle this instead of the ICD DLL. A WDDM adapter is
     * never the one to ask: its pixel formats are the ICD's own.
     */
    // FIXME: maybe there is a better way
    if (!bWddmIcd && GdiDescribePixelFormat(hdc, 0, 0, NULL) != 0)
    {
        /* GDI knows what to do with that. Override */
        TRACE("Forwarding WGL calls to win32k!\n");
        data->DrvDescribePixelFormat = GdiDescribePixelFormat;
        data->DrvSetPixelFormat = GdiSetPixelFormat;
        data->DrvSwapBuffers = GdiSwapBuffers;
    }

    /* Copy the DriverName */
    wcscpy(data->DriverName, pDrvInfo->DriverName);

    /* Push the list */
    data->next = ICD_Data_List;
    ICD_Data_List = data;

    TRACE("Returning %p.\n", data);
    TRACE("ICD driver %S (%S) successfully loaded.\n", pDrvInfo->DriverName, DllName);

end:
    /* Unlock and return */
    LeaveCriticalSection(&icdload_cs);
    return data;

fail:
    LeaveCriticalSection(&icdload_cs);
    FreeLibrary(data->hModule);
    HeapFree(GetProcessHeap(), 0, data);
    return NULL;
}

void IntDeleteAllICDs(void)
{
    struct ICD_Data* data;

    EnterCriticalSection(&icdload_cs);

    while (ICD_Data_List != NULL)
    {
        data = ICD_Data_List;
        ICD_Data_List = data->next;

        FreeLibrary(data->hModule);
        HeapFree(GetProcessHeap(), 0, data);
    }
}
