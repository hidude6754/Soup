#include "common.h"
#include <shlobj.h>
#include <knownfolders.h>
#include <algorithm>
#include <condition_variable>
#include <cstdarg>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <thread>
#include <charconv>
#include <cmath>

namespace fs = std::filesystem;

std::wstring W(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring r(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), r.data(), n);
    return r;
}
std::string U8(const std::wstring& s) {
    if (s.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0, nullptr, nullptr);
    std::string r(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), r.data(), n, nullptr, nullptr);
    return r;
}
std::string HashHex(const std::string& s) {
    uint64_t h = 1469598103934665603ull;
    for (unsigned char c : s) { h ^= c; h *= 1099511628211ull; }
    char b[24];
    snprintf(b, sizeof b, "%016llx", (unsigned long long)h);
    return b;
}
std::string UrlEncode(const std::string& s) {
    std::string r;
    char b[8];
    for (unsigned char c : s) {
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') r += (char)c;
        else { snprintf(b, sizeof b, "%%%02X", c); r += b; }
    }
    return r;
}
static void AppendUtf8(std::string& r, unsigned cp) {
    if (cp < 0x80) r += (char)cp;
    else if (cp < 0x800) { r += (char)(0xC0 | cp >> 6); r += (char)(0x80 | (cp & 63)); }
    else if (cp < 0x10000) { r += (char)(0xE0 | cp >> 12); r += (char)(0x80 | (cp >> 6 & 63)); r += (char)(0x80 | (cp & 63)); }
    else if (cp < 0x110000) { r += (char)(0xF0 | cp >> 18); r += (char)(0x80 | (cp >> 12 & 63)); r += (char)(0x80 | (cp >> 6 & 63)); r += (char)(0x80 | (cp & 63)); }
}
std::string DecodeEntities(const std::string& s) {
    static const std::pair<const char*, const char*> named[] = {
        {"amp", "&"}, {"lt", "<"}, {"gt", ">"}, {"quot", "\""}, {"apos", "'"}, {"nbsp", " "}, {"ndash", "-"}, {"mdash", "-"}, {"rsquo", "'"}, {"lsquo", "'"}};
    std::string r;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] != '&') { r += s[i]; continue; }
        size_t e = s.find(';', i);
        if (e == std::string::npos || e - i > 10) { r += '&'; continue; }
        std::string k = s.substr(i + 1, e - i - 1);
        bool ok = false;
        if (k.size() > 1 && k[0] == '#') {
            unsigned cp = (k[1] == 'x' || k[1] == 'X') ? strtoul(k.c_str() + 2, nullptr, 16) : strtoul(k.c_str() + 1, nullptr, 10);
            if (cp) { AppendUtf8(r, cp); ok = true; }
        } else for (auto& n : named) if (k == n.first) { r += n.second; ok = true; break; }
        if (ok) i = e; else r += '&';
    }
    return r;
}
std::string SafeFileName(const std::string& s) {
    std::string r;
    for (unsigned char c : s) r += (c < 32 || strchr("<>:\"/\\|?*", c)) ? '-' : (char)c;
    if (r.size() > 90) { r.resize(90); while (!r.empty() && ((unsigned char)r.back() & 0x80)) r.pop_back(); }
    while (!r.empty() && (r.back() == '.' || r.back() == ' ')) r.pop_back();
    return r.empty() ? "wallpaper" : r;
}
std::string HumanSize(uint64_t n) {
    char b[32];
    if (n >= 1ull << 30) snprintf(b, sizeof b, "%.2f GB", n / 1073741824.0);
    else if (n >= 1 << 20) snprintf(b, sizeof b, "%.1f MB", n / 1048576.0);
    else snprintf(b, sizeof b, "%.0f KB", n / 1024.0);
    return b;
}
std::string HrText(HRESULT hr) {
    wchar_t* m = nullptr;
    FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, hr, 0, (LPWSTR)&m, 0, nullptr);
    char b[24];
    snprintf(b, sizeof b, "0x%08lX", (unsigned long)hr);
    std::string r = m ? U8(m) : "Error";
    if (m) LocalFree(m);
    while (!r.empty() && (r.back() == '\n' || r.back() == '\r' || r.back() == ' ')) r.pop_back();
    return r + " (" + b + ")";
}
std::string ToLower(std::string s) { for (auto& c : s) c = (char)tolower((unsigned char)c); return s; }

