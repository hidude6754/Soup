// Soup's installer and uninstaller. One source, two programs: define SOUP_UNINSTALL for the second.
// Installs for the current user only, so Windows never asks for an administrator.
//   SoupSetup.exe /S [/D=folder] [/STARTUP=0|1] [/DESKTOP=0|1]     Uninstall.exe /S
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef IMGUI_DEFINE_MATH_OPERATORS
#define IMGUI_DEFINE_MATH_OPERATORS
#endif
#include <windows.h>
#include <d3d11.h>
#include <dwmapi.h>
#include <dxgi1_3.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <windowsx.h>
#include <wrl/client.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "imgui.h"
#include "imgui_internal.h"
#include "imgui_impl_dx11.h"
#include "imgui_impl_win32.h"
#include "startup.h"
#include "version.h"
using Microsoft::WRL::ComPtr;
extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

static const wchar_t* kUninst = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\Soup";

// --- helpers ------------------------------------------------------------
static std::string U8(const std::wstring& s) {
    std::string o(WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0, nullptr, nullptr), 0);
    WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), o.data(), (int)o.size(), nullptr, nullptr);
    return o;
}
static std::wstring Known(REFKNOWNFOLDERID id) { PWSTR p = nullptr; std::wstring r; if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &p))) r = p; CoTaskMemFree(p); return r; }
static bool Exists(const std::wstring& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }
static std::wstring RegStr(const wchar_t* key, const wchar_t* name) { wchar_t b[1024]; DWORD n = sizeof b; return RegGetValueW(HKEY_CURRENT_USER, key, name, RRF_RT_REG_SZ, nullptr, b, &n) == ERROR_SUCCESS ? b : L""; }
static std::wstring StartLink() { return Known(FOLDERID_Programs) + L"\\Soup.lnk"; }
static std::wstring DeskLink() { return Known(FOLDERID_Desktop) + L"\\Soup.lnk"; }
static std::string WinError(DWORD e) {
    wchar_t b[300] = L"";
    FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, e, 0, b, 300, nullptr);
    std::string s = U8(b);
    while (!s.empty() && (unsigned char)s.back() <= 32) s.pop_back();
    return s;
}

// --- state shared with the worker -------------------------------------------
enum Step { Ask, Working, Done, Failed };
static std::atomic<int> step{Ask};
static std::atomic<float> progress{0};
static std::mutex errM;
static std::string errText;
static std::wstring dir;
static bool existing = false;
static bool Fail(const std::string& s) { std::lock_guard l(errM); errText = s; return false; }

// Ask any running Soup to close; older versions that don't understand are ended.
static bool CloseSoup() {
    UINT quitMsg = RegisterWindowMessageW(L"Soup.Quit");
    for (int tries = 0; tries < 4; tries++) {
        HWND w = nullptr;
        bool any = false;
        while ((w = FindWindowExW(nullptr, w, L"SoupMain", nullptr))) {
            DWORD pid = 0;
            GetWindowThreadProcessId(w, &pid);
            HANDLE p = OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
            if (!p) continue;
            wchar_t path[MAX_PATH] = L"";
            DWORD n = MAX_PATH;
            QueryFullProcessImageNameW(p, 0, path, &n);
            bool ours = !_wcsicmp(PathFindFileNameW(path), L"Soup.exe");
            if (ours) {
                any = true;
                PostMessageW(w, quitMsg, 0, 0);
                if (WaitForSingleObject(p, 6000) != WAIT_OBJECT_0) { TerminateProcess(p, 0); WaitForSingleObject(p, 3000); }
            }
            CloseHandle(p);
            if (ours) break;                    // that window is gone, so start the search again
        }
        if (!any) return true;
    }
    return !FindWindowW(L"SoupMain", nullptr);
}

#ifndef SOUP_UNINSTALL
static bool optStartup = true, optDesktop = true;

