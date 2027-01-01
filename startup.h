#pragma once
// "Start with Windows", shared by Soup and its installer. Per user, no admin rights needed.
#include <windows.h>
#include <string>

namespace Startup {
inline const wchar_t* kRun = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
inline const wchar_t* kApproved = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\Run";   // the switch in Task Manager

inline std::wstring Command() {
    wchar_t b[1024];
    DWORD n = sizeof b;
    return RegGetValueW(HKEY_CURRENT_USER, kRun, L"Soup", RRF_RT_REG_SZ, nullptr, b, &n) == ERROR_SUCCESS ? b : L"";
}
inline bool On() {
    if (Command().empty()) return false;
    BYTE b[64];
    DWORD n = sizeof b;
    return !(RegGetValueW(HKEY_CURRENT_USER, kApproved, L"Soup", RRF_RT_REG_BINARY, nullptr, b, &n) == ERROR_SUCCESS && n && (b[0] & 1));
}
inline bool OpensWindow() { return On() && Command().find(L"--background") == std::wstring::npos; }
inline bool Set(bool on, const std::wstring& exe, bool openWindow) {
    RegDeleteKeyValueW(HKEY_CURRENT_USER, kApproved, L"Soup");
    if (!on) { LSTATUS r = RegDeleteKeyValueW(HKEY_CURRENT_USER, kRun, L"Soup"); return r == ERROR_SUCCESS || r == ERROR_FILE_NOT_FOUND; }
    std::wstring v = L"\"" + exe + L"\"" + (openWindow ? L"" : L" --background");
    return RegSetKeyValueW(HKEY_CURRENT_USER, kRun, L"Soup", REG_SZ, v.c_str(), (DWORD)(v.size() + 1) * 2) == ERROR_SUCCESS;
}
}
