#include "engine.h"
#include "video.h"
#include <dwmapi.h>
#include <mfapi.h>
#include <shellapi.h>
#include <shellscalingapi.h>
#include <algorithm>
#include <cmath>
#include <future>
#include <set>
#include <thread>

// --- monitors ---------------------------------------------------------
std::vector<MonitorInfo> ListMonitors() {
    std::map<std::wstring, std::wstring> names;
    UINT32 np = 0, nm = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &np, &nm) == ERROR_SUCCESS) {
        std::vector<DISPLAYCONFIG_PATH_INFO> paths(np);
        std::vector<DISPLAYCONFIG_MODE_INFO> modes(nm);
        if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &np, paths.data(), &nm, modes.data(), nullptr) == ERROR_SUCCESS)
            for (UINT32 i = 0; i < np; i++) {
                DISPLAYCONFIG_SOURCE_DEVICE_NAME s{};
                s.header = {DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME, sizeof s, paths[i].sourceInfo.adapterId, paths[i].sourceInfo.id};
                DISPLAYCONFIG_TARGET_DEVICE_NAME t{};
                t.header = {DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME, sizeof t, paths[i].targetInfo.adapterId, paths[i].targetInfo.id};
                if (!DisplayConfigGetDeviceInfo(&s.header) && !DisplayConfigGetDeviceInfo(&t.header)) names[s.viewGdiDeviceName] = t.monitorFriendlyDeviceName;
            }
    }
    struct Ctx { std::vector<MonitorInfo> v; std::map<std::wstring, std::wstring>* names; } c{{}, &names};
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR m, HDC, LPRECT, LPARAM l) -> BOOL {
        auto& c = *(Ctx*)l;
        MONITORINFOEXW mi{};
        mi.cbSize = sizeof mi;
        if (!GetMonitorInfoW(m, &mi)) return TRUE;
        MonitorInfo o;
        o.rc = mi.rcMonitor;
        o.primary = mi.dwFlags & MONITORINFOF_PRIMARY;
        DISPLAY_DEVICEW dd{};
        dd.cb = sizeof dd;
        o.key = EnumDisplayDevicesW(mi.szDevice, 0, &dd, EDD_GET_DEVICE_INTERFACE_NAME) && dd.DeviceID[0] ? U8(dd.DeviceID) : U8(mi.szDevice);
        for (auto& x : c.v) if (x.key == o.key) o.key += "#" + U8(mi.szDevice);
        o.name = U8((*c.names)[mi.szDevice]);
        if (o.name.empty()) o.name = "Display " + std::to_string(c.v.size() + 1);
        c.v.push_back(o);
        return TRUE;
    }, (LPARAM)&c);
    std::sort(c.v.begin(), c.v.end(), [](auto& a, auto& b) { return a.rc.left != b.rc.left ? a.rc.left < b.rc.left : a.rc.top < b.rc.top; });
    // Two identical monitors: tell them apart by position.
    std::map<std::string, int> total, seen;
    for (auto& m : c.v) total[m.name]++;
    for (auto& m : c.v) if (total[m.name] > 1) m.name += m.rc.bottom - m.rc.top > m.rc.right - m.rc.left ? " (portrait)" : m.primary ? " (main)" : " (" + std::to_string(++seen[m.name]) + ")";
    return c.v;
}

