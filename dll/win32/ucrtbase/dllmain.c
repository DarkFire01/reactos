/*
 * PROJECT:     ReactOS ucrtbase
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     DLL entry point
 */

#include <windef.h>
#include <winbase.h>

BOOL WINAPI __acrt_DllMain(HINSTANCE hInstance, DWORD Reason, LPVOID Reserved);

#ifdef _M_AMD64
BOOL msvcrt_init_handler4(void);
void msvcrt_free_handler4(void);
#endif

/**
 * @brief Runs the AppCRT entry point and sets up the C++ frame handler state.
 */
BOOL
WINAPI
UcrtbaseDllMain(
    _In_ HINSTANCE hInstance,
    _In_ DWORD Reason,
    _In_opt_ LPVOID Reserved)
{
    BOOL Result;

    Result = __acrt_DllMain(hInstance, Reason, Reserved);

#ifdef _M_AMD64
    if (Reason == DLL_PROCESS_ATTACH && Result)
    {
        if (!msvcrt_init_handler4())
        {
            __acrt_DllMain(hInstance, DLL_PROCESS_DETACH, NULL);
            return FALSE;
        }
    }
    else if (Reason == DLL_PROCESS_DETACH && Reserved == NULL)
    {
        msvcrt_free_handler4();
    }
#endif

    return Result;
}
