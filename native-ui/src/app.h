#pragma once
#include <windows.h>

#include <atomic>
#include <functional>
#include <string>
#include <vector>

#include "api.h"
#include "backend.h"
#include "config.h"
#include "theme.h"

enum class Page { Home, Accounts, Input, System, Install, Settings };

struct LogLine {
    std::wstring text;
    bool error = false;
};

struct AsyncResult {
    enum class Kind { Startup, Health, Seats, Accounts, Input, System, Updates, Action, Install } kind = Kind::Action;
    bool ok = false;
    std::wstring title;
    std::wstring message;
    int status = 0;
    std::string payload;
    std::string payload2;
    std::string payload3;
    std::string payload4;
    std::vector<SeatInfo> seats;
    std::vector<AccountInfo> accounts;
    std::vector<ControllerInfo> controllers;
    SystemStatus system;
    BackendProbe probe;
};

enum : int {
    ACT_REFRESH = 100,
    ACT_OPEN_DASH,
    ACT_START_SERVICE,
    ACT_STOP_SERVICE,
    ACT_INSTALL_SERVICE,
    ACT_UNINSTALL_SERVICE,
    ACT_START_PORTABLE,
    ACT_STOP_PORTABLE,
    ACT_SAVE_SETTINGS,
    ACT_TEST_CONN,
    ACT_CREATE_ACCOUNT,
    ACT_LINK_ACCOUNT,
    ACT_THEME_SYSTEM,
    ACT_THEME_LIGHT,
    ACT_THEME_DARK,
    ACT_AUTH_TOGGLE,
    ACT_UPD_CHECK,
    ACT_AUTO_ASSIGN,
    ACT_INSTALL_PREREQS,
    ACT_OPEN_REPO,
    ACT_NAV_BASE = 500,
    ACT_SEAT_BASE = 1000,
    ACT_ACCOUNT_BASE = 2000,
    ACT_RR_BASE = 3000
};

class App {
public:
    explicit App(HINSTANCE hInst);
    ~App();
    int Run();
    static LRESULT CALLBACK WndProc(HWND, UINT, WPARAM, LPARAM);
    LRESULT HandleMessage(HWND, UINT, WPARAM, LPARAM);

private:
    struct Button {
        RECT rc{};
        int id = 0;
        std::wstring text;
        bool primary = false;
        bool danger = false;
        bool enabled = true;
        bool content = false;
    };

    HINSTANCE hInst_ = nullptr;
    HWND hwnd_ = nullptr;
    HWND hEditBaseUrl_ = nullptr;
    HWND hEditApiKey_ = nullptr;
    HWND hEditAccountName_ = nullptr;
    HWND hEditAccountPass_ = nullptr;
    HBRUSH editBrush_ = nullptr;

    HFONT fontBody_ = nullptr;
    HFONT fontBold_ = nullptr;
    HFONT fontTitle_ = nullptr;
    HFONT fontSmall_ = nullptr;
    HFONT fontIcon_ = nullptr;
    HFONT fontMono_ = nullptr;

    Theme theme_;
    AppConfig config_;
    Page page_ = Page::Home;

    BackendProbe backend_;
    std::vector<SeatInfo> seats_;
    std::vector<AccountInfo> accounts_;
    std::vector<ControllerInfo> controllers_;
    SystemStatus system_;
    std::string systemPayload_;
    std::string inputMode_;
    std::string hooksText_;
    std::wstring updatesSummary_;
    std::vector<int> refreshIntervals_;
    int refreshCurrentMs_ = 0;
    bool authEnabled_ = false;
    std::vector<LogLine> logs_;

    std::wstring statusLine_;
    std::wstring lastError_;
    std::atomic<int> pendingWork_{0};
    std::atomic<bool> shuttingDown_{false};

    int dpi_ = 96;
    int scrollY_ = 0;
    int contentHeight_ = 0;
    int hoverId_ = -1;
    bool trackingMouse_ = false;
    bool drawingContent_ = false;
    POINT drawOrigin_{0, 0};
    RECT rcContent_{};
    std::vector<Button> buttons_;

    void InitUi();
    void CreateFonts();
    void CreateEdits();
    void Layout();
    void Paint(HDC hdc);
    void OnClick(int x, int y);
    void OnMouseMove(int x, int y);
    void OnMouseWheel(int delta);
    void OnAsync(const AsyncResult& r);
    void OnTimer();

    void Log(const std::wstring& text, bool error = false);
    void SetStatus(const std::wstring& text);
    void RefreshPage(bool all);
    void RefreshSeats();
    void RefreshAccounts();
    void RefreshInput();
    void RefreshSystem();
    void CheckUpdates();

    void StartupSequence();
    void StartServiceAction();
    void StopServiceAction();
    void InstallServiceAction(bool uninstall, bool prereqs);
    void StartPortableAction();
    void StopPortableAction();
    void OpenDashboard();
    void OpenRepoFolder();
    void SaveSettings();
    void TestConnection();
    void CreateAccount(bool linkExisting);
    void DeleteAccount(size_t index);
    void SeatAction(size_t index, int op);
    void AutoAssign();
    void SetThemeMode(const std::wstring& mode);
    void SetRefreshRate(int intervalMs);
    void ToggleAuth();

    void RunAsync(const std::wstring& title, std::function<AsyncResult()> fn);
    ApiConfig ApiCfg() const;
    std::wstring RepoRoot() const;

    void DrawSidebar(HDC dc, const RECT& rc);
    void DrawHeader(HDC dc, const RECT& rc);
    void DrawStatusBar(HDC dc, const RECT& rc);
    void DrawPage(HDC dc, const RECT& rc);
    void DrawHome(HDC dc, int width);
    void DrawAccounts(HDC dc, int width);
    void DrawInput(HDC dc, int width);
    void DrawSystem(HDC dc, int width);
    void DrawInstall(HDC dc, int width);
    void DrawSettings(HDC dc, int width);

    void Card(HDC dc, const RECT& rc);
    void Text(HDC dc, HFONT font, COLORREF color, const std::wstring& text, RECT rc, UINT flags);
    void Pill(HDC dc, int x, int y, const std::wstring& text, COLORREF color);
    void AddButton(const RECT& rc, int id, const std::wstring& text,
                   bool primary = false, bool danger = false, bool enabled = true);
    void DrawButton(HDC dc, const Button& b, bool hover);
    int ButtonAt(int x, int y) const;
    int Scale(int px) const;
};
