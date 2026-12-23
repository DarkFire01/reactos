/*
 * PROJECT:     ReactOS Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Type mapping that widl's generic interface templates rely on
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#ifdef __cplusplus

/* widl places this include inside an extern "C" block */
extern "C++" {

namespace ABI {
namespace Windows {
namespace Foundation {
namespace Internal {

/* A runtime class argument is passed as its default interface; the pair keeps both */
template <class Logical, class Abi>
struct AggregateType
{
};

template <class T>
struct GetAbiType
{
    typedef T type;
};

template <class Logical, class Abi>
struct GetAbiType<AggregateType<Logical, Abi>>
{
    typedef Abi type;
};

template <class T>
struct GetLogicalType
{
    typedef T type;
};

template <class Logical, class Abi>
struct GetLogicalType<AggregateType<Logical, Abi>>
{
    typedef Logical type;
};

} /* namespace Internal */
} /* namespace Foundation */
} /* namespace Windows */
} /* namespace ABI */

} /* extern "C++" */

#endif /* __cplusplus */
