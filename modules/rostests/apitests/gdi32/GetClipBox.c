/*
 * PROJECT:         ReactOS api tests
 * LICENSE:         GPL - See COPYING in the top level directory
 * PURPOSE:         Test for GetClipBox
 * PROGRAMMERS:     Timo Kreuzer
 */

#include "precomp.h"

void Test_GetClipBox()
{
    HWND hWnd;
    HDC hdc;
    RECT rect;
    HRGN hrgn, hrgn2;
    int ret;

    /* Create a window */
    hWnd = CreateWindowW(L"BUTTON", L"TestWindow", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                        CW_USEDEFAULT, CW_USEDEFAULT, 100, 100,
                        NULL, NULL, 0, 0);
    ok(hWnd != NULL, "CreateWindowW failed\n");
    if (hWnd == NULL)
    {
        return;
    }

    hdc = GetDC(hWnd);

    /* Test invalid DC */
    SetLastError(ERROR_SUCCESS);
    ret = GetClipBox((HDC)0x12345, &rect);
    ok(ret == ERROR, "Expected ERROR, got %d\n", ret);
    ok((GetLastError() == 0) || (GetLastError() == ERROR_INVALID_HANDLE), "Expected 0, got %ld\n", GetLastError());

    //ret = GetClipBox(hdc, &rect);
    //ok_int(ret, SIMPLEREGION);
    //ok_rect(&rect, 0, 0, 132, 68);

    /* Create a clip region */
    hrgn = CreateRectRgn(5, 7, 50, 50);
    SelectClipRgn(hdc, hrgn);
    DeleteObject(hrgn);
    ret = GetClipBox(hdc, &rect);
    ok_int(ret, SIMPLEREGION);
    ok_rect(&rect, 5, 7, 50, 50);

    /* Set clip region as meta region */
    SetMetaRgn(hdc);

    /* Create a new clip region */
    hrgn = CreateRectRgn(10, 10, 100, 100);
    SelectClipRgn(hdc, hrgn);
    DeleteObject(hrgn);
    ret = GetClipBox(hdc, &rect);
    ok_int(ret, SIMPLEREGION);
    ok_rect(&rect, 10, 10, 50, 50);

    /* Create an empty clip region */
    hrgn = CreateRectRgn(10, 10, 10, 30);
    SelectClipRgn(hdc, hrgn);
    DeleteObject(hrgn);
    ret = GetClipBox(hdc, &rect);
    ok_int(ret, NULLREGION);
    ok_rect(&rect, 0, 0, 0, 0);

    /* Create a complex region */
    hrgn = CreateRectRgn(10, 10, 30, 30);
    hrgn2 = CreateRectRgn(20, 20, 60, 60);
    ok_int(CombineRgn(hrgn, hrgn, hrgn2, RGN_OR), COMPLEXREGION);
    SelectClipRgn(hdc, hrgn);
    DeleteObject(hrgn2);
    ret = GetClipBox(hdc, &rect);
    ok_int(ret, COMPLEXREGION);
    ok_rect(&rect, 10, 10, 50, 50);

    /* Set scaling but keep the mapping mode (viewport should not be changed) */
    ok_int(SetViewportExtEx(hdc, 1000, 1000, NULL), 1);
    ret = GetClipBox(hdc, &rect);
    ok_int(ret, COMPLEXREGION);
    ok_rect(&rect, 10, 10, 50, 50);

    /* Set unisotropic mode, ClipBox should be unchanged */
    ok_int(SetMapMode(hdc, MM_ANISOTROPIC), 1);
    ret = GetClipBox(hdc, &rect);
    ok_int(ret, COMPLEXREGION);
    ok_rect(&rect, 10, 10, 50, 50);

    /* Now set viewport again */
    ok_int(SetViewportExtEx(hdc, 200, 400, NULL), 1);
    ret = GetClipBox(hdc, &rect);
    ok_int(ret, COMPLEXREGION); // obviously some special secret feature...
    ok_rect(&rect, 0, 0, 0, 0);

    /* Reset clip region */
    SelectClipRgn(hdc, NULL);
    SetMetaRgn(hdc);
    ret = GetClipBox(hdc, &rect);
    ok_int(ret, SIMPLEREGION);
    ok_rect(&rect, 0, 0, 0, 0);

    hrgn = CreateRectRgn(10, 10, 190, 190);
    SelectClipRgn(hdc, hrgn);
    ret = GetClipBox(hdc, &rect);
    ok_int(ret, SIMPLEREGION);
    ok_rect(&rect, 0, 0, 0, 0);

    /* Now also set the window extension */
    ok_int(SetWindowExtEx(hdc, 400, 600, NULL), 1);
    ret = GetClipBox(hdc, &rect);
    ok_int(ret, SIMPLEREGION);
    ok_rect(&rect, 20, 15, 100, 75);

    hrgn = CreateRectRgn(30, 30, 300, 300);
    SelectClipRgn(hdc, hrgn);
    SetMetaRgn(hdc);
    ret = GetClipBox(hdc, &rect);
    ok_int(ret, SIMPLEREGION);
    ok_rect(&rect, 60, 45, 100, 75);

    ReleaseDC(hWnd, hdc);
    DestroyWindow(hWnd);
}

