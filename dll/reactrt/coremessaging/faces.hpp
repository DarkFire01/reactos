/*
 * PROJECT:     ReactOS Core Messaging
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Helpers shared by the COM objects handed to callers
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include "cmcore.hpp"

namespace cm
{
    /* Private interface that unwraps a session or port object of this module */
    inline constexpr GUID IID_SessionImpl = { 0x3c0b7a52, 0x51e4, 0x4d6e, { 0x9a, 0x0e, 0x6b, 0x3f, 0x21, 0x58, 0x7d, 0x14 } };
    inline constexpr GUID IID_PortImpl = { 0x7e9d4c18, 0x0b2a, 0x4f83, { 0xb1, 0x47, 0x2d, 0x90, 0x6c, 0x15, 0xe8, 0x3a } };

    struct SessionImpl
    {
        Context *Owner;
        Gen Layout;
    };

    /* Reference counting shared by every object below */
    class FaceRefs
    {
    protected:
        virtual ~FaceRefs() = default;

        ULONG
        AddRefCore()
        {
            return static_cast<ULONG>(InterlockedIncrement(&m_Refs));
        }

        ULONG
        ReleaseCore()
        {
            const LONG Left = InterlockedDecrement(&m_Refs);
            if (Left == 0)
                delete this;
            return static_cast<ULONG>(Left);
        }

    private:
        volatile LONG m_Refs = 1;
    };

    #define CM_REFCOUNT \
        ULONG STDMETHODCALLTYPE AddRef() override { return AddRefCore(); } \
        ULONG STDMETHODCALLTYPE Release() override { return ReleaseCore(); }

    /* Takes the context lock and reports a context whose thread has ended */
    #define CM_ENTER(Owner, Layout) \
        Hold EnterGuard((Owner)->Guard()); \
        if ((Owner)->Stopped()) \
            return ObjectGone(Layout)

    template <class T>
    inline HRESULT
    Hand(
        _In_ T *Object,
        _Outptr_ T **Out)
    {
        *Out = Object;
        return S_OK;
    }

    HRESULT CreateLoopFace(_In_ Context *Owner, _In_ Gen Layout, _Outptr_ IUnknown **Out);
    HRESULT CreateInfoFace(_In_ Context *Owner, _In_ Gen Layout, _Outptr_ IUnknown **Out);
    HRESULT CreateTimerFace(_In_ Context *Owner, _In_ Gen Layout, _In_ ACTION_FN Callback, _In_opt_ void *Data, _Outptr_ IUnknown **Out);
    HRESULT CreateGroupFace(_In_ Context *Owner, _In_ std::function<HRESULT(bool *)> Handler, _In_ std::function<HRESULT()> CancelHandler, _In_ bool Batch, _Outptr_ IGroup **Out);
    /* Answers a QueryInterface for the session and its private side, which Windows serve from one object */
    HRESULT SessionInterface(_In_ Context *Owner, _In_ Gen Layout, _In_ REFIID Iid, _Outptr_ void **Out);
    HRESULT CreatePrivateFace(_In_ Context *Owner, _In_ Gen Layout, _Outptr_ IUnknown **Out);
    HRESULT CreateCoalescerFace(_In_ Context *Owner, _Outptr_ ICoalescerV1 **Out);

    /* Port creation shared by both layouts; lock held */
    HRESULT MakePort(_In_ Context *Owner, _In_opt_ PSECURITY_DESCRIPTOR Sd, _In_opt_ PCWSTR Name, _In_ UINT32 Kind, _Out_ Ref<Port> *Out);
    HRESULT OpenNamedPort(_In_ Context *Owner, _In_ PCWSTR Name, _In_ UINT32 Scope, _Out_ Ref<Port> *Out);

    /* Remote identities of the private interface; lock held */
    HRESULT AllocateRemote(_In_ Context *Owner, _In_ const ROUTE &Peer, _Out_ ROUTE *Route, _Out_ UINT64 *Control, _Out_ UINT64 *Handle);
    HRESULT FreeRemote(_In_ Context *Owner, _In_ UINT64 Handle, _In_ const ROUTE &Route);
    HRESULT ClaimRemote(_In_ Context *Owner, _In_ const ROUTE &Route, _In_ const ROUTE &Peer, _In_ HANDLER_FN Handler, _In_opt_ void *Data, _Out_ Endpoint **Made);
}
