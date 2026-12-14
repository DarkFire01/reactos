/*
 * PROJECT:     ReactOS Common Dialogs
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Common item dialog controls added through IFileDialogCustomize
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "precomp.h"
#include "itemdlg.h"
#include <strsafe.h>
#include <uxtheme.h>

WINE_DEFAULT_DEBUG_CHANNEL(commdlg);

/* Logical sizes of the custom control columns, in pixels at 96 DPI */
#define CX_CUSTOM_COLUMN        158
#define CX_CUSTOM_COLUMN_GAP    74
#define CY_CUSTOM_GAP           4
#define CY_CUSTOM_BUTTON        23
#define CY_CUSTOM_EDIT          22
#define CY_CUSTOM_CHECK         18
#define CY_CUSTOM_RADIO         21
#define CY_CUSTOM_TEXT          16
#define CY_CUSTOM_SEPARATOR     9
#define CUSTOM_ROWS_PER_COLUMN  3
#define CX_GROUP_LABEL_GAP      8

static
BOOL
WINAPI
KindHasItems(
    _In_ CUSTOM_KIND Kind)
{
    return Kind == CustomComboBox || Kind == CustomRadioList || Kind == CustomMenu || Kind == CustomOpenDropDown;
}

PCUSTOM_CONTROL
CFileOpenSave::_FindControl(
    _In_ DWORD dwId)
{
    for (UINT i = 0; i < _cControls; i++)
    {
        if (_rgControls[i].dwId == dwId)
            return &_rgControls[i];
    }
    return NULL;
}

PCUSTOM_CONTROL
CFileOpenSave::_FindControlByWindow(
    _In_ HWND hwnd)
{
    if (!hwnd)
        return NULL;

    for (UINT i = 0; i < _cControls; i++)
    {
        PCUSTOM_CONTROL pctl = &_rgControls[i];

        if (pctl->hwnd == hwnd)
            return pctl;
        for (UINT j = 0; j < pctl->cItems; j++)
        {
            if (pctl->Items[j].hwnd == hwnd)
                return pctl;
        }
    }

    /* The OK button carries the open drop-down */
    if (hwnd == _hwndOk && _dwOpenDropDown)
        return _FindControl(_dwOpenDropDown);
    return NULL;
}

PCUSTOM_ITEM
CFileOpenSave::_FindItem(
    _In_ PCUSTOM_CONTROL pctl,
    _In_ DWORD dwItem)
{
    for (UINT i = 0; i < pctl->cItems; i++)
    {
        if (pctl->Items[i].dwId == dwItem)
            return &pctl->Items[i];
    }
    return NULL;
}

BOOL
CFileOpenSave::_IsControlVisible(
    _In_ PCUSTOM_CONTROL pctl)
{
    PCUSTOM_CONTROL pGroup;

    if (!(pctl->State & CDCS_VISIBLE))
        return FALSE;

    /* A hidden group hides everything in it */
    if (pctl->dwGroupId && (pGroup = _FindControl(pctl->dwGroupId)) && !(pGroup->State & CDCS_VISIBLE))
        return FALSE;
    return TRUE;
}

HRESULT
CFileOpenSave::_AddControl(
    _In_ DWORD dwId,
    _In_ CUSTOM_KIND Kind,
    _In_opt_ PCWSTR pszLabel,
    _Outptr_opt_ PCUSTOM_CONTROL *ppctl)
{
    PCUSTOM_CONTROL pctl;

    if (ppctl)
        *ppctl = NULL;
    if (_FindControl(dwId))
        return E_UNEXPECTED;

    if (_cControls == _cControlsMax)
    {
        UINT cNew = max(_cControlsMax * 2, 8u);
        PCUSTOM_CONTROL rgNew = (PCUSTOM_CONTROL)CoTaskMemRealloc(_rgControls, cNew * sizeof(*rgNew));

        if (!rgNew)
            return E_OUTOFMEMORY;
        _rgControls = rgNew;
        _cControlsMax = cNew;
    }

    pctl = &_rgControls[_cControls];
    ZeroMemory(pctl, sizeof(*pctl));
    pctl->dwId = dwId;
    pctl->Kind = Kind;
    pctl->State = CDCS_ENABLEDVISIBLE;
    pctl->dwSelectedItem = (DWORD)-1;

    if (pszLabel && FAILED(SHStrDupW(pszLabel, &pctl->pszLabel)))
        return E_OUTOFMEMORY;

    /* Controls added between StartVisualGroup and EndVisualGroup belong to the group */
    if (_fInGroup && Kind != CustomGroup && Kind != CustomOpenDropDown)
        pctl->dwGroupId = _dwOpenGroup;

    _cControls++;
    if (_hwnd)
    {
        _CreateControlWindow(pctl);
        _NeedLayout();
    }

    if (ppctl)
        *ppctl = pctl;
    return S_OK;
}

void
CFileOpenSave::_NeedLayout()
{
    if (_hwnd)
        _Layout();
}

void
CFileOpenSave::_FreeControls()
{
    for (UINT i = 0; i < _cControls; i++)
    {
        PCUSTOM_CONTROL pctl = &_rgControls[i];

        for (UINT j = 0; j < pctl->cItems; j++)
            CoTaskMemFree(pctl->Items[j].pszLabel);
        CoTaskMemFree(pctl->Items);
        CoTaskMemFree(pctl->pszLabel);
    }
    CoTaskMemFree(_rgControls);
    _rgControls = NULL;
    _cControls = _cControlsMax = 0;
}