static
ULONG
CountTextPixels(
    _In_reads_(Count) const DWORD *Pixels,
    _In_ ULONG Count)
{
    ULONG Index, Ink = 0;

    GdiFlush();
    for (Index = 0; Index < Count; Index++)
    {
        if ((Pixels[Index] & 0x00FFFFFF) != 0x00FFFFFF)
            Ink++;
    }

    return Ink;
}

static
VOID
Test_ClippedLabel(VOID)
{
    enum { Width = 96, Height = 48, Split = Height / 2 };
    BITMAPINFO Info = {{sizeof(BITMAPINFOHEADER), Width, -Height, 1, 32, BI_RGB}};
    RECT Label = {0, Split, Width, Height}, Box;
    HDC Dc;
    HBITMAP Bitmap;
    HGDIOBJ Old;
    DWORD *Pixels;
    ULONG Ink;

    Dc = CreateCompatibleDC(NULL);
    ok(Dc != NULL, "CreateCompatibleDC failed\n");
    if (!Dc)
        return;

    Bitmap = CreateDIBSection(Dc, &Info, DIB_RGB_COLORS, (VOID **)&Pixels, NULL, 0);
    ok(Bitmap != NULL, "CreateDIBSection failed\n");
    if (!Bitmap)
    {
        DeleteDC(Dc);
        return;
    }

    Old = SelectObject(Dc, Bitmap);
    SetBkMode(Dc, TRANSPARENT);
    PatBlt(Dc, 0, 0, Width, Height, WHITENESS);
    ok(IntersectClipRect(Dc, 0, 0, Width, Split) != ERROR, "First clip failed\n");
    ok_int(GetClipBox(Dc, &Box), SIMPLEREGION);

    /* Only the icon is visible when its label starts at the viewport edge. */
    DrawTextW(Dc, L"kbd.dll", -1, &Label, DT_CENTER | DT_WORDBREAK | DT_EDITCONTROL);
    Ink = CountTextPixels(Pixels, Width * Height);
    ok_eq_ulong(Ink, 0);

    ok(IntersectClipRect(Dc, 0, Split, Width, Height) != ERROR, "Second clip failed\n");
    ok_int(GetClipBox(Dc, &Box), NULLREGION);
    ok_int(TextOutW(Dc, 0, Split, L"kbd.dll", 7), TRUE);
    Ink = CountTextPixels(Pixels, Width * Height);
    ok_eq_ulong(Ink, 0);

    SelectClipRgn(Dc, NULL);
    ok_int(TextOutW(Dc, 0, Split, L"kbd.dll", 7), TRUE);
    Ink = CountTextPixels(Pixels + Width * Split, Width * Split);
    ok(Ink != 0, "Expected visible text after clearing the clip\n");

    SelectObject(Dc, Old);
    DeleteObject(Bitmap);
    DeleteDC(Dc);
}

START_TEST(GetClipBox)
{
    Test_GetClipBox();
    Test_ClippedLabel();
}

