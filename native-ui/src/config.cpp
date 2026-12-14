#include "config.h"
#include "util.h"

#include <dpapi.h>
#include <shlobj.h>

#include <fstream>
#include <sstream>
#include <vector>

#pragma comment(lib, "crypt32.lib")

namespace {

std::wstring HexEncode(const std::vector<BYTE>& data) {
    static const wchar_t* hex = L"0123456789ABCDEF";
    std::wstring out;
    out.resize(data.size() * 2);
    for (size_t i = 0; i < data.size(); ++i) {
        out[i * 2] = hex[(data[i] >> 4) & 0xF];
        out[i * 2 + 1] = hex[data[i] & 0xF];
    }
    return out;
}

bool HexDecode(const std::wstring& s, std::vector<BYTE>& out) {
    if (s.size() % 2 != 0) return false;
    auto value = [](wchar_t c) -> int {
        if (c >= L'0' && c <= L'9') return c - L'0';
        if (c >= L'A' && c <= L'F') return c - L'A' + 10;
        if (c >= L'a' && c <= L'f') return c - L'a' + 10;
        return -1;
    };
    out.clear();
    out.reserve(s.size() / 2);
    for (size_t i = 0; i < s.size(); i += 2) {
        int hi = value(s[i]);
        int lo = value(s[i + 1]);
        if (hi < 0 || lo < 0) return false;
        out.push_back(static_cast<BYTE>((hi << 4) | lo));
    }
    return true;
}

std::string JsonGetString(const std::string& json, const std::string& key) {
    std::string pat = "\"" + key + "\"";
    size_t p = json.find(pat);
    if (p == std::string::npos) return {};
    p = json.find(':', p + pat.size());
    if (p == std::string::npos) return {};
    ++p;
    while (p < json.size() && (json[p] == ' ' || json[p] == '\t' || json[p] == '\r' || json[p] == '\n')) ++p;
    if (p >= json.size() || json[p] != '"') return {};
    ++p;
    std::string out;
    while (p < json.size()) {
        char c = json[p++];
        if (c == '\\') {
            if (p >= json.size()) break;
            char n = json[p++];
            if (n == '"' || n == '\\' || n == '/') out.push_back(n);
            else if (n == 'n') out.push_back('\n');
            else if (n == 'r') out.push_back('\r');
            else if (n == 't') out.push_back('\t');
            else out.push_back(n);
        } else if (c == '"') {
            break;
        } else {
            out.push_back(c);
        }
    }
    return out;
}

} // namespace

std::wstring ConfigPath() {
    wchar_t appData[MAX_PATH]{};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, appData))) {
        std::wstring dir = std::wstring(appData) + L"\\MultiSeat";
        CreateDirectoryW(dir.c_str(), nullptr);
        return dir + L"\\native-ui.json";
    }
    return util::pathJoin(util::exeDir(), L"native-ui.json");
}

std::wstring ProtectString(const std::wstring& plain) {
    if (plain.empty()) return L"";
    DATA_BLOB in{};
    in.pbData = reinterpret_cast<BYTE*>(const_cast<wchar_t*>(plain.data()));
    in.cbData = static_cast<DWORD>(plain.size() * sizeof(wchar_t));
    DATA_BLOB out{};
    if (!CryptProtectData(&in, L"MultiSeatApiKey", nullptr, nullptr, nullptr, 0, &out)) return L"";
    std::vector<BYTE> bytes(out.pbData, out.pbData + out.cbData);
    LocalFree(out.pbData);
    return HexEncode(bytes);
}

std::wstring UnprotectString(const std::wstring& blobHex) {
    if (blobHex.empty()) return L"";
    std::vector<BYTE> bytes;
    if (!HexDecode(blobHex, bytes) || bytes.empty()) return L"";
    DATA_BLOB in{};
    in.pbData = bytes.data();
    in.cbData = static_cast<DWORD>(bytes.size());
    DATA_BLOB out{};
    if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, 0, &out)) return L"";
    std::wstring plain(reinterpret_cast<wchar_t*>(out.pbData), out.cbData / sizeof(wchar_t));
    LocalFree(out.pbData);
    return plain;
}

bool LoadConfig(AppConfig& cfg, std::wstring& err) {
    err.clear();
    std::wstring path = ConfigPath();
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) return true;
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        err = L"No se pudo leer la configuración.";
        return false;
    }
    std::stringstream ss;
    ss << f.rdbuf();
    std::string json = ss.str();
    std::string baseUrl = JsonGetString(json, "baseUrl");
    std::string apiKeyEnc = JsonGetString(json, "apiKeyProtected");
    std::string theme = JsonGetString(json, "themeMode");
    if (!baseUrl.empty()) cfg.baseUrl = util::toWide(baseUrl);
    if (!apiKeyEnc.empty()) cfg.apiKey = UnprotectString(util::toWide(apiKeyEnc));
    if (!theme.empty()) cfg.themeMode = util::toWide(theme);
    return true;
}

bool SaveConfig(const AppConfig& cfg, std::wstring& err) {
    err.clear();
    std::wstring path = ConfigPath();
    std::wstring dir = path.substr(0, path.find_last_of(L"\\/"));
    CreateDirectoryW(dir.c_str(), nullptr);
    std::wstring enc = ProtectString(cfg.apiKey);
    std::string json = "{\n";
    json += "  \"baseUrl\": \"" + util::jsonEscape(util::toUtf8(cfg.baseUrl)) + "\",\n";
    json += "  \"apiKeyProtected\": \"" + util::jsonEscape(util::toUtf8(enc)) + "\",\n";
    json += "  \"themeMode\": \"" + util::jsonEscape(util::toUtf8(cfg.themeMode)) + "\"\n";
    json += "}\n";
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) {
        err = L"No se pudo guardar la configuración.";
        return false;
    }
    f << json;
    return true;
}
