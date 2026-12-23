/*
 * PROJECT:     ReactOS Windows Runtime Types
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Windows.Foundation.MemoryBuffer and its references
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "wintypes.hpp"

namespace wss = ABI::Windows::Storage::Streams;
namespace wf = ABI::Windows::Foundation;
using Windows::Storage::Streams::IBufferByteAccess;
using Windows::Foundation::IMemoryBufferByteAccess;

namespace
{
    using ClosedHandler = wf::ITypedEventHandler<wf::IMemoryBufferReference *, IInspectable *>;

    /*
     * A view of a memory buffer's bytes. Closing it raises Closed once and lets go of the memory; closing
     * the memory buffer itself does not touch references made before.
     */
    class MemoryBufferReference final
        : public rt::Object<MemoryBufferReference, wf::IMemoryBufferReference, wf::IClosable, rt::Cloaked<IMemoryBufferByteAccess>>
    {
    public:
        static constexpr ULONG WeakReferenceSlot = 1;
        static const wchar_t *ClassName() { return L""; }

        MemoryBufferReference(
            wss::IBuffer *Buffer,
            bool Closed) noexcept : m_Closed(Closed)
        {
            if (!Closed)
                m_Buffer = Buffer;
        }

        /* A reference has no class of its own */
        STDMETHODIMP
        GetRuntimeClassName(
            HSTRING *Name) override
        {
            if (!Name)
                return E_POINTER;
            *Name = nullptr;
            return E_NOTIMPL;
        }

        STDMETHODIMP
        GetTrustLevel(
            TrustLevel *Level) override
        {
            UNREFERENCED_PARAMETER(Level);
            return E_NOTIMPL;
        }

        STDMETHODIMP
        get_Capacity(
            UINT32 *Capacity) override
        {
            if (!Capacity)
                return E_POINTER;
            *Capacity = 0;
            rt::ComPtr<wss::IBuffer> Buffer = Current();
            if (!Buffer)
                return S_OK;
            return Buffer->get_Capacity(Capacity);
        }

        STDMETHODIMP
        add_Closed(
            ClosedHandler *Handler,
            EventRegistrationToken *Token) override
        {
            if (!Handler)
                return E_POINTER;
            return m_ClosedEvent.Add(Handler, Token);
        }

        STDMETHODIMP
        remove_Closed(
            EventRegistrationToken Token) override
        {
            return m_ClosedEvent.Remove(Token);
        }

        STDMETHODIMP
        Close() override
        {
            rt::ComPtr<wss::IBuffer> Buffer;
            {
                std::scoped_lock Lock(m_Lock);
                if (m_Closed)
                    return S_OK;
                m_Closed = true;
                Buffer = std::move(m_Buffer);
            }
            m_ClosedEvent.Invoke(static_cast<wf::IMemoryBufferReference *>(this), static_cast<IInspectable *>(nullptr));
            return S_OK;
        }

        /* A closed reference hands out no memory, without failing */
        STDMETHODIMP
        GetBuffer(
            BYTE **Value,
            UINT32 *Capacity) override
        {
            if (!Value || !Capacity)
                return E_POINTER;
            *Value = nullptr;
            *Capacity = 0;
            rt::ComPtr<wss::IBuffer> Buffer = Current();
            if (!Buffer)
                return S_OK;

            rt::ComPtr<IBufferByteAccess> Access;
            HRESULT Status = Buffer.As(Access);
            if (SUCCEEDED(Status))
                Status = Access->Buffer(Value);
            if (SUCCEEDED(Status))
                Status = Buffer->get_Capacity(Capacity);
            return Status;
        }

        /* Dropping the last reference closes it, so Closed still fires */
        void
        FinalRelease()
        {
            Close();
        }

    private:
        rt::ComPtr<wss::IBuffer>
        Current()
        {
            std::scoped_lock Lock(m_Lock);
            return m_Closed ? nullptr : m_Buffer;
        }

        std::mutex m_Lock;
        rt::ComPtr<wss::IBuffer> m_Buffer;
        bool m_Closed;
        rt::EventSource<ClosedHandler> m_ClosedEvent{ rt::EventWrap::AgileReference };
    };

    class MemoryBuffer final : public rt::Object<MemoryBuffer, wf::IMemoryBuffer, wf::IClosable>
    {
    public:
        static constexpr ULONG WeakReferenceSlot = 1;
        static const wchar_t *ClassName() { return L"Windows.Foundation.MemoryBuffer"; }

        explicit MemoryBuffer(
            wss::IBuffer *Buffer) noexcept : m_Buffer(Buffer)
        {
        }

        STDMETHODIMP
        CreateReference(
            wf::IMemoryBufferReference **Reference) override
        {
            if (!Reference)
                return E_POINTER;
            std::scoped_lock Lock(m_Lock);
            return rt::MakeAs<wf::IMemoryBufferReference>(new (std::nothrow) MemoryBufferReference(m_Buffer.Get(), !m_Buffer), Reference);
        }

        STDMETHODIMP
        Close() override
        {
            std::scoped_lock Lock(m_Lock);
            m_Buffer.Reset();
            return S_OK;
        }

    private:
        std::mutex m_Lock;
        rt::ComPtr<wss::IBuffer> m_Buffer;
    };

    class MemoryBufferFactory final : public rt::ActivationFactory<MemoryBufferFactory, wf::IMemoryBufferFactory>
    {
    public:
        static const wchar_t *ClassName() { return L"Windows.Foundation.MemoryBuffer"; }

        STDMETHODIMP
        Create(
            UINT32 Capacity,
            wf::IMemoryBuffer **Value) override
        {
            if (!Value)
                return E_POINTER;
            *Value = nullptr;

            rt::ComPtr<wss::IBuffer> Buffer;
            const HRESULT Status = WtCreateBuffer(Capacity, true, Buffer.Put());
            if (FAILED(Status))
                return Status;
            return WtCreateMemoryBuffer(Buffer.Get(), Value);
        }
    };
}

HRESULT
WtCreateMemoryBuffer(
    _In_ wss::IBuffer *Buffer,
    _Outptr_ wf::IMemoryBuffer **Out) noexcept
{
    return rt::MakeAs<wf::IMemoryBuffer>(new (std::nothrow) MemoryBuffer(Buffer), Out);
}

HRESULT
WtCreateMemoryBufferFactory(
    IActivationFactory **Factory) noexcept
{
    return rt::CreateFactory<MemoryBufferFactory>(Factory);
}
