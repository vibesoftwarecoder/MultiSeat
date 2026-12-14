#pragma once
#include <windows.h>
#include <string>

struct AppConfig {
    std::wstring baseUrl = L"http://127.0.0.1:9550";
    std::wstring apiKey; // plaintext in memory only; stored protected
    bool darkMode = false; // false=follow system/light preference resolved at load? we'll store explicit mode
    std::wstring themeMode = L"system"; // system|light|dark
};

std::wstring ConfigPath();
bool LoadConfig(AppConfig& cfg, std::wstring& err);
bool SaveConfig(const AppConfig& cfg, std::wstring& err);
std::wstring ProtectString(const std::wstring& plain);
std::wstring UnprotectString(const std::wstring& blobHex);
