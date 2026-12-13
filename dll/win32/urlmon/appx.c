/*
 * PROJECT:     ReactOS URL Moniker
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Package protocol and web platform security manager exports
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "urlmon_main.h"
#include <appmodel.h>
#include <oleauto.h>
#include <shlwapi.h>
#include <pathcch.h>
#include <stdlib.h>
#include <wchar.h>

/* Not declared by the SDK headers */
VOID
WINAPI
RaiseFailFastException(
    _In_opt_ PEXCEPTION_RECORD ExceptionRecord,
    _In_opt_ PCONTEXT ContextRecord,
    _In_ DWORD Flags);

/* Private interfaces. The names are ours; the IIDs, method order and parameters are Windows' */

/* {49d33aad-f985-4b70-97a0-28eceb6523bf} */
static const IID IID_AxWebSecurityManager = { 0x49d33aad, 0xf985, 0x4b70, { 0x97, 0xa0, 0x28, 0xec, 0xeb, 0x65, 0x23, 0xbf } };
/* {e4dfc97c-9bef-4803-8ce1-0f980df7c847} */
static const IID IID_AxHostSecurityManager = { 0xe4dfc97c, 0x9bef, 0x4803, { 0x8c, 0xe1, 0x0f, 0x98, 0x0d, 0xf7, 0xc8, 0x47 } };
/* {52bd745b-e893-4f3c-a160-2a27cdfcd8e4} */
static const IID IID_AxHostRegistration = { 0x52bd745b, 0xe893, 0x4f3c, { 0xa1, 0x60, 0x2a, 0x27, 0xcd, 0xfc, 0xd8, 0xe4 } };
/* {3426c931-d253-4348-8089-dd5ee50618fe} */
static const IID IID_AxPermanentMarker = { 0x3426c931, 0xd253, 0x4348, { 0x80, 0x89, 0xdd, 0x5e, 0xe5, 0x06, 0x18, 0xfe } };
/* {b71ed60f-bb28-43cc-8ee0-46533c6ff5aa} */
static const IID IID_AxZonePolicies = { 0xb71ed60f, 0xbb28, 0x43cc, { 0x8e, 0xe0, 0x46, 0x53, 0x3c, 0x6f, 0xf5, 0xaa } };
/* {7bfa68b6-7abe-42ca-bf48-b180ae81cd20} */
static const IID IID_AxUrlHelper = { 0x7bfa68b6, 0x7abe, 0x42ca, { 0xbf, 0x48, 0xb1, 0x80, 0xae, 0x81, 0xcd, 0x20 } };
/* {2fe6ec6e-da7e-4b2a-a8f9-90b289061f20} */
static const IID IID_AxResourceMap2 = { 0x2fe6ec6e, 0xda7e, 0x4b2a, { 0xa8, 0xf9, 0x90, 0xb2, 0x89, 0x06, 0x1f, 0x20 } };

/* {cf1d4974-e098-42fa-b50b-08fe3e415778} */
static const IID IID_AxZoneInternal = { 0xcf1d4974, 0xe098, 0x42fa, { 0xb5, 0x0b, 0x08, 0xfe, 0x3e, 0x41, 0x57, 0x78 } };
/* {c90db44a-1902-451e-bdf0-5c89660b528c} */
static const IID IID_AxEdgeExtension = { 0xc90db44a, 0x1902, 0x451e, { 0xbd, 0xf0, 0x5c, 0x89, 0x66, 0x0b, 0x52, 0x8c } };
/* {f98ce1cb-901b-41f4-bf42-83d51895e1e2} */
static const IID IID_AxResourceCandidate = { 0xf98ce1cb, 0x901b, 0x41f4, { 0xbf, 0x42, 0x83, 0xd5, 0x18, 0x95, 0xe1, 0xe2 } };
/* {62764ca1-bfe2-43a7-a3d9-d1f429ce7f1f} */
static const GUID SID_AxProtocolLog = { 0x62764ca1, 0xbfe2, 0x43a7, { 0xa3, 0xd9, 0xd1, 0xf4, 0x29, 0xce, 0x7f, 0x1f } };
/* {91356683-97ae-4ebe-8430-5c8cf0f907a0} */
static const IID IID_AxProtocolLog = { 0x91356683, 0x97ae, 0x4ebe, { 0x84, 0x30, 0x5c, 0x8c, 0xf0, 0xf9, 0x07, 0xa0 } };
/* {bae73c26-d62c-419a-b046-5c3ad95ea5b1} */
static const GUID SID_AxResourceMapSource = { 0xbae73c26, 0xd62c, 0x419a, { 0xb0, 0x46, 0x5c, 0x3a, 0xd9, 0x5e, 0xa5, 0xb1 } };
/* {5ee3bae8-6aa5-4a6f-8ea5-397c52e7b6df} */
static const IID IID_AxResourceMapSource = { 0x5ee3bae8, 0x6aa5, 0x4a6f, { 0x8e, 0xa5, 0x39, 0x7c, 0x52, 0xe7, 0xb6, 0xdf } };
/* {3158be30-3482-4188-ab37-a6d8290e83fa} */
static const GUID SID_AxByteCodeFactory = { 0x3158be30, 0x3482, 0x4188, { 0xab, 0x37, 0xa6, 0xd8, 0x29, 0x0e, 0x83, 0xfa } };
/* {9fc5f883-cbd8-4633-8e3f-983880d2f9f6} */
static const IID IID_AxByteCodeFactory = { 0x9fc5f883, 0xcbd8, 0x4633, { 0x8e, 0x3f, 0x98, 0x38, 0x80, 0xd2, 0xf9, 0xf6 } };
/* IInternetBindInfoEx, which the SDK headers here lack: {a3e015b7-a82c-4dcd-a150-569aeeed36ab} */
static const IID IID_AxBindInfoEx = { 0xa3e015b7, 0xa82c, 0x4dcd, { 0xa1, 0x50, 0x56, 0x9a, 0xee, 0xed, 0x36, 0xab } };

/* {10200490-fa38-11d0-ac0e-00a0c90fffc0} */
static const GUID AxConfirmObjectSafety = { 0x10200490, 0xfa38, 0x11d0, { 0xac, 0x0e, 0x00, 0xa0, 0xc9, 0x0f, 0xff, 0xc0 } };

/* IUri property bits from Uri_PROPERTY */
#define AX_HAS_ABSOLUTE_URI      (1 << Uri_PROPERTY_ABSOLUTE_URI)
#define AX_HAS_FRAGMENT          (1 << Uri_PROPERTY_FRAGMENT)
#define AX_HAS_HOST              (1 << Uri_PROPERTY_HOST)
#define AX_HAS_PASSWORD          (1 << Uri_PROPERTY_PASSWORD)
#define AX_HAS_PATH              (1 << Uri_PROPERTY_PATH)
#define AX_HAS_QUERY             (1 << Uri_PROPERTY_QUERY)
#define AX_HAS_SCHEME_NAME       (1 << Uri_PROPERTY_SCHEME_NAME)
#define AX_HAS_USER_NAME         (1 << Uri_PROPERTY_USER_NAME)
#define AX_HAS_PORT              (1 << Uri_PROPERTY_PORT)

/* CreateUri flag sets; the private bits Windows adds are left out since Wine ignores them */
#define AX_URI_PLAIN             (Uri_CREATE_IE_SETTINGS | Uri_CREATE_NO_DECODE_EXTRA_INFO)
#define AX_URI_RELATIVE          (AX_URI_PLAIN | Uri_CREATE_ALLOW_RELATIVE)
#define AX_URI_FILE              (AX_URI_PLAIN | Uri_CREATE_ALLOW_IMPLICIT_FILE_SCHEME)
#define AX_URI_WEB               (AX_URI_FILE | Uri_CREATE_CANONICALIZE | Uri_CREATE_CRACK_UNKNOWN_SCHEMES | Uri_CREATE_PRE_PROCESS_HTML_URI)

/* Zone and action flags that change how a URL string is parsed or judged */
#define AX_MUTZ_ACCEPT_WILDCARD  0x0080
#define AX_PUAF_ENFORCE_RESTRICTED 0x0100

/* Package names are at most 50 characters */
#define AX_PACKAGE_NAME_CHARS    51

/* Longest ms-resource URI the resource map is asked about */
#define AX_RESOURCE_URI_CHARS    0x825

/* Longest file URL that is joined by hand instead of through urlmon */
#define AX_FILE_URL_CHARS        269

/* Ends the process the way a broken invariant does on Windows */
static
DECLSPEC_NORETURN
VOID
AxFailFast(VOID)
{
    RaiseFailFastException(NULL, NULL, 0);
    for (;;)
        TerminateProcess(GetCurrentProcess(), 0xC0000409);
}

static
VOID
AxRequire(
    _In_ BOOL Condition)
{
    if (!Condition)
        AxFailFast();
}

static
HRESULT
AxFromWin32(
    _In_ LONG Error)
{
    return HRESULT_FROM_WIN32(Error);
}

/* Matches the scheme exactly; S_FALSE from IUri becomes E_INVALIDARG */
static
HRESULT
AxSchemeMatches(
    _In_ IUri *Uri,
    _In_ LPCWSTR Scheme,
    _Out_ BOOL *Match)
{
    BSTR Name = NULL;
    HRESULT Status;

    *Match = FALSE;
    Status = IUri_GetSchemeName(Uri, &Name);
    if (Status == S_FALSE)
        Status = E_INVALIDARG;
    else if (SUCCEEDED(Status))
        *Match = !wcscmp(Name, Scheme);
    SysFreeString(Name);
    return Status;
}

static
BOOL
AxIsPackageSchemeName(
    _In_ LPCWSTR Name)
{
    return !wcscmp(Name, L"ms-appx") || !wcscmp(Name, L"ms-appx-web");
}

/* Package means ms-appx or ms-appx-web; Local is set for ms-appx only */
static
HRESULT
AxClassifyPackageUri(
    _In_ IUri *Uri,
    _Out_ BOOL *Package,
    _Out_ BOOL *Local)
{
    BOOL Web = FALSE;
    HRESULT Status;

    *Package = FALSE;
    *Local = FALSE;
    Status = AxSchemeMatches(Uri, L"ms-appx", Local);
    if (FAILED(Status))
        return Status;
    if (!*Local)
    {
        Status = AxSchemeMatches(Uri, L"ms-appx-web", &Web);
        if (FAILED(Status))
            return Status;
    }
    *Package = *Local || Web;
    return Status;
}

static
BOOL
AxIsLocalCompartment(
    _In_ IUri *Uri)
{
    BOOL Match;

    return SUCCEEDED(AxSchemeMatches(Uri, L"ms-appx", &Match)) && Match;
}

static
BOOL
AxIsWebCompartment(
    _In_ IUri *Uri)
{
    BOOL Match;

    return SUCCEEDED(AxSchemeMatches(Uri, L"ms-appx-web", &Match)) && Match;
}

/* NULL BSTRs compare as empty strings */
static
LPCWSTR
AxText(
    _In_opt_ BSTR Text)
{
    return Text ? Text : L"";
}

/* Package URL helper interface */
typedef struct _AX_URL_HELPER AX_URL_HELPER, *PAX_URL_HELPER;

typedef struct _AX_URL_HELPER_VTBL
{
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(AX_URL_HELPER *This, REFIID Iid, void **Object);
    ULONG (STDMETHODCALLTYPE *AddRef)(AX_URL_HELPER *This);
    ULONG (STDMETHODCALLTYPE *Release)(AX_URL_HELPER *This);
    HRESULT (STDMETHODCALLTYPE *ResolveHostAlias)(AX_URL_HELPER *This, IUri *Uri, IUri **Resolved);
    HRESULT (STDMETHODCALLTYPE *ResolveRelativeUriAgainstPackageRoot)(AX_URL_HELPER *This, IUri *Uri, IUri **Resolved);
    HRESULT (STDMETHODCALLTYPE *ConvertRelativeFilePathToUriString)(AX_URL_HELPER *This, LPCWSTR Path, SIZE_T *Length, LPWSTR *Result);
    HRESULT (STDMETHODCALLTYPE *ConvertRelativeFilePathToUri)(AX_URL_HELPER *This, LPCWSTR Path, IUri **Result);
    HRESULT (STDMETHODCALLTYPE *GetPackageDependencyStateForUri)(AX_URL_HELPER *This, IUri *Uri, BOOL *State);
    HRESULT (STDMETHODCALLTYPE *ResolveSourceUriAlias)(AX_URL_HELPER *This, IUri *Uri, BOOL *Aliased, IUri **Resolved);
    HRESULT (STDMETHODCALLTYPE *GetPackageFullNameForUri)(AX_URL_HELPER *This, IUri *Uri, LPWSTR *FullName);
    HRESULT (STDMETHODCALLTYPE *GetLowerCasePackageName)(AX_URL_HELPER *This, LPWSTR *Name);
    HRESULT (STDMETHODCALLTYPE *GetPackageFamilyName)(AX_URL_HELPER *This, LPWSTR *Name);
} AX_URL_HELPER_VTBL;

/* Package URL helper: what one or more packages of an application look like as URLs */
typedef struct _AX_PACKAGE_HOST
{
    BSTR Name;
    BSTR FullName;
} AX_PACKAGE_HOST;

struct _AX_URL_HELPER
{
    const AX_URL_HELPER_VTBL *lpVtbl;
    LONG References;
    const PACKAGE_INFO *Packages;
    UINT32 Count;
    AX_PACKAGE_HOST *Hosts;
    LPWSTR LowerName;
    IUnknown *ResourceMap;
    IServiceProvider *Services;
};

/* Host extension of the Edge processes; slots 4 and 6 are never called here */
typedef struct _AX_EDGE_EXTENSION AX_EDGE_EXTENSION;

typedef struct _AX_EDGE_EXTENSION_VTBL
{
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(AX_EDGE_EXTENSION *This, REFIID Iid, void **Object);
    ULONG (STDMETHODCALLTYPE *AddRef)(AX_EDGE_EXTENSION *This);
    ULONG (STDMETHODCALLTYPE *Release)(AX_EDGE_EXTENSION *This);
    HRESULT (STDMETHODCALLTYPE *GetSecurityId)(AX_EDGE_EXTENSION *This, IUri *Uri, BYTE *Id, DWORD *IdSize, DWORD_PTR Reserved, DWORD Extra);
    void *Slot4;
    HRESULT (STDMETHODCALLTYPE *MapUrlToZone)(AX_EDGE_EXTENSION *This, IUri *Uri, DWORD *Zone, DWORD Flags, LPWSTR *Map, DWORD *OutFlags,
                                              DWORD Extra, DWORD *ExtraOut);
    void *Slot6;
    HRESULT (STDMETHODCALLTYPE *ProcessUrlActionEx2)(AX_EDGE_EXTENSION *This, IUri *Uri, DWORD Action, BYTE *Policy, DWORD PolicySize,
                                                     BYTE *Context, DWORD ContextSize, DWORD Flags, DWORD_PTR Reserved, DWORD *OutFlags,
                                                     DWORD Extra, DWORD *ExtraOut);
} AX_EDGE_EXTENSION_VTBL;

struct _AX_EDGE_EXTENSION
{
    const AX_EDGE_EXTENSION_VTBL *lpVtbl;
};

/* Second object of a package security context; it vets mixed content */
typedef struct _AX_ACTION_FILTER AX_ACTION_FILTER;

typedef struct _AX_ACTION_FILTER_VTBL
{
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(AX_ACTION_FILTER *This, REFIID Iid, void **Object);
    ULONG (STDMETHODCALLTYPE *AddRef)(AX_ACTION_FILTER *This);
    ULONG (STDMETHODCALLTYPE *Release)(AX_ACTION_FILTER *This);
    HRESULT (STDMETHODCALLTYPE *IsBlocked)(AX_ACTION_FILTER *This, BYTE *Context, BOOL *Blocked);
} AX_ACTION_FILTER_VTBL;

struct _AX_ACTION_FILTER
{
    const AX_ACTION_FILTER_VTBL *lpVtbl;
};

/* Third object of a package security context: what the application lets a URI do */
typedef struct _AX_APP_CONTEXT AX_APP_CONTEXT;

typedef struct _AX_APP_CONTEXT_VTBL
{
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(AX_APP_CONTEXT *This, REFIID Iid, void **Object);
    ULONG (STDMETHODCALLTYPE *AddRef)(AX_APP_CONTEXT *This);
    ULONG (STDMETHODCALLTYPE *Release)(AX_APP_CONTEXT *This);
    HRESULT (STDMETHODCALLTYPE *GetCapabilities)(AX_APP_CONTEXT *This, IUri *Uri, DWORD *Capabilities);
    void *Slot4;
    HRESULT (STDMETHODCALLTYPE *IsAccessAllowed)(AX_APP_CONTEXT *This, IUri *Uri, BOOL *Allowed);
} AX_APP_CONTEXT_VTBL;

struct _AX_APP_CONTEXT
{
    const AX_APP_CONTEXT_VTBL *lpVtbl;
};

/* Capability bit for full WinRT access */
#define AX_CAPABILITY_FULL_WINRT 0x4

/* Zone mapping flags of the public SDK */
#define AX_MUTZ_NOSAVEDFILECHECK      0x0001
#define AX_MUTZ_REQUIRESAVEDFILECHECK 0x0400
#define AX_MUTZ_DONT_USE_CACHE        0x1000
#define AX_MUTZ_IGNORE_ZONE_MAPPINGS  0x4000

/* URLACTION values the package security manager answers itself */
#define AX_ACTION_COOKIES        0x1A10
#define AX_ACTION_ALLOW_A        0x1611
#define AX_ACTION_ALLOW_B        0x2101
#define AX_ACTION_ALLOW_C        0x2709

/* Mode bits of a package security manager */
#define AX_MODE_LOCAL            0x1
#define AX_MODE_INTRANET         0x2

typedef struct _AX_SECURITY_CONTEXT
{
    DWORD Type;
    IUnknown *First;
    IUnknown *Second;
    IUnknown *Third;
} AX_SECURITY_CONTEXT, *PAX_SECURITY_CONTEXT;

/* IWebPlatformSecurityManager; the permanent flavor adds GetZoneActionPolicyEx */
typedef struct _AX_HOST_MANAGER AX_HOST_MANAGER;

typedef struct _AX_HOST_MANAGER_VTBL
{
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(AX_HOST_MANAGER *This, REFIID Iid, void **Object);
    ULONG (STDMETHODCALLTYPE *AddRef)(AX_HOST_MANAGER *This);
    ULONG (STDMETHODCALLTYPE *Release)(AX_HOST_MANAGER *This);
    HRESULT (STDMETHODCALLTYPE *MapUrlToZone)(AX_HOST_MANAGER *This, IUri *Uri, DWORD *Zone, DWORD Flags, LPWSTR *Map, DWORD *OutFlags);
    HRESULT (STDMETHODCALLTYPE *ProcessUrlAction)(AX_HOST_MANAGER *This, IUri *Uri, DWORD Action, BYTE *Policy, DWORD PolicySize,
                                                  BYTE *Context, DWORD ContextSize, DWORD Flags, DWORD *Reserved);
    HRESULT (STDMETHODCALLTYPE *GetSecurityId)(AX_HOST_MANAGER *This, IUri *Uri, BYTE *Id, DWORD *IdSize);
    HRESULT (STDMETHODCALLTYPE *QueryCustomPolicy)(AX_HOST_MANAGER *This, IUri *Uri, REFGUID Key, BYTE **Policy, DWORD *PolicySize,
                                                   BYTE *Context, DWORD ContextSize);
    HRESULT (STDMETHODCALLTYPE *GetZoneActionPolicyEx)(AX_HOST_MANAGER *This, DWORD Zone, DWORD Action, BYTE *Policy, DWORD PolicySize,
                                                       URLZONEREG Region, DWORD Flags);
} AX_HOST_MANAGER_VTBL;

struct _AX_HOST_MANAGER
{
    const AX_HOST_MANAGER_VTBL *lpVtbl;
};

typedef struct _AX_ZONE_POLICIES AX_ZONE_POLICIES;

typedef struct _AX_ZONE_POLICIES_VTBL
{
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(AX_ZONE_POLICIES *This, REFIID Iid, void **Object);
    ULONG (STDMETHODCALLTYPE *AddRef)(AX_ZONE_POLICIES *This);
    ULONG (STDMETHODCALLTYPE *Release)(AX_ZONE_POLICIES *This);
    HRESULT (STDMETHODCALLTYPE *GetZoneActionPolicyEx)(AX_ZONE_POLICIES *This, DWORD Zone, DWORD Action, BYTE *Policy, DWORD PolicySize,
                                                       URLZONEREG Region, DWORD Flags);
} AX_ZONE_POLICIES_VTBL;

struct _AX_ZONE_POLICIES
{
    const AX_ZONE_POLICIES_VTBL *lpVtbl;
};

typedef struct _AX_HOST_REGISTRATION AX_HOST_REGISTRATION;

typedef struct _AX_HOST_REGISTRATION_VTBL
{
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(AX_HOST_REGISTRATION *This, REFIID Iid, void **Object);
    ULONG (STDMETHODCALLTYPE *AddRef)(AX_HOST_REGISTRATION *This);
    ULONG (STDMETHODCALLTYPE *Release)(AX_HOST_REGISTRATION *This);
    HRESULT (STDMETHODCALLTYPE *RegisterHost)(AX_HOST_REGISTRATION *This, IUnknown *Manager);
    HRESULT (STDMETHODCALLTYPE *UnregisterHost)(AX_HOST_REGISTRATION *This);
    HRESULT (STDMETHODCALLTYPE *IsRegisteredHost)(AX_HOST_REGISTRATION *This, IUnknown *Manager, BOOL *Registered);
} AX_HOST_REGISTRATION_VTBL;

struct _AX_HOST_REGISTRATION
{
    const AX_HOST_REGISTRATION_VTBL *lpVtbl;
};

typedef struct _AX_MARKER
{
    const IUnknownVtbl *lpVtbl;
} AX_MARKER;

/* The process wide permanent security manager */
static CRITICAL_SECTION AxPermanentLock;
static CRITICAL_SECTION_DEBUG AxPermanentLockDebug =
{
    0, 0, &AxPermanentLock,
    { &AxPermanentLockDebug.ProcessLocksList, &AxPermanentLockDebug.ProcessLocksList },
    0, 0, { (DWORD_PTR)(__FILE__ ": AxPermanentLock") }
};
static CRITICAL_SECTION AxPermanentLock = { &AxPermanentLockDebug, -1, 0, 0, 0, 0 };
/* Once set this stays set, even after the manager is removed */
static BOOL AxPermanentSet;
static IUnknown *AxPermanentManager;
static IUnknown *AxPermanentPolicies;

/*
 * Web platform security manager: wraps the host's permanent manager and falls back to the standard
 * zone security manager for everything the host leaves to the default.
 */
typedef struct _AX_WEB_MANAGER
{
    AX_HOST_REGISTRATION Registration;
    IInternetSecurityManagerEx2 Manager;
    AX_MARKER Marker;
    AX_ZONE_POLICIES Policies;
    LONG References;
    CRITICAL_SECTION Lock;
    AX_HOST_MANAGER *Host;
    IInternetSecurityManagerEx2 *Standard;
} AX_WEB_MANAGER, *PAX_WEB_MANAGER;

static
PAX_WEB_MANAGER
AxWebFromRegistration(
    _In_ AX_HOST_REGISTRATION *Iface)
{
    return CONTAINING_RECORD(Iface, AX_WEB_MANAGER, Registration);
}

static
PAX_WEB_MANAGER
AxWebFromManager(
    _In_ IInternetSecurityManagerEx2 *Iface)
{
    return CONTAINING_RECORD(Iface, AX_WEB_MANAGER, Manager);
}

static
PAX_WEB_MANAGER
AxWebFromMarker(
    _In_ AX_MARKER *Iface)
{
    return CONTAINING_RECORD(Iface, AX_WEB_MANAGER, Marker);
}

static
PAX_WEB_MANAGER
AxWebFromPolicies(
    _In_ AX_ZONE_POLICIES *Iface)
{
    return CONTAINING_RECORD(Iface, AX_WEB_MANAGER, Policies);
}

static
HRESULT
AxWebQuery(
    _In_ PAX_WEB_MANAGER Web,
    _In_ REFIID Iid,
    _Outptr_ void **Object)
{
    if (IsEqualIID(Iid, &IID_IUnknown) || IsEqualIID(Iid, &IID_AxHostRegistration))
        *Object = &Web->Registration;
    else if (IsEqualIID(Iid, &IID_IInternetSecurityManagerEx2) || IsEqualIID(Iid, &IID_IInternetSecurityManagerEx) ||
             IsEqualIID(Iid, &IID_IInternetSecurityManager))
        *Object = &Web->Manager;
    else if (IsEqualIID(Iid, &IID_AxPermanentMarker))
        *Object = &Web->Marker;
    else if (IsEqualIID(Iid, &IID_AxZonePolicies))
        *Object = &Web->Policies;
    else
    {
        *Object = NULL;
        return E_NOINTERFACE;
    }
    InterlockedIncrement(&Web->References);
    return S_OK;
}

static
ULONG
AxWebRelease(
    _In_ PAX_WEB_MANAGER Web)
{
    LONG Remaining = InterlockedDecrement(&Web->References);

    if (Remaining)
        return Remaining;
    if (Web->Host)
        Web->Host->lpVtbl->Release(Web->Host);
    if (Web->Standard)
        IInternetSecurityManagerEx2_Release(Web->Standard);
    Web->Lock.DebugInfo->Spare[0] = 0;
    DeleteCriticalSection(&Web->Lock);
    free(Web);
    URLMON_UnlockModule();
    return 0;
}

