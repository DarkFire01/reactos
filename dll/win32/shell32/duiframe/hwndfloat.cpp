/*
 * PROJECT:     shell32
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Elements that float a Win32 control over the frame: HWNDFloat, InplaceEdit and AppControlHost
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "precomp.h"
#include <DUser.h>

/* Lowest alpha of a solid fill that still counts as an opaque control background */
#define HWNDFLOAT_OPAQUE_ALPHA 0xFA

static const WCHAR c_szFloatSinkClass[] = L"FloatNotifySink";

/* Mouse codes move, down, up, drag, hover and wheel for the left, right and middle buttons */
static const UINT c_rguMouseMessages[GMOUSE_MAX + 1][3] =
{
    { WM_MOUSEMOVE, WM_MOUSEMOVE, WM_MOUSEMOVE },
    { WM_LBUTTONDOWN, WM_RBUTTONDOWN, WM_MBUTTONDOWN },
    { WM_LBUTTONUP, WM_RBUTTONUP, WM_MBUTTONUP },
    { WM_MOUSEMOVE, WM_MOUSEMOVE, WM_MOUSEMOVE },
    { WM_MOUSEHOVER, WM_MOUSEHOVER, WM_MOUSEHOVER },
    { WM_MOUSEWHEEL, WM_MOUSEWHEEL, WM_MOUSEWHEEL },
};

/* Keyboard codes down, up, char, sys down, sys up and sys char */
static const UINT c_rguKeyMessages[] =
{
    WM_KEYDOWN, WM_KEYUP, WM_CHAR, WM_SYSKEYDOWN, WM_SYSKEYUP, WM_SYSCHAR,
};

static
BOOL
RegisterFloatSinkClass(VOID)
{
    WNDCLASSEXW wcx = { sizeof(wcx) };

    if (GetClassInfoExW(GetModuleHandleW(NULL), c_szFloatSinkClass, &wcx))
        return TRUE;

    ZeroMemory(&wcx, sizeof(wcx));
    wcx.cbSize = sizeof(wcx);
    wcx.style = CS_GLOBALCLASS;
    wcx.lpfnWndProc = DefWindowProcW;
    wcx.hInstance = GetModuleHandleW(NULL);
    wcx.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wcx.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wcx.lpszClassName = c_szFloatSinkClass;
    return RegisterClassExW(&wcx) != 0;
}

/* System colors and opaque solid fills give a color; anything see-through gives none */
static
BOOL
ColorFromValue(
    _In_ DirectUI::Value *pv,
    _Out_ COLORREF *pcr)
{
    const DirectUI::Fill *pfill;

    if (pv->GetType() == (int)DirectUI::ValueType::Int)
    {
        *pcr = ColorFromEnumI(pv->GetInt());
        return TRUE;
    }

    if (pv->GetType() != (int)DirectUI::ValueType::Color)
        return FALSE;

    pfill = pv->GetFill();
    if (pfill->dType != ROSUI_FILL_SOLID || (pfill->ref.cr >> 24) < HWNDFLOAT_OPAQUE_ALPHA)
        return FALSE;

    *pcr = pfill->ref.cr & 0x00FFFFFF;
    return TRUE;
}

static
BOOL
IsSameProperty(
    _In_ const DirectUI::PropertyInfo *ppi,
    _In_ int iIndex,
    _In_ const DirectUI::PropertyInfo *ppiWanted)
{
    return ppi == ppiWanted && (int)(ppi->Flags & 3) == iIndex;
}

template <class T>
static
HRESULT
CreateFloatElement(
    _In_ DWORD dwFlags,
    _In_ int iActive,
    _In_opt_ DirectUI::Element *peParent,
    _Inout_opt_ ULONG *pdwDeferCookie,
    _Outptr_ DirectUI::Element **ppElement)
{
    T *pe;
    HRESULT hr;

    *ppElement = NULL;
    pe = DirectUI::HNewAndZero<T>();
    if (!pe)
        return E_OUTOFMEMORY;

    hr = pe->Initialize(dwFlags, iActive, peParent, pdwDeferCookie);
    if (FAILED(hr))
    {
        pe->Destroy(false);
        return hr;
    }

    *ppElement = pe;
    return S_OK;
}

/* HWNDFloat */

