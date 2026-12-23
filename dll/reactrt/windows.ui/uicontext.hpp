/*
 * PROJECT:     ReactOS Windows.UI
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Private interfaces that lead from a UIContext to its window
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

/*
 * The names are ours; the IIDs, method order and parameters are Windows'. twinapi walks
 * UIContext, then window context, then window information to find the HWND of a context.
 */

/* Marker a CoreWindow answers when its UIContext asks for the window context */
struct __declspec(uuid("ab9babfd-b632-4214-b698-d0e5eb9ee566")) __declspec(novtable) IWindowContextPartner : IInspectable
{
};

struct __declspec(uuid("f21e14c1-e669-52af-99cd-171eee8e940d")) __declspec(novtable) IUIContextPartner : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE get_UIContentRoot(IInspectable **Root) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_WindowContext(IWindowContextPartner **Context) = 0;
};

struct __declspec(uuid("95ee163b-7501-529e-8f60-b6432618c8e9")) __declspec(novtable) IUIContextInternal : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE SetUIContentRoot(IInspectable *Root) = 0;
};

/* What a content root gives when its UIContext needs the window context */
struct __declspec(uuid("603381cb-2327-5454-919d-a61c5dc4a7d9")) __declspec(novtable) IUIContentRootPartner : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE Reserved6() = 0;
    virtual HRESULT STDMETHODCALLTYPE Reserved7() = 0;
    virtual HRESULT STDMETHODCALLTYPE get_WindowContext(IWindowContextPartner **Context) = 0;
};

struct __declspec(uuid("925086ed-3e50-5f44-ba5e-312e96d89191")) __declspec(novtable) IWindowInformation : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE get_WindowId(INT64 *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Hwnd(UINT64 *Value) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Reserved(INT32 *Value) = 0;
};

struct __declspec(uuid("84acbbfe-649c-5ac7-8130-7b6b76db463c")) __declspec(novtable) IInternalWindowAggregate : IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE get_WindowLayout(IInspectable **Layout) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_WindowInformation(IWindowInformation **Information) = 0;
};

/* The UIContext of a CoreWindow; it keeps only a weak reference to the window */
HRESULT
CwCreateUIContext(
    _In_ IWeakReferenceSource *Window,
    _Outptr_ ABI::Windows::UI::IUIContext **Context) noexcept;

/* Window information of a desktop window */
HRESULT
CwCreateWindowInformation(
    _In_ HWND Window,
    _Outptr_ IWindowInformation **Information) noexcept;
