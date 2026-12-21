/*
 * PROJECT:     ReactOS Shell
 * LICENSE:     LGPL-2.1-or-later
 * PURPOSE:     Orbit file operation dialogs
 */

#include "precomp.h"
#include <ui/orbitdlg.h>
#include "orbitfile.h"
#include "orbitfile_res.h"

namespace
{
const COLORREF Accent = RGB(0, 87, 151);
const COLORREF Detail = RGB(64, 84, 100);

CStringW
Label(
    _In_ UINT Id)
{
    WCHAR buffer[256] = {};
    LoadStringW(shell32_hInstance, Id, buffer, ARRAYSIZE(buffer));
    return CStringW(buffer);
}

void
Put(
    _In_ HWND Window,
    _In_ int Id,
    _In_ PCWSTR Text)
{
    WCHAR previous[MAX_PATH * 2 + 64];
    GetDlgItemTextW(Window, Id, previous, ARRAYSIZE(previous));
    if (lstrcmpW(previous, Text))
        SetDlgItemTextW(Window, Id, Text);
}

CStringW
Bytes(
    _In_ ULONGLONG Value)
{
    WCHAR buffer[64] = {};
    StrFormatByteSizeW(Value, buffer, ARRAYSIZE(buffer));
    return CStringW(buffer);
}

CStringW
ParentPath(
    _In_ PCWSTR Path)
{
    WCHAR dir[MAX_PATH];
    StringCchCopyW(dir, ARRAYSIZE(dir), Path);
    PathRemoveFileSpecW(dir);
    return CStringW(dir);
}

CStringW
Describe(
    _In_ PCWSTR Path)
{
    WIN32_FILE_ATTRIBUTE_DATA info;
    FILETIME local;
    SYSTEMTIME time;
    WCHAR date[64], clock[64];
    CStringW text;
    if (!GetFileAttributesExW(Path, GetFileExInfoStandard, &info) ||
        !FileTimeToLocalFileTime(&info.ftLastWriteTime, &local) ||
        !FileTimeToSystemTime(&local, &time) ||
        !GetDateFormatW(LOCALE_USER_DEFAULT, DATE_SHORTDATE, &time, NULL, date, ARRAYSIZE(date)) ||
        !GetTimeFormatW(LOCALE_USER_DEFAULT, TIME_NOSECONDS, &time, NULL, clock, ARRAYSIZE(clock)))
        return text;

    if (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
        text.Format(Label(IDS_OP_FILEMETA), date, clock);
    else
    {
        ULONGLONG size = ((ULONGLONG)info.nFileSizeHigh << 32) | info.nFileSizeLow;
        text.Format(Label(IDS_OP_METADATA), (PCWSTR)Bytes(size), date, clock);
    }
    return text;
}

HICON
ItemIcon(
    _In_opt_ PCWSTR Path,
    _In_ BOOL Folder)
{
    SHFILEINFOW info = {};
    if (Path && SHGetFileInfoW(Path, Folder ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL,
                               &info, sizeof(info), SHGFI_ICON | SHGFI_LARGEICON | SHGFI_USEFILEATTRIBUTES))
        return info.hIcon;
    return CopyIcon(LoadIconW(NULL, IDI_WARNING));
}

HFONT
HeadingFont(
    _In_ HWND Window)
{
    LOGFONTW font = {};
    GetObjectW((HFONT)SendMessageW(Window, WM_GETFONT, 0, 0), sizeof(font), &font);
    font.lfHeight = MulDiv(font.lfHeight, 4, 3);
    return CreateFontIndirectW(&font);
}

int
Top(
    _In_ HWND Window,
    _In_ int Id)
{
    RECT rect;
    GetWindowRect(GetDlgItem(Window, Id), &rect);
    MapWindowPoints(NULL, Window, (POINT *)&rect, 2);
    return rect.top;
}

INT_PTR
Background(
    _In_ HWND Window,
    _In_ UINT Message,
    _In_ WPARAM WParam,
    _In_ LPARAM LParam)
{
    HDC dc = (HDC)WParam;
    RECT gap = {0, 0, 0, 8};
    MapDialogRect(Window, &gap);
    int footer = Top(Window, IDCANCEL) - gap.bottom;
    if (Message == WM_ERASEBKGND)
    {
        RECT client;
        GetClientRect(Window, &client);
        int saved = SaveDC(dc);
        FillRect(dc, &client, OrbitDialog::Brush(dc, OrbitDialog::Paper));
        OrbitDialog::Footer(dc, client, footer);
        RestoreDC(dc, saved);
        return TRUE;
    }

    int id = GetDlgCtrlID((HWND)LParam);
    BOOL panel = Top(Window, id) >= footer;
    HBRUSH brush = OrbitDialog::Brush(dc, panel ? OrbitDialog::Panel : OrbitDialog::Paper);
    if (id == IDC_OP_HEADING)
        SetTextColor(dc, Accent);
    else if (id == IDC_OP_ROUTE || id == IDC_OP_INFO || id == IDC_OP_SPEED_LABEL ||
             id == IDC_OP_LEFT_LABEL || id == IDC_OP_ETA_LABEL)
        SetTextColor(dc, Detail);
    return (INT_PTR)brush;
}

struct Choice
{
    CStringW Name;
    CStringW Path;
    CStringW Info;
    HICON Icon;

    Choice() : Icon(NULL) {}
    ~Choice()
    {
        if (Icon)
            DestroyIcon(Icon);
    }

    void Set(_In_ UINT Caption, _In_ PCWSTR File)
    {
        Name = Label(Caption);
        Path = File;
        Info = Describe(File);
        Icon = ItemIcon(File, FALSE);
    }
};

struct Question
{
    UINT Title;
    UINT Action;
    CStringW Heading;
    CStringW Item;
    CStringW Location;
    CStringW Info;
    CStringW Hint;
    Choice Choices[3];
    BOOL Multiple;
    BOOL All;
    BOOL Skip;
    BOOL Conflict;
    HFONT Font;
    int Hot;

    Question() : Title(0), Action(0), Multiple(FALSE), All(FALSE), Skip(FALSE),
                 Conflict(FALSE), Font(NULL), Hot(0) {}

    void File(_In_opt_ PCWSTR Path, _In_ BOOL Metadata)
    {
        if (Path)
        {
            Item = PathFindFileNameW(Path);
            Location = ParentPath(Path);
            if (Metadata && !PathIsRelativeW(Path))
                Info = Describe(Path);
            if (PathIsRelativeW(Path))
                Location.Empty();
        }
        Choices[0].Icon = ItemIcon(Path, Path && !PathIsRelativeW(Path) && PathIsDirectoryW(Path));
    }
};

void
DrawChoice(
    _In_ Question *Dialog,
    _In_ const DRAWITEMSTRUCT *Draw)
{
    HDC dc = Draw->hDC;
    RECT rect = Draw->rcItem;
    int saved = SaveDC(dc);
    BOOL iconOnly = Draw->CtlID == IDC_OP_ICON;
    int index = Draw->CtlID == IDNO ? 1 : Draw->CtlID == IDC_OP_ALTERNATE ? 2 : 0;
    const Choice &choice = Dialog->Choices[index];
    BOOL pressed = Draw->itemState & ODS_SELECTED;
    BOOL focus = Draw->itemState & ODS_FOCUS;
    BOOL hot = !iconOnly && (pressed || focus || (int)Draw->CtlID == Dialog->Hot);
    int icon = min(GetSystemMetrics(SM_CXICON), rect.bottom - rect.top);
    int pad = max(3, icon / 4);
    FillRect(dc, &rect, OrbitDialog::Brush(dc, OrbitDialog::Paper));
    if (hot)
    {
        FrameRect(dc, &rect, OrbitDialog::Brush(dc, RGB(111, 175, 214)));
        InflateRect(&rect, -1, -1);
        FillRect(dc, &rect, OrbitDialog::Brush(dc, pressed ? RGB(206, 232, 248) : OrbitDialog::Panel));
        InflateRect(&rect, 1, 1);
    }
    if (choice.Icon)
        DrawIconEx(dc, iconOnly ? (rect.right - icon) / 2 : pad, (rect.bottom - icon) / 2,
                   choice.Icon, icon, icon, 0, NULL, DI_NORMAL);
    if (!iconOnly)
    {
        SelectObject(dc, (HFONT)SendMessageW(Draw->hwndItem, WM_GETFONT, 0, 0));
        SetBkMode(dc, TRANSPARENT);
        TEXTMETRICW metrics;
        GetTextMetricsW(dc, &metrics);
        int height = metrics.tmHeight;
        int lines = choice.Info.IsEmpty() ? 2 : 3;
        rect.left += icon + pad * 2;
        rect.right -= pad;
        rect.top = max(0, (rect.bottom - height * lines - pad / 2) / 2);
        rect.bottom = rect.top + height + pad / 2;
        HFONT normal = (HFONT)SelectObject(dc, Dialog->Font);
        SetTextColor(dc, Accent);
        DrawTextW(dc, choice.Name, -1, &rect, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
        SelectObject(dc, normal);
        rect.top = rect.bottom;
        rect.bottom += height;
        SetTextColor(dc, OrbitDialog::Text);
        DrawTextW(dc, choice.Path, -1, &rect, DT_NOPREFIX | DT_SINGLELINE | DT_PATH_ELLIPSIS);
        OffsetRect(&rect, 0, height);
        SetTextColor(dc, Detail);
        DrawTextW(dc, choice.Info, -1, &rect, DT_NOPREFIX | DT_SINGLELINE | DT_END_ELLIPSIS);
        if (focus && !(Draw->itemState & ODS_NOFOCUSRECT))
        {
            rect = Draw->rcItem;
            InflateRect(&rect, -3, -3);
            DrawFocusRect(dc, &rect);
        }
    }
    RestoreDC(dc, saved);
}

LRESULT
CALLBACK
ChoiceProc(
    _In_ HWND Window,
    _In_ UINT Message,
    _In_ WPARAM WParam,
    _In_ LPARAM LParam,
    _In_ UINT_PTR Id,
    _In_ DWORD_PTR Data)
{
    Question *dialog = (Question *)Data;
    if (Message == WM_MOUSEMOVE && dialog->Hot != (int)Id)
    {
        TRACKMOUSEEVENT track = {sizeof(track), TME_LEAVE, Window, 0};
        TrackMouseEvent(&track);
        dialog->Hot = (int)Id;
        InvalidateRect(Window, NULL, FALSE);
    }
    if (Message == WM_MOUSELEAVE)
    {
        if (dialog->Hot == (int)Id)
            dialog->Hot = 0;
        InvalidateRect(Window, NULL, FALSE);
    }
    if (Message == WM_NCDESTROY)
        RemoveWindowSubclass(Window, ChoiceProc, Id);
    return DefSubclassProc(Window, Message, WParam, LParam);
}

INT_PTR
CALLBACK
QuestionProc(
    _In_ HWND Window,
    _In_ UINT Message,
    _In_ WPARAM WParam,
    _In_ LPARAM LParam)
{
    Question *q = (Question *)GetWindowLongPtrW(Window, DWLP_USER);
    if (Message == WM_INITDIALOG)
    {
        q = (Question *)LParam;
        SetWindowLongPtrW(Window, DWLP_USER, LParam);
        SetWindowTextW(Window, Label(q->Title));
        q->Font = HeadingFont(Window);
        SendDlgItemMessageW(Window, IDC_OP_HEADING, WM_SETFONT, (WPARAM)q->Font, TRUE);
        Put(Window, IDC_OP_HEADING, q->Heading);
        if (q->Conflict)
        {
            const int buttons[] = {IDYES, IDNO, IDC_OP_ALTERNATE};
            for (unsigned int i = 0; i < ARRAYSIZE(buttons); i++)
            {
                HWND button = GetDlgItem(Window, buttons[i]);
                if (q->Choices[i].Name.IsEmpty())
                    ShowWindow(button, SW_HIDE);
                else
                {
                    SetWindowTextW(button, q->Choices[i].Name);
                    SetWindowSubclass(button, ChoiceProc, buttons[i], (DWORD_PTR)q);
                }
            }
        }
        else
        {
            Put(Window, IDC_OP_ITEM, q->Item);
            Put(Window, IDC_OP_ROUTE, q->Location);
            Put(Window, IDC_OP_INFO, q->Info);
            Put(Window, IDC_OP_HINT, q->Hint);
            if (q->Action)
                Put(Window, IDYES, Label(q->Action));
            else
            {
                ShowWindow(GetDlgItem(Window, IDYES), SW_HIDE);
                Put(Window, IDCANCEL, Label(IDS_OP_CLOSING));
            }
            if (!q->Skip)
            {
                RECT pos;
                GetWindowRect(GetDlgItem(Window, IDNO), &pos);
                MapWindowPoints(NULL, Window, (POINT *)&pos, 2);
                ShowWindow(GetDlgItem(Window, IDNO), SW_HIDE);
                if (q->Action)
                    SetWindowPos(GetDlgItem(Window, IDYES), NULL, pos.left, pos.top, pos.right - pos.left,
                                 pos.bottom - pos.top, SWP_NOACTIVATE | SWP_NOZORDER);
            }
        }
        if (!q->Multiple)
            ShowWindow(GetDlgItem(Window, IDC_OP_ALL), SW_HIDE);
        else if (q->Action == IDS_OP_RETRY)
            Put(Window, IDC_OP_ALL, Label(IDS_OP_ALLERROR));
        SetFocus(GetDlgItem(Window, IDCANCEL));
        return FALSE;
    }
    if (!q)
        return FALSE;
    switch (Message)
    {
        case WM_COMMAND:
            if (LOWORD(WParam) == IDYES || LOWORD(WParam) == IDNO || LOWORD(WParam) == IDCANCEL ||
                LOWORD(WParam) == IDC_OP_ALTERNATE)
            {
                q->All = IsDlgButtonChecked(Window, IDC_OP_ALL) == BST_CHECKED;
                EndDialog(Window, LOWORD(WParam));
                return TRUE;
            }
            break;
        case WM_CLOSE:
            EndDialog(Window, IDCANCEL);
            return TRUE;
        case WM_DRAWITEM:
            DrawChoice(q, (const DRAWITEMSTRUCT *)LParam);
            return TRUE;
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN:
        case WM_ERASEBKGND:
            return Background(Window, Message, WParam, LParam);
        case WM_DESTROY:
            DeleteObject(q->Font);
            break;
    }
    return FALSE;
}

int
Ask(
    _In_opt_ HWND Owner,
    _Inout_ Question &Dialog)
{
    UINT id = Dialog.Conflict ? IDD_ORBIT_CONFLICT : IDD_ORBIT_QUESTION;
    INT_PTR result = DialogBoxParamW(shell32_hInstance, MAKEINTRESOURCEW(id), Owner,
                                    QuestionProc, (LPARAM)&Dialog);
    return result > 0 ? (int)result : IDCANCEL;
}
}


OrbitTransfer::OrbitTransfer(
    _In_opt_ HWND Parent,
    _In_ UINT Count) :
    Data(), Stop(NULL), Worker(NULL), ThreadId(0), Resume(NULL), Cancelled(FALSE), BatchSize(Count),
    Request(0), FileChoice(0), FolderChoice(0), SkipError(0), Owner(Parent),
    Active(OrbitDialog::Active())
{
    InitializeCriticalSection(&Lock);
}

OrbitTransfer::~OrbitTransfer()
{
    if (Worker)
    {
        SetEvent(Stop);
        PostThreadMessageW(ThreadId, WM_NULL, 0, 0);
        while (MsgWaitForMultipleObjects(1, &Worker, FALSE, INFINITE, QS_SENDMESSAGE) == WAIT_OBJECT_0 + 1)
        {
            MSG message;
            PeekMessageW(&message, NULL, 0, 0, PM_NOREMOVE);
        }
        CloseHandle(Worker);
    }
    if (Resume)
        CloseHandle(Resume);
    if (Stop)
        CloseHandle(Stop);
    DeleteCriticalSection(&Lock);
}

void
OrbitTransfer::Cancel()
{
    InterlockedExchange(&Cancelled, TRUE);
    if (Resume)
        SetEvent(Resume);
}

BOOL
OrbitTransfer::CanProceed()
{
    if (Worker && WaitForSingleObject(Resume, 0) == WAIT_TIMEOUT)
    {
        while (MsgWaitForMultipleObjects(1, &Resume, FALSE, INFINITE, QS_SENDMESSAGE) == WAIT_OBJECT_0 + 1)
        {
            MSG message;
            PeekMessageW(&message, NULL, 0, 0, PM_NOREMOVE);
        }
    }
    return !InterlockedCompareExchange(&Cancelled, 0, 0);
}

void
OrbitTransfer::Prompt(
    _In_ BOOL Showing)
{
    EnterCriticalSection(&Lock);
    Data.Prompt = Showing;
    LeaveCriticalSection(&Lock);
}

int
OrbitTransfer::Conflict(
    _In_ UINT Operation,
    _In_ PCWSTR From,
    _In_ PCWSTR To,
    _In_opt_ PCWSTR Alternative,
    _In_ BOOL Folder,
    _In_ BOOL Multiple)
{
    int &saved = Folder ? FolderChoice : FileChoice;
    if (saved && (saved != IDC_OP_ALTERNATE || Alternative))
        return saved;
    if (!CanProceed())
        return IDCANCEL;
    Prompt(TRUE);
    Question dialog;
    dialog.Multiple = Multiple || BatchSize > 1;
    if (Folder)
    {
        dialog.Title = IDS_OP_MERGETITLE;
        dialog.Heading = Label(IDS_OP_MERGE);
        dialog.Action = IDS_OP_MERGEBUTTON;
        dialog.Hint = Label(IDS_OP_MERGENOTE);
        dialog.Skip = TRUE;
        dialog.File(To, TRUE);
    }
    else
    {
        dialog.Conflict = TRUE;
        dialog.Title = Operation == FO_COPY ? IDS_OP_COPYTITLE : IDS_OP_MOVETITLE;
        dialog.Heading = Label(IDS_OP_CONFLICT);
        dialog.Choices[0].Set(Operation == FO_COPY ? IDS_OP_REPLACE : IDS_OP_MOVEREPLACE, From);
        dialog.Choices[1].Set(IDS_OP_DONTCOPY, To);
        if (Alternative)
        {
            Choice &keep = dialog.Choices[2];
            keep.Name = Label(IDS_OP_KEEP);
            keep.Path = PathFindFileNameW(Alternative);
            keep.Icon = ItemIcon(From, FALSE);
        }
    }
    int result = Ask(Owner, dialog);
    if (result == IDCANCEL)
        Cancel();
    else if (dialog.Multiple && dialog.All)
        saved = result;
    Prompt(FALSE);
    return result;
}

BOOL
OrbitTransfer::Delete(
    _In_opt_ PCWSTR Path,
    _In_ DWORD Items,
    _In_ BOOL Recycle,
    _In_ BOOL Fallback)
{
    Prompt(TRUE);
    Question dialog;
    dialog.Title = Recycle ? IDS_OP_RECYCLETITLE : IDS_OP_DELETETITLE;
    dialog.Action = Recycle ? IDS_OP_TRASHBUTTON : IDS_OP_DELBUTTON;
    if (Items > 1)
    {
        dialog.Heading.Format(Label(Recycle ? IDS_OP_TRASHMULTI : IDS_OP_DELMULTI), Items);
        dialog.Item.Format(Label(IDS_OP_MULTI), Items);
        dialog.Info = Label(Recycle ? IDS_OP_RESTORE : IDS_OP_PERMANENT);
    }
    else
        dialog.Heading = Label(Fallback ? IDS_OP_CANTRECYCLE : Recycle ? IDS_OP_RECYCLENOTE : IDS_OP_DESTROY);
    dialog.File(Path, TRUE);
    if (!Path)
    {
        DestroyIcon(dialog.Choices[0].Icon);
        dialog.Choices[0].Icon = CopyIcon(LoadIconW(shell32_hInstance, MAKEINTRESOURCEW(IDI_SHELL_CONFIRM_DELETE)));
    }
    BOOL result = Ask(Owner, dialog) == IDYES;
    if (!result)
        Cancel();
    Prompt(FALSE);
    return result;
}

BOOL
OrbitTransfer::ConfirmRename(
    _In_ PCWSTR From,
    _In_ PCWSTR To)
{
    Question dialog;
    dialog.Title = IDS_OP_RENAME;
    dialog.Heading = Label(IDS_OP_EXTENSION);
    dialog.Hint = Label(IDS_OP_EXTNOTE);
    dialog.Action = IDS_OP_CHANGE;
    dialog.File(From, FALSE);
    dialog.Info.Format(Label(IDS_OP_TO), PathFindFileNameW(To));
    return Ask(Owner, dialog) == IDYES;
}

int
OrbitTransfer::Failure(
    _In_ UINT Operation,
    _In_ DWORD Error,
    _In_opt_ PCWSTR Path,
    _In_ BOOL Retry,
    _In_ BOOL Multiple)
{
    if (Retry && Error && Error == SkipError)
        return IDNO;
    if (!CanProceed())
        return IDCANCEL;

    Prompt(TRUE);
    Question dialog;
    dialog.Title = !Operation ? IDS_OP_NEW : Operation == FO_DELETE ? IDS_OP_DELETEFAIL :
                   Operation == FO_RENAME ? IDS_OP_RENAME :
                   Operation == FO_COPY ? IDS_OP_COPYTITLE : IDS_OP_MOVETITLE;
    dialog.File(Path, FALSE);
    dialog.Action = Retry ? IDS_OP_RETRY : 0;
    dialog.Skip = Retry && (Multiple || BatchSize > 1);
    dialog.Multiple = dialog.Skip;
    dialog.Info.Format(Label(IDS_OP_ERRCODE), Error);
    switch (Error)
    {
        case ERROR_SHARING_VIOLATION:
        case ERROR_LOCK_VIOLATION:
            dialog.Title = IDS_OP_INUSE;
            dialog.Heading = Label(IDS_OP_LOCKED);
            break;
        case ERROR_WRITE_PROTECT:
        case ERROR_ACCESS_DENIED:
            dialog.Title = IDS_OP_DENIED;
            dialog.Heading = Label(IDS_OP_PERMISSION);
            break;
        case ERROR_DISK_FULL:
        case ERROR_HANDLE_DISK_FULL:
            dialog.Heading = Label(IDS_OP_FULL);
            break;
        case ERROR_ALREADY_EXISTS:
        case ERROR_FILE_EXISTS:
            dialog.Heading = Label(IDS_OP_EXISTS);
            break;
        case ERROR_PATH_NOT_FOUND:
        case ERROR_FILE_NOT_FOUND:
            dialog.Heading = Label(IDS_OP_MISSING);
            break;
        case DE_SAMEFILE:
            dialog.Heading = Label(IDS_OP_SAME);
            break;
        case DE_DESTSUBTREE:
            dialog.Heading = Label(IDS_OP_SUBTREE);
            break;
        default:
            dialog.Heading = Label(IDS_OP_FAILED);
            break;
    }
    WCHAR message[256];
    if (Error != DE_SAMEFILE && Error != DE_DESTSUBTREE &&
        FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                       NULL, Error, 0, message, ARRAYSIZE(message), NULL))
        dialog.Hint = message;
    int result = Ask(Owner, dialog);
    if (result == IDCANCEL && Retry)
        Cancel();
    if (result == IDNO && dialog.All)
        SkipError = Error;
    Prompt(FALSE);
    return result;
}

void
OrbitTransfer::Begin(
    _In_ UINT Operation,
    _In_ UINT Index)
{
    EnterCriticalSection(&Lock);
    ZeroMemory(&Data, sizeof(Data));
    Data.Operation = Operation;
    Request = Index;
    LeaveCriticalSection(&Lock);
    if (Stop || Resume)
        return;
    Stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    Resume = CreateEventW(NULL, TRUE, TRUE, NULL);
    if (Stop && Resume)
        Worker = CreateThread(NULL, 0, ThreadProc, this, 0, &ThreadId);
}

void
OrbitTransfer::Ready(
    _In_ ULONGLONG Total,
    _In_ DWORD Items)
{
    EnterCriticalSection(&Lock);
    Data.Total = Total;
    Data.Items = Items;
    Data.Ready = TRUE;
    LeaveCriticalSection(&Lock);
}

void
OrbitTransfer::Item(
    _In_ PCWSTR From,
    _In_opt_ PCWSTR To)
{
    EnterCriticalSection(&Lock);
    StringCchCopyW(Data.Source, ARRAYSIZE(Data.Source), From);
    StringCchCopyW(Data.Destination, ARRAYSIZE(Data.Destination), To ? To : L"");
    Data.Current = 0;
    LeaveCriticalSection(&Lock);
}

void
OrbitTransfer::Update(
    _In_ ULONGLONG Value)
{
    EnterCriticalSection(&Lock);
    Data.Current = Value;
    LeaveCriticalSection(&Lock);
}

void
OrbitTransfer::Finish(
    _In_ ULONGLONG Value,
    _In_ BOOL Transferred)
{
    EnterCriticalSection(&Lock);
    Data.Done += Value;
    if (Transferred)
        Data.Copied += Data.Current;
    Data.Current = 0;
    Data.Finished++;
    LeaveCriticalSection(&Lock);
}


namespace
{
struct TransferView
{
    OrbitTransfer *Job;
    HFONT Font;
    int Offset;
    BOOL Expanded;
    BOOL Paused;
    DWORD LastTick;
    UINT Request;
    ULONGLONG LastBytes;
    ULONGLONG Rate[48];
    UINT Percent;
    BOOL Measuring;
    BOOL ItemRate;
    UINT Samples;

