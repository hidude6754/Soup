#include "ui.h"
#include "imgui_impl_dx11.h"
#include "imgui_impl_win32.h"
#include <dwmapi.h>
#include <mfapi.h>
#include <shellapi.h>
#include <windowsx.h>
#include <wtsapi32.h>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

static Gfx g;
static ComPtr<IDXGISwapChain1> s_sc;
static ComPtr<ID3D11RenderTargetView> s_rt;
static UINT s_resizeW = 0, s_resizeH = 0;
static float s_scale = 1;
static UINT s_taskbarCreated, s_showMsg, s_quitMsg;
static NOTIFYICONDATAW s_tray{};
static HPOWERNOTIFY s_power;
static bool s_inited = false, s_locked = false, s_displayOff = false;
static const UINT WM_TRAY = WM_APP + 1;

static void TrayAdd(HWND h) {
    s_tray.cbSize = sizeof s_tray;
    s_tray.hWnd = h;
    s_tray.uID = 1;
    s_tray.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP | NIF_SHOWTIP;
    s_tray.uCallbackMessage = WM_TRAY;
    s_tray.hIcon = (HICON)LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED);
    wcscpy_s(s_tray.szTip, L"Soup");
    Shell_NotifyIconW(NIM_ADD, &s_tray);
    s_tray.uVersion = NOTIFYICON_VERSION_4;
    Shell_NotifyIconW(NIM_SETVERSION, &s_tray);
}
static void ShowMain(HWND h) {
    ShowWindow(h, IsIconic(h) ? SW_RESTORE : SW_SHOW);
    SetForegroundWindow(h);
}
static void TrayMenu(HWND h, int x, int y) {
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, 1, L"Open Soup");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, 2, Engine::Paused() ? L"Resume wallpapers" : L"Pause wallpapers");
    AppendMenuW(m, MF_STRING, 3, L"Next wallpaper");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, 4, L"Quit");
    SetMenuDefaultItem(m, 1, FALSE);
    SetForegroundWindow(h);
    int c = TrackPopupMenuEx(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, x, y, h, nullptr);
    DestroyMenu(m);
    if (c == 1) ShowMain(h);
    else if (c == 2) UiTogglePause();
    else if (c == 3) UiNext();
    else if (c == 4) g_exitRequested = true;
}
static bool IsMax(HWND h) { return IsZoomed(h); }

static LRESULT CALLBACK Proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == s_showMsg && s_showMsg) { ShowMain(h); return 0; }
    if (s_quitMsg && m == s_quitMsg) { g_exitRequested = true; return 0; }      // sent by the installer
    if (m == s_taskbarCreated && s_taskbarCreated) { TrayAdd(h); Engine::ExplorerRestarted(); return 0; }
    if (s_inited && ImGui_ImplWin32_WndProcHandler(h, m, w, l)) return 1;
    switch (m) {
    case WM_NCCALCSIZE:
        if (w) {
            auto* p = (NCCALCSIZE_PARAMS*)l;
            if (IsMax(h)) {
                MONITORINFO mi{};
                mi.cbSize = sizeof mi;
                GetMonitorInfoW(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), &mi);
                p->rgrc[0] = mi.rcWork;
            }
            return 0;
        }
        break;
    case WM_NCHITTEST: {
        POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        RECT r;
        GetWindowRect(h, &r);
        if (!IsMax(h)) {
            int b = (int)(7 * s_scale);
            bool L = p.x < r.left + b, R = p.x >= r.right - b, T = p.y < r.top + b, B = p.y >= r.bottom - b;
            if (T && L) return HTTOPLEFT;
            if (T && R) return HTTOPRIGHT;
            if (B && L) return HTBOTTOMLEFT;
            if (B && R) return HTBOTTOMRIGHT;
            if (L) return HTLEFT;
            if (R) return HTRIGHT;
            if (T) return HTTOP;
            if (B) return HTBOTTOM;
        }
        ScreenToClient(h, &p);
        if (p.y < 64 * s_scale && !UiTitleHit(p)) return HTCAPTION;
        return HTCLIENT;
    }
    case WM_SIZE:
        if (w != SIZE_MINIMIZED) { s_resizeW = LOWORD(l); s_resizeH = HIWORD(l); }
        return 0;
    case WM_GETMINMAXINFO: {
        auto* p = (MINMAXINFO*)l;
        p->ptMinTrackSize = {(LONG)(1000 * s_scale), (LONG)(660 * s_scale)};
        return 0;
    }
    case WM_DPICHANGED: {
        s_scale = HIWORD(w) / 96.0f;
        UiSetScale(s_scale);
        auto* r = (RECT*)l;
        SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_DROPFILES: {
        HDROP d = (HDROP)w;
        std::vector<std::string> v;
        for (UINT i = 0, n = DragQueryFileW(d, 0xFFFFFFFF, nullptr, 0); i < n; i++) {
            std::wstring s(DragQueryFileW(d, i, nullptr, 0) + 1, 0);
            DragQueryFileW(d, i, s.data(), (UINT)s.size());
            s.pop_back();
            v.push_back(U8(s));
        }
        DragFinish(d);
        UiDrop(v);
        return 0;
    }
    case WM_TRAY:
        if (LOWORD(l) == NIN_SELECT || LOWORD(l) == NIN_KEYSELECT) ShowMain(h);
        else if (LOWORD(l) == WM_CONTEXTMENU) TrayMenu(h, GET_X_LPARAM(w), GET_Y_LPARAM(w));
        return 0;
    case WM_DISPLAYCHANGE: Engine::DisplaysChanged(); return 0;
    case WM_WTSSESSION_CHANGE:
        if (w == WTS_SESSION_LOCK) s_locked = true;
        if (w == WTS_SESSION_UNLOCK) s_locked = false;
        Engine::SetAway(s_locked || s_displayOff);
        return 0;
    case WM_POWERBROADCAST:
        if (w == PBT_POWERSETTINGCHANGE) {
            auto* p = (POWERBROADCAST_SETTING*)l;
            if (p->PowerSetting == GUID_CONSOLE_DISPLAY_STATE) { s_displayOff = p->Data[0] == 0; Engine::SetAway(s_locked || s_displayOff); }
        }
        return TRUE;
    case WM_SYSCOMMAND: if ((w & 0xfff0) == SC_KEYMENU) return 0; break;
    case WM_ERASEBKGND: return 1;
    case WM_CLOSE:
        if (UiCloseToTray()) ShowWindow(h, SW_HIDE); else g_exitRequested = true;
        return 0;
    case WM_QUERYENDSESSION: return TRUE;
    case WM_ENDSESSION: if (w) g_exitRequested = true; return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}
