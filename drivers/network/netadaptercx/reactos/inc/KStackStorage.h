/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Fixed capacity stack of free items
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <KArray.h>
#include <KPtr.h>

/**
 * @brief
 * Pool of items handed out last in, first out. The capacity is set with
 * resize, and the pool counts as full once every item is back.
 */
template<typename T>
class KStackPool : public NONPAGED_OBJECT<'Kspl'>
{
public:
    KStackPool() = default;

    NONPAGED
    bool
    resize(
        _In_ size_t Capacity)
    {
        if (Capacity < m_CurrentIndex)
            return false;

        return m_Stack.resize(Capacity);
    }

    NONPAGED
    size_t
    Size(VOID) const
    {
        return m_CurrentIndex;
    }

    NONPAGED
    size_t
    Capacity(VOID) const
    {
        return m_Stack.count();
    }

    NONPAGED
    bool
    IsEmpty(VOID) const
    {
        return m_CurrentIndex == 0;
    }

    NONPAGED
    bool
    IsFull(VOID) const
    {
        return m_CurrentIndex == m_Stack.count();
    }

    NONPAGED
    VOID
    PushToReturn(
        _In_ T Item)
    {
        NT_FRE_ASSERT(m_CurrentIndex < m_Stack.count());
        m_Stack[m_CurrentIndex] = Item;
        m_CurrentIndex++;
    }

    NONPAGED
    T
    PopToUse(VOID)
    {
        NT_FRE_ASSERT(m_CurrentIndex > 0);
        m_CurrentIndex--;
        return m_Stack[m_CurrentIndex];
    }

    /* Item stored at a slot, for pools whose items map one to one to buffers */
    NONPAGED
    T &
    operator[](
        _In_ size_t Index)
    {
        return m_Stack[Index];
    }

private:
    Rtl::KArray<T, NonPagedPoolNx> m_Stack;
    size_t m_CurrentIndex = 0;
};
