#include "theme.h"
#include <uxtheme.h>

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
#ifndef DWMWA_SYSTEMBACKDROP_TYPE
#define DWMWA_SYSTEMBACKDROP_TYPE 38
#endif
#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif

Theme MakeLightTheme() {
    Theme t;
    t.dark = false;
    t.bg = RGB(243,243,243);
    t.bgSidebar = RGB(238,238,238);
    t.bgCard = RGB(251,251,251);
    t.bgCardAlt = RGB(246,246,246);
    t.border = RGB(229,229,229);
    t.text = RGB(27,27,27);
    t.textMuted = RGB(96,96,96);
    t.accent = RGB(0,95,184);
    t.accentText = RGB(255,255,255);
    t.danger = RGB(196,43,28);
    t.success = RGB(15,123,15);
    t.warning = RGB(157,93,0);
    t.hover = RGB(0,0,0);
    t.select = RGB(0,95,184);
    t.inputBg = RGB(255,255,255);
    t.inputBorder = RGB(210,210,210);
    t.separator = RGB(225,225,225);
    return t;
}
Theme MakeDarkTheme() {
    Theme t;
    t.dark = true;
    t.bg = RGB(32,32,32);
    t.bgSidebar = RGB(44,44,44);
    t.bgCard = RGB(45,45,45);
    t.bgCardAlt = RGB(51,51,51);
    t.border = RGB(61,61,61);
    t.text = RGB(243,243,243);
    t.textMuted = RGB(170,170,170);
    t.accent = RGB(96,165,250); // lighter blue
    t.accentText = RGB(0,0,0);
    t.danger = RGB(255,99,99);
    t.success = RGB(108,203,95);
    t.warning = RGB(252,225,0);
    t.hover = RGB(255,255,255);
    t.select = RGB(96,165,250);
    t.inputBg = RGB(56,56,56);
    t.inputBorder = RGB(80,80,80);
    t.separator = RGB(62,62,62);
    return t;
}

bool SystemPrefersDark() {
    DWORD value = 1; // 1 = light, 0 = dark
    DWORD size = sizeof(value);
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        RegQueryValueExW(hKey, L"AppsUseLightTheme", nullptr, nullptr, (LPBYTE)&value, &size);
        RegCloseKey(hKey);
    }
    return value == 0;
}

Theme ResolveTheme(ThemeMode mode) {
    if (mode == ThemeMode::Light) return MakeLightTheme();
    if (mode == ThemeMode::Dark) return MakeDarkTheme();
    return SystemPrefersDark() ? MakeDarkTheme() : MakeLightTheme();
}

void ApplyFrameTheme(HWND hwnd, bool dark) {
    BOOL useDark = dark ? TRUE : FALSE;
    DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &useDark, sizeof(useDark));
    // Rounded corners
    DWORD corner = 2; // DWMWCP_ROUND
    DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));
}

void ApplyMica(HWND hwnd, bool dark) {
    ApplyFrameTheme(hwnd, dark);
    // Try Mica (DWMSBT_MAINWINDOW = 2), fallback to none
    DWORD backdrop = 2;
    HRESULT hr = DwmSetWindowAttribute(hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &backdrop, sizeof(backdrop));
    if (FAILED(hr)) {
        // older Win11: DWMWA_MICA_EFFECT = 1029
        BOOL mica = TRUE;
        DwmSetWindowAttribute(hwnd, 1029, &mica, sizeof(mica));
    }
    // Extend frame slightly for mica backdrop; we'll paint our own areas anyway.
    MARGINS margins = { -1 };
    DwmExtendFrameIntoClientArea(hwnd, &margins);
}

COLORREF Mix(COLORREF a, COLORREF b, int t) {
    int r = (GetRValue(a) * (255 - t) + GetRValue(b) * t) / 255;
    int g = (GetGValue(a) * (255 - t) + GetGValue(b) * t) / 255;
    int bl = (GetBValue(a) * (255 - t) + GetBValue(b) * t) / 255;
    return RGB(r,g,bl);
}
