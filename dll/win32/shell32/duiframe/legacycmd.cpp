/*
 * PROJECT:     shell32
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Web view tasks of folder views and their explorer command wrappers
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#include "precomp.h"

/* IExplorerCommand over a web view IUICommand */
class CExplorerCommandOnUICommand : public IExplorerCommand, public IObjectWithSite, public CDUIFrameZeroAlloc
{
public:
    CExplorerCommandOnUICommand(
        _In_ IUICommand *puic);

    STDMETHODIMP QueryInterface(REFIID riid, void **ppv) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;

    STDMETHODIMP GetTitle(IShellItemArray *psiItemArray, LPWSTR *ppszName) override;
    STDMETHODIMP GetIcon(IShellItemArray *psiItemArray, LPWSTR *ppszIcon) override;
    STDMETHODIMP GetToolTip(IShellItemArray *psiItemArray, LPWSTR *ppszInfotip) override;
    STDMETHODIMP GetCanonicalName(GUID *pguidCommandName) override;
    STDMETHODIMP GetState(IShellItemArray *psiItemArray, BOOL fOkToBeSlow, EXPCMDSTATE *pCmdState) override;
    STDMETHODIMP Invoke(IShellItemArray *psiItemArray, IBindCtx *pbc) override;
    STDMETHODIMP GetFlags(EXPCMDFLAGS *pFlags) override;
    STDMETHODIMP EnumSubCommands(IEnumExplorerCommand **ppEnum) override;

    STDMETHODIMP SetSite(IUnknown *punkSite) override;
    STDMETHODIMP GetSite(REFIID riid, void **ppvSite) override;

private:
    virtual ~CExplorerCommandOnUICommand();

    LONG _cRef;
    IUICommand *_puic;
};

/* IEnumExplorerCommand over an IEnumUICommand */
class CEnumExplorerCommandOnEnumUICommand : public IEnumExplorerCommand, public CDUIFrameZeroAlloc
{
public:
    CEnumExplorerCommandOnEnumUICommand(
        _In_ IEnumUICommand *penum);

    STDMETHODIMP QueryInterface(REFIID riid, void **ppv) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;

    STDMETHODIMP Next(ULONG celt, IExplorerCommand **pUICommand, ULONG *pceltFetched) override;
    STDMETHODIMP Skip(ULONG celt) override;
    STDMETHODIMP Reset() override;
    STDMETHODIMP Clone(IEnumExplorerCommand **ppenum) override;

private:
    virtual ~CEnumExplorerCommandOnEnumUICommand();

    BOOL _Next(
        _COM_Outptr_ IExplorerCommand **ppec);

    LONG _cRef;
    IEnumUICommand *_penum;
};

/* Web view task list over command objects; hands them out as IUICommand or IExplorerCommand */
class CEnumUICommand : public IEnumUICommand, public IEnumExplorerCommand, public CDUIFrameZeroAlloc
{
public:
    CEnumUICommand();

    HRESULT Initialize(
        _In_reads_(cCommands) IUnknown **ppunkCommands,
        _In_ UINT cCommands);

    STDMETHODIMP QueryInterface(REFIID riid, void **ppv) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;

    /* IEnumUICommand */
    STDMETHODIMP Next(UINT celt, IUICommand **ppuic, UINT *pceltFetched) override;
    STDMETHODIMP Skip(UINT celt) override;
    STDMETHODIMP Reset() override;
    STDMETHODIMP Clone(IEnumUICommand **ppenum) override;

    /* IEnumExplorerCommand */
    STDMETHODIMP Next(ULONG celt, IExplorerCommand **pUICommand, ULONG *pceltFetched) override;
    STDMETHODIMP Skip(ULONG celt) override;
    STDMETHODIMP Clone(IEnumExplorerCommand **ppenum) override;

private:
    virtual ~CEnumUICommand();

    HRESULT _Next(
        _In_ REFIID riid,
        _COM_Outptr_ void **ppv);

    LONG _cRef;
    IUnknown **_ppunkCommands;
    UINT _cCommands;
    UINT _iNext;
};

/* CExplorerCommandOnUICommand */