static void MakeRt() {
    ComPtr<ID3D11Texture2D> b;
    if (SUCCEEDED(s_sc->GetBuffer(0, IID_PPV_ARGS(&b)))) g.dev->CreateRenderTargetView(b.Get(), nullptr, &s_rt);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR cmd, int) {
    [[maybe_unused]] bool background = wcsstr(cmd, L"--background") != nullptr, restart = wcsstr(cmd, L"--restart") != nullptr;
#ifdef SOUP_TEST
    const wchar_t* inst_name = L"Local\\Soup.Test";
    s_showMsg = RegisterWindowMessageW(L"Soup.Show.Test");
#else
    const wchar_t* inst_name = L"Local\\Soup";
    s_showMsg = RegisterWindowMessageW(L"Soup.Show");
#endif
    HANDLE mutex = CreateMutexW(nullptr, FALSE, inst_name);
    if (DWORD r = WaitForSingleObject(mutex, restart ? 10000 : 0); r != WAIT_OBJECT_0 && r != WAIT_ABANDONED) {
        AllowSetForegroundWindow(ASFW_ANY);
        PostMessageW(HWND_BROADCAST, s_showMsg, 0, 0);
        return 0;
    }
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    MFStartup(MF_VERSION, MFSTARTUP_FULL);
    HRESULT hr = g.Init();
    if (FAILED(hr)) { MessageBoxW(nullptr, (L"Soup needs a DirectX 11 graphics card.\n\n" + W(HrText(hr))).c_str(), L"Soup", MB_ICONERROR); return 1; }

    s_quitMsg = RegisterWindowMessageW(L"Soup.Quit");
    s_taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = Proc;
    wc.hInstance = inst;
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    wc.hCursor = LoadCursorW(nullptr, (LPCWSTR)IDC_ARROW);
    wc.hbrBackground = CreateSolidBrush(RGB(10, 10, 10));
    wc.lpszClassName = L"SoupMain";
    RegisterClassExW(&wc);

    POINT zero{0, 0};
    MONITORINFO mi{};
    mi.cbSize = sizeof mi;
    GetMonitorInfoW(MonitorFromPoint(zero, MONITOR_DEFAULTTOPRIMARY), &mi);
    s_scale = ImGui_ImplWin32_GetDpiScaleForMonitor(MonitorFromPoint(zero, MONITOR_DEFAULTTOPRIMARY));
    int aw = mi.rcWork.right - mi.rcWork.left, ah = mi.rcWork.bottom - mi.rcWork.top;
    int ww = std::min((int)(1440 * s_scale), aw - 40), wh = std::min((int)(900 * s_scale), ah - 40);
    HWND h = CreateWindowExW(0, wc.lpszClassName, L"Soup", WS_OVERLAPPEDWINDOW, mi.rcWork.left + (aw - ww) / 2, mi.rcWork.top + (ah - wh) / 2, ww, wh, nullptr, nullptr, inst, nullptr);
    BOOL dark = TRUE;
    DwmSetWindowAttribute(h, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof dark);
    DWORD corner = 2, border = 0x00303030;
    DwmSetWindowAttribute(h, 33 /*DWMWA_WINDOW_CORNER_PREFERENCE*/, &corner, sizeof corner);
    DwmSetWindowAttribute(h, 34 /*DWMWA_BORDER_COLOR*/, &border, sizeof border);
    SetWindowPos(h, nullptr, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    DragAcceptFiles(h, TRUE);

    RECT cr;
    GetClientRect(h, &cr);
    DXGI_SWAP_CHAIN_DESC1 d{};
    d.Width = std::max(1L, cr.right); d.Height = std::max(1L, cr.bottom);
    d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    d.BufferCount = 2;
    d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    d.Scaling = DXGI_SCALING_NONE;
    hr = g.factory->CreateSwapChainForHwnd(g.dev.Get(), h, &d, nullptr, nullptr, &s_sc);
    if (FAILED(hr)) { MessageBoxW(nullptr, W(HrText(hr)).c_str(), L"Soup", MB_ICONERROR); return 1; }
    g.factory->MakeWindowAssociation(h, DXGI_MWA_NO_ALT_ENTER);
    MakeRt();

    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr;
    ImGui_ImplWin32_Init(h);
    ImGui_ImplDX11_Init(g.dev.Get(), g.ctx.Get());
    PoolStart(6);
    Engine::Start();
    UiInit(&g, h);
    UiSetScale(s_scale);
    s_inited = true;
    TrayAdd(h);
    WTSRegisterSessionNotification(h, NOTIFY_FOR_THIS_SESSION);
    s_power = RegisterPowerSettingNotification(h, &GUID_CONSOLE_DISPLAY_STATE, DEVICE_NOTIFY_WINDOW_HANDLE);
#ifdef SOUP_TEST
    ShowWindow(h, SW_SHOWNOACTIVATE);
    SetWindowPos(h, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
#else
    if (!background) ShowWindow(h, SW_SHOW);
#endif

    bool lost = false;
    int asleep = 0;
    double seenAt = Now();
    double started = Now();
    while (!g_exitRequested) {
        MSG m;
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
            if (m.message == WM_QUIT) g_exitRequested = true;
        }
        if (g_exitRequested) break;
        if (Engine::DeviceLost()) { lost = true; break; }
        UiTick();
        if (!IsWindowVisible(h) || IsIconic(h)) {
            if (asleep < 2 && Now() - seenAt > (asleep ? 6 : 3)) { if (!asleep++) UiSleep(); g.Trim(); }
            MsgWaitForMultipleObjects(1, &g_uiWake, FALSE, Engine::Gaming() ? 1000 : 250, QS_ALLINPUT);
            continue;
        }
        asleep = 0;
        seenAt = Now();
        if (s_resizeW && s_resizeH) {
            s_rt.Reset();
            g.ctx->ClearState();
            s_sc->ResizeBuffers(0, s_resizeW, s_resizeH, DXGI_FORMAT_UNKNOWN, 0);
            s_resizeW = s_resizeH = 0;
            MakeRt();
        }
        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
#ifdef SOUP_TEST
        UiTestMouse();   // scripted pointer wins over the real one
#endif
        ImGui::NewFrame();
        UiFrame();
        ImGui::Render();
        const float clear[4] = {0.039f, 0.039f, 0.039f, 1};
        g.ctx->OMSetRenderTargets(1, s_rt.GetAddressOf(), nullptr);
        g.ctx->ClearRenderTargetView(s_rt.Get(), clear);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
#ifdef SOUP_TEST
        { ComPtr<ID3D11Texture2D> b; s_sc->GetBuffer(0, IID_PPV_ARGS(&b)); UiAfterRender(b.Get()); }
#endif
        hr = s_sc->Present(1, 0);
        if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) { lost = true; break; }
        // Nobody is looking closely: save power.
        if (hr == DXGI_STATUS_OCCLUDED) Sleep(60);
        else if (GetForegroundWindow() != h) { if (Engine::Gaming()) MsgWaitForMultipleObjects(0, nullptr, FALSE, 500, QS_ALLINPUT); else Sleep(20); }
        else {
            LASTINPUTINFO li{sizeof li, 0};
            if (GetLastInputInfo(&li) && GetTickCount() - li.dwTime > 2000) Sleep(12);     // nothing is being touched
        }
    }
    ShowWindow(h, SW_HIDE);
    Shell_NotifyIconW(NIM_DELETE, &s_tray);
    g_quitting = true;
    s_inited = false;
    StopDownloads();
    PoolStop();
    Engine::Stop();
    UiShutdown();
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    UnregisterPowerSettingNotification(s_power);
    WTSUnRegisterSessionNotification(h);
    s_rt.Reset();
    s_sc.Reset();
    DestroyWindow(h);
    MFShutdown();
    ReleaseMutex(mutex);
    if (lost) {
        // The graphics driver restarted; the simplest reliable recovery is a fresh process.
        if (Now() - started < 15) Sleep(5000);
        wchar_t exe[MAX_PATH];
        GetModuleFileNameW(nullptr, exe, MAX_PATH);
        ShellExecuteW(nullptr, L"open", exe, L"--background --restart", nullptr, SW_SHOWNORMAL);
    }
    ExitProcess(0);
}