/* Windows of the custom controls */

static
HWND
WINAPI
CreateChild(
    _In_ HWND hwndParent,
    _In_ PCWSTR pszClass,
    _In_opt_ PCWSTR pszText,
    _In_ DWORD dwStyle,
    _In_ WORD wId,
    _In_ HFONT hfont)
{
    HWND hwnd = CreateWindowExW(pszClass == WC_EDITW ? WS_EX_CLIENTEDGE : 0, pszClass, pszText,
                                WS_CHILD | WS_CLIPSIBLINGS | dwStyle, 0, 0, 0, 0, hwndParent,
                                (HMENU)(UINT_PTR)wId, COMDLG32_hInstance, NULL);

    if (hwnd)
        SendMessageW(hwnd, WM_SETFONT, (WPARAM)hfont, FALSE);
    return hwnd;
}

void
CFileOpenSave::_CreateControlWindow(
    _Inout_ PCUSTOM_CONTROL pctl)
{
    PCWSTR pszLabel = pctl->pszLabel ? pctl->pszLabel : L"";

    pctl->wCtrlId = _wNextCtrlId++;
    switch (pctl->Kind)
    {
        case CustomPushButton:
            pctl->hwnd = CreateChild(_hwnd, WC_BUTTONW, pszLabel, WS_TABSTOP | BS_PUSHBUTTON, pctl->wCtrlId, _hfont);
            break;

        case CustomComboBox:
            pctl->hwnd = CreateChild(_hwnd, WC_COMBOBOXW, NULL, WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST | CBS_HASSTRINGS,
                                     pctl->wCtrlId, _hfont);
            break;

        case CustomCheckButton:
            pctl->hwnd = CreateChild(_hwnd, WC_BUTTONW, pszLabel, WS_TABSTOP | BS_AUTOCHECKBOX, pctl->wCtrlId, _hfont);
            break;

        case CustomEditBox:
            pctl->hwnd = CreateChild(_hwnd, WC_EDITW, pszLabel, WS_TABSTOP | ES_AUTOHSCROLL, pctl->wCtrlId, _hfont);
            break;

        case CustomSeparator:
            pctl->hwnd = CreateChild(_hwnd, WC_STATICW, NULL, SS_ETCHEDHORZ, pctl->wCtrlId, _hfont);
            break;

        case CustomText:
            pctl->hwnd = CreateChild(_hwnd, WC_STATICW, pszLabel, SS_LEFT | SS_NOPREFIX, pctl->wCtrlId, _hfont);
            break;

        case CustomMenu:
        {
            BUTTON_SPLITINFO bsi = { 0 };

            pctl->hwnd = CreateChild(_hwnd, WC_BUTTONW, pszLabel, WS_TABSTOP | BS_SPLITBUTTON, pctl->wCtrlId, _hfont);
            bsi.mask = BCSIF_STYLE;
            bsi.uSplitStyle = BCSS_NOSPLIT;
            SendMessageW(pctl->hwnd, BCM_SETSPLITINFO, 0, (LPARAM)&bsi);
            break;
        }

        case CustomGroup:
            pctl->hwnd = CreateChild(_hwnd, WC_STATICW, pszLabel, SS_RIGHT, pctl->wCtrlId, _hfont);
            break;

        case CustomOpenDropDown:
            /* The OK button turns into a split button */
            if (_hwndOk)
                SendMessageW(_hwndOk, BM_SETSTYLE, BS_DEFSPLITBUTTON, TRUE);
            pctl->hwnd = NULL;
            break;

        case CustomRadioList:
            pctl->hwnd = NULL;
            break;
    }

    /* Controls added while the dialog is dark take the dark field theme */
    if (_fDarkControls && pctl->hwnd && (pctl->Kind == CustomComboBox || pctl->Kind == CustomEditBox))
        SetWindowTheme(pctl->hwnd, L"CFD", NULL);

    _SyncControlItems(pctl);
    if (pctl->Kind == CustomCheckButton)
        SendMessageW(pctl->hwnd, BM_SETCHECK, pctl->fChecked ? BST_CHECKED : BST_UNCHECKED, 0);
    _SyncControlState(pctl);
    _MeasureControl(pctl);
}

void
CFileOpenSave::_CreateAllControlWindows()
{
    for (UINT i = 0; i < _cControls; i++)
        _CreateControlWindow(&_rgControls[i]);
}

void
CFileOpenSave::_DestroyControlWindows()
{
    for (UINT i = 0; i < _cControls; i++)
    {
        PCUSTOM_CONTROL pctl = &_rgControls[i];

        /* Keep what the user changed so the getters still answer after Show */
        if (pctl->Kind == CustomEditBox && pctl->hwnd)
        {
            int cch = GetWindowTextLengthW(pctl->hwnd);
            PWSTR psz = (PWSTR)CoTaskMemAlloc((cch + 1) * sizeof(*psz));

            if (psz)
            {
                GetWindowTextW(pctl->hwnd, psz, cch + 1);
                CoTaskMemFree(pctl->pszLabel);
                pctl->pszLabel = psz;
            }
        }

        if (pctl->hwnd)
            DestroyWindow(pctl->hwnd);
        pctl->hwnd = NULL;
        for (UINT j = 0; j < pctl->cItems; j++)
        {
            if (pctl->Items[j].hwnd)
                DestroyWindow(pctl->Items[j].hwnd);
            pctl->Items[j].hwnd = NULL;
        }
    }
}