CExplorerCommandOnUICommand::CExplorerCommandOnUICommand(
    _In_ IUICommand *puic) :
    _cRef(1),
    _puic(puic)
{
    _puic->AddRef();
}

CExplorerCommandOnUICommand::~CExplorerCommandOnUICommand()
{
    _puic->Release();
}

HRESULT
WINAPI
CreateExplorerCommandFromUICommand(
    _In_ IUICommand *puic,
    _COM_Outptr_ IExplorerCommand **ppec)
{
    CExplorerCommandOnUICommand *pCommand;
    HRESULT hr;

    *ppec = NULL;
    pCommand = new CExplorerCommandOnUICommand(puic);
    if (!pCommand)
        return E_OUTOFMEMORY;

    hr = pCommand->QueryInterface(IID_PPV_ARGS(ppec));
    pCommand->Release();
    return hr;
}

STDMETHODIMP
CExplorerCommandOnUICommand::QueryInterface(
    REFIID riid,
    void **ppv)
{
    static const QITAB qit[] =
    {
        QITABENT(CExplorerCommandOnUICommand, IExplorerCommand),
        QITABENT(CExplorerCommandOnUICommand, IObjectWithSite),
        {0},
    };
    return QISearch(this, qit, riid, ppv);
}

STDMETHODIMP_(ULONG)
CExplorerCommandOnUICommand::AddRef()
{
    return InterlockedIncrement(&_cRef);
}

STDMETHODIMP_(ULONG)
CExplorerCommandOnUICommand::Release()
{
    ULONG cRef = InterlockedDecrement(&_cRef);

    if (!cRef)
        delete this;
    return cRef;
}

STDMETHODIMP
CExplorerCommandOnUICommand::GetTitle(
    IShellItemArray *psiItemArray,
    LPWSTR *ppszName)
{
    return _puic->get_Name(psiItemArray, ppszName);
}

STDMETHODIMP
CExplorerCommandOnUICommand::GetIcon(
    IShellItemArray *psiItemArray,
    LPWSTR *ppszIcon)
{
    return _puic->get_Icon(psiItemArray, ppszIcon);
}

STDMETHODIMP
CExplorerCommandOnUICommand::GetToolTip(
    IShellItemArray *psiItemArray,
    LPWSTR *ppszInfotip)
{
    return _puic->get_Tooltip(psiItemArray, ppszInfotip);
}

STDMETHODIMP
CExplorerCommandOnUICommand::GetCanonicalName(
    GUID *pguidCommandName)
{
    return _puic->get_CanonicalName(pguidCommandName);
}

STDMETHODIMP
CExplorerCommandOnUICommand::GetState(
    IShellItemArray *psiItemArray,
    BOOL fOkToBeSlow,
    EXPCMDSTATE *pCmdState)
{
    return _puic->get_State(psiItemArray, fOkToBeSlow, (int *)pCmdState);
}

STDMETHODIMP
CExplorerCommandOnUICommand::Invoke(
    IShellItemArray *psiItemArray,
    IBindCtx *pbc)
{
    return _puic->Invoke(psiItemArray, pbc);
}

/* Flags and sub commands exist only on the extended web view command */
STDMETHODIMP
CExplorerCommandOnUICommand::GetFlags(
    EXPCMDFLAGS *pFlags)
{
    IUICommandEx *puicx;
    HRESULT hr;

    *pFlags = ECF_DEFAULT;
    hr = _puic->QueryInterface(IID_IUICommandEx, (void **)&puicx);
    if (SUCCEEDED(hr))
    {
        hr = puicx->GetFlags(pFlags);
        puicx->Release();
    }
    return hr;
}

STDMETHODIMP
CExplorerCommandOnUICommand::EnumSubCommands(
    IEnumExplorerCommand **ppEnum)
{
    IUICommandEx *puicx;
    HRESULT hr;

    *ppEnum = NULL;
    hr = _puic->QueryInterface(IID_IUICommandEx, (void **)&puicx);
    if (SUCCEEDED(hr))
    {
        IEnumUICommand *penum = NULL;

        hr = puicx->EnumSubCommands(&penum);
        if (SUCCEEDED(hr))
            hr = CEnumExplorerCommandOnEnumUICommand_CreateInstance(penum, ppEnum);
        if (penum)
            penum->Release();
        puicx->Release();
    }
    return hr;
}