    void ShowDetails(_In_ HWND Window, _In_ BOOL Show)
    {
        RECT bounds;
        GetWindowRect(Window, &bounds);
        int change = Show ? Offset : -Offset;
        const int details[] = {IDC_OP_GRAPH, IDC_OP_LEFT, IDC_OP_LEFT_LABEL, IDC_OP_SPEED,
                               IDC_OP_SPEED_LABEL, IDC_OP_ETA, IDC_OP_ETA_LABEL};
        HDWP layout = BeginDeferWindowPos(ARRAYSIZE(details) + 3);
        for (int id : details)
        {
            layout = DeferWindowPos(layout, GetDlgItem(Window, id), NULL, 0, 0, 0, 0,
                                    SWP_NOSIZE | SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW |
                                    (Show ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
        }

        const int buttons[] = {IDC_OP_DETAILS, IDC_OP_PAUSE, IDCANCEL};
        for (int id : buttons)
        {
            HWND child = GetDlgItem(Window, id);
            RECT pos;
            GetWindowRect(child, &pos);
            MapWindowPoints(NULL, Window, (POINT *)&pos, 2);
            layout = DeferWindowPos(layout, child, NULL, pos.left, pos.top + change, 0, 0,
                                    SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW);
        }
        if (!layout || !EndDeferWindowPos(layout))
            return;
        Expanded = Show;
        Put(Window, IDC_OP_DETAILS, Label(Show ? IDS_OP_LESS : IDS_OP_DETAILS));
        SetWindowPos(Window, NULL, 0, 0, bounds.right - bounds.left, bounds.bottom - bounds.top + change,
                     SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW);
        RedrawWindow(Window, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME |
                                        RDW_ALLCHILDREN | RDW_UPDATENOW);
    }

    void Paint(_In_ const DRAWITEMSTRUCT *Draw)
    {
        HDC dc = Draw->hDC;
        RECT box = Draw->rcItem;
        int saved = SaveDC(dc);
        FrameRect(dc, &box, OrbitDialog::Brush(dc, RGB(144, 168, 184)));
        InflateRect(&box, -1, -1);
        FillRect(dc, &box, OrbitDialog::Brush(dc, RGB(242, 248, 251)));
        int width = box.right - box.left;
        int height = box.bottom - box.top;
        COLORREF color = Paused ? RGB(210, 139, 24) : RGB(31, 151, 75);
        if (Draw->CtlID == IDC_OP_METER)
        {
            if (Measuring)
            {
                box.left += MulDiv(width * 3 / 4, (GetTickCount() / 20) % 100, 100);
                box.right = box.left + width / 4;
            }
            else
                box.right = box.left + MulDiv(width, Percent, 100);
            FillRect(dc, &box, OrbitDialog::Brush(dc, color));
            box.bottom = box.top + height / 2;
            FillRect(dc, &box, OrbitDialog::Brush(dc, Paused ? RGB(255, 202, 85) : RGB(97, 203, 118)));
        }
        else
        {
            ULONGLONG peak = 1;
            for (ULONGLONG value : Rate)
                peak = max(peak, value);
            for (int i = 1; i < 4; i++)
            {
                RECT line = {box.left, box.top + i * height / 4, box.right, box.top + i * height / 4 + 1};
                FillRect(dc, &line, OrbitDialog::Brush(dc, RGB(211, 227, 234)));
            }
            POINT points[ARRAYSIZE(Rate) + 2];
            for (int i = 0; i < (int)ARRAYSIZE(Rate); i++)
            {
                points[i].x = box.left + MulDiv(i, width - 1, ARRAYSIZE(Rate) - 1);
                points[i].y = box.bottom - 1 - (LONG)(Rate[i] * (height - 3) / peak);
            }
            points[ARRAYSIZE(Rate)] = {box.right - 1, box.bottom - 1};
            points[ARRAYSIZE(Rate) + 1] = {box.left, box.bottom - 1};
            SelectObject(dc, GetStockObject(NULL_PEN));
            SelectObject(dc, OrbitDialog::Brush(dc, Paused ? RGB(255, 234, 177) : RGB(187, 232, 196)));
            Polygon(dc, points, ARRAYSIZE(points));
            SelectObject(dc, GetStockObject(DC_PEN));
            SetDCPenColor(dc, color);
            Polyline(dc, points, ARRAYSIZE(Rate));
        }
        RestoreDC(dc, saved);
    }
};
}

INT_PTR
CALLBACK
OrbitTransfer::ProgressProc(
    _In_ HWND Window,
    _In_ UINT Message,
    _In_ WPARAM WParam,
    _In_ LPARAM LParam)
{
    TransferView *view = (TransferView *)GetWindowLongPtrW(Window, DWLP_USER);
    if (Message == WM_INITDIALOG)
    {
        view = (TransferView *)LParam;
        SetWindowLongPtrW(Window, DWLP_USER, LParam);
        view->Offset = Top(Window, IDC_OP_PAUSE) - Top(Window, IDC_OP_GRAPH) - 10;
        view->Font = HeadingFont(Window);
        SendDlgItemMessageW(Window, IDC_OP_HEADING, WM_SETFONT, (WPARAM)view->Font, TRUE);
        view->ShowDetails(Window, FALSE);
        SetTimer(Window, 1, 180, NULL);
        return FALSE;
    }
    if (!view)
        return FALSE;
    OrbitTransfer *job = view->Job;
    if (Message == WM_TIMER)
    {
        EnterCriticalSection(&job->Lock);
        Snapshot data = job->Data;
        UINT request = job->Request;
        LeaveCriticalSection(&job->Lock);
        if (data.Prompt)
        {
            if (IsWindowVisible(Window))
                ShowWindow(Window, SW_HIDE);
            view->LastTick = 0;
            return TRUE;
        }
        BOOL cancelled = InterlockedCompareExchange(&job->Cancelled, 0, 0);
        if (cancelled)
            return TRUE;
        DWORD tick = GetTickCount();
        ULONGLONG copied = data.Copied + data.Current;
        ULONGLONG done = min(data.Total, data.Done + data.Current);
        DWORD items = min(data.Finished, data.Items);
        ULONGLONG remaining = data.Total - done;
        BOOL itemRate = data.Operation == FO_DELETE || (data.Operation == FO_MOVE && !copied);
        if (itemRate)
            copied = (ULONGLONG)items * 1000;
        if (!view->LastTick || request != view->Request || view->Paused ||
            itemRate != view->ItemRate || copied < view->LastBytes)
        {
            if (request != view->Request || itemRate != view->ItemRate)
            {
                ZeroMemory(view->Rate, sizeof(view->Rate));
                view->Samples = 0;
                view->ItemRate = itemRate;
            }
            view->Request = request;
            view->LastTick = tick;
            view->LastBytes = copied;
        }
        DWORD elapsed = tick - view->LastTick;
        if (elapsed >= 500)
        {
            MoveMemory(view->Rate, view->Rate + 1, sizeof(view->Rate) - sizeof(view->Rate[0]));
            view->Rate[ARRAYSIZE(view->Rate) - 1] = (copied - view->LastBytes) * 1000 / elapsed;
            if (view->Samples < 6)
                view->Samples++;
            view->LastTick = tick;
            view->LastBytes = copied;
            if (view->Expanded)
                InvalidateRect(GetDlgItem(Window, IDC_OP_GRAPH), NULL, FALSE);
        }

        UINT titleId = data.Operation == FO_MOVE ? IDS_OP_MOVE :
                       data.Operation == FO_DELETE ? IDS_OP_DELETE : IDS_OP_COPY;
        CStringW title = Label(titleId);
        CStringW text;
        UINT fraction = data.Total ? (UINT)((double)done * 100 / data.Total) :
                        data.Items ? (UINT)((ULONGLONG)items * 100 / data.Items) : 0;
        UINT percent = (UINT)(((ULONGLONG)request * 100 + fraction) / max(1u, job->BatchSize));
        if (!data.Ready || view->Percent != percent || view->Measuring || !IsWindowVisible(Window))
        {
            view->Measuring = !data.Ready;
            view->Percent = min(100u, percent);
            InvalidateRect(GetDlgItem(Window, IDC_OP_METER), NULL, FALSE);
            text.Format(Label(IDS_OP_PERCENT), (PCWSTR)title, view->Percent);
            SetWindowTextW(Window, data.Ready ? (PCWSTR)text : (PCWSTR)title);
        }

        if (view->Paused)
            text = Label(IDS_OP_PAUSED);
        else if (!data.Ready)
            text = Label(IDS_OP_SCAN);
        else
            text.Format(Label(IDS_OP_PERCENT), (PCWSTR)title, view->Percent);
        Put(Window, IDC_OP_HEADING, text);
        if (data.Destination[0])
            text.Format(Label(IDS_OP_ROUTE), (PCWSTR)ParentPath(data.Source), (PCWSTR)ParentPath(data.Destination));
        else if (data.Source[0])
            text.Format(Label(IDS_OP_FROM), (PCWSTR)ParentPath(data.Source));
        else
            text = Label(IDS_OP_PREPARING);
        Put(Window, IDC_OP_ROUTE, text);
        Put(Window, IDC_OP_ITEM, PathFindFileNameW(data.Source));
        if (view->Expanded)
        {
            ULONGLONG rate = 0;
            for (UINT i = 0; i < view->Samples; i++)
                rate += view->Rate[ARRAYSIZE(view->Rate) - 1 - i];
            if (view->Samples)
                rate /= view->Samples;
            if (rate && !view->Paused && itemRate)
                text.Format(Label(IDS_OP_ITEMRATE), (DWORD)(rate / 1000), (DWORD)(rate / 100 % 10));
            else if (rate && !view->Paused)
                text.Format(Label(IDS_OP_RATE), (PCWSTR)Bytes(rate));
            else
                text = view->Paused ? Label(IDS_OP_PAUSED) : Label(IDS_OP_UNKNOWN);
            Put(Window, IDC_OP_SPEED, text);
            if (job->BatchSize > 1)
                text.Format(Label(IDS_OP_BATCH), request + 1, job->BatchSize);
            else if (!data.Ready)
                text = Label(IDS_OP_CALC);
            else
                text.Format(Label(IDS_OP_REMAIN), data.Items - items, (PCWSTR)Bytes(remaining));
            Put(Window, IDC_OP_LEFT, text);
            if (rate && !view->Paused && job->BatchSize == 1)
            {
                ULONGLONG left = itemRate ? (ULONGLONG)(data.Items - items) * 1000 : remaining;
                DWORD seconds = (DWORD)(left / rate + !!(left % rate));
                text.Format(Label(IDS_OP_TIME), seconds / 3600, seconds / 60 % 60, seconds % 60);
            }
            else
                text = view->Paused ? Label(IDS_OP_PAUSED) : Label(IDS_OP_UNKNOWN);
            Put(Window, IDC_OP_ETA, text);
        }
        if (!IsWindowVisible(Window))
            ShowWindow(Window, SW_SHOWNORMAL);
        return TRUE;
    }
    if (Message == WM_CLOSE || (Message == WM_COMMAND && LOWORD(WParam) == IDCANCEL))
    {
        job->Cancel();
        Put(Window, IDC_OP_HEADING, Label(IDS_OP_CANCEL));
        EnableWindow(GetDlgItem(Window, IDC_OP_PAUSE), FALSE);
        EnableWindow(GetDlgItem(Window, IDCANCEL), FALSE);
        return TRUE;
    }
    if (Message == WM_COMMAND && LOWORD(WParam) == IDC_OP_PAUSE)
    {
        view->Paused = !view->Paused;
        if (view->Paused)
            ResetEvent(job->Resume);
        else
            SetEvent(job->Resume);
        Put(Window, IDC_OP_PAUSE, Label(view->Paused ? IDS_OP_RESUME : IDS_OP_PAUSE));
        InvalidateRect(GetDlgItem(Window, IDC_OP_METER), NULL, FALSE);
        InvalidateRect(GetDlgItem(Window, IDC_OP_GRAPH), NULL, FALSE);
        return TRUE;
    }
    if (Message == WM_COMMAND && LOWORD(WParam) == IDC_OP_DETAILS)
    {
        view->ShowDetails(Window, !view->Expanded);
        return TRUE;
    }
    if (Message == WM_DRAWITEM)
    {
        view->Paint((DRAWITEMSTRUCT *)LParam);
        return TRUE;
    }
    if (Message == WM_ERASEBKGND || Message == WM_CTLCOLORSTATIC || Message == WM_CTLCOLORBTN)
        return Background(Window, Message, WParam, LParam);
    if (Message == WM_DESTROY)
    {
        KillTimer(Window, 1);
        DeleteObject(view->Font);
    }
    return FALSE;
}

DWORD
WINAPI
OrbitTransfer::ThreadProc(
    _In_ void *Context)
{
    OrbitTransfer *job = (OrbitTransfer *)Context;
    /* Leave keyboard focus with the question until the transfer resumes. */
    DWORD delay = 1000;
    for (;;)
    {
        if (WaitForSingleObject(job->Stop, delay) != WAIT_TIMEOUT)
            return 0;
        EnterCriticalSection(&job->Lock);
        BOOL prompting = job->Data.Prompt;
        LeaveCriticalSection(&job->Lock);
        if (!prompting)
            break;
        delay = 100;
    }

    TransferView view = {};
    view.Job = job;
    HWND window = CreateDialogParamW(shell32_hInstance, MAKEINTRESOURCEW(IDD_ORBIT_TRANSFER),
                                     NULL, ProgressProc, (LPARAM)&view);
    if (!window)
        return 1;

    MSG msg;
    while (WaitForSingleObject(job->Stop, 0) == WAIT_TIMEOUT)
    {
        if (GetMessageW(&msg, NULL, 0, 0) <= 0)
        {
            job->Cancel();
            break;
        }
        if (!IsDialogMessageW(window, &msg))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    KillTimer(window, 1);
    DestroyWindow(window);
    return 0;
}