DirectUI::IClassInfo *HWNDFloat::Class = NULL;

HRESULT
WINAPI
HWNDFloat::Create(
    _In_opt_ DirectUI::Element *peParent,
    _Inout_opt_ ULONG *pdwDeferCookie,
    _Outptr_ DirectUI::Element **ppElement)
{
    return CreateFloatElement<HWNDFloat>(1, 3, peParent, pdwDeferCookie, ppElement);
}

HRESULT
WINAPI
HWNDFloat::Register()
{
    return DirectUI::ClassInfo<HWNDFloat, DirectUI::ElementWithHWND,
                               DirectUI::StandardCreator<HWNDFloat>>::Register(
        DUIFRAME_HINST, L"HWNDFloat", NULL, 0, false);
}

/* The windows are made once the element lands in a window, see OnHosted */
HRESULT
HWNDFloat::Initialize(
    _In_ DWORD dwFlags,
    _In_ int iActive,
    _In_opt_ DirectUI::Element *peParent,
    _Inout_opt_ ULONG *pdwDeferCookie)
{
    HRESULT hr;

    hr = DirectUI::Element::Initialize(0, peParent, pdwDeferCookie);
    if (FAILED(hr))
        return hr;

    SetActive(iActive);
    _dwFlags = dwFlags;
    _fCreatePending = TRUE;
    SetRectEmpty(&_rcGadget);
    SetRectEmpty(&_rcCtrl);
    return S_OK;
}

HWND
HWNDFloat::CreateHWND(
    _In_ HWND hwndParent)
{
    return NULL;
}

BOOL
HWNDFloat::OnNotify(
    _In_ UINT uMsg,
    _In_ WPARAM wParam,
    _In_ LPARAM lParam,
    _Out_ LRESULT *plRet)
{
    *plRet = 0;
    return FALSE;
}

BOOL
HWNDFloat::OnMessage(
    _In_ UINT uMsg,
    _In_ WPARAM wParam,
    _In_ LPARAM lParam,
    _Out_ LRESULT *plRet)
{
    *plRet = 0;
    return FALSE;
}

void
HWNDFloat::AdjustWindowRect(
    _Inout_ RECT *prc)
{
}

void
HWNDFloat::OnHosted(
    DirectUI::Element *peNewHost)
{
    DirectUI::DeferCycle *pdc;
    HWND hwndHost = NULL;

    DirectUI::Element::OnHosted(peNewHost);

    if (peNewHost && peNewHost->GetClassInfoW()->IsSubclassOf(DirectUI::HWNDElement::GetClassInfoPtr()))
        hwndHost = static_cast<DirectUI::HWNDElement *>(peNewHost)->GetHWND();

    if (!_fCreatePending)
    {
        if (_hwndSink)
            SetParent(_hwndSink, hwndHost);
    }
    else
    {
        _fCreatePending = FALSE;
        if (RegisterFloatSinkClass())
        {
            _hwndSink = CreateWindowExW(IsRTL() ? WS_EX_LAYOUTRTL : 0, c_szFloatSinkClass, NULL,
                                        WS_CHILD | WS_CLIPSIBLINGS | WS_CLIPCHILDREN, 0, 0, 0, 0,
                                        hwndHost, NULL, NULL, NULL);
        }

        if (_hwndSink)
        {
            AttachWndProcW(_hwndSink, s_SinkWndProc, this);
            EnsureFont();

            _hwndCtrl = CreateHWND(_hwndSink);
            if (_hwndCtrl)
            {
                _pfnCtrlProc = (WNDPROC)GetWindowLongPtrW(_hwndCtrl, GWLP_WNDPROC);
                if (_pfnCtrlProc)
                {
                    AttachWndProcW(_hwndCtrl, s_CtrlWndProc, this);

                    /* duser now reports every placement change, see MessageCallback */
                    SetGadgetStyle(GetDisplayNode(), GS_ADAPTOR, GS_ADAPTOR);
                }
            }
        }
    }

    if (_hwndSink && _hwndCtrl)
    {
        _SyncFont();
        _SyncBackground();
        _SyncVisible(FALSE);
        _SyncText();
    }

    pdc = GetDeferObject();
    if (pdc)
        _SetGroupChanges(this, 1, pdc);
}

