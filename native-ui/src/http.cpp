#include "http.h"
#include "util.h"
#include <winhttp.h>
#pragma comment(lib, "winhttp.lib")

namespace {
struct UrlParts {
    bool secure = false;
    std::wstring host;
    INTERNET_PORT port = 0;
    std::wstring path;
};

bool CrackUrl(const std::wstring& url, UrlParts& out) {
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256]{}; uc.lpszHostName = host; uc.dwHostNameLength = 256;
    wchar_t path[2048]{}; uc.lpszUrlPath = path; uc.dwUrlPathLength = 2048;
    wchar_t extra[2048]{}; uc.lpszExtraInfo = extra; uc.dwExtraInfoLength = 2048;
    if (!WinHttpCrackUrl(url.c_str(), (DWORD)url.size(), 0, &uc)) return false;
    out.secure = (uc.nScheme == INTERNET_SCHEME_HTTPS);
    out.host.assign(uc.lpszHostName, uc.dwHostNameLength);
    out.port = uc.nPort;
    out.path.assign(uc.lpszUrlPath, uc.dwUrlPathLength);
    if (uc.dwExtraInfoLength > 0) out.path.append(uc.lpszExtraInfo, uc.dwExtraInfoLength);
    if (out.path.empty()) out.path = L"/";
    return true;
}
}

HttpResponse HttpSend(const HttpRequest& req) {
    HttpResponse resp;
    UrlParts parts;
    if (!CrackUrl(req.url, parts)) {
        resp.winError = ERROR_INVALID_PARAMETER;
        resp.error = L"URL inválida";
        return resp;
    }

    HINTERNET hSession = WinHttpOpen(L"MultiSeatNative/0.1",
        WINHTTP_ACCESS_TYPE_NO_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) { resp.winError = GetLastError(); resp.error = L"WinHttpOpen: " + util::formatWinError(resp.winError); return resp; }

    // Timeouts: resolve, connect, send, receive
    WinHttpSetTimeouts(hSession, req.timeoutMs, req.timeoutMs, req.timeoutMs, req.timeoutMs);

    HINTERNET hConnect = WinHttpConnect(hSession, parts.host.c_str(), parts.port, 0);
    if (!hConnect) { resp.winError = GetLastError(); resp.error = L"WinHttpConnect: " + util::formatWinError(resp.winError); WinHttpCloseHandle(hSession); return resp; }

    DWORD flags = parts.secure ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET hRequest = WinHttpOpenRequest(hConnect, req.method.c_str(), parts.path.c_str(),
        nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (!hRequest) { resp.winError = GetLastError(); resp.error = L"WinHttpOpenRequest: " + util::formatWinError(resp.winError); WinHttpCloseHandle(hConnect); WinHttpCloseHandle(hSession); return resp; }

    std::wstring headers;
    if (!req.body.empty()) {
        headers += L"Content-Type: " + req.contentType + L"\r\n";
    }
    if (!req.apiKey.empty()) {
        headers += L"X-MultiSeat-Key: " + req.apiKey + L"\r\n";
    }

    BOOL ok = WinHttpSendRequest(hRequest,
        headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str(),
        (DWORD)headers.size(),
        req.body.empty() ? WINHTTP_NO_REQUEST_DATA : (LPVOID)req.body.data(),
        (DWORD)req.body.size(),
        (DWORD)req.body.size(),
        0);

    if (!ok) { resp.winError = GetLastError(); resp.error = L"WinHttpSendRequest: " + util::formatWinError(resp.winError); WinHttpCloseHandle(hRequest); WinHttpCloseHandle(hConnect); WinHttpCloseHandle(hSession); return resp; }

    ok = WinHttpReceiveResponse(hRequest, nullptr);
    if (!ok) { resp.winError = GetLastError(); resp.error = L"WinHttpReceiveResponse: " + util::formatWinError(resp.winError); WinHttpCloseHandle(hRequest); WinHttpCloseHandle(hConnect); WinHttpCloseHandle(hSession); return resp; }

    DWORD status = 0; DWORD size = sizeof(status);
    WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
        WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX);
    resp.status = (int)status;

    std::string body;
    for (;;) {
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(hRequest, &avail)) { resp.winError = GetLastError(); resp.error = L"WinHttpQueryDataAvailable: " + util::formatWinError(resp.winError); break; }
        if (avail == 0) break;
        size_t old = body.size();
        body.resize(old + avail);
        DWORD read = 0;
        if (!WinHttpReadData(hRequest, body.data() + old, avail, &read)) { resp.winError = GetLastError(); resp.error = L"WinHttpReadData: " + util::formatWinError(resp.winError); break; }
        body.resize(old + read);
        if (body.size() > 2 * 1024 * 1024) { body.resize(2 * 1024 * 1024); break; } // cap
    }
    resp.body = std::move(body);

    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
    return resp;
}
