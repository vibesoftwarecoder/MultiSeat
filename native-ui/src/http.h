#pragma once
#include <windows.h>
#include <winhttp.h>
#include <string>
#include <vector>
#include <map>

struct HttpResponse {
    int status = 0;
    std::string body;
    std::wstring error;
    DWORD winError = 0;
    bool ok() const { return winError == 0 && status >= 200 && status < 300; }
};

struct HttpRequest {
    std::wstring method = L"GET";
    std::wstring url; // full URL
    std::wstring apiKey;
    std::string body;
    std::wstring contentType = L"application/json";
    int timeoutMs = 8000;
};

HttpResponse HttpSend(const HttpRequest& req);
