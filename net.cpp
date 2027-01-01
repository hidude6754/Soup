#include "net.h"
#include <winhttp.h>
#include <cstdio>

namespace {
struct Handle {
    HINTERNET h = nullptr;
    Handle(HINTERNET x) : h(x) {}
    ~Handle() { if (h) WinHttpCloseHandle(h); }
    operator HINTERNET() const { return h; }
};
HINTERNET Session() {
    static HINTERNET s = [] {
        HINTERNET h = WinHttpOpen(L"Soup/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0);
        DWORD v = WINHTTP_DECOMPRESSION_FLAG_ALL;
        WinHttpSetOption(h, WINHTTP_OPTION_DECOMPRESSION, &v, sizeof v);
        WinHttpSetTimeouts(h, 8000, 8000, 15000, 30000);
        return h;
    }();
    return s;
}
std::wstring Header(HINTERNET r, DWORD q) {
    DWORD n = 0;
    WinHttpQueryHeaders(r, q, WINHTTP_HEADER_NAME_BY_INDEX, nullptr, &n, WINHTTP_NO_HEADER_INDEX);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || !n) return {};
    std::wstring s(n / 2, 0);
    if (!WinHttpQueryHeaders(r, q, WINHTTP_HEADER_NAME_BY_INDEX, s.data(), &n, WINHTTP_NO_HEADER_INDEX)) return {};
    s.resize(n / 2);
    return s;
}
std::string NetError(DWORD e) {
    switch (e) {
    case ERROR_WINHTTP_NAME_NOT_RESOLVED: case ERROR_WINHTTP_CANNOT_CONNECT: return "Can't reach the site. Check your internet connection.";
    case ERROR_WINHTTP_TIMEOUT: return "The site took too long to answer.";
    case ERROR_WINHTTP_SECURE_FAILURE: return "The site's security certificate was rejected.";
    default: return "Connection failed (" + std::to_string(e) + ").";
    }
}
}

bool HttpRequest(const std::string& url, HttpInfo& info, const std::function<bool(const char*, size_t)>& sink) {
    std::wstring wu = W(url);
    URL_COMPONENTS c{};
    c.dwStructSize = sizeof c;
    c.dwHostNameLength = c.dwUrlPathLength = c.dwExtraInfoLength = (DWORD)-1;
    if (!WinHttpCrackUrl(wu.c_str(), 0, 0, &c)) { info.error = "That isn't a valid web address."; return false; }
    std::wstring host(c.lpszHostName, c.dwHostNameLength), path(c.lpszUrlPath, c.dwUrlPathLength);
    path.append(c.lpszExtraInfo, c.dwExtraInfoLength);
    if (size_t h = path.find(L'#'); h != std::wstring::npos) path.resize(h);
    if (path.empty()) path = L"/";

    auto fail = [&] { info.error = NetError(GetLastError()); return false; };
    Handle con = WinHttpConnect(Session(), host.c_str(), c.nPort, 0);
    if (!con) return fail();
    Handle req = WinHttpOpenRequest(con, L"GET", path.c_str(), nullptr, nullptr, nullptr, c.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0);
    if (!req) return fail();
    if (!WinHttpSendRequest(req, nullptr, 0, nullptr, 0, 0, 0) || !WinHttpReceiveResponse(req, nullptr)) return fail();

    DWORD st = 0, n = sizeof st;
    WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &st, &n, nullptr);
    info.status = (int)st;
    info.contentType = ToLower(U8(Header(req, WINHTTP_QUERY_CONTENT_TYPE)));
    info.length = _wcstoui64(Header(req, WINHTTP_QUERY_CONTENT_LENGTH).c_str(), nullptr, 10);
    std::string cd = U8(Header(req, WINHTTP_QUERY_CONTENT_DISPOSITION));
    if (size_t f = cd.find("filename=\""); f != std::string::npos) info.fileName = cd.substr(f + 10, cd.find('"', f + 10) - f - 10);
    wchar_t fu[4096];
    n = sizeof fu;
    if (WinHttpQueryOption(req, WINHTTP_OPTION_URL, fu, &n)) info.finalUrl = U8(fu);
    if (st != 200) {
        info.error = st == 404 ? "Not found on the site (404)." : st == 429 ? "The site asked us to slow down. Try again in a minute." : st == 403 ? "The site refused the request (403)." : "The site returned an error (" + std::to_string(st) + ").";
        return false;
    }
    std::vector<char> buf(1 << 17);
    for (;;) {
        DWORD got = 0;
        if (!WinHttpReadData(req, buf.data(), (DWORD)buf.size(), &got)) return fail();
        if (!got) return true;
        if (g_quitting || !sink(buf.data(), got)) { info.error = "Cancelled"; return false; }
    }
}
bool HttpGet(const std::string& url, std::string& body, HttpInfo& info) {
    body.clear();
    return HttpRequest(url, info, [&](const char* p, size_t n) { body.append(p, n); return body.size() < (64u << 20); });
}
bool HttpDownload(const std::string& url, const std::string& path, HttpInfo& info, const std::function<bool(uint64_t, uint64_t)>& progress) {
    std::wstring part = W(path) + L"." + std::to_wstring(GetCurrentThreadId()) + L".part";
    FILE* f = nullptr;
    uint64_t got = 0;
    bool diskOk = true;
    bool ok = HttpRequest(url, info, [&](const char* p, size_t n) {
        if (!f) {
            if (info.contentType.rfind("text/html", 0) == 0) { diskOk = false; info.error = ""; return false; }
            f = _wfopen(part.c_str(), L"wb");
        }
        if (!f || fwrite(p, 1, n, f) != n) { diskOk = false; return false; }
        got += n;
        return !progress || progress(got, info.length);
    });
    if (f) ok = fclose(f) == 0 && ok;
    if (!diskOk) info.error = info.contentType.rfind("text/html", 0) == 0 ? "That link opens a web page, not a wallpaper file." : "Couldn't write the file. Is the disk full?";
    if (ok && info.length && got != info.length) { ok = false; info.error = "The download was cut off."; }
    if (ok && !got) { ok = false; info.error = "The file was empty."; }
    if (ok && !MoveFileExW(part.c_str(), W(path).c_str(), MOVEFILE_REPLACE_EXISTING)) { ok = false; info.error = "Couldn't save the file (is it in use?)."; }
    if (!ok) DeleteFileW(part.c_str());
    return ok;
}