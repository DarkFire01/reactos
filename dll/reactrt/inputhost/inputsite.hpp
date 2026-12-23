/*
 * PROJECT:     ReactOS InputHost
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Input site interfaces shared by the input sites and the objects attached to them
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include "inputhost.hpp"

#include <cstddef>

/* combase ends the process with the error recorded; the SDK headers do not declare it */
extern "C"
VOID
WINAPI
RoFailFastWithErrorContext(
    _In_ HRESULT Error);

/* Windows.UI.Internal.Input.IInputSite: an identity with no members of its own */
struct __declspec(uuid("cfb32fa7-5399-5f3d-82ba-9641f106ffcd")) __declspec(novtable) IInputSite : IInspectable
{
};

/* A window message on its way to the objects of an input site */
struct DeliveryMessage
{
    HWND Window;
    UINT Message;
    WPARAM WParam;
    LPARAM LParam;
    ULONG_PTR Reserved[2];
    IUnknown *Handler;
    LRESULT Result;
    BOOLEAN Flag;
};

#ifdef _WIN64
static_assert(offsetof(DeliveryMessage, Handler) == 48, "delivery message layout");
static_assert(offsetof(DeliveryMessage, Result) == 56, "delivery message layout");
static_assert(sizeof(DeliveryMessage) == 72, "delivery message layout");
#endif

class MessageAdapter;

/* Takes the messages of a window an adapter is on, or of the site an object is attached to */
struct __declspec(uuid("c939cfaf-69cb-469f-9690-74d3f1d24c50")) __declspec(novtable) IMessageTarget : IUnknown
{
    virtual void STDMETHODCALLTYPE OnWindowAttached(_In_ MessageAdapter *Adapter, _In_ bool Subclassed) = 0;
    /* True when the message was handled and its Result holds the answer */
    virtual bool STDMETHODCALLTYPE OnWindowMessage_Callback(_Inout_ DeliveryMessage *Message) = 0;
    virtual void STDMETHODCALLTYPE OnWindowDestroyed(_In_ MessageAdapter *Adapter) = 0;
};

/* An input object attached to a site that cares which window the site is on */
struct __declspec(uuid("6293911a-f3dc-4b98-9f82-ea8896c4f731")) __declspec(novtable) IMessageObject : IUnknown
{
    virtual void STDMETHODCALLTYPE OnHwndUpdated_Callback(_In_opt_ HWND Window) = 0;
    virtual void STDMETHODCALLTYPE OnPreTranslateKeyboardMessage_Callback(_Inout_ DeliveryMessage *Message, _Out_ bool *Handled) = 0;
};

/* Visits an attached object; TRUE stops the walk */
typedef BOOLEAN(CALLBACK *PSITE_OBJECT_VISITOR)(_In_ IUnknown *Object, _In_opt_ PVOID Context);

/* Input objects of this module attach to a site through this */
struct __declspec(uuid("2cc67fbf-f13c-42fd-a89c-48ab226b12b8")) __declspec(novtable) ISitePrivate : IUnknown
{
    virtual void STDMETHODCALLTYPE AttachInputObject(_In_ IUnknown *Object) = 0;
    virtual void STDMETHODCALLTYPE DetachInputObject(_In_ IUnknown *Object) = 0;
    virtual void STDMETHODCALLTYPE ForEachAttachedObject(_In_ PSITE_OBJECT_VISITOR Visitor, _In_opt_ PVOID Context) = 0;
    virtual UINT64 STDMETHODCALLTYPE GetSiteId() = 0;
    virtual UINT32 STDMETHODCALLTYPE GetSiteIdNamespace() = 0;
    virtual IUnknown *STDMETHODCALLTYPE GetGestureRecognitionConfiguration() = 0;
    virtual bool STDMETHODCALLTYPE IsSiteThread() = 0;
};

/* A site whose input comes as messages of one window */
struct __declspec(uuid("4b989bab-5a81-422d-9843-804e340de338")) __declspec(novtable) IWindowSitePrivate : IUnknown
{
    virtual HWND STDMETHODCALLTYPE GetWindowHandle_NoLock() = 0;
    virtual UINT STDMETHODCALLTYPE GetViewInstanceId_NoLock() = 0;
};

/* Sent to an island site's window and passed on to its island's input site with WM_ACTIVATE */
#define IH_WM_ISLAND_FORWARD 0x0349

inline HRESULT
ClosedError() noexcept
{
    RoOriginateErrorW(RO_E_CLOSED, 0, L"The given object has already been closed / disposed and may no longer be used.");
    return RO_E_CLOSED;
}

template <class Derived>
class ClosablePart : public wf::IClosable
{
public:
    using RtInterface = wf::IClosable;

    STDMETHODIMP Close() override { return static_cast<Derived *>(this)->CloseSite(); }
};