STDMETHODIMP
CExplorerCommandOnUICommand::SetSite(
    IUnknown *punkSite)
{
    return IUnknown_SetSite(_puic, punkSite);
}

STDMETHODIMP
CExplorerCommandOnUICommand::GetSite(
    REFIID riid,
    void **ppvSite)
{
    return IUnknown_GetSite(_puic, riid, ppvSite);
}

/* CEnumExplorerCommandOnEnumUICommand */

CEnumExplorerCommandOnEnumUICommand::CEnumExplorerCommandOnEnumUICommand(
    _In_ IEnumUICommand *penum) :
    _cRef(1),
    _penum(penum)
{
    _penum->AddRef();
}

CEnumExplorerCommandOnEnumUICommand::~CEnumExplorerCommandOnEnumUICommand()
{
    _penum->Release();
}

HRESULT
WINAPI
CEnumExplorerCommandOnEnumUICommand_CreateInstance(
    _In_ IEnumUICommand *penum,
    _COM_Outptr_ IEnumExplorerCommand **ppenum)
{
    CEnumExplorerCommandOnEnumUICommand *pEnum;
    HRESULT hr;

    *ppenum = NULL;
    pEnum = new CEnumExplorerCommandOnEnumUICommand(penum);
    if (!pEnum)
        return E_OUTOFMEMORY;

    hr = pEnum->QueryInterface(IID_PPV_ARGS(ppenum));
    pEnum->Release();
    return hr;
}

STDMETHODIMP
CEnumExplorerCommandOnEnumUICommand::QueryInterface(
    REFIID riid,
    void **ppv)
{
    static const QITAB qit[] =
    {
        QITABENT(CEnumExplorerCommandOnEnumUICommand, IEnumExplorerCommand),
        {0},
    };
    return QISearch(this, qit, riid, ppv);
}

STDMETHODIMP_(ULONG)
CEnumExplorerCommandOnEnumUICommand::AddRef()
{
    return InterlockedIncrement(&_cRef);
}

STDMETHODIMP_(ULONG)
CEnumExplorerCommandOnEnumUICommand::Release()
{
    ULONG cRef = InterlockedDecrement(&_cRef);

    if (!cRef)
        delete this;
    return cRef;
}

/* A web view command that is already an explorer command is handed out as it is */
BOOL
CEnumExplorerCommandOnEnumUICommand::_Next(
    _COM_Outptr_ IExplorerCommand **ppec)
{
    IUICommand *puic = NULL;
    HRESULT hr;

    *ppec = NULL;
    if (_penum->Next(1, &puic, NULL) != S_OK)
    {
        if (puic)
            puic->Release();
        return FALSE;
    }

    hr = puic->QueryInterface(IID_PPV_ARGS(ppec));
    if (FAILED(hr))
        hr = CreateExplorerCommandFromUICommand(puic, ppec);
    puic->Release();
    return SUCCEEDED(hr);
}

STDMETHODIMP
CEnumExplorerCommandOnEnumUICommand::Next(
    ULONG celt,
    IExplorerCommand **pUICommand,
    ULONG *pceltFetched)
{
    ULONG cFetched = 0;

    while (cFetched < celt && _Next(&pUICommand[cFetched]))
        cFetched++;

    if (pceltFetched)
        *pceltFetched = cFetched;
    return (cFetched == celt) ? S_OK : S_FALSE;
}

STDMETHODIMP
CEnumExplorerCommandOnEnumUICommand::Skip(
    ULONG celt)
{
    return _penum->Skip(celt);
}

STDMETHODIMP
CEnumExplorerCommandOnEnumUICommand::Reset()
{
    return _penum->Reset();
}

STDMETHODIMP
CEnumExplorerCommandOnEnumUICommand::Clone(
    IEnumExplorerCommand **ppenum)
{
    *ppenum = NULL;
    return E_NOTIMPL;
}

