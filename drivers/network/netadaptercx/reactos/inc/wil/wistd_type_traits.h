/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Kernel safe subset of the WIL standard library replacements
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

namespace wistd
{

typedef decltype(nullptr) nullptr_t;
typedef decltype(sizeof(0)) size_t;

template<typename T, T Value>
struct integral_constant
{
    static constexpr T value = Value;
    typedef T value_type;
    typedef integral_constant type;

    constexpr operator value_type() const noexcept
    {
        return value;
    }

    constexpr value_type operator()() const noexcept
    {
        return value;
    }
};

template<bool Value>
using bool_constant = integral_constant<bool, Value>;

typedef bool_constant<true> true_type;
typedef bool_constant<false> false_type;

template<bool Condition, typename T = void>
struct enable_if
{
};

template<typename T>
struct enable_if<true, T>
{
    typedef T type;
};

template<bool Condition, typename T = void>
using enable_if_t = typename enable_if<Condition, T>::type;

template<bool Condition, typename TTrue, typename TFalse>
struct conditional
{
    typedef TTrue type;
};

template<typename TTrue, typename TFalse>
struct conditional<false, TTrue, TFalse>
{
    typedef TFalse type;
};

template<bool Condition, typename TTrue, typename TFalse>
using conditional_t = typename conditional<Condition, TTrue, TFalse>::type;

template<typename T, typename U>
struct is_same : false_type
{
};

template<typename T>
struct is_same<T, T> : true_type
{
};

template<typename T, typename U>
constexpr bool is_same_v = is_same<T, U>::value;

template<typename T> struct remove_const { typedef T type; };
template<typename T> struct remove_const<const T> { typedef T type; };
template<typename T> using remove_const_t = typename remove_const<T>::type;

template<typename T> struct remove_volatile { typedef T type; };
template<typename T> struct remove_volatile<volatile T> { typedef T type; };
template<typename T> using remove_volatile_t = typename remove_volatile<T>::type;

template<typename T> struct remove_cv { typedef remove_volatile_t<remove_const_t<T>> type; };
template<typename T> using remove_cv_t = typename remove_cv<T>::type;

template<typename T> struct remove_reference { typedef T type; };
template<typename T> struct remove_reference<T &> { typedef T type; };
template<typename T> struct remove_reference<T &&> { typedef T type; };
template<typename T> using remove_reference_t = typename remove_reference<T>::type;

template<typename T> struct remove_pointer { typedef T type; };
template<typename T> struct remove_pointer<T *> { typedef T type; };
template<typename T> struct remove_pointer<T * const> { typedef T type; };
template<typename T> struct remove_pointer<T * volatile> { typedef T type; };
template<typename T> struct remove_pointer<T * const volatile> { typedef T type; };
template<typename T> using remove_pointer_t = typename remove_pointer<T>::type;

template<typename T> struct remove_extent { typedef T type; };
template<typename T> struct remove_extent<T[]> { typedef T type; };
template<typename T, size_t N> struct remove_extent<T[N]> { typedef T type; };
template<typename T> using remove_extent_t = typename remove_extent<T>::type;

template<typename T> struct add_pointer { typedef remove_reference_t<T> *type; };
template<typename T> using add_pointer_t = typename add_pointer<T>::type;

template<typename T> struct add_lvalue_reference { typedef T &type; };
template<> struct add_lvalue_reference<void> { typedef void type; };
template<> struct add_lvalue_reference<void const> { typedef void const type; };
template<typename T> using add_lvalue_reference_t = typename add_lvalue_reference<T>::type;

template<typename T> struct is_const : false_type {};
template<typename T> struct is_const<const T> : true_type {};
template<typename T> constexpr bool is_const_v = is_const<T>::value;

template<typename T> struct is_void : is_same<void, remove_cv_t<T>> {};
template<typename T> constexpr bool is_void_v = is_void<T>::value;

template<typename T> struct is_array : false_type {};
template<typename T> struct is_array<T[]> : true_type {};
template<typename T, size_t N> struct is_array<T[N]> : true_type {};
template<typename T> constexpr bool is_array_v = is_array<T>::value;

template<typename T> struct is_lvalue_reference : false_type {};
template<typename T> struct is_lvalue_reference<T &> : true_type {};

template<typename T> struct is_reference : false_type {};
template<typename T> struct is_reference<T &> : true_type {};
template<typename T> struct is_reference<T &&> : true_type {};

namespace details
{
template<typename T> struct is_pointer_helper : false_type {};
template<typename T> struct is_pointer_helper<T *> : true_type {};
}

template<typename T> struct is_pointer : details::is_pointer_helper<remove_cv_t<T>> {};
template<typename T> constexpr bool is_pointer_v = is_pointer<T>::value;

template<typename T> struct is_function : bool_constant<!is_const<const T>::value && !is_reference<T>::value> {};

template<typename T> struct is_enum : bool_constant<__is_enum(T)> {};
template<typename T> constexpr bool is_enum_v = is_enum<T>::value;

template<typename T> struct is_class : bool_constant<__is_class(T)> {};
template<typename T> struct is_empty : bool_constant<__is_empty(T)> {};

template<typename T> struct is_trivially_destructible : bool_constant<__is_trivially_destructible(T)> {};
template<typename T> constexpr bool is_trivially_destructible_v = is_trivially_destructible<T>::value;

template<typename T, typename... TArgs>
struct is_trivially_constructible : bool_constant<__is_trivially_constructible(T, TArgs...)> {};

template<typename T> struct is_trivially_default_constructible : is_trivially_constructible<T> {};
template<typename T> constexpr bool is_trivially_default_constructible_v = is_trivially_default_constructible<T>::value;

template<typename T> struct is_trivially_copyable : bool_constant<__is_trivially_copyable(T)> {};
template<typename T> constexpr bool is_trivially_copyable_v = is_trivially_copyable<T>::value;

template<typename T, typename... TArgs>
struct is_constructible : bool_constant<__is_constructible(T, TArgs...)> {};

template<typename T> struct is_default_constructible : is_constructible<T> {};

template<typename TFrom, typename TTo>
struct is_convertible : bool_constant<__is_convertible_to(TFrom, TTo)> {};

template<typename TFrom, typename TTo>
constexpr bool is_convertible_v = is_convertible<TFrom, TTo>::value;

template<typename TBase, typename TDerived>
struct is_base_of : bool_constant<__is_base_of(TBase, TDerived)> {};

template<typename T> struct underlying_type { typedef __underlying_type(T) type; };
template<typename T> using underlying_type_t = typename underlying_type<T>::type;

template<typename T> struct decay
{
private:
    typedef remove_reference_t<T> U;

public:
    typedef conditional_t<is_array<U>::value,
                          remove_extent_t<U> *,
                          conditional_t<is_function<U>::value, add_pointer_t<U>, remove_cv_t<U>>> type;
};
template<typename T> using decay_t = typename decay<T>::type;

template<typename T>
constexpr
T &&
forward(
    _In_ remove_reference_t<T> &Value) noexcept
{
    return static_cast<T &&>(Value);
}

template<typename T>
constexpr
T &&
forward(
    _In_ remove_reference_t<T> &&Value) noexcept
{
    return static_cast<T &&>(Value);
}

template<typename T>
constexpr
remove_reference_t<T> &&
move(
    _In_ T &&Value) noexcept
{
    return static_cast<remove_reference_t<T> &&>(Value);
}

template<typename T>
constexpr
T *
addressof(
    _In_ T &Value) noexcept
{
    return __builtin_addressof(Value);
}

template<typename T>
T &&
declval() noexcept;

template<typename T>
void
swap_wil(
    _Inout_ T &Left,
    _Inout_ T &Right) noexcept
{
    T temp(wistd::move(Left));
    Left = wistd::move(Right);
    Right = wistd::move(temp);
}

template<typename T>
struct result_of;

template<typename TFn, typename... TArgs>
struct result_of<TFn(TArgs...)>
{
    typedef decltype(declval<TFn>()(declval<TArgs>()...)) type;
};

template<typename T>
using result_of_t = typename result_of<T>::type;

} /* namespace wistd */