/* The host manager, referenced, or NULL */
static
AX_HOST_MANAGER *
AxWebHost(
    _In_ PAX_WEB_MANAGER Web)
{
    AX_HOST_MANAGER *Host;

    EnterCriticalSection(&Web->Lock);
    Host = Web->Host;
    if (Host)
        Host->lpVtbl->AddRef(Host);
    LeaveCriticalSection(&Web->Lock);
    return Host;
}

static
HRESULT
STDMETHODCALLTYPE
AxRegQueryInterface(
    _In_ AX_HOST_REGISTRATION *This,
    _In_ REFIID Iid,
    _Outptr_ void **Object)
{
    return AxWebQuery(AxWebFromRegistration(This), Iid, Object);
}

static
ULONG
STDMETHODCALLTYPE
AxRegAddRef(
    _In_ AX_HOST_REGISTRATION *This)
{
    return InterlockedIncrement(&AxWebFromRegistration(This)->References);
}

static
ULONG
STDMETHODCALLTYPE
AxRegRelease(
    _In_ AX_HOST_REGISTRATION *This)
{
    return AxWebRelease(AxWebFromRegistration(This));
}

/* Only the first host manager is kept */
static
HRESULT
STDMETHODCALLTYPE
AxRegRegisterHost(
    _In_ AX_HOST_REGISTRATION *This,
    _In_opt_ IUnknown *Manager)
{
    PAX_WEB_MANAGER Web = AxWebFromRegistration(This);
    HRESULT Status = E_FAIL;

    EnterCriticalSection(&Web->Lock);
    if (!Web->Host)
    {
        Web->Host = (AX_HOST_MANAGER *)Manager;
        if (Manager)
            IUnknown_AddRef(Manager);
        Status = S_OK;
    }
    LeaveCriticalSection(&Web->Lock);
    return Status;
}

/* S_OK when nothing was registered; E_FAIL when the slot raced empty */
static
HRESULT
STDMETHODCALLTYPE
AxRegUnregisterHost(
    _In_ AX_HOST_REGISTRATION *This)
{
    PAX_WEB_MANAGER Web = AxWebFromRegistration(This);
    AX_HOST_MANAGER *Old = NULL;
    HRESULT Status = S_OK;

    if (!Web->Host)
        return S_OK;

    EnterCriticalSection(&Web->Lock);
    Status = E_FAIL;
    if (Web->Host)
    {
        Old = Web->Host;
        Web->Host = NULL;
        Status = S_OK;
    }
    LeaveCriticalSection(&Web->Lock);
    if (Old)
        Old->lpVtbl->Release(Old);
    return Status;
}

/* Compares identities; a NULL manager matches nothing */
static
HRESULT
STDMETHODCALLTYPE
AxRegIsRegisteredHost(
    _In_ AX_HOST_REGISTRATION *This,
    _In_opt_ IUnknown *Manager,
    _Out_ BOOL *Registered)
{
    PAX_WEB_MANAGER Web = AxWebFromRegistration(This);
    IUnknown *Wanted = NULL;
    IUnknown *Current = NULL;
    HRESULT Status = S_FALSE;

    *Registered = FALSE;
    if (Manager)
    {
        Status = IUnknown_QueryInterface(Manager, &IID_IUnknown, (void **)&Wanted);
        if (FAILED(Status))
            return Status;
    }

    EnterCriticalSection(&Web->Lock);
    if (Web->Host)
    {
        Status = Web->Host->lpVtbl->QueryInterface(Web->Host, &IID_IUnknown, (void **)&Current);
        if (SUCCEEDED(Status) && Current == Wanted)
            *Registered = TRUE;
        if (Current)
            IUnknown_Release(Current);
    }
    LeaveCriticalSection(&Web->Lock);

    if (Wanted)
        IUnknown_Release(Wanted);
    return Status;
}

static const AX_HOST_REGISTRATION_VTBL AxRegistrationVtbl =
{
    AxRegQueryInterface,
    AxRegAddRef,
    AxRegRelease,
    AxRegRegisterHost,
    AxRegUnregisterHost,
    AxRegIsRegisteredHost
};

static
HRESULT
STDMETHODCALLTYPE
AxSmQueryInterface(
    _In_ IInternetSecurityManagerEx2 *This,
    _In_ REFIID Iid,
    _Outptr_ void **Object)
{
    return AxWebQuery(AxWebFromManager(This), Iid, Object);
}

static
ULONG
STDMETHODCALLTYPE
AxSmAddRef(
    _In_ IInternetSecurityManagerEx2 *This)
{
    return InterlockedIncrement(&AxWebFromManager(This)->References);
}

static
ULONG
STDMETHODCALLTYPE
AxSmRelease(
    _In_ IInternetSecurityManagerEx2 *This)
{
    return AxWebRelease(AxWebFromManager(This));
}

static
HRESULT
STDMETHODCALLTYPE
AxSmSetSecuritySite(
    _In_ IInternetSecurityManagerEx2 *This,
    _In_opt_ IInternetSecurityMgrSite *Site)
{
    UNREFERENCED_PARAMETER(This);
    UNREFERENCED_PARAMETER(Site);
    return E_NOTIMPL;
}

static
HRESULT
STDMETHODCALLTYPE
AxSmGetSecuritySite(
    _In_ IInternetSecurityManagerEx2 *This,
    _Outptr_ IInternetSecurityMgrSite **Site)
{
    UNREFERENCED_PARAMETER(This);
    UNREFERENCED_PARAMETER(Site);
    return E_NOTIMPL;
}

static
BOOL
AxIsEdgeProcess(VOID);

/* URL strings handed to the web manager are parsed the way a browser would */
static
HRESULT
AxCreateUriForAction(
    _In_ LPCWSTR Url,
    _In_ DWORD Flags,
    _Outptr_ IUri **Uri)
{
    DWORD UriFlags = AX_URI_WEB;

    if (Flags & AX_MUTZ_ACCEPT_WILDCARD)
        UriFlags |= Uri_CREATE_ALLOW_IMPLICIT_WILDCARD_SCHEME;
    return CreateUri(Url, UriFlags, 0, Uri);
}

/* The Edge extension of a host, referenced, when this is an Edge process that has one */
static
AX_EDGE_EXTENSION *
AxEdgeExtension(
    _In_ AX_HOST_MANAGER *Host)
{
    AX_EDGE_EXTENSION *Extension = NULL;

    if (!AxIsEdgeProcess())
        return NULL;
    if (Host->lpVtbl->QueryInterface(Host, &IID_AxEdgeExtension, (void **)&Extension) != S_OK)
    {
        if (Extension)
            Extension->lpVtbl->Release(Extension);
        return NULL;
    }
    return Extension;
}

/* Leaves INET_E_DEFAULT_ACTION when there is no host to ask */
static
HRESULT
AxWebHostMapZone(
    _In_ PAX_WEB_MANAGER Web,
    _In_ IUri *Uri,
    _Out_ DWORD *Zone,
    _In_ DWORD Flags,
    _Outptr_opt_ LPWSTR *Map,
    _Out_opt_ DWORD *OutFlags)
{
    AX_HOST_MANAGER *Host = AxWebHost(Web);
    AX_EDGE_EXTENSION *Extension;
    HRESULT Status;

    if (!Host)
        return INET_E_DEFAULT_ACTION;
    Extension = AxEdgeExtension(Host);
    if (Extension)
    {
        Status = Extension->lpVtbl->MapUrlToZone(Extension, Uri, Zone, Flags, Map, OutFlags, 0, NULL);
        Extension->lpVtbl->Release(Extension);
    }
    else
    {
        Status = Host->lpVtbl->MapUrlToZone(Host, Uri, Zone, Flags, Map, OutFlags);
    }
    Host->lpVtbl->Release(Host);
    return Status;
}

/* Without a host answer only the intranet and internet zones are handed out; the caller's flags are not used */
static
HRESULT
AxWebDefaultZone(
    _In_ PAX_WEB_MANAGER Web,
    _In_ IUri *Uri,
    _Out_ DWORD *Zone,
    _In_ DWORD Flags,
    _Outptr_opt_ LPWSTR *Map,
    _Out_opt_ DWORD *OutFlags)
{
    HRESULT Status;

    if (OutFlags)
        *OutFlags = 0;
    if (Map)
        *Map = NULL;
    if ((Flags & (AX_MUTZ_NOSAVEDFILECHECK | AX_MUTZ_REQUIRESAVEDFILECHECK)) == (AX_MUTZ_NOSAVEDFILECHECK | AX_MUTZ_REQUIRESAVEDFILECHECK))
        return E_INVALIDARG;

    Status = IInternetSecurityManagerEx2_MapUrlToZoneEx2(Web->Standard, Uri, Zone, AX_MUTZ_NOSAVEDFILECHECK, Map, OutFlags);
    if (FAILED(Status) || (*Zone != URLZONE_TRUSTED && *Zone != URLZONE_UNTRUSTED))
        return Status;

    if (Map && *Map)
    {
        CoTaskMemFree(*Map);
        *Map = NULL;
    }
    Status = IInternetSecurityManagerEx2_MapUrlToZoneEx2(Web->Standard, Uri, Zone,
                                                         AX_MUTZ_NOSAVEDFILECHECK | AX_MUTZ_DONT_USE_CACHE | AX_MUTZ_IGNORE_ZONE_MAPPINGS,
                                                         Map, OutFlags);
    if (SUCCEEDED(Status) && *Zone != URLZONE_INTRANET && *Zone != URLZONE_INTERNET)
        *Zone = URLZONE_INTERNET;
    return Status;
}

static
HRESULT
AxWebMapZone(
    _In_ PAX_WEB_MANAGER Web,
    _In_ IUri *Uri,
    _Out_ DWORD *Zone,
    _In_ DWORD Flags,
    _Outptr_opt_ LPWSTR *Map,
    _Out_opt_ DWORD *OutFlags)
{
    HRESULT Status;

    *Zone = URLZONE_INVALID;
    Status = AxWebHostMapZone(Web, Uri, Zone, Flags, Map, OutFlags);
    if (Status == INET_E_DEFAULT_ACTION)
        Status = AxWebDefaultZone(Web, Uri, Zone, Flags, Map, OutFlags);
    return Status;
}

static
HRESULT
STDMETHODCALLTYPE
AxSmMapUrlToZone(
    _In_ IInternetSecurityManagerEx2 *This,
    _In_ LPCWSTR Url,
    _Out_ DWORD *Zone,
    _In_ DWORD Flags)
{
    IUri *Uri;
    HRESULT Status;

    if (!Zone || !Url)
        return E_INVALIDARG;
    *Zone = URLZONE_INVALID;
    Status = AxCreateUriForAction(Url, Flags, &Uri);
    if (FAILED(Status))
        return Status;
    Status = AxWebMapZone(AxWebFromManager(This), Uri, Zone, Flags, NULL, NULL);
    IUri_Release(Uri);
    return Status;
}

/* Security identifiers come from the host alone */
static
HRESULT
AxWebSecurityId(
    _In_ PAX_WEB_MANAGER Web,
    _In_ IUri *Uri,
    _Out_writes_bytes_(*IdSize) BYTE *Id,
    _Inout_ DWORD *IdSize,
    _In_ DWORD_PTR Reserved)
{
    AX_HOST_MANAGER *Host = AxWebHost(Web);
    AX_EDGE_EXTENSION *Extension;
    HRESULT Status;

    if (!Host)
        return INET_E_DEFAULT_ACTION;
    Extension = AxEdgeExtension(Host);
    if (Extension)
    {
        Status = Extension->lpVtbl->GetSecurityId(Extension, Uri, Id, IdSize, Reserved, 0);
        Extension->lpVtbl->Release(Extension);
    }
    else
    {
        Status = Host->lpVtbl->GetSecurityId(Host, Uri, Id, IdSize);
    }
    Host->lpVtbl->Release(Host);
    return Status;
}

static
HRESULT
STDMETHODCALLTYPE
AxSmGetSecurityId(
    _In_ IInternetSecurityManagerEx2 *This,
    _In_ LPCWSTR Url,
    _Out_writes_bytes_(*IdSize) BYTE *Id,
    _Inout_ DWORD *IdSize,
    _In_ DWORD_PTR Reserved)
{
    PAX_WEB_MANAGER Web = AxWebFromManager(This);
    IUri *Uri;
    HRESULT Status;

    if (!Web->Host)
        return INET_E_DEFAULT_ACTION;
    Status = CreateUri(Url, AX_URI_WEB, 0, &Uri);
    if (FAILED(Status))
        return Status;
    Status = AxWebSecurityId(Web, Uri, Id, IdSize, Reserved);
    IUri_Release(Uri);
    return Status;
}

typedef struct _AX_ACTION_POLICY
{
    DWORD Action;
    DWORD Policy;
} AX_ACTION_POLICY;

/* Defaults of the web manager, sorted by action */
static const AX_ACTION_POLICY AxWebDefaults[] =
{
    { 0x1001, 1 }, { 0x1004, 3 }, { 0x1200, 0 }, { 0x1201, 3 }, { 0x1206, 3 }, { 0x1207, 3 }, { 0x1208, 3 }, { 0x1209, 3 },
    { 0x120A, 3 }, { 0x120B, 3 }, { 0x120C, 3 }, { 0x1400, 0 }, { 0x1402, 0 }, { 0x1405, 0 }, { 0x1406, 3 }, { 0x1407, 1 },
    { 0x1408, 3 }, { 0x1409, 0 }, { 0x140A, 0 }, { 0x140C, 3 }, { 0x140D, 0 }, { 0x1601, 0 }, { 0x1604, 0 }, { 0x1605, 0 },
    { 0x1606, 0 }, { 0x1607, 3 }, { 0x1608, 0 }, { 0x1609, 1 }, { 0x160A, 3 }, { 0x160B, 0 }, { 0x1802, 0 }, { 0x1803, 0 },
    { 0x1804, 1 }, { 0x1809, 0 }, { 0x1812, 1 }, { 0x1A00, 0x20000 }, { 0x1A02, 0 }, { 0x1A03, 0 }, { 0x1A04, 3 }, { 0x1A05, 1 },
    { 0x1A06, 0 }, { 0x1C00, 0x10000 }, { 0x2000, 0 }, { 0x2001, 0 }, { 0x2004, 0 }, { 0x2005, 3 }, { 0x2007, 0x10000 }, { 0x2100, 0 },
    { 0x2101, 0 }, { 0x2102, 3 }, { 0x2103, 3 }, { 0x2104, 3 }, { 0x2105, 3 }, { 0x2106, 0 }, { 0x2107, 3 }, { 0x2108, 3 },
    { 0x2200, 3 }, { 0x2201, 3 }, { 0x2300, 1 }, { 0x2301, 0 }, { 0x2302, 3 }, { 0x2400, 0 }, { 0x2401, 0 }, { 0x2402, 0 },
    { 0x2500, 0 }, { 0x2600, 0 }, { 0x2700, 0 }, { 0x2701, 0 }, { 0x2702, 0 }, { 0x2703, 3 }, { 0x2704, 0 }, { 0x2708, 3 },
    { 0x2709, 3 }, { 0x270B, 3 }, { 0x270C, 0 }, { 0x270D, 3 }
};

/* Defaults of the web manager when the restricted zone is enforced, sorted by action */
static const AX_ACTION_POLICY AxWebRestrictedDefaults[] =
{
    { 0x1001, 3 }, { 0x1004, 3 }, { 0x1200, 3 }, { 0x1201, 3 }, { 0x1206, 3 }, { 0x1207, 3 }, { 0x1208, 3 }, { 0x1209, 3 },
    { 0x120A, 3 }, { 0x120B, 3 }, { 0x120C, 3 }, { 0x1400, 3 }, { 0x1402, 3 }, { 0x1405, 3 }, { 0x1406, 3 }, { 0x1407, 3 },
    { 0x1408, 3 }, { 0x1409, 0 }, { 0x140A, 0 }, { 0x140C, 3 }, { 0x140D, 0 }, { 0x1601, 1 }, { 0x1604, 3 }, { 0x1605, 0 },
    { 0x1606, 3 }, { 0x1607, 3 }, { 0x1608, 3 }, { 0x1609, 1 }, { 0x160A, 3 }, { 0x160B, 0 }, { 0x1802, 1 }, { 0x1803, 3 },
    { 0x1804, 3 }, { 0x1809, 0 }, { 0x180B, 1 }, { 0x1812, 1 }, { 0x1A00, 0x10000 }, { 0x1A02, 3 }, { 0x1A03, 3 }, { 0x1A04, 3 },
    { 0x1A05, 3 }, { 0x1A06, 3 }, { 0x1C00, 0 }, { 0x2000, 3 }, { 0x2001, 3 }, { 0x2004, 3 }, { 0x2005, 3 }, { 0x2007, 3 },
    { 0x2100, 3 }, { 0x2101, 3 }, { 0x2102, 3 }, { 0x2103, 3 }, { 0x2104, 3 }, { 0x2105, 3 }, { 0x2106, 3 }, { 0x2107, 3 },
    { 0x2108, 3 }, { 0x2200, 3 }, { 0x2201, 3 }, { 0x2300, 3 }, { 0x2301, 0 }, { 0x2302, 3 }, { 0x2400, 3 }, { 0x2401, 3 },
    { 0x2402, 3 }, { 0x2500, 0 }, { 0x2600, 3 }, { 0x2700, 0 }, { 0x2701, 3 }, { 0x2702, 0 }, { 0x2703, 3 }, { 0x2704, 3 },
    { 0x2708, 3 }, { 0x2709, 3 }, { 0x270B, 3 }, { 0x270C, 0 }, { 0x270D, 3 }
};

/* How the web manager answers an action without the tables */
typedef enum _AX_ACTION_RULE
{
    AxRuleDeny,
    AxRuleRestricted,
    AxRuleAllow
} AX_ACTION_RULE;

typedef struct _AX_ACTION_RULE_ENTRY
{
    DWORD First;
    DWORD Last;
    AX_ACTION_RULE Rule;
} AX_ACTION_RULE_ENTRY;

/* Ranges of actions with a fixed answer, sorted by action */
static const AX_ACTION_RULE_ENTRY AxWebRules[] =
{
    { 0x1001, 0x1001, AxRuleDeny }, { 0x1004, 0x1004, AxRuleDeny }, { 0x1200, 0x1204, AxRuleDeny },
    { 0x1205, 0x1205, AxRuleAllow }, { 0x1206, 0x120C, AxRuleDeny }, { 0x1400, 0x1400, AxRuleRestricted },
    { 0x1401, 0x1402, AxRuleDeny }, { 0x1405, 0x1405, AxRuleRestricted }, { 0x1406, 0x1409, AxRuleDeny },
    { 0x140A, 0x140A, AxRuleAllow }, { 0x140B, 0x140C, AxRuleDeny }, { 0x140D, 0x140D, AxRuleRestricted },
    { 0x1601, 0x1604, AxRuleRestricted }, { 0x1605, 0x1607, AxRuleDeny }, { 0x1608, 0x1608, AxRuleRestricted },
    { 0x1609, 0x160A, AxRuleDeny }, { 0x160B, 0x160B, AxRuleAllow }, { 0x160C, 0x1610, AxRuleDeny },
    { 0x1800, 0x1800, AxRuleDeny }, { 0x1802, 0x1803, AxRuleRestricted }, { 0x1804, 0x180F, AxRuleDeny },
    { 0x1810, 0x1810, AxRuleRestricted }, { 0x1811, 0x1811, AxRuleDeny }, { 0x1A01, 0x1A01, AxRuleDeny },
    { 0x1A02, 0x1A03, AxRuleRestricted }, { 0x1A04, 0x1A04, AxRuleDeny }, { 0x1A05, 0x1A06, AxRuleRestricted },
    { 0x1A10, 0x1A10, AxRuleRestricted }, { 0x1C00, 0x1C00, AxRuleAllow }, { 0x1D00, 0x1D06, AxRuleDeny },
    { 0x1E05, 0x1E05, AxRuleDeny }, { 0x2000, 0x2001, AxRuleDeny }, { 0x2004, 0x2005, AxRuleDeny },
    { 0x2007, 0x2007, AxRuleDeny }, { 0x2100, 0x2100, AxRuleRestricted }, { 0x2101, 0x2103, AxRuleDeny },
    { 0x2104, 0x2104, AxRuleRestricted }, { 0x2105, 0x2105, AxRuleDeny }, { 0x2107, 0x2107, AxRuleDeny },
    { 0x2200, 0x2201, AxRuleDeny }, { 0x2301, 0x2302, AxRuleDeny }, { 0x2400, 0x2402, AxRuleDeny },
    { 0x2500, 0x2500, AxRuleDeny }, { 0x2600, 0x2600, AxRuleDeny }, { 0x2700, 0x2700, AxRuleDeny },
    { 0x2701, 0x2701, AxRuleRestricted }, { 0x2702, 0x2703, AxRuleDeny }, { 0x2704, 0x2704, AxRuleRestricted },
    { 0x2705, 0x2706, AxRuleDeny }, { 0x2708, 0x2708, AxRuleDeny }, { 0x270A, 0x270B, AxRuleDeny }
};

/* What the web manager answers by itself; every policy written here is a DWORD */
static
HRESULT
AxWebDefaultAction(
    _In_ DWORD Action,
    _In_ DWORD Flags,
    _Out_writes_bytes_(PolicySize) BYTE *Policy,
    _In_ DWORD PolicySize)
{
    BOOL Restricted = !!(Flags & AX_PUAF_ENFORCE_RESTRICTED);
    const AX_ACTION_POLICY *Table;
    UINT Count;
    UINT Index;

    if (PolicySize < sizeof(DWORD))
        return E_INVALIDARG;

    switch (Action)
    {
        case 0x1A00:
            *(DWORD *)Policy = 0x20000;
            return S_OK;
        case 0x2106:
            *(DWORD *)Policy = URLPOLICY_DISALLOW;
            return S_OK;
        case 0x2300:
            *(DWORD *)Policy = Restricted ? URLPOLICY_ALLOW : URLPOLICY_DISALLOW;
            return Restricted ? S_OK : S_FALSE;
    }

    for (Index = 0; Index < ARRAY_SIZE(AxWebRules); Index++)
    {
        if (Action < AxWebRules[Index].First || Action > AxWebRules[Index].Last)
            continue;
        if (AxWebRules[Index].Rule == AxRuleAllow || (AxWebRules[Index].Rule == AxRuleRestricted && !Restricted))
        {
            *(DWORD *)Policy = URLPOLICY_ALLOW;
            return S_OK;
        }
        *(DWORD *)Policy = URLPOLICY_DISALLOW;
        return S_FALSE;
    }

    Table = Restricted ? AxWebRestrictedDefaults : AxWebDefaults;
    Count = Restricted ? ARRAY_SIZE(AxWebRestrictedDefaults) : ARRAY_SIZE(AxWebDefaults);
    for (Index = 0; Index < Count; Index++)
    {
        if (Table[Index].Action == Action)
        {
            *(DWORD *)Policy = Table[Index].Policy;
            return S_OK;
        }
    }
    *(DWORD *)Policy = URLPOLICY_DISALLOW;
    return S_FALSE;
}

/* The host gets the first say on an action; whatever it leaves to the default goes to the tables */
static
HRESULT
AxSmProcessAction(
    _In_ PAX_WEB_MANAGER Web,
    _In_opt_ LPCWSTR Url,
    _In_opt_ IUri *Uri,
    _In_ DWORD Action,
    _Out_writes_bytes_(PolicySize) BYTE *Policy,
    _In_ DWORD PolicySize,
    _In_opt_ BYTE *Context,
    _In_ DWORD ContextSize,
    _In_ DWORD Flags,
    _In_ DWORD_PTR Reserved,
    _Out_opt_ DWORD *OutFlags)
{
    AX_HOST_MANAGER *Host;
    AX_EDGE_EXTENSION *Extension = NULL;
    IUri *Created = NULL;
    HRESULT Status;

    if (!Policy || PolicySize < sizeof(DWORD))
        return E_INVALIDARG;
    if (!Web->Host)
        return AxWebDefaultAction(Action, Flags, Policy, PolicySize);

    if (!Uri)
    {
        Status = AxCreateUriForAction(Url, Flags, &Created);
        if (FAILED(Status))
            return Status;
        Uri = Created;
    }

    Status = INET_E_DEFAULT_ACTION;
    Host = AxWebHost(Web);
    if (Host)
    {
        /* Only the IUri flavor goes through the Edge extension */
        if (!Created)
            Extension = AxEdgeExtension(Host);
        if (Extension)
        {
            Status = Extension->lpVtbl->ProcessUrlActionEx2(Extension, Uri, Action, Policy, PolicySize, Context, ContextSize, Flags, Reserved,
                                                            OutFlags, 0, NULL);
            Extension->lpVtbl->Release(Extension);
        }
        else
        {
            Status = Host->lpVtbl->ProcessUrlAction(Host, Uri, Action, Policy, PolicySize, Context, ContextSize, Flags, OutFlags);
        }
        Host->lpVtbl->Release(Host);
    }
    if (Created)
        IUri_Release(Created);
    if (Status == INET_E_DEFAULT_ACTION)
        Status = AxWebDefaultAction(Action, Flags, Policy, PolicySize);
    return Status;
}

static
HRESULT
STDMETHODCALLTYPE
AxSmProcessUrlAction(
    _In_ IInternetSecurityManagerEx2 *This,
    _In_ LPCWSTR Url,
    _In_ DWORD Action,
    _Out_writes_bytes_(PolicySize) BYTE *Policy,
    _In_ DWORD PolicySize,
    _In_opt_ BYTE *Context,
    _In_ DWORD ContextSize,
    _In_ DWORD Flags,
    _In_ DWORD Reserved)
{
    UNREFERENCED_PARAMETER(Reserved);
    return AxSmProcessAction(AxWebFromManager(This), Url, NULL, Action, Policy, PolicySize, Context, ContextSize, Flags, 0, NULL);
}

