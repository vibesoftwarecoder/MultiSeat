#include <windows.h>
#include <objbase.h>

#include "app.h"

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, LPWSTR, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    int rc = 0;
    {
        App app(hInst);
        rc = app.Run();
    }

    if (SUCCEEDED(hr)) CoUninitialize();
    return rc;
}
