#include "api.h"
#include "util.h"
#include <algorithm>
#include <cctype>

namespace {
std::wstring BuildUrl(const ApiConfig& cfg, const std::wstring& path) {
    std::wstring base = cfg.baseUrl;
    while (!base.empty() && (base.back()==L'/' )) base.pop_back();
    std::wstring p = path;
    if (p.empty() || p.front()!='/') p = L"/" + p;
    // Ensure /api prefix if caller passed /system/health style? we expect /api/...
    if (p.rfind(L"/api/", 0) != 0) {
        if (p == L"/api") { /*noop*/ }
        else p = L"/api" + p;
    }
    return base + p;
}

ApiResult FromHttp(const HttpResponse& r) {
    ApiResult a;
    a.status = r.status;
    a.body = r.body;
    a.ok = r.ok();
    if (!r.error.empty()) a.error = r.error;
    else if (!a.ok) a.error = util::toWide("HTTP " + std::to_string(r.status));
    return a;
}

void SkipWs(const std::string& s, size_t& i) { while (i < s.size() && (s[i]==' '||s[i]=='\n'||s[i]=='\r'||s[i]=='\t')) i++; }

std::string ParseString(const std::string& s, size_t& i) {
    std::string out;
    if (i >= s.size() || s[i] != '"') return out;
    i++;
    while (i < s.size()) {
        char c = s[i++];
        if (c == '"') break;
        if (c == '\\') {
            if (i >= s.size()) break;
            char n = s[i++];
            switch (n) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    // minimal unicode escape handling: parse 4 hex digits, emit UTF-8 for BMP
                    if (i + 4 <= s.size()) {
                        unsigned code = 0;
                        for (int k=0;k<4;k++) { char h=s[i++]; code <<= 4; if(h>='0'&&h<='9') code|=(h-'0'); else if(h>='a'&&h<='f') code|=(h-'a'+10); else if(h>='A'&&h<='F') code|=(h-'A'+10); }
                        if (code < 0x80) out.push_back((char)code);
                        else if (code < 0x800) { out.push_back((char)(0xC0 | (code>>6))); out.push_back((char)(0x80 | (code&0x3F))); }
                        else { out.push_back((char)(0xE0 | (code>>12))); out.push_back((char)(0x80 | ((code>>6)&0x3F))); out.push_back((char)(0x80 | (code&0x3F))); }
                    }
                    break;
                }
                default: out.push_back(n); break;
            }
        } else {
            out.push_back(c);
        }
    }
    return out;
}

bool FindKey(const std::string& s, const std::string& key, size_t& pos) {
    std::string pat = "\"" + key + "\"";
    size_t p = s.find(pat);
    if (p == std::string::npos) return false;
    p = s.find(':', p + pat.size());
    if (p == std::string::npos) return false;
    p++; SkipWs(s, p);
    pos = p;
    return true;
}

std::string ExtractValueToken(const std::string& s, size_t p) {
    if (p >= s.size()) return {};
    if (s[p] == '"') { size_t i=p; return ParseString(s,i); }
    if (s[p] == '{' || s[p] == '[') {
        int depth = 0; bool inStr=false; bool esc=false;
        size_t i=p;
        for (; i < s.size(); i++) {
            char c=s[i];
            if (inStr) { if (esc) esc=false; else if (c=='\\') esc=true; else if (c=='"') inStr=false; continue; }
            if (c=='"') { inStr=true; continue; }
            if (c=='{'||c=='[') depth++;
            else if (c=='}'||c==']') { depth--; if(depth==0){ i++; break; } }
        }
        return s.substr(p, i-p);
    }
    // primitive
    size_t i=p;
    while (i < s.size() && s[i]!=',' && s[i]!='}' && s[i]!=']' && s[i]!='\n' && s[i]!='') i++;
    return util::trim(s.substr(p, i-p));
}

std::vector<std::string> SplitTopLevelObjects(const std::string& arr) {
    std::vector<std::string> out;
    size_t i = 0; SkipWs(arr,i);
    if (i>=arr.size() || arr[i] != '[') return out;
    i++;
    while (i < arr.size()) {
        SkipWs(arr,i);
        if (i>=arr.size()) break;
        if (arr[i] == ']') break;
        if (arr[i] == ',') { i++; continue; }
        if (arr[i] == '{') {
            int depth=0; bool inStr=false; bool esc=false; size_t start=i;
            for (; i < arr.size(); i++) {
                char c=arr[i];
                if (inStr) { if (esc) esc=false; else if(c=='\\') esc=true; else if(c=='"') inStr=false; continue; }
                if (c=='"') { inStr=true; continue; }
                if (c=='{') depth++;
                else if (c=='}') { depth--; if(depth==0){ i++; out.push_back(arr.substr(start, i-start)); break; } }
            }
        } else {
            // primitive
            size_t start=i;
            while (i < arr.size() && arr[i]!=',' && arr[i]!=']') i++;
            out.push_back(util::trim(arr.substr(start,i-start)));
        }
    }
    return out;
}
} // namespace

