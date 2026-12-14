/*
 * PROJECT:     ReactOS COM Base
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Windows.Foundation.Diagnostics.AsyncCausalityTracer statics
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#define COBJMACROS
#include "objbase.h"
#include "roapi.h"
#include "roerrorapi.h"
#include "winstring.h"

#include "wine/debug.h"

WINE_DEFAULT_DEBUG_CHANNEL(combase);

static const GUID IID_IRtCausalityTracerStatics =
    { 0x50850b26, 0x267e, 0x451b, { 0xa8, 0x90, 0xab, 0x6a, 0x37, 0x02, 0x45, 0xee } };
static const GUID IID_IRtAgileObject =
    { 0x94ea2b94, 0xe9cc, 0x49e0, { 0xc0, 0xff, 0xee, 0x64, 0xca, 0x8f, 0x5b, 0x90 } };

/* Highest valid value of each Windows.Foundation.Diagnostics enum */
#define RT_CAUSALITY_LEVEL_MAX      2
#define RT_CAUSALITY_SOURCE_MAX     2
#define RT_CAUSALITY_WORK_MAX       2
#define RT_CAUSALITY_RELATION_MAX   4
#define RT_ASYNC_STATUS_FIRST_DONE  1
#define RT_ASYNC_STATUS_LAST_DONE   3

typedef struct _RT_EVENT_TOKEN
{
    INT64 Value;
} RT_EVENT_TOKEN;

typedef struct _RT_CAUSALITY_STATICS RT_CAUSALITY_STATICS;

typedef struct _RT_CAUSALITY_STATICS_VTBL
{
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(RT_CAUSALITY_STATICS *This, REFIID Iid, void **Object);
    ULONG (STDMETHODCALLTYPE *AddRef)(RT_CAUSALITY_STATICS *This);
    ULONG (STDMETHODCALLTYPE *Release)(RT_CAUSALITY_STATICS *This);
    HRESULT (STDMETHODCALLTYPE *GetIids)(RT_CAUSALITY_STATICS *This, ULONG *Count, IID **Iids);
    HRESULT (STDMETHODCALLTYPE *GetRuntimeClassName)(RT_CAUSALITY_STATICS *This, HSTRING *Name);
    HRESULT (STDMETHODCALLTYPE *GetTrustLevel)(RT_CAUSALITY_STATICS *This, TrustLevel *Level);
    HRESULT (STDMETHODCALLTYPE *TraceOperationCreation)(RT_CAUSALITY_STATICS *This, INT Level, INT Source,
                                                        GUID PlatformId, UINT64 OperationId,
                                                        HSTRING OperationName, UINT64 RelatedContext);
    HRESULT (STDMETHODCALLTYPE *TraceOperationCompletion)(RT_CAUSALITY_STATICS *This, INT Level, INT Source,
                                                          GUID PlatformId, UINT64 OperationId, INT Status);
    HRESULT (STDMETHODCALLTYPE *TraceOperationRelation)(RT_CAUSALITY_STATICS *This, INT Level, INT Source,
                                                        GUID PlatformId, UINT64 OperationId, INT Relation);
    HRESULT (STDMETHODCALLTYPE *TraceSynchronousWorkStart)(RT_CAUSALITY_STATICS *This, INT Level, INT Source,
                                                           GUID PlatformId, UINT64 OperationId, INT Work);
    HRESULT (STDMETHODCALLTYPE *TraceSynchronousWorkCompletion)(RT_CAUSALITY_STATICS *This, INT Level,
                                                                INT Source, INT Work);
    HRESULT (STDMETHODCALLTYPE *AddTracingStatusChanged)(RT_CAUSALITY_STATICS *This, IUnknown *Handler,
                                                         RT_EVENT_TOKEN *Token);
    HRESULT (STDMETHODCALLTYPE *RemoveTracingStatusChanged)(RT_CAUSALITY_STATICS *This, RT_EVENT_TOKEN Token);
} RT_CAUSALITY_STATICS_VTBL;

struct _RT_CAUSALITY_STATICS
{
    const RT_CAUSALITY_STATICS_VTBL *lpVtbl;
};