void
CFileOpenSave::_SyncControlItems(
    _In_ PCUSTOM_CONTROL pctl)
{
    if (!_hwnd)
        return;

    if (pctl->Kind == CustomComboBox && pctl->hwnd)
    {
        SendMessageW(pctl->hwnd, CB_RESETCONTENT, 0, 0);
        for (UINT i = 0; i < pctl->cItems; i++)
        {
            PCUSTOM_ITEM pItem = &pctl->Items[i];
            LRESULT iPos;

            if (!(pItem->State & CDCS_VISIBLE))
                continue;

            iPos = SendMessageW(pctl->hwnd, CB_ADDSTRING, 0, (LPARAM)(pItem->pszLabel ? pItem->pszLabel : L""));
            SendMessageW(pctl->hwnd, CB_SETITEMDATA, iPos, pItem->dwId);
            if (pItem->dwId == pctl->dwSelectedItem)
                SendMessageW(pctl->hwnd, CB_SETCURSEL, iPos, 0);
        }
    }
    else if (pctl->Kind == CustomRadioList)
    {
        for (UINT i = 0; i < pctl->cItems; i++)
        {
            PCUSTOM_ITEM pItem = &pctl->Items[i];

            if (!pItem->hwnd)
            {
                pItem->hwnd = CreateChild(_hwnd, WC_BUTTONW, pItem->pszLabel,
                                          BS_AUTORADIOBUTTON | (i ? 0 : WS_GROUP | WS_TABSTOP), _wNextCtrlId++, _hfont);
            }
            else
            {
                SetWindowTextW(pItem->hwnd, pItem->pszLabel ? pItem->pszLabel : L"");
            }

            SendMessageW(pItem->hwnd, BM_SETCHECK, pItem->dwId == pctl->dwSelectedItem ? BST_CHECKED : BST_UNCHECKED, 0);
            EnableWindow(pItem->hwnd, (pctl->State & CDCS_ENABLED) && (pItem->State & CDCS_ENABLED));
            ShowWindow(pItem->hwnd, (_IsControlVisible(pctl) && (pItem->State & CDCS_VISIBLE)) ? SW_SHOW : SW_HIDE);
        }
    }
}

void
CFileOpenSave::_SyncControlState(
    _In_ PCUSTOM_CONTROL pctl)
{
    BOOL fVisible = _IsControlVisible(pctl);
    BOOL fEnabled = (pctl->State & CDCS_ENABLED) != 0;

    if (pctl->hwnd)
    {
        EnableWindow(pctl->hwnd, fEnabled);
        ShowWindow(pctl->hwnd, fVisible ? SW_SHOW : SW_HIDE);
    }

    if (pctl->Kind == CustomRadioList)
        _SyncControlItems(pctl);

    /* Group membership follows the group */
    if (pctl->Kind == CustomGroup)
    {
        for (UINT i = 0; i < _cControls; i++)
        {
            if (_rgControls[i].dwGroupId == pctl->dwId)
                _SyncControlState(&_rgControls[i]);
        }
    }
}

void
CFileOpenSave::_MeasureControl(
    _Inout_ PCUSTOM_CONTROL pctl)
{
    HWND hwnd = pctl->hwnd;
    SIZE size = { _Scale(CX_CUSTOM_COLUMN), 0 };

    switch (pctl->Kind)
    {
        case CustomPushButton:
        case CustomComboBox:
        case CustomMenu:
            size.cy = _Scale(CY_CUSTOM_BUTTON);
            break;

        case CustomEditBox:
            size.cy = _Scale(CY_CUSTOM_EDIT);
            break;

        case CustomCheckButton:
            size.cy = _Scale(CY_CUSTOM_CHECK);
            break;

        case CustomText:
        case CustomGroup:
            size.cy = _Scale(CY_CUSTOM_TEXT);
            break;

        case CustomSeparator:
            size.cy = _Scale(CY_CUSTOM_SEPARATOR);
            break;

        case CustomRadioList:
        {
            UINT cVisible = 0;

            for (UINT i = 0; i < pctl->cItems; i++)
            {
                if (pctl->Items[i].State & CDCS_VISIBLE)
                    cVisible++;
            }
            size.cy = cVisible * _Scale(CY_CUSTOM_RADIO);
            break;
        }

        case CustomOpenDropDown:
            break;
    }

    /* Text sized controls take the width of their text */
    if (hwnd && (pctl->Kind == CustomCheckButton || pctl->Kind == CustomText || pctl->Kind == CustomGroup ||
                 pctl->fProminent))
    {
        WCHAR szText[256];
        RECT rc = { 0 };
        HDC hdc = GetDC(hwnd);
        HGDIOBJ hfontOld = SelectObject(hdc, _hfont);

        GetWindowTextW(hwnd, szText, _countof(szText));
        DrawTextW(hdc, szText, -1, &rc, DT_CALCRECT | DT_SINGLELINE);
        SelectObject(hdc, hfontOld);
        ReleaseDC(hwnd, hdc);

        if (pctl->Kind == CustomCheckButton)
            size.cx = rc.right + GetSystemMetrics(SM_CXMENUCHECK) + _Scale(8);
        else if (pctl->Kind == CustomText || pctl->Kind == CustomGroup)
            size.cx = rc.right + _Scale(2);
        else
            size.cx = max((LONG)_Scale(88), rc.right + _Scale(24));
    }

    pctl->Desired = size;
}

