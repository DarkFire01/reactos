/*
 * PROJECT:     ReactOS InputHost
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Game controller navigation exports
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

/* Windows only runs gamepad cursor navigation on Xbox device families and succeeds
 * without doing anything elsewhere. ReactOS never reports an Xbox family. */

#include <windef.h>
#include <winbase.h>

/* Float rectangle as origin plus extent */
typedef struct _IH_RECTF
{
    FLOAT X;
    FLOAT Y;
    FLOAT Width;
    FLOAT Height;
} IH_RECTF;

typedef struct _IH_POINTF
{
    FLOAT X;
    FLOAT Y;
} IH_POINTF;

typedef VOID (CALLBACK *IH_BOUNDS_CROSSED_CALLBACK)(_In_ POINT Position, _In_opt_ PVOID Context);

BOOL
WINAPI
DllMain(
    _In_ HINSTANCE Instance,
    _In_ DWORD Reason,
    _In_opt_ PVOID Reserved)
{
    UNREFERENCED_PARAMETER(Instance);
    UNREFERENCED_PARAMETER(Reason);
    UNREFERENCED_PARAMETER(Reserved);

    return TRUE;
}

/**
 * @brief Starts controller navigation inside Bounds.
 * @return Always TRUE.
 */
BOOL
WINAPI
ControllerNavigationEnable(
    _In_ UINT Flags,
    _In_ RECT Bounds,
    _In_ POINT StartPosition)
{
    UNREFERENCED_PARAMETER(Flags);
    UNREFERENCED_PARAMETER(Bounds);
    UNREFERENCED_PARAMETER(StartPosition);
    return TRUE;
}

/**
 * @brief Registers the routine told when the cursor leaves the navigation bounds.
 * @return Always TRUE.
 */
BOOL
WINAPI
ControllerNavigationSetOnCrossedBoundsCallback(
    _In_opt_ IH_BOUNDS_CROSSED_CALLBACK Callback,
    _In_opt_ PVOID Context)
{
    UNREFERENCED_PARAMETER(Callback);
    UNREFERENCED_PARAMETER(Context);
    return TRUE;
}

/**
 * @brief Stops controller navigation.
 * @return Always TRUE.
 */
BOOL
WINAPI
ControllerNavigationDisable(VOID)
{
    return TRUE;
}

/**
 * @brief Starts controller navigation over a composition visual.
 * @return Always TRUE.
 */
BOOL
WINAPI
ControllerNavigationEnableVisualReference(
    _In_ UINT Flags,
    _In_ IH_RECTF Bounds,
    _In_ IH_POINTF StartPosition,
    _In_ ULONGLONG VisualReferenceId)
{
    UNREFERENCED_PARAMETER(Flags);
    UNREFERENCED_PARAMETER(Bounds);
    UNREFERENCED_PARAMETER(StartPosition);
    UNREFERENCED_PARAMETER(VisualReferenceId);
    return TRUE;
}