namespace api {

ApiResult Get(const ApiConfig& cfg, const std::wstring& path, int timeoutMs) {
    HttpRequest req; req.method = L"GET"; req.url = BuildUrl(cfg, path); req.apiKey = cfg.apiKey; req.timeoutMs = timeoutMs;
    return FromHttp(HttpSend(req));
}
ApiResult Post(const ApiConfig& cfg, const std::wstring& path, const std::string& body, int timeoutMs) {
    HttpRequest req; req.method = L"POST"; req.url = BuildUrl(cfg, path); req.apiKey = cfg.apiKey; req.body = body; req.timeoutMs = timeoutMs;
    return FromHttp(HttpSend(req));
}
ApiResult Put(const ApiConfig& cfg, const std::wstring& path, const std::string& body, int timeoutMs) {
    HttpRequest req; req.method = L"PUT"; req.url = BuildUrl(cfg, path); req.apiKey = cfg.apiKey; req.body = body; req.timeoutMs = timeoutMs;
    return FromHttp(HttpSend(req));
}
ApiResult Del(const ApiConfig& cfg, const std::wstring& path, int timeoutMs) {
    HttpRequest req; req.method = L"DELETE"; req.url = BuildUrl(cfg, path); req.apiKey = cfg.apiKey; req.timeoutMs = timeoutMs;
    return FromHttp(HttpSend(req));
}

HealthStatus CheckHealth(const ApiConfig& cfg, int timeoutMs) {
    HealthStatus hs;
    auto r = Get(cfg, L"/api/system/health", timeoutMs);
    hs.status = r.status;
    hs.body = r.body;
    hs.error = r.error;
    // Any HTTP status means the backend answered (401 included: it is alive but key-gated).
    hs.reachable = r.status > 0;
    if (!hs.reachable && hs.error.empty()) hs.error = L"Sin respuesta del backend";
    return hs;
}

std::string JsonGetString(const std::string& json, const std::string& key) {
    size_t p=0; if (!FindKey(json, key, p)) return {};
    if (p < json.size() && json[p] == '"') { size_t i=p; return ParseString(json,i); }
    return {};
}
int JsonGetInt(const std::string& json, const std::string& key, int def) {
    size_t p=0; if (!FindKey(json, key, p)) return def;
    std::string tok = ExtractValueToken(json, p);
    if (tok.empty() || tok=="null") return def;
    try { return std::stoi(tok); } catch(...) { return def; }
}
bool JsonGetBool(const std::string& json, const std::string& key, bool def) {
    size_t p=0; if (!FindKey(json, key, p)) return def;
    std::string tok = ExtractValueToken(json, p);
    if (tok == "true") return true;
    if (tok == "false") return false;
    return def;
}
std::string JsonExtractObject(const std::string& json, const std::string& key) {
    size_t p=0; if (!FindKey(json, key, p)) return {};
    return ExtractValueToken(json, p);
}
std::vector<std::string> JsonGetStringArray(const std::string& json, const std::string& key) {
    std::vector<std::string> out;
    size_t p=0; if (!FindKey(json, key, p)) return out;
    std::string arr = ExtractValueToken(json, p);
    auto objs = SplitTopLevelObjects(arr);
    for (auto &o: objs) {
        if (!o.empty() && o.front()=='"') { size_t i=0; out.push_back(ParseString(o,i)); }
        else out.push_back(o);
    }
    return out;
}

std::vector<SeatInfo> ParseSeats(const std::string& json) {
    std::vector<SeatInfo> out;
    for (auto &obj : SplitTopLevelObjects(json)) {
        SeatInfo s;
        s.id = JsonGetString(obj, "id");
        s.accountName = JsonGetString(obj, "accountName");
        s.status = JsonGetString(obj, "status");
        if (s.status.empty()) {
            static const wchar_t* names[] = {L"Idle", L"Provisioning", L"Configuring", L"Connecting",
                                            L"Ready", L"Streaming", L"TearingDown", L"Error"};
            int code = JsonGetInt(obj, "status", -1);
            if (code >= 0 && code < static_cast<int>(sizeof(names) / sizeof(names[0]))) {
                s.status = util::toUtf8(names[code]);
            }
        }
        s.portBase = JsonGetInt(obj, "portBase", 0);
        s.sessionId = JsonGetInt(obj, "sessionId", 0);
        s.width = JsonGetInt(obj, "width", 0);
        s.height = JsonGetInt(obj, "height", 0);
        s.fps = JsonGetInt(obj, "fps", 0);
        s.apolloPid = JsonGetInt(obj, "apolloProcessId", 0);
        s.autoStart = JsonGetBool(obj, "autoStart", false);
        s.nvencPreset = JsonGetString(obj, "nvencPreset");
        if (!s.id.empty() || !s.accountName.empty()) out.push_back(std::move(s));
    }
    return out;
}

std::vector<AccountInfo> ParseAccounts(const std::string& json) {
    std::vector<AccountInfo> out;
    for (auto &obj : SplitTopLevelObjects(json)) {
        AccountInfo a;
        a.username = JsonGetString(obj, "username");
        a.sid = JsonGetString(obj, "sid");
        a.isManaged = JsonGetBool(obj, "isManaged", false);
        a.createdAt = JsonGetString(obj, "createdAt");
        if (!a.username.empty()) out.push_back(std::move(a));
    }
    return out;
}

std::vector<ControllerInfo> ParseControllers(const std::string& json) {
    std::vector<ControllerInfo> out;
    for (auto &obj : SplitTopLevelObjects(json)) {
        ControllerInfo c;
        c.xinputIndex = JsonGetInt(obj, "xInputIndex", -1);
        c.assignedSeatId = JsonGetString(obj, "assignedSeatId");
        c.assignedSeatName = JsonGetString(obj, "assignedSeatName");
        if (c.xinputIndex >= 0) out.push_back(std::move(c));
    }
    return out;
}

SystemStatus ParseSystemStatus(const std::string& json) {
    SystemStatus s;
    s.raw = json;
    s.ok = !json.empty();
    s.version = JsonGetString(json, "serviceVersion");
    if (s.version.empty()) s.version = JsonGetString(json, "version");
    s.seatCount = JsonGetInt(json, "maxSeats", 0);
    s.activeSeats = JsonGetInt(json, "activeSeats", 0);
    return s;
}

std::string PrettyJson(const std::string& json) {
    // very small pretty-printer
    std::string out; out.reserve(json.size()*2);
    int indent = 0; bool inStr=false; bool esc=false;
    for (size_t i=0;i<json.size();i++) {
        char c=json[i];
        if (inStr) {
            out.push_back(c);
            if (esc) esc=false;
            else if (c=='\\') esc=true;
            else if (c=='"') inStr=false;
            continue;
        }
        switch (c) {
            case '"': inStr=true; out.push_back(c); break;
            case '{': case '[':
                out.push_back(c);
                // look ahead for empty
                {
                    size_t j=i+1; while(j<json.size() && (json[j]==' '||json[j]=='\n'||json[j]=='\r'||json[j]=='\t')) j++;
                    if (j<json.size() && (json[j]=='}' || json[j]==']')) { /* empty */ }
                    else { out.push_back('\n'); indent++; out.append(indent*2,' '); }
                }
                break;
            case '}': case ']':
                {
                    // if previous non-space was not { [
                    bool empty = false;
                    // check out tail
                    size_t k=out.size(); while(k>0 && (out[k-1]==' '||out[k-1]=='\n'||out[k-1]=='\r'||out[k-1]=='\t')) k--;
                    if (k>0 && (out[k-1]=='{'||out[k-1]=='[')) empty=true;
                    if (!empty) { out.push_back('\n'); indent = std::max(0, indent-1); out.append(indent*2,' '); }
                }
                out.push_back(c);
                break;
            case ',': out.push_back(c); out.push_back('\n'); out.append(indent*2,' '); break;
            case ':': out.push_back(':'); out.push_back(' '); break;
            case ' ': case '\n': case '\r': case '\t': break;
            default: out.push_back(c); break;
        }
    }
    return out;
}

std::wstring StatusText(int code) {
    switch(code) {
        case 0: return L"Sin conexión";
        case 200: return L"200 OK";
        case 201: return L"201 Creado";
        case 202: return L"202 Aceptado";
        case 204: return L"204 Sin contenido";
        case 400: return L"400 Solicitud inválida";
        case 401: return L"401 No autorizado";
        case 403: return L"403 Prohibido";
        case 404: return L"404 No encontrado";
        case 409: return L"409 Conflicto";
        case 429: return L"429 Demasiadas solicitudes";
        case 500: return L"500 Error del servidor";
        default: return std::to_wstring(code);
    }
}

} // namespace api