/* CEnumUICommand */

CEnumUICommand::CEnumUICommand() :
    _cRef(1)
{
}

CEnumUICommand::~CEnumUICommand()
{
    for (UINT i = 0; i < _cCommands; i++)
        _ppunkCommands[i]->Release();
    LocalFree(_ppunkCommands);
}

HRESULT
CEnumUICommand::Initialize(
    _In_reads_(cCommands) IUnknown **ppunkCommands,
    _In_ UINT cCommands)
{
    if (!cCommands)
        return S_OK;

    _ppunkCommands = (IUnknown **)LocalAlloc(LPTR, cCommands * sizeof(*_ppunkCommands));
    if (!_ppunkCommands)
        return E_OUTOFMEMORY;

    /* The list ends at the first empty slot */
    for (UINT i = 0; i < cCommands && ppunkCommands[i]; i++)
    {
        _ppunkCommands[i] = ppunkCommands[i];
        _ppunkCommands[i]->AddRef();
        _cCommands++;
    }
    return S_OK;
}

HRESULT
WINAPI
Create_IEnumUICommandWithArray(
    _In_reads_(cCommands) IUnknown **ppunkCommands,
    _In_ UINT cCommands,
    _In_ REFIID riid,
    _COM_Outptr_ void **ppv)
{
    CEnumUICommand *penum;
    HRESULT hr;

    *ppv = NULL;
    penum = new CEnumUICommand();
    if (!penum)
        return E_OUTOFMEMORY;

    hr = penum->Initialize(ppunkCommands, cCommands);
    if (SUCCEEDED(hr))
        hr = penum->QueryInterface(riid, ppv);
    penum->Release();
    return hr;
}

STDMETHODIMP
CEnumUICommand::QueryInterface(
    REFIID riid,
    void **ppv)
{
    static const QITAB qit[] =
    {
        { &IID_IEnumUICommand, OFFSETOFCLASS(IEnumUICommand, CEnumUICommand) },
        QITABENT(CEnumUICommand, IEnumExplorerCommand),
        {0},
    };
    return QISearch(this, qit, riid, ppv);
}

STDMETHODIMP_(ULONG)
CEnumUICommand::AddRef()
{
    return InterlockedIncrement(&_cRef);
}

STDMETHODIMP_(ULONG)
CEnumUICommand::Release()
{
    ULONG cRef = InterlockedDecrement(&_cRef);

    if (!cRef)
        delete this;
    return cRef;
}

/* A command that is only a web view command is wrapped when an explorer command is wanted */
HRESULT
CEnumUICommand::_Next(
    _In_ REFIID riid,
    _COM_Outptr_ void **ppv)
{
    IUnknown *punk;
    HRESULT hr;

    *ppv = NULL;
    if (_iNext >= _cCommands)
        return S_FALSE;

    punk = _ppunkCommands[_iNext++];
    hr = punk->QueryInterface(riid, ppv);
    if (FAILED(hr) && IsEqualIID(riid, IID_IExplorerCommand))
    {
        IUICommand *puic;

        hr = punk->QueryInterface(IID_IUICommand, (void **)&puic);
        if (SUCCEEDED(hr))
        {
            IExplorerCommand *pec;

            hr = CreateExplorerCommandFromUICommand(puic, &pec);
            if (SUCCEEDED(hr))
            {
                hr = pec->QueryInterface(riid, ppv);
                pec->Release();
            }
            puic->Release();
        }
    }
    return hr;
}

STDMETHODIMP
CEnumUICommand::Next(
    UINT celt,
    IUICommand **ppuic,
    UINT *pceltFetched)
{
    HRESULT hr = _Next(IID_IUICommand, (void **)ppuic);

    if (pceltFetched)
        *pceltFetched = (hr == S_OK) ? 1 : 0;
    return hr;
}

STDMETHODIMP
CEnumUICommand::Next(
    ULONG celt,
    IExplorerCommand **pUICommand,
    ULONG *pceltFetched)
{
    HRESULT hr = _Next(IID_PPV_ARGS(pUICommand));

    if (pceltFetched)
        *pceltFetched = (hr == S_OK) ? 1 : 0;
    return hr;
}

