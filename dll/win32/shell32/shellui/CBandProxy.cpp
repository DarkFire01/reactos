/*
 * PROJECT:     shell32
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Band proxy that routes band navigation to the hosting browser
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "shellui.h"
#include <propvarutil.h>

const IID IID_IShellBandProxy =
    { 0x924502a7, 0xcc8e, 0x4f60, { 0xae, 0x1f, 0xf7, 0x0c, 0x0a, 0x2b, 0x7a, 0x7c } };

static HRESULT
BandProxy_LastErrorResult(VOID)
{
    HRESULT hr = HRESULT_FROM_WIN32(GetLastError());

    return FAILED(hr) ? hr : E_FAIL;
}

static HRESULT
BandProxy_Navigate(
    _In_ IWebBrowser2 *pBrowser,
    _In_ VARIANT *pvarTarget,
    _In_opt_ VARIANT *pvarFlags)
{
    VARIANT varEmpty;

    VariantInit(&varEmpty);
    return pBrowser->Navigate2(pvarTarget, pvarFlags, &varEmpty, &varEmpty, &varEmpty);
}

CBandProxy::CBandProxy() :
    m_bBrowserQueried(FALSE)
{
}

/* The browser is looked up once per site, never inside the desktop */
HRESULT
CBandProxy::QueryBrowser(
    _In_ REFIID riid,
    _Outptr_result_maybenull_ void **ppv)
{
    if (!m_bBrowserQueried)
    {
        CComPtr<IUnknown> pDesktop;

        m_bBrowserQueried = TRUE;
        if (FAILED(IUnknown_QueryService(m_pSite, SID_SShellDesktop, IID_PPV_ARG(IUnknown, &pDesktop))))
            IUnknown_QueryService(m_pSite, SID_SWebBrowserApp, IID_PPV_ARG(IWebBrowser2, &m_pBrowser));
    }

    *ppv = NULL;
    if (!m_pBrowser)
        return E_FAIL;

    return m_pBrowser->QueryInterface(riid, ppv);
}

/* Shows the browser and brings its frame back if it is minimized */
void
CBandProxy::RevealBrowser(
    _In_ IUnknown *punkBrowser)
{
    CComPtr<IWebBrowserApp> pApp;
    CComPtr<IOleWindow> pTopWindow;
    HWND hwndTop = NULL;

    if (FAILED(punkBrowser->QueryInterface(IID_PPV_ARG(IWebBrowserApp, &pApp))))
        return;

    pApp->put_Visible(TRUE);

    if (SUCCEEDED(IUnknown_QueryService(punkBrowser, SID_STopLevelBrowser, IID_PPV_ARG(IOleWindow, &pTopWindow))) &&
        SUCCEEDED(pTopWindow->GetWindow(&hwndTop)) &&
        IsIconic(hwndTop))
    {
        ShowWindow(hwndTop, SW_RESTORE);
    }
}

STDMETHODIMP
CBandProxy::SetSite(
    _In_opt_ IUnknown *punkSite)
{
    m_bBrowserQueried = FALSE;
    m_pBrowser.Release();
    m_pSite = punkSite;
    return S_OK;
}

STDMETHODIMP
CBandProxy::CreateNewWindow(
    _Outptr_result_maybenull_ IUnknown **ppunk)
{
    *ppunk = NULL;
    return E_NOTIMPL;
}

STDMETHODIMP
CBandProxy::GetBrowserWindow(
    _Outptr_result_maybenull_ IUnknown **ppunk)
{
    return QueryBrowser(IID_PPV_ARG(IUnknown, ppunk));
}

STDMETHODIMP
CBandProxy::IsConnected()
{
    CComPtr<IUnknown> punkBrowser;

    return QueryBrowser(IID_PPV_ARG(IUnknown, &punkBrowser));
}

STDMETHODIMP
CBandProxy::NavigateToPIDL(
    _In_ PCIDLIST_ABSOLUTE pidl,
    _In_opt_ VARIANT *pvarFlags)
{
    CComPtr<IWebBrowser2> pBrowser;
    CComPtr<IShellFolder> psfParent;
    CComPtr<IContextMenu> pcm;
    PCUITEMID_CHILD pidlChild;
    HRESULT hrBrowser;
    HRESULT hr;

    hrBrowser = QueryBrowser(IID_PPV_ARG(IWebBrowser2, &pBrowser));
    if (SUCCEEDED(hrBrowser))
    {
        VARIANT varTarget;

        RevealBrowser(pBrowser);

        VariantInit(&varTarget);
        hr = InitVariantFromBuffer(pidl, ILGetSize(pidl), &varTarget);
        if (FAILED(hr))
            return hr;

        hr = BandProxy_Navigate(pBrowser, &varTarget, pvarFlags);
        VariantClear(&varTarget);
        return hr;
    }

    /* No browser to drive, so open the item through its default verb */
    if (FAILED(SHBindToParent(pidl, IID_PPV_ARG(IShellFolder, &psfParent), &pidlChild)))
        return hrBrowser;

    hr = psfParent->GetUIObjectOf(NULL, 1, &pidlChild, IID_IContextMenu, NULL, (void **)&pcm);
    if (FAILED(hr))
        return hr;

    return SHInvokeCommandOnContextMenu(NULL, NULL, pcm, CMIC_MASK_FLAG_NO_UI, NULL);
}

STDMETHODIMP
CBandProxy::NavigateToURL(
    _In_ PCWSTR pszUrl,
    _In_opt_ VARIANT *pvarFlags)
{
    CComPtr<IWebBrowser2> pBrowser;
    VARIANT varTarget;
    HRESULT hr;

    if (FAILED(QueryBrowser(IID_PPV_ARG(IWebBrowser2, &pBrowser))))
    {
        SHELLEXECUTEINFOW sei;

        ZeroMemory(&sei, sizeof(sei));
        sei.cbSize = sizeof(sei);
        sei.lpFile = pszUrl;
        sei.nShow = SW_SHOWNORMAL;
        if (!ShellExecuteExW(&sei))
            return BandProxy_LastErrorResult();

        return S_OK;
    }

    RevealBrowser(pBrowser);

    VariantInit(&varTarget);
    V_VT(&varTarget) = VT_BSTR;
    V_BSTR(&varTarget) = SysAllocString(pszUrl);
    if (!V_BSTR(&varTarget))
        return E_OUTOFMEMORY;

    hr = BandProxy_Navigate(pBrowser, &varTarget, pvarFlags);
    VariantClear(&varTarget);
    return hr;
}

STDMETHODIMP
CBandProxy::GetSite(
    _In_ REFIID riid,
    _Outptr_result_maybenull_ void **ppvSite)
{
    *ppvSite = NULL;
    if (!m_pSite)
        return E_FAIL;

    return m_pSite->QueryInterface(riid, ppvSite);
}

STDMETHODIMP
CBandProxy::QueryService(
    _In_ REFGUID guidService,
    _In_ REFIID riid,
    _Outptr_result_maybenull_ void **ppv)
{
    return IUnknown_QueryService(m_pSite, guidService, riid, ppv);
}