void
CFileOpenSave::_DetermineProminent()
{
    PCUSTOM_CONTROL pctlOnly = NULL;
    UINT cTopLevel = 0;

    /* A lone control that can sit next to the OK button goes there by itself */
    for (UINT i = 0; i < _cControls; i++)
    {
        PCUSTOM_CONTROL pctl = &_rgControls[i];

        if (pctl->fProminent)
            return;
        if (pctl->dwGroupId || pctl->Kind == CustomOpenDropDown)
            continue;
        cTopLevel++;
        pctlOnly = pctl;
    }

    if (cTopLevel == 1 && (pctlOnly->Kind == CustomCheckButton || pctlOnly->Kind == CustomComboBox ||
                           pctlOnly->Kind == CustomPushButton))
    {
        pctlOnly->fProminent = TRUE;
        _MeasureControl(pctlOnly);
    }
}

/*
 * Controls fill columns top to bottom, up to three to a column. They are spread evenly
 * over the columns and the later columns take the ones left over.
 */
int
CFileOpenSave::_PlaceCustomControls(
    _Inout_opt_ HDWP *phdwp,
    _In_ int x,
    _In_ int y,
    _In_ int cxAvailable)
{
    int cxColumn = _Scale(CX_CUSTOM_COLUMN);
    int cxPitch = cxColumn + _Scale(CX_CUSTOM_COLUMN_GAP);
    int iColumn = 0, yColumn = 0, cyTotal = 0;
    UINT cUnits = 0, cColumns, iUnit = 0, iColumnEnd;

    UNREFERENCED_PARAMETER(cxAvailable);

    for (UINT i = 0; i < _cControls; i++)
    {
        PCUSTOM_CONTROL pctl = &_rgControls[i];

        if (!pctl->dwGroupId && !pctl->fProminent && pctl->Kind != CustomOpenDropDown && _IsControlVisible(pctl))
            cUnits++;
    }
    if (!cUnits)
        return 0;

    cColumns = (cUnits + CUSTOM_ROWS_PER_COLUMN - 1) / CUSTOM_ROWS_PER_COLUMN;
    iColumnEnd = cUnits / cColumns;

    for (UINT i = 0; i < _cControls; i++)
    {
        PCUSTOM_CONTROL pctl = &_rgControls[i];
        int cyUnit;

        if (pctl->dwGroupId || pctl->fProminent || pctl->Kind == CustomOpenDropDown || !_IsControlVisible(pctl))
            continue;

        cyUnit = pctl->Desired.cy;
        if (pctl->Kind == CustomGroup)
        {
            /* A group lines its members up in one row behind its label */
            cyUnit = 0;
            for (UINT j = 0; j < _cControls; j++)
            {
                if (_rgControls[j].dwGroupId == pctl->dwId && _IsControlVisible(&_rgControls[j]))
                    cyUnit = max(cyUnit, (int)_rgControls[j].Desired.cy);
            }
            cyUnit = max(cyUnit, (int)pctl->Desired.cy);
        }

        if (iUnit == iColumnEnd)
        {
            UINT cLeft = cUnits - iUnit, cColumnsLeft = cColumns - iColumn - 1;

            iColumn++;
            yColumn = 0;
            iColumnEnd = iUnit + (cColumnsLeft ? cLeft / cColumnsLeft : cLeft);
        }
        iUnit++;

        if (phdwp)
        {
            int xColumn = x + iColumn * cxPitch;
            int yUnit = y + yColumn;

            if (pctl->Kind == CustomGroup)
            {
                int xMember = xColumn;

                /* The first column hangs the label to the left, like the file name label */
                if (iColumn == 0)
                {
                    *phdwp = DeferWindowPos(*phdwp, pctl->hwnd, NULL, xColumn - _Scale(CX_GROUP_LABEL_GAP) - pctl->Desired.cx,
                                            yUnit + (cyUnit - pctl->Desired.cy) / 2, pctl->Desired.cx, pctl->Desired.cy,
                                            SWP_NOZORDER | SWP_NOACTIVATE);
                }
                else
                {
                    *phdwp = DeferWindowPos(*phdwp, pctl->hwnd, NULL, xColumn, yUnit + (cyUnit - pctl->Desired.cy) / 2,
                                            pctl->Desired.cx, pctl->Desired.cy, SWP_NOZORDER | SWP_NOACTIVATE);
                    xMember += pctl->Desired.cx + _Scale(CX_GROUP_LABEL_GAP);
                }

                for (UINT j = 0; j < _cControls; j++)
                {
                    PCUSTOM_CONTROL pMember = &_rgControls[j];
                    int cxMember;

                    if (pMember->dwGroupId != pctl->dwId || !_IsControlVisible(pMember) || !pMember->hwnd)
                        continue;

                    cxMember = (pMember->Kind == CustomCheckButton || pMember->Kind == CustomText) ?
                               pMember->Desired.cx : cxColumn - (xMember - xColumn);
                    cxMember = max(cxMember, (int)_Scale(40));
                    *phdwp = DeferWindowPos(*phdwp, pMember->hwnd, NULL, xMember,
                                            yUnit + (cyUnit - pMember->Desired.cy) / 2, cxMember,
                                            pMember->Kind == CustomComboBox ? _Scale(200) : pMember->Desired.cy,
                                            SWP_NOZORDER | SWP_NOACTIVATE);
                    xMember += cxMember + _Scale(CX_GROUP_LABEL_GAP);
                }
            }
            else if (pctl->Kind == CustomRadioList)
            {
                int yItem = yUnit;

                for (UINT j = 0; j < pctl->cItems; j++)
                {
                    if (!(pctl->Items[j].State & CDCS_VISIBLE) || !pctl->Items[j].hwnd)
                        continue;
                    *phdwp = DeferWindowPos(*phdwp, pctl->Items[j].hwnd, NULL, xColumn, yItem, cxColumn,
                                            _Scale(CY_CUSTOM_RADIO), SWP_NOZORDER | SWP_NOACTIVATE);
                    yItem += _Scale(CY_CUSTOM_RADIO);
                }
            }
            else if (pctl->hwnd)
            {
                int cx = (pctl->Kind == CustomCheckButton) ? min((int)pctl->Desired.cx, cxColumn) : cxColumn;
                int cy = (pctl->Kind == CustomComboBox) ? _Scale(200) : pctl->Desired.cy;

                if (pctl->Kind == CustomSeparator)
                    yUnit += (cyUnit - 2) / 2;
                *phdwp = DeferWindowPos(*phdwp, pctl->hwnd, NULL, xColumn, yUnit, cx,
                                        pctl->Kind == CustomSeparator ? 2 : cy, SWP_NOZORDER | SWP_NOACTIVATE);
            }
        }

        yColumn += cyUnit + _Scale(CY_CUSTOM_GAP);
        cyTotal = max(cyTotal, yColumn - _Scale(CY_CUSTOM_GAP));
    }

    return cyTotal;
}

