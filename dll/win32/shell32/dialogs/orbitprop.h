/*
 * PROJECT:     ReactOS
 * LICENSE:     LGPL-2.1-or-later
 * PURPOSE:     Orbit shell property pages
 */

#pragma once

#include <ui/orbitdlg.h>
#include "orbitprop_res.h"

namespace OrbitProperties
{
void Attach(_In_ HWND Page, _In_ LPCPROPSHEETPAGEW Info);
int CALLBACK SheetCallback(_In_ HWND Sheet, _In_ UINT Message, _In_ LPARAM Param);
void DrawUsage(_In_ const DRAWITEMSTRUCT *Item, _In_ double Ratio);
void InitList(_In_ HWND List);
void AddRow(_In_ HWND List, _In_ UINT Label, _In_opt_ PCWSTR Value);
void CopyList(_In_ HWND List);
void ReportError(_In_ HWND Page, _In_ DWORD Error, _In_opt_ PCWSTR Path = NULL);
void AddSecurity(_In_ PCWSTR Path, _In_ LPFNADDPROPSHEETPAGE Add, _In_ LPARAM Param);
}
