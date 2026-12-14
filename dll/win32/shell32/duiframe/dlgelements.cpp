/*
 * PROJECT:     shell32
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Elements of the common item dialog and the search page that the frame markup names
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "precomp.h"

/* CCIDGroupControl */

DirectUI::IClassInfo *CCIDGroupControl::Class = NULL;

HRESULT
WINAPI
CCIDGroupControl::Create(
    _In_opt_ DirectUI::Element *peParent,
    _Inout_opt_ ULONG *pdwDeferCookie,
    _Outptr_ DirectUI::Element **ppElement)
{
    return DirectUI::CreateAndInit<CCIDGroupControl, UINT>(0, peParent, pdwDeferCookie, ppElement);
}

HRESULT
WINAPI
CCIDGroupControl::Register()
{
    return DirectUI::ClassInfo<CCIDGroupControl, DirectUI::Element,
                               DirectUI::StandardCreator<CCIDGroupControl>>::Register(
        DUIFRAME_HINST, L"CIDGroupControl", NULL, 0, false);
}

/* CDialogModuleInner */

void
CDialogModuleInner::OnDestroy()
{
    DirectUI::Element::OnDestroy();
    SetSite(NULL);
}

/* The controls are made from the file dialog behind the site, which only the common item dialog offers */
HRESULT
CDialogModuleInner::SetSite(
    _In_opt_ IUnknown *punkSite)
{
    if (punkSite == _punkSite)
        return S_OK;

    if (_punkSite)
        _punkSite->Release();
    _punkSite = punkSite;
    if (_punkSite)
        _punkSite->AddRef();
    return S_OK;
}

template <class T>
static
HRESULT
CreateDialogInner(
    _In_opt_ DirectUI::Element *peParent,
    _Inout_opt_ ULONG *pdwDeferCookie,
    _Outptr_ T **ppElement)
{
    T *pe;
    HRESULT hr;

    *ppElement = NULL;
    pe = DirectUI::HNewAndZero<T>();
    if (!pe)
        return E_OUTOFMEMORY;

    hr = pe->Initialize(0, peParent, pdwDeferCookie);
    if (SUCCEEDED(hr))
        hr = pe->SetActive(0);
    if (FAILED(hr))
    {
        pe->Destroy(false);
        return hr;
    }

    *ppElement = pe;
    return S_OK;
}

/* CAppControlsModuleInner */

DirectUI::IClassInfo *CAppControlsModuleInner::Class = NULL;

HRESULT
WINAPI
CAppControlsModuleInner::Create(
    _In_opt_ DirectUI::Element *peParent,
    _Inout_opt_ ULONG *pdwDeferCookie,
    _Outptr_ DirectUI::Element **ppElement)
{
    CAppControlsModuleInner *pe;
    HRESULT hr;

    hr = CreateDialogInner(peParent, pdwDeferCookie, &pe);
    if (FAILED(hr))
    {
        *ppElement = NULL;
        return hr;
    }

    pe->SetAccessible(true);
    *ppElement = pe;
    return S_OK;
}

HRESULT
WINAPI
CAppControlsModuleInner::Register()
{
    return DirectUI::ClassInfo<CAppControlsModuleInner, DirectUI::Element,
                               DirectUI::StandardCreator<CAppControlsModuleInner>>::Register(
        DUIFRAME_HINST, L"AppControlsModuleInner", NULL, 0, false);
}

/* CSaveControlsModuleInner */

DirectUI::IClassInfo *CSaveControlsModuleInner::Class = NULL;

HRESULT
WINAPI
CSaveControlsModuleInner::Create(
    _In_opt_ DirectUI::Element *peParent,
    _Inout_opt_ ULONG *pdwDeferCookie,
    _Outptr_ DirectUI::Element **ppElement)
{
    DirectUI::Layout *pLayout = NULL;
    CSaveControlsModuleInner *pe;
    HRESULT hr;

    *ppElement = NULL;
    hr = CreateDialogInner(peParent, pdwDeferCookie, &pe);
    if (FAILED(hr))
        return hr;

    hr = DirectUI::BorderLayout::Create(&pLayout);
    if (SUCCEEDED(hr))
        hr = pe->SetLayout(pLayout);
    if (FAILED(hr))
    {
        pe->Destroy(false);
        return hr;
    }

    *ppElement = pe;
    return S_OK;
}

HRESULT
WINAPI
CSaveControlsModuleInner::Register()
{
    return DirectUI::ClassInfo<CSaveControlsModuleInner, DirectUI::Element,
                               DirectUI::StandardCreator<CSaveControlsModuleInner>>::Register(
        DUIFRAME_HINST, L"SaveControlsModuleInner", NULL, 0, false);
}

/* CSaveDialogPreviewMetadataInner */

DirectUI::IClassInfo *CSaveDialogPreviewMetadataInner::Class = NULL;

HRESULT
WINAPI
CSaveDialogPreviewMetadataInner::Create(
    _In_opt_ DirectUI::Element *peParent,
    _Inout_opt_ ULONG *pdwDeferCookie,
    _Outptr_ DirectUI::Element **ppElement)
{
    CSaveDialogPreviewMetadataInner *pe;
    HRESULT hr;

    *ppElement = NULL;
    pe = DirectUI::HNewAndZero<CSaveDialogPreviewMetadataInner>();
    if (!pe)
        return E_OUTOFMEMORY;

    hr = _InitializePane(pe, peParent, pdwDeferCookie);
    if (SUCCEEDED(hr))
        *ppElement = pe;
    return hr;
}

HRESULT
WINAPI
CSaveDialogPreviewMetadataInner::Register()
{
    return DirectUI::ClassInfo<CSaveDialogPreviewMetadataInner, CPreviewMetadataInner,
                               DirectUI::StandardCreator<CSaveDialogPreviewMetadataInner>>::Register(
        DUIFRAME_HINST, L"SaveDialogPreviewMetadataInner", NULL, 0, false);
}

/* CSearchPageText */

DirectUI::IClassInfo *CSearchPageText::Class = NULL;

HRESULT
WINAPI
CSearchPageText::Create(
    _In_opt_ DirectUI::Element *peParent,
    _Inout_opt_ ULONG *pdwDeferCookie,
    _Outptr_ DirectUI::Element **ppElement)
{
    CSearchPageText *pe;
    HRESULT hr;

    *ppElement = NULL;
    pe = DirectUI::HNewAndZero<CSearchPageText>();
    if (!pe)
        return E_OUTOFMEMORY;

    hr = pe->Initialize(0, peParent, pdwDeferCookie);
    if (SUCCEEDED(hr))
        hr = pe->SetActive(3);
    if (FAILED(hr))
    {
        pe->Destroy(false);
        return hr;
    }

    *ppElement = pe;
    return S_OK;
}

HRESULT
WINAPI
CSearchPageText::Register()
{
    return DirectUI::ClassInfo<CSearchPageText, CElementWithSite,
                               DirectUI::StandardCreator<CSearchPageText>>::Register(
        DUIFRAME_HINST, L"SearchPageText", NULL, 0, false);
}
