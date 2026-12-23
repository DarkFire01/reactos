/*
 * PROJECT:     ReactOS Immersive Shell
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Shared declarations of twinui.dll
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <immersiveshell.hpp>
#include <shlwapi.h>
#include <memory>

/* Shell components twinui.dll makes */
HRESULT
CreateWindowMessageService(
    _In_ REFIID Iid,
    _Outptr_ void **Result) noexcept;

HRESULT
CreateShellHookService(
    _In_ REFIID Iid,
    _Outptr_ void **Result) noexcept;

HRESULT
CreateMonitorManager(
    _In_ REFIID Iid,
    _Outptr_ void **Result) noexcept;

HRESULT
CreateExperienceManagerFactory(
    _In_ REFIID Iid,
    _Outptr_ void **Result) noexcept;

HRESULT
CreateMonitorNotificationProxy(
    _In_ REFIID Iid,
    _Outptr_ void **Result) noexcept;

HRESULT
CreateHotkeyNotification(
    _In_ REFIID Iid,
    _Outptr_ void **Result) noexcept;

HRESULT
CreateShellExperienceDispatcher(
    _In_ REFIID Iid,
    _Outptr_ void **Result) noexcept;

/* Experience managers twinui makes itself; E_NOTIMPL for the ones ReactOS does not have */
HRESULT
CreateInternalExperienceManager(
    _In_ PCWSTR ExperienceId,
    _In_ IServiceProvider *Shell,
    _Outptr_ IInspectable **Manager) noexcept;

HRESULT
CreateComponentCreator(
    _In_ REFIID Iid,
    _Outptr_ void **Result) noexcept;
