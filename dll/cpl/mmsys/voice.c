/*
 *
 * PROJECT:         ReactOS Multimedia Control Panel
 * FILE:            dll/cpl/mmsys/voice.c
 * PURPOSE:         ReactOS Multimedia Control Panel
 * PROGRAMMER:      Thomas Weidenmueller <w3seek@reactos.com>
 *                  Johannes Anderwald <janderwald@reactos.com>
 *                  Dmitry Chapyshev <dmitry@reactos.org>
 */

#include "mmsys.h"
#include <objbase.h>
#include <mmdeviceapi.h>
#include <reactos/audioengine.h>

typedef struct _VOICE_PAGE
{
    WCHAR Choice[2][AE_ID_LENGTH];
    WCHAR Id[AE_MAX_ENDPOINTS][AE_ID_LENGTH];
} VOICE_PAGE;

static const UINT VoiceLists[] = { IDC_DEVICE_VOICE_LIST, IDC_DEVICE_VOICE_REC_LIST };

static
const AE_STATE *
VoiceOpenState(VOID)
{
    HANDLE File;
    const AE_STATE *State;

    File = OpenFileMappingW(FILE_MAP_READ, FALSE, AE_STATE_SECTION_NAME);
    if (!File)
        return NULL;
    State = MapViewOfFile(File, FILE_MAP_READ, 0, 0, sizeof(*State));
    CloseHandle(File);
    if (State && (State->Magic != AE_STATE_MAGIC || State->Version != AE_PROTOCOL_VERSION))
    {
        UnmapViewOfFile(State);
        return NULL;
    }
    return State;
}

static
VOID
VoiceRefresh(
    _In_ HWND Dialog,
    _Inout_ VOICE_PAGE *Page)
{
    const AE_STATE *State = VoiceOpenState();
    WCHAR Text[AE_NAME_LENGTH];
    ULONG Flow, Index;
    int Selected, Item;
    HWND List;

    for (Flow = 0; Flow < ARRAYSIZE(VoiceLists); Flow++)
    {
        List = GetDlgItem(Dialog, VoiceLists[Flow]);
        SendMessageW(List, CB_RESETCONTENT, 0, 0);
        Selected = 0;
        for (Index = 0; State && Index < min(State->EndpointCount, AE_MAX_ENDPOINTS); Index++)
        {
            const AE_ENDPOINT_STATE *Device = &State->Endpoints[Index];
            if (Device->Flow != Flow || Device->DeviceState != DEVICE_STATE_ACTIVE)
                continue;
            StringCchCopyNW(Text, ARRAYSIZE(Text), Device->FriendlyName, ARRAYSIZE(Device->FriendlyName));
            StringCchCopyNW(Page->Id[Index], AE_ID_LENGTH, Device->Id, AE_ID_LENGTH);
            Item = (int)SendMessageW(List, CB_ADDSTRING, 0, (LPARAM)Text);
            if (Item < 0)
                continue;
            SendMessageW(List, CB_SETITEMDATA, Item, Index);
            if (Page->Choice[Flow][0] ? !lstrcmpiW(Page->Choice[Flow], Page->Id[Index])
                                     : Index == State->DefaultEndpoint[Flow][eCommunications])
                Selected = Item;
        }

        if (SendMessageW(List, CB_GETCOUNT, 0, 0) == 0)
        {
            LoadStringW(hApplet, IDS_NO_DEVICES, Text, ARRAYSIZE(Text));
            SendMessageW(List, CB_ADDSTRING, 0, (LPARAM)Text);
            EnableWindow(List, FALSE);
        }
        else
        {
            EnableWindow(List, TRUE);
        }
        SendMessageW(List, CB_SETCURSEL, Selected, 0);
    }
    if (State)
        UnmapViewOfFile(State);
}

static
BOOL
VoiceRequest(
    _In_ HANDLE Pipe,
    _In_ const AE_REQUEST *Request)
{
    AE_REPLY Reply;
    DWORD Count;
    DWORD Size = Request->Header.Size;

    return WriteFile(Pipe, Request, Size, &Count, NULL) && Count == Size &&
           ReadFile(Pipe, &Reply, sizeof(Reply), &Count, NULL) &&
           Count >= sizeof(Reply.Header) && SUCCEEDED(Reply.Header.Status);
}