/* Custom policies are never known here */
static
HRESULT
STDMETHODCALLTYPE
AxSmQueryCustomPolicy(
    _In_ IInternetSecurityManagerEx2 *This,
    _In_ LPCWSTR Url,
    _In_ REFGUID Key,
    _Outptr_ BYTE **Policy,
    _Out_ DWORD *PolicySize,
    _In_opt_ BYTE *Context,
    _In_ DWORD ContextSize,
    _In_ DWORD Reserved)
{
    UNREFERENCED_PARAMETER(This);
    UNREFERENCED_PARAMETER(Url);
    UNREFERENCED_PARAMETER(Key);
    UNREFERENCED_PARAMETER(Policy);
    UNREFERENCED_PARAMETER(PolicySize);
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(ContextSize);
    UNREFERENCED_PARAMETER(Reserved);
    return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
}

static
HRESULT
STDMETHODCALLTYPE
AxSmSetZoneMapping(
    _In_ IInternetSecurityManagerEx2 *This,
    _In_ DWORD Zone,
    _In_ LPCWSTR Pattern,
    _In_ DWORD Flags)
{
    UNREFERENCED_PARAMETER(This);
    UNREFERENCED_PARAMETER(Zone);
    UNREFERENCED_PARAMETER(Pattern);
    UNREFERENCED_PARAMETER(Flags);
    return E_NOTIMPL;
}

static
HRESULT
STDMETHODCALLTYPE
AxSmGetZoneMappings(
    _In_ IInternetSecurityManagerEx2 *This,
    _In_ DWORD Zone,
    _Outptr_ IEnumString **Strings,
    _In_ DWORD Flags)
{
    UNREFERENCED_PARAMETER(This);
    UNREFERENCED_PARAMETER(Zone);
    UNREFERENCED_PARAMETER(Strings);
    UNREFERENCED_PARAMETER(Flags);
    return E_NOTIMPL;
}

static
HRESULT
STDMETHODCALLTYPE
AxSmProcessUrlActionEx(
    _In_ IInternetSecurityManagerEx2 *This,
    _In_ LPCWSTR Url,
    _In_ DWORD Action,
    _Out_writes_bytes_(PolicySize) BYTE *Policy,
    _In_ DWORD PolicySize,
    _In_opt_ BYTE *Context,
    _In_ DWORD ContextSize,
    _In_ DWORD Flags,
    _In_ DWORD Reserved,
    _Out_opt_ DWORD *OutFlags)
{
    UNREFERENCED_PARAMETER(Reserved);
    return AxSmProcessAction(AxWebFromManager(This), Url, NULL, Action, Policy, PolicySize, Context, ContextSize, Flags, 0, OutFlags);
}

static
HRESULT
STDMETHODCALLTYPE
AxSmMapUrlToZoneEx2(
    _In_ IInternetSecurityManagerEx2 *This,
    _In_ IUri *Uri,
    _Out_ DWORD *Zone,
    _In_ DWORD Flags,
    _Outptr_opt_ LPWSTR *Map,
    _Out_opt_ DWORD *OutFlags)
{
    if (!Zone || !Uri)
        return E_INVALIDARG;
    return AxWebMapZone(AxWebFromManager(This), Uri, Zone, Flags, Map, OutFlags);
}

static
HRESULT
STDMETHODCALLTYPE
AxSmProcessUrlActionEx2(
    _In_ IInternetSecurityManagerEx2 *This,
    _In_ IUri *Uri,
    _In_ DWORD Action,
    _Out_writes_bytes_(PolicySize) BYTE *Policy,
    _In_ DWORD PolicySize,
    _In_opt_ BYTE *Context,
    _In_ DWORD ContextSize,
    _In_ DWORD Flags,
    _In_ DWORD_PTR Reserved,
    _Out_opt_ DWORD *OutFlags)
{
    return AxSmProcessAction(AxWebFromManager(This), NULL, Uri, Action, Policy, PolicySize, Context, ContextSize, Flags, Reserved, OutFlags);
}

static
HRESULT
STDMETHODCALLTYPE
AxSmGetSecurityIdEx2(
    _In_ IInternetSecurityManagerEx2 *This,
    _In_ IUri *Uri,
    _Out_writes_bytes_(*IdSize) BYTE *Id,
    _Inout_ DWORD *IdSize,
    _In_ DWORD_PTR Reserved)
{
    return AxWebSecurityId(AxWebFromManager(This), Uri, Id, IdSize, Reserved);
}

static
HRESULT
STDMETHODCALLTYPE
AxSmQueryCustomPolicyEx2(
    _In_ IInternetSecurityManagerEx2 *This,
    _In_ IUri *Uri,
    _In_ REFGUID Key,
    _Outptr_ BYTE **Policy,
    _Out_ DWORD *PolicySize,
    _In_opt_ BYTE *Context,
    _In_ DWORD ContextSize,
    _In_ DWORD_PTR Reserved)
{
    UNREFERENCED_PARAMETER(This);
    UNREFERENCED_PARAMETER(Uri);
    UNREFERENCED_PARAMETER(Key);
    UNREFERENCED_PARAMETER(Policy);
    UNREFERENCED_PARAMETER(PolicySize);
    UNREFERENCED_PARAMETER(Context);
    UNREFERENCED_PARAMETER(ContextSize);
    UNREFERENCED_PARAMETER(Reserved);
    return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
}

static const IInternetSecurityManagerEx2Vtbl AxManagerVtbl =
{
    AxSmQueryInterface,
    AxSmAddRef,
    AxSmRelease,
    AxSmSetSecuritySite,
    AxSmGetSecuritySite,
    AxSmMapUrlToZone,
    AxSmGetSecurityId,
    AxSmProcessUrlAction,
    AxSmQueryCustomPolicy,
    AxSmSetZoneMapping,
    AxSmGetZoneMappings,
    AxSmProcessUrlActionEx,
    AxSmMapUrlToZoneEx2,
    AxSmProcessUrlActionEx2,
    AxSmGetSecurityIdEx2,
    AxSmQueryCustomPolicyEx2
};

static
HRESULT
STDMETHODCALLTYPE
AxMarkerQueryInterface(
    _In_ IUnknown *This,
    _In_ REFIID Iid,
    _Outptr_ void **Object)
{
    return AxWebQuery(AxWebFromMarker((AX_MARKER *)This), Iid, Object);
}

static
ULONG
STDMETHODCALLTYPE
AxMarkerAddRef(
    _In_ IUnknown *This)
{
    return InterlockedIncrement(&AxWebFromMarker((AX_MARKER *)This)->References);
}

static
ULONG
STDMETHODCALLTYPE
AxMarkerRelease(
    _In_ IUnknown *This)
{
    return AxWebRelease(AxWebFromMarker((AX_MARKER *)This));
}

static const IUnknownVtbl AxMarkerVtbl =
{
    AxMarkerQueryInterface,
    AxMarkerAddRef,
    AxMarkerRelease
};

static
HRESULT
STDMETHODCALLTYPE
AxPolQueryInterface(
    _In_ AX_ZONE_POLICIES *This,
    _In_ REFIID Iid,
    _Outptr_ void **Object)
{
    return AxWebQuery(AxWebFromPolicies(This), Iid, Object);
}

static
ULONG
STDMETHODCALLTYPE
AxPolAddRef(
    _In_ AX_ZONE_POLICIES *This)
{
    return InterlockedIncrement(&AxWebFromPolicies(This)->References);
}

static
ULONG
STDMETHODCALLTYPE
AxPolRelease(
    _In_ AX_ZONE_POLICIES *This)
{
    return AxWebRelease(AxWebFromPolicies(This));
}

/* Cookies are left to the host; without an answer from it only the restricted zone blocks them */
static
HRESULT
STDMETHODCALLTYPE
AxPolGetZoneActionPolicyEx(
    _In_ AX_ZONE_POLICIES *This,
    _In_ DWORD Zone,
    _In_ DWORD Action,
    _Out_writes_bytes_(PolicySize) BYTE *Policy,
    _In_ DWORD PolicySize,
    _In_ URLZONEREG Region,
    _In_ DWORD Flags)
{
    PAX_WEB_MANAGER Web = AxWebFromPolicies(This);
    AX_HOST_MANAGER *Host;
    HRESULT Status = INET_E_DEFAULT_ACTION;

    if (PolicySize < sizeof(DWORD))
        return E_INVALIDARG;

    Host = AxWebHost(Web);
    if (Host)
    {
        Status = Host->lpVtbl->GetZoneActionPolicyEx(Host, Zone, Action, Policy, PolicySize, Region, Flags);
        Host->lpVtbl->Release(Host);
    }
    if (Status != INET_E_DEFAULT_ACTION)
        return Status;
    if (Action != AX_ACTION_COOKIES)
        return INET_E_DEFAULT_ACTION;

    if (Zone == URLZONE_UNTRUSTED)
    {
        *(DWORD *)Policy = URLPOLICY_DISALLOW;
        return S_FALSE;
    }
    *(DWORD *)Policy = URLPOLICY_ALLOW;
    return S_OK;
}

static const AX_ZONE_POLICIES_VTBL AxPoliciesVtbl =
{
    AxPolQueryInterface,
    AxPolAddRef,
    AxPolRelease,
    AxPolGetZoneActionPolicyEx
};

static
HRESULT
AxCreateWebManager(
    _In_opt_ IUnknown *Host,
    _Outptr_ IInternetSecurityManagerEx2 **Manager)
{
    PAX_WEB_MANAGER Web;
    IInternetSecurityManager *Standard = NULL;
    HRESULT Status;

    *Manager = NULL;
    Web = calloc(1, sizeof(*Web));
    if (!Web)
        return E_OUTOFMEMORY;

    Web->Registration.lpVtbl = &AxRegistrationVtbl;
    Web->Manager.lpVtbl = &AxManagerVtbl;
    Web->Marker.lpVtbl = &AxMarkerVtbl;
    Web->Policies.lpVtbl = &AxPoliciesVtbl;
    Web->References = 1;
    InitializeCriticalSection(&Web->Lock);
    Web->Lock.DebugInfo->Spare[0] = (DWORD_PTR)(__FILE__ ": AX_WEB_MANAGER.Lock");
    URLMON_LockModule();

    Status = CoInternetCreateSecurityManager(NULL, &Standard, 0);
    if (SUCCEEDED(Status))
    {
        Status = IInternetSecurityManager_QueryInterface(Standard, &IID_IInternetSecurityManagerEx2, (void **)&Web->Standard);
        IInternetSecurityManager_Release(Standard);
    }
    /* A host registration result replaces that of the standard manager */
    if (Host)
        Status = AxRegRegisterHost(&Web->Registration, Host);
    if (SUCCEEDED(Status))
        Status = AxWebQuery(Web, &IID_IInternetSecurityManagerEx2, (void **)Manager);
    AxWebRelease(Web);
    return Status;
}

/* The first registration wins; a later one reports ERROR_ALREADY_EXISTS */
static
HRESULT
AxRegisterPermanent(
    _In_opt_ IUnknown *Manager)
{
    IUnknown *Marker = NULL;
    HRESULT Status = E_FAIL;

    if (!Manager || FAILED(IUnknown_QueryInterface(Manager, &IID_AxPermanentMarker, (void **)&Marker)))
        return E_FAIL;
    IUnknown_Release(Marker);

    EnterCriticalSection(&AxPermanentLock);
    if (!AxPermanentSet)
    {
        IUnknown_AddRef(Manager);
        AxPermanentManager = Manager;
        IUnknown_QueryInterface(Manager, &IID_AxZonePolicies, (void **)&AxPermanentPolicies);
        AxPermanentSet = TRUE;
        Status = S_OK;
    }
    else
    {
        Status = HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
    }
    LeaveCriticalSection(&AxPermanentLock);
    return Status;
}

/* TRUE when a manager was there to remove */
static
BOOL
AxRemovePermanent(VOID)
{
    IUnknown *Manager = NULL;
    IUnknown *Policies = NULL;
    BOOL Removed = FALSE;

    EnterCriticalSection(&AxPermanentLock);
    if (AxPermanentSet && AxPermanentManager)
    {
        Manager = AxPermanentManager;
        Policies = AxPermanentPolicies;
        AxPermanentManager = NULL;
        AxPermanentPolicies = NULL;
        Removed = TRUE;
    }
    LeaveCriticalSection(&AxPermanentLock);

    if (Policies)
        IUnknown_Release(Policies);
    if (Manager)
        IUnknown_Release(Manager);
    return Removed;
}

/* S_OK with a reference, E_UNEXPECTED once removed, or 1 when none was ever set */
static
HRESULT
AxTakePermanent(
    _Outptr_ IUnknown **Manager)
{
    HRESULT Status = 1;

    EnterCriticalSection(&AxPermanentLock);
    if (AxPermanentSet)
    {
        Status = E_UNEXPECTED;
        if (AxPermanentManager)
        {
            IUnknown_AddRef(AxPermanentManager);
            *Manager = AxPermanentManager;
            Status = S_OK;
        }
    }
    LeaveCriticalSection(&AxPermanentLock);
    return Status;
}

/* The Edge processes keep their own manager and never ask the factory */
static
BOOL
AxIsEdgeProcess(VOID)
{
    static const WCHAR *const Names[] =
    {
        L"microsoftedge.exe",
        L"microsoftedgecp.exe",
        L"microsoftedgebchost.exe",
        L"microsoftedgedevtools.exe",
        L"microsoftedgesh.exe"
    };
    WCHAR Path[MAX_PATH];
    const WCHAR *File;
    UINT Index;

    if (!GetModuleFileNameW(NULL, Path, ARRAY_SIZE(Path)))
        return FALSE;
    File = PathFindFileNameW(Path);
    for (Index = 0; Index < ARRAY_SIZE(Names); Index++)
    {
        if (!lstrcmpiW(File, Names[Index]))
            return TRUE;
    }
    return FALSE;
}

typedef HRESULT (WINAPI *AX_FACTORY_CALLBACK)(IUnknown **Manager);
typedef AX_FACTORY_CALLBACK (WINAPI *AX_GET_FACTORY)(VOID);

/* iertutil keeps the factory a web view host sets; its getter has only an ordinal */
static
AX_FACTORY_CALLBACK
AxFactoryCallback(VOID)
{
    HMODULE Module = LoadLibraryW(L"iertutil.dll");
    AX_GET_FACTORY Getter;

    if (!Module)
        return NULL;
    Getter = (AX_GET_FACTORY)GetProcAddress(Module, MAKEINTRESOURCEA(810));
    return Getter ? Getter() : NULL;
}

static
HRESULT
AxObtainPermanent(
    _Outptr_ IUnknown **Manager)
{
    AX_FACTORY_CALLBACK Callback;
    IUnknown *HostManager = NULL;
    IInternetSecurityManagerEx2 *Wrapper = NULL;
    HRESULT Status;

    *Manager = NULL;
    Status = AxTakePermanent(Manager);
    if (Status != 1)
        return Status;

    if (AxIsEdgeProcess())
        return 1;
    Callback = AxFactoryCallback();
    if (!Callback)
        return 1;

    Status = Callback(&HostManager);
    if (SUCCEEDED(Status))
    {
        Status = AxCreateWebManager(HostManager, &Wrapper);
        if (SUCCEEDED(Status))
        {
            Status = AxRegisterPermanent((IUnknown *)Wrapper);
            if (Status == HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS))
                Status = S_OK;
            IInternetSecurityManagerEx2_Release(Wrapper);
        }
    }
    if (HostManager)
        IUnknown_Release(HostManager);
    if (Status != S_OK)
        return Status;
    return AxTakePermanent(Manager);
}

/* Drops the permanent manager and lets go of the host manager inside it */
HRESULT
WINAPI
UnregisterWebPlatformPermanentSecurityManager(VOID)
{
    IUnknown *Manager = NULL;
    AX_HOST_REGISTRATION *Registration = NULL;
    HRESULT Status;

    Status = AxObtainPermanent(&Manager);
    if (Status == 1)
        return E_FAIL;
    if (Status != S_OK)
        return Status;

    Status = IUnknown_QueryInterface(Manager, &IID_AxHostRegistration, (void **)&Registration);
    if (SUCCEEDED(Status))
    {
        Status = AxRemovePermanent() ? S_OK : E_FAIL;
        if (SUCCEEDED(Status))
            Status = Registration->lpVtbl->UnregisterHost(Registration);
        Registration->lpVtbl->Release(Registration);
    }
    IUnknown_Release(Manager);
    return Status;
}

/*
 * Wraps a host manager into the permanent manager, or checks that the one already in place wraps it.
 * Windows refuses a first registration once a WinInet session exists on some device families; that
 * session is private to the Wine protocol code here, so the registration always goes ahead.
 */
HRESULT
WINAPI
RegisterWebPlatformPermanentSecurityManager(
    _In_opt_ IUnknown *Manager)
{
    IUnknown *Permanent = NULL;
    IInternetSecurityManagerEx2 *Wrapper = NULL;
    AX_HOST_REGISTRATION *Registration = NULL;
    BOOL Registered = FALSE;
    HRESULT Status;

    Status = AxObtainPermanent(&Permanent);
    if (Status == 1)
    {
        Status = AxCreateWebManager(Manager, &Wrapper);
        if (SUCCEEDED(Status))
        {
            Status = AxRegisterPermanent((IUnknown *)Wrapper);
            IInternetSecurityManagerEx2_Release(Wrapper);
        }
        return Status;
    }
    if (Status != S_OK)
        return Status;

    Status = IUnknown_QueryInterface(Permanent, &IID_AxHostRegistration, (void **)&Registration);
    if (SUCCEEDED(Status))
    {
        Status = Registration->lpVtbl->IsRegisteredHost(Registration, Manager, &Registered);
        if (Status == S_OK)
            Status = (Registered && Manager) ? S_OK : E_UNEXPECTED;
        else if (Status == S_FALSE)
            Status = (!Registered && !Manager) ? S_OK : E_UNEXPECTED;
        else if (SUCCEEDED(Status))
            Status = E_UNEXPECTED;
        Registration->lpVtbl->Release(Registration);
    }
    IUnknown_Release(Permanent);
    return Status;
}

/* Registry state behind web content evaluation, which the telemetry actions ask about */
typedef struct _AX_TELEMETRY
{
    BOOL KeysOpened;
    HKEY PolicyKey;
    HKEY MachineKey;
    HKEY UserKey;
    DWORD Mode;
    IInternetSecurityManagerEx2 *Standard;
} AX_TELEMETRY, *PAX_TELEMETRY;

/* Zone mapping entry point other urlmon code uses; the two trailing arguments are unused */
typedef struct _AX_ZONE_INTERNAL AX_ZONE_INTERNAL;

typedef struct _AX_ZONE_INTERNAL_VTBL
{
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(AX_ZONE_INTERNAL *This, REFIID Iid, void **Object);
    ULONG (STDMETHODCALLTYPE *AddRef)(AX_ZONE_INTERNAL *This);
    ULONG (STDMETHODCALLTYPE *Release)(AX_ZONE_INTERNAL *This);
    HRESULT (STDMETHODCALLTYPE *MapUrlToZoneInternal)(AX_ZONE_INTERNAL *This, IUri *Uri, DWORD *Zone, DWORD Flags, LPWSTR *Map, DWORD *OutFlags,
                                                      DWORD Extra, DWORD *ExtraOut);
} AX_ZONE_INTERNAL_VTBL;

struct _AX_ZONE_INTERNAL
{
    const AX_ZONE_INTERNAL_VTBL *lpVtbl;
};

/* Security manager of a packaged application's web content */
typedef struct _AX_APP_MANAGER
{
    AX_HOST_MANAGER Iface;
    AX_ZONE_INTERNAL Internal;
    LONG References;
    DWORD Type;
    DWORD Mode;
    AX_URL_HELPER *Helper;
    AX_ACTION_FILTER *Filter;
    AX_APP_CONTEXT *AppContext;
    IInternetSecurityManagerEx2 *Standard;
    AX_TELEMETRY Telemetry;
} AX_APP_MANAGER, *PAX_APP_MANAGER;

/* Security context types */
#define AX_CONTEXT_LOCAL         1
#define AX_CONTEXT_WEB           2
#define AX_CONTEXT_APP_HOST      3
#define AX_CONTEXT_WEBVIEW       4

static
BOOL
AxIsPackageContext(
    _In_ DWORD Type)
{
    return Type == AX_CONTEXT_APP_HOST || Type == AX_CONTEXT_WEBVIEW;
}

static
PAX_APP_MANAGER
AxAppFromIface(
    _In_ AX_HOST_MANAGER *Iface)
{
    return CONTAINING_RECORD(Iface, AX_APP_MANAGER, Iface);
}

static
PAX_APP_MANAGER
AxAppFromInternal(
    _In_ AX_ZONE_INTERNAL *Iface)
{
    return CONTAINING_RECORD(Iface, AX_APP_MANAGER, Internal);
}

static
HRESULT
AxAppQuery(
    _In_ PAX_APP_MANAGER App,
    _In_ REFIID Iid,
    _Outptr_ void **Object)
{
    if (IsEqualIID(Iid, &IID_IUnknown) || IsEqualIID(Iid, &IID_AxWebSecurityManager) || IsEqualIID(Iid, &IID_AxHostSecurityManager))
        *Object = &App->Iface;
    else if (IsEqualIID(Iid, &IID_AxZoneInternal))
        *Object = &App->Internal;
    else
    {
        *Object = NULL;
        return E_NOINTERFACE;
    }
    InterlockedIncrement(&App->References);
    return S_OK;
}

static
ULONG
AxAppDrop(
    _In_ PAX_APP_MANAGER App)
{
    LONG Remaining = InterlockedDecrement(&App->References);

    if (Remaining)
        return Remaining;
    if (App->Helper)
        App->Helper->lpVtbl->Release(App->Helper);
    if (App->Filter)
        App->Filter->lpVtbl->Release(App->Filter);
    if (App->AppContext)
        App->AppContext->lpVtbl->Release(App->AppContext);
    if (App->Standard)
        IInternetSecurityManagerEx2_Release(App->Standard);
    if (App->Telemetry.PolicyKey)
        RegCloseKey(App->Telemetry.PolicyKey);
    if (App->Telemetry.MachineKey)
        RegCloseKey(App->Telemetry.MachineKey);
    if (App->Telemetry.UserKey)
        RegCloseKey(App->Telemetry.UserKey);
    free(App);
    URLMON_UnlockModule();
    return 0;
}

static
HRESULT
STDMETHODCALLTYPE
AxAppQueryInterface(
    _In_ AX_HOST_MANAGER *This,
    _In_ REFIID Iid,
    _Outptr_ void **Object)
{
    return AxAppQuery(AxAppFromIface(This), Iid, Object);
}

static
ULONG
STDMETHODCALLTYPE
AxAppAddRef(
    _In_ AX_HOST_MANAGER *This)
{
    return InterlockedIncrement(&AxAppFromIface(This)->References);
}

static
ULONG
STDMETHODCALLTYPE
AxAppRelease(
    _In_ AX_HOST_MANAGER *This)
{
    return AxAppDrop(AxAppFromIface(This));
}

/*
 * Package content is the local machine zone only for a local compartment; the rest is internet,
 * unless the application may reach the intranet and the standard manager places it there.
 */
static
HRESULT
AxAppZoneOf(
    _In_ IUri *Uri,
    _In_ DWORD Mode,
    _In_opt_ IInternetSecurityManagerEx2 *Standard,
    _Out_ DWORD *Zone)
{
    BOOL Local = FALSE;
    BOOL Web = FALSE;
    BOOL AppData = FALSE;
    HRESULT Status;

    /* A failed scheme lookup skips straight to the ms-appdata check */
    if (SUCCEEDED(AxSchemeMatches(Uri, L"ms-appx", &Local)) && !Local)
        AxSchemeMatches(Uri, L"ms-appx-web", &Web);
    if (!Local && !Web)
        AxSchemeMatches(Uri, L"ms-appdata", &AppData);
    if (Local || Web || AppData)
    {
        *Zone = (Local && (Mode & AX_MODE_LOCAL)) ? URLZONE_LOCAL_MACHINE : URLZONE_INTERNET;
        return S_OK;
    }

    if (!(Mode & AX_MODE_INTRANET))
    {
        *Zone = URLZONE_INTERNET;
        return S_OK;
    }

    Status = IInternetSecurityManagerEx2_MapUrlToZoneEx2(Standard, Uri, Zone, AX_MUTZ_NOSAVEDFILECHECK, NULL, NULL);
    if (FAILED(Status))
        return Status;
    if (*Zone == URLZONE_INTRANET || *Zone == URLZONE_INTERNET)
        return S_OK;

    Status = IInternetSecurityManagerEx2_MapUrlToZoneEx2(Standard, Uri, Zone,
                                                         AX_MUTZ_NOSAVEDFILECHECK | AX_MUTZ_DONT_USE_CACHE | AX_MUTZ_IGNORE_ZONE_MAPPINGS,
                                                         NULL, NULL);
    if (FAILED(Status))
        return Status;
    if (*Zone != URLZONE_INTRANET && *Zone != URLZONE_INTERNET)
        *Zone = URLZONE_INTERNET;
    return S_OK;
}

