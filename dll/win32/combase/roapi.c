/*
 * Copyright 2014 Martin Storsjo
 * Copyright 2016 Michael Müller
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */
#define COBJMACROS
#include "objbase.h"
#include "initguid.h"
#include "roapi.h"
#include "roparameterizediid.h"
#include "roerrorapi.h"
#include "winstring.h"

#include "combase_private.h"
#ifdef __REACTOS__
#include "roregistration.h"

HRESULT RtGetCausalityFactory(_Outptr_ IActivationFactory **Factory);
#endif

#include "wine/debug.h"
#include <intrin.h>

WINE_DEFAULT_DEBUG_CHANNEL(combase);

struct activatable_class_data
{
    ULONG size;
    DWORD unk;
    DWORD module_len;
    DWORD module_offset;
    DWORD threading_model;
};

static HRESULT get_library_for_classid(const WCHAR *classid, WCHAR **out)
{
    ACTCTX_SECTION_KEYED_DATA data;
    HKEY hkey_root, hkey_class;
    DWORD type, size;
    HRESULT hr;
    WCHAR *buf = NULL;

    *out = NULL;

    /* search activation context first */
    data.cbSize = sizeof(data);
    if (FindActCtxSectionStringW(FIND_ACTCTX_SECTION_KEY_RETURN_HACTCTX, NULL,
            ACTIVATION_CONTEXT_SECTION_WINRT_ACTIVATABLE_CLASSES, classid, &data))
    {
        struct activatable_class_data *activatable_class = (struct activatable_class_data *)data.lpData;
        void *ptr = (BYTE *)data.lpSectionBase + activatable_class->module_offset;
        *out = wcsdup(ptr);
        return S_OK;
    }

#ifdef __REACTOS__
    /* The registry is the runtime class catalog's, see RtFindClass */
    return REGDB_E_CLASSNOTREG;
#endif

    /* load class registry key */
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"Software\\Microsoft\\WindowsRuntime\\ActivatableClassId",
                      0, KEY_READ, &hkey_root))
        return REGDB_E_READREGDB;
    if (RegOpenKeyExW(hkey_root, classid, 0, KEY_READ, &hkey_class))
    {
        WARN("Class %s not found in registry\n", debugstr_w(classid));
        RegCloseKey(hkey_root);
        return REGDB_E_CLASSNOTREG;
    }
    RegCloseKey(hkey_root);

    /* load (and expand) DllPath registry value */
    if (RegQueryValueExW(hkey_class, L"DllPath", NULL, &type, NULL, &size))
    {
        hr = REGDB_E_READREGDB;
        goto done;
    }
    if (type != REG_SZ && type != REG_EXPAND_SZ)
    {
        hr = REGDB_E_READREGDB;
        goto done;
    }
    if (!(buf = malloc(size)))
    {
        hr = E_OUTOFMEMORY;
        goto done;
    }
    if (RegQueryValueExW(hkey_class, L"DllPath", NULL, NULL, (BYTE *)buf, &size))
    {
        hr = REGDB_E_READREGDB;
        goto done;
    }
    if (type == REG_EXPAND_SZ)
    {
        WCHAR *expanded;
        DWORD len = ExpandEnvironmentStringsW(buf, NULL, 0);
        if (!(expanded = malloc(len * sizeof(WCHAR))))
        {
            hr = E_OUTOFMEMORY;
            goto done;
        }
        ExpandEnvironmentStringsW(buf, expanded, len);
        free(buf);
        buf = expanded;
    }

    *out = buf;
    return S_OK;

done:
    free(buf);
    RegCloseKey(hkey_class);
    return hr;
}


/***********************************************************************
 *      RoInitialize (combase.@)
 */
HRESULT WINAPI RoInitialize(RO_INIT_TYPE type)
{
    switch (type) {
    case RO_INIT_SINGLETHREADED:
        return CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    default:
        FIXME("type %d\n", type);
    case RO_INIT_MULTITHREADED:
        return CoInitializeEx(NULL, COINIT_MULTITHREADED);
    }
}

/***********************************************************************
 *      RoUninitialize (combase.@)
 */
void WINAPI RoUninitialize(void)
{
    CoUninitialize();
}

#ifdef __REACTOS__
/**
 * @brief
 * A class id must be 1 to 256 characters with no embedded null.
 */
static
BOOLEAN
RoIsValidClassId(
    _In_opt_ HSTRING ClassId)
{
    const WCHAR *Buffer;
    UINT32 Length;
    UINT32 Index;

    Buffer = WindowsGetStringRawBuffer(ClassId, &Length);
    if (!Length || Length > 256)
        return FALSE;

    for (Index = 0; Index < Length; Index++)
    {
        if (!Buffer[Index])
            return FALSE;
    }
    return TRUE;
}
#endif

/***********************************************************************
 *      RoGetActivationFactory (combase.@)
 */
HRESULT WINAPI DECLSPEC_HOTPATCH RoGetActivationFactory(HSTRING classid, REFIID iid, void **class_factory)
{
    PFNGETACTIVATIONFACTORY pDllGetActivationFactory;
    IActivationFactory *factory;
    WCHAR *library;
    HMODULE module;
    HRESULT hr;

    TRACE("(%s, %s, %p)\n", debugstr_hstring(classid), debugstr_guid(iid), class_factory);

    if (!iid || !class_factory)
        return E_INVALIDARG;
    *class_factory = NULL;

    if (FAILED(hr = ensure_mta()))
        return hr;

#ifdef __REACTOS__
    if (!RoIsValidClassId(classid))
        return E_INVALIDARG;
#endif

    hr = get_library_for_classid(WindowsGetStringRawBuffer(classid, NULL), &library);
#ifdef __REACTOS__
    if (hr == REGDB_E_CLASSNOTREG)
    {
        RT_CLASS_INFO info;

        hr = RtFindClass(classid, NULL, &info);
        if (FAILED(hr))
        {
            WARN("Class %s not found, %#lx\n", debugstr_hstring(classid), hr);
            return hr;
        }
        hr = RtGetClassFactory(&info, NULL, iid, class_factory);
        RtFreeClassInfo(&info);
        return hr;
    }
#endif
    if (FAILED(hr))
    {
        ERR("Failed to find library for %s\n", debugstr_hstring(classid));
        return hr;
    }

    if (!(module = LoadLibraryW(library)))
    {
        ERR("Failed to load module %s\n", debugstr_w(library));
        hr = HRESULT_FROM_WIN32(GetLastError());
        goto done;
    }

    if (!(pDllGetActivationFactory = (void *)GetProcAddress(module, "DllGetActivationFactory")))
    {
        ERR("Module %s does not implement DllGetActivationFactory\n", debugstr_w(library));
        hr = E_FAIL;
        goto done;
    }

    TRACE("Found library %s for class %s\n", debugstr_w(library), debugstr_hstring(classid));

    hr = pDllGetActivationFactory(classid, &factory);
    if (SUCCEEDED(hr))
    {
        hr = IActivationFactory_QueryInterface(factory, iid, class_factory);
        if (SUCCEEDED(hr))
        {
            TRACE("Created interface %p\n", *class_factory);
            module = NULL;
        }
        IActivationFactory_Release(factory);
    }

done:
    free(library);
    if (module) FreeLibrary(module);
    return hr;
}

/***********************************************************************
 *      RoGetParameterizedTypeInstanceIID (combase.@)
 */
HRESULT WINAPI RoGetParameterizedTypeInstanceIID(UINT32 name_element_count, const WCHAR **name_elements,
                                                 const IRoMetaDataLocator *meta_data_locator, GUID *iid,
                                                 ROPARAMIIDHANDLE *hiid)
{
    FIXME("stub: %d %p %p %p %p\n", name_element_count, name_elements, meta_data_locator, iid, hiid);
    if (iid) *iid = GUID_NULL;
    if (hiid) *hiid = INVALID_HANDLE_VALUE;
    return E_NOTIMPL;
}

/***********************************************************************
 *      RoActivateInstance (combase.@)
 */
HRESULT WINAPI RoActivateInstance(HSTRING classid, IInspectable **instance)
{
    IActivationFactory *factory;
    HRESULT hr;

    TRACE("(%s, %p)\n", debugstr_hstring(classid), instance);

    hr = RoGetActivationFactory(classid, &IID_IActivationFactory, (void **)&factory);
    if (SUCCEEDED(hr))
    {
        hr = IActivationFactory_ActivateInstance(factory, instance);
        IActivationFactory_Release(factory);
    }

    return hr;
}

struct agile_reference
{
    IAgileReference IAgileReference_iface;
    enum AgileReferenceOptions option;
    IStream *marshal_stream;
    CRITICAL_SECTION cs;
    IUnknown *obj;
    BOOL agile;
    LONG ref;
};

static HRESULT marshal_object_in_agile_reference(struct agile_reference *ref, REFIID riid, IUnknown *obj)
{
    HRESULT hr;

    hr = CreateStreamOnHGlobal(0, TRUE, &ref->marshal_stream);
    if (FAILED(hr))
        return hr;

    hr = CoMarshalInterface(ref->marshal_stream, riid, obj, MSHCTX_INPROC, NULL, MSHLFLAGS_TABLESTRONG);
    if (FAILED(hr))
    {
        IStream_Release(ref->marshal_stream);
        ref->marshal_stream = NULL;
    }
    return hr;
}

static inline struct agile_reference *impl_from_IAgileReference(IAgileReference *iface)
{
    return CONTAINING_RECORD(iface, struct agile_reference, IAgileReference_iface);
}