STDMETHODIMP
CEnumUICommand::Skip(
    UINT celt)
{
    _iNext = min(_iNext + celt, _cCommands);
    return S_OK;
}

STDMETHODIMP
CEnumUICommand::Skip(
    ULONG celt)
{
    return Skip((UINT)celt);
}

STDMETHODIMP
CEnumUICommand::Reset()
{
    _iNext = 0;
    return S_OK;
}

STDMETHODIMP
CEnumUICommand::Clone(
    IEnumUICommand **ppenum)
{
    *ppenum = NULL;
    return E_NOTIMPL;
}

STDMETHODIMP
CEnumUICommand::Clone(
    IEnumExplorerCommand **ppenum)
{
    *ppenum = NULL;
    return E_NOTIMPL;
}

/*
 * Folder tasks every file system view offers. Windows puts the open task first when items
 * are selected; that task needs the association handler commands shell32 does not have yet.
 */
HRESULT
WINAPI
EnumCommonTasks(
    _In_opt_ IUnknown *punkSite,
    _COM_Outptr_ IEnumUICommand **ppenum)
{
    static const PCWSTR c_rgpszTasks[] =
    {
        L"Windows.IncludeInLibrary",
        L"Windows.Share",
        L"Windows.Sync",
        L"Windows.NewFolder",
    };
    IUnknown *rgpunk[_countof(c_rgpszTasks)];
    UINT cTasks = 0;
    HRESULT hr;

    *ppenum = NULL;
    for (UINT i = 0; i < _countof(c_rgpszTasks); i++)
    {
        IExplorerCommand *pec;

        if (SUCCEEDED(GetCanonicalCommand(c_rgpszTasks[i], IID_PPV_ARGS(&pec))))
            rgpunk[cTasks++] = pec;
    }

    hr = Create_IEnumUICommandWithArray(rgpunk, cTasks, IID_IEnumUICommand, (void **)ppenum);
    for (UINT i = 0; i < cTasks; i++)
        rgpunk[i]->Release();
    return hr;
}

/* A built-in task: strings and icon from shell32, state and action in code */
typedef struct _BUILTIN_TASK
{
    const GUID *pguidCanonical;
    UINT idsTitle;
    UINT idsToolTip;
    PCWSTR pszIcon;
    PFNCOMMANDSTATE pfnState;
    PFNCOMMANDEXECUTE pfnExecute;
} BUILTIN_TASK;

class CBuiltinTaskCommand : public IExplorerCommand, public CObjectWithSite, public CDUIFrameZeroAlloc
{
public:
    CBuiltinTaskCommand(
        _In_ const BUILTIN_TASK *pTask);

    STDMETHODIMP QueryInterface(REFIID riid, void **ppv) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;

    STDMETHODIMP GetTitle(IShellItemArray *psiItemArray, LPWSTR *ppszName) override;
    STDMETHODIMP GetIcon(IShellItemArray *psiItemArray, LPWSTR *ppszIcon) override;
    STDMETHODIMP GetToolTip(IShellItemArray *psiItemArray, LPWSTR *ppszInfotip) override;
    STDMETHODIMP GetCanonicalName(GUID *pguidCommandName) override;
    STDMETHODIMP GetState(IShellItemArray *psiItemArray, BOOL fOkToBeSlow, EXPCMDSTATE *pCmdState) override;
    STDMETHODIMP Invoke(IShellItemArray *psiItemArray, IBindCtx *pbc) override;
    STDMETHODIMP GetFlags(EXPCMDFLAGS *pFlags) override;
    STDMETHODIMP EnumSubCommands(IEnumExplorerCommand **ppEnum) override;

    STDMETHODIMP SetSite(IUnknown *punkSite) override { return CObjectWithSite::SetSite(punkSite); }
    STDMETHODIMP GetSite(REFIID riid, void **ppvSite) override { return CObjectWithSite::GetSite(riid, ppvSite); }

private:
    virtual ~CBuiltinTaskCommand() {}

    LONG _cRef;
    const BUILTIN_TASK *_pTask;
};