static std::string EnsureDir(const std::string& p) { std::error_code ec; fs::create_directories(W(p), ec); return p; }
static std::string BaseDir() {
    static std::string base = [] {
#ifdef SOUP_TEST
        wchar_t env[MAX_PATH];
        if (DWORD n = GetEnvironmentVariableW(L"SOUP_BASE", env, MAX_PATH); n && n < MAX_PATH) return U8(env);
#endif
        PWSTR p = nullptr;
        std::wstring b = L".";
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Videos, 0, nullptr, &p))) b = p;
        CoTaskMemFree(p);
        return U8(b);
    }();
    return base;
}
static std::string OldDir() { return BaseDir() + "\\Wallpaper X"; }
std::string DataDir() {
    static std::string dir = [] {
        std::string now = BaseDir() + "\\Soup";
        // The app used to be called Wallpaper X: bring its library along. If the folder is busy, keep using it.
        if (GetFileAttributesW(W(now).c_str()) == INVALID_FILE_ATTRIBUTES && GetFileAttributesW(W(OldDir()).c_str()) != INVALID_FILE_ATTRIBUTES &&
            !MoveFileW(W(OldDir()).c_str(), W(now).c_str())) return OldDir();
        return EnsureDir(now);
    }();
    return dir;
}
std::string MovedPath(const std::string& p) {
    std::string old = OldDir() + "\\";
    return DataDir() + "\\" != old && p.rfind(old, 0) == 0 ? DataDir() + "\\" + p.substr(old.size()) : p;
}
std::string CacheDir() { static std::string d = EnsureDir(DataDir() + "\\cache"); return d; }
std::string MediaDir() { static std::string d = EnsureDir(DataDir() + "\\wallpapers"); return d; }
bool FileExists(const std::string& p) { DWORD a = GetFileAttributesW(W(p).c_str()); return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY); }
uint64_t FileSize(const std::string& p) { std::error_code ec; auto n = fs::file_size(W(p), ec); return ec ? 0 : n; }
bool ReadFile(const std::string& path, std::string& out) {
    FILE* f = _wfopen(W(path).c_str(), L"rb");
    if (!f) return false;
    out.clear();
    char buf[65536];
    for (size_t n; (n = fread(buf, 1, sizeof buf, f)) > 0;) out.append(buf, n);
    fclose(f);
    return true;
}
bool WriteFileAtomic(const std::string& path, const std::string& data) {
    std::wstring tmp = W(path) + L"." + std::to_wstring(GetCurrentThreadId()) + L".tmp";
    FILE* f = _wfopen(tmp.c_str(), L"wb");
    if (!f) return false;
    bool ok = fwrite(data.data(), 1, data.size(), f) == data.size();
    ok = fclose(f) == 0 && ok;
    if (ok) ok = MoveFileExW(tmp.c_str(), W(path).c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
    if (!ok) DeleteFileW(tmp.c_str());
    return ok;
}
void TrimCache(uint64_t maxBytes) {
    struct F { fs::path p; uint64_t n; fs::file_time_type t; };
    std::vector<F> v;
    uint64_t total = 0;
    std::error_code ec;
    for (auto& e : fs::directory_iterator(W(CacheDir()), ec)) {
        std::error_code e2;
        if (!e.is_regular_file(e2)) continue;
        F f{e.path(), e.file_size(e2), e.last_write_time(e2)};
        total += f.n;
        v.push_back(f);
    }
    if (total <= maxBytes) return;
    std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.t < b.t; });
    for (auto& f : v) {
        if (total <= maxBytes * 3 / 4) break;
        if (fs::remove(f.p, ec)) total -= f.n;
    }
}
void Log(const char* fmt, ...) {
    static std::mutex m;
    static FILE* f = _wfopen(W(DataDir() + "\\log.txt").c_str(), L"w");
    if (!f) return;
    std::lock_guard l(m);
    SYSTEMTIME t;
    GetLocalTime(&t);
    fprintf(f, "%02d:%02d:%02d.%03d ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    va_list a;
    va_start(a, fmt);
    vfprintf(f, fmt, a);
    va_end(a);
    fputc('\n', f);
    fflush(f);
}
double Now() {
    static LARGE_INTEGER fr = [] { LARGE_INTEGER x; QueryPerformanceFrequency(&x); return x; }();
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart / fr.QuadPart;
}

// --- json -------------------------------------------------------------
const Json& Json::operator[](const char* key) const {
    static const Json none;
    for (auto& kv : o) if (kv.first == key) return kv.second;
    return none;
}
static void DumpStr(const std::string& s, std::string& r) {
    r += '"';
    char b[8];
    for (unsigned char c : s) {
        if (c == '"') r += "\\\""; else if (c == '\\') r += "\\\\"; else if (c == '\n') r += "\\n"; else if (c == '\r') r += "\\r"; else if (c == '\t') r += "\\t";
        else if (c < 32) { snprintf(b, sizeof b, "\\u%04x", c); r += b; }
        else r += (char)c;
    }
    r += '"';
}
static void DumpTo(const Json& j, std::string& r, int ind) {
    std::string pad((ind + 1) * 2, ' '), end(ind * 2, ' ');
    switch (j.type) {
    case Json::Null: r += "null"; break;
    case Json::Bool: r += j.b ? "true" : "false"; break;
    case Json::Num: { char b[40]; auto q = std::to_chars(b, b + 40, std::isfinite(j.n) ? j.n : 0.0); r.append(b, q.ptr); break; }
    case Json::Str: DumpStr(j.s, r); break;
    case Json::Arr:
        r += '[';
        for (size_t i = 0; i < j.a.size(); i++) { r += i ? ",\n" : "\n"; r += pad; DumpTo(j.a[i], r, ind + 1); }
        r += "\n" + end + "]";
        break;
    case Json::Obj:
        r += '{';
        for (size_t i = 0; i < j.o.size(); i++) { r += i ? ",\n" : "\n"; r += pad; DumpStr(j.o[i].first, r); r += ": "; DumpTo(j.o[i].second, r, ind + 1); }
        r += "\n" + end + "}";
        break;
    }
}
std::string Json::Dump() const { std::string r; DumpTo(*this, r, 0); return r; }

namespace {
struct Parser {
    const char *p, *e;
    int depth = 0;
    void ws() { while (p < e && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')) p++; }
    bool lit(const char* s) { size_t n = strlen(s); if ((size_t)(e - p) < n || memcmp(p, s, n)) return false; p += n; return true; }
    bool hex4(unsigned& v) {
        if (e - p < 4) return false;
        v = 0;
        for (int i = 0; i < 4; i++) { char c = *p++; v <<= 4; if (c >= '0' && c <= '9') v |= c - '0'; else if ((c | 32) >= 'a' && (c | 32) <= 'f') v |= (c | 32) - 'a' + 10; else return false; }
        return true;
    }
    bool str(std::string& r) {
        if (p >= e || *p != '"') return false;
        p++;
        while (p < e && *p != '"') {
            if (*p != '\\') { r += *p++; continue; }
            if (++p >= e) return false;
            char c = *p++;
            switch (c) {
            case 'n': r += '\n'; break; case 't': r += '\t'; break; case 'r': r += '\r'; break; case 'b': r += '\b'; break; case 'f': r += '\f'; break;
            case 'u': {
                unsigned u, v;
                if (!hex4(u)) return false;
                if (u >= 0xD800 && u < 0xDC00 && e - p >= 6 && p[0] == '\\' && p[1] == 'u') { p += 2; if (!hex4(v)) return false; u = 0x10000 + ((u - 0xD800) << 10) + (v - 0xDC00); }
                AppendUtf8(r, u);
                break;
            }
            default: r += c;
            }
        }
        if (p >= e) return false;
        p++;
        return true;
    }
    bool val(Json& j) {
        if (++depth > 64) return false;
        struct D { int& d; ~D() { d--; } } d{depth};
        ws();
        if (p >= e) return false;
        if (*p == '{') {
            p++; j.type = Json::Obj; ws();
            if (p < e && *p == '}') { p++; return true; }
            for (;;) {
                ws(); std::string k; Json v;
                if (!str(k)) return false;
                ws(); if (p >= e || *p++ != ':') return false;
                if (!val(v)) return false;
                j.o.emplace_back(std::move(k), std::move(v));
                ws(); if (p >= e) return false;
                if (*p == ',') { p++; continue; }
                return *p++ == '}';
            }
        }
        if (*p == '[') {
            p++; j.type = Json::Arr; ws();
            if (p < e && *p == ']') { p++; return true; }
            for (;;) {
                Json v;
                if (!val(v)) return false;
                j.a.push_back(std::move(v));
                ws(); if (p >= e) return false;
                if (*p == ',') { p++; continue; }
                return *p++ == ']';
            }
        }
        if (*p == '"') { j.type = Json::Str; return str(j.s); }
        if (lit("true")) { j = Json(true); return true; }
        if (lit("false")) { j = Json(false); return true; }
        if (lit("null")) return true;
        j.type = Json::Num;
        auto q = std::from_chars(p, e, j.n);
        if (q.ec != std::errc()) return false;
        p = q.ptr;
        return true;
    }
};
}
bool Json::Parse(const std::string& t, Json& out) { Parser p{t.data(), t.data() + t.size()}; out = Json(); return p.val(out); }

// --- background work --------------------------------------------------
static std::mutex s_pm, s_um;
static std::condition_variable s_cv;
static std::deque<std::function<void()>> s_jobs, s_ui;
static std::vector<std::thread> s_threads;
HANDLE g_uiWake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
std::atomic<bool> g_quitting{false};

void PoolStart(int n) {
    for (int i = 0; i < n; i++) s_threads.emplace_back([] {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        for (;;) {
            std::function<void()> fn;
            {
                std::unique_lock l(s_pm);
                s_cv.wait(l, [] { return g_quitting || !s_jobs.empty(); });
                if (g_quitting) break;
                fn = std::move(s_jobs.front());
                s_jobs.pop_front();
            }
            fn();
        }
        CoUninitialize();
    });
}
void PoolStop() {
    { std::lock_guard l(s_pm); g_quitting = true; }
    s_cv.notify_all();
    for (auto& t : s_threads) t.join();
    s_threads.clear();
}
void PoolPost(std::function<void()> fn) { { std::lock_guard l(s_pm); s_jobs.push_back(std::move(fn)); } s_cv.notify_one(); }
void UiPost(std::function<void()> fn) { { std::lock_guard l(s_um); s_ui.push_back(std::move(fn)); } SetEvent(g_uiWake); }
void UiDrain() {
    std::deque<std::function<void()>> q;
    { std::lock_guard l(s_um); q.swap(s_ui); }
    for (auto& f : q) f();
}