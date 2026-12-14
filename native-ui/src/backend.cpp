#include "backend.h"
#include "util.h"

#include <shellapi.h>
#include <tlhelp32.h>

#include <vector>

#pragma comment(lib, "advapi32.lib")

namespace backend {
namespace {

constexpr wchar_t kServiceName[] = L"MultiSeatService";

std::wstring TempLogPath() {
    wchar_t tmp[MAX_PATH]{};
    DWORD n = GetTempPathW(MAX_PATH, tmp);
    std::wstring dir = n > 0 ? std::wstring(tmp, n) : std::wstring(L".");
    std::wstring name = L"multiseat-install-" + std::to_wstring(GetTickCount64()) + L".log";
    return util::pathJoin(dir, name);
}

std::string ReadFileUtf8(const std::wstring& path) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return {};
    LARGE_INTEGER size{};
    GetFileSizeEx(h, &size);
    std::string data;
    if (size.QuadPart > 0 && size.QuadPart < (16ll << 20)) {
        data.resize(static_cast<size_t>(size.QuadPart));
        DWORD read = 0;
        if (!ReadFile(h, data.data(), static_cast<DWORD>(data.size()), &read, nullptr)) read = 0;
        data.resize(read);
    }
    CloseHandle(h);
    if (data.size() >= 3 && static_cast<unsigned char>(data[0]) == 0xEF &&
        static_cast<unsigned char>(data[1]) == 0xBB && static_cast<unsigned char>(data[2]) == 0xBF) {
        data.erase(0, 3);
    }
    return data;
}

bool QueryStatus(SC_HANDLE svc, SERVICE_STATUS_PROCESS& ssp) {
    DWORD needed = 0;
    return QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO,
                                reinterpret_cast<LPBYTE>(&ssp), sizeof(ssp), &needed) != FALSE;
}

} // namespace

std::wstring ServiceStateText(DWORD state) {
    switch (state) {
        case SERVICE_STOPPED: return L"Detenido";
        case SERVICE_START_PENDING: return L"Iniciando";
        case SERVICE_STOP_PENDING: return L"Deteniendo";
        case SERVICE_RUNNING: return L"En ejecución";
        case SERVICE_CONTINUE_PENDING: return L"Reanudando";
        case SERVICE_PAUSE_PENDING: return L"Pausando";
        case SERVICE_PAUSED: return L"Pausado";
        default: return L"Desconocido (" + std::to_wstring(state) + L")";
    }
}

bool IsElevated() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    TOKEN_ELEVATION info{};
    DWORD size = sizeof(info);
    bool elevated = GetTokenInformation(token, TokenElevation, &info, sizeof(info), &size) != FALSE &&
                    info.TokenIsElevated != 0;
    CloseHandle(token);
    return elevated;
}

BackendProbe Probe(const ApiConfig& cfg) {
    BackendProbe p;

    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (scm) {
        SC_HANDLE svc = OpenServiceW(scm, kServiceName, SERVICE_QUERY_STATUS);
        if (svc) {
            p.serviceInstalled = true;
            SERVICE_STATUS_PROCESS ssp{};
            if (QueryStatus(svc, ssp)) {
                p.serviceState = ssp.dwCurrentState;
                p.serviceRunning = ssp.dwCurrentState == SERVICE_RUNNING;
                p.serviceStateText = ServiceStateText(ssp.dwCurrentState);
            }
            CloseServiceHandle(svc);
        }
        CloseServiceHandle(scm);
    }

    std::wstring portable = util::pathJoin(util::exeDir(), L"service\\MultiSeat.Service.exe");
    if (!util::fileExists(portable)) {
        portable = util::pathJoin(util::exeDir(), L"MultiSeat.Service.exe");
    }
    p.portableExePresent = util::fileExists(portable);
    if (p.portableExePresent) p.portableExePath = portable;

    HealthStatus hs = api::CheckHealth(cfg, 1500);
    p.healthReachable = hs.reachable;
    p.healthStatus = hs.status;
    if (hs.reachable) {
        p.healthDetail = hs.status > 0 ? L"HTTP " + std::to_wstring(hs.status) : L"Conectado";
    } else {
        p.healthDetail = hs.error.empty() ? L"Sin respuesta" : hs.error;
    }
    return p;
}

