#pragma once

PIDLCPanelStruct *PanelApplet(_In_ LPCITEMIDLIST Child);
const CLSID *PanelClass(_In_ LPCITEMIDLIST Child);

namespace Panel
{
    enum { Legacy = -2, Home = -1, All = 0 };
    enum
    {
        Personalize = 128, Wallpaper, WindowColor, Resolution,
        NetworkCenter, Connections, NetworkSetup, NetworkDiagnostics, SystemInfo,
        PowerOptions, PowerPlan, PowerButtons, PowerCreate,
        AccountsHome, AccountList, AccountPicture, AccountName, AccountPassword, PageEnd
    };
    extern const WCHAR CenterName[];
    extern const WCHAR ConnectionsName[];
    extern const WCHAR SystemName[];
    extern const WCHAR PowerName[];
    extern const WCHAR AccountsName[];

    struct PageTarget
    {
        int Id;
        GUID Scheme;
    };

    bool IsPage(_In_ int Id);
    bool PageAllowed(_In_ int Id);
    PCWSTR PagePath(_In_ int Id);
    HRESULT Navigate(_In_opt_ HWND Owner, _In_opt_ IShellBrowser *Browser, _In_ int Id,
                     _In_opt_ const GUID *Scheme = NULL);
    HWND CreateSettingsPage(_In_ HWND Parent, _In_ IShellBrowser *Browser, _In_ int Id, _In_ REFGUID Scheme);

    struct Category
    {
        int Id;
        UINT Title;
        UINT Icon;
    };

    struct Item
    {
        WCHAR Name[MAX_PATH];
        WCHAR ClassId[39];
        WCHAR File[MAX_PATH];
        WCHAR TaskSource[MAX_PATH];
        UINT Groups;
        int Primary;
        UINT Index;
    };

    extern const CLSID FolderId;
    extern const WCHAR Root[];
    extern const Category Categories[8];

    struct TaskLink
    {
        TaskLink *Next;
        WCHAR Id[39];
        WCHAR Caption[MAX_PATH];
        WCHAR Target[MAX_PATH];
        WCHAR Page[MAX_PATH];
        WCHAR Keywords[512];
        UINT Groups;
        bool Unsupported;
    };

    TaskLink *ReadTasks(_In_ const Item &Entry);
    void FreeTasks(_In_opt_ TaskLink *First);

    int Normalize(_In_ int Id);
    UINT Title(_In_ int Id);
    int Preferred();
    bool SmallIcons();
    void SaveView(_In_ int Id, _In_ bool Small);
    bool Allowed(_In_ const Item &Entry, _In_opt_z_ PCWSTR Label);
    void Describe(_In_ PCUITEMID_CHILD Child, _Out_ Item &Entry);
    HRESULT Resolve(_In_z_ PCWSTR Name, _Out_ Item &Entry);
    HRESULT Launch(_In_opt_ HWND Owner, _In_ const Item &Entry, _In_opt_z_ PCWSTR Page,
                   _In_opt_ IShellBrowser *Browser = NULL);
    HRESULT CreateView(_In_ const PageTarget &Target, _In_ REFIID Riid, _COM_Outptr_ void **Result);
}
