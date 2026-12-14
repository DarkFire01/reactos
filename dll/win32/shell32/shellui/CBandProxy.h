/*
 * PROJECT:     shell32
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Band proxy that routes band navigation to the hosting browser
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

extern const IID IID_IShellBandProxy;

struct DECLSPEC_NOVTABLE
IShellBandProxy : public IUnknown
{
    STDMETHOD(SetSite)(
        _In_opt_ IUnknown *punkSite) PURE;
    STDMETHOD(CreateNewWindow)(
        _Outptr_result_maybenull_ IUnknown **ppunk) PURE;
    STDMETHOD(GetBrowserWindow)(
        _Outptr_result_maybenull_ IUnknown **ppunk) PURE;
    STDMETHOD(IsConnected)() PURE;
    STDMETHOD(NavigateToPIDL)(
        _In_ PCIDLIST_ABSOLUTE pidl,
        _In_opt_ VARIANT *pvarFlags) PURE;
    STDMETHOD(NavigateToURL)(
        _In_ PCWSTR pszUrl,
        _In_opt_ VARIANT *pvarFlags) PURE;
};

class CBandProxy :
    public CComCoClass<CBandProxy, &CLSID_BandProxy>,
    public CComObjectRootEx<CComMultiThreadModelNoCS>,
    public IShellBandProxy,
    public IObjectWithSite,
    public IServiceProvider
{
private:
    CComPtr<IUnknown> m_pSite;
    CComPtr<IWebBrowser2> m_pBrowser;
    BOOL m_bBrowserQueried;

    HRESULT QueryBrowser(
        _In_ REFIID riid,
        _Outptr_result_maybenull_ void **ppv);

    static void RevealBrowser(
        _In_ IUnknown *punkBrowser);

public:
    CBandProxy();

    // *** IShellBandProxy and IObjectWithSite ***
    STDMETHODIMP SetSite(
        _In_opt_ IUnknown *punkSite) override;

    // *** IShellBandProxy methods ***
    STDMETHODIMP CreateNewWindow(
        _Outptr_result_maybenull_ IUnknown **ppunk) override;
    STDMETHODIMP GetBrowserWindow(
        _Outptr_result_maybenull_ IUnknown **ppunk) override;
    STDMETHODIMP IsConnected() override;
    STDMETHODIMP NavigateToPIDL(
        _In_ PCIDLIST_ABSOLUTE pidl,
        _In_opt_ VARIANT *pvarFlags) override;
    STDMETHODIMP NavigateToURL(
        _In_ PCWSTR pszUrl,
        _In_opt_ VARIANT *pvarFlags) override;

    // *** IObjectWithSite methods ***
    STDMETHODIMP GetSite(
        _In_ REFIID riid,
        _Outptr_result_maybenull_ void **ppvSite) override;

    // *** IServiceProvider methods ***
    STDMETHODIMP QueryService(
        _In_ REFGUID guidService,
        _In_ REFIID riid,
        _Outptr_result_maybenull_ void **ppv) override;

    DECLARE_REGISTRY_RESOURCEID(IDR_BANDPROXY)
    DECLARE_NOT_AGGREGATABLE(CBandProxy)

    DECLARE_PROTECT_FINAL_CONSTRUCT()

    BEGIN_COM_MAP(CBandProxy)
        COM_INTERFACE_ENTRY_IID(IID_IShellBandProxy, IShellBandProxy)
        COM_INTERFACE_ENTRY_IID(IID_IObjectWithSite, IObjectWithSite)
        COM_INTERFACE_ENTRY_IID(IID_IServiceProvider, IServiceProvider)
    END_COM_MAP()
};