/* An element out of any tree keeps its windows, hidden and parentless */
void
HWNDFloat::OnUnHosted(
    DirectUI::Element *peOldHost)
{
    DirectUI::Element::OnUnHosted(peOldHost);

    if (!_hwndSink)
        return;

    SetRectEmpty(&_rcGadget);
    SetWindowPos(_hwndSink, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    SetRectEmpty(&_rcCtrl);
    ShowWindow(_hwndSink, SW_HIDE);
    SetParent(_hwndSink, NULL);
}

void
HWNDFloat::OnDestroy()
{
    DirectUI::Element::OnDestroy();

    if (_hwndSink)
    {
        DestroyWindow(_hwndSink);
        _hwndSink = NULL;
    }
    _ResetFont();
    if (_hbrBack)
    {
        DeleteObject(_hbrBack);
        _hbrBack = NULL;
    }
}

/* Keys and mouse input that reached the element go on to the control */
void
HWNDFloat::OnInput(
    DirectUI::InputEvent *pie)
{
    if (pie->nStage != GMF_DIRECT || !_pfnCtrlProc || IsDestroyed())
    {
        DirectUI::Element::OnInput(pie);
        return;
    }

    if (pie->nDevice == GINPUT_KEYBOARD)
    {
        DirectUI::KeyboardEvent *pke = static_cast<DirectUI::KeyboardEvent *>(pie);

        if (_dwFlags & HWNDFLOAT_NOKEYFORWARD)
            return;

        if (pie->nCode >= _countof(c_rguKeyMessages))
        {
            DirectUI::Element::OnInput(pie);
            return;
        }

        if (!CallWindowProcW(_pfnCtrlProc, _hwndCtrl, c_rguKeyMessages[pie->nCode], pke->ch,
                             MAKELPARAM(pke->cRep, pke->wFlags)))
        {
            pie->fHandled = true;
        }
        return;
    }

    if (pie->nDevice == GINPUT_MOUSE)
    {
        DirectUI::MouseEvent *pme = static_cast<DirectUI::MouseEvent *>(pie);
        RECT rcGadget;
        RECT rcSink;
        RECT rcCtrl;
        POINT pt;
        HWND hwndTarget;
        HWND hwndParent;
        WPARAM wParam = 0;
        UINT uMsg;
        int iButton;

        if (_dwFlags & HWNDFLOAT_NOMOUSEFORWARD)
            return;

        iButton = pme->bButton ? pme->bButton - 1 : 0;
        if (pie->nCode > GMOUSE_MAX || iButton < 0 || iButton > 2)
        {
            DirectUI::Element::OnInput(pie);
            return;
        }

        /* Wheel input stays with the element tree */
        if (pie->nCode == GMOUSE_WHEEL)
            return;

        uMsg = c_rguMouseMessages[pie->nCode][iButton];

        if (pie->uModifiers & GMODIFIER_LBUTTON)
            wParam |= MK_LBUTTON;
        if (pie->uModifiers & GMODIFIER_RBUTTON)
            wParam |= MK_RBUTTON;
        if (pie->uModifiers & GMODIFIER_MBUTTON)
            wParam |= MK_MBUTTON;
        if (pie->uModifiers & GMODIFIER_CONTROL)
            wParam |= MK_CONTROL;
        if (pie->uModifiers & GMODIFIER_SHIFT)
            wParam |= MK_SHIFT;

        /* The point is in host window pixels; a drag keeps it as it is */
        pt = pme->ptClientPxl;
        hwndTarget = _hwndCtrl;
        if (pie->nCode != GMOUSE_DRAG)
        {
            hwndParent = ::GetParent(_hwndSink);
            GetGadgetRect(GetDisplayNode(), &rcGadget, 0);
            GetWindowRect(_hwndSink, &rcSink);
            MapWindowPoints(NULL, hwndParent, (POINT *)&rcSink, 2);
            pt.x += rcSink.left - rcGadget.left;
            pt.y += rcSink.top - rcGadget.top;

            GetWindowRect(_hwndCtrl, &rcCtrl);
            MapWindowPoints(NULL, hwndParent, (POINT *)&rcCtrl, 2);
            if (PtInRect(&rcCtrl, pt))
                MapWindowPoints(hwndParent, _hwndCtrl, &pt, 1);
            else
                hwndTarget = _hwndSink;
        }

        if (hwndTarget == _hwndCtrl)
            CallWindowProcW(_pfnCtrlProc, _hwndCtrl, uMsg, wParam, MAKELPARAM(pt.x, pt.y));
        else
            SendMessageW(_hwndSink, uMsg, wParam, MAKELPARAM(pt.x, pt.y));
        pie->fHandled = true;
        return;
    }

    DirectUI::Element::OnInput(pie);
}

void
HWNDFloat::OnPropertyChanged(
    _In_ const DirectUI::PropertyInfo *ppi,
    _In_ int iIndex,
    _In_opt_ DirectUI::Value *pvOld,
    _In_opt_ DirectUI::Value *pvNew)
{
    if (_hwndCtrl)
    {
        if (IsSameProperty(ppi, iIndex, FontFaceProp()) || IsSameProperty(ppi, iIndex, FontSizeProp()) ||
            IsSameProperty(ppi, iIndex, FontWeightProp()) || IsSameProperty(ppi, iIndex, FontStyleProp()) ||
            IsSameProperty(ppi, iIndex, FontQualityProp()))
        {
            _ResetFont();
            _SyncFont();
        }
        else if (IsSameProperty(ppi, iIndex, BackgroundProp()))
        {
            _SyncBackground();
        }
        else if (IsSameProperty(ppi, iIndex, ContentProp()))
        {
            _SyncText();
        }
        else if (IsSameProperty(ppi, iIndex, VisibleProp()))
        {
            _SyncVisible(TRUE);
        }
        else if (IsSameProperty(ppi, iIndex, AccNameProp()) && _hwndSink)
        {
            DirectUI::Value *pv = GetValue(AccNameProp, 2, NULL);

            SetWindowTextW(_hwndSink, pv->GetString());
            pv->Release();
        }

        /* Key focus in the tree pulls Win32 focus into the control */
        if (ppi == KeyFocusedProp() && iIndex == 1 && pvNew &&
            pvNew->GetType() != (int)DirectUI::ValueType::Unavailable)
        {
            HWND hwndFocus = GetFocus();

            if (hwndFocus != _hwndCtrl && !IsChild(_hwndCtrl, hwndFocus))
                SetFocus(_hwndCtrl);
        }
    }

    if (ppi != KeyFocusedProp() || iIndex != 2)
        DirectUI::Element::OnPropertyChanged(ppi, iIndex, pvOld, pvNew);
}

void
HWNDFloat::Paint(
    _In_ HDC hdc,
    _In_ const RECT *prcBounds,
    _In_opt_ const RECT *prcInvalid,
    _Out_opt_ RECT *prcSkipBorder,
    _Out_opt_ RECT *prcSkipContent)
{
    RECT rcSkipContent;

    DirectUI::Element::Paint(hdc, prcBounds, prcInvalid, prcSkipBorder, &rcSkipContent);
    if (prcSkipContent)
        *prcSkipContent = rcSkipContent;

    if (_hwndCtrl && (_dwFlags & HWNDFLOAT_UPDATEONPAINT))
        UpdateWindow(_hwndCtrl);
}

UINT
HWNDFloat::MessageCallback(
    _In_ GMSG *pmsg)
{
    UINT uCode;

    if (pmsg->Gadget != GetDisplayNode() || pmsg->Message != DUSER_SYNCADAPTOR)
        return DUSER_RESULT_UNHANDLED;
    if (!_hwndSink || !_hwndCtrl)
        return DUSER_RESULT_UNHANDLED;

    uCode = ((SyncAdaptorMsg *)pmsg)->Code;
    if (uCode < ROSUI_SYNC_RECT || uCode > ROSUI_SYNC_PARENT)
        return DUSER_RESULT_UNHANDLED;

    SyncRect(TRUE, FALSE, FALSE);
    return DUSER_RESULT_HANDLED2;
}

/* The element owns a copy of the cached font, so the control keeps it across cache flushes */
HFONT
HWNDFloat::EnsureFont()
{
    DirectUI::FontCache *pfc;
    DirectUI::Value *pvFace = NULL;
    const WCHAR *pszFace;
    LOGFONTW lf;
    HFONT hfont;

    if (_hfont)
        return _hfont;

    pfc = GetFontCache();
    if (!pfc)
        return NULL;

    pszFace = (const WCHAR *)GetFontFace(&pvFace);
    hfont = pfc->CheckOutFont(pszFace ? pszFace : L"", GetFontSize(), GetFontWeight(), GetFontStyle(),
                              GetFontQuality(), 0);
    ZeroMemory(&lf, sizeof(lf));
    if (hfont)
        GetObjectW(hfont, sizeof(lf), &lf);
    pfc->CheckInFont();
    if (pvFace)
        pvFace->Release();

    _hfont = CreateFontIndirectW(&lf);
    return _hfont;
}

void
HWNDFloat::_ResetFont()
{
    if (!_hfont)
        return;

    if (_hwndCtrl)
        SendMessageW(_hwndCtrl, WM_SETFONT, 0, FALSE);
    DeleteObject(_hfont);
    _hfont = NULL;
}

void
HWNDFloat::_SyncFont()
{
    HFONT hfont;

    if (IsDestroyed())
        return;

    hfont = EnsureFont();
    if (_hwndCtrl)
        SendMessageW(_hwndCtrl, WM_SETFONT, (WPARAM)hfont, TRUE);
}

void
HWNDFloat::_SyncBackground()
{
    DirectUI::Value *pv;

    if (IsDestroyed())
        return;

    _crBack = 0;
    _crFore = 0;
    if (_hbrBack)
    {
        DeleteObject(_hbrBack);
        _hbrBack = NULL;
    }

    pv = GetValue(BackgroundProp, 2, NULL);
    if (ColorFromValue(pv, &_crBack))
        _hbrBack = CreateSolidBrush(_crBack);
    pv->Release();

    pv = GetValue(ForegroundProp, 2, NULL);
    ColorFromValue(pv, &_crFore);
    pv->Release();

    RedrawWindow(_hwndCtrl, NULL, NULL, RDW_INVALIDATE | RDW_ALLCHILDREN);
}

void
HWNDFloat::_SyncVisible(
    _In_ BOOL fSyncRect)
{
    BOOL fVisible;

    if (IsDestroyed())
        return;

    fVisible = GetVisible();
    if (fVisible && fSyncRect)
        SyncRect(TRUE, FALSE, FALSE);
    ShowWindow(_hwndSink, fVisible ? SW_SHOW : SW_HIDE);
}

void
HWNDFloat::_SyncText()
{
    DirectUI::Value *pv = NULL;
    const WCHAR *pszContent;
    WCHAR szCurrent[MAX_PATH];

    if (IsDestroyed() || !(_dwFlags & HWNDFLOAT_SYNCTEXT))
        return;

    pszContent = GetContentString(&pv);
    if (!pszContent)
        pszContent = L"";

    /* Setting the same text again would reset the caret */
    GetWindowTextW(_hwndCtrl, szCurrent, _countof(szCurrent));
    if (wcscmp(szCurrent, pszContent))
        SetWindowTextW(_hwndCtrl, pszContent);

    if (pv)
        pv->Release();
}

/*
 * The sink covers the content rect of the element. fMove also moves it; fForce resizes it
 * even when the element did not move; fKeepZOrder keeps the stacking when focus is elsewhere.
 */
void
HWNDFloat::SyncRect(
    _In_ BOOL fMove,
    _In_ BOOL fForce,
    _In_ BOOL fKeepZOrder)
{
    DirectUI::Value *pv;
    const RECT *prcInset;
    RECT rcGadget;
    RECT rc;
    HWND hwndFocus;
    UINT uFlags;
    BOOL fResized;

    GetGadgetRect(GetDisplayNode(), &rcGadget, 0);
    if (IsRectEmpty(&rcGadget))
    {
        SetWindowPos(_hwndSink, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        _rcGadget = rcGadget;
        _rcCtrl = rcGadget;
        return;
    }

    if (!GetParent())
        return;

    rc = rcGadget;
    prcInset = GetBorderThickness(&pv);
    rc.left += prcInset->left;
    rc.top += prcInset->top;
    rc.right -= prcInset->right;
    rc.bottom -= prcInset->bottom;
    pv->Release();

    prcInset = GetPadding(&pv);
    rc.left += prcInset->left;
    rc.top += prcInset->top;
    rc.right -= prcInset->right;
    rc.bottom -= prcInset->bottom;
    pv->Release();

    if ((EqualRect(&rcGadget, &_rcGadget) && !fForce) || IsDestroyed() || !GetVisible())
        return;

    AdjustWindowRect(&rc);

    fResized = (rc.right - rc.left) != (_rcCtrl.right - _rcCtrl.left) ||
               (rc.bottom - rc.top) != (_rcCtrl.bottom - _rcCtrl.top);
    _rcGadget = rcGadget;
    _rcCtrl = rc;

    uFlags = SWP_NOACTIVATE;
    if (!fMove)
        uFlags |= SWP_NOMOVE;
    if (!fResized)
        uFlags |= SWP_NOSIZE;

    if (rc.right < rc.left)
        rc.right = rc.left;
    if (rc.bottom < rc.top)
        rc.bottom = rc.top;

    hwndFocus = GetFocus();
    if (hwndFocus != _hwndSink && !IsChild(_hwndSink, hwndFocus) && !fKeepZOrder)
        uFlags |= SWP_NOZORDER;

    if (fResized)
        SetWindowPos(_hwndCtrl, NULL, 0, 0, rc.right - rc.left, rc.bottom - rc.top, uFlags | SWP_NOMOVE);
    SetWindowPos(_hwndSink, _hwndInsertAfter, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top,
                 uFlags | SWP_NOOWNERZORDER | SWP_DEFERERASE);
    RedrawWindow(::GetParent(_hwndSink), NULL, NULL, RDW_INVALIDATE | RDW_UPDATENOW);
}

/* Static and button children paint on the element's opaque background */
BOOL
HWNDFloat::_GetStaticColor(
    _In_ HDC hdc,
    _Out_ LRESULT *plRet)
{
    *plRet = 0;
    if (!hdc || !_hbrBack)
        return FALSE;

    SetBkColor(hdc, _crBack);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, _crFore);
    *plRet = (LRESULT)_hbrBack;
    return TRUE;
}

/* The sink shows whatever the parent paints behind it; a mirrored DC is flipped back first */
BOOL
HWNDFloat::_EraseBkgnd(
    _In_ HDC hdc)
{
    POINT ptOrigin = { 0, 0 };
    POINT ptEdge;
    RECT rcClip;
    DWORD dwLayout = GDI_ERROR;
    BOOL fMirrored = IsRTL();
    BOOL fErased;

    if (fMirrored)
    {
        GetViewportOrgEx(hdc, &ptOrigin);
        GetClipBox(hdc, &rcClip);
        ptEdge.x = rcClip.right;
        ptEdge.y = rcClip.top;
        LPtoDP(hdc, &ptEdge, 1);
        dwLayout = ::GetLayout(hdc);
        if (dwLayout != GDI_ERROR)
            ::SetLayout(hdc, dwLayout & ~LAYOUT_RTL);
        SetViewportOrgEx(hdc, ptEdge.x + 1, ptOrigin.y, NULL);
    }

    fErased = SUCCEEDED(DrawThemeParentBackground(_hwndSink, hdc, NULL));

    if (fMirrored)
    {
        if (dwLayout != GDI_ERROR)
            ::SetLayout(hdc, dwLayout);
        SetViewportOrgEx(hdc, ptOrigin.x, ptOrigin.y, NULL);
    }
    return fErased;
}

BOOL
CALLBACK
HWNDFloat::s_SinkWndProc(
    _In_opt_ void *pvThis,
    _In_ HWND hwnd,
    _In_ UINT uMsg,
    _In_ WPARAM wParam,
    _In_ LPARAM lParam,
    _Out_ LRESULT *plRet)
{
    HWNDFloat *pThis = (HWNDFloat *)pvThis;

    if (pThis->OnMessage(uMsg, wParam, lParam, plRet))
        return TRUE;

    switch (uMsg)
    {
        case WM_COMMAND:
        case WM_NOTIFY:
            return pThis->OnNotify(uMsg, wParam, lParam, plRet);

        case WM_CTLCOLORBTN:
        case WM_CTLCOLORSTATIC:
            return pThis->_GetStaticColor((HDC)wParam, plRet);

        case WM_PRINTCLIENT:
            *plRet = 0;
            return TRUE;

        case WM_ERASEBKGND:
            if (!pThis->_EraseBkgnd((HDC)wParam))
                return FALSE;
            *plRet = TRUE;
            return TRUE;

        case WM_GETFONT:
            *plRet = (LRESULT)pThis->_hfont;
            return TRUE;

        case WM_DESTROY:
            pThis->_hwndSink = NULL;
            return FALSE;
    }
    return FALSE;
}

BOOL
CALLBACK
HWNDFloat::s_CtrlWndProc(
    _In_opt_ void *pvThis,
    _In_ HWND hwnd,
    _In_ UINT uMsg,
    _In_ WPARAM wParam,
    _In_ LPARAM lParam,
    _Out_ LRESULT *plRet)
{
    HWNDFloat *pThis = (HWNDFloat *)pvThis;
    BOOL fForward = !(pThis->_dwFlags & HWNDFLOAT_NOKEYFORWARD);

    *plRet = 0;
    switch (uMsg)
    {
        case WM_DESTROY:
            pThis->_hwndCtrl = NULL;
            pThis->_pfnCtrlProc = NULL;
            return FALSE;

        case WM_SETFOCUS:
            if (fForward)
                pThis->SetKeyFocus();
            return FALSE;

        case WM_KILLFOCUS:
        case WM_CAPTURECHANGED:
            if (fForward)
                ForwardGadgetMessage(pThis->GetDisplayNode(), uMsg, wParam, lParam, plRet);
            return FALSE;

        /* Keys go through the element tree and come back to the control in OnInput */
        case WM_KEYDOWN:
        case WM_KEYUP:
        case WM_CHAR:
        case WM_SYSKEYDOWN:
        case WM_SYSKEYUP:
        case WM_SYSCHAR:
            if (!fForward)
                return FALSE;
            return ForwardGadgetMessage(pThis->GetDisplayNode(), uMsg, wParam, lParam, plRet);
    }

    return pThis->OnMessage(uMsg, wParam, lParam, plRet);
}

/* CEditElement */

static DirectUI::PropertyInfoData s_pidEditThemeSubApp;
static DirectUI::PropCapability s_pcEditString = { DirectUI::ValueType::String, 0, UINT_MAX };

static const DirectUI::PropertyInfo s_piEditThemeSubApp =
    { L"ThemeSubApp", 6, 0, &s_pcEditString, NULL, DirectUI::Value::GetStringNull, &s_pidEditThemeSubApp };

static const DirectUI::PropertyInfo *const c_rgpiEditElement[] =
{
    &s_piEditThemeSubApp,
};

const DirectUI::PropertyInfo *const CEditElement::ThemeSubAppProp = &s_piEditThemeSubApp;
DirectUI::IClassInfo *CEditElement::Class = NULL;

/* The property control that edits a value comes in once an edit starts */
HRESULT
WINAPI
CEditElement::Create(
    _In_opt_ DirectUI::Element *peParent,
    _Inout_opt_ ULONG *pdwDeferCookie,
    _Outptr_ DirectUI::Element **ppElement)
{
    return CreateFloatElement<CEditElement>(0, 1, peParent, pdwDeferCookie, ppElement);
}

HRESULT
WINAPI
CEditElement::Register()
{
    return DirectUI::ClassInfo<CEditElement, HWNDFloat, DirectUI::StandardCreator<CEditElement>>::Register(
        DUIFRAME_HINST, L"InplaceEdit", c_rgpiEditElement, _countof(c_rgpiEditElement), false);
}

/* CAppControlHost */

DirectUI::IClassInfo *CAppControlHost::Class = NULL;

HRESULT
WINAPI
CAppControlHost::Create(
    _In_opt_ DirectUI::Element *peParent,
    _Inout_opt_ ULONG *pdwDeferCookie,
    _Outptr_ DirectUI::Element **ppElement)
{
    HRESULT hr;

    hr = CreateFloatElement<CAppControlHost>(0, 3, peParent, pdwDeferCookie, ppElement);
    if (SUCCEEDED(hr))
        (*ppElement)->SetAccessible(true);
    return hr;
}

HRESULT
WINAPI
CAppControlHost::Register()
{
    return DirectUI::ClassInfo<CAppControlHost, HWNDFloat, DirectUI::StandardCreator<CAppControlHost>>::Register(
        DUIFRAME_HINST, L"AppControlHost", NULL, 0, false);
}
