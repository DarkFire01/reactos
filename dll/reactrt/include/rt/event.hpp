/*
 * PROJECT:     ReactOS Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Event registration lists for runtime objects
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <atomic>
#include <mutex>
#include <vector>
#include <objbase.h>
#include <roapi.h>
#include <eventtoken.h>
#include <rt/comptr.hpp>
#include <rt/global.hpp>

namespace rt
{
    /* Tokens are unique within the process, so a token from one source never removes from another */
    inline std::atomic<__int64> NextEventToken{ 1 };

    /* How an event source holds on to its handlers */
    enum class EventWrap
    {
        /* Agile handlers as they are, others through an agile reference */
        Auto,
        /* Every handler as it is, for objects bound to one apartment */
        Direct,
        /* Every handler through an agile reference */
        AgileReference,
        /* Every handler through the global interface table */
        GlobalTable
    };

    template <class Delegate>
    class EventSource
    {
    public:
        explicit EventSource(
            EventWrap Wrap = EventWrap::Auto) noexcept : m_Wrap(Wrap)
        {
        }

        HRESULT
        Add(
            Delegate *Handler,
            EventRegistrationToken *Token)
        {
            if (!Handler || !Token)
                return E_INVALIDARG;

            Entry Item;
            const __int64 Assigned = NextEventToken.fetch_add(1);
            Item.Token = Assigned;

            const HRESULT Status = Hold(Handler, Item);
            if (FAILED(Status))
                return Status;

            try
            {
                std::scoped_lock Lock(m_Lock);
                m_Entries.push_back(std::move(Item));
            }
            catch (...)
            {
                return E_OUTOFMEMORY;
            }
            Token->value = Assigned;
            return S_OK;
        }

        /* Removing an unknown token succeeds, as Windows does */
        HRESULT
        Remove(
            EventRegistrationToken Token) noexcept
        {
            std::scoped_lock Lock(m_Lock);
            for (auto Where = m_Entries.begin(); Where != m_Entries.end(); ++Where)
            {
                if (Where->Token == Token.value)
                {
                    m_Entries.erase(Where);
                    break;
                }
            }
            return S_OK;
        }

        /* Calls every handler with the arguments, outside the lock, so handlers may add or remove themselves */
        template <class... Args>
        void
        Invoke(
            Args... Arguments)
        {
            InvokeReporting([](HRESULT) {}, Arguments...);
        }

        /* Invoke, handing what each handler returned to Report */
        template <class Reporter, class... Args>
        void
        InvokeReporting(
            Reporter &&Report,
            Args... Arguments)
        {
            std::vector<Entry> Snapshot;
            {
                std::scoped_lock Lock(m_Lock);
                Snapshot = m_Entries;
            }

            for (Entry &Item : Snapshot)
            {
                ComPtr<Delegate> Handler = Item.Direct;
                if (!Handler && Item.Reference)
                    Item.Reference->Resolve(__uuidof(Delegate), Handler.PutVoid());
                if (!Handler && Item.Global)
                    Handler = Item.Global.Get();
                if (!Handler)
                    continue;

                /* A handler that has gone away (its apartment ended) is dropped */
                const HRESULT Status = Handler->Invoke(Arguments...);
                if (Status == RPC_E_DISCONNECTED || Status == HRESULT_FROM_WIN32(RPC_S_SERVER_UNAVAILABLE))
                {
                    Remove(EventRegistrationToken{ Item.Token });
                }
                Report(Status);
            }
        }

        bool
        Empty() const
        {
            std::scoped_lock Lock(m_Lock);
            return m_Entries.empty();
        }

    private:
        struct Entry
        {
            __int64 Token = 0;
            ComPtr<Delegate> Direct;
            ComPtr<IAgileReference> Reference;
            GlobalPtr<Delegate> Global;
        };

        HRESULT
        Hold(
            Delegate *Handler,
            Entry &Item)
        {
            ComPtr<IAgileObject> Agile;
            switch (m_Wrap)
            {
                case EventWrap::Direct:
                    Item.Direct = Handler;
                    return S_OK;
                case EventWrap::Auto:
                    if (SUCCEEDED(Handler->QueryInterface(IID_IAgileObject, Agile.PutVoid())))
                    {
                        Item.Direct = Handler;
                        return S_OK;
                    }
                    [[fallthrough]];
                case EventWrap::AgileReference:
                    return RoGetAgileReference(AGILEREFERENCE_DEFAULT, __uuidof(Delegate), Handler, Item.Reference.Put());
                case EventWrap::GlobalTable:
                default:
                    return Item.Global.Register(Handler);
            }
        }

        const EventWrap m_Wrap;
        mutable std::mutex m_Lock;
        std::vector<Entry> m_Entries;
    };
}
