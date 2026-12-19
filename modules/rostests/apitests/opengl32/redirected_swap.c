/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     BSD-2-Clause
 * PURPOSE:     Check double-buffered OpenGL on a GDI redirection bitmap.
 */

#include <windows.h>
#include <GL/gl.h>
#include "wine/test.h"

typedef HRESULT (WINAPI *PFN_GET_SURFACE)(
    _In_ HWND Window,
    _In_ LUID Adapter,
    _In_opt_ HMONITOR Monitor,
    _In_ DWORD Flags,
    _Inout_ UINT *Format,
    _Out_ HANDLE *Surface,
    _Out_opt_ ULONG64 *UpdateId);

static
void
CheckFrames(
    _In_ HWND Window,
    _In_ HDC Dc)
{
    static const COLORREF Colors[] = { RGB(255, 0, 0), RGB(0, 255, 0), RGB(0, 0, 255) };
    PIXELFORMATDESCRIPTOR Pfd = { sizeof(Pfd), 1 };
    HGLRC Context;
    INT Format;
    UINT Index;

    Pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    Pfd.iPixelType = PFD_TYPE_RGBA;
    Pfd.cColorBits = 32;
    Format = ChoosePixelFormat(Dc, &Pfd);
    if (!Format || !DescribePixelFormat(Dc, Format, sizeof(Pfd), &Pfd) ||
        !(Pfd.dwFlags & PFD_DOUBLEBUFFER) || (Pfd.dwFlags & PFD_GENERIC_FORMAT))
    {
        skip("No double-buffered ICD format\n");
        return;
    }

    if (!SetPixelFormat(Dc, Format, &Pfd))
    {
        ok(0, "SetPixelFormat failed with %lu\n", GetLastError());
        return;
    }

    Context = wglCreateContext(Dc);
    ok(Context != NULL, "wglCreateContext failed with %lu\n", GetLastError());
    if (!Context)
        return;

    if (!wglMakeCurrent(Dc, Context))
    {
        ok(0, "wglMakeCurrent failed with %lu\n", GetLastError());
        wglDeleteContext(Context);
        return;
    }

    UpdateWindow(Window);
    for (Index = 0; Index < ARRAYSIZE(Colors); Index++)
    {
        GLubyte Pixel[4] = {0};
        COLORREF Actual, Expected = Colors[Index];
        DWORD Start;

        glClearColor(Index == 0, Index == 1, Index == 2, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        glReadPixels(16, 16, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, Pixel);
        ok(RGB(Pixel[0], Pixel[1], Pixel[2]) == Expected, "Wrong back buffer on frame %u\n", Index);
        ok(SwapBuffers(Dc), "SwapBuffers failed with %lu\n", GetLastError());

        Start = GetTickCount();
        while ((Actual = GetPixel(Dc, 16, 16)) != Expected && GetTickCount() - Start < 500)
        {
            MSG Msg;
            while (PeekMessageW(&Msg, Window, 0, 0, PM_REMOVE))
                DispatchMessageW(&Msg);
            Sleep(10);
        }
        ok(Actual == Expected, "Frame %u has color %#lx, expected %#lx\n", Index, Actual, Expected);
    }

    wglMakeCurrent(NULL, NULL);
    wglDeleteContext(Context);
}

START_TEST(redirected_swap)
{
    WNDCLASSW Class = {0};
    HMODULE Dwm = LoadLibraryW(L"dwmapi.dll");
    PFN_GET_SURFACE GetSurface;
    HWND Window;
    HANDLE Surface = NULL;
    LUID Adapter = {0};
    UINT Format = 87;
    ULONG64 UpdateId = 0;
    HRESULT Result;

    GetSurface = Dwm ? (PFN_GET_SURFACE)GetProcAddress(Dwm, MAKEINTRESOURCEA(100)) : NULL;
    if (!GetSurface)
    {
        skip("No DWM shared surface API\n");
        goto Cleanup;
    }

    Class.style = CS_OWNDC;
    Class.lpfnWndProc = DefWindowProcW;
    Class.hInstance = GetModuleHandleW(NULL);
    Class.lpszClassName = L"RosRedirectedSwap";
    if (!RegisterClassW(&Class))
    {
        ok(0, "RegisterClass failed with %lu\n", GetLastError());
        goto Cleanup;
    }

    Window = CreateWindowExW(WS_EX_NOACTIVATE, Class.lpszClassName, NULL, WS_VISIBLE | WS_POPUP,
                             50, 50, 32, 32, NULL, NULL, Class.hInstance, NULL);
    ok(Window != NULL, "CreateWindow failed with %lu\n", GetLastError());
    if (Window)
    {
        Result = GetSurface(Window, Adapter, NULL, 0x10, &Format, &Surface, &UpdateId);
        if (Result == DWM_S_GDI_REDIRECTION_SURFACE_BLT_VIA_GDI && !Surface)
        {
            HDC Dc = GetDC(Window);
            ok(Dc != NULL, "GetDC failed with %lu\n", GetLastError());
            if (Dc)
            {
                CheckFrames(Window, Dc);
                ReleaseDC(Window, Dc);
            }
        }
        else
        {
            skip("Window does not use a GDI redirection bitmap (hr %#lx)\n", Result);
        }
        DestroyWindow(Window);
    }

    UnregisterClassW(Class.lpszClassName, Class.hInstance);
Cleanup:
    if (Dwm)
        FreeLibrary(Dwm);
}