namespace {
// --- desktop host -----------------------------------------------------
struct Host { HWND parent = nullptr, after = nullptr, worker = nullptr; bool raised = false; };

Host FindHost() {
    Host h;
    HWND prog = FindWindowW(L"Progman", nullptr);
    if (!prog) return h;
    DWORD_PTR r;
    // Ask Explorer to split the wallpaper layer from the icon layer.
    SendMessageTimeoutW(prog, 0x052C, 0xD, 0, SMTO_NORMAL, 1000, &r);
    SendMessageTimeoutW(prog, 0x052C, 0xD, 1, SMTO_NORMAL, 1000, &r);
    if (GetWindowLongPtrW(prog, GWL_EXSTYLE) & WS_EX_NOREDIRECTIONBITMAP) {
        // Windows 11 24H2+: icons and wallpaper are both children of Progman; we sit between them.
        h.raised = true;
        h.parent = prog;
        h.after = FindWindowExW(prog, nullptr, L"SHELLDLL_DefView", nullptr);
        h.worker = FindWindowExW(prog, nullptr, L"WorkerW", nullptr);
        if (!h.after) h.parent = nullptr;
        return h;
    }
    EnumWindows([](HWND w, LPARAM l) -> BOOL {
        if (FindWindowExW(w, nullptr, L"SHELLDLL_DefView", nullptr))
            if (HWND ww = FindWindowExW(nullptr, w, L"WorkerW", nullptr)) { ((Host*)l)->parent = ww; return FALSE; }
        return TRUE;
    }, (LPARAM)&h);
    if (!h.parent) h.parent = prog;
    return h;
}

// --- sources ----------------------------------------------------------
struct Source {
    Item item;
    std::string error;
    int w = 0, h = 0;
    double clock = 0;
    bool active = true, suspended = false;
    double idleAt = 0;
    virtual void Suspend() {}                      // drop decoder and textures; Update brings them back
    virtual ~Source() = default;
    virtual bool Ready() = 0;
    virtual bool Continuous() = 0;                 // needs redrawing every tick
    virtual bool Update(Gfx&, double dt) { clock += dt * item.adj.speed; return false; }
    virtual void Draw(Gfx&, ID3D11RenderTargetView*, int w, int h, float mx, float my, float alpha) = 0;
    virtual void SetActive(bool a) { active = a; }
};
struct VideoSource : Source {
    VideoPlayer v;
    bool open = false;
    double resumeAt = 0;
    void Suspend() override { if (!open) return; resumeAt = v.Time(); Log("video released at %.1fs", resumeAt); v.Close(); open = false; suspended = true; }
    bool Ready() override { return v.hasFrame; }
    bool Continuous() override { return false; }
    bool Update(Gfx& g, double) override {
        if (!open) { open = true; v.Open(g, item.path, item.adj.volume <= 0.001f, true); if (resumeAt > 0) v.StartAt(resumeAt); }
        v.SetVolume(item.adj.volume);
        v.SetSpeed(item.adj.speed);
        bool n = v.Update(g);
        if (!v.error.empty() && error.empty()) error = v.error;
        if (v.w) { w = v.w; h = v.h; }
        if (n && suspended) { suspended = false; Log("video back at %.1fs", v.Time()); }
        return n;
    }
    void Draw(Gfx& g, ID3D11RenderTargetView* rt, int tw, int th, float mx, float my, float alpha) override { DrawImage(g, v.tex.srv.Get(), v.w, v.h, rt, tw, th, item.adj, alpha, false, 0, mx, my); }
    void SetActive(bool a) override { active = a; v.SetPaused(!a); }
};
struct ImageSource : Source {
    std::future<std::shared_ptr<Pixels>> job;
    Texture tex;
    void Suspend() override { if (tex.srv) { tex = Texture(); suspended = true; } }
    bool Ready() override { return tex.srv != nullptr; }
    bool Continuous() override { return item.adj.motion > 0.001f; }
    bool Update(Gfx& g, double dt) override {
        Source::Update(g, dt);
        if (tex.srv || !error.empty()) return false;
        if (!job.valid()) {
            job = std::async(std::launch::async, [p = item.path] {
                CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                auto px = std::make_shared<Pixels>();
                bool ok = DecodeImage(p, *px, 7680);
                CoUninitialize();
                return ok ? px : nullptr;
            });
            return false;
        }
        if (job.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return false;
        auto px = job.get();
        if (!px || !CreateTextureMips(g, *px, tex)) { error = FileExists(item.path) ? "Windows can't read this image." : "The file is missing."; return false; }
        w = px->srcW; h = px->srcH;
        suspended = false;
        return true;
    }
    void Draw(Gfx& g, ID3D11RenderTargetView* rt, int tw, int th, float mx, float my, float alpha) override { DrawImage(g, tex.srv.Get(), tex.w, tex.h, rt, tw, th, item.adj, alpha, true, clock, mx, my); }
};
struct SceneSource : Source {
    struct R { ComPtr<ID3DBlob> blob; std::string err; };
    std::future<R> job;
    ComPtr<ID3D11PixelShader> ps;
    bool Ready() override { return ps != nullptr; }
    bool Continuous() override { return true; }
    bool Update(Gfx& g, double dt) override {
        Source::Update(g, dt);
        if (ps || !error.empty()) return false;
        if (!job.valid()) { job = std::async(std::launch::async, [c = item.code] { R r; r.blob = CompileScene(c, r.err); return r; }); return false; }
        if (job.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return false;
        R r = job.get();
        if (!r.blob || FAILED(g.dev->CreatePixelShader(r.blob->GetBufferPointer(), r.blob->GetBufferSize(), nullptr, &ps))) { error = r.err.empty() ? "The graphics card rejected this scene." : r.err; return false; }
        clock = 30;
        return true;
    }
    void Draw(Gfx& g, ID3D11RenderTargetView* rt, int tw, int th, float mx, float my, float alpha) override { DrawScene(g, ps.Get(), rt, tw, th, clock, mx, my, item.adj, alpha); }
};
std::shared_ptr<Source> MakeSource(const Item& it) {
    std::shared_ptr<Source> s;
    if (it.kind == Kind::Video) s = std::make_shared<VideoSource>();
    else if (it.kind == Kind::Image) s = std::make_shared<ImageSource>();
    else s = std::make_shared<SceneSource>();
    s->item = it;
    if (it.kind != Kind::Scene && !FileExists(it.path)) s->error = "The file is missing.";
    return s;
}

// --- surfaces ---------------------------------------------------------
struct Surface {
    MonitorInfo mon;
    HWND hwnd = nullptr;
    ComPtr<IDXGISwapChain1> sc;
    ComPtr<ID3D11RenderTargetView> rt;
    ComPtr<ID3D11Texture2D> back;
    int w = 0, h = 0;
    std::shared_ptr<Source> cur, next, old;        // next waits until it has a frame, then fades in over old
    double fade = 1, nextDraw = 0;
    bool covered = false, dirty = true, shown = false;
    int frames = 0;
    double fpsAt = 0;
    float fps = 0;
};

std::thread s_thread;
std::mutex s_m;
std::map<std::string, Item> s_want;
Settings s_set;
std::vector<MonitorStatus> s_status;
std::string s_capture, s_mode = "not attached";
std::atomic<bool> s_stop{false}, s_changed{false}, s_paused{false}, s_away{false}, s_redisplay{false}, s_lost{false}, s_gaming{false};
HANDLE s_wake;
const wchar_t* kClass = L"SoupSurface";

Gfx g;
std::vector<Surface> s_surf;
Host s_desk;
double s_deskRetry = 0;

void DestroySurface(Surface& s) {
    s.rt.Reset(); s.back.Reset(); s.sc.Reset();
    g.ctx->ClearState();
    g.ctx->Flush();
    if (s.hwnd) DestroyWindow(s.hwnd);
    s.hwnd = nullptr;
    s.shown = false;
}
bool CreateSurface(Surface& s) {
    s.w = s.mon.rc.right - s.mon.rc.left;
    s.h = s.mon.rc.bottom - s.mon.rc.top;
    DWORD ex = WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | (s_desk.raised ? WS_EX_LAYERED : 0);
    s.hwnd = CreateWindowExW(ex, kClass, L"Soup", WS_POPUP | WS_DISABLED, s.mon.rc.left, s.mon.rc.top, s.w, s.h, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!s.hwnd) { Log("surface window failed %lu", GetLastError()); return false; }
    if (s_desk.raised) SetLayeredWindowAttributes(s.hwnd, 0, 255, LWA_ALPHA);
    SetWindowLongPtrW(s.hwnd, GWL_STYLE, WS_CHILD | WS_DISABLED);
    if (!SetParent(s.hwnd, s_desk.parent)) { Log("SetParent failed %lu", GetLastError()); DestroyWindow(s.hwnd); s.hwnd = nullptr; return false; }
    POINT p{s.mon.rc.left, s.mon.rc.top};
    MapWindowPoints(nullptr, s_desk.parent, &p, 1);
    SetWindowPos(s.hwnd, s_desk.raised ? s_desk.after : HWND_TOP, p.x, p.y, s.w, s.h, SWP_NOACTIVATE);
    if (s_desk.raised && s_desk.worker) SetWindowPos(s_desk.worker, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);

    DXGI_SWAP_CHAIN_DESC1 d{};
    d.Width = s.w; d.Height = s.h;
    d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    d.BufferCount = 2;
    d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    d.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
    HRESULT hr = g.factory->CreateSwapChainForHwnd(g.dev.Get(), s.hwnd, &d, nullptr, nullptr, &s.sc);
    if (SUCCEEDED(hr)) hr = s.sc->GetBuffer(0, IID_PPV_ARGS(&s.back));
    if (SUCCEEDED(hr)) hr = g.dev->CreateRenderTargetView(s.back.Get(), nullptr, &s.rt);
    if (FAILED(hr)) { Log("swap chain failed: %s", HrText(hr).c_str()); DestroySurface(s); return false; }
    g.factory->MakeWindowAssociation(s.hwnd, DXGI_MWA_NO_WINDOW_CHANGES);
    s.dirty = true;
    Log("surface %s %dx%d at %ld,%ld (%s)", s.mon.name.c_str(), s.w, s.h, s.mon.rc.left, s.mon.rc.top, s_desk.raised ? "raised desktop" : "WorkerW");
    return true;
}

std::shared_ptr<Source> FindSource(const Item& it) {
    for (auto& s : s_surf) for (auto& x : {s.cur, s.next}) if (x && x->item.id == it.id && x->item.rev == it.rev && x->item.path == it.path) return x;
    return nullptr;
}
void ApplyWanted() {
    std::map<std::string, Item> want;
    { std::lock_guard l(s_m); want = s_want; }
    for (auto& s : s_surf) {
        auto it = want.find(s.mon.key);
        if (it == want.end()) {
            s.cur.reset(); s.next.reset(); s.old.reset();
            if (s.hwnd) DestroySurface(s);
            continue;
        }
        auto src = FindSource(it->second);
        if (src) { src->item.adj = it->second.adj; s.dirty = true; }
        if (src && src == s.next) continue;
        if (src && src == s.cur) { s.next.reset(); continue; }
        s.next = src ? src : MakeSource(it->second);
    }
}
void RebuildMonitors() {
    auto mons = ListMonitors();
    bool same = mons.size() == s_surf.size();
    for (size_t i = 0; same && i < mons.size(); i++) same = mons[i].key == s_surf[i].mon.key && EqualRect(&mons[i].rc, &s_surf[i].mon.rc);
    if (same) return;
    std::vector<Surface> n(mons.size());
    for (size_t i = 0; i < mons.size(); i++) {
        for (auto& o : s_surf) if (o.mon.key == mons[i].key) { n[i].cur = o.cur; n[i].next = o.next; }
        n[i].mon = mons[i];
    }
    for (auto& o : s_surf) if (o.hwnd) DestroySurface(o);
    s_surf = std::move(n);
    ApplyWanted();
}

// --- who is covering the desktop? ---------------------------------------
// Returns true when a game or other fullscreen app is up on any display.
bool CheckCovered(int mode) {
    for (auto& s : s_surf) s.covered = false;
    struct C { int mode; bool full; } c{mode, false};
    EnumWindows([](HWND w, LPARAM l) -> BOOL {
        auto& out = *(C*)l;
        int mode = out.mode;
        if (!IsWindowVisible(w) || IsIconic(w)) return TRUE;
        LONG_PTR ex = GetWindowLongPtrW(w, GWL_EXSTYLE);
        if (ex & (WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE)) return TRUE;
        if (ex & WS_EX_LAYERED) {
            BYTE a = 255; DWORD fl = 0; COLORREF k;
            if (!GetLayeredWindowAttributes(w, &k, &a, &fl) || ((fl & LWA_ALPHA) && a < 250) || (fl & LWA_COLORKEY)) return TRUE;
        }
        int cloak = 0;
        DwmGetWindowAttribute(w, DWMWA_CLOAKED, &cloak, sizeof cloak);
        if (cloak) return TRUE;
        wchar_t cls[64] = L"";
        GetClassNameW(w, cls, 64);
        for (auto skip : {L"Progman", L"WorkerW", L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd", L"XamlExplorerHostIslandWindow"}) if (!wcscmp(cls, skip)) return TRUE;
        RECT r;
        if (FAILED(DwmGetWindowAttribute(w, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof r)) && !GetWindowRect(w, &r)) return TRUE;
        // A maximised window can fill the screen too when the taskbar hides itself; that is not fullscreen.
        bool framed = IsZoomed(w) && (GetWindowLongPtrW(w, GWL_STYLE) & WS_CAPTION) == WS_CAPTION;
        for (auto& s : s_surf) {
            auto covers = [&](const RECT& m) { return r.left <= m.left + 2 && r.top <= m.top + 2 && r.right >= m.right - 2 && r.bottom >= m.bottom - 2; };
            if (covers(s.mon.rc)) { if (mode) s.covered = true; if (!framed) out.full = true; }
            else if (mode == 2) {
                MONITORINFO mi{};
                mi.cbSize = sizeof mi;
                if (GetMonitorInfoW(MonitorFromRect(&s.mon.rc, MONITOR_DEFAULTTONEAREST), &mi) && covers(mi.rcWork)) s.covered = true;
            }
        }
        return TRUE;
    }, (LPARAM)&c);
    // Exclusive fullscreen Direct3D does not always show up as an ordinary window.
    QUERY_USER_NOTIFICATION_STATE q;
    if (SUCCEEDED(SHQueryUserNotificationState(&q)) && q == QUNS_RUNNING_D3D_FULL_SCREEN) c.full = true;
    return c.full;
}
// While a game runs, Windows may schedule us last and on the efficient cores.
void Background(bool on) {
    HANDLE p = GetCurrentProcess();
    SetPriorityClass(p, on ? IDLE_PRIORITY_CLASS : BELOW_NORMAL_PRIORITY_CLASS);
    PROCESS_POWER_THROTTLING_STATE t{PROCESS_POWER_THROTTLING_CURRENT_VERSION, PROCESS_POWER_THROTTLING_EXECUTION_SPEED, on ? (ULONG)PROCESS_POWER_THROTTLING_EXECUTION_SPEED : 0u};
    SetProcessInformation(p, ProcessPowerThrottling, &t, sizeof t);
}

void Run() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    HRESULT hr = g.Init();
    if (FAILED(hr)) { Log("engine device failed: %s", HrText(hr).c_str()); s_lost = true; return; }
    // When the graphics card is busy, other programs go first.
    ComPtr<IDXGIDevice> dx;
    if (SUCCEEDED(g.dev.As(&dx)) && FAILED(hr = dx->SetGPUThreadPriority(-7))) Log("gpu priority: %s", HrText(hr).c_str());
    Background(false);
    WNDCLASSW wc{};
    wc.lpfnWndProc = [](HWND h, UINT m, WPARAM w, LPARAM l) -> LRESULT {
        if (m == WM_ERASEBKGND) return 1;
        if (m == WM_PAINT) { ValidateRect(h, nullptr); return 0; }
        if (m == WM_NCHITTEST) return HTTRANSPARENT;
        return DefWindowProcW(h, m, w, l);
    };
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = kClass;
    RegisterClassW(&wc);

    RebuildMonitors();
    double last = Now(), nextCheck = 0, nextMon = 0, nextStatus = 0;
    float mx = 0.5f, my = 0.5f;
    Settings set;
    bool battery = false, captured = false, game = false;
    int fullSeen = 0;
    double fullAt = 0, trimAt = 0, lastFresh = 0, frameGap = 0;
    while (!s_stop) {
        MSG m;
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
        double now = Now(), dt = std::min(now - last, 0.1);
        last = now;

        // Windows tells us about display changes; the slow re-check is only a safety net and never runs during a game.
        if (s_redisplay.exchange(false) || (now > nextMon && !game)) { nextMon = now + 30; RebuildMonitors(); }
        if (s_changed.exchange(false)) { { std::lock_guard l(s_m); set = s_set; } ApplyWanted(); nextCheck = 0; }

        // Explorer restarts take our child windows with them; notice and re-attach.
        bool wantAny = false;
        for (auto& s : s_surf) {
            if (s.hwnd && (!IsWindow(s.hwnd) || !IsWindow(s_desk.parent))) { Log("desktop host went away, re-attaching"); DestroySurface(s); s_desk = Host(); }
            if (s.cur || s.next) wantAny = true;
        }
        if (wantAny && (!s_desk.parent || !IsWindow(s_desk.parent)) && now > s_deskRetry) {
            s_deskRetry = now + 1;
            s_desk = FindHost();
            std::lock_guard l(s_m);
            s_mode = !s_desk.parent ? "waiting for the desktop" : s_desk.raised ? "Windows 11 layered desktop" : "classic desktop";
        }

        if (now > nextCheck) {
            nextCheck = now + (game ? 1.0 : 0.25);
            bool full = CheckCovered(set.pauseMode) && set.gameMode;
            if (full) { fullAt = now; fullSeen++; } else fullSeen = 0;
            if (!game && fullSeen >= 3) {
                game = true;
                for (auto& s : s_surf) for (auto* p : {s.cur.get(), s.next.get(), s.old.get()}) if (p) p->Suspend();
                g.Trim();
                trimAt = now + 2;                      // decoders let go a moment later, so ask again
                Background(true);
                Log("game mode on");
            } else if (game && !full && now - fullAt > 1.5) {
                game = false;
                Background(false);
                Log("game mode off");
            }
            s_gaming = game;
            SYSTEM_POWER_STATUS ps{};
            battery = GetSystemPowerStatus(&ps) && ps.ACLineStatus == 0;
        }
        bool halt = game || s_paused || s_away || (battery && set.pauseOnBattery);

        POINT c;
        if (!game && GetCursorPos(&c)) {
            // Parallax follows the cursor relative to the monitor it is on.
            MONITORINFO mi{};
            mi.cbSize = sizeof mi;
            GetMonitorInfoW(MonitorFromPoint(c, MONITOR_DEFAULTTONEAREST), &mi);
            float tx = (float)(c.x - mi.rcMonitor.left) / std::max(1L, mi.rcMonitor.right - mi.rcMonitor.left);
            float ty = 1 - (float)(c.y - mi.rcMonitor.top) / std::max(1L, mi.rcMonitor.bottom - mi.rcMonitor.top);
            float k = 1 - (float)exp(-dt * 3.5);
            mx += (std::clamp(tx, 0.f, 1.f) - mx) * k;
            my += (std::clamp(ty, 0.f, 1.f) - my) * k;
        }

        // Advance every distinct source once, however many monitors show it.
        std::set<Source*> live, all, fresh;
        for (auto& s : s_surf) {
            bool on = !halt && !s.covered;
            for (auto* p : {s.cur.get(), s.next.get(), s.old.get()}) if (p) { all.insert(p); if (!game && (on || (!p->Ready() && !p->suspended) || (s.dirty && p->suspended))) live.insert(p); }
        }
        for (auto* p : all) {
            bool on = live.count(p) != 0;
            if (on != p->active) { p->SetActive(on); p->idleAt = now; }
            // Out of sight for a while: keep the last frame on screen, release the decoder and its memory.
            if (!on && !p->suspended && now - p->idleAt > 20) { p->Suspend(); if (p->suspended) { g.Trim(); trimAt = now + 2; } }
            if (on && p->error.empty() && p->Update(g, dt)) fresh.insert(p);
        }

        if (trimAt && now > trimAt) { trimAt = 0; g.Trim(); }

        bool any = false;
        double interval = 1.0 / std::clamp(set.fpsCap, 10, 240);
        for (auto& s : s_surf) {
            if (s.next && !s.next->error.empty() && s.cur) { /* keep the working wallpaper, report the error below */ }
            else if (s.next && s.next->Ready()) { s.old = s.cur; s.cur = s.next; s.next.reset(); s.fade = s.old ? 0 : 1; s.dirty = true; }
            if (game || !s.cur || !s.cur->Ready()) continue;
            if (!s.hwnd && (!s_desk.parent || !CreateSurface(s))) { s.hwnd = nullptr; continue; }
            bool on = !halt && !s.covered;
            if (on) any = true;
            if (s.fade < 1) { s.fade = std::min(1.0, s.fade + dt / 0.7); s.dirty = true; if (s.fade >= 1) s.old.reset(); }
            bool due = s.dirty || (on && fresh.count(s.cur.get()));
            if (!due && on && s.cur->Continuous() && now >= s.nextDraw - 0.002) due = true;
            if (!due) continue;
            s.nextDraw = std::max(s.nextDraw + interval, now);
            s.dirty = false;
            float f = (float)(s.fade * s.fade * (3 - 2 * s.fade));
            if (s.old && s.old->Ready() && f < 1) s.old->Draw(g, s.rt.Get(), s.w, s.h, mx, my, 1);
            s.cur->Draw(g, s.rt.Get(), s.w, s.h, mx, my, s.old ? f : 1);
            {
                std::string cap;
                { std::lock_guard l(s_m); cap = s_capture; }
                if (!cap.empty() && SavePng(g, s.back.Get(), cap + std::to_string(&s - s_surf.data()) + ".png")) captured = true;
            }
            hr = s.sc->Present(0, 0);
            if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) { Log("device lost: %s", HrText(g.dev->GetDeviceRemovedReason()).c_str()); s_lost = true; s_stop = true; break; }
            if (!s.shown) { ShowWindow(s.hwnd, SW_SHOWNOACTIVATE); s.shown = true; }
            s.frames++;
        }

        if (now > nextStatus) {
            std::vector<MonitorStatus> st;
            for (auto& s : s_surf) {
                MonitorStatus o;
                static_cast<MonitorInfo&>(o) = s.mon;
                if (now - s.fpsAt > 0.9) { s.fps = (float)(s.frames / (now - s.fpsAt)); s.frames = 0; s.fpsAt = now; }
                o.fps = s.fps;
                Source* p = s.next ? s.next.get() : s.cur.get();
                if (p) { o.itemId = p->item.id; o.error = p->error; o.srcW = p->w; o.srcH = p->h; }
                o.state = !p ? 0 : !p->error.empty() ? 5 : game ? 6 : !p->Ready() && !p->suspended ? 1 : halt ? 4 : s.covered ? 3 : 2;
                st.push_back(o);
            }
            std::lock_guard l(s_m);
            s_status = st;
            if (captured) { s_capture.clear(); captured = false; }
            nextStatus = now + (game ? 1.0 : 0.2);
        }

        bool loading = false;
        for (auto& s : s_surf) if (!game && ((s.next && s.next->error.empty()) || (s.dirty && s.cur && s.cur->suspended))) loading = true;
        if (any) {
            // Between two video frames there is nothing to draw, so sleep through most of the gap
            // and only then start watching the display refresh. Timing of each frame is unchanged.
            bool onlyVideo = true;
            for (auto& s : s_surf) if (s.fade < 1 || s.next || (s.cur && (s.cur->Continuous() || !s.cur->Ready() || s.cur->item.kind != Kind::Video))) onlyVideo = false;
            if (!fresh.empty()) {
                double gap = now - lastFresh;
                lastFresh = now;
                frameGap = frameGap > 0 && gap < 0.1 ? std::min(gap, frameGap * 1.02) : gap < 0.1 ? gap : 0;
                double rest = frameGap * 0.55 - (Now() - now);
                if (onlyVideo && live.size() == 1 && rest > 0.004) Sleep((DWORD)(rest * 1000));
            }
            double t = Now();
            if (FAILED(DwmFlush()) || Now() - t < 0.0005) Sleep(4);
        } else MsgWaitForMultipleObjects(1, &s_wake, FALSE, loading ? 10 : game ? 1000 : 200, QS_ALLINPUT);
    }
    for (auto& s : s_surf) { s.cur.reset(); s.next.reset(); s.old.reset(); if (s.hwnd) DestroySurface(s); }
    s_surf.clear();
    g = Gfx();
    CoUninitialize();
}
}

namespace Engine {
bool Start() { s_wake = CreateEventW(nullptr, FALSE, FALSE, nullptr); s_thread = std::thread(Run); return true; }
void Stop() { s_stop = true; SetEvent(s_wake); if (s_thread.joinable()) s_thread.join(); }
static void Poke() { s_changed = true; SetEvent(s_wake); }
void SetWallpapers(std::map<std::string, Item> m) { { std::lock_guard l(s_m); s_want = std::move(m); } Poke(); }
void SetSettings(const Settings& s) { { std::lock_guard l(s_m); s_set = s; } Poke(); }
void SetPaused(bool p) { s_paused = p; SetEvent(s_wake); }
bool Paused() { return s_paused; }
bool Gaming() { return s_gaming; }
void SetAway(bool a) { s_away = a; SetEvent(s_wake); }
void DisplaysChanged() { s_redisplay = true; SetEvent(s_wake); }
void ExplorerRestarted() { s_deskRetry = 0; SetEvent(s_wake); }
std::vector<MonitorStatus> Status() { std::lock_guard l(s_m); return s_status; }
bool DeviceLost() { return s_lost; }
std::string AttachMode() { std::lock_guard l(s_m); return s_mode; }
void Capture(const std::string& p) { std::lock_guard l(s_m); s_capture = p; }
}