static HRESULT WINAPI agile_ref_QueryInterface(IAgileReference *iface, REFIID riid, void **obj)
{
    TRACE("(%p, %s, %p)\n", iface, debugstr_guid(riid), obj);

    if (!riid || !obj) return E_INVALIDARG;

    if (IsEqualGUID(riid, &IID_IUnknown)
        || IsEqualGUID(riid, &IID_IAgileObject)
        || IsEqualGUID(riid, &IID_IAgileReference))
    {
        IUnknown_AddRef(iface);
        *obj = iface;
        return S_OK;
    }

    *obj = NULL;
    FIXME("interface %s is not implemented\n", debugstr_guid(riid));
    return E_NOINTERFACE;
}

static ULONG WINAPI agile_ref_AddRef(IAgileReference *iface)
{
    struct agile_reference *impl = impl_from_IAgileReference(iface);
    return InterlockedIncrement(&impl->ref);
}

static ULONG WINAPI agile_ref_Release(IAgileReference *iface)
{
    struct agile_reference *impl = impl_from_IAgileReference(iface);
    LONG ref = InterlockedDecrement(&impl->ref);

    if (!ref)
    {
        TRACE("destroying %p\n", iface);

        if (impl->obj)
            IUnknown_Release(impl->obj);

        if (impl->marshal_stream)
        {
            LARGE_INTEGER zero = {0};

            IStream_Seek(impl->marshal_stream, zero, STREAM_SEEK_SET, NULL);
            CoReleaseMarshalData(impl->marshal_stream);
            IStream_Release(impl->marshal_stream);
        }
        DeleteCriticalSection(&impl->cs);
        free(impl);
    }

    return ref;
}

static HRESULT WINAPI agile_ref_Resolve(IAgileReference *iface, REFIID riid, void **obj)
{
    struct agile_reference *impl = impl_from_IAgileReference(iface);
    LARGE_INTEGER zero = {0};
    HRESULT hr;

    TRACE("(%p, %s, %p)\n", iface, debugstr_guid(riid), obj);

    /* An agile object is handed out as is, in any apartment */
    if (impl->agile)
        return IUnknown_QueryInterface(impl->obj, riid, obj);

    EnterCriticalSection(&impl->cs);
    if (impl->option == AGILEREFERENCE_DELAYEDMARSHAL && impl->marshal_stream == NULL)
    {
        if (FAILED(hr = marshal_object_in_agile_reference(impl, riid, impl->obj)))
        {
            LeaveCriticalSection(&impl->cs);
            return hr;
        }

        IUnknown_Release(impl->obj);
        impl->obj = NULL;
    }

    if (SUCCEEDED(hr = IStream_Seek(impl->marshal_stream, zero, STREAM_SEEK_SET, NULL)))
        hr = CoUnmarshalInterface(impl->marshal_stream, riid, obj);

    LeaveCriticalSection(&impl->cs);
    return hr;
}

static const IAgileReferenceVtbl agile_ref_vtbl =
{
    agile_ref_QueryInterface,
    agile_ref_AddRef,
    agile_ref_Release,
    agile_ref_Resolve,
};

/***********************************************************************
 *      RoGetAgileReference (combase.@)
 */
HRESULT WINAPI RoGetAgileReference(enum AgileReferenceOptions option, REFIID riid, IUnknown *obj,
                                   IAgileReference **agile_reference)
{
    struct agile_reference *impl;
    IUnknown *unknown;
    HRESULT hr;

    TRACE("(%d, %s, %p, %p).\n", option, debugstr_guid(riid), obj, agile_reference);

    if (option != AGILEREFERENCE_DEFAULT && option != AGILEREFERENCE_DELAYEDMARSHAL)
        return E_INVALIDARG;

    if (!InternalIsProcessInitialized())
    {
        ERR("Apartment not initialized\n");
        return CO_E_NOTINITIALIZED;
    }

    hr = IUnknown_QueryInterface(obj, riid, (void **)&unknown);
    if (FAILED(hr))
        return E_NOINTERFACE;
    IUnknown_Release(unknown);

    hr = IUnknown_QueryInterface(obj, &IID_INoMarshal, (void **)&unknown);
    if (SUCCEEDED(hr))
    {
        IUnknown_Release(unknown);
        return CO_E_NOT_SUPPORTED;
    }

    impl = calloc(1, sizeof(*impl));
    if (!impl)
        return E_OUTOFMEMORY;

    impl->IAgileReference_iface.lpVtbl = &agile_ref_vtbl;
    impl->option = option;
    impl->ref = 1;

    hr = IUnknown_QueryInterface(obj, &IID_IAgileObject, (void **)&unknown);
    if (SUCCEEDED(hr))
    {
        impl->obj = unknown;
        impl->agile = TRUE;
    }
    else if (option == AGILEREFERENCE_DEFAULT)
    {
        if (FAILED(hr = marshal_object_in_agile_reference(impl, riid, obj)))
        {
            free(impl);
            return hr;
        }
    }
    else if (option == AGILEREFERENCE_DELAYEDMARSHAL)
    {
        impl->obj = obj;
        IUnknown_AddRef(impl->obj);
    }

    InitializeCriticalSection(&impl->cs);

    *agile_reference = &impl->IAgileReference_iface;
    return S_OK;
}

/***********************************************************************
 *      RoGetApartmentIdentifier (combase.@)
 */
HRESULT WINAPI RoGetApartmentIdentifier(UINT64 *identifier)
{
    FIXME("(%p): stub\n", identifier);

    if (!identifier)
        return E_INVALIDARG;

    *identifier = 0xdeadbeef;
    return S_OK;
}

/***********************************************************************
 *      RoRegisterForApartmentShutdown (combase.@)
 */
HRESULT WINAPI RoRegisterForApartmentShutdown(IApartmentShutdown *callback,
        UINT64 *identifier, APARTMENT_SHUTDOWN_REGISTRATION_COOKIE *cookie)
{
    HRESULT hr;

    FIXME("(%p, %p, %p): stub\n", callback, identifier, cookie);

    hr = RoGetApartmentIdentifier(identifier);
    if (FAILED(hr))
        return hr;

    if (cookie)
        *cookie = (void *)0xcafecafe;
    return S_OK;
}

#ifdef __REACTOS__
/***********************************************************************
 *      RoUnregisterForApartmentShutdown (combase.@)
 */
HRESULT WINAPI RoUnregisterForApartmentShutdown(APARTMENT_SHUTDOWN_REGISTRATION_COOKIE cookie)
{
    FIXME("(%p): stub\n", cookie);

    /* Registration keeps nothing, so there is nothing to undo */
    return cookie ? S_OK : E_INVALIDARG;
}

/***********************************************************************
 *      RoTransformError (combase.@)
 */
BOOL WINAPI RoTransformError(HRESULT old_error, HRESULT new_error, HSTRING message)
{
    FIXME("%#lx, %#lx, %s: stub\n", old_error, new_error, debugstr_hstring(message));
    return FALSE;
}

#ifdef __REACTOS__
static
VOID
RoTraceCodeAddress(
    _In_ ULONG Index,
    _In_ ULONG_PTR Address);

VOID
RtErrorTraceOrigin(
    _In_ IRestrictedErrorInfo *Info);

/* The interface the error forwarder's factory serves; CoreApplication is the forwarder Windows names */
static const GUID IID_IRtErrorForwarder =
    { 0x9fca4c0c, 0x9663, 0x4653, { 0x9b, 0x32, 0x0c, 0xdc, 0x24, 0xf8, 0x9e, 0x88 } };

typedef struct _RT_ERROR_FORWARDER RT_ERROR_FORWARDER;

typedef struct _RT_ERROR_FORWARDER_VTBL
{
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(RT_ERROR_FORWARDER *This, REFIID Iid, void **Object);
    ULONG (STDMETHODCALLTYPE *AddRef)(RT_ERROR_FORWARDER *This);
    ULONG (STDMETHODCALLTYPE *Release)(RT_ERROR_FORWARDER *This);
    HRESULT (STDMETHODCALLTYPE *ForwardLocalError)(RT_ERROR_FORWARDER *This, IRestrictedErrorInfo *Info);
    HRESULT (STDMETHODCALLTYPE *ForwardRemoteError)(RT_ERROR_FORWARDER *This, DWORD ProcessId,
                                                    IRestrictedErrorInfo *Info);
} RT_ERROR_FORWARDER_VTBL;

struct _RT_ERROR_FORWARDER
{
    const RT_ERROR_FORWARDER_VTBL *lpVtbl;
};

static INIT_ONCE RtErrorForwarderOnce = INIT_ONCE_STATIC_INIT;
static WCHAR RtErrorForwarderName[256];

/**
 * @brief
 * Reads the class that receives unhandled errors, HKLM\Software\Microsoft\WindowsRuntime\ErrorForwarder.
 */
static
BOOL
CALLBACK
RtReadErrorForwarder(
    _Inout_ PINIT_ONCE Once,
    _Inout_opt_ PVOID Parameter,
    _Outptr_opt_result_maybenull_ PVOID *Context)
{
    DWORD Size = sizeof(RtErrorForwarderName) - sizeof(WCHAR);
    LSTATUS Status;

    UNREFERENCED_PARAMETER(Once);
    UNREFERENCED_PARAMETER(Parameter);
    UNREFERENCED_PARAMETER(Context);

    Status = RegGetValueW(HKEY_LOCAL_MACHINE, L"Software\\Microsoft\\WindowsRuntime", L"ErrorForwarder",
                          RRF_RT_REG_SZ, NULL, RtErrorForwarderName, &Size);
    if (Status != ERROR_SUCCESS)
    {
        if (Status != ERROR_FILE_NOT_FOUND)
            WARN("cannot read the error forwarder, %ld\n", Status);
        return FALSE;
    }
    return TRUE;
}

/**
 * @brief
 * Hands an unhandled error to the registered forwarder, which raises it to the application.
 */
