/*
 * PROJECT:     ReactOS Runtime Metadata
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     MetaDataGetDispenser and the metadata dispenser object
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "precomp.h"

const IID MdIidUnknown = { 0x00000000, 0x0000, 0x0000, { 0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46 } };
const IID MdIidImport = { 0x7dac8207, 0xd3ae, 0x4c75, { 0x9b, 0x67, 0x92, 0x80, 0x1a, 0x49, 0x7d, 0x44 } };
const IID MdIidImport2 = { 0xfce5efa0, 0x8bba, 0x4f8e, { 0xa0, 0x36, 0x8f, 0x20, 0x22, 0xb0, 0x84, 0x66 } };
const IID MdIidAssemblyImport = { 0xee62470b, 0xe94b, 0x424e, { 0x9b, 0x7c, 0x2f, 0x00, 0xc9, 0x24, 0x9f, 0x93 } };
const IID MdIidTables = { 0xd8f579ab, 0x402d, 0x4b8e, { 0x82, 0xd9, 0x5d, 0x63, 0xb1, 0x06, 0x5c, 0x68 } };
const IID MdIidTables2 = { 0xbadb5f70, 0x58da, 0x43a9, { 0xa1, 0xc6, 0xd7, 0x48, 0x19, 0xf1, 0x9b, 0x15 } };
const IID MdIidDispenser = { 0x809c652e, 0x7396, 0x11d2, { 0x97, 0x71, 0x00, 0xa0, 0xc9, 0xb4, 0xd5, 0x0c } };
const IID MdIidDispenserEx = { 0x31bcfce2, 0xdafb, 0x11d2, { 0x9f, 0x81, 0x00, 0xc0, 0x4f, 0x79, 0xa0, 0xa3 } };
const CLSID MdClsidDispenser = { 0xe5cb7a31, 0x7512, 0x11d2, { 0x89, 0xce, 0x00, 0x80, 0xc7, 0x92, 0xe5, 0xd8 } };

/* Dispenser options the CLR documents in cor.h */
static const GUID MdOptionCheckDuplicates = { 0x30fe7be8, 0xd7d9, 0x11d2, { 0x9f, 0x80, 0x00, 0xc0, 0x4f, 0x79, 0xa0, 0xa3 } };
static const GUID MdOptionRefToDefCheck = { 0xde3856f8, 0xd7d9, 0x11d2, { 0x9f, 0x80, 0x00, 0xc0, 0x4f, 0x79, 0xa0, 0xa3 } };
static const GUID MdOptionEmitOutOfOrder = { 0x1547872d, 0xdc03, 0x11d2, { 0x94, 0x20, 0x00, 0x00, 0xf8, 0x08, 0x34, 0x60 } };
static const GUID MdOptionThreadSafety = { 0xf7559806, 0xf266, 0x42ea, { 0x8c, 0x63, 0x0a, 0xdb, 0x45, 0xe8, 0xb2, 0x34 } };
static const GUID MdOptionRuntimeVersion = { 0x47e099b7, 0xae7c, 0x4797, { 0x83, 0x17, 0xb4, 0x8a, 0xa6, 0x45, 0xb8, 0xf9 } };
static const GUID MdOptionPreserveLocalRefs = { 0xa55c0354, 0xe91b, 0x468b, { 0x86, 0x48, 0x7c, 0xc3, 0x10, 0x35, 0xd5, 0x33 } };

class MdDispenser : public IMetaDataDispenserEx
{
public:
    MdDispenser()
        : m_Refs(0),
          m_CheckDuplicates(0x00102818),
          m_RefToDefCheck(3),
          m_EmitOutOfOrder(0),
          m_ThreadSafety(0),
          m_PreserveLocalRefs(0)
    {
    }

