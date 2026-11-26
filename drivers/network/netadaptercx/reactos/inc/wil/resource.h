/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Kernel safe subset of WIL resource wrappers
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <wil/common.h>
#include <wil/wistd_memory.h>
#include <new.h>

namespace wil
{

/* Owns a resource value and closes it with a fixed function when replaced or destroyed */
template<typename TPointer,
         typename TCloseFn,
         TCloseFn CloseFn,
         typename TInvalid = TPointer,
         TInvalid Invalid = TInvalid()>
class unique_any
{
public:
    typedef TPointer pointer;
    typedef TPointer pointer_storage;

    unique_any() noexcept : m_ptr(Invalid) {}
    unique_any(decltype(nullptr)) noexcept : m_ptr(Invalid) {}

    explicit
    unique_any(
        _In_ pointer Pointer) noexcept : m_ptr(Pointer)
    {
    }

    unique_any(
        _Inout_ unique_any &&Other) noexcept : m_ptr(Other.release())
    {
    }

    unique_any(unique_any const &) = delete;
    unique_any &operator=(unique_any const &) = delete;

    ~unique_any()
    {
        reset();
    }

    unique_any &
    operator=(
        _Inout_ unique_any &&Other) noexcept
    {
        if (this != wistd::addressof(Other))
            reset(Other.release());

        return *this;
    }

    unique_any &
    operator=(
        decltype(nullptr)) noexcept
    {
        reset();
        return *this;
    }

    bool is_valid() const noexcept { return m_ptr != static_cast<pointer>(Invalid); }
    explicit operator bool() const noexcept { return is_valid(); }
    pointer get() const noexcept { return m_ptr; }

    pointer
    release() noexcept
    {
        pointer old = m_ptr;
        m_ptr = static_cast<pointer>(Invalid);
        return old;
    }

    void
    reset(
        _In_ pointer Pointer = static_cast<pointer>(Invalid)) noexcept
    {
        pointer old = m_ptr;
        m_ptr = Pointer;
        if (old != static_cast<pointer>(Invalid))
            CloseFn(old);
    }

    void
    reset(
        decltype(nullptr)) noexcept
    {
        reset();
    }

    /* Address of the storage for out parameters, the current value is closed first */
    pointer *
    put() noexcept
    {
        reset();
        return &m_ptr;
    }

    pointer *addressof() noexcept { return &m_ptr; }
    pointer *operator&() noexcept { return put(); }

    void
    swap(
        _Inout_ unique_any &Other) noexcept
    {
        pointer temp = m_ptr;
        m_ptr = Other.m_ptr;
        Other.m_ptr = temp;
    }

private:
    pointer m_ptr;
};

/* Deleter that forwards to a fixed function, used with unique_ptr */
template<typename TFn, TFn Fn>
struct function_deleter
{
    template<typename T>
    void
    operator()(
        _Frees_ptr_ T *Pointer) const
    {
        Fn(Pointer);
    }
};

struct empty_deleter
{
    template<typename T>
    void
    operator()(
        _In_ T const &) const
    {
    }
};

/* Array with a known element count, elements are destroyed by TElementDeleter */
template<typename T, typename TArrayDeleter, typename TElementDeleter = empty_deleter>
class unique_any_array_ptr
{
public:
    typedef T value_type;
    typedef size_t size_type;
    typedef T *pointer;
    typedef T *iterator;
    typedef T const *const_iterator;

    unique_any_array_ptr() noexcept = default;
    unique_any_array_ptr(decltype(nullptr)) noexcept {}

    unique_any_array_ptr(
        _In_ pointer Pointer,
        _In_ size_type Size) noexcept : m_ptr(Pointer), m_size(Size)
    {
    }

    unique_any_array_ptr(
        _Inout_ unique_any_array_ptr &&Other) noexcept : m_ptr(Other.m_ptr), m_size(Other.m_size)
    {
        Other.m_ptr = nullptr;
        Other.m_size = 0;
    }

