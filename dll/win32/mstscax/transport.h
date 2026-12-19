#pragma once

#include "wire.h"
#include <sspi.h>

namespace Rdp
{
struct Attempt
{
    Connection State;
    WCHAR Server[256];
    LONG Port;
    WCHAR UserName[514];
    CredHandle Credential;
    HRESULT CredentialStatus;
    HWND Notify;
    HWND Parent;
    bool PublicMode;
    bool WarnOnUntrusted;
    HANDLE Cancel;
    HANDLE Worker;
    HRESULT Result;
    WCHAR Detail[192];
    LONG Connected;
    bool Delivered;
    bool LoginDelivered;
    ULONG Painted;
    ULONG TouchEpoch;
    ULONG ContactId[10];
    HANDLE Digitizer[10];
    Contact ActiveContacts[10];
    HWND TouchWindow;
    ULONG PointerSerial;
    HCURSOR Cursor;
    bool Hidden;
    BYTE Held[512];
    USHORT Buttons;
    USHORT MouseX;
    USHORT MouseY;
    DWORD LastTouch;
    Input Queue[128];
    ULONG Head;
    ULONG Count;
    CRITICAL_SECTION Lock;
    WNDPROC Previous;
    void *Owner;
};

HRESULT
PrepareCredentials(
    _Inout_ Attempt *Job,
    _In_opt_ HWND Parent);

void
ReleaseCredentials(
    _Inout_ Attempt *Job);

DWORD
WINAPI
RunConnection(
    _In_ LPVOID Argument);
}