    /* IUnknown */
    STDMETHODIMP
    QueryInterface(
        _In_ REFIID riid,
        _Outptr_ void **ppv) override
    {
        *ppv = NULL;
        if (!IsEqualIID(riid, MdIidUnknown) && !IsEqualIID(riid, MdIidDispenser) && !IsEqualIID(riid, MdIidDispenserEx))
            return E_NOINTERFACE;

        *ppv = static_cast<IMetaDataDispenserEx *>(this);
        AddRef();
        return S_OK;
    }

    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&m_Refs); }

    STDMETHODIMP_(ULONG)
    Release() override
    {
        LONG Refs = InterlockedDecrement(&m_Refs);

        if (Refs == 0)
            delete this;
        return Refs;
    }

    /* IMetaDataDispenser */
    STDMETHODIMP
    DefineScope(
        _In_ REFCLSID rclsid,
        _In_ DWORD dwCreateFlags,
        _In_ REFIID riid,
        _Outptr_ IUnknown **ppIUnk) override
    {
        return E_NOTIMPL;
    }

    STDMETHODIMP
    OpenScope(
        _In_ LPCWSTR szScope,
        _In_ DWORD dwOpenFlags,
        _In_ REFIID riid,
        _Outptr_ IUnknown **ppIUnk) override
    {
        MdScope *Scope;
        HRESULT hr;

        if (!szScope || !*szScope || !ppIUnk)
            return E_INVALIDARG;
        *ppIUnk = NULL;

        if (dwOpenFlags & ofReadOnly)
        {
            if (dwOpenFlags & ofWrite)
                return E_INVALIDARG;

            MdCacheFind(szScope, &Scope);
            if (Scope)
            {
                hr = Scope->QueryInterface(riid, (void **)ppIUnk);
                Scope->Release();
                return hr;
            }
        }

        /* A "file:" prefix names the same file */
        if (!wcsncmp(szScope, L"file:", 5))
            szScope += 5;

        return OpenNew(szScope, NULL, 0, dwOpenFlags, riid, ppIUnk);
    }

    STDMETHODIMP
    OpenScopeOnMemory(
        _In_reads_bytes_(cbData) const void *pData,
        _In_ ULONG cbData,
        _In_ DWORD dwOpenFlags,
        _In_ REFIID riid,
        _Outptr_ IUnknown **ppIUnk) override
    {
        if (!ppIUnk)
            return E_INVALIDARG;
        *ppIUnk = NULL;

        return OpenNew(NULL, pData, cbData, dwOpenFlags, riid, ppIUnk);
    }

    /* IMetaDataDispenserEx */
    STDMETHODIMP
    SetOption(
        _In_ REFGUID optionid,
        _In_ const VARIANT *value) override
    {
        ULONG *Target = NULL;

        if (IsEqualGUID(optionid, MdOptionCheckDuplicates))
            Target = &m_CheckDuplicates;
        else if (IsEqualGUID(optionid, MdOptionRefToDefCheck))
            Target = &m_RefToDefCheck;
        else if (IsEqualGUID(optionid, MdOptionEmitOutOfOrder))
            Target = &m_EmitOutOfOrder;
        else if (IsEqualGUID(optionid, MdOptionThreadSafety))
            Target = &m_ThreadSafety;
        else if (IsEqualGUID(optionid, MdOptionPreserveLocalRefs))
            Target = &m_PreserveLocalRefs;
        else if (IsEqualGUID(optionid, MdOptionRuntimeVersion))
            return ((V_VT(value) & 0xFFF6) == 0 && V_VT(value) != VT_ERROR) ? S_OK : E_INVALIDARG;

        if (!Target || V_VT(value) != VT_UI4)
            return E_INVALIDARG;

        *Target = V_UI4(value);
        return S_OK;
    }

    STDMETHODIMP
    GetOption(
        _In_ REFGUID optionid,
        _Out_ VARIANT *pvalue) override
    {
        ULONG Value;

        if (IsEqualGUID(optionid, MdOptionCheckDuplicates))
            Value = m_CheckDuplicates;
        else if (IsEqualGUID(optionid, MdOptionRefToDefCheck))
            Value = m_RefToDefCheck;
        else if (IsEqualGUID(optionid, MdOptionEmitOutOfOrder))
            Value = m_EmitOutOfOrder;
        else
            return E_INVALIDARG;

        V_VT(pvalue) = VT_UI4;
        V_UI4(pvalue) = Value;
        return S_OK;
    }

    STDMETHODIMP
    OpenScopeOnITypeInfo(
        _In_ ITypeInfo *pITI,
        _In_ DWORD dwOpenFlags,
        _In_ REFIID riid,
        _Outptr_ IUnknown **ppIUnk) override
    {
        return E_NOTIMPL;
    }

    STDMETHODIMP
    GetCORSystemDirectory(
        _Out_writes_opt_(cchBuffer) LPWSTR szBuffer,
        _In_ DWORD cchBuffer,
        _Out_ DWORD *pchBuffer) override
    {
        return E_NOTIMPL;
    }

    STDMETHODIMP
    FindAssembly(
        _In_opt_ LPCWSTR szAppBase,
        _In_opt_ LPCWSTR szPrivateBin,
        _In_opt_ LPCWSTR szGlobalBin,
        _In_ LPCWSTR szAssemblyName,
        _Out_writes_opt_(cchName) LPWSTR szName,
        _In_ ULONG cchName,
        _Out_ ULONG *pcName) override
    {
        return E_NOTIMPL;
    }

    STDMETHODIMP
    FindAssemblyModule(
        _In_opt_ LPCWSTR szAppBase,
        _In_opt_ LPCWSTR szPrivateBin,
        _In_opt_ LPCWSTR szGlobalBin,
        _In_ LPCWSTR szAssemblyName,
        _In_ LPCWSTR szModuleName,
        _Out_writes_opt_(cchName) LPWSTR szName,
        _In_ ULONG cchName,
        _Out_ ULONG *pcName) override
    {
        return E_NOTIMPL;
    }

