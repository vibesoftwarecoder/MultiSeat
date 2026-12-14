#include "app.h"
#include "util.h"

#include <commctrl.h>
#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>
#include <cctype>
#include <memory>
#include <thread>

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "shell32.lib")

namespace {

constexpr wchar_t kWindowClass[] = L"MultiSeatAppWindow";
constexpr wchar_t kAppTitle[] = L"MultiSeat";
constexpr UINT WM_APP_ASYNC = WM_APP + 1;
constexpr UINT_PTR kTimerId = 1;
constexpr int kSidebar = 232;
constexpr int kHeader = 84;
constexpr int kStatus = 30;
constexpr int kPad = 28;

struct NavDef {
    Page page;
    const wchar_t* label;
    const wchar_t* icon;
};
const NavDef kNav[] = {
    {Page::Home, L"Asientos", L"\uE80F"},
    {Page::Accounts, L"Cuentas", L"\uE77B"},
    {Page::Input, L"Entrada", L"\uE7FC"},
    {Page::System, L"Sistema", L"\uE770"},
    {Page::Install, L"Instalación", L"\uE896"},
    {Page::Settings, L"Ajustes", L"\uE713"},
};
constexpr int kNavCount = static_cast<int>(sizeof(kNav) / sizeof(kNav[0]));

const wchar_t* PageTitle(Page p) {
    switch (p) {
        case Page::Home: return L"Asientos";
        case Page::Accounts: return L"Cuentas";
        case Page::Input: return L"Entrada";
        case Page::System: return L"Sistema";
        case Page::Install: return L"Instalación";
        case Page::Settings: return L"Ajustes";
    }
    return L"";
}

const wchar_t* PageSubtitle(Page p) {
    switch (p) {
        case Page::Home: return L"Puestos de streaming y estado del backend";
        case Page::Accounts: return L"Cuentas de Windows que usan los asientos";
        case Page::Input: return L"Mandos, asignaciones y hooks de entrada";
        case Page::System: return L"Salud, pantallas, frecuencia y actualizaciones";
        case Page::Install: return L"Servicio de Windows y backend portable";
        case Page::Settings: return L"Conexión, tema y clave de la API";
    }
    return L"";
}

void FillColor(HDC dc, const RECT& rc, COLORREF color) {
    HBRUSH br = CreateSolidBrush(color);
    ::FillRect(dc, &rc, br);
    DeleteObject(br);
}

void FillRound(HDC dc, const RECT& rc, int radius, COLORREF color) {
    HRGN rgn = CreateRoundRectRgn(rc.left, rc.top, rc.right + 1, rc.bottom + 1, radius, radius);
    HBRUSH br = CreateSolidBrush(color);
    FillRgn(dc, rgn, br);
    DeleteObject(br);
    DeleteObject(rgn);
}

void StrokeRound(HDC dc, const RECT& rc, int radius, COLORREF color, int width = 1) {
    HPEN pen = CreatePen(PS_SOLID, width, color);
    HGDIOBJ oldPen = SelectObject(dc, pen);
    HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
    RoundRect(dc, rc.left, rc.top, rc.right, rc.bottom, radius, radius);
    SelectObject(dc, oldBrush);
    SelectObject(dc, oldPen);
    DeleteObject(pen);
}

int TextWidth(HDC dc, HFONT font, const std::wstring& text) {
    HGDIOBJ old = SelectObject(dc, font);
    SIZE sz{};
    GetTextExtentPoint32W(dc, text.c_str(), static_cast<int>(text.size()), &sz);
    SelectObject(dc, old);
    return sz.cx;
}

COLORREF SeatStatusColor(const Theme& t, const std::string& status) {
    std::string s = status;
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(tolower(c)); });
    if (s.find("ready") != std::string::npos || s.find("streaming") != std::string::npos) return t.success;
    if (s.find("error") != std::string::npos) return t.danger;
    if (s.find("idle") != std::string::npos) return t.textMuted;
    return t.warning;
}

std::wstring UpdatesSummary(const std::string& json) {
    if (json.empty()) return L"Sin datos.";
    std::string status = api::JsonGetString(json, "status");
    std::wstring out = status.empty() ? L"Consulta realizada." : util::toWide(status);
    if (api::JsonGetBool(json, "announce", false)) out += L" · Hay una actualización disponible";
    return out;
}

std::vector<std::wstring> SplitLines(const std::wstring& text, size_t maxLines) {
    std::vector<std::wstring> out;
    size_t start = 0;
    while (start <= text.size() && out.size() < maxLines) {
        size_t nl = text.find(L'\n', start);
        std::wstring line = text.substr(start, nl == std::wstring::npos ? std::wstring::npos : nl - start);
        if (!line.empty() && line.back() == L'\r') line.pop_back();
        out.push_back(line);
        if (nl == std::wstring::npos) break;
        start = nl + 1;
    }
    return out;
}

} // namespace

App::App(HINSTANCE hInst) : hInst_(hInst) {}

App::~App() {
    if (editBrush_) DeleteObject(editBrush_);
    HFONT fonts[] = {fontBody_, fontBold_, fontTitle_, fontSmall_, fontIcon_, fontMono_};
    for (HFONT f : fonts) {
        if (f) DeleteObject(f);
    }
}

int App::Scale(int px) const {
    return MulDiv(px, dpi_, 96);
}

int App::Run() {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &App::WndProc;
    wc.hInstance = hInst_;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wc.lpszClassName = kWindowClass;
    wc.style = CS_HREDRAW | CS_VREDRAW;
    RegisterClassExW(&wc);

    hwnd_ = CreateWindowExW(0, kWindowClass, kAppTitle, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                           CW_USEDEFAULT, CW_USEDEFAULT, 1180, 760,
                           nullptr, nullptr, hInst_, this);
    if (!hwnd_) return 1;

    ShowWindow(hwnd_, SW_SHOW);
    UpdateWindow(hwnd_);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return static_cast<int>(msg.wParam);
}