static
HRESULT
AxAppMapZone(
    _In_ PAX_APP_MANAGER App,
    _In_ IUri *Uri,
    _Out_ DWORD *Zone,
    _In_ DWORD Flags,
    _Outptr_opt_ LPWSTR *Map,
    _Out_opt_ DWORD *OutFlags)
{
    if (!Uri || !Zone || (Flags & (AX_MUTZ_NOSAVEDFILECHECK | AX_MUTZ_REQUIRESAVEDFILECHECK)) == (AX_MUTZ_NOSAVEDFILECHECK | AX_MUTZ_REQUIRESAVEDFILECHECK))
        return E_INVALIDARG;
    if (Map)
        *Map = NULL;
    if (OutFlags)
        *OutFlags = 0;
    return AxAppZoneOf(Uri, App->Mode, App->Standard, Zone);
}

static
HRESULT
STDMETHODCALLTYPE
AxAppMapUrlToZone(
    _In_ AX_HOST_MANAGER *This,
    _In_ IUri *Uri,
    _Out_ DWORD *Zone,
    _In_ DWORD Flags,
    _Outptr_opt_ LPWSTR *Map,
    _Out_opt_ DWORD *OutFlags)
{
    return AxAppMapZone(AxAppFromIface(This), Uri, Zone, Flags, Map, OutFlags);
}

static const WCHAR AxAppHostPath[] = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\AppHost";
static const WCHAR AxAppHostPolicyPath[] = L"SOFTWARE\\Policies\\Microsoft\\Windows\\CurrentVersion\\AppHost";
static const WCHAR AxEvaluationValue[] = L"EnableWebContentEvaluation";
static const WCHAR AxRedirectionValue[] = L"RedirectionKey";

/* A missing key is no error, it just stays NULL */
static
HRESULT
AxOpenTelemetryKey(
    _In_ HKEY Root,
    _In_ LPCWSTR Path,
    _Out_ HKEY *Key)
{
    LONG Error = RegOpenKeyExW(Root, Path, 0, KEY_QUERY_VALUE, Key);

    if (Error == ERROR_FILE_NOT_FOUND)
    {
        *Key = NULL;
        return S_OK;
    }
    return AxFromWin32(Error);
}

/* Only the first call opens the keys, whether or not that works */
static
HRESULT
AxEnsureTelemetryKeys(
    _Inout_ PAX_TELEMETRY Telemetry)
{
    HRESULT Status;

    if (Telemetry->KeysOpened)
        return S_OK;
    Telemetry->KeysOpened = TRUE;

    Status = AxOpenTelemetryKey(HKEY_LOCAL_MACHINE, AxAppHostPolicyPath, &Telemetry->PolicyKey);
    if (SUCCEEDED(Status))
        Status = AxOpenTelemetryKey(HKEY_LOCAL_MACHINE, AxAppHostPath, &Telemetry->MachineKey);
    if (SUCCEEDED(Status))
        Status = AxOpenTelemetryKey(HKEY_CURRENT_USER, AxAppHostPath, &Telemetry->UserKey);
    return Status;
}

static
HRESULT
AxReadDword(
    _In_ HKEY Key,
    _In_opt_ LPCWSTR SubKey,
    _In_ LPCWSTR Name,
    _Out_ DWORD *Value)
{
    DWORD Size = sizeof(*Value);

    return AxFromWin32(RegGetValueW(Key, SubKey, Name, RRF_RT_DWORD, NULL, Value, &Size));
}

/* The machine key may name another key whose RedirectionKey value is used instead */
static
HRESULT
AxReadEvaluation(
    _In_opt_ HKEY Key,
    _In_ BOOL FollowRedirection,
    _Inout_ DWORD *Value)
{
    WCHAR Redirection[MAX_PATH] = { 0 };
    DWORD Size = sizeof(Redirection);
    DWORD Redirected = 0;

    if (!Key)
        return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);

    if (FollowRedirection &&
        RegGetValueW(HKEY_LOCAL_MACHINE, AxAppHostPath, AxRedirectionValue, RRF_RT_REG_SZ, NULL, Redirection, &Size) == ERROR_SUCCESS &&
        SUCCEEDED(AxReadDword(HKEY_LOCAL_MACHINE, Redirection, AxRedirectionValue, &Redirected)))
    {
        *Value = Redirected;
        return S_OK;
    }
    return AxReadDword(Key, NULL, AxEvaluationValue, Value);
}

/* A policy that turns evaluation off wins; otherwise the user setting goes before the machine one */
static
HRESULT
AxIsTelemetryEnabled(
    _Inout_ PAX_TELEMETRY Telemetry,
    _Out_ BOOL *Enabled)
{
    DWORD Value = 0;
    HRESULT Status;

    *Enabled = FALSE;
    Status = AxEnsureTelemetryKeys(Telemetry);
    if (FAILED(Status))
        return Status;

    if (Telemetry->PolicyKey)
        Status = AxReadDword(Telemetry->PolicyKey, NULL, AxEvaluationValue, &Value);
    if (!Telemetry->PolicyKey || (SUCCEEDED(Status) && Value) || Status == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND))
    {
        Status = AxReadEvaluation(Telemetry->UserKey, FALSE, &Value);
        if (Status == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND))
            Status = AxReadEvaluation(Telemetry->MachineKey, TRUE, &Value);
    }
    if (SUCCEEDED(Status))
        *Enabled = (Value != 0);
    return Status;
}

/* Evaluation only covers web content outside the intranet; about:blank counts only when asked to */
static
BOOL
AxIsTelemetryAllowed(
    _In_ IUri *Uri,
    _In_ BOOL AllowBlank,
    _Inout_ PAX_TELEMETRY Telemetry)
{
    BSTR Text = NULL;
    BOOL Included = FALSE;
    BOOL Enabled = FALSE;
    DWORD Zone = 0;

    if (IUri_GetSchemeName(Uri, &Text) == S_OK)
    {
        Included = !AxIsPackageSchemeName(Text) && wcscmp(Text, L"ms-appdata") && wcscmp(Text, L"ms-local-stream") &&
                   wcscmp(Text, L"res");
    }
    SysFreeString(Text);
    if (!Included)
        return FALSE;

    if (!AllowBlank)
    {
        Text = NULL;
        Included = IUri_GetAbsoluteUri(Uri, &Text) == S_OK && wcscmp(Text, L"about:blank");
        SysFreeString(Text);
        if (!Included)
            return FALSE;
    }

    if (FAILED(AxAppZoneOf(Uri, Telemetry->Mode, Telemetry->Standard, &Zone)) || Zone == URLZONE_INTRANET)
        return FALSE;
    return SUCCEEDED(AxIsTelemetryEnabled(Telemetry, &Enabled)) && Enabled;
}

/* The context of an action as a URI string; any problem with it is E_FAIL */
static
HRESULT
AxUriFromContext(
    _In_opt_ BYTE *Context,
    _In_ DWORD ContextSize,
    _In_ BOOL BrowserParsing,
    _Outptr_ IUri **Uri)
{
    LPCWSTR Text = (LPCWSTR)Context;
    SIZE_T Count = ContextSize / sizeof(WCHAR);
    SIZE_T Length = 0;

    *Uri = NULL;
    if (!Text || ContextSize < sizeof(WCHAR))
        return E_FAIL;
    while (Length < Count && Text[Length])
        Length++;
    if (Length == Count)
        return E_FAIL;
    if (FAILED(CreateUri(Text, BrowserParsing ? AX_URI_WEB : AX_URI_PLAIN, 0, Uri)))
        return E_FAIL;
    return S_OK;
}

static
BOOL
AxHasFullWinRTAccess(
    _In_opt_ AX_APP_CONTEXT *AppContext,
    _In_ IUri *Uri)
{
    DWORD Capabilities = 0;

    if (!AppContext || FAILED(AppContext->lpVtbl->GetCapabilities(AppContext, Uri, &Capabilities)))
        return FALSE;
    return !!(Capabilities & AX_CAPABILITY_FULL_WINRT);
}

/* Same host, or an aliased context; Windows then compares the URI host with itself, so any alias passes */
static
BOOL
AxIsSameOrAliasedHost(
    _In_ IUri *Uri,
    _In_ IUri *ContextUri,
    _In_ AX_URL_HELPER *Helper)
{
    BSTR UriHost = NULL;
    BSTR ContextHost = NULL;
    BSTR SecondHost = NULL;
    IUri *Resolved = NULL;
    BOOL Aliased = FALSE;
    BOOL Same = FALSE;

    if (IUri_GetHost(Uri, &UriHost) == S_OK && IUri_GetHost(ContextUri, &ContextHost) == S_OK)
    {
        if (!wcscmp(UriHost, ContextHost))
        {
            Same = TRUE;
        }
        else if (SUCCEEDED(Helper->lpVtbl->ResolveSourceUriAlias(Helper, ContextUri, &Aliased, &Resolved)) && Aliased)
        {
            if (IUri_GetHost(Uri, &SecondHost) == S_OK)
                Same = !wcscmp(UriHost, SecondHost);
            SysFreeString(SecondHost);
        }
        if (Resolved)
            IUri_Release(Resolved);
    }
    SysFreeString(ContextHost);
    SysFreeString(UriHost);
    return Same;
}

/* Cross domain data and similar actions: local content always may; other content depends on its context */
static
BOOL
AxMayReachContext(
    _In_ IUri *Uri,
    _In_opt_ BYTE *Context,
    _In_ DWORD ContextSize,
    _In_ AX_URL_HELPER *Helper,
    _In_opt_ AX_APP_CONTEXT *AppContext)
{
    IUri *ContextUri = NULL;
    BOOL Allowed = FALSE;
    BOOL Package;
    BOOL Local;

    if (AxIsLocalCompartment(Uri))
        return TRUE;

    if (!AxIsWebCompartment(Uri))
    {
        if (AppContext &&
            SUCCEEDED(AxUriFromContext(Context, ContextSize, TRUE, &ContextUri)) &&
            SUCCEEDED(AxClassifyPackageUri(ContextUri, &Package, &Local)) && Package &&
            FAILED(AppContext->lpVtbl->IsAccessAllowed(AppContext, Uri, &Allowed)))
        {
            Allowed = FALSE;
        }
    }
    else if (AxHasFullWinRTAccess(AppContext, Uri))
    {
        Allowed = TRUE;
    }
    else if (SUCCEEDED(AxUriFromContext(Context, ContextSize, FALSE, &ContextUri)) && AxIsWebCompartment(ContextUri))
    {
        Allowed = AxIsSameOrAliasedHost(Uri, ContextUri, Helper);
    }

    if (ContextUri)
        IUri_Release(ContextUri);
    return Allowed;
}

/* Only GET requests for package or local stream content */
static
BOOL
AxIsVerbAllowed(
    _In_ IUri *Uri,
    _In_ BYTE *Context)
{
    LPCWSTR Verb;
    BSTR Scheme = NULL;
    BOOL Allowed = FALSE;

    AxRequire(Context != NULL);
    Verb = *(LPCWSTR *)Context;
    AxRequire(Verb != NULL);
    AxRequire(Uri != NULL);

    if (_wcsicmp(Verb, L"GET"))
        return FALSE;
    if (IUri_GetSchemeName(Uri, &Scheme) == S_OK)
        Allowed = AxIsPackageSchemeName(Scheme) || !wcscmp(Scheme, L"ms-local-stream");
    SysFreeString(Scheme);
    return Allowed;
}

/* Workers may cross domains within one compartment of one package; INET_E_DEFAULT_ACTION for non package URIs */
static
HRESULT
AxIsCrossDomainWorkerAllowed(
    _In_ IUri *Uri,
    _In_ IUri *ContextUri,
    _In_ AX_URL_HELPER *Helper,
    _Out_ BOOL *Allowed)
{
    IUri *First = NULL;
    IUri *Second = NULL;
    BSTR FirstHost = NULL;
    BSTR SecondHost = NULL;
    BOOL Package;
    BOOL Local;
    BOOL ContextPackage;
    BOOL ContextLocal;
    HRESULT Status;

    *Allowed = FALSE;
    Status = AxClassifyPackageUri(Uri, &Package, &Local);
    if (FAILED(Status))
        return Status;
    Status = AxClassifyPackageUri(ContextUri, &ContextPackage, &ContextLocal);
    if (FAILED(Status))
        return Status;
    if (!Package || !ContextPackage)
        return INET_E_DEFAULT_ACTION;
    if (Local != ContextLocal)
        return Status;

    Status = Helper->lpVtbl->ResolveHostAlias(Helper, Uri, &First);
    if (SUCCEEDED(Status))
        Status = Helper->lpVtbl->ResolveHostAlias(Helper, ContextUri, &Second);
    if (SUCCEEDED(Status))
        Status = IUri_GetHost(First, &FirstHost);
    if (SUCCEEDED(Status))
        Status = IUri_GetHost(Second, &SecondHost);
    if (SUCCEEDED(Status))
        *Allowed = !_wcsicmp(AxText(FirstHost), AxText(SecondHost));

    SysFreeString(SecondHost);
    SysFreeString(FirstHost);
    if (Second)
        IUri_Release(Second);
    if (First)
        IUri_Release(First);
    return Status;
}

/* Template entry flags */
#define AX_TEMPLATE_UNEXPECTED   0x1
#define AX_TEMPLATE_DEFAULT_ONLY 0x2
#define AX_TEMPLATE_PACKAGE_ONLY 0x4

typedef struct _AX_TEMPLATE_ENTRY
{
    DWORD Action;
    DWORD Policy;
    DWORD Flags;
} AX_TEMPLATE_ENTRY;

/* Fixed answers of the package security manager; the first entry for an action is the one used */
static const AX_TEMPLATE_ENTRY AxTemplate[] =
{
    { 0x1A02, 0, 2 }, { 0x1A03, 0, 2 }, { 0x1A06, 0, 2 }, { 0x1A05, 0, 2 }, { 0x1A04, 0, 2 }, { 0x1A00, 0x20000, 2 },
    { 0x2706, 3, 4 }, { 0x2705, 3, 4 }, { 0x1200, 3, 0 }, { 0x160B, 0, 0 }, { 0x270A, 3, 0 }, { 0x1609, 0, 0 },
    { 0x140A, 0, 0 }, { 0x160C, 3, 0 }, { 0x2704, 3, 0 }, { 0x160E, 3, 0 }, { 0x2301, 3, 0 }, { 0x2302, 3, 0 },
    { 0x1407, 3, 0 }, { 0x1611, 3, 0 }, { 0x160F, 3, 0 }, { 0x1406, 3, 0 }, { 0x160D, 3, 0 }, { 0x1811, 3, 0 },
    { 0x1610, 3, 0 }, { 0x140B, 3, 0 }, { 0x1A10, 0, 0 }, { 0x2701, 0, 0 }, { 0x2104, 0, 0 }, { 0x2100, 0, 0 },
    { 0x1604, 0, 0 }, { 0x1608, 0, 0 }, { 0x1601, 0, 0 }, { 0x1602, 0, 0 }, { 0x1603, 0, 0 }, { 0x1400, 0, 0 },
    { 0x1810, 0, 0 }, { 0x1205, 0, 0 }, { 0x2500, 0, 0 }, { 0x1409, 0, 0 }, { 0x1207, 0, 0 }, { 0x1803, 0, 0 },
    { 0x1405, 0, 0 }, { 0x1802, 0, 0 }, { 0x2000, 3, 0 }, { 0x1204, 3, 0 }, { 0x120A, 3, 0 }, { 0x1206, 3, 0 },
    { 0x1202, 3, 0 }, { 0x120B, 3, 0 }, { 0x1201, 3, 0 }, { 0x1208, 3, 0 }, { 0x1203, 3, 0 }, { 0x1209, 3, 0 },
    { 0x120C, 3, 0 }, { 0x2708, 3, 0 }, { 0x2703, 3, 0 }, { 0x1408, 3, 0 }, { 0x2201, 3, 0 }, { 0x2200, 3, 0 },
    { 0x2005, 3, 0 }, { 0x1001, 3, 0 }, { 0x1004, 3, 0 }, { 0x2107, 3, 0 }, { 0x2103, 3, 0 }, { 0x2102, 3, 0 },
    { 0x2101, 3, 0 }, { 0x160A, 3, 0 }, { 0x1605, 3, 0 }, { 0x1607, 3, 0 }, { 0x1606, 3, 0 }, { 0x2700, 3, 0 },
    { 0x2402, 3, 0 }, { 0x2007, 3, 0 }, { 0x2001, 3, 0 }, { 0x2004, 3, 0 }, { 0x1402, 3, 0 }, { 0x1401, 3, 0 },
    { 0x1806, 3, 0 }, { 0x1806, 3, 0 }, { 0x1808, 3, 0 }, { 0x1807, 3, 0 }, { 0x1800, 3, 0 }, { 0x1809, 3, 0 },
    { 0x1812, 3, 0 }, { 0x1804, 3, 0 }, { 0x2400, 3, 0 }, { 0x2600, 3, 0 }, { 0x2401, 3, 0 }, { 0x270B, 3, 0 },
    { 0x270C, 3, 1 }, { 0x2106, 3, 0 }, { 0x2709, 3, 0 }, { 0x2105, 3, 1 }, { 0x2300, 3, 1 }, { 0x1E05, 3, 1 },
    { 0x1A01, 3, 1 }, { 0x2702, 3, 0 }, { 0x270D, 3, 1 }, { 0x140C, 3, 0 }, { 0x140D, 0, 0 }, { 0x180F, 3, 2 },
    { 0x180E, 3, 2 }, { 0x180D, 3, 2 }, { 0x180C, 3, 1 }, { 0x180B, 3, 2 }, { 0x180A, 3, 1 }, { 0x1805, 3, 1 },
    { 0x1D00, 3, 1 }, { 0x1D03, 3, 1 }, { 0x1D06, 3, 1 }, { 0x1D01, 3, 1 }, { 0x1D04, 3, 1 }, { 0x1D02, 3, 1 },
    { 0x1D05, 3, 1 }, { 0x1C00, 0, 0 }
};

/* Writes a DWORD policy; a denial is S_FALSE except for URLACTION_FEATURE_DATA_BINDING */
static
HRESULT
AxActionFromTemplate(
    _In_ DWORD Action,
    _Out_writes_bytes_(sizeof(DWORD)) BYTE *Policy,
    _In_ DWORD Type)
{
    const AX_TEMPLATE_ENTRY *Entry = NULL;
    UINT Index;

    for (Index = 0; Index < ARRAY_SIZE(AxTemplate) && !Entry; Index++)
    {
        if (AxTemplate[Index].Action == Action)
            Entry = &AxTemplate[Index];
    }
    if (!Entry)
        AxFailFast();
    AxRequire(!(Entry->Flags & AX_TEMPLATE_UNEXPECTED));
    if (Entry->Flags & AX_TEMPLATE_DEFAULT_ONLY)
        AxRequire(Type == AX_CONTEXT_LOCAL || Type == AX_CONTEXT_WEB);
    else if (Entry->Flags & AX_TEMPLATE_PACKAGE_ONLY)
        AxRequire(AxIsPackageContext(Type));

    *(DWORD *)Policy = Entry->Policy;
    return (Entry->Policy == URLPOLICY_DISALLOW && Action != 0x2106) ? S_FALSE : S_OK;
}

/* Cross domain web worker check against the context URI string */
static
HRESULT
AxProcessWorkerAction(
    _In_ IUri *Uri,
    _In_ DWORD Action,
    _Out_writes_bytes_(sizeof(DWORD)) BYTE *Policy,
    _In_opt_ BYTE *Context,
    _In_ DWORD ContextSize,
    _In_ DWORD Type,
    _In_opt_ AX_URL_HELPER *Helper)
{
    LPCWSTR Text = (LPCWSTR)Context;
    SIZE_T Count = ContextSize / sizeof(WCHAR);
    SIZE_T Length = 0;
    IUri *ContextUri = NULL;
    BOOL Allowed = FALSE;
    HRESULT Status;

    AxRequire(AxIsPackageContext(Type));
    AxRequire(Helper != NULL);

    Policy[0] = URLPOLICY_DISALLOW;
    if (!Text || !Count)
        return S_FALSE;
    while (Length < Count && Text[Length])
        Length++;
    if (Length == Count)
        return E_INVALIDARG;

    Status = CreateUri(Text, AX_URI_RELATIVE, 0, &ContextUri);
    if (FAILED(Status))
        return Status;

    Status = AxIsCrossDomainWorkerAllowed(Uri, ContextUri, Helper, &Allowed);
    if (FAILED(Status))
    {
        if (Status == INET_E_DEFAULT_ACTION && Type != AX_CONTEXT_APP_HOST)
            Status = AxActionFromTemplate(Action, Policy, Type);
    }
    else if (Allowed)
    {
        Policy[0] = URLPOLICY_ALLOW;
        Status = S_OK;
    }
    else
    {
        Status = S_FALSE;
    }
    IUri_Release(ContextUri);
    return Status;
}

/* Policies are written as a single byte unless they come from the template */
static
HRESULT
AxProcessPackageAction(
    _In_ IUri *Uri,
    _In_ DWORD Action,
    _Out_writes_bytes_(PolicySize) BYTE *Policy,
    _In_ DWORD PolicySize,
    _In_opt_ BYTE *Context,
    _In_ DWORD ContextSize,
    _In_ DWORD Type,
    _In_opt_ AX_URL_HELPER *Helper,
    _Inout_opt_ PAX_TELEMETRY Telemetry,
    _In_opt_ AX_APP_CONTEXT *AppContext)
{
    BOOL Allowed = FALSE;
    BOOL Package;
    BOOL Local;

    if (!Policy || PolicySize < sizeof(DWORD))
        return E_INVALIDARG;

    switch (Action)
    {
        case 0x1406:
        case 0x160D:
        case 0x1610:
        case 0x1811:
            AxRequire(AxIsPackageContext(Type));
            AxRequire(Helper != NULL);
            Allowed = AxMayReachContext(Uri, Context, ContextSize, Helper, AppContext);
            break;

        case 0x140B:
            AxRequire(AxIsPackageContext(Type));
            AxRequire(Helper != NULL);
            Allowed = AxIsVerbAllowed(Uri, Context);
            break;

        case 0x160F:
            return AxProcessWorkerAction(Uri, Action, Policy, Context, ContextSize, Type, Helper);

        case 0x2301:
            AxRequire(Telemetry != NULL);
            Allowed = AxIsTelemetryAllowed(Uri, FALSE, Telemetry);
            break;

        case 0x2302:
            AxRequire(AxIsPackageContext(Type));
            if (Type == AX_CONTEXT_APP_HOST)
            {
                AxRequire(Telemetry != NULL);
                if (SUCCEEDED(AxClassifyPackageUri(Uri, &Package, &Local)) && Package)
                    Allowed = AxIsTelemetryAllowed((IUri *)Context, TRUE, Telemetry);
            }
            break;

        case 0x2704:
            Allowed = AxIsLocalCompartment(Uri) || AxHasFullWinRTAccess(AppContext, Uri);
            break;

        default:
            return AxActionFromTemplate(Action, Policy, Type);
    }

    Policy[0] = Allowed ? URLPOLICY_ALLOW : URLPOLICY_DISALLOW;
    return Allowed ? S_OK : S_FALSE;
}

/* Picks what each action gets to see before the shared action code runs */
static
HRESULT
AxAppProcessAction(
    _In_ PAX_APP_MANAGER App,
    _In_ IUri *Uri,
    _In_ DWORD Action,
    _Out_writes_bytes_(PolicySize) BYTE *Policy,
    _In_ DWORD PolicySize,
    _In_opt_ BYTE *Context,
    _In_ DWORD ContextSize)
{
    AX_APP_CONTEXT *AppContext = NULL;
    PAX_TELEMETRY Telemetry = NULL;
    BOOL Blocked = FALSE;

    switch (Action)
    {
        case 0x1406:
        case 0x160D:
        case 0x1610:
        case 0x1811:
        case 0x2704:
            AppContext = App->AppContext;
            break;

        case 0x1609:
            if (App->Type == AX_CONTEXT_WEBVIEW && App->Filter)
            {
                if (!Context || ContextSize != 8 ||
                    FAILED(App->Filter->lpVtbl->IsBlocked(App->Filter, Context, &Blocked)) || Blocked)
                {
                    Policy[0] = URLPOLICY_DISALLOW;
                    return S_FALSE;
                }
            }
            break;

        case AX_ACTION_ALLOW_A:
            AxRequire(App->Type == AX_CONTEXT_WEBVIEW);
            Policy[0] = URLPOLICY_ALLOW;
            return S_OK;

        case AX_ACTION_ALLOW_B:
            /* The app host's own manager answers zone elevation before it gets here */
            AxRequire(App->Type != AX_CONTEXT_APP_HOST);
            Policy[0] = URLPOLICY_ALLOW;
            return S_OK;

        case AX_ACTION_ALLOW_C:
            Policy[0] = URLPOLICY_ALLOW;
            return S_OK;

        case 0x2301:
            Telemetry = &App->Telemetry;
            break;
    }
    return AxProcessPackageAction(Uri, Action, Policy, PolicySize, Context, ContextSize, App->Type, App->Helper, Telemetry, AppContext);
}

static
HRESULT
STDMETHODCALLTYPE
AxAppProcessUrlAction(
    _In_ AX_HOST_MANAGER *This,
    _In_ IUri *Uri,
    _In_ DWORD Action,
    _Out_writes_bytes_(PolicySize) BYTE *Policy,
    _In_ DWORD PolicySize,
    _In_opt_ BYTE *Context,
    _In_ DWORD ContextSize,
    _In_ DWORD Flags,
    _Out_opt_ DWORD *OutFlags)
{
    HRESULT Status;

    UNREFERENCED_PARAMETER(Flags);

    if (!Uri || !Policy || PolicySize < sizeof(DWORD))
        return E_INVALIDARG;

    Status = AxAppProcessAction(AxAppFromIface(This), Uri, Action, Policy, PolicySize, Context, ContextSize);
    if (SUCCEEDED(Status) && OutFlags)
        *OutFlags = 0;
    return Status;
}