bool StartService(std::wstring& err) {
    err.clear();
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) {
        err = L"No se pudo abrir el administrador de servicios: " + util::formatWinError(GetLastError());
        return false;
    }
    SC_HANDLE svc = OpenServiceW(scm, kServiceName, SERVICE_START | SERVICE_QUERY_STATUS);
    if (!svc) {
        DWORD e = GetLastError();
        err = (e == ERROR_SERVICE_DOES_NOT_EXIST)
                  ? L"El servicio MultiSeatService no está instalado."
                  : L"No se pudo abrir MultiSeatService: " + util::formatWinError(e);
        CloseServiceHandle(scm);
        return false;
    }

    bool ok = true;
    SERVICE_STATUS_PROCESS ssp{};
    if (!QueryStatus(svc, ssp)) {
        err = L"No se pudo consultar el estado del servicio: " + util::formatWinError(GetLastError());
        ok = false;
    }
    if (ok && ssp.dwCurrentState != SERVICE_RUNNING) {
        if (!StartServiceW(svc, 0, nullptr)) {
            DWORD e = GetLastError();
            if (e != ERROR_SERVICE_ALREADY_RUNNING) {
                err = L"No se pudo iniciar el servicio: " + util::formatWinError(e);
                if (e == ERROR_ACCESS_DENIED) err += L" Ejecuta la app como administrador.";
                ok = false;
            }
        }
        for (int i = 0; ok && i < 240; ++i) {
            if (!QueryStatus(svc, ssp)) break;
            if (ssp.dwCurrentState == SERVICE_RUNNING) break;
            Sleep(250);
        }
        if (ok && ssp.dwCurrentState != SERVICE_RUNNING) {
            err = L"El servicio no llegó a ejecutarse (estado: " + ServiceStateText(ssp.dwCurrentState) + L").";
            ok = false;
        }
    }

    CloseServiceHandle(svc);
    CloseServiceHandle(scm);
    return ok;
}

bool StopService(std::wstring& err) {
    err.clear();
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) {
        err = L"No se pudo abrir el administrador de servicios: " + util::formatWinError(GetLastError());
        return false;
    }
    SC_HANDLE svc = OpenServiceW(scm, kServiceName, SERVICE_STOP | SERVICE_QUERY_STATUS);
    if (!svc) {
        DWORD e = GetLastError();
        err = (e == ERROR_SERVICE_DOES_NOT_EXIST)
                  ? L"El servicio MultiSeatService no está instalado."
                  : L"No se pudo abrir MultiSeatService: " + util::formatWinError(e);
        CloseServiceHandle(scm);
        return false;
    }

    bool ok = true;
    SERVICE_STATUS_PROCESS ssp{};
    SERVICE_STATUS status{};
    if (!QueryStatus(svc, ssp)) {
        err = L"No se pudo consultar el estado del servicio: " + util::formatWinError(GetLastError());
        ok = false;
    }
    if (ok && ssp.dwCurrentState != SERVICE_STOPPED) {
        if (!ControlService(svc, SERVICE_CONTROL_STOP, &status)) {
            DWORD e = GetLastError();
            if (e != ERROR_SERVICE_NOT_ACTIVE) {
                err = L"No se pudo detener el servicio: " + util::formatWinError(e);
                if (e == ERROR_ACCESS_DENIED) err += L" Ejecuta la app como administrador.";
                ok = false;
            }
        }
        for (int i = 0; ok && i < 240; ++i) {
            if (!QueryStatus(svc, ssp)) break;
            if (ssp.dwCurrentState == SERVICE_STOPPED) break;
            Sleep(250);
        }
        if (ok && ssp.dwCurrentState != SERVICE_STOPPED) {
            err = L"El servicio no llegó a detenerse (estado: " + ServiceStateText(ssp.dwCurrentState) + L").";
            ok = false;
        }
    }

    CloseServiceHandle(svc);
    CloseServiceHandle(scm);
    return ok;
}

bool WaitHealthy(const ApiConfig& cfg, int timeoutMs, std::wstring& err) {
    err.clear();
    int waited = 0;
    while (waited < timeoutMs) {
        HealthStatus hs = api::CheckHealth(cfg, 1200);
        if (hs.reachable) return true;
        if (!hs.error.empty()) err = hs.error;
        Sleep(400);
        waited += 400;
    }
    if (err.empty()) err = L"El backend no respondió a tiempo.";
    return false;
}

std::wstring FindRepoRoot() {
    std::vector<std::wstring> candidates;
    std::wstring exe = util::exeDir();
    candidates.push_back(exe);
    candidates.push_back(util::pathJoin(exe, L".."));
    candidates.push_back(util::pathJoin(exe, L"..\\.."));
    wchar_t cwd[MAX_PATH * 4]{};
    DWORD n = GetCurrentDirectoryW(MAX_PATH * 4, cwd);
    if (n > 0) {
        std::wstring c(cwd, n);
        candidates.push_back(c);
        candidates.push_back(util::pathJoin(c, L".."));
    }
    candidates.push_back(L"D:\\DEV\\Protec\\MultiSeat");
    for (const auto& c : candidates) {
        if (util::fileExists(util::pathJoin(c, L"scripts\\install-service.ps1"))) return c;
    }
    return L"";
}

