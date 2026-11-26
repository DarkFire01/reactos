/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     C++ object living in the context of a WDF object
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <KPtr.h>

/**
 * @brief
 * Base of a C++ object constructed in place in a WDF object context. The
 * destroy callback runs the destructor once the context was constructed.
 */
template<typename TWdfHandle,
         typename TObject,
         TObject *(*Accessor)(TWdfHandle),
         bool Correlated>
class CFxObject
{
public:
    TWdfHandle
    GetFxObject(VOID) const
    {
        return m_FxObject;
    }

    /* Hooks up the destroy callback that runs the destructor */
    static
    VOID
    _SetObjectAttributes(
        _Inout_ WDF_OBJECT_ATTRIBUTES *Attributes)
    {
        Attributes->EvtDestroyCallback = _OnDestroy;
    }

protected:
    explicit
    CFxObject(
        _In_ TWdfHandle FxObject) : m_FxObject(FxObject), m_Constructed(true)
    {
    }

    virtual
    ~CFxObject()
    {
    }

    virtual
    VOID
    OnCleanup(VOID)
    {
    }

    static
    VOID
    NTAPI
    _OnDestroy(
        _In_ WDFOBJECT Object)
    {
        CFxObject *object = Accessor(reinterpret_cast<TWdfHandle>(Object));

        /* A context that was never constructed has no handle stored */
        if (object->m_FxObject != nullptr)
            object->~CFxObject();
    }

private:
    TWdfHandle const m_FxObject;
    bool m_Constructed;
};

/* Deletes the WDF object behind a CFxObject */
struct CFxObjectDeleter
{
    template<typename TFxObject>
    VOID
    operator()(
        _In_ TFxObject *Object) const
    {
        WdfObjectDelete(Object->GetFxObject());
    }
};