static
HRESULT
STDMETHODCALLTYPE
AxAppGetSecurityId(
    _In_ AX_HOST_MANAGER *This,
    _In_ IUri *Uri,
    _Out_ BYTE *Id,
    _Inout_ DWORD *IdSize)
{
    UNREFERENCED_PARAMETER(This);
    UNREFERENCED_PARAMETER(Uri);
    UNREFERENCED_PARAMETER(Id);
    UNREFERENCED_PARAMETER(IdSize);
    return INET_E_DEFAULT_ACTION;
}

/* Controls are never confirmed safe for package content */
static
HRESULT
STDMETHODCALLTYPE
AxAppQueryCustomPolicy(
    _In_ AX_HOST_MANAGER *This,
    _In_ IUri *Uri,
    _In_ REFGUID Key,
    _Outptr_ BYTE **Policy,
    _Out_ DWORD *PolicySize,
    _In_opt_ BYTE *Context,
    _In_ DWORD ContextSize)
{
    UNREFERENCED_PARAMETER(Uri);

    if (!IsEqualGUID(Key, &AxConfirmObjectSafety))
        return INET_E_DEFAULT_ACTION;
    AxRequire(AxAppFromIface(This)->Type != AX_CONTEXT_LOCAL && AxAppFromIface(This)->Type != AX_CONTEXT_WEB);
    if (ContextSize != sizeof(struct CONFIRMSAFETY))
        return E_INVALIDARG;
    if (!Context || !Policy || !PolicySize)
        return E_POINTER;

    *PolicySize = sizeof(DWORD);
    *Policy = CoTaskMemAlloc(sizeof(DWORD));
    if (!*Policy)
        return E_OUTOFMEMORY;
    *(DWORD *)*Policy = URLPOLICY_DISALLOW;
    return S_OK;
}

static
HRESULT
STDMETHODCALLTYPE
AxAppGetZoneActionPolicyEx(
    _In_ AX_HOST_MANAGER *This,
    _In_ DWORD Zone,
    _In_ DWORD Action,
    _Out_writes_bytes_(PolicySize) BYTE *Policy,
    _In_ DWORD PolicySize,
    _In_ URLZONEREG Region,
    _In_ DWORD Flags)
{
    UNREFERENCED_PARAMETER(This);
    UNREFERENCED_PARAMETER(Zone);
    UNREFERENCED_PARAMETER(Region);
    UNREFERENCED_PARAMETER(Flags);

    if (!Policy || PolicySize < sizeof(DWORD))
        return E_INVALIDARG;
    if (Action != AX_ACTION_COOKIES)
        return INET_E_DEFAULT_ACTION;
    Policy[0] = URLPOLICY_ALLOW;
    return S_OK;
}

static const AX_HOST_MANAGER_VTBL AxAppVtbl =
{
    AxAppQueryInterface,
    AxAppAddRef,
    AxAppRelease,
    AxAppMapUrlToZone,
    AxAppProcessUrlAction,
    AxAppGetSecurityId,
    AxAppQueryCustomPolicy,
    AxAppGetZoneActionPolicyEx
};

static
HRESULT
STDMETHODCALLTYPE
AxZiQueryInterface(
    _In_ AX_ZONE_INTERNAL *This,
    _In_ REFIID Iid,
    _Outptr_ void **Object)
{
    return AxAppQuery(AxAppFromInternal(This), Iid, Object);
}

static
ULONG
STDMETHODCALLTYPE
AxZiAddRef(
    _In_ AX_ZONE_INTERNAL *This)
{
    return InterlockedIncrement(&AxAppFromInternal(This)->References);
}

static
ULONG
STDMETHODCALLTYPE
AxZiRelease(
    _In_ AX_ZONE_INTERNAL *This)
{
    return AxAppDrop(AxAppFromInternal(This));
}

static
HRESULT
STDMETHODCALLTYPE
AxZiMapUrlToZoneInternal(
    _In_ AX_ZONE_INTERNAL *This,
    _In_ IUri *Uri,
    _Out_ DWORD *Zone,
    _In_ DWORD Flags,
    _Outptr_opt_ LPWSTR *Map,
    _Out_opt_ DWORD *OutFlags,
    _In_ DWORD Extra,
    _Out_opt_ DWORD *ExtraOut)
{
    UNREFERENCED_PARAMETER(Extra);
    UNREFERENCED_PARAMETER(ExtraOut);
    return AxAppMapZone(AxAppFromInternal(This), Uri, Zone, Flags, Map, OutFlags);
}

static const AX_ZONE_INTERNAL_VTBL AxZoneInternalVtbl =
{
    AxZiQueryInterface,
    AxZiAddRef,
    AxZiRelease,
    AxZiMapUrlToZoneInternal
};

/*
 * Whether the token may reach the private network, as an AppContainer capability.
 * ReactOS kernelbase lacks CheckTokenCapability, so the ntdll routine it wraps is used instead.
 */
static
HRESULT
AxHasIntranetCapability(
    _Out_ BOOL *Capable)
{
    typedef BOOL (WINAPI *AX_CHECK_CAPABILITY)(HANDLE, PSID, PBOOL);
    typedef LONG (NTAPI *AX_RTL_CHECK_CAPABILITY)(HANDLE, PSID, PBOOLEAN);
    typedef ULONG (NTAPI *AX_STATUS_TO_ERROR)(LONG);
    BYTE Sid[SECURITY_MAX_SID_SIZE];
    DWORD SidSize = sizeof(Sid);
    AX_CHECK_CAPABILITY Check = NULL;
    AX_RTL_CHECK_CAPABILITY RtlCheck = NULL;
    AX_STATUS_TO_ERROR ToError = NULL;
    BOOLEAN RtlCapable = FALSE;
    HMODULE Module;
    HMODULE Ntdll;
    LONG NtStatus;
    HRESULT Status = S_OK;

    *Capable = FALSE;
    if (!CreateWellKnownSid(WinCapabilityPrivateNetworkClientServerSid, NULL, Sid, &SidSize))
        return AxFromWin32(GetLastError());

    Module = LoadLibraryExW(L"kernelbase.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (Module)
        Check = (AX_CHECK_CAPABILITY)GetProcAddress(Module, "CheckTokenCapability");
    if (Check)
    {
        if (!Check(NULL, Sid, Capable))
            Status = AxFromWin32(GetLastError());
        FreeLibrary(Module);
        return Status;
    }
    if (Module)
        FreeLibrary(Module);

    Ntdll = GetModuleHandleW(L"ntdll.dll");
    if (Ntdll)
    {
        RtlCheck = (AX_RTL_CHECK_CAPABILITY)GetProcAddress(Ntdll, "RtlCheckTokenCapability");
        ToError = (AX_STATUS_TO_ERROR)GetProcAddress(Ntdll, "RtlNtStatusToDosError");
    }
    if (!RtlCheck || !ToError)
        return HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);

    NtStatus = RtlCheck(NULL, Sid, &RtlCapable);
    if (NtStatus < 0)
        return AxFromWin32(ToError(NtStatus));
    *Capable = RtlCapable;
    return S_OK;
}

/* Contexts 1 and 2 are compartments; any other keeps the three objects it carries */
static
HRESULT
AxAppInitialize(
    _In_ PAX_APP_MANAGER App,
    _In_ const AX_SECURITY_CONTEXT *Context)
{
    IInternetSecurityManager *Standard = NULL;
    BOOL Intranet;
    DWORD Mode;
    HRESULT Status;

    App->Type = Context->Type;
    Status = AxHasIntranetCapability(&Intranet);
    if (FAILED(Status))
        return Status;

    Mode = Intranet ? AX_MODE_INTRANET : 0;
    if (App->Type == AX_CONTEXT_LOCAL || App->Type == AX_CONTEXT_WEB)
    {
        AxRequire(Context->First == NULL);
        if (App->Type == AX_CONTEXT_LOCAL)
            Mode |= AX_MODE_LOCAL;
    }
    else
    {
        AxRequire(Context->First != NULL);
        App->Helper = (AX_URL_HELPER *)Context->First;
        App->Filter = (AX_ACTION_FILTER *)Context->Second;
        App->AppContext = (AX_APP_CONTEXT *)Context->Third;
        App->Helper->lpVtbl->AddRef(App->Helper);
        if (App->Filter)
            App->Filter->lpVtbl->AddRef(App->Filter);
        if (App->AppContext)
            App->AppContext->lpVtbl->AddRef(App->AppContext);
    }
    App->Mode = Mode;

    Status = CoInternetCreateSecurityManager(NULL, &Standard, 0);
    if (SUCCEEDED(Status))
    {
        Status = IInternetSecurityManager_QueryInterface(Standard, &IID_IInternetSecurityManagerEx2, (void **)&App->Standard);
        IInternetSecurityManager_Release(Standard);
    }
    if (FAILED(Status))
        return Status;

    App->Telemetry.Mode = App->Mode;
    App->Telemetry.Standard = App->Standard;
    return S_OK;
}

HRESULT
WINAPI
CreateAppxSecurityManager(
    _In_ const AX_SECURITY_CONTEXT *Context,
    _Outptr_ IUnknown **Manager)
{
    PAX_APP_MANAGER App;
    HRESULT Status;

    App = calloc(1, sizeof(*App));
    if (!App)
        return E_OUTOFMEMORY;
    App->Iface.lpVtbl = &AxAppVtbl;
    App->Internal.lpVtbl = &AxZoneInternalVtbl;
    App->References = 1;
    URLMON_LockModule();

    Status = AxAppInitialize(App, Context);
    if (SUCCEEDED(Status))
        Status = AxAppQuery(App, &IID_AxWebSecurityManager, (void **)Manager);
    AxAppDrop(App);
    return Status;
}

static
HRESULT
STDMETHODCALLTYPE
AxUrlQueryInterface(
    _In_ AX_URL_HELPER *This,
    _In_ REFIID Iid,
    _Outptr_ void **Object)
{
    if (!IsEqualIID(Iid, &IID_IUnknown) && !IsEqualIID(Iid, &IID_AxUrlHelper))
    {
        *Object = NULL;
        return E_NOINTERFACE;
    }
    *Object = This;
    InterlockedIncrement(&This->References);
    return S_OK;
}

static
ULONG
STDMETHODCALLTYPE
AxUrlAddRef(
    _In_ AX_URL_HELPER *This)
{
    return InterlockedIncrement(&This->References);
}

static
ULONG
STDMETHODCALLTYPE
AxUrlRelease(
    _In_ AX_URL_HELPER *This)
{
    LONG Remaining = InterlockedDecrement(&This->References);
    UINT32 Index;

    if (Remaining)
        return Remaining;
    if (This->Hosts)
    {
        for (Index = 0; Index < This->Count; Index++)
        {
            SysFreeString(This->Hosts[Index].Name);
            SysFreeString(This->Hosts[Index].FullName);
        }
        free(This->Hosts);
    }
    free(This->LowerName);
    if (This->ResourceMap)
        IUnknown_Release(This->ResourceMap);
    if (This->Services)
        IServiceProvider_Release(This->Services);
    free(This);
    URLMON_UnlockModule();
    return 0;
}

/* Hosts with upper case or non ASCII characters get urlmon's canonical form; NULL means the name is fine as it is */
static
HRESULT
AxNormalizeHost(
    _In_ LPCWSTR Name,
    _Outptr_result_maybenull_ BSTR *Normalized)
{
    IUriBuilder *Builder = NULL;
    IUri *Uri = NULL;
    BSTR Host = NULL;
    LPCWSTR Cursor;
    HRESULT Status;

    *Normalized = NULL;
    AxRequire(*Name != UNICODE_NULL);
    for (Cursor = Name; *Cursor; Cursor++)
    {
        if ((*Cursor >= L'A' && *Cursor <= L'Z') || *Cursor > 0x7F)
            break;
    }
    if (!*Cursor)
        return S_OK;

    Status = CreateIUriBuilder(NULL, 0, 0, &Builder);
    if (SUCCEEDED(Status))
        Status = IUriBuilder_SetHost(Builder, Name);
    if (SUCCEEDED(Status))
        Status = IUriBuilder_CreateUri(Builder, Uri_CREATE_ALLOW_RELATIVE, 0, 0, &Uri);
    if (SUCCEEDED(Status))
    {
        Status = IUri_GetHost(Uri, &Host);
        if (SUCCEEDED(Status))
        {
            AxRequire(Status == S_OK);
            *Normalized = Host;
            Host = NULL;
        }
    }

    SysFreeString(Host);
    if (Uri)
        IUri_Release(Uri);
    if (Builder)
        IUriBuilder_Release(Builder);
    return Status;
}

static
HRESULT
AxNormalizedPackageName(
    _In_ const PACKAGE_INFO *Package,
    _Outptr_ BSTR *Name)
{
    HRESULT Status;

    Status = AxNormalizeHost(Package->packageId.name, Name);
    if (FAILED(Status) || *Name)
        return Status;
    *Name = SysAllocString(Package->packageId.name);
    return *Name ? S_OK : E_OUTOFMEMORY;
}

/*
 * Finds the package an URI's host names. Found is FALSE with S_OK when the URI has no host at all,
 * and E_INVALIDARG comes back for a host that belongs to none of the packages.
 */
static
HRESULT
AxUrlFindPackage(
    _In_ PAX_URL_HELPER Helper,
    _In_ IUri *Uri,
    _Out_ BOOL *Found,
    _Out_ UINT32 *Index)
{
    BSTR Host = NULL;
    BSTR Normalized = NULL;
    LPCWSTR Name;
    HRESULT Status;
    UINT32 Current;

    *Found = FALSE;
    *Index = 0;
    Status = IUri_GetHost(Uri, &Host);
    if (Status == S_FALSE)
    {
        SysFreeString(Host);
        return S_OK;
    }
    if (FAILED(Status))
    {
        SysFreeString(Host);
        return Status;
    }

    Status = AxNormalizeHost(Host, &Normalized);
    if (SUCCEEDED(Status))
    {
        Name = Normalized ? Normalized : Host;
        Status = E_INVALIDARG;
        for (Current = 0; Current < Helper->Count; Current++)
        {
            if (!wcscmp(Name, Helper->Hosts[Current].Name))
            {
                *Found = TRUE;
                *Index = Current;
                Status = S_OK;
                break;
            }
        }
    }
    SysFreeString(Normalized);
    SysFreeString(Host);
    return Status;
}

/* ms-appx://<package name>/, the root every relative package URI is resolved against */
static
HRESULT
AxCreatePackageRootUri(
    _In_ LPCWSTR LowerName,
    _Outptr_ IUri **Root)
{
    IUriBuilder *Builder = NULL;
    HRESULT Status;

    Status = CreateIUriBuilder(NULL, 0, 0, &Builder);
    if (SUCCEEDED(Status))
        Status = IUriBuilder_SetSchemeName(Builder, L"ms-appx");
    if (SUCCEEDED(Status))
        Status = IUriBuilder_SetHost(Builder, LowerName);
    if (SUCCEEDED(Status))
        Status = IUriBuilder_SetPath(Builder, L"/");
    if (SUCCEEDED(Status))
        Status = IUriBuilder_CreateUri(Builder, 0, 0, 0, Root);
    if (Builder)
        IUriBuilder_Release(Builder);
    return Status;
}

static
HRESULT
STDMETHODCALLTYPE
AxUrlResolveRelative(
    _In_ AX_URL_HELPER *This,
    _In_ IUri *Uri,
    _Outptr_ IUri **Resolved)
{
    IUri *Root = NULL;
    HRESULT Status;

    Status = AxCreatePackageRootUri(This->LowerName, &Root);
    if (SUCCEEDED(Status))
        Status = CoInternetCombineIUri(Root, Uri, 0, Resolved, 0);
    if (Root)
        IUri_Release(Root);
    return Status;
}

/* An empty host stands for the main package; anything else is returned unchanged */
static
HRESULT
STDMETHODCALLTYPE
AxUrlResolveHostAlias(
    _In_ AX_URL_HELPER *This,
    _In_ IUri *Uri,
    _Outptr_ IUri **Resolved)
{
    IUri *Slash = NULL;
    IUri *Rooted = NULL;
    IUriBuilder *Builder = NULL;
    BSTR Host = NULL;
    BOOL HasHost = FALSE;
    DWORD HostLength = 0;
    HRESULT Status;

    *Resolved = NULL;
    Status = IUri_HasProperty(Uri, Uri_PROPERTY_HOST, &HasHost);
    if (FAILED(Status))
        return Status;
    if (HasHost)
    {
        Status = IUri_GetPropertyLength(Uri, Uri_PROPERTY_HOST, &HostLength, 0);
        if (FAILED(Status))
            return Status;
    }
    if (!HasHost || HostLength)
    {
        IUri_AddRef(Uri);
        *Resolved = Uri;
        return Status;
    }

    Status = CreateUri(L"/", AX_URI_RELATIVE, 0, &Slash);
    if (SUCCEEDED(Status))
        Status = AxUrlResolveRelative(This, Slash, &Rooted);
    if (SUCCEEDED(Status))
    {
        Status = IUri_GetHost(Rooted, &Host);
        if (Status == S_FALSE)
            AxFailFast();
    }
    if (SUCCEEDED(Status))
        Status = CreateIUriBuilder(Uri, 0, 0, &Builder);
    if (SUCCEEDED(Status))
        Status = IUriBuilder_SetHost(Builder, Host);
    if (SUCCEEDED(Status))
        Status = IUriBuilder_CreateUri(Builder, (DWORD)-1, 0, 0, Resolved);

    SysFreeString(Host);
    if (Builder)
        IUriBuilder_Release(Builder);
    if (Rooted)
        IUri_Release(Rooted);
    if (Slash)
        IUri_Release(Slash);
    if (SUCCEEDED(Status))
        AxRequire(*Resolved != NULL);
    return Status;
}

/* Encoders decide per code point what stays as it is */
typedef BOOL (*AX_KEEP_CODE_POINT)(ULONG CodePoint);

/* Letters, digits, "-._~" and both slashes stay; everything else is escaped */
static
BOOL
AxKeepInRelativePath(
    _In_ ULONG CodePoint)
{
    if ((CodePoint >= L'0' && CodePoint <= L'9') || (CodePoint >= L'A' && CodePoint <= L'Z') || (CodePoint >= L'a' && CodePoint <= L'z'))
        return TRUE;
    return CodePoint == L'-' || CodePoint == L'.' || CodePoint == L'_' || CodePoint == L'~' || CodePoint == L'\\' || CodePoint == L'/';
}

/* Only periods are escaped in a security domain */
static
BOOL
AxKeepInDomain(
    _In_ ULONG CodePoint)
{
    return CodePoint != L'.';
}

/*
 * Percent encodes Text as UTF-8 with upper case hex digits. Needed receives the encoded length without
 * the terminator; Buffer may be NULL to only measure. Unpaired surrogates are E_INVALIDARG.
 */
static
HRESULT
AxPercentEncode(
    _In_reads_(Length) LPCWSTR Text,
    _In_ SIZE_T Length,
    _In_ AX_KEEP_CODE_POINT Keep,
    _Out_opt_ LPWSTR Buffer,
    _Out_ SIZE_T *Needed)
{
    static const WCHAR Hex[] = L"0123456789ABCDEF";
    BYTE Bytes[4];
    SIZE_T Read = 0;
    SIZE_T Written = 0;
    ULONG CodePoint;
    UINT Units;
    UINT Count;
    UINT Index;

    *Needed = 0;
    while (Read < Length)
    {
        CodePoint = Text[Read];
        Units = 1;
        if (IS_HIGH_SURROGATE(Text[Read]))
        {
            if (Read + 1 >= Length || !IS_LOW_SURROGATE(Text[Read + 1]))
                return E_INVALIDARG;
            CodePoint = 0x10000 + ((Text[Read] - 0xD800) << 10) + (Text[Read + 1] - 0xDC00);
            Units = 2;
        }
        else if (IS_LOW_SURROGATE(Text[Read]))
        {
            return E_INVALIDARG;
        }

        if (Keep(CodePoint))
        {
            for (Index = 0; Index < Units; Index++)
            {
                if (Buffer)
                    Buffer[Written] = Text[Read + Index];
                Written++;
            }
            Read += Units;
            continue;
        }

        if (CodePoint < 0x80)
        {
            Bytes[0] = (BYTE)CodePoint;
            Count = 1;
        }
        else if (CodePoint < 0x800)
        {
            Bytes[0] = (BYTE)(0xC0 | (CodePoint >> 6));
            Bytes[1] = (BYTE)(0x80 | (CodePoint & 0x3F));
            Count = 2;
        }
        else if (CodePoint < 0x10000)
        {
            Bytes[0] = (BYTE)(0xE0 | (CodePoint >> 12));
            Bytes[1] = (BYTE)(0x80 | ((CodePoint >> 6) & 0x3F));
            Bytes[2] = (BYTE)(0x80 | (CodePoint & 0x3F));
            Count = 3;
        }
        else
        {
            Bytes[0] = (BYTE)(0xF0 | (CodePoint >> 18));
            Bytes[1] = (BYTE)(0x80 | ((CodePoint >> 12) & 0x3F));
            Bytes[2] = (BYTE)(0x80 | ((CodePoint >> 6) & 0x3F));
            Bytes[3] = (BYTE)(0x80 | (CodePoint & 0x3F));
            Count = 4;
        }
        for (Index = 0; Index < Count; Index++)
        {
            if (Buffer)
            {
                Buffer[Written] = L'%';
                Buffer[Written + 1] = Hex[Bytes[Index] >> 4];
                Buffer[Written + 2] = Hex[Bytes[Index] & 0xF];
            }
            Written += 3;
        }
        Read += Units;
    }
    if (Buffer)
        Buffer[Written] = UNICODE_NULL;
    *Needed = Written;
    return S_OK;
}

/* Escapes a relative Windows path for use as a URI path and turns backslashes into slashes */
static
HRESULT
STDMETHODCALLTYPE
AxUrlConvertPathToString(
    _In_ AX_URL_HELPER *This,
    _In_ LPCWSTR Path,
    _Out_ SIZE_T *Length,
    _Outptr_ LPWSTR *Result)
{
    SIZE_T PathLength = wcslen(Path);
    SIZE_T Needed;
    LPWSTR Encoded;
    SIZE_T Index;
    HRESULT Status;

    UNREFERENCED_PARAMETER(This);

    Status = AxPercentEncode(Path, PathLength, AxKeepInRelativePath, NULL, &Needed);
    if (FAILED(Status))
        return Status;
    Encoded = malloc((Needed + 1) * sizeof(WCHAR));
    if (!Encoded)
        return E_OUTOFMEMORY;
    Status = AxPercentEncode(Path, PathLength, AxKeepInRelativePath, Encoded, &Needed);
    if (SUCCEEDED(Status))
    {
        for (Index = 0; Index < Needed; Index++)
        {
            if (Encoded[Index] == L'\\')
                Encoded[Index] = L'/';
        }
        *Length = Needed;
        *Result = SysAllocString(Encoded);
    }
    free(Encoded);
    return Status;
}

static
HRESULT
STDMETHODCALLTYPE
AxUrlConvertPathToUri(
    _In_ AX_URL_HELPER *This,
    _In_ LPCWSTR Path,
    _Outptr_ IUri **Result)
{
    LPWSTR Encoded = NULL;
    SIZE_T Length;
    HRESULT Status;

    Status = AxUrlConvertPathToString(This, Path, &Length, &Encoded);
    if (SUCCEEDED(Status))
        Status = CreateUri(Encoded, AX_URI_RELATIVE, 0, Result);
    SysFreeString(Encoded);
    return Status;
}

/* TRUE for the URIs of dependency packages, FALSE for the main package or no host */
static
HRESULT
STDMETHODCALLTYPE
AxUrlGetDependencyState(
    _In_ AX_URL_HELPER *This,
    _In_ IUri *Uri,
    _Out_ BOOL *State)
{
    BOOL Found;
    UINT32 Index;
    HRESULT Status;

    Status = AxUrlFindPackage(This, Uri, &Found, &Index);
    if (SUCCEEDED(Status))
        *State = Found && Index != 0;
    return Status;
}

/* A URI without a host is moved onto the main package's host */
static
HRESULT
STDMETHODCALLTYPE
AxUrlResolveSourceAlias(
    _In_ AX_URL_HELPER *This,
    _In_ IUri *Uri,
    _Out_ BOOL *Aliased,
    _Outptr_ IUri **Resolved)
{
    IUriBuilderFactory *Factory = NULL;
    IUriBuilder *Builder = NULL;
    BSTR Host = NULL;
    HRESULT Status;

    AxRequire(This->Hosts != NULL && This->Count != 0);

    Status = IUri_GetHost(Uri, &Host);
    if (Status == S_FALSE)
        Status = E_INVALIDARG;
    if (FAILED(Status))
    {
        SysFreeString(Host);
        return Status;
    }

    if (SysStringLen(Host))
    {
        *Aliased = FALSE;
        IUri_AddRef(Uri);
        *Resolved = Uri;
        SysFreeString(Host);
        return S_OK;
    }
    SysFreeString(Host);

    Status = IUri_QueryInterface(Uri, &IID_IUriBuilderFactory, (void **)&Factory);
    if (SUCCEEDED(Status))
        Status = IUriBuilderFactory_CreateInitializedIUriBuilder(Factory, 0, 0, &Builder);
    if (SUCCEEDED(Status))
        Status = IUriBuilder_SetHost(Builder, This->Hosts[0].Name);
    if (SUCCEEDED(Status))
        Status = IUriBuilder_CreateUriSimple(Builder, 0, 0, Resolved);
    if (SUCCEEDED(Status))
        *Aliased = TRUE;

    if (Builder)
        IUriBuilder_Release(Builder);
    if (Factory)
        IUriBuilderFactory_Release(Factory);
    return Status;
}

