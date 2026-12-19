#pragma once

#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#include <windows.h>
#include <olectl.h>
#include <ocidl.h>
#include "mstsax.h"

extern HINSTANCE Instance;
extern LONG Objects;

HRESULT
LoadControlLibrary(
    _Out_ ITypeLib **Library);

HRESULT
CreateControl(
    _In_ REFIID Iid,
    _COM_Outptr_ void **Result);

