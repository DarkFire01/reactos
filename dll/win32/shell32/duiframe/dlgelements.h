/*
 * PROJECT:     shell32
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Floating control elements and the common item dialog modules of the frame markup
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

/* HWNDFloat flags */
#define HWNDFLOAT_NOMOUSEFORWARD    0x00000002
#define HWNDFLOAT_NOKEYFORWARD      0x00000004
#define HWNDFLOAT_SYNCTEXT          0x00000008
#define HWNDFLOAT_UPDATEONPAINT     0x00000010

/* An element that floats a Win32 control, parented to a sink window, over its own bounds */
class HWNDFloat : public DirectUI::ElementWithHWND
{
public:
    static HRESULT WINAPI Create(
        _In_opt_ DirectUI::Element *peParent,
        _Inout_opt_ ULONG *pdwDeferCookie,
        _Outptr_ DirectUI::Element **ppElement);
    static HRESULT WINAPI Register();
    static DirectUI::IClassInfo *WINAPI GetClassInfoPtr() { return Class; }
    virtual DirectUI::IClassInfo *GetClassInfoW() { return Class; }

    HRESULT Initialize(
        _In_ DWORD dwFlags,
        _In_ int iActive,
        _In_opt_ DirectUI::Element *peParent,
        _Inout_opt_ ULONG *pdwDeferCookie);

    virtual void OnHosted(DirectUI::Element *peNewHost);
    virtual void OnUnHosted(DirectUI::Element *peOldHost);
    virtual void OnDestroy();
    virtual void OnInput(DirectUI::InputEvent *pie);
    virtual void OnPropertyChanged(
        _In_ const DirectUI::PropertyInfo *ppi,
        _In_ int iIndex,
        _In_opt_ DirectUI::Value *pvOld,
        _In_opt_ DirectUI::Value *pvNew);
    virtual void Paint(
        _In_ HDC hdc,
        _In_ const RECT *prcBounds,
        _In_opt_ const RECT *prcInvalid,
        _Out_opt_ RECT *prcSkipBorder,
        _Out_opt_ RECT *prcSkipContent);
    virtual UINT MessageCallback(
        _In_ GMSG *pmsg);

    /** Creates the floating control as a child of the sink; NULL leaves the element empty. */
    virtual HWND CreateHWND(
        _In_ HWND hwndParent);

    /** Sees WM_COMMAND and WM_NOTIFY that the control sends to the sink. */
    virtual BOOL OnNotify(
        _In_ UINT uMsg,
        _In_ WPARAM wParam,
        _In_ LPARAM lParam,
        _Out_ LRESULT *plRet);

    /** Sees every message of the sink and the control first. */
    virtual BOOL OnMessage(
        _In_ UINT uMsg,
        _In_ WPARAM wParam,
        _In_ LPARAM lParam,
        _Out_ LRESULT *plRet);

    /** Turns the content rect into the rect of the control. */
    virtual void AdjustWindowRect(
        _Inout_ RECT *prc);

    HWND GetHWND() { return _hwndCtrl; }

    static DirectUI::IClassInfo *Class;

protected:
    HFONT EnsureFont();
    void SyncRect(
        _In_ BOOL fMove,
        _In_ BOOL fForce,
        _In_ BOOL fKeepZOrder);

    HWND _hwndInsertAfter;

private:
    void _ResetFont();
    void _SyncFont();
    void _SyncBackground();
    void _SyncVisible(
        _In_ BOOL fSyncRect);
    void _SyncText();
    BOOL _GetStaticColor(
        _In_ HDC hdc,
        _Out_ LRESULT *plRet);
    BOOL _EraseBkgnd(
        _In_ HDC hdc);

    static BOOL CALLBACK s_SinkWndProc(
        _In_opt_ void *pvThis,
        _In_ HWND hwnd,
        _In_ UINT uMsg,
        _In_ WPARAM wParam,
        _In_ LPARAM lParam,
        _Out_ LRESULT *plRet);
    static BOOL CALLBACK s_CtrlWndProc(
        _In_opt_ void *pvThis,
        _In_ HWND hwnd,
        _In_ UINT uMsg,
        _In_ WPARAM wParam,
        _In_ LPARAM lParam,
        _Out_ LRESULT *plRet);

    HWND _hwndCtrl;
    HWND _hwndSink;
    WNDPROC _pfnCtrlProc;
    HFONT _hfont;
    COLORREF _crBack;
    HBRUSH _hbrBack;
    COLORREF _crFore;
    RECT _rcGadget;
    RECT _rcCtrl;
    DWORD _dwFlags;
    BOOL _fCreatePending;
};

/* Floating editor of a details pane property, styled through ThemeSubApp */
class CEditElement : public HWNDFloat
{
public:
    static HRESULT WINAPI Create(
        _In_opt_ DirectUI::Element *peParent,
        _Inout_opt_ ULONG *pdwDeferCookie,
        _Outptr_ DirectUI::Element **ppElement);
    static HRESULT WINAPI Register();
    static DirectUI::IClassInfo *WINAPI GetClassInfoPtr() { return Class; }
    virtual DirectUI::IClassInfo *GetClassInfoW() { return Class; }

    static const DirectUI::PropertyInfo *const ThemeSubAppProp;
    static DirectUI::IClassInfo *Class;
};

/* Hosts a control of the common item dialog */
class CAppControlHost : public HWNDFloat
{
public:
    static HRESULT WINAPI Create(
        _In_opt_ DirectUI::Element *peParent,
        _Inout_opt_ ULONG *pdwDeferCookie,
        _Outptr_ DirectUI::Element **ppElement);
    static HRESULT WINAPI Register();
    static DirectUI::IClassInfo *WINAPI GetClassInfoPtr() { return Class; }
    virtual DirectUI::IClassInfo *GetClassInfoW() { return Class; }