static
HRESULT
STDMETHODCALLTYPE
AxUrlGetFullNameForUri(
    _In_ AX_URL_HELPER *This,
    _In_ IUri *Uri,
    _Outptr_result_maybenull_ LPWSTR *FullName)
{
    BOOL Found;
    UINT32 Index;
    HRESULT Status;

    *FullName = NULL;
    Status = AxUrlFindPackage(This, Uri, &Found, &Index);
    if (SUCCEEDED(Status) && Found)
    {
        *FullName = SysAllocString(This->Hosts[Index].FullName);
        if (!*FullName)
            Status = E_OUTOFMEMORY;
    }
    return Status;
}

static
HRESULT
STDMETHODCALLTYPE
AxUrlGetLowerCaseName(
    _In_ AX_URL_HELPER *This,
    _Outptr_ LPWSTR *Name)
{
    AxRequire(This->LowerName != NULL);
    *Name = SysAllocString(This->LowerName);
    return *Name ? S_OK : E_OUTOFMEMORY;
}

static
HRESULT
STDMETHODCALLTYPE
AxUrlGetFamilyName(
    _In_ AX_URL_HELPER *This,
    _Outptr_ LPWSTR *Name)
{
    *Name = SysAllocString(This->Packages[0].packageFamilyName);
    AxRequire(*Name != NULL);
    return S_OK;
}

static const AX_URL_HELPER_VTBL AxUrlHelperVtbl =
{
    AxUrlQueryInterface,
    AxUrlAddRef,
    AxUrlRelease,
    AxUrlResolveHostAlias,
    AxUrlResolveRelative,
    AxUrlConvertPathToString,
    AxUrlConvertPathToUri,
    AxUrlGetDependencyState,
    AxUrlResolveSourceAlias,
    AxUrlGetFullNameForUri,
    AxUrlGetLowerCaseName,
    AxUrlGetFamilyName
};

/* The caller's package array is kept, not copied, and must outlive the helper */
static
HRESULT
AxUrlInitialize(
    _In_ PAX_URL_HELPER Helper,
    _In_ const PACKAGE_INFO *Packages,
    _In_ UINT32 Count,
    _In_opt_ IUnknown *ResourceMap,
    _In_opt_ IServiceProvider *Services)
{
    UINT32 Index;
    WCHAR *Cursor;
    HRESULT Status;

    AxRequire(Count != 0);
    Helper->Hosts = calloc(Count, sizeof(*Helper->Hosts));
    if (!Helper->Hosts)
        return E_OUTOFMEMORY;
    Helper->Count = Count;

    for (Index = 0; Index < Count; Index++)
    {
        Status = AxNormalizedPackageName(&Packages[Index], &Helper->Hosts[Index].Name);
        if (FAILED(Status))
            return Status;
        Helper->Hosts[Index].FullName = SysAllocString(Packages[Index].packageFullName);
        if (!Helper->Hosts[Index].FullName)
            return E_OUTOFMEMORY;
    }

    Helper->LowerName = malloc(AX_PACKAGE_NAME_CHARS * sizeof(WCHAR));
    if (!Helper->LowerName)
        return E_OUTOFMEMORY;
    lstrcpynW(Helper->LowerName, Packages[0].packageId.name, AX_PACKAGE_NAME_CHARS);
    if (lstrlenW(Packages[0].packageId.name) >= AX_PACKAGE_NAME_CHARS)
        return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);

    if (ResourceMap)
    {
        Status = IUnknown_QueryInterface(ResourceMap, &IID_AxResourceMap2, (void **)&Helper->ResourceMap);
        if (FAILED(Status))
            return Status;
    }

    /* Only ASCII letters are folded, as package names allow nothing else that has case */
    for (Cursor = Helper->LowerName; *Cursor; Cursor++)
    {
        if (*Cursor >= L'A' && *Cursor <= L'Z')
            *Cursor += L'a' - L'A';
    }

    Helper->Packages = Packages;
    Helper->Services = Services;
    if (Services)
        IServiceProvider_AddRef(Services);
    return S_OK;
}

static
HRESULT
AxCreateUrlHelper(
    _In_ const PACKAGE_INFO *Packages,
    _In_ UINT32 Count,
    _In_opt_ IUnknown *ResourceMap,
    _In_opt_ IServiceProvider *Services,
    _Outptr_ PAX_URL_HELPER *Helper)
{
    PAX_URL_HELPER Created;
    HRESULT Status;

    *Helper = NULL;
    Created = calloc(1, sizeof(*Created));
    if (!Created)
        return E_OUTOFMEMORY;
    Created->lpVtbl = &AxUrlHelperVtbl;
    Created->References = 1;
    URLMON_LockModule();

    Status = AxUrlInitialize(Created, Packages, Count, ResourceMap, Services);
    if (FAILED(Status))
    {
        AxUrlRelease(Created);
        return Status;
    }
    *Helper = Created;
    return S_OK;
}

HRESULT
WINAPI
CreateAppxUrlHelper(
    _In_ const PACKAGE_INFO *Packages,
    _In_ UINT32 Count,
    _In_opt_ IUnknown *ResourceMap,
    _Outptr_ IUnknown **Helper)
{
    if (!Packages || !Helper)
        return E_INVALIDARG;
    return AxCreateUrlHelper(Packages, Count, ResourceMap, NULL, (PAX_URL_HELPER *)Helper);
}

/* Package protocol: ms-appx URIs are served from the package's files through the file protocol */

/* Resource candidate of a resource map; only the file path is used */
typedef struct _AX_RESOURCE_CANDIDATE AX_RESOURCE_CANDIDATE;

typedef struct _AX_RESOURCE_CANDIDATE_VTBL
{
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(AX_RESOURCE_CANDIDATE *This, REFIID Iid, void **Object);
    ULONG (STDMETHODCALLTYPE *AddRef)(AX_RESOURCE_CANDIDATE *This);
    ULONG (STDMETHODCALLTYPE *Release)(AX_RESOURCE_CANDIDATE *This);
    void *Slot3;
    HRESULT (STDMETHODCALLTYPE *GetFilePath)(AX_RESOURCE_CANDIDATE *This, LPWSTR *Path);
} AX_RESOURCE_CANDIDATE_VTBL;

struct _AX_RESOURCE_CANDIDATE
{
    const AX_RESOURCE_CANDIDATE_VTBL *lpVtbl;
};

/* Resource map; only the candidate lookup is used */
typedef struct _AX_RESOURCE_MAP AX_RESOURCE_MAP;

typedef struct _AX_RESOURCE_MAP_VTBL
{
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(AX_RESOURCE_MAP *This, REFIID Iid, void **Object);
    ULONG (STDMETHODCALLTYPE *AddRef)(AX_RESOURCE_MAP *This);
    ULONG (STDMETHODCALLTYPE *Release)(AX_RESOURCE_MAP *This);
    void *Slot3;
    void *Slot4;
    HRESULT (STDMETHODCALLTYPE *GetCandidate)(AX_RESOURCE_MAP *This, LPCWSTR ResourceUri, IUnknown **Candidate);
} AX_RESOURCE_MAP_VTBL;

struct _AX_RESOURCE_MAP
{
    const AX_RESOURCE_MAP_VTBL *lpVtbl;
};

/* Host service that hands out the resource map when none was given up front */
typedef struct _AX_RESOURCE_MAP_SOURCE AX_RESOURCE_MAP_SOURCE;

typedef struct _AX_RESOURCE_MAP_SOURCE_VTBL
{
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(AX_RESOURCE_MAP_SOURCE *This, REFIID Iid, void **Object);
    ULONG (STDMETHODCALLTYPE *AddRef)(AX_RESOURCE_MAP_SOURCE *This);
    ULONG (STDMETHODCALLTYPE *Release)(AX_RESOURCE_MAP_SOURCE *This);
    HRESULT (STDMETHODCALLTYPE *GetMap)(AX_RESOURCE_MAP_SOURCE *This, IUnknown **Map);
} AX_RESOURCE_MAP_SOURCE_VTBL;

struct _AX_RESOURCE_MAP_SOURCE
{
    const AX_RESOURCE_MAP_SOURCE_VTBL *lpVtbl;
};

/* Host service told about protocol failures and resource lookups; slots 4 and 5 are never called */
typedef struct _AX_PROTOCOL_LOG AX_PROTOCOL_LOG;

typedef struct _AX_PROTOCOL_LOG_VTBL
{
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(AX_PROTOCOL_LOG *This, REFIID Iid, void **Object);
    ULONG (STDMETHODCALLTYPE *AddRef)(AX_PROTOCOL_LOG *This);
    ULONG (STDMETHODCALLTYPE *Release)(AX_PROTOCOL_LOG *This);
    HRESULT (STDMETHODCALLTYPE *LogResult)(AX_PROTOCOL_LOG *This, LPCWSTR Method, IUri *Uri, HRESULT Result);
    void *Slot4;
    void *Slot5;
    HRESULT (STDMETHODCALLTYPE *BeginLookup)(AX_PROTOCOL_LOG *This);
    HRESULT (STDMETHODCALLTYPE *EndLookup)(AX_PROTOCOL_LOG *This);
} AX_PROTOCOL_LOG_VTBL;

struct _AX_PROTOCOL_LOG
{
    const AX_PROTOCOL_LOG_VTBL *lpVtbl;
};

/* Host service that may serve a file itself, for example as precompiled script */
typedef struct _AX_BYTECODE_FACTORY AX_BYTECODE_FACTORY;

typedef struct _AX_BYTECODE_FACTORY_VTBL
{
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(AX_BYTECODE_FACTORY *This, REFIID Iid, void **Object);
    ULONG (STDMETHODCALLTYPE *AddRef)(AX_BYTECODE_FACTORY *This);
    ULONG (STDMETHODCALLTYPE *Release)(AX_BYTECODE_FACTORY *This);
    HRESULT (STDMETHODCALLTYPE *CreateProtocol)(AX_BYTECODE_FACTORY *This, IUri *Uri, IUri *FileUri, IInternetProtocolSink *Sink,
                                                IInternetBindInfo *BindInfo, IInternetProtocolEx **Protocol, HRESULT *StartResult);
} AX_BYTECODE_FACTORY_VTBL;

struct _AX_BYTECODE_FACTORY
{
    const AX_BYTECODE_FACTORY_VTBL *lpVtbl;
};

/* IInternetBindInfoEx */
typedef struct _AX_BIND_INFO_EX AX_BIND_INFO_EX;

typedef struct _AX_BIND_INFO_EX_VTBL
{
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(AX_BIND_INFO_EX *This, REFIID Iid, void **Object);
    ULONG (STDMETHODCALLTYPE *AddRef)(AX_BIND_INFO_EX *This);
    ULONG (STDMETHODCALLTYPE *Release)(AX_BIND_INFO_EX *This);
    HRESULT (STDMETHODCALLTYPE *GetBindInfo)(AX_BIND_INFO_EX *This, DWORD *BindFlags, BINDINFO *BindInfo);
    HRESULT (STDMETHODCALLTYPE *GetBindString)(AX_BIND_INFO_EX *This, ULONG StringType, LPOLESTR *Strings, ULONG Count, ULONG *Fetched);
    HRESULT (STDMETHODCALLTYPE *GetBindInfoEx)(AX_BIND_INFO_EX *This, DWORD *BindFlags, BINDINFO *BindInfo, DWORD *BindFlags2, DWORD *Reserved);
} AX_BIND_INFO_EX_VTBL;

struct _AX_BIND_INFO_EX
{
    const AX_BIND_INFO_EX_VTBL *lpVtbl;
};

/* BINDF2 bit for an ms-appx URI that already went through the resource map */
#define AX_BINDF2_PRERESOLVED    0x2000

/* Resource map failure that is final, so the package folder is not tried */
#define AX_E_RESOURCE_FINAL      ((HRESULT)0x80073B2A)

/* Signals the file protocol should serve the request after all */
#define AX_E_USE_FILE_PROTOCOL   HRESULT_FROM_WIN32(ERROR_NO_MORE_ITEMS)

/* Shared by all package protocol factories: the main package folder as a file URI */
static LONG AxRootCacheUsers;
static IUri *AxRootFileUri;

static
BOOL
AxHexDigit(
    _In_ WCHAR Char,
    _Out_ BYTE *Value)
{
    if (Char >= L'0' && Char <= L'9')
        *Value = (BYTE)(Char - L'0');
    else if (Char >= L'A' && Char <= L'F')
        *Value = (BYTE)(Char - L'A' + 10);
    else if (Char >= L'a' && Char <= L'f')
        *Value = (BYTE)(Char - L'a' + 10);
    else
        return FALSE;
    return TRUE;
}

/* One %XX escape; Remaining has to leave room for all three characters and more */
static
BOOL
AxReadEscapedOctet(
    _In_reads_(Remaining) LPCWSTR Text,
    _In_ SIZE_T Remaining,
    _Out_ BYTE *Octet)
{
    BYTE High;
    BYTE Low;

    if (Remaining <= 2 || Text[0] != L'%' || !AxHexDigit(Text[1], &High) || !AxHexDigit(Text[2], &Low))
        return FALSE;
    *Octet = (BYTE)((High << 4) | Low);
    return TRUE;
}

/* Decodes the escaped UTF-8 sequence at Text; overlong forms, surrogates and broken sequences are E_INVALIDARG */
static
HRESULT
AxDecodeEscapedCodePoint(
    _In_reads_(Remaining) LPCWSTR Text,
    _In_ SIZE_T Remaining,
    _Out_ SIZE_T *Consumed,
    _Out_ ULONG *CodePoint)
{
    BYTE Octet;
    BYTE Lowest = 0x80;
    BYTE Highest = 0xBF;
    UINT Count;
    UINT Index;

    if (!AxReadEscapedOctet(Text, Remaining, &Octet))
        return E_INVALIDARG;
    if (Octet < 0x80)
    {
        *CodePoint = Octet;
        *Consumed = 3;
        return S_OK;
    }
    if (Octet < 0xC2 || Octet > 0xF4)
        return E_INVALIDARG;

    if (Octet < 0xE0)
    {
        Count = 2;
        *CodePoint = Octet & 0x1F;
    }
    else if (Octet < 0xF0)
    {
        Count = 3;
        *CodePoint = Octet & 0x0F;
        if (Octet == 0xE0)
            Lowest = 0xA0;
        else if (Octet == 0xED)
            Highest = 0x9F;
    }
    else
    {
        Count = 4;
        *CodePoint = Octet & 0x07;
        if (Octet == 0xF0)
            Lowest = 0x90;
        else if (Octet == 0xF4)
            Highest = 0x8F;
    }

    for (Index = 1; Index < Count; Index++)
    {
        if (!AxReadEscapedOctet(Text + Index * 3, Remaining - Index * 3, &Octet) || Octet < Lowest || Octet > Highest)
            return E_INVALIDARG;
        *CodePoint = (*CodePoint << 6) | (Octet & 0x3F);
        Lowest = 0x80;
        Highest = 0xBF;
    }
    *Consumed = Count * 3;
    return S_OK;
}

/* Turns escaped non ASCII characters back into UTF-16; escaped ASCII is left alone */
static
HRESULT
AxDecodePathInPlace(
    _Inout_ LPWSTR Path)
{
    SIZE_T Length = wcslen(Path);
    SIZE_T Read = 0;
    SIZE_T Write = 0;
    SIZE_T Consumed;
    ULONG CodePoint;
    HRESULT Status;

    while (Read < Length)
    {
        if (Path[Read] != L'%')
        {
            Path[Write++] = Path[Read++];
            continue;
        }

        Status = AxDecodeEscapedCodePoint(Path + Read, Length - Read, &Consumed, &CodePoint);
        if (FAILED(Status))
            return Status;
        if (CodePoint < 0x80)
        {
            memmove(Path + Write, Path + Read, Consumed * sizeof(WCHAR));
            Write += Consumed;
        }
        else if (CodePoint < 0x10000)
        {
            Path[Write++] = (WCHAR)CodePoint;
        }
        else
        {
            CodePoint -= 0x10000;
            Path[Write++] = (WCHAR)(0xD800 + (CodePoint >> 10));
            Path[Write++] = (WCHAR)(0xDC00 + (CodePoint & 0x3FF));
        }
        Read += Consumed;
    }
    Path[Write] = UNICODE_NULL;
    return S_OK;
}

/* ms-appx or ms-appx-web with an authority, a path and no user, password or port */
static
HRESULT
AxValidatePackageUri(
    _In_ IUri *Uri)
{
    const DWORD Checked = AX_HAS_ABSOLUTE_URI | AX_HAS_HOST | AX_HAS_PASSWORD | AX_HAS_PATH | AX_HAS_USER_NAME | AX_HAS_PORT;
    const DWORD Wanted = AX_HAS_ABSOLUTE_URI | AX_HAS_HOST | AX_HAS_PATH;
    BSTR Scheme = NULL;
    DWORD Properties = 0;
    HRESULT Status;

    Status = IUri_GetSchemeName(Uri, &Scheme);
    if (Status == S_OK)
    {
        Status = E_INVALIDARG;
        if (AxIsPackageSchemeName(Scheme))
        {
            Status = IUri_GetProperties(Uri, &Properties);
            if (SUCCEEDED(Status))
                Status = ((Properties & Checked) == Wanted) ? S_OK : E_INVALIDARG;
        }
    }
    else if (SUCCEEDED(Status))
    {
        Status = E_INVALIDARG;
    }
    SysFreeString(Scheme);
    return Status;
}

/* ms-resource://<host>/Files<path> with the path, or path and query, of the package URI */
static
HRESULT
AxFormatResourceUri(
    _In_ IUri *Uri,
    _In_ LPCWSTR Host,
    _In_ BOOL WithQuery,
    _Out_writes_(AX_RESOURCE_URI_CHARS) LPWSTR Buffer)
{
    static const WCHAR Prefix[] = L"ms-resource://";
    static const WCHAR Folder[] = L"/Files";
    BSTR Tail = NULL;
    SIZE_T HostLength;
    SIZE_T TailLength;
    HRESULT Status;

    Status = WithQuery ? IUri_GetPathAndQuery(Uri, &Tail) : IUri_GetPath(Uri, &Tail);
    if (Status != S_OK)
    {
        SysFreeString(Tail);
        return E_INVALIDARG;
    }

    HostLength = wcslen(Host);
    TailLength = SysStringLen(Tail);
    if (ARRAY_SIZE(Prefix) - 1 + HostLength + ARRAY_SIZE(Folder) - 1 + TailLength >= AX_RESOURCE_URI_CHARS)
    {
        Status = HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
    }
    else
    {
        wcscpy(Buffer, Prefix);
        wcscat(Buffer, Host);
        wcscat(Buffer, Folder);
        wcscat(Buffer, AxText(Tail));
    }
    SysFreeString(Tail);
    return Status;
}

/* The file path of a resource candidate as a file URI */
static
HRESULT
AxFileUriFromCandidate(
    _In_ IUnknown *Candidate,
    _Outptr_ IUri **FileUri)
{
    AX_RESOURCE_CANDIDATE *Resource = NULL;
    LPWSTR Path = NULL;
    HRESULT Status;

    Status = IUnknown_QueryInterface(Candidate, &IID_AxResourceCandidate, (void **)&Resource);
    if (SUCCEEDED(Status))
    {
        Status = Resource->lpVtbl->GetFilePath(Resource, &Path);
        if (SUCCEEDED(Status))
        {
            Status = CreateUri(Path, AX_URI_FILE, 0, FileUri);
            CoTaskMemFree(Path);
        }
        Resource->lpVtbl->Release(Resource);
    }
    return Status;
}

/* Asks the resource map which file best fits the URI for the current language, scale and so on */
static
HRESULT
AxResolveThroughMap(
    _In_ IUri *Uri,
    _In_ IUnknown *Map,
    _In_ LPCWSTR Host,
    _In_ BOOL WithQuery,
    _Outptr_ IUri **FileUri,
    _Outptr_ IUnknown **Candidate)
{
    AX_RESOURCE_MAP *ResourceMap = (AX_RESOURCE_MAP *)Map;
    WCHAR ResourceUri[AX_RESOURCE_URI_CHARS];
    IUnknown *Found = NULL;
    HRESULT Status;

    Status = AxFormatResourceUri(Uri, Host, WithQuery, ResourceUri);
    if (FAILED(Status))
        return Status;

    Status = ResourceMap->lpVtbl->GetCandidate(ResourceMap, ResourceUri, &Found);
    if (SUCCEEDED(Status))
        Status = AxFileUriFromCandidate(Found, FileUri);
    if (SUCCEEDED(Status))
    {
        AxRequire(*FileUri != NULL && Found != NULL);
        *Candidate = Found;
    }
    else if (Found)
    {
        IUnknown_Release(Found);
    }
    return Status;
}

/* Case insensitive match of a URI host against the package names */
static
HRESULT
AxFindPackageByName(
    _In_ LPCWSTR Name,
    _In_reads_(Count) const PACKAGE_INFO *Packages,
    _In_ UINT32 Count,
    _Out_ const PACKAGE_INFO **Package)
{
    UINT32 Index;

    for (Index = 0; Index < Count; Index++)
    {
        if (!_wcsicmp(Name, Packages[Index].packageId.name))
        {
            *Package = &Packages[Index];
            return S_OK;
        }
    }
    return E_INVALIDARG;
}

/* The package folder as a file URI; the main package's one is shared while a factory lives */
static
HRESULT
AxPackageFolderUri(
    _In_ const PACKAGE_INFO *Package,
    _In_ BOOL MainPackage,
    _Outptr_ IUri **FolderUri)
{
    SIZE_T Length;
    LPWSTR Folder;
    IUri *Cached;
    BOOL Equal = FALSE;
    HRESULT Status;

    *FolderUri = NULL;
    if (MainPackage && AxRootCacheUsers > 0)
    {
        Cached = AxRootFileUri;
        if (Cached)
        {
            IUri_AddRef(Cached);
            *FolderUri = Cached;
            return S_OK;
        }
    }

    Length = Package->path ? wcslen(Package->path) : 0;
    Folder = malloc((Length + 2) * sizeof(WCHAR));
    if (!Folder)
        return E_OUTOFMEMORY;
    if (Length)
        memcpy(Folder, Package->path, Length * sizeof(WCHAR));
    Folder[Length] = L'\\';
    Folder[Length + 1] = UNICODE_NULL;
    Status = CreateUri(Folder, AX_URI_FILE, 0, FolderUri);
    free(Folder);
    if (FAILED(Status) || !MainPackage || AxRootCacheUsers <= 0)
        return Status;

    /* The first writer wins; a later one has to agree with it */
    Cached = InterlockedCompareExchangePointer((PVOID *)&AxRootFileUri, *FolderUri, NULL);
    if (!Cached)
    {
        IUri_AddRef(*FolderUri);
    }
    else
    {
        AxRequire(SUCCEEDED(IUri_IsEqual(Cached, *FolderUri, &Equal)) && Equal);
    }
    return S_OK;
}

/* Appends a relative path to a folder URI, by hand when that is safe and through urlmon otherwise */
static
HRESULT
AxCombineFileUri(
    _In_ IUri *FolderUri,
    _In_ LPCWSTR Relative,
    _Outptr_ IUri **FileUri)
{
    WCHAR Joined[AX_FILE_URL_CHARS];
    BSTR Absolute = NULL;
    DWORD Properties = 0;
    SIZE_T AbsoluteLength;
    SIZE_T RelativeLength;
    HRESULT Status;

    *FileUri = NULL;
    if (IUri_GetAbsoluteUri(FolderUri, &Absolute) != S_OK)
    {
        Status = E_UNEXPECTED;
    }
    else
    {
        Status = IUri_GetProperties(FolderUri, &Properties);
        AbsoluteLength = SysStringLen(Absolute);
        RelativeLength = wcslen(Relative);
        if (SUCCEEDED(Status) &&
            AbsoluteLength && Absolute[AbsoluteLength - 1] == L'/' &&
            (Properties & (AX_HAS_FRAGMENT | AX_HAS_PATH | AX_HAS_QUERY)) == AX_HAS_PATH &&
            AbsoluteLength + RelativeLength <= AX_FILE_URL_CHARS)
        {
            if (AbsoluteLength + RelativeLength == AX_FILE_URL_CHARS)
            {
                Status = HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
            }
            else
            {
                memcpy(Joined, Absolute, AbsoluteLength * sizeof(WCHAR));
                memcpy(Joined + AbsoluteLength, Relative, (RelativeLength + 1) * sizeof(WCHAR));
                Status = CreateUri(Joined, AX_URI_PLAIN, 0, FileUri);
            }
        }
    }

    if (!*FileUri && SUCCEEDED(Status))
        Status = CoInternetCombineUrlEx(FolderUri, Relative, 0, FileUri, 0);
    SysFreeString(Absolute);
    return Status;
}

