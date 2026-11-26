/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Kernel safe unique_ptr for the WIL subset
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <wil/wistd_type_traits.h>

namespace wistd
{

template<typename T>
struct default_delete
{
    constexpr default_delete() noexcept = default;

    template<typename U, typename = enable_if_t<is_convertible<U *, T *>::value>>
    default_delete(
        _In_ default_delete<U> const &) noexcept
    {
    }

    void
    operator()(
        _In_opt_ T *Pointer) const noexcept
    {
        static_assert(sizeof(T) > 0, "default_delete cannot delete an incomplete type");
        delete Pointer;
    }
};

template<typename T>
struct default_delete<T[]>
{
    constexpr default_delete() noexcept = default;

    void
    operator()(
        _In_opt_ T *Pointer) const noexcept
    {
        static_assert(sizeof(T) > 0, "default_delete cannot delete an incomplete type");
        delete[] Pointer;
    }
};

namespace details
{

/* Keeps an empty deleter from taking space next to the pointer */
template<typename TPointer, typename TDeleter, bool Empty = __is_empty(TDeleter) && !__is_final(TDeleter)>
class unique_ptr_storage : private TDeleter
{
public:
    unique_ptr_storage() noexcept : m_ptr(nullptr) {}
    unique_ptr_storage(
        _In_ TPointer Pointer) noexcept : m_ptr(Pointer)
    {
    }

    template<typename D>
    unique_ptr_storage(
        _In_ TPointer Pointer,
        _Inout_ D &&Deleter) noexcept : TDeleter(wistd::forward<D>(Deleter)), m_ptr(Pointer)
    {
    }

    TDeleter &deleter() noexcept { return *this; }
    TDeleter const &deleter() const noexcept { return *this; }

    TPointer m_ptr;
};

template<typename TPointer, typename TDeleter>
class unique_ptr_storage<TPointer, TDeleter, false>
{
public:
    unique_ptr_storage() noexcept : m_ptr(nullptr), m_deleter() {}
    unique_ptr_storage(
        _In_ TPointer Pointer) noexcept : m_ptr(Pointer), m_deleter()
    {
    }

    template<typename D>
    unique_ptr_storage(
        _In_ TPointer Pointer,
        _Inout_ D &&Deleter) noexcept : m_ptr(Pointer), m_deleter(wistd::forward<D>(Deleter))
    {
    }

    TDeleter &deleter() noexcept { return m_deleter; }
    TDeleter const &deleter() const noexcept { return m_deleter; }

    TPointer m_ptr;
    TDeleter m_deleter;
};

} /* namespace details */

template<typename T, typename TDeleter = default_delete<T>>
class unique_ptr
{
public:
    typedef T *pointer;
    typedef T element_type;
    typedef TDeleter deleter_type;

    constexpr unique_ptr() noexcept {}
    constexpr unique_ptr(nullptr_t) noexcept {}
    explicit
    unique_ptr(
        _In_ pointer Pointer) noexcept : m_storage(Pointer)
    {
    }

    template<typename D>
    unique_ptr(
        _In_ pointer Pointer,
        _Inout_ D &&Deleter) noexcept : m_storage(Pointer, wistd::forward<D>(Deleter))
    {
    }

    unique_ptr(
        _Inout_ unique_ptr &&Other) noexcept : m_storage(Other.release(), wistd::forward<TDeleter>(Other.get_deleter()))
    {
    }

    template<typename U, typename E, typename = enable_if_t<is_convertible<U *, T *>::value && !is_array<U>::value>>
    unique_ptr(
        _Inout_ unique_ptr<U, E> &&Other) noexcept : m_storage(Other.release(), wistd::forward<E>(Other.get_deleter()))
    {
    }

    unique_ptr(unique_ptr const &) = delete;
    unique_ptr &operator=(unique_ptr const &) = delete;

    ~unique_ptr()
    {
        reset();
    }

    unique_ptr &
    operator=(
        _Inout_ unique_ptr &&Other) noexcept
    {
        reset(Other.release());
        m_storage.deleter() = wistd::forward<TDeleter>(Other.get_deleter());
        return *this;
    }

    template<typename U, typename E, typename = enable_if_t<is_convertible<U *, T *>::value && !is_array<U>::value>>
    unique_ptr &
    operator=(
        _Inout_ unique_ptr<U, E> &&Other) noexcept
    {
        reset(Other.release());
        m_storage.deleter() = wistd::forward<E>(Other.get_deleter());
        return *this;
    }

