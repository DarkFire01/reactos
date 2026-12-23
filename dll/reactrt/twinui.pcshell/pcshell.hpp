/*
 * PROJECT:     ReactOS Immersive Shell
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Shared declarations of twinui.pcshell.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <immersiveshell.hpp>
#include <shlwapi.h>

HRESULT
CreateShellBuilder(
    _In_ REFIID Iid,
    _Outptr_ void **Result) noexcept;

HRESULT
CreatePCShellComponentCreator(
    _In_ REFIID Iid,
    _Outptr_ void **Result) noexcept;

HRESULT
CreateLauncher(
    _In_ REFIID Iid,
    _Outptr_ void **Result) noexcept;

HRESULT
CreateStartExperienceFactory(
    _In_ REFIID Iid,
    _Outptr_ void **Result) noexcept;

HRESULT
CreateSearchExperienceFactory(
    _In_ REFIID Iid,
    _Outptr_ void **Result) noexcept;

/* CMultitaskingViewServiceProvider, the Task View and Alt+Tab component */
inline constexpr GUID CLSID_MultitaskingView = { 0x4d56df98, 0xe082, 0x4bf4, { 0x9a, 0x09, 0xdf, 0x65, 0x5d, 0x84, 0x27, 0xb6 } };

HRESULT
CreateMultitaskingViewServiceProvider(
    _In_ REFIID Iid,
    _Outptr_ void **Result) noexcept;
