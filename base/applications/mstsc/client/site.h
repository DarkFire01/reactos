#pragma once

#include <windows.h>
#include <ocidl.h>
#include "mstsax.h"

class ClientSite : public IOleClientSite, public IOleInPlaceSite, public IDispatch
{
public:
    LONG References = 1;
    HWND Parent = NULL;
    BOOL Active = FALSE;
    BOOL Shown = FALSE;

    HRESULT
    STDMETHODCALLTYPE
    QueryInterface(
        _In_ REFIID Iid,
        _COM_Outptr_ void **Result)
    {
        if (!Result)
            return E_POINTER;
        if (Iid == IID_IUnknown || Iid == IID_IOleClientSite)
            *Result = static_cast<IOleClientSite *>(this);
        else if (Iid == IID_IOleWindow || Iid == IID_IOleInPlaceSite)
            *Result = static_cast<IOleInPlaceSite *>(this);
        else if (Iid == IID_IDispatch || Iid == __uuidof(IMsTscAxEvents))
            *Result = static_cast<IDispatch *>(this);
        else
        {
            *Result = NULL;
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }

    ULONG STDMETHODCALLTYPE AddRef()
    {
        return InterlockedIncrement(&References);
    }

    ULONG STDMETHODCALLTYPE Release()
    {
        return InterlockedDecrement(&References);
    }

    HRESULT
    STDMETHODCALLTYPE
    GetWindow(
        _Out_ HWND *Window)
    {
        *Window = Parent;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE ShowObject()
    {
        Shown = TRUE;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE CanInPlaceActivate()
    {
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnInPlaceActivate()
    {
        Active = TRUE;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE OnInPlaceDeactivate()
    {
        Active = FALSE;
        return S_OK;
    }

    HRESULT
    STDMETHODCALLTYPE
    GetWindowContext(
        _Out_ IOleInPlaceFrame **Frame,
        _Out_ IOleInPlaceUIWindow **Document,
        _Out_ LPRECT Bounds,
        _Out_ LPRECT Clip,
        _Inout_ OLEINPLACEFRAMEINFO *Info)
    {
        *Frame = NULL;
        *Document = NULL;
        Info->hwndFrame = Parent;
        GetClientRect(Parent, Bounds);
        *Clip = *Bounds;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE SaveObject()
    {
        return E_NOTIMPL;
    }

    HRESULT
    STDMETHODCALLTYPE
    GetMoniker(
        _In_ DWORD Assign,
        _In_ DWORD Which,
        _Out_ IMoniker **Moniker)
    {
        return E_NOTIMPL;
    }

    HRESULT
    STDMETHODCALLTYPE
    GetContainer(
        _Out_ IOleContainer **Container)
    {
        return E_NOTIMPL;
    }

    HRESULT
    STDMETHODCALLTYPE
    OnShowWindow(
        _In_ BOOL Show)
    {
        return E_NOTIMPL;
    }

    HRESULT STDMETHODCALLTYPE RequestNewObjectLayout()
    {
        return E_NOTIMPL;
    }

    HRESULT
    STDMETHODCALLTYPE
    ContextSensitiveHelp(
        _In_ BOOL Enter)
    {
        return E_NOTIMPL;
    }

    HRESULT STDMETHODCALLTYPE OnUIActivate()
    {
        return E_NOTIMPL;
    }

    HRESULT
    STDMETHODCALLTYPE
    Scroll(
        _In_ SIZE Size)
    {
        return E_NOTIMPL;
    }

    HRESULT
    STDMETHODCALLTYPE
    OnUIDeactivate(
        _In_ BOOL Undo)
    {
        return E_NOTIMPL;
    }

    HRESULT STDMETHODCALLTYPE DiscardUndoState()
    {
        return E_NOTIMPL;
    }

    HRESULT STDMETHODCALLTYPE DeactivateAndUndo()
    {
        return E_NOTIMPL;
    }

    HRESULT
    STDMETHODCALLTYPE
    OnPosRectChange(
        _In_ LPCRECT Bounds)
    {
        return E_NOTIMPL;
    }

    HRESULT
    STDMETHODCALLTYPE
    GetTypeInfoCount(
        _Out_ UINT *Count)
    {
        return E_NOTIMPL;
    }

    HRESULT
    STDMETHODCALLTYPE
    GetTypeInfo(
        _In_ UINT Index,
        _In_ LCID Locale,
        _Out_ ITypeInfo **Info)
    {
        return E_NOTIMPL;
    }

    HRESULT
    STDMETHODCALLTYPE
    GetIDsOfNames(
        _In_ REFIID Iid,
        _In_reads_(Count) LPOLESTR *Names,
        _In_ UINT Count,
        _In_ LCID Locale,
        _Out_writes_(Count) DISPID *Ids)
    {
        return E_NOTIMPL;
    }
};