LRESULT CALLBACK App::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    App* self = reinterpret_cast<App*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<App*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (self) return self->HandleMessage(hwnd, msg, wParam, lParam);
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT App::HandleMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE:
            hwnd_ = hwnd;
            InitUi();
            return 0;
        case WM_SIZE:
            if (wParam != SIZE_MINIMIZED) {
                Layout();
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_DPICHANGED: {
            dpi_ = HIWORD(wParam);
            HFONT fonts[] = {fontBody_, fontBold_, fontTitle_, fontSmall_, fontIcon_, fontMono_};
            for (HFONT f : fonts) {
                if (f) DeleteObject(f);
            }
            fontBody_ = fontBold_ = fontTitle_ = fontSmall_ = fontIcon_ = fontMono_ = nullptr;
            CreateFonts();
            Layout();
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        case WM_GETMINMAXINFO: {
            auto* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
            mmi->ptMinTrackSize.x = Scale(1000);
            mmi->ptMinTrackSize.y = Scale(660);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(hwnd, &ps);
            Paint(dc);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_MOUSEMOVE:
            OnMouseMove(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
            return 0;
        case WM_LBUTTONDOWN:
            OnClick(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
            return 0;
        case WM_MOUSEWHEEL:
            OnMouseWheel(GET_WHEEL_DELTA_WPARAM(wParam));
            return 0;
        case WM_MOUSELEAVE:
            trackingMouse_ = false;
            if (hoverId_ != -1) {
                hoverId_ = -1;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_SETCURSOR:
            if (LOWORD(lParam) == HTCLIENT && hoverId_ >= 0) {
                SetCursor(LoadCursorW(nullptr, IDC_HAND));
                return TRUE;
            }
            break;
        case WM_KEYDOWN:
            if (wParam == VK_F5) {
                RefreshPage(true);
                return 0;
            }
            break;
        case WM_TIMER:
            if (wParam == kTimerId) {
                OnTimer();
                return 0;
            }
            break;
        case WM_CTLCOLOREDIT: {
            HDC dc = reinterpret_cast<HDC>(wParam);
            SetTextColor(dc, theme_.text);
            SetBkColor(dc, theme_.inputBg);
            if (!editBrush_) editBrush_ = CreateSolidBrush(theme_.inputBg);
            return reinterpret_cast<LRESULT>(editBrush_);
        }
        case WM_APP_ASYNC: {
            std::unique_ptr<AsyncResult> r(reinterpret_cast<AsyncResult*>(lParam));
            if (r) OnAsync(*r);
            return 0;
        }
        case WM_CLOSE:
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            shuttingDown_ = true;
            KillTimer(hwnd, kTimerId);
            PostQuitMessage(0);
            return 0;
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void App::InitUi() {
    dpi_ = GetDpiForWindow(hwnd_);
    std::wstring err;
    LoadConfig(config_, err);
    if (!err.empty()) Log(err, true);

    ThemeMode mode = ThemeMode::System;
    if (config_.themeMode == L"light") mode = ThemeMode::Light;
    else if (config_.themeMode == L"dark") mode = ThemeMode::Dark;
    theme_ = ResolveTheme(mode);
    ApplyMica(hwnd_, theme_.dark);

    CreateFonts();
    CreateEdits();
    Layout();
    SetStatus(L"Iniciando…");
    StartupSequence();
    SetTimer(hwnd_, kTimerId, 15000, nullptr);
}

void App::CreateFonts() {
    auto make = [&](const wchar_t* face, int px, int weight) -> HFONT {
        return CreateFontW(-Scale(px), 0, 0, 0, weight, FALSE, FALSE, FALSE,
                           DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                           CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, face);
    };
    fontBody_ = make(L"Segoe UI", 14, FW_NORMAL);
    fontBold_ = make(L"Segoe UI", 14, FW_SEMIBOLD);
    fontTitle_ = make(L"Segoe UI", 22, FW_SEMIBOLD);
    fontSmall_ = make(L"Segoe UI", 12, FW_NORMAL);
    fontIcon_ = make(L"Segoe MDL2 Assets", 16, FW_NORMAL);
    fontMono_ = make(L"Consolas", 12, FW_NORMAL);
}

void App::CreateEdits() {
    auto make = [&](const wchar_t* text, DWORD style) -> HWND {
        HWND h = CreateWindowExW(0, L"EDIT", text, WS_CHILD | ES_AUTOHSCROLL | style,
                                0, 0, 10, 10, hwnd_, nullptr, hInst_, nullptr);
        SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(fontBody_), TRUE);
        SendMessageW(h, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN,
                     MAKELPARAM(Scale(8), Scale(8)));
        ShowWindow(h, SW_HIDE);
        return h;
    };
    hEditBaseUrl_ = make(config_.baseUrl.c_str(), 0);
    hEditApiKey_ = make(config_.apiKey.c_str(), ES_PASSWORD);
    hEditAccountName_ = make(L"", 0);
    hEditAccountPass_ = make(L"", ES_PASSWORD);
}

void App::Layout() {
    RECT client{};
    GetClientRect(hwnd_, &client);
    rcContent_ = RECT{kSidebar, kHeader, client.right, client.bottom - kStatus};

    bool banner = !backend_.healthReachable && page_ != Page::Install && page_ != Page::Settings;
    int bannerH = banner ? Scale(70) : 0;

    int editX = rcContent_.left + kPad + Scale(24);
    int editW = std::max(Scale(120),
                         static_cast<int>(rcContent_.right - rcContent_.left) - Scale(2 * kPad) - Scale(48));
    int baseY = rcContent_.top - scrollY_ + kPad + bannerH;

    auto place = [&](HWND h, int y) {
        MoveWindow(h, editX, baseY + Scale(y), editW, Scale(30), TRUE);
        ShowWindow(h, SW_SHOW);
    };
    auto hide = [](HWND h) { ShowWindow(h, SW_HIDE); };

    if (page_ == Page::Settings) {
        place(hEditBaseUrl_, 66);
        place(hEditApiKey_, 134);
        hide(hEditAccountName_);
        hide(hEditAccountPass_);
    } else if (page_ == Page::Accounts) {
        place(hEditAccountName_, 66);
        place(hEditAccountPass_, 134);
        hide(hEditBaseUrl_);
        hide(hEditApiKey_);
    } else {
        hide(hEditBaseUrl_);
        hide(hEditApiKey_);
        hide(hEditAccountName_);
        hide(hEditAccountPass_);
    }

    int visible = rcContent_.bottom - rcContent_.top - 2 * kPad - bannerH;
    int maxScroll = std::max(0, contentHeight_ - visible);
    if (scrollY_ > maxScroll) scrollY_ = maxScroll;
    if (scrollY_ < 0) scrollY_ = 0;
}

void App::Paint(HDC target) {
    RECT client{};
    GetClientRect(hwnd_, &client);

    HDC dc = CreateCompatibleDC(target);
    HBITMAP bmp = CreateCompatibleBitmap(target, client.right, client.bottom);
    HGDIOBJ old = SelectObject(dc, bmp);

    buttons_.clear();

    FillColor(dc, client, theme_.bg);
    DrawSidebar(dc, client);
    DrawHeader(dc, client);
    DrawPage(dc, client);
    DrawStatusBar(dc, client);

    BitBlt(target, 0, 0, client.right, client.bottom, dc, 0, 0, SRCCOPY);

    SelectObject(dc, old);
    DeleteObject(bmp);
    DeleteDC(dc);
}

void App::DrawSidebar(HDC dc, const RECT& client) {
    RECT rc{0, 0, Scale(kSidebar), client.bottom};
    FillColor(dc, rc, theme_.bgSidebar);
    RECT sep{rc.right - 1, 0, rc.right, client.bottom};
    FillColor(dc, sep, theme_.border);

    RECT logo{Scale(20), Scale(22), Scale(52), Scale(54)};
    FillRound(dc, logo, Scale(8), theme_.accent);
    Text(dc, fontBold_, theme_.accentText, L"M", logo, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    Text(dc, fontTitle_, theme_.text, L"MultiSeat",
         RECT{Scale(62), Scale(22), rc.right - Scale(12), Scale(54)},
         DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

    int y = Scale(92);
    for (int i = 0; i < kNavCount; ++i) {
        const NavDef& nav = kNav[i];
        RECT item{Scale(12), y, rc.right - Scale(12), y + Scale(42)};
        bool selected = page_ == nav.page;
        int id = ACT_NAV_BASE + i;
        bool hover = hoverId_ == id;
        if (selected || hover) {
            COLORREF bg = selected
                              ? Mix(theme_.bgSidebar, theme_.accent, theme_.dark ? 30 : 18)
                              : Mix(theme_.bgSidebar, theme_.text, theme_.dark ? 14 : 8);
            FillRound(dc, item, Scale(8), bg);
        }
        if (selected) {
            RECT bar{Scale(4), y + Scale(10), Scale(7), y + Scale(32)};
            FillRound(dc, bar, Scale(2), theme_.accent);
        }
        Text(dc, fontIcon_, selected ? theme_.accent : theme_.textMuted, nav.icon,
             RECT{Scale(28), y, Scale(52), y + Scale(42)},
             DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        Text(dc, selected ? fontBold_ : fontBody_,
             selected ? theme_.text : theme_.textMuted, nav.label,
             RECT{Scale(56), y, rc.right - Scale(16), y + Scale(42)},
             DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        AddButton(item, id, nav.label);
        y += Scale(46);
    }

    int bottomY = client.bottom - Scale(64);
    RECT bottomSep{Scale(12), bottomY, rc.right - Scale(12), bottomY + 1};
    FillColor(dc, bottomSep, theme_.border);
    Text(dc, fontSmall_, theme_.textMuted, L"MultiSeat Desktop",
         RECT{Scale(20), bottomY + Scale(8), rc.right - Scale(12), bottomY + Scale(28)},
         DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    Text(dc, fontSmall_, theme_.textMuted, backend::IsElevated() ? L"Administrador" : L"Modo usuario",
         RECT{Scale(20), bottomY + Scale(28), rc.right - Scale(12), bottomY + Scale(48)},
         DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
}

void App::DrawHeader(HDC dc, const RECT& client) {
    RECT rc{Scale(kSidebar), 0, client.right, Scale(kHeader)};
    FillColor(dc, rc, theme_.bg);
    RECT sep{Scale(kSidebar), Scale(kHeader) - 1, client.right, Scale(kHeader)};
    FillColor(dc, sep, theme_.border);

    Text(dc, fontTitle_, theme_.text, PageTitle(page_),
         RECT{rc.left + Scale(kPad), Scale(12), rc.right - Scale(320), Scale(46)},
         DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    Text(dc, fontSmall_, theme_.textMuted, PageSubtitle(page_),
         RECT{rc.left + Scale(kPad), Scale(46), rc.right - Scale(320), Scale(70)},
         DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);

    std::wstring state = backend_.healthReachable ? L"Backend conectado" : L"Backend sin conexión";
    int pw = TextWidth(dc, fontSmall_, state) + Scale(26);
    Pill(dc, rc.right - Scale(kPad) - pw, Scale(30), state,
         backend_.healthReachable ? theme_.success : theme_.danger);
}

void App::DrawStatusBar(HDC dc, const RECT& client) {
    RECT rc{0, client.bottom - Scale(kStatus), client.right, client.bottom};
    FillColor(dc, rc, theme_.bgSidebar);
    RECT sep{0, rc.top, client.right, rc.top + 1};
    FillColor(dc, sep, theme_.border);

    std::wstring left = backend_.healthReachable
                            ? L"Backend conectado"
                            : (backend_.serviceInstalled ? L"Servicio detenido" : L"Backend sin conexión");
    RECT dot{Scale(14), rc.top + Scale(12), Scale(22), rc.top + Scale(20)};
    FillRound(dc, dot, Scale(4), backend_.healthReachable ? theme_.success : theme_.danger);
    Text(dc, fontSmall_, theme_.textMuted, left,
         RECT{Scale(28), rc.top, Scale(360), rc.bottom},
         DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);

    if (!lastError_.empty()) {
        Text(dc, fontSmall_, theme_.danger, lastError_,
             RECT{Scale(360), rc.top, rc.right - Scale(360), rc.bottom},
             DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    }

    std::wstring right = pendingWork_.load() > 0 ? L"Trabajando…" : statusLine_;
    Text(dc, fontSmall_, theme_.textMuted, right,
         RECT{rc.right - Scale(340), rc.top, rc.right - Scale(14), rc.bottom},
         DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
}

void App::DrawPage(HDC dc, const RECT& client) {
    RECT content{Scale(kSidebar), Scale(kHeader), client.right, client.bottom - Scale(kStatus)};
    bool showBanner = !backend_.healthReachable && page_ != Page::Install && page_ != Page::Settings;
    int bannerH = 0;
    if (showBanner) {
        bannerH = Scale(70);
        RECT b{content.left + Scale(kPad), content.top + Scale(14),
               content.right - Scale(kPad), content.top + Scale(58)};
        FillRound(dc, b, Scale(8), Mix(theme_.bg, theme_.warning, theme_.dark ? 22 : 14));
        StrokeRound(dc, b, Scale(8), Mix(theme_.bg, theme_.warning, 40));
        Text(dc, fontBody_, theme_.text,
             L"Sin conexión con el backend. Puedes instalarlo o arrancarlo desde Instalación.",
             RECT{b.left + Scale(16), b.top, b.right - Scale(180), b.bottom},
             DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
        std::wstring label = L"Ir a Instalación";
        int bw = TextWidth(dc, fontBold_, label) + Scale(24);
        RECT br{b.right - bw - Scale(12), b.top + Scale(7), b.right - Scale(12), b.bottom - Scale(7)};
        AddButton(br, ACT_NAV_BASE + 4, label);
        DrawButton(dc, buttons_.back(), hoverId_ == ACT_NAV_BASE + 4);
    }

    int saved = SaveDC(dc);
    IntersectClipRect(dc, content.left, content.top, content.right, content.bottom);
    drawOrigin_ = POINT{content.left + Scale(kPad), content.top - scrollY_ + Scale(kPad) + bannerH};
    SetViewportOrgEx(dc, drawOrigin_.x, drawOrigin_.y, nullptr);
    int width = content.right - content.left - Scale(2 * kPad);
    drawingContent_ = true;

    switch (page_) {
        case Page::Home: DrawHome(dc, width); break;
        case Page::Accounts: DrawAccounts(dc, width); break;
        case Page::Input: DrawInput(dc, width); break;
        case Page::System: DrawSystem(dc, width); break;
        case Page::Install: DrawInstall(dc, width); break;
        case Page::Settings: DrawSettings(dc, width); break;
    }

    drawingContent_ = false;
    RestoreDC(dc, saved);
}

void App::Card(HDC dc, const RECT& rc) {
    FillRound(dc, rc, Scale(10), theme_.bgCard);
    StrokeRound(dc, rc, Scale(10), theme_.border);
}

void App::Text(HDC dc, HFONT font, COLORREF color, const std::wstring& text, RECT rc, UINT flags) {
    HGDIOBJ old = SelectObject(dc, font);
    SetTextColor(dc, color);
    SetBkMode(dc, TRANSPARENT);
    DrawTextW(dc, text.c_str(), static_cast<int>(text.size()), &rc, flags);
    SelectObject(dc, old);
}

void App::Pill(HDC dc, int x, int y, const std::wstring& text, COLORREF color) {
    int tw = TextWidth(dc, fontSmall_, text);
    int h = Scale(24);
    RECT rc{x, y, x + tw + Scale(26), y + h};
    FillRound(dc, rc, h / 2, Mix(theme_.bgCard, color, theme_.dark ? 34 : 20));
    RECT dot{x + Scale(10), y + h / 2 - Scale(3), x + Scale(16), y + h / 2 + Scale(3)};
    FillRound(dc, dot, Scale(3), color);
    RECT tr{x + Scale(20), y, rc.right - Scale(6), y + h};
    Text(dc, fontSmall_, color, text, tr,
         DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
}

void App::AddButton(const RECT& rc, int id, const std::wstring& text, bool primary, bool danger,
                    bool enabled) {
    buttons_.push_back(Button{rc, id, text, primary, danger, enabled, drawingContent_});
}

void App::DrawButton(HDC dc, const Button& b, bool hover) {
    COLORREF bg = theme_.bgCardAlt;
    COLORREF fg = b.danger ? theme_.danger : theme_.text;
    if (!b.enabled) {
        bg = theme_.bgCardAlt;
        fg = theme_.textMuted;
    } else if (b.primary) {
        bg = hover ? Mix(theme_.accent, RGB(255, 255, 255), theme_.dark ? 40 : 26) : theme_.accent;
        fg = theme_.accentText;
    } else {
        bg = hover ? Mix(theme_.bgCardAlt, theme_.text, theme_.dark ? 22 : 12) : theme_.bgCardAlt;
    }
    FillRound(dc, b.rc, Scale(7), bg);
    if (!b.primary) {
        StrokeRound(dc, b.rc, Scale(7), b.danger ? theme_.danger : theme_.border);
    }
    RECT tr = b.rc;
    Text(dc, fontBold_, fg, b.text, tr,
         DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
}

int App::ButtonAt(int x, int y) const {
    POINT pt{x, y};
    for (auto it = buttons_.rbegin(); it != buttons_.rend(); ++it) {
        POINT test = pt;
        if (it->content) {
            test.x -= drawOrigin_.x;
            test.y -= drawOrigin_.y;
        }
        if (PtInRect(&it->rc, test)) return it->enabled ? it->id : -1;
    }
    return -1;
}

void App::OnClick(int x, int y) {
    int id = ButtonAt(x, y);
    if (id < 0) return;

    if (id >= ACT_NAV_BASE && id < ACT_NAV_BASE + kNavCount) {
        int idx = id - ACT_NAV_BASE;
        page_ = kNav[idx].page;
        scrollY_ = 0;
        Layout();
        RefreshPage(false);
        InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }
    if (id >= ACT_SEAT_BASE && id < ACT_ACCOUNT_BASE) {
        int a = id - ACT_SEAT_BASE;
        SeatAction(static_cast<size_t>(a / 10), a % 10);
        return;
    }
    if (id >= ACT_ACCOUNT_BASE && id < ACT_RR_BASE) {
        int a = id - ACT_ACCOUNT_BASE;
        if (a % 10 == 0) DeleteAccount(static_cast<size_t>(a / 10));
        return;
    }
    if (id >= ACT_RR_BASE && id < ACT_RR_BASE + 32) {
        int idx = id - ACT_RR_BASE;
        if (idx < static_cast<int>(refreshIntervals_.size())) SetRefreshRate(refreshIntervals_[idx]);
        return;
    }

    switch (id) {
        case ACT_REFRESH: RefreshPage(true); break;
        case ACT_OPEN_DASH: OpenDashboard(); break;
        case ACT_START_SERVICE: StartServiceAction(); break;
        case ACT_STOP_SERVICE: StopServiceAction(); break;
        case ACT_INSTALL_SERVICE: InstallServiceAction(false, false); break;
        case ACT_UNINSTALL_SERVICE: InstallServiceAction(true, false); break;
        case ACT_INSTALL_PREREQS: InstallServiceAction(false, true); break;
        case ACT_START_PORTABLE: StartPortableAction(); break;
        case ACT_STOP_PORTABLE: StopPortableAction(); break;
        case ACT_SAVE_SETTINGS: SaveSettings(); break;
        case ACT_TEST_CONN: TestConnection(); break;
        case ACT_CREATE_ACCOUNT: CreateAccount(false); break;
        case ACT_LINK_ACCOUNT: CreateAccount(true); break;
        case ACT_THEME_SYSTEM: SetThemeMode(L"system"); break;
        case ACT_THEME_LIGHT: SetThemeMode(L"light"); break;
        case ACT_THEME_DARK: SetThemeMode(L"dark"); break;
        case ACT_AUTH_TOGGLE: ToggleAuth(); break;
        case ACT_UPD_CHECK: CheckUpdates(); break;
        case ACT_AUTO_ASSIGN: AutoAssign(); break;
        case ACT_OPEN_REPO: OpenRepoFolder(); break;
        default: break;
    }
}

void App::OnMouseMove(int x, int y) {
    if (!trackingMouse_) {
        TRACKMOUSEEVENT tme{sizeof(TRACKMOUSEEVENT), TME_LEAVE, hwnd_, 0};
        TrackMouseEvent(&tme);
        trackingMouse_ = true;
    }
    int id = ButtonAt(x, y);
    if (id != hoverId_) {
        hoverId_ = id;
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void App::OnMouseWheel(int delta) {
    int step = Scale(56);
    scrollY_ -= (delta / WHEEL_DELTA) * step;
    int visible = rcContent_.bottom - rcContent_.top - Scale(2 * kPad);
    int maxScroll = std::max(0, contentHeight_ - visible);
    if (scrollY_ < 0) scrollY_ = 0;
    if (scrollY_ > maxScroll) scrollY_ = maxScroll;
    Layout();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void App::Log(const std::wstring& text, bool error) {
    if (text.empty()) return;
    logs_.push_back(LogLine{text, error});
    if (logs_.size() > 300) logs_.erase(logs_.begin(), logs_.begin() + 100);
}

void App::SetStatus(const std::wstring& text) {
    statusLine_ = text;
}

ApiConfig App::ApiCfg() const {
    ApiConfig cfg;
    cfg.baseUrl = config_.baseUrl;
    cfg.apiKey = config_.apiKey;
    cfg.timeoutMs = 5000;
    return cfg;
}

std::wstring App::RepoRoot() const {
    return backend::FindRepoRoot();
}

void App::RunAsync(const std::wstring& title, std::function<AsyncResult()> fn) {
    HWND hwnd = hwnd_;
    pendingWork_.fetch_add(1);
    std::thread([hwnd, title, fn = std::move(fn)]() mutable {
        AsyncResult r;
        try {
            r = fn();
        } catch (...) {
            r.ok = false;
            r.message = L"Error inesperado en segundo plano.";
        }
        r.title = title.empty() ? r.title : title;
        auto* heap = new AsyncResult(std::move(r));
        if (!PostMessageW(hwnd, WM_APP_ASYNC, 0, reinterpret_cast<LPARAM>(heap))) {
            delete heap;
        }
    }).detach();
}

void App::OnAsync(const AsyncResult& r) {
    pendingWork_.fetch_sub(1);
    if (!r.message.empty()) SetStatus(r.message);
    if (!r.ok && !r.message.empty()) {
        lastError_ = r.message;
        Log(r.message, true);
    }

    switch (r.kind) {
        case AsyncResult::Kind::Startup:
            backend_ = r.probe;
            if (r.ok) {
                SetStatus(L"Backend conectado.");
                RefreshPage(true);
            } else {
                page_ = Page::Install;
                Layout();
                SetStatus(L"Backend no disponible. Revisa Instalación.");
            }
            break;
        case AsyncResult::Kind::Health:
            backend_ = r.probe;
            break;
        case AsyncResult::Kind::Seats:
            if (r.ok) seats_ = r.seats;
            break;
        case AsyncResult::Kind::Accounts:
            if (r.ok) accounts_ = r.accounts;
            break;
        case AsyncResult::Kind::Input:
            if (r.ok) {
                controllers_ = r.controllers;
                inputMode_ = r.payload;
                hooksText_ = r.payload2;
            }
            break;
        case AsyncResult::Kind::System:
            if (r.ok) {
                system_ = r.system;
                systemPayload_ = r.payload;
                refreshIntervals_.clear();
                for (const auto& s : api::JsonGetStringArray(r.payload2, "allowedIntervalsMs")) {
                    try {
                        refreshIntervals_.push_back(std::stoi(s));
                    } catch (...) {
                    }
                }
                refreshCurrentMs_ = api::JsonGetInt(
                    r.payload2, "intervalMs",
                    api::JsonGetInt(r.payload2, "currentIntervalMs", 0));
                authEnabled_ = api::JsonGetBool(r.payload3, "enabled", false);
                updatesSummary_ = UpdatesSummary(r.payload4);
            }
            break;
        case AsyncResult::Kind::Updates:
            if (!r.payload.empty()) updatesSummary_ = UpdatesSummary(r.payload);
            else if (!r.message.empty()) updatesSummary_ = r.message;
            break;
        case AsyncResult::Kind::Install: {
            std::wstring out = util::toWide(r.payload);
            for (const auto& line : SplitLines(out, 400)) {
                if (!line.empty()) Log(line);
            }
            if (r.probe.serviceInstalled || r.probe.healthReachable) backend_ = r.probe;
            if (r.ok) RefreshPage(true);
            break;
        }
        case AsyncResult::Kind::Action:
            if (r.probe.serviceInstalled || r.probe.healthReachable ||
                !r.probe.serviceStateText.empty()) {
                backend_ = r.probe;
            }
            if (r.ok) RefreshPage(true);
            break;
    }
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void App::OnTimer() {
    if (pendingWork_.load() > 0) return;
    ApiConfig cfg = ApiCfg();
    RunAsync(L"", [cfg]() {
        AsyncResult r;
        r.kind = AsyncResult::Kind::Health;
        r.probe = backend::Probe(cfg);
        r.ok = r.probe.healthReachable;
        return r;
    });
}

void App::RefreshPage(bool all) {
    if (all || page_ == Page::Home) RefreshSeats();
    switch (page_) {
        case Page::Accounts: RefreshAccounts(); break;
        case Page::Input: RefreshInput(); break;
        case Page::System: RefreshSystem(); break;
        default: break;
    }
    if (all) {
        RefreshAccounts();
        RefreshInput();
        RefreshSystem();
    }
}

void App::RefreshSeats() {
    ApiConfig cfg = ApiCfg();
    RunAsync(L"Cargando asientos", [cfg]() {
        AsyncResult r;
        r.kind = AsyncResult::Kind::Seats;
        auto res = api::Get(cfg, L"/api/seats");
        r.ok = res.ok;
        r.status = res.status;
        r.message = res.ok ? L"" : (res.error.empty() ? api::StatusText(res.status) : res.error);
        if (res.ok) r.seats = api::ParseSeats(res.body);
        return r;
    });
}

void App::RefreshAccounts() {
    ApiConfig cfg = ApiCfg();
    RunAsync(L"Cargando cuentas", [cfg]() {
        AsyncResult r;
        r.kind = AsyncResult::Kind::Accounts;
        auto res = api::Get(cfg, L"/api/accounts");
        r.ok = res.ok;
        r.status = res.status;
        r.message = res.ok ? L"" : (res.error.empty() ? api::StatusText(res.status) : res.error);
        if (res.ok) r.accounts = api::ParseAccounts(res.body);
        return r;
    });
}

void App::RefreshInput() {
    ApiConfig cfg = ApiCfg();
    RunAsync(L"Cargando entrada", [cfg]() {
        AsyncResult r;
        r.kind = AsyncResult::Kind::Input;
        auto controllers = api::Get(cfg, L"/api/input/controllers");
        auto mode = api::Get(cfg, L"/api/input/mode");
        auto hooks = api::Get(cfg, L"/api/input/hooks/status");
        r.ok = controllers.ok;
        r.status = controllers.status;
        r.message = controllers.ok ? L"" : (controllers.error.empty() ? api::StatusText(controllers.status) : controllers.error);
        if (controllers.ok) r.controllers = api::ParseControllers(controllers.body);
        if (mode.ok) r.payload = mode.body;
        if (hooks.ok) r.payload2 = hooks.body;
        return r;
    });
}

void App::RefreshSystem() {
    ApiConfig cfg = ApiCfg();
    RunAsync(L"Cargando sistema", [cfg]() {
        AsyncResult r;
        r.kind = AsyncResult::Kind::System;
        auto health = api::Get(cfg, L"/api/system/health", 4000);
        auto displays = api::Get(cfg, L"/api/system/displays");
        auto rr = api::Get(cfg, L"/api/system/refresh-rate");
        auto auth = api::Get(cfg, L"/api/system/auth");
        auto upd = api::Get(cfg, L"/api/system/updates");
        r.ok = health.ok;
        r.status = health.status;
        r.message = health.ok ? L"" : (health.error.empty() ? api::StatusText(health.status) : health.error);
        if (health.ok) r.system = api::ParseSystemStatus(health.body);
        if (displays.ok) r.payload = displays.body;
        if (rr.ok) r.payload2 = rr.body;
        if (auth.ok) r.payload3 = auth.body;
        if (upd.ok) r.payload4 = upd.body;
        return r;
    });
}

void App::StartupSequence() {
    ApiConfig cfg = ApiCfg();
    RunAsync(L"Comprobando el sistema", [cfg]() {
        AsyncResult r;
        r.kind = AsyncResult::Kind::Startup;
        BackendProbe p = backend::Probe(cfg);
        std::wstring err;
        if (!p.healthReachable) {
            if (p.serviceInstalled) {
                SetThreadExecutionState(ES_CONTINUOUS);
                backend::StartService(err);
                backend::WaitHealthy(cfg, 25000, err);
            } else if (p.portableExePresent) {
                if (backend::StartPortable(p.portableExePath, err)) {
                    backend::WaitHealthy(cfg, 25000, err);
                }
            } else {
                err = L"Instala el servicio o usa el modo portable desde la sección Instalación.";
            }
        }
        p = backend::Probe(cfg);
        r.probe = p;
        r.ok = p.healthReachable;
        r.message = p.healthReachable ? L"Backend conectado." : err;
        return r;
    });
}

void App::StartServiceAction() {
    ApiConfig cfg = ApiCfg();
    RunAsync(L"Iniciando servicio", [cfg]() {
        AsyncResult r;
        r.kind = AsyncResult::Kind::Action;
        std::wstring err;
        bool ok = backend::StartService(err);
        if (ok) ok = backend::WaitHealthy(cfg, 30000, err);
        r.ok = ok;
        r.message = ok ? L"Servicio iniciado y backend disponible."
                       : (err.empty() ? L"No se pudo iniciar el servicio." : err);
        r.probe = backend::Probe(cfg);
        return r;
    });
}

void App::StopServiceAction() {
    ApiConfig cfg = ApiCfg();
    RunAsync(L"Deteniendo servicio", [cfg]() {
        AsyncResult r;
        r.kind = AsyncResult::Kind::Action;
        std::wstring err;
        bool ok = backend::StopService(err);
        r.ok = ok;
        r.message = ok ? L"Servicio detenido." : (err.empty() ? L"No se pudo detener el servicio." : err);
        r.probe = backend::Probe(cfg);
        return r;
    });
}

void App::InstallServiceAction(bool uninstall, bool prereqs) {
    std::wstring repo = RepoRoot();
    if (repo.empty()) {
        SetStatus(L"No se encontró el repositorio de MultiSeat.");
        Log(L"No se encontró el repositorio de MultiSeat para ejecutar los scripts.", true);
        return;
    }
    std::wstring rel = prereqs ? L"prerequisites\\install-prerequisites.ps1"
                              : L"scripts\\install-service.ps1";
    std::vector<std::wstring> args;
    if (uninstall) args.push_back(L"-Uninstall");
    RunAsync(uninstall ? L"Desinstalando" : (prereqs ? L"Instalando prerrequisitos" : L"Instalando servicio"),
             [repo, rel, args]() {
                 AsyncResult r;
                 r.kind = AsyncResult::Kind::Install;
                 std::string output;
                 std::wstring err;
                 bool ok = backend::RunInstallerScript(repo, rel, args, true, output, err);
                 r.ok = ok;
                 r.message = ok ? L"Operación completada." : err;
                 r.payload = output;
                 return r;
             });
}

void App::StartPortableAction() {
    ApiConfig cfg = ApiCfg();
    std::wstring exe = backend_.portableExePath;
    if (exe.empty()) {
        SetStatus(L"No se encontró el backend portable.");
        return;
    }
    RunAsync(L"Arrancando backend portable", [cfg, exe]() {
        AsyncResult r;
        r.kind = AsyncResult::Kind::Action;
        std::wstring err;
        bool ok = backend::StartPortable(exe, err);
        if (ok) ok = backend::WaitHealthy(cfg, 30000, err);
        r.ok = ok;
        r.message = ok ? L"Backend portable en marcha."
                       : (err.empty() ? L"No se pudo arrancar el backend." : err);
        r.probe = backend::Probe(cfg);
        return r;
    });
}

void App::StopPortableAction() {
    ApiConfig cfg = ApiCfg();
    std::wstring exe = backend_.portableExePath;
    if (exe.empty()) {
        SetStatus(L"No se encontró el backend portable.");
        return;
    }
    RunAsync(L"Deteniendo backend portable", [cfg, exe]() {
        AsyncResult r;
        r.kind = AsyncResult::Kind::Action;
        std::wstring err;
        bool ok = backend::StopPortable(exe, err);
        r.ok = ok;
        r.message = ok ? L"Backend portable detenido."
                       : (err.empty() ? L"No se pudo detener." : err);
        r.probe = backend::Probe(cfg);
        return r;
    });
}

void App::OpenDashboard() {
    ShellExecuteW(nullptr, L"open", config_.baseUrl.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void App::OpenRepoFolder() {
    std::wstring repo = RepoRoot();
    if (repo.empty()) {
        SetStatus(L"No se encontró el repositorio.");
        return;
    }
    ShellExecuteW(nullptr, L"open", repo.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void App::SaveSettings() {
    wchar_t buf[2048]{};
    GetWindowTextW(hEditBaseUrl_, buf, 2048);
    config_.baseUrl = util::trim(buf);
    if (config_.baseUrl.empty()) config_.baseUrl = L"http://127.0.0.1:9550";
    while (!config_.baseUrl.empty() && config_.baseUrl.back() == L'/') config_.baseUrl.pop_back();
    GetWindowTextW(hEditApiKey_, buf, 2048);
    config_.apiKey = util::trim(buf);

    std::wstring err;
    if (!SaveConfig(config_, err)) {
        Log(err, true);
        SetStatus(err);
    } else {
        Log(L"Ajustes guardados. La API key queda cifrada con DPAPI.");
        SetStatus(L"Ajustes guardados.");
    }
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void App::TestConnection() {
    ApiConfig cfg = ApiCfg();
    RunAsync(L"Probando conexión", [cfg]() {
        AsyncResult r;
        r.kind = AsyncResult::Kind::Action;
        HealthStatus hs = api::CheckHealth(cfg, 3000);
        r.ok = hs.reachable;
        r.status = hs.status;
        if (hs.reachable) {
            r.message = hs.status > 0 ? L"Conexión correcta (HTTP " + std::to_wstring(hs.status) + L")"
                                     : L"Conexión correcta.";
        } else {
            r.message = hs.error.empty() ? L"No se pudo conectar." : hs.error;
        }
        return r;
    });
}

void App::CreateAccount(bool linkExisting) {
    wchar_t name[256]{};
    wchar_t pass[256]{};
    GetWindowTextW(hEditAccountName_, name, 256);
    GetWindowTextW(hEditAccountPass_, pass, 256);
    std::wstring user = util::trim(name);
    std::wstring pwd = util::trim(pass);
    if (user.empty()) {
        SetStatus(L"Escribe el nombre de usuario.");
        return;
    }
    if (pwd.empty()) {
        SetStatus(L"Escribe la contraseña.");
        return;
    }
    std::string body = "{\"username\":\"" + util::jsonEscape(util::toUtf8(user)) +
                       "\",\"password\":\"" + util::jsonEscape(util::toUtf8(pwd)) + "\"}";
    ApiConfig cfg = ApiCfg();
    RunAsync(linkExisting ? L"Vinculando cuenta" : L"Creando cuenta",
             [cfg, body, linkExisting]() {
                 AsyncResult r;
                 r.kind = AsyncResult::Kind::Action;
                 auto res = api::Post(cfg, linkExisting ? L"/api/accounts/link" : L"/api/accounts", body);
                 r.ok = res.ok;
                 r.status = res.status;
                 r.message = res.ok
                                 ? (linkExisting ? L"Cuenta vinculada." : L"Cuenta creada.")
                                 : (res.error.empty() ? api::StatusText(res.status) : res.error);
                 return r;
             });
    SetWindowTextW(hEditAccountPass_, L"");
}

void App::DeleteAccount(size_t index) {
    if (index >= accounts_.size()) return;
    std::string username = accounts_[index].username;
    ApiConfig cfg = ApiCfg();
    RunAsync(L"Eliminando cuenta", [cfg, username]() {
        AsyncResult r;
        r.kind = AsyncResult::Kind::Action;
        auto res = api::Del(cfg, L"/api/accounts/" + util::urlEncodePath(util::toWide(username)));
        r.ok = res.ok;
        r.status = res.status;
        r.message = res.ok ? L"Cuenta eliminada."
                           : (res.error.empty() ? api::StatusText(res.status) : res.error);
        return r;
    });
}

void App::SeatAction(size_t index, int op) {
    if (index >= seats_.size()) return;
    std::string id = seats_[index].id;
    std::wstring account = util::toWide(seats_[index].accountName);
    ApiConfig cfg = ApiCfg();
    std::wstring label = op == 0 ? L"Iniciando Apollo" : op == 1 ? L"Deteniendo Apollo" : L"Eliminando asiento";
    RunAsync(label, [cfg, id, op, account]() {
        AsyncResult r;
        r.kind = AsyncResult::Kind::Action;
        std::wstring path = L"/api/seats/" + util::toWide(id);
        ApiResult res;
        if (op == 0) res = api::Post(cfg, path + L"/apollo/start");
        else if (op == 1) res = api::Post(cfg, path + L"/apollo/stop");
        else res = api::Del(cfg, path);
        r.ok = res.ok;
        r.status = res.status;
        std::wstring base = res.ok
                                ? (op == 0 ? L"Apollo iniciado" : op == 1 ? L"Apollo detenido" : L"Asiento eliminado")
                                : (res.error.empty() ? api::StatusText(res.status) : res.error);
        if (!account.empty()) base += L" · " + account;
        r.message = base;
        return r;
    });
}

void App::AutoAssign() {
    ApiConfig cfg = ApiCfg();
    RunAsync(L"Asignando mandos", [cfg]() {
        AsyncResult r;
        r.kind = AsyncResult::Kind::Action;
        auto res = api::Post(cfg, L"/api/input/auto-assign");
        r.ok = res.ok;
        r.status = res.status;
        r.message = res.ok ? L"Mandos asignados."
                           : (res.error.empty() ? api::StatusText(res.status) : res.error);
        return r;
    });
}

void App::SetThemeMode(const std::wstring& mode) {
    config_.themeMode = mode;
    ThemeMode m = ThemeMode::System;
    if (mode == L"light") m = ThemeMode::Light;
    else if (mode == L"dark") m = ThemeMode::Dark;
    theme_ = ResolveTheme(m);
    if (editBrush_) {
        DeleteObject(editBrush_);
        editBrush_ = nullptr;
    }
    ApplyMica(hwnd_, theme_.dark);
    std::wstring err;
    SaveConfig(config_, err);
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void App::SetRefreshRate(int intervalMs) {
    ApiConfig cfg = ApiCfg();
    RunAsync(L"Cambiando frecuencia", [cfg, intervalMs]() {
        AsyncResult r;
        r.kind = AsyncResult::Kind::Action;
        auto res = api::Post(cfg, L"/api/system/refresh-rate",
                             "{\"intervalMs\":" + std::to_string(intervalMs) + "}");
        r.ok = res.ok;
        r.status = res.status;
        r.message = res.ok ? L"Frecuencia actualizada."
                           : (res.error.empty() ? api::StatusText(res.status) : res.error);
        return r;
    });
}

void App::ToggleAuth() {
    bool target = !authEnabled_;
    ApiConfig cfg = ApiCfg();
    RunAsync(target ? L"Activando autenticación" : L"Desactivando autenticación", [cfg, target]() {
        AsyncResult r;
        r.kind = AsyncResult::Kind::Action;
        auto res = api::Post(cfg, L"/api/system/auth",
                             std::string("{\"enabled\":") + (target ? "true" : "false") + "}");
        r.ok = res.ok;
        r.status = res.status;
        r.message = res.ok ? (target ? L"Autenticación activada." : L"Autenticación desactivada.")
                           : (res.error.empty() ? api::StatusText(res.status) : res.error);
        return r;
    });
}

void App::CheckUpdates() {
    ApiConfig cfg = ApiCfg();
    RunAsync(L"Buscando actualizaciones", [cfg]() {
        AsyncResult r;
        r.kind = AsyncResult::Kind::Updates;
        auto res = api::Post(cfg, L"/api/system/updates/check", "{}", 45000);
        r.ok = res.ok;
        r.status = res.status;
        r.message = res.ok ? L"Comprobación completada."
                           : (res.error.empty() ? api::StatusText(res.status) : res.error);
        if (res.ok) {
            auto upd = api::Get(cfg, L"/api/system/updates");
            r.payload = upd.ok ? upd.body : res.body;
        }
        return r;
    });
}

void App::DrawHome(HDC dc, int width) {
    int y = 0;

    auto btn = [&](int x, int yy, int id, const std::wstring& label, bool primary = false,
                   bool danger = false, bool enabled = true) -> int {
        int w = TextWidth(dc, fontBold_, label) + Scale(28);
        RECT r{x, yy, x + w, yy + Scale(34)};
        AddButton(r, id, label, primary, danger, enabled);
        DrawButton(dc, buttons_.back(), hoverId_ == id);
        return x + w;
    };

    // ---- Backend ----
    int cardH = Scale(196);
    Card(dc, RECT{0, y, width, y + cardH});
    Text(dc, fontBold_, theme_.text, L"Backend",
         RECT{Scale(20), y + Scale(14), width, y + Scale(40)},
         DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);

    std::wstring state = backend_.healthReachable
                             ? (backend_.healthStatus > 0
                                    ? L"Conectado · HTTP " + std::to_wstring(backend_.healthStatus)
                                    : L"Conectado")
                             : L"Sin conexión";
    Pill(dc, Scale(20), y + Scale(44), state, backend_.healthReachable ? theme_.success : theme_.danger);
    if (!backend_.healthReachable && !backend_.healthDetail.empty()) {
        int hx = Scale(20) + TextWidth(dc, fontSmall_, state) + Scale(40);
        Text(dc, fontSmall_, theme_.textMuted, backend_.healthDetail,
             RECT{hx, y + Scale(44), width - Scale(20), y + Scale(68)},
             DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
    }

    int ry = y + Scale(78);
    auto row = [&](const wchar_t* key, const std::wstring& value) {
        Text(dc, fontBody_, theme_.textMuted, key,
             RECT{Scale(20), ry, Scale(150), ry + Scale(22)},
             DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
        Text(dc, fontBody_, theme_.text, value,
             RECT{Scale(150), ry, width - Scale(20), ry + Scale(22)},
             DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
        ry += Scale(26);
    };
    row(L"Servicio", backend_.serviceInstalled
                         ? (backend_.serviceRunning ? std::wstring(L"En ejecución")
                                                    : L"Detenido · " + backend_.serviceStateText)
                         : std::wstring(L"No instalado"));
    row(L"Modo", backend_.portableExePresent
                     ? std::wstring(L"Portable")
                     : (backend_.serviceInstalled ? std::wstring(L"Instalado")
                                                  : std::wstring(L"No disponible")));
    row(L"Dirección", config_.baseUrl);

    int bx = Scale(20);
    int by = y + Scale(150);
    if (backend_.healthReachable) {
        bx = btn(bx, by, ACT_OPEN_DASH, L"Abrir dashboard", true) + Scale(8);
    } else if (backend_.serviceInstalled) {
        bx = btn(bx, by, ACT_START_SERVICE, L"Iniciar servicio", true) + Scale(8);
    } else if (backend_.portableExePresent) {
        bx = btn(bx, by, ACT_START_PORTABLE, L"Arrancar portable", true) + Scale(8);
    } else {
        bx = btn(bx, by, ACT_NAV_BASE + 4, L"Ir a Instalación", true) + Scale(8);
    }
    btn(bx, by, ACT_REFRESH, L"Actualizar");
    y += cardH + Scale(20);

    // ---- Seats ----
    int rowH = Scale(62);
    int rows = seats_.empty() ? Scale(40) : static_cast<int>(seats_.size()) * rowH;
    int seatsH = Scale(56) + rows + Scale(12);
    Card(dc, RECT{0, y, width, y + seatsH});
    Text(dc, fontBold_, theme_.text, L"Asientos",
         RECT{Scale(20), y + Scale(14), width, y + Scale(42)},
         DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    Pill(dc, Scale(20) + TextWidth(dc, fontBold_, L"Asientos") + Scale(10), y + Scale(16),
         std::to_wstring(seats_.size()), theme_.accent);

    int sy = y + Scale(48);
    if (seats_.empty()) {
        Text(dc, fontBody_, theme_.textMuted, L"No hay asientos creados. Crea uno desde el dashboard.",
             RECT{Scale(20), sy, width - Scale(20), sy + Scale(32)},
             DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    }
    for (size_t i = 0; i < seats_.size(); ++i) {
        const SeatInfo& s = seats_[i];
        RECT rowRc{Scale(14), sy, width - Scale(14), sy + rowH - Scale(8)};
        FillRound(dc, rowRc, Scale(8), theme_.bgCardAlt);

        std::wstring name = s.accountName.empty() ? util::toWide(s.id) : util::toWide(s.accountName);
        Text(dc, fontBold_, theme_.text, name,
             RECT{rowRc.left + Scale(14), rowRc.top + Scale(4), rowRc.right - Scale(360),
                  rowRc.top + Scale(30)},
             DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
        std::wstring sub = (s.status.empty() ? L"Sin estado" : util::toWide(s.status)) +
                           L" · " + std::to_wstring(s.width) + L"×" + std::to_wstring(s.height) +
                           L" · puerto " + std::to_wstring(s.portBase);
        Text(dc, fontSmall_, theme_.textMuted, sub,
             RECT{rowRc.left + Scale(14), rowRc.top + Scale(24), rowRc.right - Scale(360),
                  rowRc.top + Scale(46)},
             DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
        Pill(dc, rowRc.right - Scale(352), rowRc.top + Scale(10),
             s.status.empty() ? L"Sin estado" : util::toWide(s.status),
             SeatStatusColor(theme_, s.status));

        int rx = rowRc.right - Scale(10);
        auto rightBtn = [&](const std::wstring& label, int id, bool danger) {
            int w = TextWidth(dc, fontBold_, label) + Scale(24);
            RECT br{rx - w, rowRc.top + Scale(9), rx, rowRc.top + Scale(41)};
            AddButton(br, id, label, false, danger, true);
            DrawButton(dc, buttons_.back(), hoverId_ == id);
            rx -= w + Scale(6);
        };
        rightBtn(L"Eliminar", ACT_SEAT_BASE + static_cast<int>(i) * 10 + 2, true);
        rightBtn(L"Detener Apollo", ACT_SEAT_BASE + static_cast<int>(i) * 10 + 1, false);
        rightBtn(L"Iniciar Apollo", ACT_SEAT_BASE + static_cast<int>(i) * 10, false);

        sy += rowH;
    }
    y += seatsH;
    contentHeight_ = y + Scale(kPad);
}

void App::DrawAccounts(HDC dc, int width) {
    int y = 0;

    auto btn = [&](int x, int yy, int id, const std::wstring& label, bool primary = false,
                   bool danger = false, bool enabled = true) -> int {
        int w = TextWidth(dc, fontBold_, label) + Scale(28);
        RECT r{x, yy, x + w, yy + Scale(34)};
        AddButton(r, id, label, primary, danger, enabled);
        DrawButton(dc, buttons_.back(), hoverId_ == id);
        return x + w;
    };

    int card1 = Scale(228);
    Card(dc, RECT{0, y, width, y + card1});
    Text(dc, fontBold_, theme_.text, L"Añadir cuenta",
         RECT{Scale(24), y + Scale(14), width, y + Scale(40)},
         DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    Text(dc, fontSmall_, theme_.textMuted, L"Nombre de usuario",
         RECT{Scale(24), y + Scale(44), width, y + Scale(62)},
         DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    Text(dc, fontSmall_, theme_.textMuted, L"Contraseña",
         RECT{Scale(24), y + Scale(112), width, y + Scale(130)},
         DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);

    int bx = Scale(24);
    bx = btn(bx, y + Scale(180), ACT_CREATE_ACCOUNT, L"Crear cuenta", true) + Scale(8);
    btn(bx, y + Scale(180), ACT_LINK_ACCOUNT, L"Vincular existente");
    y += card1 + Scale(20);

    int listH = accounts_.empty() ? Scale(44) : static_cast<int>(accounts_.size()) * Scale(54);
    int card2 = Scale(56) + listH + Scale(10);
    Card(dc, RECT{0, y, width, y + card2});
    Text(dc, fontBold_, theme_.text, L"Cuentas de Windows",
         RECT{Scale(20), y + Scale(14), width, y + Scale(42)},
         DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    Pill(dc, Scale(20) + TextWidth(dc, fontBold_, L"Cuentas de Windows") + Scale(10),
         y + Scale(16), std::to_wstring(accounts_.size()), theme_.accent);

    int ry = y + Scale(50);
    if (accounts_.empty()) {
        Text(dc, fontBody_, theme_.textMuted, L"No hay cuentas registradas.",
             RECT{Scale(20), ry, width - Scale(20), ry + Scale(32)},
             DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    }
    for (size_t i = 0; i < accounts_.size(); ++i) {
        const AccountInfo& a = accounts_[i];
        std::wstring uname = util::toWide(a.username);
        Text(dc, fontBold_, theme_.text, uname,
             RECT{Scale(20), ry, width - Scale(300), ry + Scale(40)},
             DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
        Pill(dc, width - Scale(220), ry + Scale(8),
             a.isManaged ? L"Gestionada" : L"Vinculada",
             a.isManaged ? theme_.accent : theme_.textMuted);

        std::wstring label = L"Eliminar";
        int bw = TextWidth(dc, fontBold_, label) + Scale(24);
        RECT br{width - Scale(12) - bw, ry + Scale(5), width - Scale(12), ry + Scale(39)};
        int id = ACT_ACCOUNT_BASE + static_cast<int>(i) * 10;
        AddButton(br, id, label, false, true, true);
        DrawButton(dc, buttons_.back(), hoverId_ == id);
        ry += Scale(54);
    }
    y += card2;
    contentHeight_ = y + Scale(kPad);
}

void App::DrawInput(HDC dc, int width) {
    int y = 0;

    // Modo
    int h1 = Scale(108);
    Card(dc, RECT{0, y, width, y + h1});
    Text(dc, fontBold_, theme_.text, L"Modo de entrada",
         RECT{Scale(20), y + Scale(14), width, y + Scale(42)},
         DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    {
        std::wstring mode;
        if (inputMode_.empty()) {
            mode = L"Sin datos del backend.";
        } else if (api::JsonGetBool(inputMode_, "viGEmControllerEnabled", false)) {
            mode = L"ViGEm activado: los mandos se asignan a cada asiento.";
        } else {
            mode = L"Controlador nativo: Apollo reenvía el mando al asiento.";
        }
        Text(dc, fontBody_, theme_.text, mode,
             RECT{Scale(20), y + Scale(50), width - Scale(20), y + Scale(74)},
             DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
    }
    y += h1 + Scale(20);

    // Mandos
    int rows = controllers_.empty() ? Scale(40) : static_cast<int>(controllers_.size()) * Scale(44);
    int h2 = Scale(52) + rows + Scale(56);
    Card(dc, RECT{0, y, width, y + h2});
    Text(dc, fontBold_, theme_.text, L"Mandos",
         RECT{Scale(20), y + Scale(14), width, y + Scale(42)},
         DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    int ry = y + Scale(46);
    if (controllers_.empty()) {
        Text(dc, fontBody_, theme_.textMuted, L"No hay mandos conectados.",
             RECT{Scale(20), ry, width - Scale(20), ry + Scale(32)},
             DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    }
    for (const auto& c : controllers_) {
        std::wstring line = L"Mando " + std::to_wstring(c.xinputIndex);
        if (!c.assignedSeatName.empty()) line += L"  ·  Asignado a " + util::toWide(c.assignedSeatName);
        else if (!c.assignedSeatId.empty()) line += L"  ·  Asignado a " + util::toWide(c.assignedSeatId);
        else line += L"  ·  Sin asignar";
        Text(dc, fontBody_, theme_.text, line,
             RECT{Scale(20), ry, width - Scale(20), ry + Scale(32)},
             DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
        ry += Scale(44);
    }
    {
        std::wstring label = L"Auto-asignar mandos";
        int bw = TextWidth(dc, fontBold_, label) + Scale(28);
        RECT br{Scale(20), y + h2 - Scale(48), Scale(20) + bw, y + h2 - Scale(14)};
        AddButton(br, ACT_AUTO_ASSIGN, label, true);
        DrawButton(dc, buttons_.back(), hoverId_ == ACT_AUTO_ASSIGN);
    }
    y += h2 + Scale(20);

    // Hooks
    int h3 = Scale(150);
    Card(dc, RECT{0, y, width, y + h3});
    Text(dc, fontBold_, theme_.text, L"Hooks de teclado y ratón",
         RECT{Scale(20), y + Scale(14), width, y + Scale(42)},
         DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    {
        std::vector<std::wstring> lines;
        if (hooksText_.empty()) {
            lines.push_back(L"Sin datos del backend.");
        } else {
            lines.push_back(L"Instalado: " + std::wstring(api::JsonGetBool(hooksText_, "installed", false) ? L"Sí" : L"No"));
            lines.push_back(L"Habilitado: " + std::wstring(api::JsonGetBool(hooksText_, "enabled", false) ? L"Sí" : L"No"));
            lines.push_back(L"Filtrando: " + std::wstring(api::JsonGetBool(hooksText_, "filtering", false) ? L"Sí" : L"No"));
            int session = api::JsonGetInt(hooksText_, "targetSessionId", -1);
            if (session >= 0) lines.push_back(L"Sesión objetivo: " + std::to_wstring(session));
        }
        int ly = y + Scale(50);
        for (const auto& line : lines) {
            Text(dc, fontBody_, theme_.textMuted, line,
                 RECT{Scale(20), ly, width - Scale(20), ly + Scale(22)},
                 DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
            ly += Scale(24);
        }
    }
    y += h3;
    contentHeight_ = y + Scale(kPad);
}

void App::DrawSystem(HDC dc, int width) {
    int y = 0;

    auto btn = [&](int x, int yy, int id, const std::wstring& label, bool primary = false,
                   bool danger = false, bool enabled = true) -> int {
        int w = TextWidth(dc, fontBold_, label) + Scale(28);
        RECT r{x, yy, x + w, yy + Scale(34)};
        AddButton(r, id, label, primary, danger, enabled);
        DrawButton(dc, buttons_.back(), hoverId_ == id);
        return x + w;
    };

    // Salud
    int h1 = Scale(168);
    Card(dc, RECT{0, y, width, y + h1});
    Text(dc, fontBold_, theme_.text, L"Salud del sistema",
         RECT{Scale(20), y + Scale(14), width, y + Scale(42)},
         DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    {
        std::vector<std::wstring> lines;
        lines.push_back(L"Asientos activos: " + std::to_wstring(system_.activeSeats) +
                        L" / límite " + std::to_wstring(system_.seatCount));
        std::wstring build = util::toWide(api::JsonGetString(system_.raw, "windowsBuild"));
        if (!build.empty()) lines.push_back(L"Windows: " + build);
        lines.push_back(L"RDPWrap: " + std::wstring(api::JsonGetBool(system_.raw, "rdpWrapperActive", false) ? L"activo" : L"inactivo"));
        int score = api::JsonGetInt(system_.raw, "score", -1);
        if (score >= 0) lines.push_back(L"Puntuación de salud: " + std::to_wstring(score));
        int ly = y + Scale(46);
        for (const auto& line : lines) {
            Text(dc, fontBody_, theme_.text, line,
                 RECT{Scale(20), ly, width - Scale(20), ly + Scale(22)},
                 DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
            ly += Scale(24);
        }
    }
    btn(Scale(20), y + h1 - Scale(46), ACT_REFRESH, L"Actualizar");
    y += h1 + Scale(20);

    // Pantallas
    {
        std::vector<std::wstring> lines;
        if (systemPayload_.empty()) {
            lines.push_back(L"Sin datos del backend.");
        } else {
            lines = SplitLines(util::toWide(api::PrettyJson(systemPayload_)), 14);
        }
        int h2 = Scale(52) + static_cast<int>(lines.size()) * Scale(20) + Scale(12);
        Card(dc, RECT{0, y, width, y + h2});
        Text(dc, fontBold_, theme_.text, L"Pantallas",
             RECT{Scale(20), y + Scale(14), width, y + Scale(42)},
             DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
        int ly = y + Scale(46);
        for (const auto& line : lines) {
            Text(dc, fontMono_, theme_.textMuted, line,
                 RECT{Scale(20), ly, width - Scale(20), ly + Scale(18)},
                 DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
            ly += Scale(20);
        }
        y += h2 + Scale(20);
    }

    // Frecuencia
    int h3 = Scale(140);
    Card(dc, RECT{0, y, width, y + h3});
    Text(dc, fontBold_, theme_.text, L"Frecuencia de composición",
         RECT{Scale(20), y + Scale(14), width, y + Scale(42)},
         DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    Text(dc, fontBody_, theme_.textMuted,
         refreshCurrentMs_ > 0 ? L"Intervalo actual: " + std::to_wstring(refreshCurrentMs_) + L" ms"
                              : L"Intervalo actual: sin datos",
         RECT{Scale(20), y + Scale(48), width - Scale(20), y + Scale(70)},
         DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    {
        int bx = Scale(20);
        int by = y + Scale(84);
        for (size_t i = 0; i < refreshIntervals_.size(); ++i) {
            int ms = refreshIntervals_[i];
            std::wstring label = std::to_wstring(ms) + L" ms";
            int bw = TextWidth(dc, fontBold_, label) + Scale(24);
            if (bx + bw > width - Scale(20)) break;
            RECT br{bx, by, bx + bw, by + Scale(32)};
            int id = ACT_RR_BASE + static_cast<int>(i);
            AddButton(br, id, label, ms == refreshCurrentMs_);
            DrawButton(dc, buttons_.back(), hoverId_ == id);
            bx += bw + Scale(8);
        }
        if (refreshIntervals_.empty()) {
            Text(dc, fontSmall_, theme_.textMuted, L"El backend no informó intervalos permitidos.",
                 RECT{Scale(20), by, width - Scale(20), by + Scale(32)},
                 DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
        }
    }
    y += h3 + Scale(20);

    // Autenticación
    int h4 = Scale(118);
    Card(dc, RECT{0, y, width, y + h4});
    Text(dc, fontBold_, theme_.text, L"Autenticación de la API",
         RECT{Scale(20), y + Scale(14), width, y + Scale(42)},
         DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    Text(dc, fontBody_, theme_.textMuted,
         authEnabled_ ? L"API key activada: las peticiones deben llevar X-MultiSeat-Key."
                      : L"API key desactivada: solo se aceptan peticiones locales.",
         RECT{Scale(20), y + Scale(46), width - Scale(20), y + Scale(68)},
         DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
    btn(Scale(20), y + Scale(74), ACT_AUTH_TOGGLE, authEnabled_ ? L"Desactivar" : L"Activar");
    y += h4 + Scale(20);

    // Actualizaciones
    int h5 = Scale(140);
    Card(dc, RECT{0, y, width, y + h5});
    Text(dc, fontBold_, theme_.text, L"Actualizaciones",
         RECT{Scale(20), y + Scale(14), width, y + Scale(42)},
         DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    Text(dc, fontBody_, theme_.textMuted,
         updatesSummary_.empty() ? L"Sin datos del backend." : updatesSummary_,
         RECT{Scale(20), y + Scale(48), width - Scale(20), y + Scale(70)},
         DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
    btn(Scale(20), y + Scale(90), ACT_UPD_CHECK, L"Buscar ahora");
    y += h5;
    contentHeight_ = y + Scale(kPad);
}

void App::DrawInstall(HDC dc, int width) {
    int y = 0;

    auto btn = [&](int x, int yy, int id, const std::wstring& label, bool primary = false,
                   bool danger = false, bool enabled = true) -> int {
        int w = TextWidth(dc, fontBold_, label) + Scale(28);
        RECT r{x, yy, x + w, yy + Scale(34)};
        AddButton(r, id, label, primary, danger, enabled);
        DrawButton(dc, buttons_.back(), hoverId_ == id);
        return x + w;
    };

    // Servicio
    int h1 = Scale(224);
    Card(dc, RECT{0, y, width, y + h1});
    Text(dc, fontBold_, theme_.text, L"Servicio de Windows",
         RECT{Scale(20), y + Scale(14), width, y + Scale(42)},
         DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    {
        int ry = y + Scale(46);
        auto row = [&](const wchar_t* key, const std::wstring& value) {
            Text(dc, fontBody_, theme_.textMuted, key,
                 RECT{Scale(20), ry, Scale(150), ry + Scale(22)},
                 DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
            Text(dc, fontBody_, theme_.text, value,
                 RECT{Scale(150), ry, width - Scale(20), ry + Scale(22)},
                 DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
            ry += Scale(26);
        };
        row(L"Estado", backend_.serviceInstalled ? backend_.serviceStateText
                                                 : std::wstring(L"No instalado (MultiSeatService)"));
        row(L"Instalación", L"C:\\Program Files\\MultiSeat");
        row(L"Permisos", backend::IsElevated() ? std::wstring(L"Administrador")
                                              : std::wstring(L"Usuario estándar (pedirá elevación)"));
    }
    {
        int bx = Scale(20);
        int by = y + Scale(130);
        bx = btn(bx, by, ACT_INSTALL_SERVICE, L"Instalar / actualizar", true) + Scale(8);
        bx = btn(bx, by, ACT_START_SERVICE, L"Iniciar", false, false, backend_.serviceInstalled) + Scale(8);
        btn(bx, by, ACT_STOP_SERVICE, L"Detener", false, false, backend_.serviceInstalled);
        by += Scale(42);
        bx = Scale(20);
        bx = btn(bx, by, ACT_UNINSTALL_SERVICE, L"Desinstalar", false, true, backend_.serviceInstalled) + Scale(8);
        btn(bx, by, ACT_INSTALL_PREREQS, L"Instalar prerrequisitos");
    }
    y += h1 + Scale(20);

    // Portable
    int h2 = Scale(150);
    Card(dc, RECT{0, y, width, y + h2});
    Text(dc, fontBold_, theme_.text, L"Backend portable",
         RECT{Scale(20), y + Scale(14), width, y + Scale(42)},
         DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    Text(dc, fontSmall_, theme_.textMuted,
         backend_.portableExePath.empty()
             ? L"No se encontró service\\MultiSeat.Service.exe junto a la app."
             : backend_.portableExePath,
         RECT{Scale(20), y + Scale(48), width - Scale(20), y + Scale(70)},
         DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
    {
        int bx = Scale(20);
        int by = y + Scale(94);
        bx = btn(bx, by, ACT_START_PORTABLE, L"Arrancar portable", true,
                 false, backend_.portableExePresent) + Scale(8);
        btn(bx, by, ACT_STOP_PORTABLE, L"Detener", false, false, backend_.portableExePresent);
    }
    y += h2 + Scale(20);

    // Repositorio
    int h3 = Scale(110);
    Card(dc, RECT{0, y, width, y + h3});
    Text(dc, fontBold_, theme_.text, L"Repositorio",
         RECT{Scale(20), y + Scale(14), width, y + Scale(42)},
         DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    {
        std::wstring repo = RepoRoot();
        Text(dc, fontSmall_, theme_.textMuted,
             repo.empty() ? L"No se encontró la carpeta del repositorio." : repo,
             RECT{Scale(20), y + Scale(44), width - Scale(20), y + Scale(64)},
             DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
        btn(Scale(20), y + Scale(68), ACT_OPEN_REPO, L"Abrir carpeta");
    }
    y += h3 + Scale(20);

    // Registro
    {
        int shown = std::min<int>(static_cast<int>(logs_.size()), 12);
        int h4 = Scale(48) + shown * Scale(20) + Scale(12);
        Card(dc, RECT{0, y, width, y + h4});
        Text(dc, fontBold_, theme_.text, L"Registro de operaciones",
             RECT{Scale(20), y + Scale(14), width, y + Scale(42)},
             DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
        int ly = y + Scale(42);
        int start = static_cast<int>(logs_.size()) - shown;
        for (int i = start; i < static_cast<int>(logs_.size()); ++i) {
            const LogLine& line = logs_[static_cast<size_t>(i)];
            Text(dc, fontMono_, line.error ? theme_.danger : theme_.textMuted, line.text,
                 RECT{Scale(20), ly, width - Scale(20), ly + Scale(18)},
                 DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
            ly += Scale(20);
        }
        y += h4;
    }
    contentHeight_ = y + Scale(kPad);
}

void App::DrawSettings(HDC dc, int width) {
    int y = 0;

    auto btn = [&](int x, int yy, int id, const std::wstring& label, bool primary = false,
                   bool danger = false, bool enabled = true) -> int {
        int w = TextWidth(dc, fontBold_, label) + Scale(28);
        RECT r{x, yy, x + w, yy + Scale(34)};
        AddButton(r, id, label, primary, danger, enabled);
        DrawButton(dc, buttons_.back(), hoverId_ == id);
        return x + w;
    };

    // Servidor
    int h1 = Scale(236);
    Card(dc, RECT{0, y, width, y + h1});
    Text(dc, fontBold_, theme_.text, L"Servidor",
         RECT{Scale(24), y + Scale(14), width, y + Scale(40)},
         DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    Text(dc, fontSmall_, theme_.textMuted, L"Dirección del backend",
         RECT{Scale(24), y + Scale(44), width, y + Scale(62)},
         DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    Text(dc, fontSmall_, theme_.textMuted, L"API key (se guarda cifrada con DPAPI)",
         RECT{Scale(24), y + Scale(112), width, y + Scale(130)},
         DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    {
        int bx = Scale(24);
        bx = btn(bx, y + Scale(180), ACT_SAVE_SETTINGS, L"Guardar", true) + Scale(8);
        btn(bx, y + Scale(180), ACT_TEST_CONN, L"Probar conexión");
    }
    y += h1 + Scale(20);

    // Tema
    int h2 = Scale(120);
    Card(dc, RECT{0, y, width, y + h2});
    Text(dc, fontBold_, theme_.text, L"Tema",
         RECT{Scale(20), y + Scale(14), width, y + Scale(42)},
         DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    {
        const wchar_t* labels[] = {L"Sistema", L"Claro", L"Oscuro"};
        const wchar_t* values[] = {L"system", L"light", L"dark"};
        int ids[] = {ACT_THEME_SYSTEM, ACT_THEME_LIGHT, ACT_THEME_DARK};
        int bx = Scale(20);
        for (int i = 0; i < 3; ++i) {
            bool selected = config_.themeMode == values[i];
            bx = btn(bx, y + Scale(56), ids[i], labels[i], selected) + Scale(8);
        }
    }
    y += h2 + Scale(20);

    // Acerca de
    int h3 = Scale(130);
    Card(dc, RECT{0, y, width, y + h3});
    Text(dc, fontBold_, theme_.text, L"Acerca de",
         RECT{Scale(20), y + Scale(14), width, y + Scale(42)},
         DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    Text(dc, fontBody_, theme_.textMuted, L"MultiSeat Desktop · UI nativa Win32",
         RECT{Scale(20), y + Scale(48), width - Scale(20), y + Scale(70)},
         DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    Text(dc, fontSmall_, theme_.textMuted, L"Configuración: " + ConfigPath(),
         RECT{Scale(20), y + Scale(74), width - Scale(20), y + Scale(94)},
         DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
    y += h3;
    contentHeight_ = y + Scale(kPad);
}