typedef struct _RT_CAUSALITY_FACTORY
{
    IActivationFactory IActivationFactory_iface;
    RT_CAUSALITY_STATICS Statics;
    IUnknown *Marshaler;
    SRWLOCK Lock;
    IUnknown **Handlers;
    ULONG HandlerCount;
    ULONG HandlerCapacity;
} RT_CAUSALITY_FACTORY;

static RT_CAUSALITY_FACTORY CausalityFactory;

static
BOOLEAN
RtCausalityInRange(
    _In_ INT Level,
    _In_ INT Source)
{
    return ((UINT)Level <= RT_CAUSALITY_LEVEL_MAX && (UINT)Source <= RT_CAUSALITY_SOURCE_MAX);
}

static
HRESULT
RtCausalityQuery(
    _In_ REFIID Iid,
    _Outptr_ void **Object)
{
    IUnknown *Marshaler;
    HRESULT hr;

    if (!Object)
        return E_POINTER;

    *Object = NULL;
    if (IsEqualGUID(Iid, &IID_IUnknown) ||
        IsEqualGUID(Iid, &IID_IInspectable) ||
        IsEqualGUID(Iid, &IID_IActivationFactory) ||
        IsEqualGUID(Iid, &IID_IRtAgileObject))
    {
        *Object = &CausalityFactory.IActivationFactory_iface;
        return S_OK;
    }

    if (IsEqualGUID(Iid, &IID_IRtCausalityTracerStatics))
    {
        *Object = &CausalityFactory.Statics;
        return S_OK;
    }

    if (!IsEqualGUID(Iid, &IID_IMarshal))
        return E_NOINTERFACE;

    Marshaler = InterlockedCompareExchangePointer((void **)&CausalityFactory.Marshaler, NULL, NULL);
    if (!Marshaler)
    {
        hr = CoCreateFreeThreadedMarshaler((IUnknown *)&CausalityFactory.IActivationFactory_iface, &Marshaler);
        if (FAILED(hr))
            return hr;

        if (InterlockedCompareExchangePointer((void **)&CausalityFactory.Marshaler, Marshaler, NULL))
        {
            IUnknown_Release(Marshaler);
            Marshaler = CausalityFactory.Marshaler;
        }
    }

    return IUnknown_QueryInterface(Marshaler, Iid, Object);
}

static
HRESULT
RtCausalityGetIids(
    _Out_ ULONG *Count,
    _Outptr_result_buffer_maybenull_(*Count) IID **Iids)
{
    IID *List;

    *Count = 0;
    *Iids = NULL;
    List = CoTaskMemAlloc(2 * sizeof(*List));
    if (!List)
        return E_OUTOFMEMORY;

    List[0] = IID_IActivationFactory;
    List[1] = IID_IRtCausalityTracerStatics;
    *Iids = List;
    *Count = 2;
    return S_OK;
}

static
HRESULT
RtCausalityClassName(
    _Out_ HSTRING *Name)
{
    *Name = NULL;
    return E_ILLEGAL_METHOD_CALL;
}

static HRESULT STDMETHODCALLTYPE
Factory_QueryInterface(
    _In_ IActivationFactory *This,
    _In_ REFIID Iid,
    _Outptr_ void **Object)
{
    return RtCausalityQuery(Iid, Object);
}

static ULONG STDMETHODCALLTYPE
Factory_AddRef(
    _In_ IActivationFactory *This)
{
    return 2;
}

static ULONG STDMETHODCALLTYPE
Factory_Release(
    _In_ IActivationFactory *This)
{
    return 1;
}

static HRESULT STDMETHODCALLTYPE
Factory_GetIids(
    _In_ IActivationFactory *This,
    _Out_ ULONG *Count,
    _Outptr_ IID **Iids)
{
    return RtCausalityGetIids(Count, Iids);
}

static HRESULT STDMETHODCALLTYPE
Factory_GetRuntimeClassName(
    _In_ IActivationFactory *This,
    _Out_ HSTRING *Name)
{
    return RtCausalityClassName(Name);
}

