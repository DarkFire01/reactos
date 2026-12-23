/*
 * PROJECT:     ReactOS Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Activation factory table and the DLL entry point helpers
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <atomic>
#include <new>
#include <span>
#include <string_view>
#include <activation.h>
#include <rt/object.hpp>

namespace rt
{
    /*
     * A class the module activates. Its factory is made once and kept, as WRL modules do, unless Fresh
     * asks for a new one each time; the kept factory does not hold the module loaded.
     */
    struct ClassEntry
    {
        std::wstring_view Name;
        HRESULT (*Create)(IActivationFactory **Factory);
        bool Fresh = false;
        mutable std::atomic<IActivationFactory *> Kept{ nullptr };
    };

    template <class Factory>
    HRESULT
    CreateFactory(
        IActivationFactory **Out) noexcept
    {
        return MakeAs<IActivationFactory>(new (std::nothrow) Factory(), Out);
    }

    inline HRESULT
    GetActivationFactory(
        std::span<const ClassEntry> Classes,
        HSTRING ClassId,
        IActivationFactory **Factory) noexcept
    {
        if (!Factory)
            return E_POINTER;
        *Factory = nullptr;
        if (WindowsIsStringEmpty(ClassId) || HasEmbeddedNull(ClassId))
            return E_INVALIDARG;

        const std::wstring_view Name = View(ClassId);
        for (const ClassEntry &Entry : Classes)
        {
            if (Entry.Name != Name)
                continue;
            if (Entry.Fresh)
                return Entry.Create(Factory);

            IActivationFactory *Existing = Entry.Kept.load();
            if (!Existing)
            {
                IActivationFactory *Created = nullptr;
                const HRESULT Status = Entry.Create(&Created);
                if (FAILED(Status))
                    return Status;
                if (Entry.Kept.compare_exchange_strong(Existing, Created))
                {
                    ObjectCount.fetch_sub(1);
                    Existing = Created;
                }
                else
                {
                    Created->Release();
                }
            }
            Existing->AddRef();
            *Factory = Existing;
            return S_OK;
        }
        return CLASS_E_CLASSNOTAVAILABLE;
    }

    inline HRESULT
    CanUnloadNow() noexcept
    {
        return ObjectCount.load() == 0 ? S_OK : S_FALSE;
    }
}
