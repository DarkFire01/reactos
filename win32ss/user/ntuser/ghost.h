BOOL FASTCALL IntMakeHungWindowGhosted(HWND hwndHung);
BOOL FASTCALL IntIsGhostWindow(PWND Window);
HWND FASTCALL IntGhostWindowFromHungWindow(PWND pHungWnd);
HWND FASTCALL IntHungWindowFromGhostWindow(PWND pGhostWnd);
VOID NTAPI UserGhostThreadEntry(VOID);

