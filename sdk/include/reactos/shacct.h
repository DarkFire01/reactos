/*
 * PROJECT:     ReactOS Shell Account Services
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Account picture property store
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <propsys.h>

EXTERN_C DECLSPEC_SELECTANY const CLSID CLSID_LocalUserAccounts =
    { 0x4f6bcd94, 0xc2a5, 0x42ce, { 0x8d, 0xbc, 0x31, 0xe7, 0x94, 0xbe, 0x46, 0x30 } };
EXTERN_C DECLSPEC_SELECTANY const IID IID_ILocalUserAccounts =
    { 0x3c708557, 0xc99d, 0x4fa3, { 0x92, 0x31, 0x56, 0x51, 0x84, 0x18, 0xb4, 0xe4 } };

EXTERN_C DECLSPEC_SELECTANY const PROPERTYKEY PKEY_SAM_UserPicture = {
    { 0x705d8364, 0x7547, 0x468c, { 0x8c, 0x88, 0x84, 0x86, 0x0b, 0xcb, 0xed, 0x4c } }, 24
};

/* Local user accounts of the account domain, then of the builtin domain */
MIDL_INTERFACE("3C708557-C99D-4FA3-9231-56518418B4E4")
ILocalUserAccounts : public IUnknown
{
    STDMETHOD(GetEnumerator)(
        _COM_Outptr_ IUnknown **ppunkEnum) PURE;
    STDMETHOD(GetCount)(
        _Out_ UINT *pcAccounts) PURE;
    STDMETHOD(GetAt)(
        _In_ UINT iAccount,
        _COM_Outptr_ IPropertyStore **ppps) PURE;
    STDMETHOD(Reset)() PURE;
    STDMETHOD(Create)(
        _In_ PCWSTR pszUserName,
        _COM_Outptr_ IPropertyStore **ppps) PURE;
    STDMETHOD(Delete)(
        _In_ IPropertyStore *pps) PURE;
    STDMETHOD(FindByName)(
        _In_ PCWSTR pszUserName,
        _COM_Outptr_ IPropertyStore **ppps) PURE;
    STDMETHOD(FindByRID)(
        _In_ ULONG ulRid,
        _COM_Outptr_ IPropertyStore **ppps) PURE;
    STDMETHOD(Advise)(
        _In_ IUnknown *punkNotify,
        _Out_ DWORD *pdwCookie) PURE;
    STDMETHOD(Unadvise)(
        _In_ DWORD dwCookie) PURE;
};
