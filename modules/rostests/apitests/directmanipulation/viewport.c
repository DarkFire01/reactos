/* Direct Manipulation setup while a window is processing WM_NCCREATE. */

#define COBJMACROS
#include <apitest.h>
#include <objbase.h>
#include <initguid.h>
#include <directmanipulation.h>

static void
TestViewport(
    _In_ HWND Window)
{
    IDirectManipulationManager *Manager = NULL;
    IDirectManipulationUpdateManager *Updates = NULL;
    IDirectManipulationViewport *View = NULL;
    IDirectManipulationContent *Content = NULL;
    DIRECTMANIPULATION_STATUS State;
    RECT Bounds = {0, 0, 1000, 1000}, Actual;
    float Matrix[6];
    HRESULT Hr;

    Hr = CoCreateInstance(&CLSID_DirectManipulationManager, NULL, CLSCTX_INPROC_SERVER,
                          &IID_IDirectManipulationManager, (void **)&Manager);
    ok_hex(Hr, S_OK);
    if (FAILED(Hr))
        return;

    Hr = IDirectManipulationManager_GetUpdateManager(Manager,
                                                     &IID_IDirectManipulationUpdateManager,
                                                     (void **)&Updates);
    ok_hex(Hr, S_OK);
    if (FAILED(Hr))
        goto Exit;

    Hr = IDirectManipulationManager_CreateViewport(Manager, NULL, Window,
                                                   &IID_IDirectManipulationViewport, (void **)&View);
    ok_hex(Hr, S_OK);
    if (FAILED(Hr))
        goto Exit;

    ok_hex(IDirectManipulationViewport_GetStatus(View, &State), S_OK);
    ok_int(State, DIRECTMANIPULATION_BUILDING);
    Hr = IDirectManipulationViewport_ActivateConfiguration(View,
             DIRECTMANIPULATION_CONFIGURATION_INTERACTION |
             DIRECTMANIPULATION_CONFIGURATION_TRANSLATION_X |
             DIRECTMANIPULATION_CONFIGURATION_TRANSLATION_Y |
             DIRECTMANIPULATION_CONFIGURATION_TRANSLATION_INERTIA |
             DIRECTMANIPULATION_CONFIGURATION_RAILS_X |
             DIRECTMANIPULATION_CONFIGURATION_RAILS_Y |
             DIRECTMANIPULATION_CONFIGURATION_SCALING);
    ok_hex(Hr, S_OK);
    Hr = IDirectManipulationViewport_SetViewportOptions(View,
             DIRECTMANIPULATION_VIEWPORT_OPTIONS_MANUALUPDATE |
             DIRECTMANIPULATION_VIEWPORT_OPTIONS_DISABLEPIXELSNAPPING);
    ok_hex(Hr, S_OK);
    ok_hex(IDirectManipulationViewport_SetViewportRect(View, &Bounds), S_OK);
    ok_hex(IDirectManipulationManager_Activate(Manager, Window), S_OK);
    ok_hex(IDirectManipulationViewport_Enable(View), S_OK);
    ok_hex(IDirectManipulationViewport_GetStatus(View, &State), S_OK);
    ok_int(State, DIRECTMANIPULATION_ENABLED);
    ok_hex(IDirectManipulationViewport_GetViewportRect(View, &Actual), S_OK);
    ok(EqualRect(&Bounds, &Actual), "Viewport bounds changed\n");

    Hr = IDirectManipulationViewport_GetPrimaryContent(View, &IID_IDirectManipulationContent,
                                                       (void **)&Content);
    ok_hex(Hr, S_OK);
    if (SUCCEEDED(Hr))
    {
        ok_hex(IDirectManipulationContent_SetContentRect(Content, &Bounds), S_OK);
        ok_hex(IDirectManipulationViewport_ZoomToRect(View, 0, 0, 500, 500, FALSE), S_FALSE);
        ok_hex(IDirectManipulationUpdateManager_Update(Updates, NULL), S_FALSE);
        Hr = IDirectManipulationContent_GetContentTransform(Content, Matrix, ARRAYSIZE(Matrix));
        ok_hex(Hr, S_OK);
        if (SUCCEEDED(Hr))
            ok(Matrix[0] == 2 && Matrix[3] == 2, "Unexpected scale %f, %f\n", Matrix[0], Matrix[3]);
        IDirectManipulationContent_Release(Content);
    }

    ok_hex(IDirectManipulationViewport_Stop(View), S_OK);
    ok_hex(IDirectManipulationViewport_Abandon(View), S_OK);
    ok_hex(IDirectManipulationViewport_Enable(View), HRESULT_FROM_WIN32(ERROR_INVALID_STATE));
    ok_hex(IDirectManipulationManager_Deactivate(Manager, Window), S_OK);
    IDirectManipulationViewport_Release(View);

Exit:
    if (Updates)
        IDirectManipulationUpdateManager_Release(Updates);
    IDirectManipulationManager_Release(Manager);
}

static LRESULT
CALLBACK
WindowProc(
    _In_ HWND Window,
    _In_ UINT Message,
    _In_ WPARAM WParam,
    _In_ LPARAM LParam)
{
    if (Message == WM_NCCREATE)
        TestViewport(Window);
    return DefWindowProcW(Window, Message, WParam, LParam);
}

START_TEST(viewport)
{
    WNDCLASSW Class = {0};
    HWND Window;
    HRESULT Hr = CoInitialize(NULL);

    ok_hex(Hr, S_OK);
    if (FAILED(Hr))
        return;
    Class.hInstance = GetModuleHandleW(NULL);
    Class.lpfnWndProc = WindowProc;
    Class.lpszClassName = L"DirectManipulationTest";
    if (RegisterClassW(&Class))
    {
        Window = CreateWindowW(Class.lpszClassName, L"", WS_OVERLAPPEDWINDOW, 0, 0, 600, 600,
                               NULL, NULL, Class.hInstance, NULL);
        ok(Window != NULL, "Window creation failed, error %lu\n", GetLastError());
        if (Window)
            DestroyWindow(Window);
        UnregisterClassW(Class.lpszClassName, Class.hInstance);
    }
    else
        ok(0, "Class registration failed, error %lu\n", GetLastError());
    CoUninitialize();
}