static
BOOL
VoiceApply(
    _Inout_ VOICE_PAGE *Page)
{
    const AE_STATE *State;
    AE_REQUEST Request = {0};
    HANDLE Pipe;
    ULONG Flow, Index;
    BOOL Success;

    if (!Page->Choice[eRender][0] && !Page->Choice[eCapture][0])
        return TRUE;
    State = VoiceOpenState();
    if (!State)
        return FALSE;
    Pipe = CreateFileW(AE_PIPE_NAME, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING,
                       SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, NULL);
    if (Pipe == INVALID_HANDLE_VALUE)
    {
        UnmapViewOfFile(State);
        return FALSE;
    }
    Request.Header.Command = AeCommandHello;
    Request.Header.Size = sizeof(Request.Hello);
    Request.Hello.Version = AE_PROTOCOL_VERSION;
    Request.Hello.ProcessId = GetCurrentProcessId();
    Success = VoiceRequest(Pipe, &Request);
    for (Flow = 0; Success && Flow < ARRAYSIZE(VoiceLists); Flow++)
    {
        if (!Page->Choice[Flow][0])
            continue;
        Success = FALSE;
        for (Index = 0; Index < min(State->EndpointCount, AE_MAX_ENDPOINTS); Index++)
        {
            const AE_ENDPOINT_STATE *Device = &State->Endpoints[Index];
            if (Device->Flow != Flow || Device->DeviceState != DEVICE_STATE_ACTIVE ||
                _wcsnicmp(Device->Id, Page->Choice[Flow], AE_ID_LENGTH))
                continue;
            Request.Header.Command = AeCommandSetDefault;
            Request.Header.Size = sizeof(Request.SetDefault);
            Request.SetDefault.Endpoint = Index;
            Request.SetDefault.Role = eCommunications;
            Success = VoiceRequest(Pipe, &Request) && State->DefaultEndpoint[Flow][eCommunications] == Index;
            if (Success)
                Page->Choice[Flow][0] = UNICODE_NULL;
            break;
        }
    }
    CloseHandle(Pipe);
    UnmapViewOfFile(State);
    return Success;
}

INT_PTR
CALLBACK
VoiceDlgProc(
    _In_ HWND hwndDlg,
    _In_ UINT uMsg,
    _In_ WPARAM wParam,
    _In_ LPARAM lParam)
{
    VOICE_PAGE *Page = (VOICE_PAGE *)GetWindowLongPtrW(hwndDlg, DWLP_USER);
    ULONG Flow, Index;
    int Item;

    switch (uMsg)
    {
        case WM_INITDIALOG:
            Page = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*Page));
            if (!Page)
                return FALSE;
            SetWindowLongPtrW(hwndDlg, DWLP_USER, (LONG_PTR)Page);
            VoiceRefresh(hwndDlg, Page);
            return TRUE;

        case WM_COMMAND:
            if (!Page || HIWORD(wParam) != CBN_SELCHANGE)
                break;
            for (Flow = 0; Flow < ARRAYSIZE(VoiceLists); Flow++)
            {
                if (LOWORD(wParam) != VoiceLists[Flow])
                    continue;
                Item = (int)SendMessageW((HWND)lParam, CB_GETCURSEL, 0, 0);
                Index = (ULONG)SendMessageW((HWND)lParam, CB_GETITEMDATA, Item, 0);
                if (Index >= AE_MAX_ENDPOINTS)
                    break;
                StringCchCopyW(Page->Choice[Flow], AE_ID_LENGTH, Page->Id[Index]);
                PropSheet_Changed(GetParent(hwndDlg), hwndDlg);
                return TRUE;
            }
            break;

        case WM_NOTIFY:
            if (!Page)
                break;
            switch (((NMHDR *)lParam)->code)
            {
                case PSN_SETACTIVE:
                    VoiceRefresh(hwndDlg, Page);
                    break;
                case PSN_APPLY:
                    SetWindowLongPtrW(hwndDlg, DWLP_MSGRESULT,
                                      VoiceApply(Page) ? PSNRET_NOERROR : PSNRET_INVALID_NOCHANGEPAGE);
                    VoiceRefresh(hwndDlg, Page);
                    return TRUE;
            }
            break;

        case WM_DESTROY:
            if (Page)
            {
                SetWindowLongPtrW(hwndDlg, DWLP_USER, 0);
                HeapFree(GetProcessHeap(), 0, Page);
            }
            break;
    }

    return FALSE;
}
