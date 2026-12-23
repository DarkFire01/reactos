/*
 * PROJECT:     ReactOS Text Input Runtime
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     Contract between the input service, the text input server, the keyboard host and CoreInputView
 * COPYRIGHT:   Copyright 2026 Justin Miller <justin.miller@reactos.org>
 */

#pragma once

#include <windef.h>
#include <winbase.h>
#include <winuser.h>
#include <unknwn.h>
#include <strsafe.h>

/*
 * CoreInputView publishes keyboard requests under WNF_TKBN_KEYBOARD_SET_VISIBLE_REQUESTED. The text input
 * server picks them up and asks its owner, the input service, to show or hide the keyboard. The keyboard
 * host reports what it covers back to the server, which publishes the keyboard view for CoreInputView.
 */

/* WNF_TKBN_KEYBOARD_SET_VISIBLE_REQUESTED */
constexpr ULONG64 TisKeyboardRequestState = 0x0F840539A3BCD035ULL;

/* Session scoped name for the keyboard view; Windows carries this over CoreMessaging instead */
constexpr ULONG64 TisKeyboardViewState = 0x1784053FA3BC0835ULL;

constexpr ULONG TisActionShow = 1;
constexpr ULONG TisActionHide = 2;

/* What CoreInputView publishes: show or hide, the view kind, and the desktop the request is for */
struct TIS_KEYBOARD_REQUEST
{
    ULONG Action;
    ULONG Kind;
    WCHAR Desktop[64];
};
static_assert(sizeof(TIS_KEYBOARD_REQUEST) == 136, "keyboard request layout");

/* One occluding input view, in the layout Windows serializes CoreInputView occlusions with */
struct TIS_OCCLUSION
{
    ULONG Id;
    FLOAT X;
    FLOAT Y;
    FLOAT Width;
    FLOAT Height;
    ULONG Kind;
};
static_assert(sizeof(TIS_OCCLUSION) == 24, "occlusion layout");

constexpr ULONG TisMaximumOcclusions = 4;

/* The keyboard view as the server publishes it; occlusions are in screen pixels */
struct TIS_KEYBOARD_VIEW
{
    ULONG Sequence;
    ULONG Visible;
    ULONG Kind;
    ULONG SupportedKinds;
    WCHAR Desktop[64];
    ULONG Count;
    TIS_OCCLUSION Occlusions[TisMaximumOcclusions];
};

/* Message windows; the server and input service ones are message only, the host one is the keyboard */
#define TIS_SERVER_WINDOW_CLASS L"ReactOS.TextInputServer"
#define TIS_HOST_WINDOW_CLASS   L"ReactOS.TextInputHost"
#define TIS_HOST_IMAGE_NAME     L"TextInputHost.exe"

/* Posted to the host window: WPARAM is TisActionShow or TisActionHide, LPARAM the view kind */
constexpr UINT TisHostRequestMessage = WM_APP + 0x54;

/* COPYDATASTRUCT::dwData of a TIS_KEYBOARD_VIEW the host sends to the server window */
constexpr ULONG_PTR TisViewReportData = 0x54495356;

/* Who the request comes from; all zero for requests that did not come through a registered host */
struct TIS_ROUTING_INFO
{
    ULONG ProcessId;
    ULONG ViewId;
    ULONG64 Endpoint;
    ULONG64 Reserved[3];
};

/* The input service side of the server, which decides on the software keyboard */
struct __declspec(uuid("6a2fd2c3-7c1e-4b5f-9e0b-2d4a8b3e51c7")) __declspec(novtable) ITisServerOwner : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE RequestSoftwareKeyboardVisibilityChange(BOOLEAN Show, ULONG Kind, BOOLEAN *Deployed) = 0;
};

/* The text input server TextInputServerCreate hands out */
struct __declspec(uuid("0d7e6b84-31a9-4c62-8f15-5b9c2e7a4d03")) __declspec(novtable) ITisServer : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE RequestSoftwareKeyboardVisibilityChange(const TIS_ROUTING_INFO *Routing, BOOLEAN Show, ULONG Kind) = 0;
    virtual HRESULT STDMETHODCALLTYPE Disconnect() = 0;
};

typedef HRESULT (WINAPI *PFN_TEXT_INPUT_SERVER_CREATE)(IUnknown *Formatter, ITisServerOwner *Owner, IUnknown *Port, BOOLEAN Virtualized, ITisServer **Server);

/* The ntdll notification calls, with state names passed as their 64 bit value */
typedef LONG (NTAPI TIS_WNF_CALLBACK)(ULONG64 StateName, ULONG ChangeStamp, PVOID TypeId, PVOID Context, const VOID *Buffer, ULONG Length);

extern "C"
LONG
NTAPI
RtlSubscribeWnfStateChangeNotification(
    _Outptr_ PVOID *Subscription,
    _In_ ULONG64 StateName,
    _In_ ULONG ChangeStamp,
    _In_ TIS_WNF_CALLBACK *Callback,
    _In_opt_ PVOID Context,
    _In_opt_ const VOID *TypeId,
    _In_opt_ ULONG SerializationGroup);

extern "C"
LONG
NTAPI
RtlUnsubscribeWnfNotificationWaitForCompletion(
    _In_ PVOID Subscription);

extern "C"
LONG
NTAPI
NtQueryWnfStateData(
    _In_ const ULONG64 *StateName,
    _In_opt_ const VOID *TypeId,
    _In_opt_ const VOID *ExplicitScope,
    _Out_ ULONG *ChangeStamp,
    _Out_writes_bytes_to_opt_(*BufferSize, *BufferSize) PVOID Buffer,
    _Inout_ ULONG *BufferSize);

extern "C"
LONG
NTAPI
RtlPublishWnfStateData(
    _In_ ULONG64 StateName,
    _In_opt_ const VOID *TypeId,
    _In_reads_bytes_opt_(Length) const VOID *Buffer,
    _In_ ULONG Length,
    _In_opt_ const VOID *ExplicitScope);

/* Prefix, thread desktop and session, as the text input components name per desktop objects */
inline VOID
TisDesktopUniqueName(
    _In_ PCWSTR Prefix,
    _Out_writes_(Capacity) PWSTR Name,
    _In_ ULONG Capacity)
{
    WCHAR Desktop[MAX_PATH] = {};
    DWORD Session = 0;
    DWORD Needed = 0;
    HDESK Handle = GetThreadDesktop(GetCurrentThreadId());

    if (!Capacity)
        return;
    if (!ProcessIdToSessionId(GetCurrentProcessId(), &Session) || !Handle ||
        !GetUserObjectInformationW(Handle, UOI_NAME, Desktop, sizeof(Desktop) - sizeof(WCHAR), &Needed))
    {
        StringCchCopyW(Name, Capacity, Prefix);
        return;
    }
    StringCchPrintfW(Name, Capacity, L"%s%s%d", Prefix, Desktop, static_cast<INT>(Session));
}
