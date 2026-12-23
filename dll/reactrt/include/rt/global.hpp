/*
 * PROJECT:     ReactOS Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     References held in the global interface table
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <memory>
#include <objbase.h>
#include <objidl.h>
#include <rt/comptr.hpp>

namespace rt
{
    /* A registration in the global interface table, revoked when the last copy goes */
    class GlobalCookie
    {
    public:
        explicit GlobalCookie(
            DWORD Cookie) noexcept : m_Cookie(Cookie)
        {
        }

        GlobalCookie(const GlobalCookie &) = delete;
        GlobalCookie &operator=(const GlobalCookie &) = delete;

        ~GlobalCookie()
        {
            if (ComPtr<IGlobalInterfaceTable> Table = Open())
                Table->RevokeInterfaceFromGlobal(m_Cookie);
        }

        static ComPtr<IGlobalInterfaceTable>
        Open() noexcept
        {
            ComPtr<IGlobalInterfaceTable> Table;
            CoCreateInstance(CLSID_StdGlobalInterfaceTable, nullptr, CLSCTX_INPROC_SERVER, IID_IGlobalInterfaceTable, Table.PutVoid());
            return Table;
        }

        DWORD Value() const noexcept { return m_Cookie; }

    private:
        DWORD m_Cookie;
    };

    /* An interface any apartment can use: each Get hands out the object or a proxy for the caller's apartment */
    template <class I>
    class GlobalPtr
    {
    public:
        HRESULT
        Register(
            I *Object) noexcept
        {
            m_Cookie.reset();
            if (!Object)
                return S_OK;

            ComPtr<IGlobalInterfaceTable> Table = GlobalCookie::Open();
            DWORD Cookie = 0;
            if (!Table)
                return E_NOINTERFACE;
            const HRESULT Status = Table->RegisterInterfaceInGlobal(Object, __uuidof(I), &Cookie);
            if (FAILED(Status))
                return Status;
            try
            {
                m_Cookie = std::make_shared<GlobalCookie>(Cookie);
            }
            catch (...)
            {
                Table->RevokeInterfaceFromGlobal(Cookie);
                return E_OUTOFMEMORY;
            }
            return S_OK;
        }

        ComPtr<I>
        Get() const noexcept
        {
            ComPtr<I> Object;
            if (!m_Cookie)
                return Object;
            if (ComPtr<IGlobalInterfaceTable> Table = GlobalCookie::Open())
                Table->GetInterfaceFromGlobal(m_Cookie->Value(), __uuidof(I), Object.PutVoid());
            return Object;
        }

        void Reset() noexcept { m_Cookie.reset(); }
        explicit operator bool() const noexcept { return m_Cookie != nullptr; }

    private:
        std::shared_ptr<GlobalCookie> m_Cookie;
    };
}