private:
    HRESULT
    OpenNew(
        _In_opt_ PCWSTR Path,
        _In_opt_ const void *Data,
        _In_ ULONG Size,
        _In_ DWORD Flags,
        _In_ REFIID riid,
        _Outptr_ IUnknown **ppIUnk)
    {
        MdScope *Scope;
        HRESULT hr;

        Scope = new (std::nothrow) MdScope();
        if (!Scope)
            return E_OUTOFMEMORY;

        Scope->AddRef();
        hr = Scope->Open(Path, Data, Size, Flags);
        if (SUCCEEDED(hr))
            hr = Scope->QueryInterface(riid, (void **)ppIUnk);
        Scope->Release();
        return hr;
    }

    LONG m_Refs;
    ULONG m_CheckDuplicates;
    ULONG m_RefToDefCheck;
    ULONG m_EmitOutOfOrder;
    ULONG m_ThreadSafety;
    ULONG m_PreserveLocalRefs;
};

extern "C"
HRESULT
WINAPI
MetaDataGetDispenser(
    _In_ REFCLSID rclsid,
    _In_ REFIID riid,
    _Outptr_ LPVOID *ppv)
{
    MdDispenser *Dispenser;
    HRESULT hr;

    if (!IsEqualCLSID(rclsid, MdClsidDispenser))
        return CLASS_E_CLASSNOTAVAILABLE;
    if (!IsEqualIID(riid, MdIidUnknown) && !IsEqualIID(riid, MdIidDispenser) && !IsEqualIID(riid, MdIidDispenserEx))
        return E_NOINTERFACE;

    Dispenser = new (std::nothrow) MdDispenser();
    if (!Dispenser)
        return E_OUTOFMEMORY;

    Dispenser->AddRef();
    hr = Dispenser->QueryInterface(riid, ppv);
    Dispenser->Release();
    return hr;
}

extern "C"
BOOL
WINAPI
DllMain(
    _In_ HINSTANCE hInstDLL,
    _In_ DWORD fdwReason,
    _In_ LPVOID lpvReserved)
{
    if (fdwReason == DLL_PROCESS_ATTACH)
    {
        MdCacheInitialize();
    }
    else if (fdwReason == DLL_PROCESS_DETACH && !lpvReserved)
    {
        MdCacheShutdown();
    }

    return TRUE;
}