/* The view control shows while the frame shows a list and a folder view is there */
static
HRESULT
WINAPI
_CanShowView(
    _In_opt_ IUnknown *punkSite,
    _In_opt_ IShellItemArray *psia,
    _In_ BOOL fOkToBeSlow,
    _Out_ EXPCMDSTATE *pState)
{
    IPropertyBag *ppb;
    IFolderView *pfv;
    BOOL fListHidden;

    *pState = ECS_ENABLED;
    if (SUCCEEDED(IUnknown_QueryService(punkSite, IID_IFrameManager, IID_PPV_ARGS(&ppb))))
    {
        /* A frame that never recorded the state counts as hiding the list */
        if (FAILED(SHPropertyBag_ReadBOOL(ppb, L"ListViewHiddenState", &fListHidden)) || fListHidden)
            *pState = ECS_HIDDEN;
        ppb->Release();
    }

    if (SUCCEEDED(IUnknown_QueryService(punkSite, IID_IFolderView, IID_PPV_ARGS(&pfv))))
        pfv->Release();
    else
        *pState = ECS_HIDDEN;
    return S_OK;
}

static
HRESULT
WINAPI
_OnToggleView(
    _In_opt_ IUnknown *punkSite,
    _In_opt_ IShellItemArray *psia,
    _In_opt_ IBindCtx *pbc)
{
    IFolderView2 *pfv2;
    HRESULT hr;

    hr = IUnknown_QueryService(punkSite, IID_IFolderView, IID_PPV_ARGS(&pfv2));
    if (SUCCEEDED(hr))
    {
        ViewControlClick(pfv2);
        pfv2->Release();
    }
    return hr;
}

static
HRESULT
WINAPI
_CanTaskNewFolder(
    _In_opt_ IUnknown *punkSite,
    _In_opt_ IShellItemArray *psia,
    _In_ BOOL fOkToBeSlow,
    _Out_ EXPCMDSTATE *pState)
{
    *pState = CanDoNewFolderForItemFromSite(punkSite) ? ECS_ENABLED : ECS_HIDDEN;
    return S_OK;
}

/* The view's background menu makes the folder */
static
HRESULT
WINAPI
_OnNewFolder(
    _In_opt_ IUnknown *punkSite,
    _In_opt_ IShellItemArray *psia,
    _In_opt_ IBindCtx *pbc)
{
    return SHInvokeCommandOnSelection(punkSite, NULL, 4, "NewFolder");
}

static const BUILTIN_TASK c_taskViewControl =
{
    &UICID_ViewControl, 31296, 31297, L"shell32.dll,-182", _CanShowView, _OnToggleView
};

static const BUILTIN_TASK c_taskNewFolder =
{
    &UICID_NewFolder, 31236, 31237, L"shell32.dll,-319", _CanTaskNewFolder, _OnNewFolder
};

CBuiltinTaskCommand::CBuiltinTaskCommand(
    _In_ const BUILTIN_TASK *pTask) :
    _cRef(1),
    _pTask(pTask)
{
}

STDMETHODIMP
CBuiltinTaskCommand::QueryInterface(
    REFIID riid,
    void **ppv)
{
    static const QITAB qit[] =
    {
        QITABENT(CBuiltinTaskCommand, IExplorerCommand),
        QITABENT(CBuiltinTaskCommand, IObjectWithSite),
        {0},
    };
    return QISearch(this, qit, riid, ppv);
}

STDMETHODIMP_(ULONG)
CBuiltinTaskCommand::AddRef()
{
    return InterlockedIncrement(&_cRef);
}

STDMETHODIMP_(ULONG)
CBuiltinTaskCommand::Release()
{
    ULONG cRef = InterlockedDecrement(&_cRef);

    if (!cRef)
        delete this;
    return cRef;
}

static
HRESULT
LoadStringDup(
    _In_ UINT ids,
    _Outptr_ LPWSTR *ppsz)
{
    WCHAR szText[MAX_PATH];

    *ppsz = NULL;
    if (!LoadStringW(DUIFRAME_HINST, ids, szText, _countof(szText)))
        return HRESULT_FROM_WIN32(ERROR_RESOURCE_NAME_NOT_FOUND);
    return SHStrDupW(szText, ppsz);
}