    unique_any_array_ptr(unique_any_array_ptr const &) = delete;
    unique_any_array_ptr &operator=(unique_any_array_ptr const &) = delete;

    ~unique_any_array_ptr()
    {
        reset();
    }

    unique_any_array_ptr &
    operator=(
        _Inout_ unique_any_array_ptr &&Other) noexcept
    {
        if (this != wistd::addressof(Other))
        {
            reset();
            m_ptr = Other.m_ptr;
            m_size = Other.m_size;
            Other.m_ptr = nullptr;
            Other.m_size = 0;
        }

        return *this;
    }

    void
    reset() noexcept
    {
        if (m_ptr)
        {
            for (size_type i = 0; i < m_size; i++)
                TElementDeleter()(m_ptr[i]);

            TArrayDeleter()(m_ptr);
        }

        m_ptr = nullptr;
        m_size = 0;
    }

    pointer
    release() noexcept
    {
        pointer old = m_ptr;
        m_ptr = nullptr;
        m_size = 0;
        return old;
    }

    explicit operator bool() const noexcept { return m_ptr != nullptr; }
    bool empty() const noexcept { return m_size == 0; }
    size_type size() const noexcept { return m_size; }
    pointer get() const noexcept { return m_ptr; }
    pointer data() const noexcept { return m_ptr; }
    iterator begin() noexcept { return m_ptr; }
    iterator end() noexcept { return m_ptr + m_size; }
    const_iterator begin() const noexcept { return m_ptr; }
    const_iterator end() const noexcept { return m_ptr + m_size; }
    const_iterator cbegin() const noexcept { return m_ptr; }
    const_iterator cend() const noexcept { return m_ptr + m_size; }
    T &
    operator[](
        _In_ size_type Index) noexcept
    {
        return m_ptr[Index];
    }
    T const &
    operator[](
        _In_ size_type Index) const noexcept
    {
        return m_ptr[Index];
    }

private:
    pointer m_ptr = nullptr;
    size_type m_size = 0;
};

namespace details
{

template<typename TSmart>
class out_param_t
{
public:
    typedef typename TSmart::pointer pointer;

    explicit
    out_param_t(
        _Inout_ TSmart &Output) noexcept : m_wrapper(Output), m_raw(nullptr)
    {
    }

    out_param_t(
        _Inout_ out_param_t &&Other) noexcept : m_wrapper(Other.m_wrapper), m_raw(Other.m_raw)
    {
        Other.m_replace = false;
    }

    out_param_t(out_param_t const &) = delete;
    out_param_t &operator=(out_param_t const &) = delete;

    operator pointer *() noexcept
    {
        return &m_raw;
    }

    ~out_param_t()
    {
        if (m_replace)
            m_wrapper.reset(m_raw);
    }

private:
    TSmart &m_wrapper;
    pointer m_raw;
    bool m_replace = true;
};

template<typename T>
struct scope_exit_t
{
    explicit
    scope_exit_t(
        _Inout_ T &&Lambda) noexcept : m_lambda(wistd::move(Lambda))
    {
    }

    scope_exit_t(
        _Inout_ scope_exit_t &&Other) noexcept : m_lambda(wistd::move(Other.m_lambda)), m_active(Other.m_active)
    {
        Other.m_active = false;
    }

    scope_exit_t(scope_exit_t const &) = delete;
    scope_exit_t &operator=(scope_exit_t const &) = delete;

    ~scope_exit_t()
    {
        reset();
    }

    /* Runs the action now instead of at scope end */
    void
    reset() noexcept
    {
        if (m_active)
        {
            m_active = false;
            m_lambda();
        }
    }