int
CFileOpenSave::_MeasureCustomArea(
    _In_ int cxAvailable)
{
    return _PlaceCustomControls(NULL, 0, 0, cxAvailable);
}

void
CFileOpenSave::_ShowControlMenu(
    _In_ PCUSTOM_CONTROL pctl)
{
    DWORD dwId = pctl->dwId;
    HWND hwndButton = (pctl->Kind == CustomOpenDropDown) ? _hwndOk : pctl->hwnd;
    HMENU hmenu;
    RECT rc;
    UINT idm;

    _FireControlActivating(dwId);

    /* The events may add or remove controls, look the control up again */
    pctl = _FindControl(dwId);
    if (!pctl || !hwndButton)
        return;

    hmenu = CreatePopupMenu();
    if (!hmenu)
        return;

    for (UINT i = 0; i < pctl->cItems; i++)
    {
        PCUSTOM_ITEM pItem = &pctl->Items[i];
        UINT uFlags = MF_STRING;

        if (!(pItem->State & CDCS_VISIBLE))
            continue;
        if (!(pItem->State & CDCS_ENABLED))
            uFlags |= MF_GRAYED;
        AppendMenuW(hmenu, uFlags, i + 1, pItem->pszLabel ? pItem->pszLabel : L"");
    }

    GetWindowRect(hwndButton, &rc);
    idm = TrackPopupMenuEx(hmenu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN | TPM_VERTICAL, rc.left, rc.bottom,
                           _hwnd, NULL);
    DestroyMenu(hmenu);

    pctl = _FindControl(dwId);
    if (!idm || !pctl || idm > pctl->cItems)
        return;

    DWORD dwItem = pctl->Items[idm - 1].dwId;
    pctl->dwSelectedItem = dwItem;
    if (pctl->Kind == CustomOpenDropDown)
    {
        _dwDropDownChoice = dwItem;
        _fDropDownChosen = TRUE;
    }

    _FireItemSelected(dwId, dwItem);

    if (pctl->Kind == CustomOpenDropDown)
        _OnOk();
}

void
CFileOpenSave::_OnCustomCommand(
    _In_ PCUSTOM_CONTROL pctl,
    _In_ WORD wCode,
    _In_ HWND hwndCtl)
{
    DWORD dwId = pctl->dwId;

    switch (pctl->Kind)
    {
        case CustomPushButton:
            if (wCode == BN_CLICKED)
                _FireButtonClicked(dwId);
            break;

        case CustomCheckButton:
            if (wCode == BN_CLICKED)
            {
                pctl->fChecked = (SendMessageW(hwndCtl, BM_GETCHECK, 0, 0) == BST_CHECKED);
                _FireCheckButtonToggled(dwId, pctl->fChecked);
            }
            break;

        case CustomComboBox:
            if (wCode == CBN_SELCHANGE)
            {
                LRESULT iSel = SendMessageW(hwndCtl, CB_GETCURSEL, 0, 0);

                if (iSel != CB_ERR)
                {
                    pctl->dwSelectedItem = (DWORD)SendMessageW(hwndCtl, CB_GETITEMDATA, iSel, 0);
                    _FireItemSelected(dwId, pctl->dwSelectedItem);
                }
            }
            break;

        case CustomRadioList:
            if (wCode == BN_CLICKED)
            {
                for (UINT i = 0; i < pctl->cItems; i++)
                {
                    if (pctl->Items[i].hwnd == hwndCtl && pctl->dwSelectedItem != pctl->Items[i].dwId)
                    {
                        pctl->dwSelectedItem = pctl->Items[i].dwId;
                        _FireItemSelected(dwId, pctl->dwSelectedItem);
                        break;
                    }
                }
            }
            break;

        case CustomMenu:
            if (wCode == BN_CLICKED)
                _ShowControlMenu(pctl);
            break;

        default:
            break;
    }
}