STDMETHODIMP
CBuiltinTaskCommand::GetTitle(
    IShellItemArray *psiItemArray,
    LPWSTR *ppszName)
{
    return LoadStringDup(_pTask->idsTitle, ppszName);
}

STDMETHODIMP
CBuiltinTaskCommand::GetIcon(
    IShellItemArray *psiItemArray,
    LPWSTR *ppszIcon)
{
    return SHStrDupW(_pTask->pszIcon, ppszIcon);
}

STDMETHODIMP
CBuiltinTaskCommand::GetToolTip(
    IShellItemArray *psiItemArray,
    LPWSTR *ppszInfotip)
{
    return LoadStringDup(_pTask->idsToolTip, ppszInfotip);
}

STDMETHODIMP
CBuiltinTaskCommand::GetCanonicalName(
    GUID *pguidCommandName)
{
    *pguidCommandName = *_pTask->pguidCanonical;
    return S_OK;
}

STDMETHODIMP
CBuiltinTaskCommand::GetState(
    IShellItemArray *psiItemArray,
    BOOL fOkToBeSlow,
    EXPCMDSTATE *pCmdState)
{
    return _pTask->pfnState(_punkSite, psiItemArray, fOkToBeSlow, pCmdState);
}

STDMETHODIMP
CBuiltinTaskCommand::Invoke(
    IShellItemArray *psiItemArray,
    IBindCtx *pbc)
{
    return _pTask->pfnExecute(_punkSite, psiItemArray, pbc);
}

STDMETHODIMP
CBuiltinTaskCommand::GetFlags(
    EXPCMDFLAGS *pFlags)
{
    *pFlags = ECF_DEFAULT;
    return S_OK;
}

STDMETHODIMP
CBuiltinTaskCommand::EnumSubCommands(
    IEnumExplorerCommand **ppEnum)
{
    *ppEnum = NULL;
    return E_NOTIMPL;
}

/*
 * Special tasks by kind: 6 is the right side of the command bar, 7 the file dialog's bar.
 * The folder kind lists (1 to 5) need print, e-mail, burn, slide show and play tasks
 * shell32 does not have yet.
 */
HRESULT
WINAPI
LegacyEnumSpecialTasksByType(
    _In_ UINT uType,
    _COM_Outptr_ IEnumUICommand **ppenum)
{
    static const struct
    {
        UINT uType;
        const BUILTIN_TASK *pTask;
    } c_rgSpecialTasks[] =
    {
        { 6, &c_taskViewControl },
        { 7, &c_taskNewFolder },
    };
    const BUILTIN_TASK *pTask = NULL;
    CBuiltinTaskCommand *pCommand;
    IUnknown *punk;
    HRESULT hr;

    *ppenum = NULL;
    for (UINT i = 0; i < _countof(c_rgSpecialTasks); i++)
    {
        if (c_rgSpecialTasks[i].uType == uType)
        {
            pTask = c_rgSpecialTasks[i].pTask;
            break;
        }
    }

    if (!pTask)
        return E_INVALIDARG;

    pCommand = new CBuiltinTaskCommand(pTask);
    if (!pCommand)
        return E_OUTOFMEMORY;

    punk = static_cast<IExplorerCommand *>(pCommand);
    hr = Create_IEnumUICommandWithArray(&punk, 1, IID_IEnumUICommand, (void **)ppenum);
    pCommand->Release();
    return hr;
}

/* SFVM_GET_WEBVIEW_TASKS of file system folders, called from shell32's folder view callback */
EXTERN_C
HRESULT
WINAPI
DUIFrame_GetFolderWebViewTasks(
    _In_opt_ IUnknown *punkSite,
    _Out_ PVOID pvTasks)
{
    WEBVIEWTASKS *pTasks = (WEBVIEWTASKS *)pvTasks;

    ZeroMemory(pTasks, sizeof(*pTasks));
    return EnumCommonTasks(punkSite, &pTasks->penumFolderTasks);
}
