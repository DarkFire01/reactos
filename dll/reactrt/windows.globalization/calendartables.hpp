/*
 * PROJECT:     ReactOS Windows.Globalization
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Astronomical and tabular calendar data shared by the calendar engines
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

/* All days are fixed days, day 0 being 0001-01-01 */

/* Chinese years count from the epoch, 1 being 2637 BC; 4538 is 1901 and 4737 is 2100 */
#define GL_CHINESE_FIRST_YEAR   4538
#define GL_CHINESE_LAST_YEAR    4737

/* Supported Umm al-Qura years */
#define GL_UMALQURA_FIRST_YEAR  1318
#define GL_UMALQURA_LAST_YEAR   1500

/* Solar Hijri years 1 to 9378 cover 0622 to 9999 */
#define GL_PERSIAN_EPOCH        226895
#define GL_PERSIAN_LAST_YEAR    9378

/**
 * @brief
 * The Persian new year on or before Fixed: the day whose noon at Tehran follows
 * the vernal equinox by less than two degrees of solar longitude.
 */
INT64
GlPersianNewYear(
    _In_ INT64 Fixed);

/* The Chinese new year on or before Fixed, from the winter solstices and the new moon table */
INT64
GlChineseNewYear(
    _In_ INT64 Fixed);

/* Start of the Chinese year counted from the epoch, a mid year estimate snapped to its new year */
INT64
GlChineseYearStart(
    _In_ INT32 Year);

/* Days from the Chinese epoch to Fixed in mean tropical years, floored */
INT32
GlChineseYearsSinceEpoch(
    _In_ INT64 Fixed);

/* Index of the last new moon before Fixed; 0 when Fixed is outside the table */
INT32
GlLunationBefore(
    _In_ INT64 Fixed);

INT64
GlNewMoon(
    _In_ INT32 Index);

/* The month a Chinese year repeats, 0 for a year of twelve months */
INT32
GlChineseLeapMonth(
    _In_ INT32 Year);

INT64
GlUmAlQuraYearStart(
    _In_ INT32 Year);

INT32
GlUmAlQuraMonthDays(
    _In_ INT32 Year,
    _In_ INT32 Month);
