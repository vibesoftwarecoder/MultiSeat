#pragma once
#include <windows.h>
#include <string>
#include <vector>
#include "api.h"

struct BackendProbe {
    bool serviceInstalled = false;
    bool serviceRunning = false;
    DWORD serviceState = 0;
    std::wstring serviceStateText;
    bool portableExePresent = false;
    std::wstring portableExePath;
    bool healthReachable = false;
    int healthStatus = 0;
    std::wstring healthDetail;
};

namespace backend {

BackendProbe Probe(const ApiConfig& cfg);
bool StartService(std::wstring& err);
bool StopService(std::wstring& err);
bool WaitHealthy(const ApiConfig& cfg, int timeoutMs, std::wstring& err);
std::wstring FindRepoRoot();
bool RunInstallerScript(const std::wstring& repoRoot, const std::wstring& scriptRel,
                        const std::vector<std::wstring>& extraArgs, bool elevated,
                        std::string& output, std::wstring& err);
bool StartPortable(const std::wstring& exePath, std::wstring& err);
bool StopPortable(const std::wstring& exePath, std::wstring& err);
std::wstring ServiceStateText(DWORD state);
bool IsElevated();

} // namespace backend