bool RunInstallerScript(const std::wstring& repoRoot, const std::wstring& scriptRel,
                        const std::vector<std::wstring>& extraArgs, bool elevated,
                        std::string& output, std::wstring& err) {
    output.clear();
    err.clear();
    std::wstring scriptPath = util::pathJoin(repoRoot, scriptRel);
    if (!util::fileExists(scriptPath)) {
        err = L"No se encontró el script: " + scriptPath;
        return false;
    }

    std::wstring logPath = TempLogPath();
    std::wstring args;
    for (const auto& a : extraArgs) args += L" " + a;

    std::wstring cmd = L"& '" + scriptPath + L"'" + args +
                       L" *>&1 | Out-File -FilePath '" + logPath +
                       L"' -Encoding utf8; exit $LASTEXITCODE";
    std::wstring params = L"-NoProfile -ExecutionPolicy Bypass -Command \"" + cmd + L"\"";

    DWORD exitCode = 0;
    if (elevated) {
        SHELLEXECUTEINFOW sei{};
        sei.cbSize = sizeof(sei);
        sei.fMask = SEE_MASK_NOCLOSEPROCESS;
        sei.lpVerb = L"runas";
        sei.lpFile = L"powershell.exe";
        sei.lpParameters = params.c_str();
        sei.nShow = SW_HIDE;
        if (!ShellExecuteExW(&sei)) {
            DWORD e = GetLastError();
            err = (e == ERROR_CANCELLED)
                      ? L"Permiso de administrador cancelado."
                      : L"No se pudo iniciar el instalador: " + util::formatWinError(e);
            return false;
        }
        WaitForSingleObject(sei.hProcess, INFINITE);
        GetExitCodeProcess(sei.hProcess, &exitCode);
        CloseHandle(sei.hProcess);
    } else {
        std::wstring cmdLine = L"powershell.exe " + params;
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_HIDE;
        PROCESS_INFORMATION pi{};
        if (!CreateProcessW(nullptr, cmdLine.data(), nullptr, nullptr, FALSE,
                            CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
            err = L"No se pudo iniciar PowerShell: " + util::formatWinError(GetLastError());
            return false;
        }
        WaitForSingleObject(pi.hProcess, INFINITE);
        GetExitCodeProcess(pi.hProcess, &exitCode);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }

    output = ReadFileUtf8(logPath);
    DeleteFileW(logPath.c_str());

    if (exitCode != 0) {
        err = L"El script terminó con código " + std::to_wstring(exitCode) + L".";
        return false;
    }
    return true;
}

bool StartPortable(const std::wstring& exePath, std::wstring& err) {
    err.clear();
    if (!util::fileExists(exePath)) {
        err = L"No se encontró el backend portable: " + exePath;
        return false;
    }
    std::wstring dir = util::exeDir();
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
    sei.lpVerb = L"runas";
    sei.lpFile = exePath.c_str();
    sei.lpDirectory = dir.c_str();
    sei.nShow = SW_HIDE;
    if (!ShellExecuteExW(&sei)) {
        DWORD e = GetLastError();
        err = (e == ERROR_CANCELLED)
                  ? L"Permiso de administrador cancelado."
                  : L"No se pudo iniciar el backend portable: " + util::formatWinError(e);
        return false;
    }
    if (sei.hProcess) CloseHandle(sei.hProcess);
    return true;
}

bool StopPortable(const std::wstring& exePath, std::wstring& err) {
    err.clear();
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) {
        err = L"No se pudo enumerar los procesos.";
        return false;
    }
    bool found = false;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
        do {
            HANDLE hp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE,
                                    FALSE, pe.th32ProcessID);
            if (!hp) continue;
            wchar_t path[MAX_PATH * 4]{};
            DWORD n = MAX_PATH * 4;
            bool same = false;
            if (QueryFullProcessImageNameW(hp, 0, path, &n)) {
                std::wstring actual(path, n);
                same = _wcsicmp(actual.c_str(), exePath.c_str()) == 0;
            }
            if (same) {
                found = true;
                if (!TerminateProcess(hp, 0)) {
                    err = L"No se pudo detener el backend portable: " +
                          util::formatWinError(GetLastError());
                }
            }
            CloseHandle(hp);
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    if (!found) {
        err = L"El backend portable no está en ejecución.";
        return false;
    }
    return err.empty();
}

} // namespace backend
