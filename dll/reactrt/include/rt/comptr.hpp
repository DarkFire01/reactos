/*
 * PROJECT:     ReactOS Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Owning pointer for COM and Windows Runtime interfaces
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <utility>
#include <unknwn.h>

namespace rt
{
    template <class T>
    class ComPtr
    {
    public:
        ComPtr() noexcept = default;

        ComPtr(
            std::nullptr_t) noexcept
        {
        }

        /* Adds a reference; use Attach to take one the caller already owns */
        ComPtr(
            T *Pointer) noexcept : m_Pointer(Pointer)
        {
            if (m_Pointer)
                m_Pointer->AddRef();
        }

        ComPtr(
            const ComPtr &Other) noexcept : ComPtr(Other.m_Pointer)
        {
        }

        ComPtr(
            ComPtr &&Other) noexcept : m_Pointer(std::exchange(Other.m_Pointer, nullptr))
        {
        }

        template <class U>
            requires std::is_convertible_v<U *, T *>
        ComPtr(
            const ComPtr<U> &Other) noexcept : ComPtr(Other.Get())
        {
        }

        ~ComPtr()
        {
            Reset();
        }

        ComPtr &
        operator=(
            ComPtr Other) noexcept
        {
            std::swap(m_Pointer, Other.m_Pointer);
            return *this;
        }

        T *operator->() const noexcept { return m_Pointer; }
        T &operator*() const noexcept { return *m_Pointer; }
        explicit operator bool() const noexcept { return m_Pointer != nullptr; }
        T *Get() const noexcept { return m_Pointer; }

        /* Releases what is held and hands out the slot for an [out] parameter */
        T **
        Put() noexcept
        {
            Reset();
            return &m_Pointer;
        }

        void **
        PutVoid() noexcept
        {
            return reinterpret_cast<void **>(Put());
        }

        T *
        Detach() noexcept
        {
            return std::exchange(m_Pointer, nullptr);
        }

        void
        Attach(
            T *Pointer) noexcept
        {
            Reset();
            m_Pointer = Pointer;
        }

        void
        Reset() noexcept
        {
            if (T *Old = std::exchange(m_Pointer, nullptr))
                Old->Release();
        }

        /* Copies a new reference out, as an [out] parameter expects */
        HRESULT
        CopyTo(
            T **Out) const noexcept
        {
            if (!Out)
                return E_POINTER;
            *Out = m_Pointer;
            if (m_Pointer)
                m_Pointer->AddRef();
            return S_OK;
        }

        template <class U>
        HRESULT
        As(
            ComPtr<U> &Out) const noexcept
        {
            return m_Pointer->QueryInterface(__uuidof(U), Out.PutVoid());
        }

        template <class U>
        ComPtr<U>
        TryAs() const noexcept
        {
            ComPtr<U> Result;
            if (m_Pointer)
                m_Pointer->QueryInterface(__uuidof(U), Result.PutVoid());
            return Result;
        }

        friend bool
        operator==(
            const ComPtr &Left,
            const ComPtr &Right) noexcept
        {
            return Left.m_Pointer == Right.m_Pointer;
        }

    private:
        T *m_Pointer = nullptr;
    };

    template <class T>
    ComPtr<T>
    Adopt(
        T *Pointer) noexcept
    {
        ComPtr<T> Result;
        Result.Attach(Pointer);
        return Result;
    }
}