static HRESULT STDMETHODCALLTYPE
Factory_GetTrustLevel(
    _In_ IActivationFactory *This,
    _Out_ TrustLevel *Level)
{
    *Level = BaseTrust;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE
Factory_ActivateInstance(
    _In_ IActivationFactory *This,
    _Outptr_ IInspectable **Instance)
{
    return E_NOTIMPL;
}

static const IActivationFactoryVtbl CausalityFactoryVtbl =
{
    Factory_QueryInterface,
    Factory_AddRef,
    Factory_Release,
    Factory_GetIids,
    Factory_GetRuntimeClassName,
    Factory_GetTrustLevel,
    Factory_ActivateInstance,
};

static HRESULT STDMETHODCALLTYPE
Statics_QueryInterface(
    _In_ RT_CAUSALITY_STATICS *This,
    _In_ REFIID Iid,
    _Outptr_ void **Object)
{
    return RtCausalityQuery(Iid, Object);
}

static ULONG STDMETHODCALLTYPE
Statics_AddRef(
    _In_ RT_CAUSALITY_STATICS *This)
{
    return 2;
}

static ULONG STDMETHODCALLTYPE
Statics_Release(
    _In_ RT_CAUSALITY_STATICS *This)
{
    return 1;
}

static HRESULT STDMETHODCALLTYPE
Statics_GetIids(
    _In_ RT_CAUSALITY_STATICS *This,
    _Out_ ULONG *Count,
    _Outptr_ IID **Iids)
{
    return RtCausalityGetIids(Count, Iids);
}

static HRESULT STDMETHODCALLTYPE
Statics_GetRuntimeClassName(
    _In_ RT_CAUSALITY_STATICS *This,
    _Out_ HSTRING *Name)
{
    return RtCausalityClassName(Name);
}

static HRESULT STDMETHODCALLTYPE
Statics_GetTrustLevel(
    _In_ RT_CAUSALITY_STATICS *This,
    _Out_ TrustLevel *Level)
{
    *Level = BaseTrust;
    return S_OK;
}

/* No ETW consumer is ever enabled here, so a valid trace call records nothing */
static HRESULT STDMETHODCALLTYPE
Statics_TraceOperationCreation(
    _In_ RT_CAUSALITY_STATICS *This,
    _In_ INT Level,
    _In_ INT Source,
    _In_ GUID PlatformId,
    _In_ UINT64 OperationId,
    _In_opt_ HSTRING OperationName,
    _In_ UINT64 RelatedContext)
{
    BOOL HasNull = FALSE;

    if (FAILED(WindowsStringHasEmbeddedNull(OperationName, &HasNull)) || HasNull)
    {
        RoOriginateErrorW(E_INVALIDARG, 13, L"operationName");
        return E_INVALIDARG;
    }

    if (!RtCausalityInRange(Level, Source))
        return E_INVALIDARG;

    return S_OK;
}

static HRESULT STDMETHODCALLTYPE
Statics_TraceOperationCompletion(
    _In_ RT_CAUSALITY_STATICS *This,
    _In_ INT Level,
    _In_ INT Source,
    _In_ GUID PlatformId,
    _In_ UINT64 OperationId,
    _In_ INT Status)
{
    if (!RtCausalityInRange(Level, Source))
        return E_INVALIDARG;

    if (Status < RT_ASYNC_STATUS_FIRST_DONE || Status > RT_ASYNC_STATUS_LAST_DONE)
        return E_INVALIDARG;

    return S_OK;
}

static HRESULT STDMETHODCALLTYPE
Statics_TraceOperationRelation(
    _In_ RT_CAUSALITY_STATICS *This,
    _In_ INT Level,
    _In_ INT Source,
    _In_ GUID PlatformId,
    _In_ UINT64 OperationId,
    _In_ INT Relation)
{
    if (!RtCausalityInRange(Level, Source) || (UINT)Relation > RT_CAUSALITY_RELATION_MAX)
        return E_INVALIDARG;

    return S_OK;
}

static HRESULT STDMETHODCALLTYPE
Statics_TraceSynchronousWorkStart(
    _In_ RT_CAUSALITY_STATICS *This,
    _In_ INT Level,
    _In_ INT Source,
    _In_ GUID PlatformId,
    _In_ UINT64 OperationId,
    _In_ INT Work)
{
    if (!RtCausalityInRange(Level, Source) || (UINT)Work > RT_CAUSALITY_WORK_MAX)
        return E_INVALIDARG;

    return S_OK;
}

static HRESULT STDMETHODCALLTYPE
Statics_TraceSynchronousWorkCompletion(
    _In_ RT_CAUSALITY_STATICS *This,
    _In_ INT Level,
    _In_ INT Source,
    _In_ INT Work)
{
    if (!RtCausalityInRange(Level, Source) || (UINT)Work > RT_CAUSALITY_WORK_MAX)
        return E_INVALIDARG;

    return S_OK;
}

/* The handler pointer doubles as the registration token */
static HRESULT STDMETHODCALLTYPE
Statics_AddTracingStatusChanged(
    _In_ RT_CAUSALITY_STATICS *This,
    _In_opt_ IUnknown *Handler,
    _Out_ RT_EVENT_TOKEN *Token)
{
    IUnknown **Grown;
    ULONG Capacity;
    HRESULT hr = S_OK;

    if (!Handler)
        return E_INVALIDARG;
    if (!Token)
        return E_POINTER;

    AcquireSRWLockExclusive(&CausalityFactory.Lock);
    if (CausalityFactory.HandlerCount == CausalityFactory.HandlerCapacity)
    {
        Capacity = CausalityFactory.HandlerCapacity ? CausalityFactory.HandlerCapacity * 2 : 4;
        if (CausalityFactory.Handlers)
            Grown = HeapReAlloc(GetProcessHeap(), 0, CausalityFactory.Handlers, Capacity * sizeof(*Grown));
        else
            Grown = HeapAlloc(GetProcessHeap(), 0, Capacity * sizeof(*Grown));

        if (Grown)
        {
            CausalityFactory.Handlers = Grown;
            CausalityFactory.HandlerCapacity = Capacity;
        }
        else
        {
            hr = E_OUTOFMEMORY;
        }
    }

    if (SUCCEEDED(hr))
    {
        IUnknown_AddRef(Handler);
        CausalityFactory.Handlers[CausalityFactory.HandlerCount++] = Handler;
        Token->Value = (INT64)(INT_PTR)Handler;
    }
    ReleaseSRWLockExclusive(&CausalityFactory.Lock);

    return hr;
}

static HRESULT STDMETHODCALLTYPE
Statics_RemoveTracingStatusChanged(
    _In_ RT_CAUSALITY_STATICS *This,
    _In_ RT_EVENT_TOKEN Token)
{
    IUnknown *Removed = NULL;
    ULONG Index;

    AcquireSRWLockExclusive(&CausalityFactory.Lock);
    for (Index = 0; Index < CausalityFactory.HandlerCount; Index++)
    {
        if ((INT64)(INT_PTR)CausalityFactory.Handlers[Index] != Token.Value)
            continue;

        Removed = CausalityFactory.Handlers[Index];
        CausalityFactory.HandlerCount--;
        MoveMemory(&CausalityFactory.Handlers[Index],
                   &CausalityFactory.Handlers[Index + 1],
                   (CausalityFactory.HandlerCount - Index) * sizeof(*CausalityFactory.Handlers));
        break;
    }
    ReleaseSRWLockExclusive(&CausalityFactory.Lock);

    if (Removed)
        IUnknown_Release(Removed);

    return S_OK;
}

static const RT_CAUSALITY_STATICS_VTBL CausalityStaticsVtbl =
{
    Statics_QueryInterface,
    Statics_AddRef,
    Statics_Release,
    Statics_GetIids,
    Statics_GetRuntimeClassName,
    Statics_GetTrustLevel,
    Statics_TraceOperationCreation,
    Statics_TraceOperationCompletion,
    Statics_TraceOperationRelation,
    Statics_TraceSynchronousWorkStart,
    Statics_TraceSynchronousWorkCompletion,
    Statics_AddTracingStatusChanged,
    Statics_RemoveTracingStatusChanged,
};

static RT_CAUSALITY_FACTORY CausalityFactory =
{
    { &CausalityFactoryVtbl },
    { &CausalityStaticsVtbl },
    NULL,
    SRWLOCK_INIT,
    NULL,
    0,
    0,
};

/**
 * @brief Returns the factory of the class combase serves itself.
 */
HRESULT
RtGetCausalityFactory(
    _Outptr_ IActivationFactory **Factory)
{
    *Factory = &CausalityFactory.IActivationFactory_iface;
    return S_OK;
}