static
HRESULT
RtForwardUnhandledError(
    _In_ IRestrictedErrorInfo *Info)
{
    RT_ERROR_FORWARDER *Forwarder = NULL;
    HSTRING_HEADER Header;
    HSTRING Name;
    HRESULT hr;

    if (!InitOnceExecuteOnce(&RtErrorForwarderOnce, RtReadErrorForwarder, NULL, NULL))
        return E_UNEXPECTED;

    hr = WindowsCreateStringReference(RtErrorForwarderName, (UINT32)wcslen(RtErrorForwarderName), &Header, &Name);
    if (FAILED(hr))
        return hr;

    hr = RoGetActivationFactory(Name, &IID_IRtErrorForwarder, (void **)&Forwarder);
    if (FAILED(hr))
        return hr;

    hr = Forwarder->lpVtbl->ForwardLocalError(Forwarder, Info);
    Forwarder->lpVtbl->Release(Forwarder);
    return hr;
}
#endif

/***********************************************************************
 *      RoReportUnhandledError (combase.@)
 */
HRESULT WINAPI RoReportUnhandledError(IRestrictedErrorInfo *info)
{
#ifdef __REACTOS__
    BSTR Description = NULL;
    PVOID Frames[12];
    USHORT Count;
    USHORT Index;
    BSTR Restricted = NULL;
    BSTR Sid = NULL;
    HRESULT Error = S_OK;
    HRESULT hr;

    if (!info)
        return E_INVALIDARG;
#else
    FIXME("(%p): stub\n", info);
#endif

#ifdef __REACTOS__
    /* Name the error nobody handled, since nothing else reports it */
    if (info && SUCCEEDED(IRestrictedErrorInfo_GetErrorDetails(info, &Description, &Error, &Restricted, &Sid)))
    {
        ERR("unhandled error %#lx, %s, %s\n", Error, debugstr_w(Description), debugstr_w(Restricted));
        SysFreeString(Description);
        SysFreeString(Restricted);
        SysFreeString(Sid);
    }

    if (info)
        RtErrorTraceOrigin(info);

    /* The reporter is usually the dispatcher callback that caught the failure */
    Count = RtlCaptureStackBackTrace(1, ARRAY_SIZE(Frames), Frames, NULL);
    for (Index = 0; Index < Count; Index++)
        RoTraceCodeAddress(Index, (ULONG_PTR)Frames[Index]);

    hr = RtForwardUnhandledError(info);
    if (FAILED(hr))
        ERR("unhandled error %#lx was not forwarded, %#lx\n", Error, hr);
    return hr;
#else
    return S_OK;
#endif
}

/* Stowed exception records, as winnt.h describes them; the V1 form has no nested exception */
#ifndef STOWED_EXCEPTION_INFORMATION_V2_SIGNATURE
#define STOWED_EXCEPTION_INFORMATION_V2_SIGNATURE 0x53453032

typedef struct _STOWED_EXCEPTION_INFORMATION_HEADER
{
    ULONG Size;
    ULONG Signature;
} STOWED_EXCEPTION_INFORMATION_HEADER, *PSTOWED_EXCEPTION_INFORMATION_HEADER;

typedef struct _STOWED_EXCEPTION_INFORMATION_V1
{
    STOWED_EXCEPTION_INFORMATION_HEADER Header;
    HRESULT ResultCode;
    struct
    {
        DWORD ExceptionForm : 2;
        DWORD ThreadId : 30;
    };
    union
    {
        struct
        {
            PVOID ExceptionAddress;
            ULONG StackTraceWordSize;
            ULONG StackTraceWords;
            PVOID StackTrace;
        };
        struct
        {
            PWSTR ErrorText;
        };
    };
} STOWED_EXCEPTION_INFORMATION_V1, *PSTOWED_EXCEPTION_INFORMATION_V1;

typedef struct _STOWED_EXCEPTION_INFORMATION_V2
{
    STOWED_EXCEPTION_INFORMATION_HEADER Header;
    HRESULT ResultCode;
    struct
    {
        DWORD ExceptionForm : 2;
        DWORD ThreadId : 30;
    };
    union
    {
        struct
        {
            PVOID ExceptionAddress;
            ULONG StackTraceWordSize;
            ULONG StackTraceWords;
            PVOID StackTrace;
        };
        struct
        {
            PWSTR ErrorText;
        };
    };
    ULONG NestedExceptionType;
    PVOID NestedException;
} STOWED_EXCEPTION_INFORMATION_V2, *PSTOWED_EXCEPTION_INFORMATION_V2;
#endif

#ifndef STOWED_EXCEPTION_INFORMATION_V1_SIGNATURE
#define STOWED_EXCEPTION_INFORMATION_V1_SIGNATURE 0x53453031
#endif

#ifndef STATUS_STOWED_EXCEPTION
#define STATUS_STOWED_EXCEPTION ((DWORD)0xC000027B)
#endif

VOID WINAPI RaiseFailFastException(PEXCEPTION_RECORD Record, PCONTEXT Context, DWORD Flags);

#ifndef FAIL_FAST_GENERATE_EXCEPTION_ADDRESS
#define FAIL_FAST_GENERATE_EXCEPTION_ADDRESS 0x1
#endif
#ifndef FAIL_FAST_NO_HARD_ERROR_DLG
#define FAIL_FAST_NO_HARD_ERROR_DLG 0x2
#endif

/* Text form of a stowed exception, the only kind a plain IErrorInfo can give */
#define STOWED_FORM_TEXT 2

static SRWLOCK FailFastLock = SRWLOCK_INIT;

/* Stack form of a stowed exception: a captured address and frames */
#define STOWED_FORM_STACK 1

/**
 * @brief
 * Writes a code address to the log as module+offset.
 */
static
VOID
RoTraceCodeAddress(
    _In_ ULONG Index,
    _In_ ULONG_PTR Address)
{
    WCHAR Path[MAX_PATH];
    const WCHAR *Name = L"?";
    HMODULE Module = NULL;

    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCWSTR)Address, &Module) &&
        GetModuleFileNameW(Module, Path, ARRAY_SIZE(Path)))
    {
        Name = wcsrchr(Path, L'\\');
        Name = Name ? Name + 1 : Path;
    }

    /* Index -1 stands for the exception address itself */
    if (Index == (ULONG)-1)
        ERR("    address %s+%#Ix\n", debugstr_w(Name), Address - (ULONG_PTR)Module);
    else
        ERR("    frame %lu: %s+%#Ix\n", Index, debugstr_w(Name), Address - (ULONG_PTR)Module);
}

/**
 * @brief
 * Logs each stowed exception of a fail fast with its result and first frames.
 */
static
VOID
RoTraceStowedExceptions(
    _In_reads_(Count) STOWED_EXCEPTION_INFORMATION_V2 **List,
    _In_ ULONG Count)
{
    ULONG Index;
    ULONG Frame;

    for (Index = 0; Index < Count && Index < 16; Index++)
    {
        STOWED_EXCEPTION_INFORMATION_V2 *Entry = List[Index];
        ULONG Frames;

        if (!Entry ||
            (Entry->Header.Signature != STOWED_EXCEPTION_INFORMATION_V2_SIGNATURE &&
             Entry->Header.Signature != STOWED_EXCEPTION_INFORMATION_V1_SIGNATURE))
        {
            ERR("  stowed %lu: %p, not a stowed exception\n", Index, Entry);
            continue;
        }

        ERR("  stowed %lu: hr %#lx, form %lu, thread %#lx\n", Index, Entry->ResultCode,
            (ULONG)Entry->ExceptionForm, (ULONG)Entry->ThreadId << 2);

        if (Entry->ExceptionForm == STOWED_FORM_TEXT)
        {
            ERR("    text %s\n", debugstr_w(Entry->ErrorText));
            continue;
        }
        if (Entry->ExceptionForm != STOWED_FORM_STACK)
            continue;

        RoTraceCodeAddress((ULONG)-1, (ULONG_PTR)Entry->ExceptionAddress);
        if (!Entry->StackTrace || Entry->StackTraceWordSize != sizeof(PVOID))
            continue;

        Frames = min(Entry->StackTraceWords, 16);
        for (Frame = 0; Frame < Frames; Frame++)
            RoTraceCodeAddress(Frame, ((ULONG_PTR *)Entry->StackTrace)[Frame]);
    }
}

/**
 * @brief
 * Turns the error info the thread holds into stowed exceptions. The error info stays
 * set, and only a plain IErrorInfo yields one, as text; restricted error infos carry
 * no captured stack here, so they yield none.
 */
static
HRESULT
RoGetThreadStowedExceptions(
    _In_ HRESULT Error,
    _Out_ STOWED_EXCEPTION_INFORMATION_V2 *Text,
    _Outptr_result_maybenull_ STOWED_EXCEPTION_INFORMATION_V2 ***Exceptions,
    _Out_ ULONG *Count)
{
    IRestrictedErrorInfo *Restricted = NULL;
    IErrorInfo *Info = NULL;
    BSTR Description = NULL;
    HRESULT Status;

    *Exceptions = NULL;
    *Count = 0;
    ZeroMemory(Text, sizeof(*Text));

    Status = GetErrorInfo(0, &Info);
    if (Status != S_OK)
        return (Status == S_FALSE) ? E_INVALIDARG : Status;

    /* Reading the error info clears it, and the report must not lose it */
    SetErrorInfo(0, Info);

    Status = IErrorInfo_QueryInterface(Info, &IID_IRestrictedErrorInfo, (void **)&Restricted);
    if (SUCCEEDED(Status))
    {
        IRestrictedErrorInfo_Release(Restricted);
        IErrorInfo_Release(Info);
        return E_INVALIDARG;
    }
    if (Status != E_NOINTERFACE)
    {
        IErrorInfo_Release(Info);
        return Status;
    }

    Text->Header.Size = sizeof(*Text);
    Text->Header.Signature = STOWED_EXCEPTION_INFORMATION_V2_SIGNATURE;
    Text->ResultCode = Error;
    Text->ExceptionForm = STOWED_FORM_TEXT;
    Text->ThreadId = GetCurrentThreadId() >> 2;
    Status = IErrorInfo_GetDescription(Info, &Description);
    IErrorInfo_Release(Info);
    if (FAILED(Status))
        return Status;
    Text->ErrorText = Description;

    *Exceptions = HeapAlloc(GetProcessHeap(), 0, sizeof(**Exceptions));
    if (!*Exceptions)
        return E_OUTOFMEMORY;
    (*Exceptions)[0] = Text;
    *Count = 1;
    return S_OK;
}