    /* Drops the action without running it */
    void
    release() noexcept
    {
        m_active = false;
    }

private:
    T m_lambda;
    bool m_active = true;
};

} /* namespace details */

template<typename TSmart>
details::out_param_t<TSmart>
out_param(
    _Inout_ TSmart &Output) noexcept
{
    return details::out_param_t<TSmart>(Output);
}

template<typename T>
[[nodiscard]]
details::scope_exit_t<wistd::remove_reference_t<T>>
scope_exit(
    _Inout_ T &&Lambda) noexcept
{
    return details::scope_exit_t<wistd::remove_reference_t<T>>(wistd::forward<T>(Lambda));
}

template<typename T, typename... TArgs>
wistd::enable_if_t<!wistd::is_array<T>::value, wistd::unique_ptr<T>>
make_unique_nothrow(
    _In_ TArgs &&... Args)
{
    return wistd::unique_ptr<T>(new(std::nothrow) T(wistd::forward<TArgs>(Args)...));
}

template<typename T>
wistd::enable_if_t<wistd::is_array<T>::value, wistd::unique_ptr<T>>
make_unique_nothrow(
    _In_ size_t Size)
{
    typedef wistd::remove_extent_t<T> TElement;
    return wistd::unique_ptr<T>(new(std::nothrow) TElement[Size]());
}

#ifdef _NTDDK_

namespace details
{

FORCEINLINE
VOID
CloseKernelHandle(
    _In_ HANDLE Handle)
{
    ZwClose(Handle);
}

} /* namespace details */

typedef unique_any<HANDLE, decltype(&details::CloseKernelHandle), details::CloseKernelHandle> unique_kernel_handle;

#endif

#ifdef WDFAPI

namespace details
{

template<typename TWdfObject>
FORCEINLINE
VOID
DeleteWdfObject(
    _In_ TWdfObject Object)
{
    WdfObjectDelete(reinterpret_cast<WDFOBJECT>(Object));
}

FORCEINLINE
VOID
ReleaseWdfWaitLock(
    _In_ WDFWAITLOCK Lock)
{
    WdfWaitLockRelease(Lock);
}

FORCEINLINE
VOID
ReleaseWdfSpinLock(
    _In_ WDFSPINLOCK Lock)
{
    WdfSpinLockRelease(Lock);
}

} /* namespace details */

/* Deletes the WDF object when the wrapper goes away */
template<typename TWdfObject>
using unique_wdf_any = unique_any<TWdfObject, decltype(&details::DeleteWdfObject<TWdfObject>), &details::DeleteWdfObject<TWdfObject>>;

typedef unique_wdf_any<WDFOBJECT> unique_wdf_object;
typedef unique_wdf_any<WDFWORKITEM> unique_wdf_work_item;
typedef unique_wdf_any<WDFWAITLOCK> unique_wdf_wait_lock;
typedef unique_wdf_any<WDFSPINLOCK> unique_wdf_spin_lock;
typedef unique_wdf_any<WDFTIMER> unique_wdf_timer;
typedef unique_wdf_any<WDFMEMORY> unique_wdf_memory;
typedef unique_wdf_any<WDFKEY> unique_wdf_key;
typedef unique_wdf_any<WDFSTRING> unique_wdf_string;
typedef unique_wdf_any<WDFCOLLECTION> unique_wdf_collection;

typedef unique_any<WDFWAITLOCK, decltype(&details::ReleaseWdfWaitLock), details::ReleaseWdfWaitLock> wdf_wait_lock_release_scope_exit;
typedef unique_any<WDFSPINLOCK, decltype(&details::ReleaseWdfSpinLock), details::ReleaseWdfSpinLock> wdf_spin_lock_release_scope_exit;

[[nodiscard]]
inline
wdf_wait_lock_release_scope_exit
acquire_wdf_wait_lock(
    _In_ WDFWAITLOCK Lock) noexcept
{
    WdfWaitLockAcquire(Lock, nullptr);
    return wdf_wait_lock_release_scope_exit(Lock);
}

[[nodiscard]]
inline
wdf_spin_lock_release_scope_exit
acquire_wdf_spin_lock(
    _In_ WDFSPINLOCK Lock) noexcept
{
    WdfSpinLockAcquire(Lock);
    return wdf_spin_lock_release_scope_exit(Lock);
}

#endif

} /* namespace wil */