/* Maps the URI path straight onto the folder of the package its host names */
static
HRESULT
AxResolveInPackageFolder(
    _In_ IUri *Uri,
    _In_opt_ BSTR Host,
    _In_reads_(Count) const PACKAGE_INFO *Packages,
    _In_ UINT32 Count,
    _Outptr_ IUri **FileUri)
{
    const PACKAGE_INFO *Package = &Packages[0];
    IUri *FolderUri = NULL;
    BSTR Path = NULL;
    LPWSTR Relative;
    SIZE_T Length;
    HRESULT Status;

    *FileUri = NULL;
    if (SysStringLen(Host))
    {
        Status = AxFindPackageByName(Host, Packages, Count, &Package);
        if (FAILED(Status))
            return Status;
    }

    Status = IUri_GetPath(Uri, &Path);
    if (Status != S_OK)
    {
        SysFreeString(Path);
        return FAILED(Status) ? Status : E_INVALIDARG;
    }
    Status = AxDecodePathInPlace(Path);
    if (FAILED(Status))
    {
        SysFreeString(Path);
        return Status;
    }

    Length = wcslen(Path);
    Relative = malloc((Length + 2) * sizeof(WCHAR));
    if (!Relative)
    {
        SysFreeString(Path);
        return E_OUTOFMEMORY;
    }
    Relative[0] = L'.';
    memcpy(Relative + 1, Path, (Length + 1) * sizeof(WCHAR));
    SysFreeString(Path);

    Status = AxPackageFolderUri(Package, Package == &Packages[0], &FolderUri);
    if (SUCCEEDED(Status))
    {
        AxRequire(FolderUri != NULL);
        Status = AxCombineFileUri(FolderUri, Relative, FileUri);
        IUri_Release(FolderUri);
    }
    free(Relative);
    return Status;
}

/* TRUE when Path is Folder or lies below it, compared without case after canonicalization */
static
BOOL
AxIsPathInFolder(
    _In_ LPCWSTR Folder,
    _In_ LPCWSTR Path)
{
    WCHAR CanonicalFolder[MAX_PATH] = { 0 };
    WCHAR CanonicalPath[MAX_PATH] = { 0 };
    INT Found;

    AxRequire(SUCCEEDED(PathCchCanonicalize(CanonicalFolder, ARRAY_SIZE(CanonicalFolder), Folder)));
    AxRequire(SUCCEEDED(PathCchCanonicalize(CanonicalPath, ARRAY_SIZE(CanonicalPath), Path)));
    AxRequire(SUCCEEDED(PathCchRemoveBackslash(CanonicalFolder, ARRAY_SIZE(CanonicalFolder))));
    AxRequire(SUCCEEDED(PathCchRemoveBackslash(CanonicalPath, ARRAY_SIZE(CanonicalPath))));

    Found = FindStringOrdinal(FIND_STARTSWITH, CanonicalPath, -1, CanonicalFolder, -1, TRUE);
    if (Found == 0)
        return TRUE;
    AxRequire(Found == -1 && GetLastError() == ERROR_SUCCESS);
    return FALSE;
}

/* A resolved file has to stay inside one of the package folders */
static
HRESULT
AxCheckDestination(
    _In_reads_(Count) const PACKAGE_INFO *Packages,
    _In_ UINT32 Count,
    _In_ IUri *FileUri)
{
    WCHAR Path[MAX_PATH] = { 0 };
    DWORD PathLength = ARRAY_SIZE(Path);
    BSTR Url = NULL;
    UINT32 Index;
    HRESULT Status;

    Status = IUri_GetAbsoluteUri(FileUri, &Url);
    if (Status == S_FALSE)
        Status = E_UNEXPECTED;
    if (SUCCEEDED(Status))
    {
        Status = PathCreateFromUrlW(Url, Path, &PathLength, 0);
        if (SUCCEEDED(Status))
        {
            for (Index = 0; Index < Count; Index++)
            {
                if (AxIsPathInFolder(Packages[Index].path, Path))
                    break;
            }
            if (Index == Count)
                Status = INET_E_SECURITY_PROBLEM;
        }
    }
    SysFreeString(Url);
    return Status;
}

typedef HRESULT (*AX_FILE_RESOLVER)(IUri *Uri, IUnknown *Map, const PACKAGE_INFO *Packages, UINT32 Count, IUri **FileUri, IUnknown **Candidate);

/* Resource map first; the package folder when there is no map or the map has nothing final to say */
static
HRESULT
AxResolveAppxUri(
    _In_ IUri *Uri,
    _In_opt_ IUnknown *Map,
    _In_reads_(Count) const PACKAGE_INFO *Packages,
    _In_ UINT32 Count,
    _Outptr_ IUri **FileUri,
    _Outptr_result_maybenull_ IUnknown **Candidate)
{
    BSTR Host = NULL;
    HRESULT Status;

    *FileUri = NULL;
    *Candidate = NULL;
    Status = AxValidatePackageUri(Uri);
    if (FAILED(Status))
        return Status;
    Status = IUri_GetHost(Uri, &Host);
    if (FAILED(Status))
    {
        SysFreeString(Host);
        return Status;
    }

    if (Map)
    {
        Status = AxResolveThroughMap(Uri, Map, SysStringLen(Host) ? Host : Packages[0].packageId.name, FALSE, FileUri, Candidate);
        if (SUCCEEDED(Status) || Status == AX_E_RESOURCE_FINAL)
        {
            SysFreeString(Host);
            return Status;
        }
        if (*FileUri)
        {
            IUri_Release(*FileUri);
            *FileUri = NULL;
        }
    }

    Status = AxResolveInPackageFolder(Uri, Host, Packages, Count, FileUri);
    if (SUCCEEDED(Status))
        Status = AxCheckDestination(Packages, Count, *FileUri);
    if (FAILED(Status) && *FileUri)
    {
        IUri_Release(*FileUri);
        *FileUri = NULL;
    }
    SysFreeString(Host);
    return Status;
}

/* A pre-resolved URI is looked up in the resource map with its query; there is no folder fallback */
static
HRESULT
AxResolvePreResolvedUri(
    _In_ IUri *Uri,
    _In_opt_ IUnknown *Map,
    _In_reads_(Count) const PACKAGE_INFO *Packages,
    _In_ UINT32 Count,
    _Outptr_ IUri **FileUri,
    _Outptr_result_maybenull_ IUnknown **Candidate)
{
    BSTR Host = NULL;
    HRESULT Status;

    UNREFERENCED_PARAMETER(Packages);
    UNREFERENCED_PARAMETER(Count);

    *FileUri = NULL;
    *Candidate = NULL;
    if (!Map)
        return E_INVALIDARG;
    Status = AxValidatePackageUri(Uri);
    if (FAILED(Status))
        return Status;

    Status = IUri_GetHost(Uri, &Host);
    if (SUCCEEDED(Status))
    {
        if (!SysStringLen(Host))
            Status = E_INVALIDARG;
        else
            Status = AxResolveThroughMap(Uri, Map, Host, TRUE, FileUri, Candidate);
    }
    SysFreeString(Host);
    return Status;
}

/* Gets the resource map, from the helper or the host, and lets the resolver turn the URI into a file URI */
static
HRESULT
AxConvertToFileUri(
    _In_ PAX_URL_HELPER Helper,
    _In_ AX_FILE_RESOLVER Resolver,
    _In_ IUri *Uri,
    _Outptr_ IUri **FileUri,
    _Outptr_result_maybenull_ IUnknown **Candidate)
{
    AX_PROTOCOL_LOG *Log = NULL;
    AX_RESOURCE_MAP_SOURCE *Source = NULL;
    IUnknown *SourceMap = NULL;
    IUnknown *Map = NULL;
    HRESULT Status = S_OK;

    *FileUri = NULL;
    *Candidate = NULL;
    if (Helper->Services)
    {
        Status = IServiceProvider_QueryService(Helper->Services, &SID_AxProtocolLog, &IID_AxProtocolLog, (void **)&Log);
        if (FAILED(Status) && Status != E_NOINTERFACE)
            return Status;
        if (Log)
            Log->lpVtbl->BeginLookup(Log);
    }

    if (Helper->ResourceMap || !Helper->Services)
    {
        Map = Helper->ResourceMap;
        if (Map)
            IUnknown_AddRef(Map);
    }
    else
    {
        Status = IServiceProvider_QueryService(Helper->Services, &SID_AxResourceMapSource, &IID_AxResourceMapSource, (void **)&Source);
        if (FAILED(Status) && Status != E_NOINTERFACE)
        {
            if (Log)
                Log->lpVtbl->Release(Log);
            return Status;
        }
        if (Source)
        {
            Status = Source->lpVtbl->GetMap(Source, &SourceMap);
            if (SUCCEEDED(Status))
                Status = IUnknown_QueryInterface(SourceMap, &IID_AxResourceMap2, (void **)&Map);
            if (SourceMap)
                IUnknown_Release(SourceMap);
            Source->lpVtbl->Release(Source);
        }
    }

    if (SUCCEEDED(Status) || Status == E_NOINTERFACE)
    {
        Status = Resolver(Uri, Map, Helper->Packages, Helper->Count, FileUri, Candidate);
        if (SUCCEEDED(Status))
            AxRequire(*FileUri != NULL);
    }

    if (Log)
    {
        Log->lpVtbl->EndLookup(Log);
        Log->lpVtbl->Release(Log);
    }
    if (Map)
        IUnknown_Release(Map);
    return Status;
}

/* Wine's bind info objects have no IInternetBindInfoEx; that counts as not pre-resolved */
static
HRESULT
AxIsPreResolved(
    _In_ IInternetBindInfo *BindInfo,
    _Out_ BOOL *PreResolved)
{
    AX_BIND_INFO_EX *BindInfoEx = NULL;
    BINDINFO Info;
    DWORD BindFlags = 0;
    DWORD BindFlags2 = 0;
    DWORD Reserved = 0;
    HRESULT Status;

    *PreResolved = FALSE;
    Status = IInternetBindInfo_QueryInterface(BindInfo, &IID_AxBindInfoEx, (void **)&BindInfoEx);
    if (Status == E_NOINTERFACE)
        return S_OK;
    if (FAILED(Status))
        return Status;

    memset(&Info, 0, sizeof(Info));
    Info.cbSize = sizeof(Info);
    Status = BindInfoEx->lpVtbl->GetBindInfoEx(BindInfoEx, &BindFlags, &Info, &BindFlags2, &Reserved);
    if (SUCCEEDED(Status))
    {
        *PreResolved = !!(BindFlags2 & AX_BINDF2_PRERESOLVED);
        ReleaseBindInfo(&Info);
    }
    BindInfoEx->lpVtbl->Release(BindInfoEx);
    return Status;
}

/* Creates urlmon's file protocol and starts it on the file URI; the start result is kept apart */
static
HRESULT
AxStartFileProtocol(
    _In_ IUri *FileUri,
    _In_ IInternetProtocolSink *Sink,
    _In_ IInternetBindInfo *BindInfo,
    _In_ DWORD Flags,
    _In_opt_ HANDLE *Reserved,
    _Outptr_ IInternetProtocolEx **Protocol,
    _Out_ HRESULT *StartResult)
{
    IUnknown *Unknown = NULL;
    HRESULT Status;

    Status = FileProtocol_Construct(NULL, (void **)&Unknown);
    if (SUCCEEDED(Status))
    {
        Status = IUnknown_QueryInterface(Unknown, &IID_IInternetProtocolEx, (void **)Protocol);
        IUnknown_Release(Unknown);
    }
    if (SUCCEEDED(Status))
        *StartResult = IInternetProtocolEx_StartEx(*Protocol, FileUri, Sink, BindInfo, Flags, Reserved);
    return Status;
}

/* Finds the file behind the URI and starts the protocol that serves it */
static
HRESULT
AxStartDestination(
    _In_ PAX_URL_HELPER Helper,
    _In_ IUri *Uri,
    _In_ IInternetProtocolSink *Sink,
    _In_ IInternetBindInfo *BindInfo,
    _In_ DWORD Flags,
    _In_opt_ HANDLE *Reserved,
    _Outptr_ IInternetProtocolEx **Protocol,
    _Out_ HRESULT *StartResult)
{
    AX_BYTECODE_FACTORY *ByteCode = NULL;
    IUri *FileUri = NULL;
    IUnknown *Candidate = NULL;
    BOOL PreResolved = FALSE;
    HRESULT Status;

    if (Helper->Services)
    {
        Status = IServiceProvider_QueryService(Helper->Services, &SID_AxByteCodeFactory, &IID_AxByteCodeFactory, (void **)&ByteCode);
        if (FAILED(Status) && Status != E_NOINTERFACE)
            return Status;
    }

    Status = AxIsPreResolved(BindInfo, &PreResolved);
    if (SUCCEEDED(Status))
    {
        if (PreResolved)
        {
            Status = AxConvertToFileUri(Helper, AxResolvePreResolvedUri, Uri, &FileUri, &Candidate);
            if (SUCCEEDED(Status))
            {
                AxRequire(Candidate != NULL);
                Status = AX_E_USE_FILE_PROTOCOL;
            }
        }
        else
        {
            Status = AxConvertToFileUri(Helper, AxResolveAppxUri, Uri, &FileUri, &Candidate);
            if (SUCCEEDED(Status) && ByteCode)
                Status = ByteCode->lpVtbl->CreateProtocol(ByteCode, Uri, FileUri, Sink, BindInfo, Protocol, StartResult);
        }

        if (FileUri && (!ByteCode || Status == AX_E_USE_FILE_PROTOCOL))
            Status = AxStartFileProtocol(FileUri, Sink, BindInfo, Flags, Reserved, Protocol, StartResult);
    }

    if (Candidate)
        IUnknown_Release(Candidate);
    if (FileUri)
        IUri_Release(FileUri);
    if (ByteCode)
        ByteCode->lpVtbl->Release(ByteCode);
    return Status;
}

/* Sink between the destination protocol and the caller; it fakes the HTTP responses web content expects */
typedef struct _AX_PROTOCOL_SINK
{
    IInternetProtocolSink Iface;
    LONG References;
    IInternetProtocolSink *Inner;
    BSTR MimeType;
    BOOL Responded;
} AX_PROTOCOL_SINK, *PAX_PROTOCOL_SINK;

static
PAX_PROTOCOL_SINK
AxSinkFromIface(
    _In_ IInternetProtocolSink *Iface)
{
    return CONTAINING_RECORD(Iface, AX_PROTOCOL_SINK, Iface);
}

static
HRESULT
STDMETHODCALLTYPE
AxSinkQueryInterface(
    _In_ IInternetProtocolSink *This,
    _In_ REFIID Iid,
    _Outptr_ void **Object)
{
    if (!Object)
        return E_INVALIDARG;
    *Object = NULL;
    AxRequire(IsEqualIID(Iid, &IID_IUnknown) || IsEqualIID(Iid, &IID_IInternetProtocolSink));
    *Object = This;
    IInternetProtocolSink_AddRef(This);
    return S_OK;
}

static
ULONG
STDMETHODCALLTYPE
AxSinkAddRef(
    _In_ IInternetProtocolSink *This)
{
    return InterlockedIncrement(&AxSinkFromIface(This)->References);
}

static
ULONG
STDMETHODCALLTYPE
AxSinkRelease(
    _In_ IInternetProtocolSink *This)
{
    PAX_PROTOCOL_SINK Sink = AxSinkFromIface(This);
    LONG Remaining = InterlockedDecrement(&Sink->References);

    if (Remaining)
        return Remaining;
    if (Sink->Inner)
        IInternetProtocolSink_Release(Sink->Inner);
    SysFreeString(Sink->MimeType);
    free(Sink);
    URLMON_UnlockModule();
    return 0;
}

static
HRESULT
STDMETHODCALLTYPE
AxSinkSwitch(
    _In_ IInternetProtocolSink *This,
    _In_ PROTOCOLDATA *Data)
{
    PAX_PROTOCOL_SINK Sink = AxSinkFromIface(This);

    return IInternetProtocolSink_Switch(Sink->Inner, Data);
}

/* The verified MIME type is kept for the response headers */
static
HRESULT
STDMETHODCALLTYPE
AxSinkReportProgress(
    _In_ IInternetProtocolSink *This,
    _In_ ULONG StatusCode,
    _In_opt_ LPCWSTR StatusText)
{
    PAX_PROTOCOL_SINK Sink = AxSinkFromIface(This);
    BSTR Copy;

    if (StatusCode == BINDSTATUS_VERIFIEDMIMETYPEAVAILABLE)
    {
        Copy = SysAllocString(StatusText);
        if (!Copy)
            return E_OUTOFMEMORY;
        SysFreeString(Sink->MimeType);
        Sink->MimeType = Copy;
    }
    return IInternetProtocolSink_ReportProgress(Sink->Inner, StatusCode, StatusText);
}

/* Hands an HTTP status line and headers to the caller's IHttpNegotiate */
static
HRESULT
AxSinkRespond(
    _In_ PAX_PROTOCOL_SINK Sink,
    _In_ DWORD Code,
    _In_ LPCWSTR Headers)
{
    IServiceProvider *Provider = NULL;
    IHttpNegotiate *Negotiate = NULL;
    LPWSTR Extra = NULL;
    HRESULT Status;

    Status = IInternetProtocolSink_QueryInterface(Sink->Inner, &IID_IServiceProvider, (void **)&Provider);
    if (SUCCEEDED(Status))
    {
        Status = IServiceProvider_QueryService(Provider, &IID_IHttpNegotiate, &IID_IHttpNegotiate, (void **)&Negotiate);
        if (SUCCEEDED(Status))
        {
            Status = IHttpNegotiate_OnResponse(Negotiate, Code, Headers, NULL, &Extra);
            CoTaskMemFree(Extra);
            IHttpNegotiate_Release(Negotiate);
        }
        IServiceProvider_Release(Provider);
    }
    return Status;
}

/* The first data report is preceded by a 200 response carrying the MIME type and length */
static
HRESULT
STDMETHODCALLTYPE
AxSinkReportData(
    _In_ IInternetProtocolSink *This,
    _In_ DWORD Flags,
    _In_ ULONG Progress,
    _In_ ULONG ProgressMax)
{
    PAX_PROTOCOL_SINK Sink = AxSinkFromIface(This);
    WCHAR Headers[339];
    INT Length;
    HRESULT Status;

    if (!Sink->Responded)
    {
        if (Sink->MimeType)
        {
            Length = _snwprintf(Headers, ARRAY_SIZE(Headers), L"HTTP/1.1 200 OK\r\nContent-Type: %s\r\nContent-Length: %d\r\n\r\n",
                                Sink->MimeType, ProgressMax);
        }
        else
        {
            Length = _snwprintf(Headers, ARRAY_SIZE(Headers), L"HTTP/1.1 200 OK\r\nContent-Length: %d\r\n\r\n", ProgressMax);
        }
        if (Length < 0 || Length >= (INT)ARRAY_SIZE(Headers))
            return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);

        Sink->Responded = TRUE;
        Status = AxSinkRespond(Sink, 200, Headers);
        if (FAILED(Status))
            return Status;
    }
    return IInternetProtocolSink_ReportData(Sink->Inner, Flags, Progress, ProgressMax);
}

/* Failures become HTTP error responses; the caller then always sees a successful result */
static
HRESULT
STDMETHODCALLTYPE
AxSinkReportResult(
    _In_ IInternetProtocolSink *This,
    _In_ HRESULT Result,
    _In_ DWORD Error,
    _In_opt_ LPCWSTR ResultText)
{
    PAX_PROTOCOL_SINK Sink = AxSinkFromIface(This);
    HRESULT Status;

    if (FAILED(Result))
    {
        if (Result == INET_E_INVALID_REQUEST)
            Status = AxSinkRespond(Sink, 405, L"HTTP/1.1 405 Method not allowed\r\n\r\n");
        else
            Status = AxSinkRespond(Sink, 500, L"HTTP/1.1 500 Error\r\n\r\n");
        if (FAILED(Status))
            return Status;
    }
    return IInternetProtocolSink_ReportResult(Sink->Inner, S_OK, Error, ResultText);
}

static const IInternetProtocolSinkVtbl AxProtocolSinkVtbl =
{
    AxSinkQueryInterface,
    AxSinkAddRef,
    AxSinkRelease,
    AxSinkSwitch,
    AxSinkReportProgress,
    AxSinkReportData,
    AxSinkReportResult
};

static
HRESULT
AxCreateProtocolSink(
    _In_ IInternetProtocolSink *Inner,
    _Outptr_ IInternetProtocolSink **Sink)
{
    PAX_PROTOCOL_SINK Created;

    *Sink = NULL;
    Created = calloc(1, sizeof(*Created));
    if (!Created)
        return E_OUTOFMEMORY;
    Created->Iface.lpVtbl = &AxProtocolSinkVtbl;
    Created->References = 1;
    Created->Inner = Inner;
    if (Inner)
        IInternetProtocolSink_AddRef(Inner);
    URLMON_LockModule();
    *Sink = &Created->Iface;
    return S_OK;
}

/* The protocol object the package protocol factory hands out */
typedef struct _AX_WRAPPER_PROTOCOL
{
    IInternetProtocolEx Iface;
    LONG References;
    PAX_URL_HELPER Helper;
    IInternetProtocolEx *Destination;
    IUri *Uri;
    IServiceProvider *Services;
} AX_WRAPPER_PROTOCOL, *PAX_WRAPPER_PROTOCOL;

static
PAX_WRAPPER_PROTOCOL
AxWrapperFromIface(
    _In_ IInternetProtocolEx *Iface)
{
    return CONTAINING_RECORD(Iface, AX_WRAPPER_PROTOCOL, Iface);
}

/* Failures are reported to the host's log service when there is one */
static
VOID
AxWrapperLog(
    _In_ PAX_WRAPPER_PROTOCOL Wrapper,
    _In_ LPCWSTR Method,
    _In_ HRESULT Result)
{
    AX_PROTOCOL_LOG *Log = NULL;

    if (SUCCEEDED(Result) || !Wrapper->Services)
        return;
    if (SUCCEEDED(IServiceProvider_QueryService(Wrapper->Services, &SID_AxProtocolLog, &IID_AxProtocolLog, (void **)&Log)))
        Log->lpVtbl->LogResult(Log, Method, Wrapper->Uri, Result);
    if (Log)
        Log->lpVtbl->Release(Log);
}

/* The destination protocol; calls that need one fail fast without it */
static
IInternetProtocolEx *
AxWrapperDestination(
    _In_ PAX_WRAPPER_PROTOCOL Wrapper)
{
    AxRequire(Wrapper->Destination != NULL && Wrapper->Helper != NULL);
    return Wrapper->Destination;
}

static
HRESULT
STDMETHODCALLTYPE
AxWpQueryInterface(
    _In_ IInternetProtocolEx *This,
    _In_ REFIID Iid,
    _Outptr_ void **Object)
{
    if (!IsEqualIID(Iid, &IID_IUnknown) && !IsEqualIID(Iid, &IID_IInternetProtocolRoot) && !IsEqualIID(Iid, &IID_IInternetProtocol) &&
        !IsEqualIID(Iid, &IID_IInternetProtocolEx))
    {
        *Object = NULL;
        return E_NOINTERFACE;
    }
    *Object = This;
    InterlockedIncrement(&AxWrapperFromIface(This)->References);
    return S_OK;
}

static
ULONG
STDMETHODCALLTYPE
AxWpAddRef(
    _In_ IInternetProtocolEx *This)
{
    return InterlockedIncrement(&AxWrapperFromIface(This)->References);
}

static
ULONG
STDMETHODCALLTYPE
AxWpRelease(
    _In_ IInternetProtocolEx *This)
{
    PAX_WRAPPER_PROTOCOL Wrapper = AxWrapperFromIface(This);
    LONG Remaining = InterlockedDecrement(&Wrapper->References);

    if (Remaining)
        return Remaining;
    if (Wrapper->Destination)
        IInternetProtocolEx_Release(Wrapper->Destination);
    if (Wrapper->Uri)
        IUri_Release(Wrapper->Uri);
    if (Wrapper->Services)
        IServiceProvider_Release(Wrapper->Services);
    if (Wrapper->Helper)
        AxUrlRelease(Wrapper->Helper);
    free(Wrapper);
    URLMON_UnlockModule();
    return 0;
}

static
HRESULT
STDMETHODCALLTYPE
AxWpStart(
    _In_ IInternetProtocolEx *This,
    _In_ LPCWSTR Url,
    _In_ IInternetProtocolSink *Sink,
    _In_ IInternetBindInfo *BindInfo,
    _In_ DWORD Flags,
    _In_ HANDLE_PTR Reserved)
{
    IUri *Uri = NULL;
    HRESULT Status;

    AxRequire(AxWrapperFromIface(This)->Helper != NULL);
    Status = CreateUri(Url, AX_URI_PLAIN, 0, &Uri);
    if (SUCCEEDED(Status))
    {
        Status = IInternetProtocolEx_StartEx(This, Uri, Sink, BindInfo, Flags, (HANDLE *)Reserved);
        IUri_Release(Uri);
    }
    return Status;
}

static
HRESULT
STDMETHODCALLTYPE
AxWpContinue(
    _In_ IInternetProtocolEx *This,
    _In_ PROTOCOLDATA *Data)
{
    PAX_WRAPPER_PROTOCOL Wrapper = AxWrapperFromIface(This);
    HRESULT Status;

    Status = IInternetProtocolEx_Continue(AxWrapperDestination(Wrapper), Data);
    AxWrapperLog(Wrapper, L"Continue", Status);
    return Status;
}

static
HRESULT
STDMETHODCALLTYPE
AxWpAbort(
    _In_ IInternetProtocolEx *This,
    _In_ HRESULT Reason,
    _In_ DWORD Options)
{
    PAX_WRAPPER_PROTOCOL Wrapper = AxWrapperFromIface(This);
    HRESULT Status = S_OK;

    AxRequire(Wrapper->Helper != NULL);
    if (Wrapper->Destination)
        Status = IInternetProtocolEx_Abort(Wrapper->Destination, Reason, Options);
    AxWrapperLog(Wrapper, L"Abort", Status);
    return Status;
}