/***********************************************************************
 *      RoFailFastWithErrorContextInternal2 (combase.@)
 */
VOID
WINAPI
RoFailFastWithErrorContextInternal2(
    _In_ HRESULT Error,
    _In_ ULONG Count,
    _In_reads_opt_(Count) STOWED_EXCEPTION_INFORMATION_V2 **Exceptions)
{
    STOWED_EXCEPTION_INFORMATION_V2 Text;
    STOWED_EXCEPTION_INFORMATION_V2 **ThreadList;
    STOWED_EXCEPTION_INFORMATION_V2 **List = NULL;
    EXCEPTION_RECORD Record;
    ULONG ThreadCount;
    ULONG Total = 0;
    BOOLEAN Stowed = TRUE;
    HRESULT Status;

    Status = RoGetThreadStowedExceptions(Error, &Text, &ThreadList, &ThreadCount);
    if (SUCCEEDED(Status))
    {
        if (!Count)
        {
            List = ThreadList;
            Total = ThreadCount;
        }
        else if (Count == (ULONG)-1)
        {
            List = Exceptions;
            Total = Count;
        }
        else
        {
            Total = Count + ThreadCount;
            List = HeapAlloc(GetProcessHeap(), 0, (SIZE_T)Total * sizeof(*List));
            if (List)
            {
                if (ThreadCount)
                    CopyMemory(List, ThreadList, ThreadCount * sizeof(*List));
                CopyMemory(List + ThreadCount, Exceptions, Count * sizeof(*List));
            }
            else
            {
                List = Exceptions;
                Total = Count;
            }
        }
    }
    else if (Count)
    {
        List = Exceptions;
        Total = Count;
    }
    else
    {
        Stowed = FALSE;
    }

    ERR("fail fast, %#lx, %lu stowed exception(s)\n", Error, Stowed ? Total : 0);
    if (Stowed && List && Total != (ULONG)-1)
        RoTraceStowedExceptions(List, Total);

    AcquireSRWLockExclusive(&FailFastLock);
    if (Stowed)
    {
        ZeroMemory(&Record, sizeof(Record));
        Record.ExceptionCode = STATUS_STOWED_EXCEPTION;
        Record.ExceptionFlags = EXCEPTION_NONCONTINUABLE;
        Record.ExceptionAddress = _ReturnAddress();
        Record.NumberParameters = 2;
        Record.ExceptionInformation[0] = (ULONG_PTR)List;
        Record.ExceptionInformation[1] = Total;
        RaiseFailFastException(&Record, NULL, FAIL_FAST_NO_HARD_ERROR_DLG);
    }
    RaiseFailFastException(NULL, NULL, FAIL_FAST_GENERATE_EXCEPTION_ADDRESS | FAIL_FAST_NO_HARD_ERROR_DLG);
    ReleaseSRWLockExclusive(&FailFastLock);
}

/***********************************************************************
 *      RoFailFastWithErrorContextInternal (combase.@)
 */
VOID
WINAPI
RoFailFastWithErrorContextInternal(
    _In_ HRESULT Error,
    _In_ ULONG Count,
    _In_reads_opt_(Count) STOWED_EXCEPTION_INFORMATION_V1 **Exceptions)
{
    STOWED_EXCEPTION_INFORMATION_V2 **List;
    STOWED_EXCEPTION_INFORMATION_V2 *Converted = NULL;
    ULONG Used = 0;
    ULONG Index;

    List = HeapAlloc(GetProcessHeap(), 0, (SIZE_T)Count * sizeof(*List));
    if (List)
        Converted = HeapAlloc(GetProcessHeap(), 0, (SIZE_T)Count * sizeof(*Converted));
    if (!List || !Converted)
    {
        RoFailFastWithErrorContextInternal2(Error, 0, NULL);
        return;
    }

    /* Records that already are V2 pass through; older ones are widened */
    for (Index = 0; Index < Count; Index++)
    {
        STOWED_EXCEPTION_INFORMATION_V1 *Old = Exceptions[Index];
        STOWED_EXCEPTION_INFORMATION_V2 *New;

        if (Old->Header.Signature == STOWED_EXCEPTION_INFORMATION_V2_SIGNATURE)
        {
            List[Index] = (STOWED_EXCEPTION_INFORMATION_V2 *)Old;
            continue;
        }

        New = &Converted[Used++];
        ZeroMemory(New, sizeof(*New));
        New->Header.Size = sizeof(*New);
        New->Header.Signature = STOWED_EXCEPTION_INFORMATION_V2_SIGNATURE;
        New->ResultCode = Old->ResultCode;
        New->ExceptionForm = Old->ExceptionForm;
        New->StackTraceWordSize = Old->StackTraceWordSize;
        New->StackTraceWords = Old->StackTraceWords;
        New->StackTrace = Old->StackTrace;
        List[Index] = New;
    }

    RoFailFastWithErrorContextInternal2(Error, Count, List);
}

/***********************************************************************
 *      RoFailFastWithErrorContext (combase.@)
 */
VOID
WINAPI
RoFailFastWithErrorContext(
    _In_ HRESULT Error)
{
    RoFailFastWithErrorContextInternal2(Error, 0, NULL);
}
#endif

#ifndef __REACTOS__
/***********************************************************************
 *      RoGetServerActivatableClasses (combase.@)
 */
HRESULT WINAPI RoGetServerActivatableClasses(HSTRING name, HSTRING **classes, DWORD *count)
{
    FIXME("(%p, %p, %p): stub\n", name, classes, count);

    if (count)
        *count = 0;
    return S_OK;
}

/***********************************************************************
 *      RoRegisterActivationFactories (combase.@)
 */
HRESULT WINAPI RoRegisterActivationFactories(HSTRING *classes, PFNGETACTIVATIONFACTORY *callbacks,
                                             UINT32 count, RO_REGISTRATION_COOKIE *cookie)
{
    FIXME("(%p, %p, %d, %p): stub\n", classes, callbacks, count, cookie);

    return S_OK;
}
#endif

#ifdef __REACTOS__
/* Longest description an error keeps, in characters */
#define RT_ERROR_TEXT_MAX           513
/* Longest reference CreateFromReference accepts, in characters */
#define RT_ERROR_REFERENCE_MAX      260
/* Most propagation contexts one error collects */
#define RT_ERROR_PROPAGATION_MAX    150
/* System message used when an error code has none of its own */
#define RT_ERROR_FALLBACK_MESSAGE   0x80000016

static UINT32 RtErrorReportingFlags;

static const GUID IID_ICreateRestrictedErrorInfo =
    { 0x66818b96, 0xdc17, 0x4c12, { 0x8c, 0xa1, 0x8e, 0x1f, 0xba, 0xa5, 0xbf, 0x80 } };
static const GUID IID_ICreateRestrictedErrorInfo2 =
    { 0xa891b310, 0x5fea, 0x46f1, { 0xaf, 0x85, 0x92, 0xa1, 0x7b, 0xbf, 0x48, 0x01 } };
static const GUID IID_ICreateRestrictedErrorInfo3 =
    { 0x18214045, 0xce65, 0x4257, { 0x80, 0x85, 0x8c, 0xe9, 0x36, 0x3e, 0x74, 0x49 } };
static const GUID IID_IRtErrorInfoPropagation =
    { 0x9b64ecf4, 0x8d51, 0x48be, { 0x84, 0xcc, 0x1e, 0xa7, 0xdc, 0xb6, 0xe3, 0x1b } };
static const GUID IID_ILanguageExceptionErrorInfo =
    { 0x04a2dbf3, 0xdf83, 0x116c, { 0x09, 0x46, 0x08, 0x12, 0xab, 0xf6, 0xe0, 0x7d } };
static const GUID IID_ILanguageExceptionErrorInfo2 =
    { 0x5746e5c4, 0x5b97, 0x424c, { 0xb6, 0x20, 0x28, 0x22, 0x91, 0x57, 0x34, 0xdd } };

typedef struct _RT_ERROR_CREATE RT_ERROR_CREATE;
typedef struct _RT_LANGUAGE_ERROR RT_LANGUAGE_ERROR;

/* ICreateRestrictedErrorInfo followed by the methods versions 2 and 3 add */
typedef struct _RT_ERROR_CREATE_VTBL
{
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(RT_ERROR_CREATE *This, REFIID Iid, void **Object);
    ULONG (STDMETHODCALLTYPE *AddRef)(RT_ERROR_CREATE *This);
    ULONG (STDMETHODCALLTYPE *Release)(RT_ERROR_CREATE *This);
    HRESULT (STDMETHODCALLTYPE *SetErrorDetails)(RT_ERROR_CREATE *This, PCWSTR Description, HRESULT Error,
                                                 PCWSTR RestrictedDescription, PCWSTR CapabilitySid);
    HRESULT (STDMETHODCALLTYPE *CreateFromReference)(RT_ERROR_CREATE *This, PCWSTR Reference);
    HRESULT (STDMETHODCALLTYPE *SetLanguageExceptionErrorInfo)(RT_ERROR_CREATE *This, IUnknown *LanguageException);
    HRESULT (STDMETHODCALLTYPE *SetDestinationProcessId)(RT_ERROR_CREATE *This, DWORD ProcessId);
    HRESULT (STDMETHODCALLTYPE *SetPreviousRestrictedErrorInfo)(RT_ERROR_CREATE *This,
                                                                IRestrictedErrorInfo *Previous);
} RT_ERROR_CREATE_VTBL;