    static DirectUI::IClassInfo *Class;
};

/* Label and control pair of the common item dialog */
class CCIDGroupControl : public DirectUI::Element
{
public:
    static HRESULT WINAPI Create(
        _In_opt_ DirectUI::Element *peParent,
        _Inout_opt_ ULONG *pdwDeferCookie,
        _Outptr_ DirectUI::Element **ppElement);
    static HRESULT WINAPI Register();
    static DirectUI::IClassInfo *WINAPI GetClassInfoPtr() { return Class; }
    virtual DirectUI::IClassInfo *GetClassInfoW() { return Class; }

    static DirectUI::IClassInfo *Class;
};

/* Inner element of a dialog module; its controls come from the dialog behind the site */
class CDialogModuleInner : public DirectUI::Element
{
public:
    virtual void OnDestroy();

    HRESULT SetSite(
        _In_opt_ IUnknown *punkSite);

protected:
    IUnknown *_punkSite;
};

class CAppControlsModuleInner : public CDialogModuleInner
{
public:
    static HRESULT WINAPI Create(
        _In_opt_ DirectUI::Element *peParent,
        _Inout_opt_ ULONG *pdwDeferCookie,
        _Outptr_ DirectUI::Element **ppElement);
    static HRESULT WINAPI Register();
    static DirectUI::IClassInfo *WINAPI GetClassInfoPtr() { return Class; }
    virtual DirectUI::IClassInfo *GetClassInfoW() { return Class; }

    static DirectUI::IClassInfo *Class;
};

class CSaveControlsModuleInner : public CDialogModuleInner
{
public:
    static HRESULT WINAPI Create(
        _In_opt_ DirectUI::Element *peParent,
        _Inout_opt_ ULONG *pdwDeferCookie,
        _Outptr_ DirectUI::Element **ppElement);
    static HRESULT WINAPI Register();
    static DirectUI::IClassInfo *WINAPI GetClassInfoPtr() { return Class; }
    virtual DirectUI::IClassInfo *GetClassInfoW() { return Class; }

    static DirectUI::IClassInfo *Class;
};

/* Modules of the common item dialog; LayoutInitialized hands the frame site to the inner element */
#define DECLARE_DIALOG_MODULE(ClassName)                                                 \
class ClassName : public CNotifyingFrameModule                                           \
{                                                                                        \
public:                                                                                  \
    static HRESULT WINAPI Create(                                                        \
        _In_opt_ DirectUI::Element *peParent,                                            \
        _Inout_opt_ ULONG *pdwDeferCookie,                                               \
        _Outptr_ DirectUI::Element **ppElement);                                         \
    static HRESULT WINAPI Register();                                                    \
    static DirectUI::IClassInfo *WINAPI GetClassInfoPtr() { return Class; }              \
    virtual DirectUI::IClassInfo *GetClassInfoW() { return Class; }                      \
    STDMETHODIMP CreateInnerObject(IUnknown **ppunkInner) override;                      \
    STDMETHODIMP LayoutInitialized() override;                                           \
    static DirectUI::IClassInfo *Class;                                                  \
}

DECLARE_DIALOG_MODULE(CAppControlsModule);
DECLARE_DIALOG_MODULE(CSaveControlsModule);

/* Details pane of the save dialog: the properties of the file about to be saved */
class CSaveDialogPreviewMetadata : public CPreviewMetadata
{
public:
    static HRESULT WINAPI Create(
        _In_opt_ DirectUI::Element *peParent,
        _Inout_opt_ ULONG *pdwDeferCookie,
        _Outptr_ DirectUI::Element **ppElement);
    static HRESULT WINAPI Register();
    static DirectUI::IClassInfo *WINAPI GetClassInfoPtr() { return Class; }
    virtual DirectUI::IClassInfo *GetClassInfoW() { return Class; }

    STDMETHODIMP CreateInnerObject(IUnknown **ppunkInner) override;

    static DirectUI::IClassInfo *Class;
};

class CSaveDialogPreviewMetadataInner : public CPreviewMetadataInner
{
public:
    static HRESULT WINAPI Create(
        _In_opt_ DirectUI::Element *peParent,
        _Inout_opt_ ULONG *pdwDeferCookie,
        _Outptr_ DirectUI::Element **ppElement);
    static HRESULT WINAPI Register();
    static DirectUI::IClassInfo *WINAPI GetClassInfoPtr() { return Class; }
    virtual DirectUI::IClassInfo *GetClassInfoW() { return Class; }

    /* The rows come from the dialog, not from the view selection */
    STDMETHODIMP LayoutInitialized() override { return S_OK; }
    STDMETHODIMP Notify(PCWSTR pszPropertyName) override { return S_OK; }
    STDMETHODIMP OnSelectedItemChanged() override { return S_OK; }
    STDMETHODIMP OnSelectionChanged() override { return S_OK; }
    STDMETHODIMP OnContentsChanged() override { return S_OK; }
    STDMETHODIMP OnFolderChanged() override { return S_OK; }

    static DirectUI::IClassInfo *Class;
};

/* Text of the search results page */
class CSearchPageText : public CElementWithSite
{
public:
    static HRESULT WINAPI Create(
        _In_opt_ DirectUI::Element *peParent,
        _Inout_opt_ ULONG *pdwDeferCookie,
        _Outptr_ DirectUI::Element **ppElement);
    static HRESULT WINAPI Register();
    static DirectUI::IClassInfo *WINAPI GetClassInfoPtr() { return Class; }
    virtual DirectUI::IClassInfo *GetClassInfoW() { return Class; }

    static DirectUI::IClassInfo *Class;
};
