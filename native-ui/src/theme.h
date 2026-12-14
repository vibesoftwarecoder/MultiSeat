#pragma once
#include <windows.h>
#include <dwmapi.h>
#include <string>

enum class ThemeMode { System, Light, Dark };

struct Theme {
    bool dark = false;
    COLORREF bg = RGB(243,243,243);
    COLORREF bgSidebar = RGB(238,238,238);
    COLORREF bgCard = RGB(255,255,255);
    COLORREF bgCardAlt = RGB(249,249,249);
    COLORREF border = RGB(225,225,225);
    COLORREF text = RGB(32,32,32);
    COLORREF textMuted = RGB(96,96,96);
    COLORREF accent = RGB(0,103,192);
    COLORREF accentText = RGB(255,255,255);
    COLORREF danger = RGB(196,43,28);
    COLORREF success = RGB(15,123,15);
    COLORREF warning = RGB(157,93,0);
    COLORREF hover = RGB(0,0,0); // with alpha logic in paint
    COLORREF select = RGB(0,103,192);
    COLORREF inputBg = RGB(255,255,255);
    COLORREF inputBorder = RGB(200,200,200);
    COLORREF separator = RGB(220,220,220);
};

Theme MakeLightTheme();
Theme MakeDarkTheme();
bool SystemPrefersDark();
Theme ResolveTheme(ThemeMode mode);
void ApplyFrameTheme(HWND hwnd, bool dark);
void ApplyMica(HWND hwnd, bool dark);
COLORREF Mix(COLORREF a, COLORREF b, int t /*0..255*/);