struct _RT_ERROR_CREATE
{
    const RT_ERROR_CREATE_VTBL *lpVtbl;
};

/* IErrorInfo followed by the one method its restricted propagation form adds */
typedef struct _RT_ERROR_INFO_VTBL
{
    IErrorInfoVtbl Base;
    HRESULT (STDMETHODCALLTYPE *GetPropagationFlags)(IErrorInfo *This, DWORD *Flags);
} RT_ERROR_INFO_VTBL;

/* ILanguageExceptionErrorInfo2 */
typedef struct _RT_LANGUAGE_ERROR_VTBL
{
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(RT_LANGUAGE_ERROR *This, REFIID Iid, void **Object);
    ULONG (STDMETHODCALLTYPE *AddRef)(RT_LANGUAGE_ERROR *This);
    ULONG (STDMETHODCALLTYPE *Release)(RT_LANGUAGE_ERROR *This);
    HRESULT (STDMETHODCALLTYPE *GetLanguageException)(RT_LANGUAGE_ERROR *This, IUnknown **LanguageException);
    HRESULT (STDMETHODCALLTYPE *GetPreviousLanguageExceptionErrorInfo)(RT_LANGUAGE_ERROR *This,
                                                                       RT_LANGUAGE_ERROR **Previous);
    HRESULT (STDMETHODCALLTYPE *CapturePropagationContext)(RT_LANGUAGE_ERROR *This, IUnknown *LanguageException);
    HRESULT (STDMETHODCALLTYPE *GetPropagationContextHead)(RT_LANGUAGE_ERROR *This, RT_LANGUAGE_ERROR **Head);
} RT_LANGUAGE_ERROR_VTBL;

struct _RT_LANGUAGE_ERROR
{
    const RT_LANGUAGE_ERROR_VTBL *lpVtbl;
};

/* CLSID_RestrictedErrorObject instance */
typedef struct _RT_ERROR_OBJECT
{
    RT_ERROR_CREATE Create;
    IRestrictedErrorInfo IRestrictedErrorInfo_iface;
    IErrorInfo IErrorInfo_iface;
    RT_LANGUAGE_ERROR Language;
    LONG RefCount;
    HRESULT Error;
    PWSTR Description;
    PWSTR RestrictedDescription;
    PWSTR CapabilitySid;
    PWSTR Reference;
    DWORD DestinationProcessId;
    USHORT PropagationCount;
    IUnknown *LanguageException;
    IUnknown *Previous;
    IUnknown *PropagationHead;
    USHORT OriginFrameCount;
    PVOID OriginFrames[24];
} RT_ERROR_OBJECT;

static const RT_ERROR_CREATE_VTBL RtErrorCreateVtbl;
static const IRestrictedErrorInfoVtbl RtErrorRestrictedVtbl;
static const RT_ERROR_INFO_VTBL RtErrorInfoVtbl;
static const RT_LANGUAGE_ERROR_VTBL RtErrorLanguageVtbl;

static
RT_ERROR_OBJECT *
RtErrorFromCreate(
    _In_ RT_ERROR_CREATE *This)
{
    return CONTAINING_RECORD(This, RT_ERROR_OBJECT, Create);
}

static
RT_ERROR_OBJECT *
RtErrorFromRestricted(
    _In_ IRestrictedErrorInfo *This)
{
    return CONTAINING_RECORD(This, RT_ERROR_OBJECT, IRestrictedErrorInfo_iface);
}

static
RT_ERROR_OBJECT *
RtErrorFromInfo(
    _In_ IErrorInfo *This)
{
    return CONTAINING_RECORD(This, RT_ERROR_OBJECT, IErrorInfo_iface);
}

static
RT_ERROR_OBJECT *
RtErrorFromLanguage(
    _In_ RT_LANGUAGE_ERROR *This)
{
    return CONTAINING_RECORD(This, RT_ERROR_OBJECT, Language);
}

static
SIZE_T
RtErrorLength(
    _In_opt_ PCWSTR String,
    _In_ SIZE_T Limit)
{
    SIZE_T Length = 0;

    if (!String)
        return 0;

    while (Length < Limit && String[Length])
        Length++;
    return Length;
}

/**
 * @brief
 * Copies the first Length characters of Source. A NULL Source gives a NULL copy.
 */
static
HRESULT
RtErrorDuplicate(
    _In_reads_opt_(Length) PCWSTR Source,
    _In_ SIZE_T Length,
    _Outptr_result_maybenull_ PWSTR *Copy)
{
    *Copy = NULL;
    if (!Source)
        return S_OK;

    *Copy = malloc((Length + 1) * sizeof(**Copy));
    if (!*Copy)
        return E_OUTOFMEMORY;

    CopyMemory(*Copy, Source, Length * sizeof(**Copy));
    (*Copy)[Length] = UNICODE_NULL;
    return S_OK;
}

static
VOID
RtErrorAssign(
    _Inout_ IUnknown **Slot,
    _In_opt_ IUnknown *Value)
{
    IUnknown *Old = *Slot;

    if (Value)
        IUnknown_AddRef(Value);
    *Slot = Value;
    if (Old)
        IUnknown_Release(Old);
}

static
HRESULT
RtErrorQuery(
    _In_ RT_ERROR_OBJECT *Object,
    _In_ REFIID Iid,
    _Outptr_ void **Result)
{
    *Result = NULL;

    if (IsEqualGUID(Iid, &IID_IUnknown) ||
        IsEqualGUID(Iid, &IID_ICreateRestrictedErrorInfo) ||
        IsEqualGUID(Iid, &IID_ICreateRestrictedErrorInfo2) ||
        IsEqualGUID(Iid, &IID_ICreateRestrictedErrorInfo3))
    {
        *Result = &Object->Create;
    }
    else if (IsEqualGUID(Iid, &IID_IRestrictedErrorInfo))
    {
        *Result = &Object->IRestrictedErrorInfo_iface;
    }
    else if (IsEqualGUID(Iid, &IID_IErrorInfo) ||
             IsEqualGUID(Iid, &IID_IRtErrorInfoPropagation))
    {
        *Result = &Object->IErrorInfo_iface;
    }
    else if (IsEqualGUID(Iid, &IID_ILanguageExceptionErrorInfo) ||
             IsEqualGUID(Iid, &IID_ILanguageExceptionErrorInfo2))
    {
        *Result = &Object->Language;
    }
    else
    {
        return E_NOINTERFACE;
    }

    InterlockedIncrement(&Object->RefCount);
    return S_OK;
}

static
ULONG
RtErrorAddRef(
    _In_ RT_ERROR_OBJECT *Object)
{
    return InterlockedIncrement(&Object->RefCount);
}

static
ULONG
RtErrorRelease(
    _In_ RT_ERROR_OBJECT *Object)
{
    ULONG Count = InterlockedDecrement(&Object->RefCount);

    if (Count)
        return Count;

    free(Object->Description);
    free(Object->RestrictedDescription);
    free(Object->CapabilitySid);
    free(Object->Reference);
    if (Object->LanguageException)
        IUnknown_Release(Object->LanguageException);
    if (Object->Previous)
        IUnknown_Release(Object->Previous);
    if (Object->PropagationHead)
        IUnknown_Release(Object->PropagationHead);
    free(Object);
    return 0;
}

static
HRESULT
RtErrorAllocate(
    _Outptr_ RT_ERROR_OBJECT **Result)
{
    RT_ERROR_OBJECT *Object;

    *Result = NULL;
    Object = calloc(1, sizeof(*Object));
    if (!Object)
        return E_OUTOFMEMORY;

    Object->Create.lpVtbl = &RtErrorCreateVtbl;
    Object->IRestrictedErrorInfo_iface.lpVtbl = &RtErrorRestrictedVtbl;
    Object->IErrorInfo_iface.lpVtbl = &RtErrorInfoVtbl.Base;
    Object->Language.lpVtbl = &RtErrorLanguageVtbl;
    Object->RefCount = 1;

    /* Kept for the unhandled error report, as the stowed exception data is on Windows */
    Object->OriginFrameCount = RtlCaptureStackBackTrace(1, ARRAY_SIZE(Object->OriginFrames),
                                                        Object->OriginFrames, NULL);
    *Result = Object;
    return S_OK;
}

/**
 * @brief
 * Logs where one of our error objects was created.
 */
VOID
RtErrorTraceOrigin(
    _In_ IRestrictedErrorInfo *Info)
{
    RT_ERROR_CREATE *Create = NULL;
    RT_ERROR_OBJECT *Object;
    USHORT Index;

    if (FAILED(IRestrictedErrorInfo_QueryInterface(Info, &IID_ICreateRestrictedErrorInfo, (void **)&Create)))
        return;

    if (Create->lpVtbl == &RtErrorCreateVtbl)
    {
        Object = RtErrorFromCreate(Create);
        ERR("error %#lx was created at:\n", Object->Error);
        for (Index = 0; Index < Object->OriginFrameCount; Index++)
            RoTraceCodeAddress(Index, (ULONG_PTR)Object->OriginFrames[Index]);
    }

    Create->lpVtbl->Release(Create);
}

static
BOOLEAN
RtErrorUsesSetErrorInfo(VOID)
{
    if (RtErrorReportingFlags & RO_ERROR_REPORTING_SUPPRESSSETERRORINFO)
        return FALSE;

    return (RtErrorReportingFlags & RO_ERROR_REPORTING_USESETERRORINFO) || IsDebuggerPresent();
}