static bool WriteResource(const wchar_t* name, const std::wstring& to, float from, float upto) {
    HRSRC r = FindResourceW(nullptr, name, (LPCWSTR)RT_RCDATA);
    if (!r) return Fail("This setup file is incomplete. Download it again.");
    const char* data = (const char*)LockResource(LoadResource(nullptr, r));
    DWORD size = SizeofResource(nullptr, r);
    std::wstring tmp = to + L".new";
    HANDLE f = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return Fail("Can't write to this folder. " + WinError(GetLastError()));
    bool ok = true;
    DWORD err = 0;
    for (DWORD at = 0; ok && at < size;) {
        DWORD n = 0;
        if (!WriteFile(f, data + at, std::min(size - at, (DWORD)262144), &n, nullptr) || !n) { ok = false; err = GetLastError(); }
        at += n;
        progress = from + (upto - from) * ((float)at / size);
    }
    CloseHandle(f);
    // Swap in one step, so a failed update never leaves half a program. Virus scanners may hold the old file briefly.
    for (int i = 0; ok && i < 24; i++) {
        if (MoveFileExW(tmp.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING)) return true;
        err = GetLastError();
        Sleep(250);
    }
    DeleteFileW(tmp.c_str());
    return Fail("Soup could not be copied. " + WinError(err));
}
static bool MakeLink(const std::wstring& link, const std::wstring& exe) {
    ComPtr<IShellLinkW> s;
    ComPtr<IPersistFile> f;
    return SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&s))) && SUCCEEDED(s->SetPath(exe.c_str())) &&
           SUCCEEDED(s->SetWorkingDirectory(dir.c_str())) && SUCCEEDED(s->SetDescription(L"Moving wallpapers")) && SUCCEEDED(s.As(&f)) && SUCCEEDED(f->Save(link.c_str(), TRUE));
}
static bool RunWork() {
    progress = 0.02f;
    if (int e = SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr); e != ERROR_SUCCESS && e != ERROR_ALREADY_EXISTS && e != ERROR_FILE_EXISTS) return Fail("Can't create this folder. " + WinError(e));
    if (!CloseSoup()) return Fail("Soup is still running. Quit it from the icon next to the clock, then try again.");
    std::wstring exe = dir + L"\\Soup.exe", un = dir + L"\\Uninstall.exe";
    if (!WriteResource(L"APP", exe, .05f, .75f) || !WriteResource(L"REMOVER", un, .75f, .9f)) return false;
    if (!MakeLink(StartLink(), exe)) return Fail("The Start menu shortcut could not be created.");
    if (optDesktop) MakeLink(DeskLink(), exe); else DeleteFileW(DeskLink().c_str());
    bool window = Startup::OpensWindow();
    if (!Startup::Set(optStartup, exe, window)) return Fail("Windows refused the startup setting.");
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kUninst, 0, nullptr, 0, KEY_WRITE, nullptr, &k, nullptr)) return Fail("Soup could not be added to your installed apps.");
    auto str = [&](const wchar_t* n, const std::wstring& v) { RegSetValueExW(k, n, 0, REG_SZ, (const BYTE*)v.c_str(), (DWORD)(v.size() + 1) * 2); };
    auto num = [&](const wchar_t* n, DWORD v) { RegSetValueExW(k, n, 0, REG_DWORD, (const BYTE*)&v, 4); };
    std::string ver = SOUP_VERSION;
    str(L"DisplayName", L"Soup");
    str(L"DisplayVersion", std::wstring(ver.begin(), ver.end()));
    str(L"Publisher", L"Soup");
    str(L"DisplayIcon", exe + L",0");
    str(L"InstallLocation", dir);
    str(L"UninstallString", L"\"" + un + L"\"");
    str(L"QuietUninstallString", L"\"" + un + L"\" /S");
    DWORD kb = 0;
    for (auto& p : {exe, un}) { WIN32_FILE_ATTRIBUTE_DATA a; if (GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &a)) kb += a.nFileSizeLow / 1024; }
    num(L"EstimatedSize", kb);
    num(L"NoModify", 1);
    num(L"NoRepair", 1);
    RegCloseKey(k);
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    progress = 1;
    return true;
}
#else
static bool optData = false;
static std::wstring DataFolder() { return Known(FOLDERID_Videos) + L"\\Soup"; }
static std::wstring Self() { wchar_t b[MAX_PATH]; GetModuleFileNameW(nullptr, b, MAX_PATH); return b; }