/* IFileDialogCustomize */

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::EnableOpenDropDown(
    _In_ DWORD dwIDCtl)
{
    HRESULT hr;

    if (_dwOpenDropDown)
        return E_UNEXPECTED;

    hr = _AddControl(dwIDCtl, CustomOpenDropDown, NULL, NULL);
    if (SUCCEEDED(hr))
        _dwOpenDropDown = dwIDCtl;
    return hr;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::AddMenu(
    _In_ DWORD dwIDCtl,
    _In_ LPCWSTR pszLabel)
{
    return _AddControl(dwIDCtl, CustomMenu, pszLabel, NULL);
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::AddPushButton(
    _In_ DWORD dwIDCtl,
    _In_ LPCWSTR pszLabel)
{
    return _AddControl(dwIDCtl, CustomPushButton, pszLabel, NULL);
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::AddComboBox(
    _In_ DWORD dwIDCtl)
{
    return _AddControl(dwIDCtl, CustomComboBox, NULL, NULL);
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::AddRadioButtonList(
    _In_ DWORD dwIDCtl)
{
    return _AddControl(dwIDCtl, CustomRadioList, NULL, NULL);
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::AddCheckButton(
    _In_ DWORD dwIDCtl,
    _In_ LPCWSTR pszLabel,
    _In_ BOOL bChecked)
{
    PCUSTOM_CONTROL pctl;
    HRESULT hr = _AddControl(dwIDCtl, CustomCheckButton, pszLabel, &pctl);

    if (SUCCEEDED(hr))
    {
        pctl->fChecked = bChecked;
        if (pctl->hwnd)
            SendMessageW(pctl->hwnd, BM_SETCHECK, bChecked ? BST_CHECKED : BST_UNCHECKED, 0);
    }
    return hr;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::AddEditBox(
    _In_ DWORD dwIDCtl,
    _In_ LPCWSTR pszText)
{
    return _AddControl(dwIDCtl, CustomEditBox, pszText, NULL);
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::AddSeparator(
    _In_ DWORD dwIDCtl)
{
    return _AddControl(dwIDCtl, CustomSeparator, NULL, NULL);
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::AddText(
    _In_ DWORD dwIDCtl,
    _In_ LPCWSTR pszText)
{
    return _AddControl(dwIDCtl, CustomText, pszText, NULL);
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::SetControlLabel(
    _In_ DWORD dwIDCtl,
    _In_ LPCWSTR pszLabel)
{
    PCUSTOM_CONTROL pctl = _FindControl(dwIDCtl);
    HRESULT hr;

    if (!pctl)
        return E_INVALIDARG;

    hr = ItemDlg_SetString(&pctl->pszLabel, pszLabel);
    if (SUCCEEDED(hr) && pctl->hwnd && pctl->Kind != CustomComboBox && pctl->Kind != CustomSeparator)
    {
        SetWindowTextW(pctl->hwnd, pszLabel ? pszLabel : L"");
        _MeasureControl(pctl);
        _NeedLayout();
    }
    return hr;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::GetControlState(
    _In_ DWORD dwIDCtl,
    _Out_ CDCONTROLSTATEF *pdwState)
{
    PCUSTOM_CONTROL pctl = _FindControl(dwIDCtl);

    if (!pdwState)
        return E_POINTER;
    if (!pctl)
        return E_INVALIDARG;

    *pdwState = pctl->State;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::SetControlState(
    _In_ DWORD dwIDCtl,
    _In_ CDCONTROLSTATEF dwState)
{
    PCUSTOM_CONTROL pctl = _FindControl(dwIDCtl);

    if (!pctl)
        return E_INVALIDARG;

    pctl->State = dwState;
    if (_hwnd)
    {
        if (pctl->Kind == CustomOpenDropDown)
            EnableWindow(_hwndOk, (dwState & CDCS_ENABLED) != 0);
        _SyncControlState(pctl);
        _NeedLayout();
    }
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::GetEditBoxText(
    _In_ DWORD dwIDCtl,
    _Outptr_ WCHAR **ppszText)
{
    PCUSTOM_CONTROL pctl = _FindControl(dwIDCtl);

    if (!ppszText)
        return E_POINTER;
    *ppszText = NULL;
    if (!pctl)
        return E_INVALIDARG;
    if (pctl->Kind != CustomEditBox)
        return E_NOINTERFACE;

    if (pctl->hwnd)
    {
        int cch = GetWindowTextLengthW(pctl->hwnd);
        PWSTR psz = (PWSTR)CoTaskMemAlloc((cch + 1) * sizeof(*psz));

        if (!psz)
            return E_OUTOFMEMORY;
        GetWindowTextW(pctl->hwnd, psz, cch + 1);
        *ppszText = psz;
        return S_OK;
    }

    return SHStrDupW(pctl->pszLabel ? pctl->pszLabel : L"", ppszText);
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::SetEditBoxText(
    _In_ DWORD dwIDCtl,
    _In_ LPCWSTR pszText)
{
    PCUSTOM_CONTROL pctl = _FindControl(dwIDCtl);
    HRESULT hr;

    if (!pctl)
        return E_INVALIDARG;
    if (pctl->Kind != CustomEditBox)
        return E_NOINTERFACE;

    hr = ItemDlg_SetString(&pctl->pszLabel, pszText);
    if (SUCCEEDED(hr) && pctl->hwnd)
        SetWindowTextW(pctl->hwnd, pszText ? pszText : L"");
    return hr;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::GetCheckButtonState(
    _In_ DWORD dwIDCtl,
    _Out_ BOOL *pbChecked)
{
    PCUSTOM_CONTROL pctl = _FindControl(dwIDCtl);

    if (!pbChecked)
        return E_POINTER;
    if (!pctl)
        return E_INVALIDARG;
    if (pctl->Kind != CustomCheckButton)
        return E_NOINTERFACE;

    if (pctl->hwnd)
        pctl->fChecked = (SendMessageW(pctl->hwnd, BM_GETCHECK, 0, 0) == BST_CHECKED);
    *pbChecked = pctl->fChecked;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::SetCheckButtonState(
    _In_ DWORD dwIDCtl,
    _In_ BOOL bChecked)
{
    PCUSTOM_CONTROL pctl = _FindControl(dwIDCtl);

    if (!pctl)
        return E_INVALIDARG;
    if (pctl->Kind != CustomCheckButton)
        return E_NOINTERFACE;

    pctl->fChecked = bChecked;
    if (pctl->hwnd)
        SendMessageW(pctl->hwnd, BM_SETCHECK, bChecked ? BST_CHECKED : BST_UNCHECKED, 0);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::AddControlItem(
    _In_ DWORD dwIDCtl,
    _In_ DWORD dwIDItem,
    _In_ LPCWSTR pszLabel)
{
    PCUSTOM_CONTROL pctl = _FindControl(dwIDCtl);
    PCUSTOM_ITEM pItem;

    if (!pctl)
        return E_INVALIDARG;
    if (!KindHasItems(pctl->Kind))
        return E_NOINTERFACE;
    if (_FindItem(pctl, dwIDItem))
        return E_INVALIDARG;

    if (pctl->cItems == pctl->cItemsMax)
    {
        UINT cNew = max(pctl->cItemsMax * 2, 4u);
        PCUSTOM_ITEM rgNew = (PCUSTOM_ITEM)CoTaskMemRealloc(pctl->Items, cNew * sizeof(*rgNew));

        if (!rgNew)
            return E_OUTOFMEMORY;
        pctl->Items = rgNew;
        pctl->cItemsMax = cNew;
    }

    pItem = &pctl->Items[pctl->cItems];
    ZeroMemory(pItem, sizeof(*pItem));
    pItem->dwId = dwIDItem;
    pItem->State = CDCS_ENABLEDVISIBLE;
    if (pszLabel && FAILED(SHStrDupW(pszLabel, &pItem->pszLabel)))
        return E_OUTOFMEMORY;
    pctl->cItems++;

    /* The open drop-down starts out on its first entry */
    if (pctl->Kind == CustomOpenDropDown && pctl->cItems == 1)
        pctl->dwSelectedItem = dwIDItem;

    if (_hwnd)
    {
        _SyncControlItems(pctl);
        _MeasureControl(pctl);
        _NeedLayout();
    }
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::RemoveControlItem(
    _In_ DWORD dwIDCtl,
    _In_ DWORD dwIDItem)
{
    PCUSTOM_CONTROL pctl = _FindControl(dwIDCtl);
    PCUSTOM_ITEM pItem;
    UINT iItem;

    if (!pctl)
        return E_INVALIDARG;
    if (!KindHasItems(pctl->Kind))
        return E_NOINTERFACE;

    pItem = _FindItem(pctl, dwIDItem);
    if (!pItem)
        return E_INVALIDARG;

    iItem = (UINT)(pItem - pctl->Items);
    if (pItem->hwnd)
        DestroyWindow(pItem->hwnd);
    CoTaskMemFree(pItem->pszLabel);
    MoveMemory(pItem, pItem + 1, (pctl->cItems - iItem - 1) * sizeof(*pItem));
    pctl->cItems--;

    if (pctl->dwSelectedItem == dwIDItem)
        pctl->dwSelectedItem = (DWORD)-1;

    if (_hwnd)
    {
        _SyncControlItems(pctl);
        _MeasureControl(pctl);
        _NeedLayout();
    }
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::RemoveAllControlItems(
    _In_ DWORD dwIDCtl)
{
    UNREFERENCED_PARAMETER(dwIDCtl);
    return E_NOTIMPL;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::GetControlItemState(
    _In_ DWORD dwIDCtl,
    _In_ DWORD dwIDItem,
    _Out_ CDCONTROLSTATEF *pdwState)
{
    PCUSTOM_CONTROL pctl = _FindControl(dwIDCtl);
    PCUSTOM_ITEM pItem;

    if (!pdwState)
        return E_POINTER;
    if (!pctl)
        return E_INVALIDARG;
    if (!KindHasItems(pctl->Kind))
        return E_NOINTERFACE;

    pItem = _FindItem(pctl, dwIDItem);
    if (!pItem)
        return E_INVALIDARG;

    *pdwState = pItem->State;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::SetControlItemState(
    _In_ DWORD dwIDCtl,
    _In_ DWORD dwIDItem,
    _In_ CDCONTROLSTATEF dwState)
{
    PCUSTOM_CONTROL pctl = _FindControl(dwIDCtl);
    PCUSTOM_ITEM pItem;

    if (!pctl)
        return E_INVALIDARG;
    if (!KindHasItems(pctl->Kind))
        return E_NOINTERFACE;

    pItem = _FindItem(pctl, dwIDItem);
    if (!pItem)
        return E_INVALIDARG;

    pItem->State = dwState;
    if (_hwnd)
    {
        _SyncControlItems(pctl);
        _MeasureControl(pctl);
        _NeedLayout();
    }
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::GetSelectedControlItem(
    _In_ DWORD dwIDCtl,
    _Out_ DWORD *pdwIDItem)
{
    PCUSTOM_CONTROL pctl = _FindControl(dwIDCtl);

    if (!pdwIDItem)
        return E_POINTER;
    if (!pctl)
        return E_INVALIDARG;
    if (!KindHasItems(pctl->Kind))
        return E_NOINTERFACE;

    if (pctl->Kind == CustomComboBox && pctl->hwnd)
    {
        LRESULT iSel = SendMessageW(pctl->hwnd, CB_GETCURSEL, 0, 0);

        if (iSel != CB_ERR)
            pctl->dwSelectedItem = (DWORD)SendMessageW(pctl->hwnd, CB_GETITEMDATA, iSel, 0);
    }

    if (pctl->dwSelectedItem == (DWORD)-1 || !_FindItem(pctl, pctl->dwSelectedItem))
        return E_FAIL;

    *pdwIDItem = pctl->dwSelectedItem;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::SetSelectedControlItem(
    _In_ DWORD dwIDCtl,
    _In_ DWORD dwIDItem)
{
    PCUSTOM_CONTROL pctl = _FindControl(dwIDCtl);

    if (!pctl)
        return E_INVALIDARG;
    if (!KindHasItems(pctl->Kind))
        return E_NOINTERFACE;
    if (!_FindItem(pctl, dwIDItem))
        return E_INVALIDARG;

    pctl->dwSelectedItem = dwIDItem;
    if (_hwnd)
        _SyncControlItems(pctl);
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::StartVisualGroup(
    _In_ DWORD dwIDCtl,
    _In_ LPCWSTR pszLabel)
{
    HRESULT hr;

    if (_fShowing || _fInGroup)
        return E_UNEXPECTED;

    hr = _AddControl(dwIDCtl, CustomGroup, pszLabel, NULL);
    if (SUCCEEDED(hr))
    {
        _dwOpenGroup = dwIDCtl;
        _fInGroup = TRUE;
    }
    return hr;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::EndVisualGroup()
{
    if (!_fInGroup)
        return E_UNEXPECTED;

    _fInGroup = FALSE;
    _dwOpenGroup = 0;
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::MakeProminent(
    _In_ DWORD dwIDCtl)
{
    PCUSTOM_CONTROL pctl;

    for (UINT i = 0; i < _cControls; i++)
    {
        if (_rgControls[i].fProminent)
            return E_UNEXPECTED;
    }

    pctl = _FindControl(dwIDCtl);
    if (!pctl)
        return E_INVALIDARG;

    /* Only a check box, combo box, push button or a group of them can go next to OK */
    if (pctl->Kind != CustomCheckButton && pctl->Kind != CustomComboBox && pctl->Kind != CustomPushButton &&
        pctl->Kind != CustomGroup)
    {
        return E_UNEXPECTED;
    }

    pctl->fProminent = TRUE;
    if (_hwnd)
    {
        _MeasureControl(pctl);
        _NeedLayout();
    }
    return S_OK;
}

HRESULT
STDMETHODCALLTYPE
CFileOpenSave::SetControlItemText(
    _In_ DWORD dwIDCtl,
    _In_ DWORD dwIDItem,
    _In_ LPCWSTR pszLabel)
{
    PCUSTOM_CONTROL pctl = _FindControl(dwIDCtl);
    PCUSTOM_ITEM pItem;
    HRESULT hr;

    if (!pctl)
        return E_INVALIDARG;
    if (!KindHasItems(pctl->Kind))
        return E_NOINTERFACE;

    pItem = _FindItem(pctl, dwIDItem);
    if (!pItem)
        return E_INVALIDARG;

    hr = ItemDlg_SetString(&pItem->pszLabel, pszLabel);
    if (SUCCEEDED(hr) && _hwnd)
        _SyncControlItems(pctl);
    return hr;
}

BOOL
CFileOpenSave::GetOpenDropDownChoice(
    _Out_ DWORD *pdwItem) const
{
    *pdwItem = _dwDropDownChoice;
    return _fDropDownChosen;
}