static HRESULT STDMETHODCALLTYPE
RtErrorCreate_QueryInterface(
    _In_ RT_ERROR_CREATE *This,
    _In_ REFIID Iid,
    _Outptr_ void **Object)
{
    return RtErrorQuery(RtErrorFromCreate(This), Iid, Object);
}

static ULONG STDMETHODCALLTYPE
RtErrorCreate_AddRef(
    _In_ RT_ERROR_CREATE *This)
{
    return RtErrorAddRef(RtErrorFromCreate(This));
}

static ULONG STDMETHODCALLTYPE
RtErrorCreate_Release(
    _In_ RT_ERROR_CREATE *This)
{
    return RtErrorRelease(RtErrorFromCreate(This));
}

static HRESULT STDMETHODCALLTYPE
RtErrorCreate_SetErrorDetails(
    _In_ RT_ERROR_CREATE *This,
    _In_opt_ PCWSTR Description,
    _In_ HRESULT Error,
    _In_opt_ PCWSTR RestrictedDescription,
    _In_opt_ PCWSTR CapabilitySid)
{
    RT_ERROR_OBJECT *Object = RtErrorFromCreate(This);
    SIZE_T DescriptionLength = RtErrorLength(Description, RT_ERROR_TEXT_MAX);
    SIZE_T RestrictedLength = RtErrorLength(RestrictedDescription, RT_ERROR_TEXT_MAX);
    PWSTR NewDescription = NULL;
    PWSTR NewRestricted = NULL;
    PWSTR NewSid = NULL;
    PWSTR Old;
    HRESULT hr;

    /* Only a failure that comes with both descriptions is recorded */
    if (SUCCEEDED(Error) || !DescriptionLength || !RestrictedLength)
        return E_INVALIDARG;

    hr = RtErrorDuplicate(Description, DescriptionLength, &NewDescription);
    if (SUCCEEDED(hr))
        hr = RtErrorDuplicate(RestrictedDescription, RestrictedLength, &NewRestricted);
    if (SUCCEEDED(hr))
        hr = RtErrorDuplicate(CapabilitySid, CapabilitySid ? wcslen(CapabilitySid) : 0, &NewSid);
    if (FAILED(hr))
    {
        free(NewDescription);
        free(NewRestricted);
        free(NewSid);
        return hr;
    }

    Old = Object->Description;
    Object->Description = NewDescription;
    free(Old);
    Old = Object->RestrictedDescription;
    Object->RestrictedDescription = NewRestricted;
    free(Old);
    Old = Object->CapabilitySid;
    Object->CapabilitySid = NewSid;
    free(Old);
    Object->Error = Error;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE
RtErrorCreate_CreateFromReference(
    _In_ RT_ERROR_CREATE *This,
    _In_opt_ PCWSTR Reference)
{
    RT_ERROR_OBJECT *Object = RtErrorFromCreate(This);
    HANDLE Section;
    HRESULT hr;

    free(Object->Reference);
    Object->Reference = NULL;
    hr = RtErrorDuplicate(Reference, RtErrorLength(Reference, RT_ERROR_REFERENCE_MAX), &Object->Reference);
    if (FAILED(hr))
        return hr;

    /* A reference names the section another process serialized its error into */
    Section = OpenFileMappingW(FILE_MAP_READ, FALSE, Object->Reference);
    if (!Section)
        return HRESULT_FROM_WIN32(GetLastError());

    FIXME("cannot read the error behind reference %s\n", debugstr_w(Object->Reference));
    CloseHandle(Section);
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE
RtErrorCreate_SetLanguageExceptionErrorInfo(
    _In_ RT_ERROR_CREATE *This,
    _In_opt_ IUnknown *LanguageException)
{
    RtErrorAssign(&RtErrorFromCreate(This)->LanguageException, LanguageException);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE
RtErrorCreate_SetDestinationProcessId(
    _In_ RT_ERROR_CREATE *This,
    _In_ DWORD ProcessId)
{
    RtErrorFromCreate(This)->DestinationProcessId = ProcessId;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE
RtErrorCreate_SetPreviousRestrictedErrorInfo(
    _In_ RT_ERROR_CREATE *This,
    _In_opt_ IRestrictedErrorInfo *Previous)
{
    RtErrorAssign(&RtErrorFromCreate(This)->Previous, (IUnknown *)Previous);
    return S_OK;
}

static const RT_ERROR_CREATE_VTBL RtErrorCreateVtbl =
{
    RtErrorCreate_QueryInterface,
    RtErrorCreate_AddRef,
    RtErrorCreate_Release,
    RtErrorCreate_SetErrorDetails,
    RtErrorCreate_CreateFromReference,
    RtErrorCreate_SetLanguageExceptionErrorInfo,
    RtErrorCreate_SetDestinationProcessId,
    RtErrorCreate_SetPreviousRestrictedErrorInfo
};

static HRESULT STDMETHODCALLTYPE
RtErrorRestricted_QueryInterface(
    _In_ IRestrictedErrorInfo *This,
    _In_ REFIID Iid,
    _Outptr_ void **Object)
{
    return RtErrorQuery(RtErrorFromRestricted(This), Iid, Object);
}

static ULONG STDMETHODCALLTYPE
RtErrorRestricted_AddRef(
    _In_ IRestrictedErrorInfo *This)
{
    return RtErrorAddRef(RtErrorFromRestricted(This));
}

static ULONG STDMETHODCALLTYPE
RtErrorRestricted_Release(
    _In_ IRestrictedErrorInfo *This)
{
    return RtErrorRelease(RtErrorFromRestricted(This));
}

static HRESULT STDMETHODCALLTYPE
RtErrorRestricted_GetErrorDetails(
    _In_ IRestrictedErrorInfo *This,
    _Out_ BSTR *Description,
    _Out_ HRESULT *Error,
    _Out_ BSTR *RestrictedDescription,
    _Out_ BSTR *CapabilitySid)
{
    RT_ERROR_OBJECT *Object = RtErrorFromRestricted(This);
    BSTR Text = NULL;
    BSTR Restricted = NULL;
    BSTR Sid = NULL;

    *Description = NULL;
    *Error = S_OK;
    *RestrictedDescription = NULL;
    *CapabilitySid = NULL;

    if ((Object->Description && !(Text = SysAllocString(Object->Description))) ||
        (Object->RestrictedDescription && !(Restricted = SysAllocString(Object->RestrictedDescription))) ||
        (Object->CapabilitySid && !(Sid = SysAllocString(Object->CapabilitySid))))
    {
        SysFreeString(Text);
        SysFreeString(Restricted);
        SysFreeString(Sid);
        return E_OUTOFMEMORY;
    }

    *Description = Text;
    *RestrictedDescription = Restricted;
    *CapabilitySid = Sid;
    *Error = Object->Error;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE
RtErrorRestricted_GetReference(
    _In_ IRestrictedErrorInfo *This,
    _Out_ BSTR *Reference)
{
    RT_ERROR_OBJECT *Object = RtErrorFromRestricted(This);

    *Reference = NULL;
    if (Object->Reference && !(*Reference = SysAllocString(Object->Reference)))
        return E_OUTOFMEMORY;
    return S_OK;
}

static const IRestrictedErrorInfoVtbl RtErrorRestrictedVtbl =
{
    RtErrorRestricted_QueryInterface,
    RtErrorRestricted_AddRef,
    RtErrorRestricted_Release,
    RtErrorRestricted_GetErrorDetails,
    RtErrorRestricted_GetReference
};

static HRESULT STDMETHODCALLTYPE
RtErrorInfo_QueryInterface(
    _In_ IErrorInfo *This,
    _In_ REFIID Iid,
    _Outptr_ void **Object)
{
    return RtErrorQuery(RtErrorFromInfo(This), Iid, Object);
}

static ULONG STDMETHODCALLTYPE
RtErrorInfo_AddRef(
    _In_ IErrorInfo *This)
{
    return RtErrorAddRef(RtErrorFromInfo(This));
}

static ULONG STDMETHODCALLTYPE
RtErrorInfo_Release(
    _In_ IErrorInfo *This)
{
    return RtErrorRelease(RtErrorFromInfo(This));
}

static HRESULT STDMETHODCALLTYPE
RtErrorInfo_GetGUID(
    _In_ IErrorInfo *This,
    _Out_ GUID *Guid)
{
    if (!Guid)
        return E_INVALIDARG;

    *Guid = GUID_NULL;
    return S_OK;
}

/* Source and help file are never set on a restricted error */
static HRESULT STDMETHODCALLTYPE
RtErrorInfo_GetEmptyString(
    _In_ IErrorInfo *This,
    _Out_ BSTR *Value)
{
    if (!Value)
        return E_INVALIDARG;

    *Value = NULL;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE
RtErrorInfo_GetDescription(
    _In_ IErrorInfo *This,
    _Out_ BSTR *Description)
{
    RT_ERROR_OBJECT *Object = RtErrorFromInfo(This);

    if (!Description)
        return E_INVALIDARG;

    *Description = NULL;
    if (Object->Description && !(*Description = SysAllocString(Object->Description)))
        return E_OUTOFMEMORY;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE
RtErrorInfo_GetHelpContext(
    _In_ IErrorInfo *This,
    _Out_ DWORD *HelpContext)
{
    if (!HelpContext)
        return E_INVALIDARG;

    *HelpContext = 0;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE
RtErrorInfo_GetPropagationFlags(
    _In_ IErrorInfo *This,
    _Out_ DWORD *Flags)
{
    *Flags = 0;
    return S_OK;
}

static const RT_ERROR_INFO_VTBL RtErrorInfoVtbl =
{
    {
        RtErrorInfo_QueryInterface,
        RtErrorInfo_AddRef,
        RtErrorInfo_Release,
        RtErrorInfo_GetGUID,
        RtErrorInfo_GetEmptyString,
        RtErrorInfo_GetDescription,
        RtErrorInfo_GetEmptyString,
        RtErrorInfo_GetHelpContext
    },
    RtErrorInfo_GetPropagationFlags
};

/**
 * @brief
 * Builds a new error from a failure code, its system message and a restricted message,
 * chained after Previous. Returns it as IRestrictedErrorInfo.
 */
static
HRESULT
RtErrorCreateChained(
    _In_ HRESULT Error,
    _In_opt_ PCWSTR RestrictedDescription,
    _In_opt_ IUnknown *LanguageException,
    _In_opt_ IUnknown *Previous,
    _Outptr_ IUnknown **Created)
{
    WCHAR Text[RT_ERROR_TEXT_MAX + 1] = { 0 };
    RT_ERROR_OBJECT *Object;
    HRESULT hr;

    *Created = NULL;
    if (!FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL, Error, 0,
                        Text, RT_ERROR_TEXT_MAX, NULL) &&
        !FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL,
                        RT_ERROR_FALLBACK_MESSAGE, 0, Text, RT_ERROR_TEXT_MAX, NULL))
    {
        Text[0] = UNICODE_NULL;
        hr = HRESULT_FROM_WIN32(GetLastError());
        if (FAILED(hr))
            return hr;
    }

    hr = RtErrorAllocate(&Object);
    if (FAILED(hr))
        return hr;

    if (!RestrictedDescription || !RestrictedDescription[0])
        RestrictedDescription = Text;

    hr = RtErrorCreate_SetErrorDetails(&Object->Create, Text, Error, RestrictedDescription, NULL);
    if (SUCCEEDED(hr))
    {
        RtErrorAssign(&Object->LanguageException, LanguageException);
        RtErrorAssign(&Object->Previous, Previous);
        hr = RtErrorQuery(Object, &IID_IRestrictedErrorInfo, (void **)Created);
    }

    RtErrorRelease(Object);
    return hr;
}

static HRESULT STDMETHODCALLTYPE
RtErrorLanguage_QueryInterface(
    _In_ RT_LANGUAGE_ERROR *This,
    _In_ REFIID Iid,
    _Outptr_ void **Object)
{
    return RtErrorQuery(RtErrorFromLanguage(This), Iid, Object);
}

static ULONG STDMETHODCALLTYPE
RtErrorLanguage_AddRef(
    _In_ RT_LANGUAGE_ERROR *This)
{
    return RtErrorAddRef(RtErrorFromLanguage(This));
}

static ULONG STDMETHODCALLTYPE
RtErrorLanguage_Release(
    _In_ RT_LANGUAGE_ERROR *This)
{
    return RtErrorRelease(RtErrorFromLanguage(This));
}

static HRESULT STDMETHODCALLTYPE
RtErrorLanguage_GetLanguageException(
    _In_ RT_LANGUAGE_ERROR *This,
    _Outptr_result_maybenull_ IUnknown **LanguageException)
{
    *LanguageException = RtErrorFromLanguage(This)->LanguageException;
    if (*LanguageException)
        IUnknown_AddRef(*LanguageException);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE
RtErrorLanguage_GetPreviousLanguageExceptionErrorInfo(
    _In_ RT_LANGUAGE_ERROR *This,
    _Outptr_result_maybenull_ RT_LANGUAGE_ERROR **Previous)
{
    IUnknown *Chained = RtErrorFromLanguage(This)->Previous;

    if (!Previous)
        return E_INVALIDARG;

    if (Chained)
        return IUnknown_QueryInterface(Chained, &IID_ILanguageExceptionErrorInfo2, (void **)Previous);

    *Previous = NULL;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE
RtErrorLanguage_CapturePropagationContext(
    _In_ RT_LANGUAGE_ERROR *This,
    _In_opt_ IUnknown *LanguageException)
{
    RT_ERROR_OBJECT *Object = RtErrorFromLanguage(This);
    PCWSTR Message;
    IUnknown *Created;
    HRESULT hr;

    /* Contexts are only kept while errors go to SetErrorInfo, and only so many */
    if (!RtErrorUsesSetErrorInfo() || Object->PropagationCount >= RT_ERROR_PROPAGATION_MAX)
        return S_OK;

    Message = Object->RestrictedDescription ? Object->RestrictedDescription : Object->Description;
    hr = RtErrorCreateChained(Object->Error, Message, LanguageException, Object->PropagationHead, &Created);
    if (FAILED(hr))
        return hr;

    /* The newest context becomes the head; it holds the older ones */
    if (Object->PropagationHead)
        IUnknown_Release(Object->PropagationHead);
    Object->PropagationHead = Created;
    Object->PropagationCount++;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE
RtErrorLanguage_GetPropagationContextHead(
    _In_ RT_LANGUAGE_ERROR *This,
    _Outptr_result_maybenull_ RT_LANGUAGE_ERROR **Head)
{
    IUnknown *First = RtErrorFromLanguage(This)->PropagationHead;
    HRESULT hr;

    if (!Head)
        return E_INVALIDARG;

    *Head = NULL;
    if (!First)
        return S_OK;

    hr = IUnknown_QueryInterface(First, &IID_ILanguageExceptionErrorInfo2, (void **)Head);
    return FAILED(hr) ? hr : S_OK;
}

static const RT_LANGUAGE_ERROR_VTBL RtErrorLanguageVtbl =
{
    RtErrorLanguage_QueryInterface,
    RtErrorLanguage_AddRef,
    RtErrorLanguage_Release,
    RtErrorLanguage_GetLanguageException,
    RtErrorLanguage_GetPreviousLanguageExceptionErrorInfo,
    RtErrorLanguage_CapturePropagationContext,
    RtErrorLanguage_GetPropagationContextHead
};

/**
 * @brief
 * Creates a CLSID_RestrictedErrorObject instance, the error object combase serves in process.
 */
HRESULT
RtCreateRestrictedErrorObject(
    _In_opt_ IUnknown *Outer,
    _In_ REFIID Iid,
    _Outptr_ void **Object)
{
    RT_ERROR_OBJECT *Error;
    HRESULT hr;

    *Object = NULL;
    if (Outer)
        return CLASS_E_NOAGGREGATION;

    hr = RtErrorAllocate(&Error);
    if (FAILED(hr))
        return hr;

    hr = RtErrorQuery(Error, Iid, Object);
    RtErrorRelease(Error);
    return hr;
}

/**
 * @brief
 * Accepts only error objects that can be created through ICreateRestrictedErrorInfo.
 */
static
HRESULT
RtErrorCheckObject(
    _In_ IRestrictedErrorInfo *Info)
{
    IUnknown *Create = NULL;
    HRESULT hr;

    hr = IRestrictedErrorInfo_QueryInterface(Info, &IID_ICreateRestrictedErrorInfo, (void **)&Create);
    if (Create)
        IUnknown_Release(Create);
    if (hr == E_NOINTERFACE)
    {
        RoOriginateErrorW(E_INVALIDARG, 0, L"pRestrictedErrorInfo");
        return E_INVALIDARG;
    }
    return hr;
}

/***********************************************************************
 *      GetRestrictedErrorInfo (combase.@)
 */
HRESULT
WINAPI
GetRestrictedErrorInfo(
    _Outptr_result_maybenull_ IRestrictedErrorInfo **Info)
{
    IRestrictedErrorInfo *Restricted = NULL;
    IErrorInfo *ErrorInfo = NULL;
    HRESULT hr;

    *Info = NULL;
    hr = GetErrorInfo(0, &ErrorInfo);
    if (ErrorInfo && SUCCEEDED(hr))
    {
        hr = IErrorInfo_QueryInterface(ErrorInfo, &IID_IRestrictedErrorInfo, (void **)&Restricted);

        /* A plain error info only means there is no restricted one */
        if (hr == E_NOINTERFACE)
            hr = S_FALSE;

        if (Restricted && SUCCEEDED(hr))
        {
            hr = RtErrorCheckObject(Restricted);
            if (hr == E_INVALIDARG)
            {
                hr = S_FALSE;
                IRestrictedErrorInfo_Release(Restricted);
                Restricted = NULL;
            }
        }

        if (Restricted && SUCCEEDED(hr))
        {
            *Info = Restricted;
            Restricted = NULL;
        }
    }

    if (Restricted)
        IRestrictedErrorInfo_Release(Restricted);
    if (ErrorInfo)
        IErrorInfo_Release(ErrorInfo);
    return hr;
}

/***********************************************************************
 *      SetRestrictedErrorInfo (combase.@)
 */
HRESULT
WINAPI
SetRestrictedErrorInfo(
    _In_opt_ IRestrictedErrorInfo *Info)
{
    IErrorInfo *ErrorInfo = NULL;
    HRESULT hr;

    if (Info)
    {
        hr = RtErrorCheckObject(Info);
        if (FAILED(hr))
            return hr;

        hr = IRestrictedErrorInfo_QueryInterface(Info, &IID_IErrorInfo, (void **)&ErrorInfo);
        if (FAILED(hr))
            return hr;
    }

    hr = SetErrorInfo(0, ErrorInfo);
    if (ErrorInfo)
        IErrorInfo_Release(ErrorInfo);
    return hr;
}
#else
/***********************************************************************
 *      GetRestrictedErrorInfo (combase.@)
 */
HRESULT WINAPI GetRestrictedErrorInfo(IRestrictedErrorInfo **info)
{
    FIXME( "(%p)\n", info );
    return E_NOTIMPL;
}

/***********************************************************************
 *      SetRestrictedErrorInfo (combase.@)
 */
HRESULT WINAPI SetRestrictedErrorInfo(IRestrictedErrorInfo *info)
{
    FIXME( "(%p)\n", info );
    return E_NOTIMPL;
}
#endif

#ifdef __REACTOS__
/* ILanguageExceptionTransform, which lets a language exception name the error it wraps */
static const GUID IID_ILanguageExceptionTransform =
    { 0xfeb5a271, 0xa6cd, 0x45ce, { 0x88, 0x0a, 0x69, 0x67, 0x06, 0xba, 0xdc, 0x65 } };

typedef struct _RT_LANGUAGE_TRANSFORM RT_LANGUAGE_TRANSFORM;

typedef struct _RT_LANGUAGE_TRANSFORM_VTBL
{
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(RT_LANGUAGE_TRANSFORM *This, REFIID Iid, void **Object);
    ULONG (STDMETHODCALLTYPE *AddRef)(RT_LANGUAGE_TRANSFORM *This);
    ULONG (STDMETHODCALLTYPE *Release)(RT_LANGUAGE_TRANSFORM *This);
    HRESULT (STDMETHODCALLTYPE *GetTransformedRestrictedErrorInfo)(RT_LANGUAGE_TRANSFORM *This,
                                                                   IRestrictedErrorInfo **Info);
} RT_LANGUAGE_TRANSFORM_VTBL;

struct _RT_LANGUAGE_TRANSFORM
{
    const RT_LANGUAGE_TRANSFORM_VTBL *lpVtbl;
};

/**
 * @brief
 * Gets the error a language exception says it was made from. Only one of our own
 * error objects can be chained, as on Windows.
 */
static
IUnknown *
RtErrorTransformedFrom(
    _In_ IUnknown *LanguageException)
{
    RT_LANGUAGE_TRANSFORM *Transform = NULL;
    IRestrictedErrorInfo *Info = NULL;
    RT_ERROR_CREATE *Create = NULL;
    BOOL Ours = FALSE;

    if (FAILED(IUnknown_QueryInterface(LanguageException, &IID_ILanguageExceptionTransform, (void **)&Transform)))
        return NULL;

    if (FAILED(Transform->lpVtbl->GetTransformedRestrictedErrorInfo(Transform, &Info)))
        Info = NULL;
    Transform->lpVtbl->Release(Transform);
    if (!Info)
        return NULL;

    if (SUCCEEDED(IRestrictedErrorInfo_QueryInterface(Info, &IID_ICreateRestrictedErrorInfo, (void **)&Create)))
    {
        Ours = (Create->lpVtbl == &RtErrorCreateVtbl);
        Create->lpVtbl->Release(Create);
    }
    if (!Ours)
    {
        IRestrictedErrorInfo_Release(Info);
        return NULL;
    }
    return (IUnknown *)Info;
}

/**
 * @brief
 * Records a failure, its message and the language exception that carries it as the
 * thread's restricted error when errors go to SetErrorInfo. Returns TRUE when stored.
 */
static
BOOL
RtErrorOriginate(
    _In_ HRESULT Error,
    _In_reads_opt_(Length) PCWSTR Message,
    _In_ SIZE_T Length,
    _In_opt_ IUnknown *LanguageException)
{
    WCHAR Text[RT_ERROR_TEXT_MAX + 1] = { 0 };
    IUnknown *Previous = NULL;
    IUnknown *Created;
    BOOL Stored = FALSE;

    if (SUCCEEDED(Error))
        return FALSE;

    if (Message)
        memcpy(Text, Message, min(Length, RT_ERROR_TEXT_MAX) * sizeof(*Text));

    TRACE("%#lx, %s, %p\n", Error, debugstr_w(Text), LanguageException);
    if (!RtErrorUsesSetErrorInfo())
        return FALSE;

    if (LanguageException)
        Previous = RtErrorTransformedFrom(LanguageException);

    if (SUCCEEDED(RtErrorCreateChained(Error, Text, LanguageException, Previous, &Created)))
    {
        Stored = SUCCEEDED(SetRestrictedErrorInfo((IRestrictedErrorInfo *)Created));
        IUnknown_Release(Created);
    }

    if (Previous)
        IUnknown_Release(Previous);
    return Stored;
}

/***********************************************************************
 *      RoOriginateLanguageException (combase.@)
 */
BOOL
WINAPI
RoOriginateLanguageException(
    _In_ HRESULT Error,
    _In_opt_ HSTRING Message,
    _In_opt_ IUnknown *LanguageException)
{
    UINT32 Length = 0;
    PCWSTR Buffer = WindowsGetStringRawBuffer(Message, &Length);

    return RtErrorOriginate(Error, Buffer, Length, LanguageException);
}

/***********************************************************************
 *      RoOriginateError (combase.@)
 */
BOOL
WINAPI
RoOriginateError(
    _In_ HRESULT Error,
    _In_opt_ HSTRING Message)
{
    UINT32 Length = 0;
    PCWSTR Buffer = WindowsGetStringRawBuffer(Message, &Length);

    return RtErrorOriginate(Error, Buffer, Length, NULL);
}

/***********************************************************************
 *      RoOriginateErrorW (combase.@)
 */
BOOL
WINAPI
RoOriginateErrorW(
    _In_ HRESULT Error,
    _In_ UINT MaxLength,
    _In_reads_opt_(MaxLength) PCWSTR Message)
{
    SIZE_T Length = RtErrorLength(Message, MaxLength ? MaxLength : RT_ERROR_TEXT_MAX);

    return RtErrorOriginate(Error, Message, Length, NULL);
}

/***********************************************************************
 *      RoGetMatchingRestrictedErrorInfo (combase.@)
 */
HRESULT
WINAPI
RoGetMatchingRestrictedErrorInfo(
    _In_ HRESULT Expected,
    _Outptr_ IRestrictedErrorInfo **Info)
{
    IRestrictedErrorInfo *Current = NULL;
    BSTR Description = NULL;
    BSTR Restricted = NULL;
    BSTR Sid = NULL;
    HRESULT Error = S_OK;
    HRESULT hr;

    *Info = NULL;

    hr = GetRestrictedErrorInfo(&Current);
    if (FAILED(hr))
        return hr;

    /* A stored error for another failure is dropped and a new one originated */
    if (Current)
    {
        hr = IRestrictedErrorInfo_GetErrorDetails(Current, &Description, &Error, &Restricted, &Sid);
        SysFreeString(Description);
        SysFreeString(Restricted);
        SysFreeString(Sid);
        if (FAILED(hr) || Error != Expected)
        {
            IRestrictedErrorInfo_Release(Current);
            Current = NULL;
        }
    }

    if (!Current)
    {
        RoOriginateError(Expected, NULL);
        hr = GetRestrictedErrorInfo(&Current);
        if (FAILED(hr))
            return hr;
        if (!Current)
            return E_UNEXPECTED;
    }

    *Info = Current;
    return hr;
}
#else
/***********************************************************************
 *      RoOriginateLanguageException (combase.@)
 */
BOOL WINAPI RoOriginateLanguageException(HRESULT error, HSTRING message, IUnknown *language_exception)
{
    FIXME("%#lx, %s, %p: stub\n", error, debugstr_hstring(message), language_exception);
    return FALSE;
}

/***********************************************************************
 *      RoOriginateError (combase.@)
 */
BOOL WINAPI RoOriginateError(HRESULT error, HSTRING message)
{
    FIXME("%#lx, %s: stub\n", error, debugstr_hstring(message));
    return FALSE;
}

/***********************************************************************
 *      RoOriginateErrorW (combase.@)
 */
BOOL WINAPI RoOriginateErrorW(HRESULT error, UINT max_len, const WCHAR *message)
{
    FIXME("%#lx, %u, %p: stub\n", error, max_len, message);
    return FALSE;
}
#endif

/***********************************************************************
 *      RoSetErrorReportingFlags (combase.@)
 */
HRESULT WINAPI RoSetErrorReportingFlags(UINT32 flags)
{
#ifdef __REACTOS__
    const UINT32 Known = RO_ERROR_REPORTING_SUPPRESSEXCEPTIONS | RO_ERROR_REPORTING_FORCEEXCEPTIONS |
                         RO_ERROR_REPORTING_USESETERRORINFO | RO_ERROR_REPORTING_SUPPRESSSETERRORINFO;

    if (flags & ~Known)
        return E_INVALIDARG;

    RtErrorReportingFlags = flags;
    return S_OK;
#else
    FIXME("(%08x): stub\n", flags);
    return S_OK;
#endif
}

/***********************************************************************
 *      CleanupTlsOleState (combase.@)
 */
void WINAPI CleanupTlsOleState(void *unknown)
{
    FIXME("(%p): stub\n", unknown);
}

/***********************************************************************
 *      DllGetActivationFactory (combase.@)
 */
HRESULT WINAPI DllGetActivationFactory(HSTRING classid, IActivationFactory **factory)
{
#ifdef __REACTOS__
    BOOL has_null = FALSE;

    TRACE("(%s, %p)\n", debugstr_hstring(classid), factory);

    *factory = NULL;
    if (!WindowsGetStringLen(classid) ||
        FAILED(WindowsStringHasEmbeddedNull(classid, &has_null)) || has_null)
    {
        RoOriginateErrorW(E_INVALIDARG, 18, L"activatibleClassId");
        return E_INVALIDARG;
    }

    if (!wcscmp(WindowsGetStringRawBuffer(classid, NULL), L"Windows.Foundation.Diagnostics.AsyncCausalityTracer"))
        return RtGetCausalityFactory(factory);

    RoOriginateError(CLASS_E_CLASSNOTAVAILABLE, classid);
    return CLASS_E_CLASSNOTAVAILABLE;
#else
    FIXME("(%s, %p): stub\n", debugstr_hstring(classid), factory);

    return REGDB_E_CLASSNOTREG;
#endif
}