static bool RunWork() {
    progress = .1f;
    // Only ever touches the folder the installer registered, wherever this program was started from.
    if (!existing) return Fail("Soup is not installed on this account.");
    if (!CloseSoup()) return Fail("Soup is still running. Quit it from the icon next to the clock, then try again.");
    progress = .4f;
    std::wstring exe = dir + L"\\Soup.exe", un = dir + L"\\Uninstall.exe";
    DWORD err = 0;
    for (int i = 0; i < 24 && Exists(exe); i++) { if (DeleteFileW(exe.c_str())) break; err = GetLastError(); Sleep(250); }
    if (Exists(exe)) return Fail("Soup.exe could not be removed. " + WinError(err));
    if (_wcsicmp(Self().c_str(), un.c_str())) DeleteFileW(un.c_str());
    DeleteFileW(StartLink().c_str());
    DeleteFileW(DeskLink().c_str());
    Startup::Set(false, L"", false);
    RegDeleteTreeW(HKEY_CURRENT_USER, kUninst);
    progress = .7f;
    // Only a folder that really is Soup's library, and only to the Recycle Bin.
    std::wstring data = DataFolder();
    if (optData && Exists(data + L"\\library.json")) {
        std::wstring from = data + std::wstring(1, L'\0');
        SHFILEOPSTRUCTW op{};
        op.wFunc = FO_DELETE;
        op.pFrom = from.c_str();
        op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI | FOF_WANTNUKEWARNING;
        if (SHFileOperationW(&op) || op.fAnyOperationsAborted) Fail("Your wallpapers are still in Videos\\Soup.");
    }
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    progress = 1;
    return true;
}
// A running program can't delete itself: a hidden command does it a moment after we close.
// rmdir without switches only removes the folder when nothing else is in it.
static void RemoveSelf() {
    std::wstring un = dir + L"\\Uninstall.exe";
    wchar_t sys[MAX_PATH];
    GetSystemDirectoryW(sys, MAX_PATH);
    std::wstring cmd = L"\"" + std::wstring(sys) + L"\\cmd.exe\" /d /c \"ping -n 3 127.0.0.1 >nul & del /q \"" + un + L"\" & rmdir \"" + dir + L"\"\"";
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, sys, &si, &pi)) { CloseHandle(pi.hProcess); CloseHandle(pi.hThread); }
}
#endif
static void Begin() {
    step = Working;
    progress = 0;
    { std::lock_guard l(errM); errText.clear(); }
    std::thread([] {
        (void)CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        ULONGLONG t = GetTickCount64();
        bool ok = RunWork();
        if (ULONGLONG u = GetTickCount64() - t; ok && u < 900) Sleep((DWORD)(900 - u));
        CoUninitialize();
        step = ok ? Done : Failed;
    }).detach();
}

// --- window ---------------------------------------------------------------
static ComPtr<ID3D11Device> dev;
static ComPtr<ID3D11DeviceContext> ctx;
static ComPtr<IDXGISwapChain1> sc;
static ComPtr<ID3D11RenderTargetView> rt;
static ComPtr<ID3D11ShaderResourceView> logo;
static HWND H;
static float S = 1;
static bool quit = false, ready = false;
static ImFont *fReg, *fBold, *fHead, *fIcon;
static const ImU32 cText = IM_COL32(246, 246, 246, 255), cDim = IM_COL32(163, 163, 163, 255), cRaise = IM_COL32(32, 32, 32, 255), cHover = IM_COL32(50, 50, 50, 255), cBad = IM_COL32(255, 120, 120, 255);

