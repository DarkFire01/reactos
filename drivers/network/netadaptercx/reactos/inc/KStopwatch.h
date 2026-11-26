/*
 * PROJECT:     ReactOS NetAdapterCx
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Elapsed time measurement
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

/* Stopwatch on the performance counter, results in microseconds */
class KStopwatch
{
public:
    VOID
    Start(VOID)
    {
        m_start = KeQueryPerformanceCounter(&m_frequency).QuadPart;
    }

    ULONG64
    Stop(VOID)
    {
        LONGLONG now = KeQueryPerformanceCounter(nullptr).QuadPart;

        if (m_frequency.QuadPart == 0)
            return 0;

        return static_cast<ULONG64>(now - m_start) * 1000000ULL / static_cast<ULONG64>(m_frequency.QuadPart);
    }

private:
    LONGLONG m_start = 0;
    LARGE_INTEGER m_frequency = {};
};

/* Cheaper stopwatch on the interrupt time, results in microseconds */
class KTickCounterStopwatch
{
public:
    VOID
    Start(VOID)
    {
        m_start = KeQueryInterruptTime();
    }

    ULONG64
    Stop(VOID)
    {
        return (KeQueryInterruptTime() - m_start) / 10;
    }

private:
    ULONG64 m_start = 0;
};