static
HRESULT
STDMETHODCALLTYPE
AxWpTerminate(
    _In_ IInternetProtocolEx *This,
    _In_ DWORD Options)
{
    PAX_WRAPPER_PROTOCOL Wrapper = AxWrapperFromIface(This);
    HRESULT Status = S_OK;

    AxRequire(Wrapper->Helper != NULL);
    if (Wrapper->Destination)
        Status = IInternetProtocolEx_Terminate(Wrapper->Destination, Options);
    AxWrapperLog(Wrapper, L"Terminate", Status);
    return Status;
}

static
HRESULT
STDMETHODCALLTYPE
AxWpSuspend(
    _In_ IInternetProtocolEx *This)
{
    PAX_WRAPPER_PROTOCOL Wrapper = AxWrapperFromIface(This);
    HRESULT Status;

    Status = IInternetProtocolEx_Suspend(AxWrapperDestination(Wrapper));
    AxWrapperLog(Wrapper, L"Suspend", Status);
    return Status;
}

static
HRESULT
STDMETHODCALLTYPE
AxWpResume(
    _In_ IInternetProtocolEx *This)
{
    PAX_WRAPPER_PROTOCOL Wrapper = AxWrapperFromIface(This);
    HRESULT Status;

    Status = IInternetProtocolEx_Resume(AxWrapperDestination(Wrapper));
    AxWrapperLog(Wrapper, L"Resume", Status);
    return Status;
}

/* S_FALSE with data still counts as a plain success */
static
HRESULT
STDMETHODCALLTYPE
AxWpRead(
    _In_ IInternetProtocolEx *This,
    _Out_writes_bytes_to_(Size, *Read) void *Buffer,
    _In_ ULONG Size,
    _Out_ ULONG *Read)
{
    PAX_WRAPPER_PROTOCOL Wrapper = AxWrapperFromIface(This);
    HRESULT Status;

    Status = IInternetProtocolEx_Read(AxWrapperDestination(Wrapper), Buffer, Size, Read);
    if (Status == S_FALSE && *Read)
        Status = S_OK;
    AxWrapperLog(Wrapper, L"Read", Status);
    return Status;
}

static
HRESULT
STDMETHODCALLTYPE
AxWpSeek(
    _In_ IInternetProtocolEx *This,
    _In_ LARGE_INTEGER Move,
    _In_ DWORD Origin,
    _Out_opt_ ULARGE_INTEGER *NewPosition)
{
    PAX_WRAPPER_PROTOCOL Wrapper = AxWrapperFromIface(This);
    HRESULT Status;

    Status = IInternetProtocolEx_Seek(AxWrapperDestination(Wrapper), Move, Origin, NewPosition);
    AxWrapperLog(Wrapper, L"Seek", Status);
    return Status;
}

static
HRESULT
STDMETHODCALLTYPE
AxWpLockRequest(
    _In_ IInternetProtocolEx *This,
    _In_ DWORD Options)
{
    PAX_WRAPPER_PROTOCOL Wrapper = AxWrapperFromIface(This);
    HRESULT Status;

    Status = IInternetProtocolEx_LockRequest(AxWrapperDestination(Wrapper), Options);
    AxWrapperLog(Wrapper, L"LockRequest", Status);
    return Status;
}

static
HRESULT
STDMETHODCALLTYPE
AxWpUnlockRequest(
    _In_ IInternetProtocolEx *This)
{
    PAX_WRAPPER_PROTOCOL Wrapper = AxWrapperFromIface(This);
    HRESULT Status;

    Status = IInternetProtocolEx_UnlockRequest(AxWrapperDestination(Wrapper));
    AxWrapperLog(Wrapper, L"UnlockRequest", Status);
    return Status;
}

/* Reports the main package URI an alias stands for as a redirect */
static
HRESULT
AxReportRedirect(
    _In_ IUri *Target,
    _In_ IInternetProtocolSink *Sink)
{
    BSTR Url = NULL;
    HRESULT Status;

    Status = IUri_GetAbsoluteUri(Target, &Url);
    if (Status == S_FALSE)
        AxFailFast();
    if (SUCCEEDED(Status))
    {
        Status = IInternetProtocolSink_ReportProgress(Sink, BINDSTATUS_REDIRECTING, Url);
        if (SUCCEEDED(Status))
            Status = IInternetProtocolSink_ReportResult(Sink, INET_E_REDIRECT_FAILED, 0, Url);
    }
    SysFreeString(Url);
    return Status;
}

static
HRESULT
STDMETHODCALLTYPE
AxWpStartEx(
    _In_ IInternetProtocolEx *This,
    _In_ IUri *Uri,
    _In_ IInternetProtocolSink *Sink,
    _In_ IInternetBindInfo *BindInfo,
    _In_ DWORD Flags,
    _In_opt_ HANDLE *Reserved)
{
    PAX_WRAPPER_PROTOCOL Wrapper = AxWrapperFromIface(This);
    IInternetProtocolSink *WrapperSink = NULL;
    IUri *Resolved = NULL;
    BOOL Aliased = FALSE;
    HRESULT StartResult = S_OK;
    HRESULT Status;

    AxRequire(Wrapper->Helper != NULL);
    if (Wrapper->Uri != Uri)
    {
        if (Uri)
            IUri_AddRef(Uri);
        if (Wrapper->Uri)
            IUri_Release(Wrapper->Uri);
        Wrapper->Uri = Uri;
    }

    Status = AxUrlResolveSourceAlias(Wrapper->Helper, Uri, &Aliased, &Resolved);
    if (FAILED(Status))
        return Status;
    if (Aliased)
    {
        Status = AxReportRedirect(Resolved, Sink);
        IUri_Release(Resolved);
        return Status;
    }
    if (Resolved)
        IUri_Release(Resolved);

    Status = AxCreateProtocolSink(Sink, &WrapperSink);
    if (SUCCEEDED(Status))
    {
        if (Wrapper->Destination)
        {
            IInternetProtocolEx_Release(Wrapper->Destination);
            Wrapper->Destination = NULL;
        }
        Status = AxStartDestination(Wrapper->Helper, Uri, WrapperSink, BindInfo, Flags, Reserved, &Wrapper->Destination, &StartResult);
        if (SUCCEEDED(Status))
            Status = StartResult;
        IInternetProtocolSink_Release(WrapperSink);
    }
    AxWrapperLog(Wrapper, L"StartEx", Status);
    return Status;
}

static const IInternetProtocolExVtbl AxWrapperProtocolVtbl =
{
    AxWpQueryInterface,
    AxWpAddRef,
    AxWpRelease,
    AxWpStart,
    AxWpContinue,
    AxWpAbort,
    AxWpTerminate,
    AxWpSuspend,
    AxWpResume,
    AxWpRead,
    AxWpSeek,
    AxWpLockRequest,
    AxWpUnlockRequest,
    AxWpStartEx
};

static
HRESULT
AxCreateWrapperProtocol(
    _In_ PAX_URL_HELPER Helper,
    _In_opt_ IServiceProvider *Services,
    _Outptr_ IInternetProtocolEx **Protocol)
{
    PAX_WRAPPER_PROTOCOL Created;

    *Protocol = NULL;
    Created = calloc(1, sizeof(*Created));
    if (!Created)
        return E_OUTOFMEMORY;
    Created->Iface.lpVtbl = &AxWrapperProtocolVtbl;
    Created->References = 1;
    Created->Helper = Helper;
    if (Helper)
        AxUrlAddRef(Helper);
    Created->Services = Services;
    if (Services)
        IServiceProvider_AddRef(Services);
    URLMON_LockModule();
    *Protocol = &Created->Iface;
    return S_OK;
}

/* Backslashes before the query or fragment are turned into slashes first */
static
HRESULT
AxCreateNormalizedUri(
    _In_ LPCWSTR Url,
    _Outptr_ IUri **Uri)
{
    SIZE_T Length;
    SIZE_T Index;
    LPWSTR Copy;
    BOOL Tail = FALSE;
    HRESULT Status;

    if (!wcschr(Url, L'\\'))
        return CreateUri(Url, AX_URI_RELATIVE, 0, Uri);

    Length = wcslen(Url);
    Copy = malloc((Length + 1) * sizeof(WCHAR));
    if (!Copy)
        return E_OUTOFMEMORY;
    for (Index = 0; Index < Length; Index++)
    {
        Copy[Index] = (Url[Index] == L'\\' && !Tail) ? L'/' : Url[Index];
        if (Url[Index] == L'?' || Url[Index] == L'#')
            Tail = TRUE;
    }
    Copy[Length] = UNICODE_NULL;
    Status = CreateUri(Copy, AX_URI_RELATIVE, 0, Uri);
    free(Copy);
    return Status;
}

/*
 * The host with its periods escaped. Required receives the length with terminator; a small or missing
 * buffer gives ERROR_INSUFFICIENT_BUFFER, and a missing or empty host E_UNEXPECTED.
 */
static
HRESULT
AxSecurityDomain(
    _In_ IUri *Uri,
    _Out_writes_opt_(Size) LPWSTR Buffer,
    _In_ SIZE_T Size,
    _Out_ SIZE_T *Required)
{
    BSTR Host = NULL;
    SIZE_T Encoded;
    HRESULT Status;

    Status = IUri_GetHost(Uri, &Host);
    if (Buffer && Size)
    {
        Buffer[0] = UNICODE_NULL;
        *Required = 1;
    }
    else
    {
        Buffer = NULL;
        *Required = 0;
    }

    if (Status == S_FALSE || (Status == S_OK && !SysStringLen(Host)))
        Status = E_UNEXPECTED;
    if (SUCCEEDED(Status))
        Status = AxPercentEncode(Host, SysStringLen(Host), AxKeepInDomain, NULL, &Encoded);
    if (SUCCEEDED(Status))
    {
        *Required = Encoded + 1;
        if (!Buffer || Encoded + 1 > Size)
            Status = HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
        else
            Status = AxPercentEncode(Host, SysStringLen(Host), AxKeepInDomain, Buffer, &Encoded);
    }
    SysFreeString(Host);
    return Status;
}

/* Security URLs keep the package scheme; anything else is treated as local stream content */
static
HRESULT
AxSecurityPrefix(
    _In_ IUri *Uri,
    _Out_ LPCWSTR *Prefix)
{
    static const LPCWSTR Schemes[] = { L"ms-appx", L"ms-appx-web", L"ms-appdata" };
    static const LPCWSTR Prefixes[] = { L"ms-appx:", L"ms-appx-web:", L"ms-appdata:" };
    BOOL Match;
    UINT Index;
    HRESULT Status;

    for (Index = 0; Index < ARRAY_SIZE(Schemes); Index++)
    {
        Status = AxSchemeMatches(Uri, Schemes[Index], &Match);
        if (FAILED(Status))
            return Status;
        if (Match)
        {
            *Prefix = Prefixes[Index];
            return S_OK;
        }
    }
    AxRequire(SUCCEEDED(AxSchemeMatches(Uri, L"ms-local-stream", &Match)));
    *Prefix = L"ms-local-stream:";
    return S_OK;
}

/* <scheme>:<escaped host>, with the same buffer rules as AxSecurityDomain */
static
HRESULT
AxSecurityUrl(
    _In_ IUri *Uri,
    _Out_writes_opt_(Size) LPWSTR Buffer,
    _In_ SIZE_T Size,
    _Out_ SIZE_T *Required)
{
    SIZE_T DomainRequired = 0;
    SIZE_T PrefixLength;
    SIZE_T Written;
    LPCWSTR Prefix;
    HRESULT Status;

    Status = AxSecurityDomain(Uri, NULL, 0, &DomainRequired);
    if (Buffer && Size)
    {
        Buffer[0] = UNICODE_NULL;
        *Required = 1;
    }
    else
    {
        *Required = 0;
    }
    if (Status != HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER))
        return E_UNEXPECTED;

    Status = AxSecurityPrefix(Uri, &Prefix);
    if (FAILED(Status))
        return Status;

    PrefixLength = wcslen(Prefix);
    if (!Buffer || PrefixLength + DomainRequired > Size)
    {
        *Required = PrefixLength + DomainRequired;
        return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
    }

    memcpy(Buffer, Prefix, (PrefixLength + 1) * sizeof(WCHAR));
    Status = AxSecurityDomain(Uri, Buffer + PrefixLength, Size - PrefixLength, &Written);
    AxRequire(Status != HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER));
    if (Status == S_OK)
    {
        AxRequire(Written == DomainRequired);
        *Required = PrefixLength + DomainRequired;
    }
    return Status;
}

static
HRESULT
AxParseCanonical(
    _In_ LPCWSTR Url,
    _Out_writes_(Size) LPWSTR Result,
    _In_ DWORD Size,
    _Out_ SIZE_T *Required)
{
    IUri *Uri = NULL;
    BSTR Absolute = NULL;
    SIZE_T Length;
    HRESULT Status;

    Status = AxCreateNormalizedUri(Url, &Uri);
    if (FAILED(Status))
        return Status;

    Status = IUri_GetAbsoluteUri(Uri, &Absolute);
    if (Status == S_FALSE)
    {
        Status = E_UNEXPECTED;
    }
    else if (SUCCEEDED(Status))
    {
        Length = SysStringLen(Absolute);
        *Required = Length + 1;
        if (Size < Length + 1)
        {
            Status = S_FALSE;
        }
        else if (Size - 1 > 0x7FFFFFFE)
        {
            Result[0] = UNICODE_NULL;
            Status = E_INVALIDARG;
        }
        else
        {
            memcpy(Result, Absolute, Length * sizeof(WCHAR));
            Result[Length] = UNICODE_NULL;
        }
    }
    SysFreeString(Absolute);
    IUri_Release(Uri);
    return Status;
}

static
HRESULT
AxParseSecurityUrl(
    _In_ PAX_URL_HELPER Helper,
    _In_ LPCWSTR Url,
    _Out_writes_opt_(Size) LPWSTR Result,
    _In_ DWORD Size,
    _Out_ SIZE_T *Required)
{
    IUri *Uri = NULL;
    IUri *Resolved = NULL;
    DWORD Properties = 0;
    BOOL Aliased = FALSE;
    HRESULT Status;

    Status = CreateUri(Url, AX_URI_PLAIN, 0, &Uri);
    if (FAILED(Status))
        return Status;

    Status = IUri_GetProperties(Uri, &Properties);
    if (SUCCEEDED(Status) && (Properties & (AX_HAS_HOST | AX_HAS_SCHEME_NAME)) != (AX_HAS_HOST | AX_HAS_SCHEME_NAME))
        Status = E_UNEXPECTED;
    if (SUCCEEDED(Status))
        Status = AxUrlResolveSourceAlias(Helper, Uri, &Aliased, &Resolved);
    if (SUCCEEDED(Status))
    {
        Status = AxSecurityUrl(Aliased ? Resolved : Uri, Result, Size, Required);
        if (Status == HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER))
            Status = S_FALSE;
    }

    if (Resolved)
        IUri_Release(Resolved);
    IUri_Release(Uri);
    return Status;
}

static
HRESULT
AxParseSecurityDomain(
    _In_ LPCWSTR Url,
    _Out_writes_opt_(Size) LPWSTR Result,
    _In_ DWORD Size,
    _Out_ SIZE_T *Required)
{
    IUri *Uri = NULL;
    HRESULT Status;

    Status = CreateUri(Url, AX_URI_PLAIN, 0, &Uri);
    if (SUCCEEDED(Status))
    {
        Status = AxSecurityDomain(Uri, Result, Size, Required);
        if (Status == HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER))
            Status = S_FALSE;
        IUri_Release(Uri);
    }
    return Status;
}

/* Class factory of the package protocol, also its protocol info */
typedef struct _AX_PROTOCOL_FACTORY
{
    IClassFactory Factory;
    IInternetProtocolInfo Info;
    LONG References;
    PAX_URL_HELPER Helper;
    IServiceProvider *Services;
} AX_PROTOCOL_FACTORY, *PAX_PROTOCOL_FACTORY;

static
PAX_PROTOCOL_FACTORY
AxFactoryFromFactory(
    _In_ IClassFactory *Iface)
{
    return CONTAINING_RECORD(Iface, AX_PROTOCOL_FACTORY, Factory);
}

static
PAX_PROTOCOL_FACTORY
AxFactoryFromInfo(
    _In_ IInternetProtocolInfo *Iface)
{
    return CONTAINING_RECORD(Iface, AX_PROTOCOL_FACTORY, Info);
}

static
HRESULT
AxFactoryQuery(
    _In_ PAX_PROTOCOL_FACTORY Factory,
    _In_ REFIID Iid,
    _Outptr_ void **Object)
{
    if (IsEqualIID(Iid, &IID_IUnknown) || IsEqualIID(Iid, &IID_IClassFactory))
        *Object = &Factory->Factory;
    else if (IsEqualIID(Iid, &IID_IInternetProtocolInfo))
        *Object = &Factory->Info;
    else
    {
        *Object = NULL;
        return E_NOINTERFACE;
    }
    InterlockedIncrement(&Factory->References);
    return S_OK;
}

static
ULONG
AxFactoryRelease(
    _In_ PAX_PROTOCOL_FACTORY Factory)
{
    LONG Remaining = InterlockedDecrement(&Factory->References);
    IUri *Cached;

    if (Remaining)
        return Remaining;
    if (Factory->Helper)
        AxUrlRelease(Factory->Helper);
    if (Factory->Services)
        IServiceProvider_Release(Factory->Services);
    if (!InterlockedDecrement(&AxRootCacheUsers))
    {
        Cached = InterlockedExchangePointer((PVOID *)&AxRootFileUri, NULL);
        if (Cached)
            IUri_Release(Cached);
    }
    free(Factory);
    URLMON_UnlockModule();
    return 0;
}

static
HRESULT
STDMETHODCALLTYPE
AxCfQueryInterface(
    _In_ IClassFactory *This,
    _In_ REFIID Iid,
    _Outptr_ void **Object)
{
    return AxFactoryQuery(AxFactoryFromFactory(This), Iid, Object);
}

static
ULONG
STDMETHODCALLTYPE
AxCfAddRef(
    _In_ IClassFactory *This)
{
    return InterlockedIncrement(&AxFactoryFromFactory(This)->References);
}

static
ULONG
STDMETHODCALLTYPE
AxCfRelease(
    _In_ IClassFactory *This)
{
    return AxFactoryRelease(AxFactoryFromFactory(This));
}

static
HRESULT
STDMETHODCALLTYPE
AxCfCreateInstance(
    _In_ IClassFactory *This,
    _In_opt_ IUnknown *Outer,
    _In_ REFIID Iid,
    _Outptr_ void **Object)
{
    PAX_PROTOCOL_FACTORY Factory = AxFactoryFromFactory(This);
    IInternetProtocolEx *Protocol = NULL;
    HRESULT Status;

    *Object = NULL;
    if (Outer)
        return CLASS_E_NOAGGREGATION;

    Status = AxCreateWrapperProtocol(Factory->Helper, Factory->Services, &Protocol);
    if (SUCCEEDED(Status))
    {
        Status = IInternetProtocolEx_QueryInterface(Protocol, Iid, Object);
        IInternetProtocolEx_Release(Protocol);
    }
    return Status;
}

static
HRESULT
STDMETHODCALLTYPE
AxCfLockServer(
    _In_ IClassFactory *This,
    _In_ BOOL Lock)
{
    UNREFERENCED_PARAMETER(This);
    UNREFERENCED_PARAMETER(Lock);
    return S_OK;
}

static const IClassFactoryVtbl AxFactoryVtbl =
{
    AxCfQueryInterface,
    AxCfAddRef,
    AxCfRelease,
    AxCfCreateInstance,
    AxCfLockServer
};

static
HRESULT
STDMETHODCALLTYPE
AxPiQueryInterface(
    _In_ IInternetProtocolInfo *This,
    _In_ REFIID Iid,
    _Outptr_ void **Object)
{
    return AxFactoryQuery(AxFactoryFromInfo(This), Iid, Object);
}

static
ULONG
STDMETHODCALLTYPE
AxPiAddRef(
    _In_ IInternetProtocolInfo *This)
{
    return InterlockedIncrement(&AxFactoryFromInfo(This)->References);
}

static
ULONG
STDMETHODCALLTYPE
AxPiRelease(
    _In_ IInternetProtocolInfo *This)
{
    return AxFactoryRelease(AxFactoryFromInfo(This));
}

static
HRESULT
STDMETHODCALLTYPE
AxPiParseUrl(
    _In_ IInternetProtocolInfo *This,
    _In_ LPCWSTR Url,
    _In_ PARSEACTION Action,
    _In_ DWORD Flags,
    _Out_writes_(ResultSize) LPWSTR Result,
    _In_ DWORD ResultSize,
    _Out_ DWORD *ResultLength,
    _In_ DWORD Reserved)
{
    PAX_PROTOCOL_FACTORY Factory = AxFactoryFromInfo(This);
    SIZE_T Required = 0;
    HRESULT Status;

    UNREFERENCED_PARAMETER(Flags);
    UNREFERENCED_PARAMETER(Reserved);

    if (Action != PARSE_CANONICALIZE && Action != PARSE_SECURITY_URL && Action != PARSE_SECURITY_DOMAIN)
        return INET_E_DEFAULT_ACTION;

    if (Result && ResultSize)
    {
        Result[0] = UNICODE_NULL;
        *ResultLength = 1;
    }
    else
    {
        *ResultLength = 0;
    }

    if (Action == PARSE_CANONICALIZE)
        Status = AxParseCanonical(Url, Result, ResultSize, &Required);
    else if (Action == PARSE_SECURITY_URL)
        Status = AxParseSecurityUrl(Factory->Helper, Url, Result, ResultSize, &Required);
    else
        Status = AxParseSecurityDomain(Url, Result, ResultSize, &Required);

    if (SUCCEEDED(Status))
    {
        if (Required > MAXDWORD)
        {
            *ResultLength = MAXDWORD;
            return HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW);
        }
        *ResultLength = (DWORD)Required;
    }
    return Status;
}

/* Combining, comparing and queries are all left to urlmon's defaults */
static
HRESULT
STDMETHODCALLTYPE
AxPiCombineUrl(
    _In_ IInternetProtocolInfo *This,
    _In_ LPCWSTR BaseUrl,
    _In_ LPCWSTR RelativeUrl,
    _In_ DWORD Flags,
    _Out_writes_(ResultSize) LPWSTR Result,
    _In_ DWORD ResultSize,
    _Out_ DWORD *ResultLength,
    _In_ DWORD Reserved)
{
    UNREFERENCED_PARAMETER(This);
    UNREFERENCED_PARAMETER(BaseUrl);
    UNREFERENCED_PARAMETER(RelativeUrl);
    UNREFERENCED_PARAMETER(Flags);
    UNREFERENCED_PARAMETER(Result);
    UNREFERENCED_PARAMETER(ResultSize);
    UNREFERENCED_PARAMETER(ResultLength);
    UNREFERENCED_PARAMETER(Reserved);
    return INET_E_DEFAULT_ACTION;
}

static
HRESULT
STDMETHODCALLTYPE
AxPiCompareUrl(
    _In_ IInternetProtocolInfo *This,
    _In_ LPCWSTR First,
    _In_ LPCWSTR Second,
    _In_ DWORD Flags)
{
    UNREFERENCED_PARAMETER(This);
    UNREFERENCED_PARAMETER(First);
    UNREFERENCED_PARAMETER(Second);
    UNREFERENCED_PARAMETER(Flags);
    return INET_E_DEFAULT_ACTION;
}

static
HRESULT
STDMETHODCALLTYPE
AxPiQueryInfo(
    _In_ IInternetProtocolInfo *This,
    _In_ LPCWSTR Url,
    _In_ QUERYOPTION Option,
    _In_ DWORD Flags,
    _Out_writes_bytes_(BufferSize) LPVOID Buffer,
    _In_ DWORD BufferSize,
    _Out_ DWORD *Written,
    _In_ DWORD Reserved)
{
    UNREFERENCED_PARAMETER(This);
    UNREFERENCED_PARAMETER(Url);
    UNREFERENCED_PARAMETER(Option);
    UNREFERENCED_PARAMETER(Flags);
    UNREFERENCED_PARAMETER(Buffer);
    UNREFERENCED_PARAMETER(BufferSize);
    UNREFERENCED_PARAMETER(Written);
    UNREFERENCED_PARAMETER(Reserved);
    return INET_E_DEFAULT_ACTION;
}

static const IInternetProtocolInfoVtbl AxProtocolInfoVtbl =
{
    AxPiQueryInterface,
    AxPiAddRef,
    AxPiRelease,
    AxPiParseUrl,
    AxPiCombineUrl,
    AxPiCompareUrl,
    AxPiQueryInfo
};

HRESULT
WINAPI
CreateAppxProtocolClassFactory(
    _In_ const PACKAGE_INFO *Packages,
    _In_ UINT32 Count,
    _In_opt_ IUnknown *ResourceMap,
    _In_opt_ IServiceProvider *Services,
    _Outptr_ IClassFactory **Factory)
{
    PAX_PROTOCOL_FACTORY Created;
    HRESULT Status;

    if (!Packages || !Factory)
        return E_INVALIDARG;

    Created = calloc(1, sizeof(*Created));
    if (!Created)
        return E_OUTOFMEMORY;
    Created->Factory.lpVtbl = &AxFactoryVtbl;
    Created->Info.lpVtbl = &AxProtocolInfoVtbl;
    Created->References = 1;
    URLMON_LockModule();
    InterlockedIncrement(&AxRootCacheUsers);

    Status = AxCreateUrlHelper(Packages, Count, ResourceMap, Services, &Created->Helper);
    if (FAILED(Status))
    {
        AxFactoryRelease(Created);
        return Status;
    }
    Created->Services = Services;
    if (Services)
        IServiceProvider_AddRef(Services);
    *Factory = &Created->Factory;
    return S_OK;
}