static LRESULT CALLBACK Proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    // The top strip moves the window. ImGui must not see that press: the move loop eats the release and the button would stay stuck.
    if (m == WM_LBUTTONDOWN && GET_Y_LPARAM(l) < 56 * S && GET_X_LPARAM(l) < 460 * S) { ReleaseCapture(); SendMessageW(h, WM_NCLBUTTONDOWN, HTCAPTION, 0); return 0; }
    if (ready && ImGui_ImplWin32_WndProcHandler(h, m, w, l)) return 1;
    switch (m) {
    case WM_NCCALCSIZE: if (w) return 0; break;
    case WM_NCHITTEST: return HTCLIENT;
    case WM_ERASEBKGND: return 1;
    case WM_CLOSE: if (step != Working) quit = true; return 0;
    }
    return DefWindowProcW(h, m, w, l);
}
static ImVec2 V(float x, float y) { return {x, y}; }
static float Px(float p, ImFont* f) { return roundf(p * (f == fIcon ? 1.f : 1.2f) * S); }
static ImVec2 Size(const std::string& s, float p, ImFont* f, float wrap = 0) { return f->CalcTextSizeA(Px(p, f), FLT_MAX, wrap, s.c_str()); }
static void Text(ImVec2 p, ImU32 c, const std::string& s, float px, ImFont* f, float wrap = 0) { ImGui::GetWindowDrawList()->AddText(f, Px(px, f), V(roundf(p.x), roundf(p.y)), c, s.c_str(), nullptr, wrap); }
static void Middle(float y, ImU32 c, const std::string& s, float px, ImFont* f, float w) { Text(V((w - Size(s, px, f).x) / 2, y), c, s, px, f); }
static ImU32 Mix(ImU32 a, ImU32 b, float t) { return ImGui::ColorConvertFloat4ToU32(ImLerp(ImGui::ColorConvertU32ToFloat4(a), ImGui::ColorConvertU32ToFloat4(b), t)); }
static float Anim(float to) { float* v = ImGui::GetStateStorage()->GetFloatRef(ImGui::GetItemID(), to); *v += (to - *v) * (1 - expf(-ImGui::GetIO().DeltaTime * 15)); return *v; }
static bool Hit(const char* id, ImVec2 p, ImVec2 z) {
    ImGui::SetCursorScreenPos(p);
    bool r = ImGui::InvisibleButton(id, z, ImGuiButtonFlags_EnableNav);
    if (ImGui::IsItemHovered()) { ImGui::SetMouseCursor(ImGuiMouseCursor_Hand); }
    return r;
}
static void Ring(ImVec2 p, ImVec2 z, float r) { if (ImGui::IsItemFocused() && ImGui::GetIO().NavVisible) ImGui::GetWindowDrawList()->AddRect(p - V(3 * S, 3 * S), p + z + V(3 * S, 3 * S), cText, r + 3 * S, 2 * S); }
static bool Button(const char* label, ImVec2 p, float w, bool main) {
    ImVec2 z = V(w, 46 * S), t = Size(label, 15, fBold);
    bool r = Hit(label, p, z);
    float a = Anim(ImGui::IsItemHovered() ? 1.f : 0.f);
    ImGui::GetWindowDrawList()->AddRectFilled(p, p + z, main ? Mix(cText, IM_COL32(205, 205, 205, 255), a) : Mix(cRaise, cHover, a), z.y / 2);
    Text(p + (z - t) / 2, main ? IM_COL32(8, 8, 8, 255) : cText, label, 15, fBold);
    Ring(p, z, z.y / 2);
    return r;
}
static void Toggle(const char* label, const std::string& desc, bool* v, ImVec2 p, float w) {
    ImVec2 z = V(w, 54 * S);
    if (Hit(label, p, z)) *v = !*v;
    float a = Anim(*v ? 1.f : 0.f);
    Text(p + V(0, 6 * S), cText, label, 15, fReg);
    Text(p + V(0, 28 * S), cDim, desc, 13, fReg);
    ImVec2 q = p + V(w - 42 * S, 16 * S);
    auto* d = ImGui::GetWindowDrawList();
    d->AddRectFilled(q, q + V(42 * S, 22 * S), Mix(IM_COL32(70, 70, 70, 255), cText, a), 11 * S);
    d->AddCircleFilled(q + V(11 * S + 20 * S * a, 11 * S), 8 * S, *v ? IM_COL32(8, 8, 8, 255) : cText);
    Ring(p, z, 8 * S);
}
#ifndef SOUP_UNINSTALL
static void PickFolder() {
    ComPtr<IFileOpenDialog> f;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f)))) return;
    f->SetOptions(FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
    f->SetTitle(L"Choose where to install Soup");
    ComPtr<IShellItem> i;
    PWSTR p = nullptr;
    if (SUCCEEDED(f->Show(H)) && SUCCEEDED(f->GetResult(&i)) && SUCCEEDED(i->GetDisplayName(SIGDN_FILESYSPATH, &p))) {
        std::wstring d = p;
        CoTaskMemFree(p);
        if (!d.empty() && d.back() == L'\\') d.pop_back();
        dir = _wcsicmp(PathFindFileNameW(d.c_str()), L"Soup") ? d + L"\\Soup" : d;      // always a folder of its own
    }
}
#endif
static void Frame(float w, float h) {
    ImGui::SetNextWindowPos(V(0, 0));
    ImGui::SetNextWindowSize(V(w, h));
    ImGui::Begin("setup", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground);
    auto* d = ImGui::GetWindowDrawList();
    int st = step;
    if (st != Working) {
        ImVec2 c = V(w - 30 * S, 30 * S);
        if (Hit("close", c - V(20 * S, 20 * S), V(40 * S, 40 * S))) quit = true;
        float a = Anim(ImGui::IsItemHovered() ? 1.f : 0.f);
        d->AddCircleFilled(c, 18 * S, Mix(IM_COL32(0, 0, 0, 255), IM_COL32(196, 43, 28, 255), a));
        const char* x = "\xEE\xA2\xBB";
        Text(c - Size(x, 11, fIcon) / 2, Mix(cDim, cText, a), x, 11, fIcon);
    }
    float L = 180 * S, x = 52 * S, iw = w - x * 2, y = h - 52 * S - 46 * S;
    if (logo) d->AddImage((ImTextureID)(intptr_t)logo.Get(), V((w - L) / 2, 18 * S), V((w + L) / 2, 18 * S + L));
    std::string err, head, sub;
    { std::lock_guard l(errM); err = errText; }
#ifndef SOUP_UNINSTALL
    head = st == Done ? "Soup is ready" : st == Failed ? "That didn't work" : st == Working ? (existing ? "Updating Soup" : "Installing Soup") : existing ? "Update Soup" : "Install Soup";
    sub = st == Ask ? (existing ? "Version " SOUP_VERSION ". Your wallpapers and settings stay." : "Moving 4K wallpapers for your desktop") : st == Done ? "Find it in the Start menu any time." : "";
#else
    head = st == Done ? "Soup is gone" : st == Failed ? "That didn't work" : st == Working ? "Removing Soup" : "Remove Soup?";
    sub = st == Ask ? "Your desktop goes back to its normal wallpaper." : st == Done ? (err.empty() ? "Thanks for trying it." : err) : "";
#endif
    Middle(198 * S, cText, head, 28, fHead, w);
    if (!sub.empty()) Middle(240 * S, cDim, sub, 15, fReg, w);
    if (st == Ask) {
#ifndef SOUP_UNINSTALL
        float ty = 284 * S;
        Toggle("Start with Windows", "Wallpapers come back when you turn on your PC", &optStartup, V(x, ty), iw);
        Toggle("Desktop shortcut", "Put a Soup icon on your desktop", &optDesktop, V(x, ty + 60 * S), iw);
        Text(V(x, ty + 126 * S), cText, "Folder", 15, fReg);
        float cw = existing ? 0 : Size("Change", 14, fBold).x + 28 * S;
        std::wstring tail = dir;
        std::string p = U8(tail);
        while (tail.size() > 4 && Size(p, 13, fReg).x > iw - cw - 16 * S) { tail.erase(0, 1); p = "..." + U8(tail); }
        Text(V(x, ty + 148 * S), cDim, p, 13, fReg);
        if (!existing) {
            ImVec2 q = V(w - x - cw, ty + 130 * S), z = V(cw, 34 * S);
            if (Hit("change", q, z)) PickFolder();
            d->AddRectFilled(q, q + z, Mix(cRaise, cHover, Anim(ImGui::IsItemHovered() ? 1.f : 0.f)), z.y / 2);
            Text(q + (z - Size("Change", 14, fBold)) / 2, cText, "Change", 14, fBold);
            Ring(q, z, z.y / 2);
        }
        if (Button(existing ? "Update" : "Install", V(x, y), iw, true)) Begin();
#else
        static const bool hasData = Exists(DataFolder() + L"\\library.json");
        if (hasData) Toggle("Also delete my wallpapers", "Moves your Soup library to the Recycle Bin", &optData, V(x, 300 * S), iw);
        float bw = (iw - 12 * S) / 2;
        if (Button("Keep Soup", V(x, y), bw, false)) quit = true;
        if (Button("Remove", V(x + bw + 12 * S, y), bw, true)) Begin();
#endif
    } else if (st == Working) {
        static float shown = 0;
        shown += (progress - shown) * (1 - expf(-ImGui::GetIO().DeltaTime * 8));
        ImVec2 a = V(x, 290 * S), b = V(w - x, 296 * S);
        d->AddRectFilled(a, b, cHover, 3 * S);
        d->AddRectFilled(a, V(a.x + std::max(6 * S, iw * shown), b.y), cText, 3 * S);
    } else if (st == Done) {
#ifndef SOUP_UNINSTALL
        if (Button("Open Soup", V(x, y), iw, true)) { ShellExecuteW(nullptr, L"open", (dir + L"\\Soup.exe").c_str(), nullptr, dir.c_str(), SW_SHOWNORMAL); quit = true; }
#else
        if (Button("Close", V(x, y), iw, true)) quit = true;
#endif
    } else {
        ImVec2 z = Size(err, 15, fReg, iw);
        Text(V(x + (iw - z.x) / 2, 262 * S), cBad, err, 15, fReg, iw);
        if (Button("Try again", V(x, y), iw, true)) step = Ask;
    }
    ImGui::End();
}
static void LoadLogo() {
    HICON ic = (HICON)LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1), IMAGE_ICON, 256, 256, 0);
    ICONINFO ii{};
    if (!ic || !GetIconInfo(ic, &ii)) return;
    std::vector<uint32_t> px(256 * 256);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = 256;
    bi.bmiHeader.biHeight = -256;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    HDC dc = GetDC(nullptr);
    GetDIBits(dc, ii.hbmColor, 0, 256, px.data(), &bi, DIB_RGB_COLORS);
    ReleaseDC(nullptr, dc);
    DeleteObject(ii.hbmColor);
    DeleteObject(ii.hbmMask);
    DestroyIcon(ic);
    D3D11_TEXTURE2D_DESC td{};
    td.Width = td.Height = 256;
    td.MipLevels = td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA sd{px.data(), 1024, 0};
    ComPtr<ID3D11Texture2D> t;
    if (SUCCEEDED(dev->CreateTexture2D(&td, &sd, &t))) dev->CreateShaderResourceView(t.Get(), nullptr, &logo);
}
static int ShowWizard(HINSTANCE inst) {
    D3D_FEATURE_LEVEL fl[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0};
    HRESULT hr = E_FAIL;
    for (auto type : {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP})
        if (FAILED(hr)) hr = D3D11CreateDevice(nullptr, type, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, fl, 2, D3D11_SDK_VERSION, &dev, nullptr, &ctx);
    if (FAILED(hr)) { MessageBoxW(nullptr, L"Soup needs DirectX 11.", L"Soup", MB_ICONERROR); return 1; }
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = Proc;
    wc.hInstance = inst;
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    wc.hCursor = LoadCursorW(nullptr, (LPCWSTR)IDC_ARROW);
    wc.lpszClassName = L"SoupSetup";
    RegisterClassExW(&wc);
    HMONITOR mon = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    S = ImGui_ImplWin32_GetDpiScaleForMonitor(mon);
    MONITORINFO mi{};
    mi.cbSize = sizeof mi;
    GetMonitorInfoW(mon, &mi);
#ifdef SOUP_UNINSTALL
    int w = (int)(520 * S), h = (int)(490 * S);
    const wchar_t* title = L"Uninstall Soup";
#else
    int w = (int)(520 * S), h = (int)(580 * S);
    const wchar_t* title = L"Soup Setup";
#endif
    H = CreateWindowExW(0, wc.lpszClassName, title, WS_POPUP | WS_THICKFRAME | WS_SYSMENU | WS_MINIMIZEBOX, (mi.rcWork.left + mi.rcWork.right - w) / 2, (mi.rcWork.top + mi.rcWork.bottom - h) / 2, w, h, nullptr, nullptr, inst, nullptr);
    DWORD corner = 2, border = 0x00303030;
    DwmSetWindowAttribute(H, 33, &corner, sizeof corner);
    DwmSetWindowAttribute(H, 34, &border, sizeof border);
    SetWindowPos(H, nullptr, 0, 0, w, h, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOZORDER);
    ComPtr<IDXGIDevice> dx;
    ComPtr<IDXGIAdapter> ad;
    ComPtr<IDXGIFactory2> fac;
    DXGI_SWAP_CHAIN_DESC1 sd{};
    sd.Width = w;
    sd.Height = h;
    sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    sd.SampleDesc.Count = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount = 2;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    ComPtr<ID3D11Texture2D> bb;
    if (FAILED(dev.As(&dx)) || FAILED(dx->GetAdapter(&ad)) || FAILED(ad->GetParent(IID_PPV_ARGS(&fac))) || FAILED(fac->CreateSwapChainForHwnd(dev.Get(), H, &sd, nullptr, nullptr, &sc)) ||
        FAILED(sc->GetBuffer(0, IID_PPV_ARGS(&bb))) || FAILED(dev->CreateRenderTargetView(bb.Get(), nullptr, &rt))) {
        MessageBoxW(nullptr, L"Setup could not open its window.", L"Soup", MB_ICONERROR);
        return 1;
    }

    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    ImGui::GetStyle().WindowPadding = V(0, 0);
    ImGui::GetStyle().WindowBorderSize = 0;
    wchar_t wd[MAX_PATH];
    GetWindowsDirectoryW(wd, MAX_PATH);
    auto font = [&](std::initializer_list<const wchar_t*> names) -> ImFont* {
        for (auto* n : names) { std::wstring p = std::wstring(wd) + L"\\Fonts\\" + n; if (Exists(p)) if (ImFont* f = io.Fonts->AddFontFromFileTTF(U8(p).c_str(), 15)) return f; }
        return io.Fonts->AddFontDefault();
    };
    fReg = font({L"segoeui.ttf", L"arial.ttf"});
    fBold = font({L"seguisb.ttf", L"segoeuib.ttf", L"arialbd.ttf"});
    fHead = font({L"seguibl.ttf", L"segoeuib.ttf", L"arialbd.ttf"});
    fIcon = font({L"SegoeIcons.ttf", L"segmdl2.ttf"});
    ImGui_ImplWin32_Init(H);
    ImGui_ImplDX11_Init(dev.Get(), ctx.Get());
    LoadLogo();
    ready = true;
    ShowWindow(H, SW_SHOW);
    SetForegroundWindow(H);
    while (!quit) {
        MSG m;
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();
        Frame((float)w, (float)h);
        ImGui::Render();
        const float black[4] = {0, 0, 0, 1};
        ctx->OMSetRenderTargets(1, rt.GetAddressOf(), nullptr);
        ctx->ClearRenderTargetView(rt.Get(), black);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        if (FAILED(sc->Present(1, 0))) break;
        if (IsIconic(H)) Sleep(50);
    }
    while (step == Working) Sleep(20);          // never stop half way, even if the screen went away
    ready = false;
    ShowWindow(H, SW_HIDE);
    return step == Failed;
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
    HANDLE one = CreateMutexW(nullptr, FALSE, L"Local\\Soup.Setup");
    if (GetLastError() == ERROR_ALREADY_EXISTS) { if (HWND h = FindWindowW(L"SoupSetup", nullptr)) SetForegroundWindow(h); return 1; }
    (void)CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    bool silent = false;
    dir = RegStr(kUninst, L"InstallLocation");
    existing = !dir.empty() && Exists(dir + L"\\Soup.exe");
#ifdef SOUP_UNINSTALL
    existing = !dir.empty();
#else
    if (!existing) dir = Known(FOLDERID_UserProgramFiles) + L"\\Soup";
    else { optStartup = Startup::On(); optDesktop = Exists(DeskLink()); }
#endif
    int n = 0;
    if (LPWSTR* a = CommandLineToArgvW(GetCommandLineW(), &n)) {
        for (int i = 1; i < n; i++) {
            std::wstring s = a[i];
            if (!_wcsicmp(s.c_str(), L"/S")) silent = true;
#ifndef SOUP_UNINSTALL
            else if (!_wcsnicmp(s.c_str(), L"/D=", 3) && s.size() > 3 && !existing) dir = s.substr(3);
            else if (!_wcsnicmp(s.c_str(), L"/STARTUP=", 9)) optStartup = s.substr(9) != L"0";
            else if (!_wcsnicmp(s.c_str(), L"/DESKTOP=", 9)) optDesktop = s.substr(9) != L"0";
#endif
        }
        LocalFree(a);
    }
    int code;
    if (silent) { code = RunWork() ? 0 : 1; if (!code) step = Done; }
    else code = ShowWizard(inst);
#ifdef SOUP_UNINSTALL
    if (step == Done) RemoveSelf();
#endif
    CloseHandle(one);
    ExitProcess(code);
}