    unique_ptr &
    operator=(
        nullptr_t) noexcept
    {
        reset();
        return *this;
    }

    add_lvalue_reference_t<T> operator*() const { return *m_storage.m_ptr; }
    pointer operator->() const noexcept { return m_storage.m_ptr; }
    pointer get() const noexcept { return m_storage.m_ptr; }
    TDeleter &get_deleter() noexcept { return m_storage.deleter(); }
    TDeleter const &get_deleter() const noexcept { return m_storage.deleter(); }
    explicit operator bool() const noexcept { return m_storage.m_ptr != nullptr; }

    pointer
    release() noexcept
    {
        pointer old = m_storage.m_ptr;
        m_storage.m_ptr = nullptr;
        return old;
    }

    void
    reset(
        _In_opt_ pointer Pointer = nullptr) noexcept
    {
        pointer old = m_storage.m_ptr;
        m_storage.m_ptr = Pointer;
        if (old)
            m_storage.deleter()(old);
    }

    void
    swap(
        _Inout_ unique_ptr &Other) noexcept
    {
        pointer temp = m_storage.m_ptr;
        m_storage.m_ptr = Other.m_storage.m_ptr;
        Other.m_storage.m_ptr = temp;
    }

private:
    details::unique_ptr_storage<pointer, TDeleter> m_storage;
};

template<typename T, typename TDeleter>
class unique_ptr<T[], TDeleter>
{
public:
    typedef T *pointer;
    typedef T element_type;
    typedef TDeleter deleter_type;

    constexpr unique_ptr() noexcept {}
    constexpr unique_ptr(nullptr_t) noexcept {}
    explicit
    unique_ptr(
        _In_ pointer Pointer) noexcept : m_storage(Pointer)
    {
    }

    template<typename D>
    unique_ptr(
        _In_ pointer Pointer,
        _Inout_ D &&Deleter) noexcept : m_storage(Pointer, wistd::forward<D>(Deleter))
    {
    }

    unique_ptr(
        _Inout_ unique_ptr &&Other) noexcept : m_storage(Other.release(), wistd::forward<TDeleter>(Other.get_deleter()))
    {
    }
    unique_ptr(unique_ptr const &) = delete;
    unique_ptr &operator=(unique_ptr const &) = delete;

    ~unique_ptr()
    {
        reset();
    }

    unique_ptr &
    operator=(
        _Inout_ unique_ptr &&Other) noexcept
    {
        reset(Other.release());
        m_storage.deleter() = wistd::forward<TDeleter>(Other.get_deleter());
        return *this;
    }

    unique_ptr &
    operator=(
        nullptr_t) noexcept
    {
        reset();
        return *this;
    }

    T &
    operator[](
        _In_ size_t Index) const
    {
        return m_storage.m_ptr[Index];
    }
    pointer get() const noexcept { return m_storage.m_ptr; }
    TDeleter &get_deleter() noexcept { return m_storage.deleter(); }
    TDeleter const &get_deleter() const noexcept { return m_storage.deleter(); }
    explicit operator bool() const noexcept { return m_storage.m_ptr != nullptr; }

    pointer
    release() noexcept
    {
        pointer old = m_storage.m_ptr;
        m_storage.m_ptr = nullptr;
        return old;
    }

    void
    reset(
        _In_opt_ pointer Pointer = nullptr) noexcept
    {
        pointer old = m_storage.m_ptr;
        m_storage.m_ptr = Pointer;
        if (old)
            m_storage.deleter()(old);
    }

private:
    details::unique_ptr_storage<pointer, TDeleter> m_storage;
};

template<typename T, typename D>
bool
operator==(
    _In_ unique_ptr<T, D> const &Left,
    nullptr_t) noexcept
{
    return !Left;
}
template<typename T, typename D>
bool
operator==(
    nullptr_t,
    _In_ unique_ptr<T, D> const &Right) noexcept
{
    return !Right;
}
template<typename T, typename D>
bool
operator!=(
    _In_ unique_ptr<T, D> const &Left,
    nullptr_t) noexcept
{
    return static_cast<bool>(Left);
}
template<typename T, typename D>
bool
operator!=(
    nullptr_t,
    _In_ unique_ptr<T, D> const &Right) noexcept
{
    return static_cast<bool>(Right);
}

} /* namespace wistd */
