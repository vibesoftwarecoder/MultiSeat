#pragma once
#include "http.h"
#include <string>
#include <vector>
#include <optional>

struct ApiConfig {
    std::wstring baseUrl = L"http://127.0.0.1:9550";
    std::wstring apiKey;
    int timeoutMs = 8000;
};

struct ApiResult {
    bool ok = false;
    int status = 0;
    std::string body;
    std::wstring error;
};

struct SeatInfo {
    std::string id;
    std::string accountName;
    std::string status;
    int portBase = 0;
    int sessionId = 0;
    int width = 0;
    int height = 0;
    int fps = 0;
    int apolloPid = 0;
    bool autoStart = false;
    std::string nvencPreset;
};

struct AccountInfo {
    std::string username;
    std::string sid;
    bool isManaged = false;
    std::string createdAt;
};

struct ControllerInfo {
    int xinputIndex = -1;
    std::string assignedSeatId;
    std::string assignedSeatName;
};

struct SystemStatus {
    std::string raw;
    std::string hostName;
    std::string version;
    int seatCount = 0;
    int activeSeats = 0;
    bool ok = false;
};

struct HealthStatus {
    bool reachable = false;
    int status = 0;
    std::string body;
    std::wstring error;
};

struct UpdatesState {
    std::string raw;
    bool enabled = false;
    std::string status;
    std::string summary;
};

namespace api {
    ApiResult Get(const ApiConfig& cfg, const std::wstring& path, int timeoutMs = 8000);
    ApiResult Post(const ApiConfig& cfg, const std::wstring& path, const std::string& body = "{}", int timeoutMs = 8000);
    ApiResult Put(const ApiConfig& cfg, const std::wstring& path, const std::string& body = "{}", int timeoutMs = 8000);
    ApiResult Del(const ApiConfig& cfg, const std::wstring& path, int timeoutMs = 8000);

    HealthStatus CheckHealth(const ApiConfig& cfg, int timeoutMs = 3000);
    std::vector<SeatInfo> ParseSeats(const std::string& json);
    std::vector<AccountInfo> ParseAccounts(const std::string& json);
    std::vector<ControllerInfo> ParseControllers(const std::string& json);
    SystemStatus ParseSystemStatus(const std::string& json);
    std::string JsonGetString(const std::string& json, const std::string& key);
    int JsonGetInt(const std::string& json, const std::string& key, int def = 0);
    bool JsonGetBool(const std::string& json, const std::string& key, bool def = false);
    std::vector<std::string> JsonGetStringArray(const std::string& json, const std::string& key);
    std::string JsonExtractObject(const std::string& json, const std::string& key);
    std::string PrettyJson(const std::string& json);
    std::wstring StatusText(int code);
}
