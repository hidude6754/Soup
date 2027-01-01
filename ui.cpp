#include "startup.h"
#include "version.h"
#include "ui.h"
#include "imgui_internal.h"
#include "imgui_stdlib.h"
#include "net.h"
#include "video.h"
#include <shellapi.h>
#include <shobjidl.h>
#include <algorithm>
#include <cmath>
#include <future>
#include <random>
#include <set>

std::atomic<bool> g_exitRequested{false};

// --- palette ----------------------------------------------------------
#define RGBA(r, g, b, a) IM_COL32(r, g, b, a)
static const ImU32 cBg = RGBA(10, 10, 10, 255), cPanel = RGBA(20, 20, 20, 255), cRaise = RGBA(32, 32, 32, 255), cHover = RGBA(48, 48, 48, 255),
                   cLine = RGBA(42, 42, 42, 255), cText = RGBA(246, 246, 246, 255), cDim = RGBA(163, 163, 163, 255), cAcc = RGBA(255, 255, 255, 255), cAccHi = RGBA(214, 214, 214, 255),
                   cOnAcc = RGBA(8, 8, 8, 255), cBad = RGBA(255, 120, 120, 255);
// Segoe Fluent Icons
#define I_SEARCH "\xEE\x9C\xA1"
#define I_GLOBE "\xEE\x9D\xB4"
#define I_LIB "\xEE\xA3\xB1"
#define I_DISPLAY "\xEE\x9F\xB4"
#define I_GEAR "\xEE\x9C\x93"
#define I_DOWN "\xEE\xA2\x96"
#define I_PLAY "\xEE\x9D\xA8"
#define I_PAUSE "\xEE\x9D\xA9"
#define I_HEART "\xEE\xAD\x91"
#define I_HEARTF "\xEE\xAD\x92"
#define I_CLOSE "\xEE\xA2\xBB"
#define I_MIN "\xEE\xA4\xA1"
#define I_MAX "\xEE\xA4\xA2"
#define I_RESTORE "\xEE\xA4\xA3"
#define I_TRASH "\xEE\x9D\x8D"
#define I_FOLDER "\xEE\xA0\xB8"
#define I_ADD "\xEE\x9C\x90"
#define I_LINK "\xEE\x9C\x9B"
#define I_SHUFFLE "\xEE\xA2\xB1"
#define I_CHECK "\xEE\x9C\xBE"
#define I_OPEN "\xEE\xA2\xA7"
#define I_LEFT "\xEE\x9D\xAB"
#define I_RIGHT "\xEE\x9D\xAC"
#define I_MUTE "\xEE\x9D\x8F"
#define I_SOUND "\xEE\x9D\xA7"
#define I_WARN "\xEE\x9E\xBA"

static Gfx* G;
static HWND H;
static float S = 1;
static ImFont *fReg, *fBold, *fHead, *fIcon;
static Library lib;
static std::vector<MonitorStatus> mons;
static std::vector<RECT> titleRects;
static int frameNo = 0;

// --- small drawing helpers --------------------------------------------
static ImVec2 V(float x, float y) { return ImVec2(x, y); }
static ImDrawList* DL() { return ImGui::GetWindowDrawList(); }
// ImGui sizes fonts by line height, not em; scale text so "15" reads like 15 px elsewhere on Windows.
static float Px(float px, ImFont* f) { return roundf(px * (f == fIcon ? 1.f : 1.2f) * S); }
static ImVec2 TextSize(const std::string& s, float px, ImFont* f = nullptr, float wrap = 0) { return (f ? f : fReg)->CalcTextSizeA(Px(px, f), FLT_MAX, wrap, s.c_str(), s.c_str() + s.size()); }
static void Text(ImVec2 p, ImU32 c, const std::string& s, float px = 15, ImFont* f = nullptr, float wrap = 0) { DL()->AddText(f ? f : fReg, Px(px, f), V(floorf(p.x), floorf(p.y)), c, s.c_str(), s.c_str() + s.size(), wrap); }
static std::string Ellipsis(const std::string& s, float px, float width, ImFont* f = nullptr) {
    if (TextSize(s, px, f).x <= width) return s;
    std::string r = s;
    while (!r.empty() && TextSize(r + "...", px, f).x > width) { while (!r.empty() && (r.back() & 0xC0) == 0x80) r.pop_back(); if (!r.empty()) r.pop_back(); }
    while (!r.empty() && r.back() == ' ') r.pop_back();
    return r + "...";
}
static ImU32 Mix(ImU32 a, ImU32 b, float t) { return ImGui::ColorConvertFloat4ToU32(ImLerp(ImGui::ColorConvertU32ToFloat4(a), ImGui::ColorConvertU32ToFloat4(b), t)); }
static ImU32 Fade(ImU32 c, float a) { return (c & 0x00FFFFFF) | ((ImU32)(((c >> 24) & 255) * ImSaturate(a)) << 24); }
static float Anim(ImGuiID id, float target, float speed = 14) {
    float* v = ImGui::GetStateStorage()->GetFloatRef(id, target);
    *v += (target - *v) * (1 - expf(-ImGui::GetIO().DeltaTime * speed));
    if (fabsf(*v - target) < 0.003f) *v = target;
    return *v;
}
static bool Hit(const char* id, ImVec2 size) {
    bool r = ImGui::InvisibleButton(id, V(std::max(1.f, size.x), std::max(1.f, size.y)), ImGuiButtonFlags_EnableNav);
    if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    return r;
}
static void FocusRing(float round) {
    if (ImGui::IsItemFocused() && ImGui::GetIO().NavVisible) DL()->AddRect(ImGui::GetItemRectMin() - V(2 * S, 2 * S), ImGui::GetItemRectMax() + V(2 * S, 2 * S), cText, round + 2 * S, 2 * S);
}
enum Style { Primary, Secondary, Ghost, Danger };
static bool Button(const char* id, const std::string& label, const char* icon, Style st, float width = 0, bool enabled = true) {
    float h = 42 * S, tw = TextSize(label, 15, fBold).x, iw = icon ? 16 * S + (label.empty() ? 0 : 9 * S) : 0;
    if (width <= 0) width = tw + iw + (label.empty() ? 26 : 42) * S;
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::BeginDisabled(!enabled);
    bool r = Hit(id, V(width, h));
    ImGui::EndDisabled();
    float hov = Anim(ImGui::GetItemID(), ImGui::IsItemHovered() && enabled ? 1.f : 0.f);
    if (ImGui::IsItemActive()) hov = 0.4f;
    ImU32 bg = st == Primary ? Mix(cAcc, cAccHi, hov) : st == Ghost ? Fade(cHover, hov) : st == Danger ? Mix(RGBA(70, 28, 30, 255), RGBA(96, 36, 38, 255), hov) : Mix(cRaise, cHover, hov);
    ImU32 fg = st == Primary ? cOnAcc : st == Danger ? RGBA(255, 176, 176, 255) : cText;
    if (!enabled) { bg = cRaise; fg = Fade(cDim, 0.6f); }
    DL()->AddRectFilled(p, p + V(width, h), bg, h / 2);
    std::string l = Ellipsis(label, 15, width - iw - 16 * S, fBold);
    tw = TextSize(l, 15, fBold).x;
    float x = p.x + (width - tw - iw) / 2;
    if (icon) Text(V(x, p.y + (h - 16 * S) / 2), fg, icon, 16, fIcon);
    Text(V(x + iw, p.y + (h - TextSize(l, 15, fBold).y) / 2), fg, l, 15, fBold);
    FocusRing(h / 2);
    return r;
}
static void Tip(const std::string& s) {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, V(10 * S, 7 * S));
    ImGui::SetTooltip("%s", s.c_str());
    ImGui::PopStyleVar();
}
static bool IconButton(const char* id, const char* icon, const char* tip, ImU32 color = cDim, float size = 36) {
    ImVec2 p = ImGui::GetCursorScreenPos(), z = V(size * S, size * S);
    bool r = Hit(id, z);
    float hov = Anim(ImGui::GetItemID(), ImGui::IsItemHovered() ? 1.f : 0.f);
    DL()->AddRectFilled(p, p + z, Fade(cHover, hov), z.y / 2);
    ImVec2 t = TextSize(icon, 16, fIcon);
    Text(p + (z - t) / 2, color == cDim ? Mix(cDim, cText, hov) : color, icon, 16, fIcon);
    if (tip && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) Tip(tip);
    FocusRing(z.y / 2);
    return r;
}
static bool Chip(const char* id, const std::string& label, bool on) {
    ImVec2 t = TextSize(label, 14), p = ImGui::GetCursorScreenPos(), z = V(t.x + 30 * S, 34 * S);
    bool r = Hit(id, z);
    float hov = Anim(ImGui::GetItemID(), ImGui::IsItemHovered() ? 1.f : 0.f);
    DL()->AddRectFilled(p, p + z, on ? cText : Mix(cPanel, cHover, hov), z.y / 2);
    if (!on) DL()->AddRect(p, p + z, cLine, z.y / 2);
    Text(p + (z - t) / 2, on ? cBg : Mix(cDim, cText, hov), label, 14);
    FocusRing(z.y / 2);
    return r;
}
// Flow layout for chips.
struct Flow {
    float x0, x1, gap, rowH; ImVec2 p;
    Flow(float width, float rh) : gap(8 * S), rowH(rh) { p = ImGui::GetCursorScreenPos(); x0 = p.x; x1 = p.x + width; }
    void Next(float w) { if (p.x > x0 && p.x + w > x1) { p.x = x0; p.y += rowH + gap; } ImGui::SetCursorScreenPos(p); p.x += w + gap; }
    void End() { ImGui::SetCursorScreenPos(V(x0, p.y + rowH)); ImGui::Dummy(V(1, 0)); }
};
static bool Segments(const char* id, std::initializer_list<const char*> opts, int* cur, float width) {
    ImVec2 p = ImGui::GetCursorScreenPos();
    float h = 36 * S, w = width / opts.size();
    DL()->AddRectFilled(p, p + V(width, h), cRaise, h / 2);
    ImGui::PushID(id);
    float a = Anim(ImGui::GetID("pos"), (float)*cur);
    DL()->AddRectFilled(p + V(a * w + 3 * S, 3 * S), p + V((a + 1) * w - 3 * S, h - 3 * S), cText, h / 2);
    int i = 0;
    bool ch = false;
    for (auto* o : opts) {
        ImGui::SetCursorScreenPos(p + V(i * w, 0));
        ImGui::PushID(i);
        if (Hit("s", V(w, h)) && *cur != i) { *cur = i; ch = true; }
        ImU32 c = *cur == i ? cBg : ImGui::IsItemHovered() ? cText : cDim;
        FocusRing(8 * S);
        ImGui::PopID();
        ImVec2 t = TextSize(o, 14);
        Text(p + V(i * w + (w - t.x) / 2, (h - t.y) / 2), c, o, 14);
        i++;
    }
    ImGui::PopID();
    ImGui::SetCursorScreenPos(p + V(0, h));
    ImGui::Dummy(V(width, 0));
    return ch;
}
// Returns 1 while changing, 2 when released.
static int Slide(const char* label, float* v, float lo, float hi, float def, const char* fmt, float mul, float width) {
    ImVec2 p = ImGui::GetCursorScreenPos();
    float h = 42 * S;
    ImGui::InvisibleButton(label, V(width, h), ImGuiButtonFlags_EnableNav);
    bool act = ImGui::IsItemActive(), hov = ImGui::IsItemHovered();
    if (hov) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    int r = 0;
    if (hov && ImGui::IsMouseDoubleClicked(0)) { *v = def; r = 2; }
    else if (act && (ImGui::IsMouseDragging(0, 2) || ImGui::IsMouseClicked(0))) {
        float n = lo + (hi - lo) * ImSaturate((ImGui::GetIO().MousePos.x - p.x - 6 * S) / (width - 12 * S));
        if (fabsf(n - def) < (hi - lo) * 0.015f) n = def;
        if (n != *v) { *v = n; r = 1; }
    } else if (ImGui::IsItemFocused() && ImGui::GetIO().NavVisible) {
        float d = (ImGui::IsKeyPressed(ImGuiKey_RightArrow) ? 1.f : 0.f) - (ImGui::IsKeyPressed(ImGuiKey_LeftArrow) ? 1.f : 0.f);
        if (d) { *v = std::clamp(*v + d * (hi - lo) / 40, lo, hi); r = 2; }
    }
    if (ImGui::IsItemDeactivated()) r = 2;
    char b[32];
    snprintf(b, sizeof b, fmt, *v * mul);
    Text(p + V(0, 2 * S), cDim, label, 14);
    Text(p + V(width - TextSize(b, 14).x, 2 * S), *v == def ? cDim : cText, b, 14);
    float y = p.y + 31 * S, t = (*v - lo) / (hi - lo), x = p.x + 6 * S + t * (width - 12 * S), z = p.x + 6 * S + (def - lo) / (hi - lo) * (width - 12 * S);
    DL()->AddRectFilled(V(p.x, y - 2 * S), V(p.x + width, y + 2 * S), cHover, 2 * S);
    DL()->AddRectFilled(V(std::min(x, z), y - 2 * S), V(std::max(x, z), y + 2 * S), cAcc, 2 * S);
    DL()->AddCircleFilled(V(x, y), (act ? 8 : hov ? 7.5f : 6.5f) * S, cText);
    FocusRing(6 * S);
    return r;
}
static bool Toggle(const char* label, const char* desc, bool* v, float width) {
    ImVec2 p = ImGui::GetCursorScreenPos();
    float h = (desc ? 58 : 42) * S;
    bool r = Hit(label, V(width, h));
    if (r) *v = !*v;
    float a = Anim(ImGui::GetItemID(), *v ? 1.f : 0.f);
    Text(p + V(0, (desc ? 9 : 11) * S), cText, label, 15);
    if (desc) Text(p + V(0, 31 * S), cDim, desc, 14);
    ImVec2 q = p + V(width - 42 * S, (h - 22 * S) / 2);
    DL()->AddRectFilled(q, q + V(42 * S, 22 * S), Mix(RGBA(70, 70, 70, 255), cAcc, a), 11 * S);
    DL()->AddCircleFilled(q + V(11 * S + a * 20 * S, 11 * S), 8 * S, *v ? cOnAcc : cText);
    FocusRing(6 * S);
    return r;
}
static void Gap(float h) { ImGui::Dummy(V(1, h * S)); }
static void Label(const std::string& s, ImU32 c = cText, float px = 15, ImFont* f = nullptr, float wrap = 0) {
    ImVec2 p = ImGui::GetCursorScreenPos(), z = TextSize(s, px, f, wrap);
    Text(p, c, s, px, f, wrap);
    ImGui::Dummy(z);
}
static ImVec2 picPan(0, 0);        // crop offset for the next pictures, -1..1
static void CoverUv(float tw, float th, float w, float h, float zoom, ImVec2& a, ImVec2& b) {
    float k = std::max(w / tw, h / th) * zoom, u = w / (tw * k), v = h / (th * k);
    ImVec2 c((1 - u) * .5f * picPan.x, (1 - v) * .5f * picPan.y);
    a = V(.5f - u / 2, .5f - v / 2) + c; b = V(.5f + u / 2, .5f + v / 2) + c;
}
static void Picture(ID3D11ShaderResourceView* srv, float tw, float th, ImVec2 p, ImVec2 z, float round, float zoom = 1, float alpha = 1) {
    if (!srv || tw < 1 || th < 1) return;
    ImVec2 a, b;
    CoverUv(tw, th, z.x, z.y, zoom, a, b);
    DL()->AddImageRounded((ImTextureID)(intptr_t)srv, p, p + z, a, b, Fade(RGBA(255, 255, 255, 255), alpha), round);
}
static void Badge(ImVec2 right, const std::string& s) {
    ImVec2 t = TextSize(s, 12, fBold), p = right - V(t.x + 14 * S, 0);
    DL()->AddRectFilled(p, p + V(t.x + 14 * S, 22 * S), RGBA(0, 0, 0, 170), 11 * S);
    Text(p + V(7 * S, (22 * S - t.y) / 2), cText, s, 12, fBold);
}

// --- thumbnails -------------------------------------------------------
// 16x9 softened copy used as an ambient glow behind the interface.
static Pixels Soften(const Pixels& s) {
    Pixels o;
    o.w = o.srcW = 16; o.h = o.srcH = 9;
    std::vector<float> a(16 * 9 * 3), b(a.size());
    for (int y = 0; y < 9; y++) for (int x = 0; x < 16; x++) {
        double c[3] = {};
        int n = 0, x1 = std::max(x * s.w / 16 + 1, (x + 1) * s.w / 16), y1 = std::max(y * s.h / 9 + 1, (y + 1) * s.h / 9);
        for (int j = y * s.h / 9; j < std::min(y1, s.h); j += 3) for (int i = x * s.w / 16; i < std::min(x1, s.w); i += 3) { const uint8_t* q = &s.bgra[((size_t)j * s.w + i) * 4]; for (int k = 0; k < 3; k++) c[k] += q[k]; n++; }
        for (int k = 0; k < 3; k++) a[(y * 16 + x) * 3 + k] = (float)(c[k] / std::max(1, n));
    }
    for (int pass = 0; pass < 2; pass++) {
        for (int y = 0; y < 9; y++) for (int x = 0; x < 16; x++) for (int k = 0; k < 3; k++) {
            float t = 0; int n = 0;
            for (int j = std::max(0, y - 1); j <= std::min(8, y + 1); j++) for (int i = std::max(0, x - 1); i <= std::min(15, x + 1); i++) { t += a[(j * 16 + i) * 3 + k]; n++; }
            b[(y * 16 + x) * 3 + k] = t / n;
        }
        a = b;
    }
    o.bgra.assign(16 * 9 * 4, 255);
    for (int i = 0; i < 16 * 9; i++) for (int k = 0; k < 3; k++) o.bgra[i * 4 + k] = (uint8_t)a[i * 3 + k];
    return o;
}
struct Thumb { int state = 0; Texture t, tiny; std::atomic<int> used{0}; float fade = 0; };
static std::map<std::string, std::shared_ptr<Thumb>> thumbs;

static Thumb* GetThumb(const std::string& key) {
    if (key.empty()) return nullptr;
    auto& t = thumbs[key];
    if (!t) t = std::make_shared<Thumb>();
    t->used = frameNo;
    if (t->state == 0) {
        t->state = 1;
        PoolPost([key, t, dev = G->dev] {
            // Scrolled past already? Skip the work; it will be asked for again if needed.
            extern std::atomic<int> g_frameA;
            if (g_frameA - t->used > 40) { UiPost([t] { t->state = 0; }); return; }
            Pixels px;
            bool ok = false;
            if (key.rfind("http", 0) == 0) {
                std::string f = CacheDir() + "\\" + HashHex(key) + ".jpg";
                HttpInfo i;
                if (!FileExists(f) && !HttpDownload(key, f, i, nullptr)) {}
                ok = DecodeImage(f, px, 960);
                if (!ok) DeleteFileW(W(f).c_str());
            } else if (key.rfind("hi|", 0) == 0) ok = DecodeImage(key.substr(3), px, 2200);
            else if (IsVideoExt(key)) ok = ShellThumb(key, px, 640, 360);
            else ok = DecodeImage(key, px, 960);
            Texture tex, tiny;
            ok = ok && CreateTexture(dev.Get(), px, tex);
            if (ok) CreateTexture(dev.Get(), Soften(px), tiny);
            UiPost([t, ok, tex, tiny] { t->t = tex; t->tiny = tiny; t->state = ok ? 2 : 3; });
        });
    }
    if (t->state == 2) t->fade = std::min(1.f, t->fade + ImGui::GetIO().DeltaTime * 5);
    return t.get();
}
std::atomic<int> g_frameA{0};
static void EvictThumbs() {
    if (thumbs.size() < 260) return;
    for (auto it = thumbs.begin(); it != thumbs.end();) it = it->second->state != 1 && frameNo - it->second->used > 900 ? thumbs.erase(it) : std::next(it);
}

// Live miniature of a scene.
struct SceneView {
    struct R { ComPtr<ID3DBlob> b; std::string err; };
    std::string code; std::future<R> job; ComPtr<ID3D11PixelShader> ps; Texture rt; std::string err; int drawn = -1; int used = 0;
};
static std::map<std::string, std::unique_ptr<SceneView>> scenes;
static SceneView* GetScene(const std::string& key, const std::string& code, const Adjust& adj, int w, int h, double time) {
    auto& s = scenes[key];
    if (!s) s = std::make_unique<SceneView>();
    s->used = frameNo;
    if (s->job.valid()) {
        if (s->job.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            auto r = s->job.get();
            s->err = r.err;
            if (r.b) { ComPtr<ID3D11PixelShader> ps; if (SUCCEEDED(G->dev->CreatePixelShader(r.b->GetBufferPointer(), r.b->GetBufferSize(), nullptr, &ps))) s->ps = ps; }
        }
    } else if (s->code != code) {
        s->code = code;
        s->job = std::async(std::launch::async, [code] { SceneView::R r; r.b = CompileScene(code, r.err); return r; });
    }
    if (s->ps && s->drawn != frameNo) {
        if (s->rt.w != w || s->rt.h != h) CreateTarget(G->dev.Get(), w, h, s->rt);
        ImVec2 m = ImGui::GetIO().MousePos, d = ImGui::GetIO().DisplaySize;
        bool in = ImGui::IsMousePosValid();
        DrawScene(*G, s->ps.Get(), s->rt.rtv.Get(), w, h, time, in ? ImSaturate(m.x / d.x) : .5f, in ? 1 - ImSaturate(m.y / d.y) : .5f, adj, 1);
        s->drawn = frameNo;
    }
    return s.get();
}

// --- online previews ----------------------------------------------------
static std::map<std::string, std::shared_ptr<WebItem>> details;
static std::shared_ptr<WebItem> Detail(const WebItem& w) {
    auto& d = details[w.id];
    if (!d) d = std::make_shared<WebItem>(w);
    if (d->detail == 0) {
        d->detail = 1;
        WebItem c = *d;
        PoolPost([c]() mutable { FetchDetail(c); UiPost([c] { details[c.id] = std::make_shared<WebItem>(c); }); });
    }
    return d;
}
struct FileState { int state = 0; std::string path, error; };
static std::map<std::string, std::shared_ptr<FileState>> previewFiles;
static std::shared_ptr<FileState> PreviewFile(const std::string& url) {
    auto& f = previewFiles[url];
    if (!f) {
        f = std::make_shared<FileState>();
        f->path = CacheDir() + "\\" + HashHex(url) + ".mp4";
        if (FileExists(f->path)) { f->state = 2; return f; }
        f->state = 1;
        PoolPost([f, url] {
            HttpInfo i;
            bool ok = HttpDownload(url, f->path, i, nullptr);
            UiPost([f, ok, i] { f->state = ok ? 2 : 3; f->error = i.error; });
        });
    }
    return f;
}
struct Preview {
    std::string key;
    VideoPlayer v;
    bool opened = false;
    void Clear() { if (!key.empty()) { v.Close(); key.clear(); opened = false; } }
    // path: file ready to play ("" while still loading)
    void Play(const std::string& k, const std::string& path) {
        if (Engine::Gaming()) { Clear(); return; }
        if (k != key) { Clear(); key = k; }
        if (!opened && !path.empty()) { opened = true; v.Open(*G, path, true); }
        if (opened) v.Update(*G);
    }
    bool Ready() const { return opened && v.hasFrame; }
};
static Preview panelPv, hoverPv, heroPv;

// --- app state ----------------------------------------------------------
enum Page { Discover, LibraryPage, Displays, SettingsPage };
static int page = Discover;
struct Feed {
    int source = 0, category = 0;
    std::string search, next, error;
    std::vector<WebItem> items;
    std::set<std::string> ids;
    bool loading = false, started = false;
    int gen = 0;
};
static Feed feed;
static std::string searchText, libSearch, linkText;
static int libFilter = 0;
static bool linkOpen = false, linkFocus = false;
static std::string selWeb, selItem;       // open side panel
static WebItem selWebItem;
static std::set<std::string> chosen;      // monitors to apply to; empty = all
static std::string dispSel;
static std::string confirmRemove;
static std::vector<std::shared_ptr<Download>> downloads;
struct Toast { std::string text; bool bad; double at; };
static std::vector<Toast> toasts;
static double rotateAt = 0;
static std::string hoverId;
static double hoverAt = 0;
static std::vector<std::string> listIds;  // what the arrows step through in the viewer
static int heroI = 0, heroPrev = -1;
static double heroAt = 0, pageAt = 0;
static Texture logoTex, gradTex, gradLeftTex, stageTex;
static bool saveSoon = false;
static double saveAt = 0;

static void Say(const std::string& s, bool bad = false) { toasts.push_back({s, bad, Now()}); if (toasts.size() > 3) toasts.erase(toasts.begin()); }
static void PushEngine() {
    std::map<std::string, Item> m;
    for (auto& a : lib.assigned) if (Item* i = lib.Find(a.second)) m[a.first] = *i;
    Engine::SetWallpapers(m);
}
static void TouchSave() { saveSoon = true; saveAt = Now() + 0.6; }
static std::vector<std::string> Targets() {
    std::vector<std::string> r;
    for (auto& m : mons) if (chosen.empty() || chosen.count(m.key)) r.push_back(m.key);
    if (r.empty()) for (auto& m : mons) r.push_back(m.key);
    return r;
}
static void Apply(const std::string& id, const std::vector<std::string>& where) {
    for (auto& k : where) lib.assigned[k] = id;
    rotateAt = Now() + lib.settings.rotateMinutes * 60.0;
    lib.Save();
    PushEngine();
}
static void Reload() {
    feed.gen++;
    feed.items.clear(); feed.ids.clear(); feed.next.clear(); feed.error.clear();
    feed.loading = false; feed.started = false;
    selWeb.clear();
    heroI = 0; heroPrev = -1; heroAt = Now(); heroPv.Clear();
}
static void LoadMore() {
    if (feed.loading || (feed.started && feed.next.empty())) return;
    std::string url = feed.started ? feed.next : !feed.search.empty() ? SearchUrl(feed.source, feed.search) : Categories(feed.source)[feed.category].query;
    feed.loading = feed.started = true;
    feed.error.clear();
    PoolPost([url, src = feed.source, gen = feed.gen] {
        WebPage p = FetchPage(src, url);
        UiPost([p, gen, url] {
            if (gen != feed.gen) return;
            feed.loading = false;
            feed.error = p.error;
            feed.next = p.error.empty() ? p.next : url;
            for (auto& i : p.items) if (feed.ids.insert(i.id).second) feed.items.push_back(i);
        });
    });
}
static std::shared_ptr<Download> ActiveDownload(const std::string& id) { for (auto& d : downloads) if (d->itemId == id && d->state < 2) return d; return nullptr; }
static void GetWallpaper(const WebItem& w, const WebFile& f, bool apply) {
    if (ActiveDownload(w.id)) return;
    auto where = apply ? Targets() : std::vector<std::string>();
    downloads.push_back(StartDownload(w, f, [where](Item it) {
        lib.Add(it);
        if (!where.empty()) { Apply(it.id, where); Say(it.title + " is on your desktop"); }
        else { PushEngine(); Say(it.title + " is in your library"); }
    }));
}
static void Import(const std::vector<std::string>& files, bool open) {
    for (auto& f : files) ImportFile(f, [open](Item it, std::string err) {
        if (!err.empty()) { Say(err, true); return; }
        lib.Add(it);
        if (open) { page = LibraryPage; libFilter = 0; libSearch.clear(); selWeb.clear(); selItem = it.id; }
        Say(it.title + " is in your library");
    });
}
void UiDrop(std::vector<std::string> f) { Import(f, true); }
static void PickFiles() {
    ComPtr<IFileOpenDialog> d;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d)))) return;
    COMDLG_FILTERSPEC f[] = {{L"Videos and images", L"*.mp4;*.m4v;*.mov;*.webm;*.mkv;*.avi;*.wmv;*.jpg;*.jpeg;*.png;*.bmp;*.webp;*.tif;*.tiff;*.jxl;*.avif;*.heic"}};
    d->SetFileTypes(1, f);
    d->SetOptions(FOS_ALLOWMULTISELECT | FOS_FILEMUSTEXIST | FOS_FORCEFILESYSTEM);
    d->SetTitle(L"Add wallpapers");
    ComPtr<IShellItemArray> a;
    if (d->Show(H) != S_OK || FAILED(d->GetResults(&a))) return;
    DWORD n = 0;
    a->GetCount(&n);
    std::vector<std::string> v;
    for (DWORD i = 0; i < n; i++) {
        ComPtr<IShellItem> it;
        PWSTR p = nullptr;
        if (SUCCEEDED(a->GetItemAt(i, &it)) && SUCCEEDED(it->GetDisplayName(SIGDN_FILESYSPATH, &p))) { v.push_back(U8(p)); CoTaskMemFree(p); }
    }
    Import(v, v.size() == 1);
}
static void OpenExternal(const std::string& u) { if (u.rfind("http", 0) == 0) ShellExecuteW(nullptr, L"open", W(u).c_str(), nullptr, nullptr, SW_SHOWNORMAL); }
static void Reveal(const std::string& p) { ShellExecuteW(nullptr, L"open", L"explorer.exe", W("/select,\"" + p + "\"").c_str(), nullptr, SW_SHOWNORMAL); }

void UiNext() {
    std::vector<std::string> pool;
    std::set<std::string> cur;
    for (auto& a : lib.assigned) cur.insert(a.second);
    for (auto& i : lib.items) if (!cur.count(i.id) && (!lib.settings.rotateFavourites || i.fav) && (i.kind == Kind::Scene || FileExists(i.path))) pool.push_back(i.id);
    if (pool.empty()) { Say(lib.settings.rotateFavourites ? "Add more favourites to shuffle between" : "Nothing else in your library yet"); return; }
    static std::mt19937 rng(std::random_device{}());
    std::vector<std::string> where;
    for (auto& a : lib.assigned) where.push_back(a.first);
    if (where.empty()) for (auto& m : mons) where.push_back(m.key);
    Apply(pool[rng() % pool.size()], where);
}
void UiTogglePause() { Engine::SetPaused(!Engine::Paused()); }
bool UiCloseToTray() { return lib.settings.closeToTray; }

static std::wstring ExePath() { wchar_t e[MAX_PATH]; GetModuleFileNameW(nullptr, e, MAX_PATH); return e; }

// --- shared pieces ------------------------------------------------------
static const char* KindName(Kind k) { return k == Kind::Video ? "Video" : k == Kind::Image ? "Image" : "Live scene"; }
static std::string ResName(int w, int h) {
    int l = std::max(w, h);
    return l >= 7600 ? "8K" : l >= 5000 ? "5K" : l >= 3800 ? "4K" : l >= 2500 ? "1440p" : l >= 1900 ? "HD" : "";
}
static void ItemPicture(const Item& it, ImVec2 p, ImVec2 z, float round, float zoom, bool live) {
    if (it.kind == Kind::Scene) {
        bool port = z.y > z.x;
        auto* s = GetScene(it.id + (port ? "|p" : ""), it.code, it.adj, port ? 270 : 640, port ? 480 : 360, Now() * it.adj.speed + 30);
        if (s->ps) Picture(s->rt.srv.Get(), (float)s->rt.w, (float)s->rt.h, p, z, round, zoom);
        return;
    }
    if (live && it.kind == Kind::Video && panelPv.key == it.id && panelPv.Ready()) { Picture(panelPv.v.tex.srv.Get(), (float)panelPv.v.w, (float)panelPv.v.h, p, z, round, zoom); return; }
    std::string key = !it.thumb.empty() && FileExists(it.thumb) ? it.thumb : it.path;
    Thumb* t = GetThumb(key);
    if (t && t->state == 2) Picture(t->t.srv.Get(), (float)t->t.w, (float)t->t.h, p, z, round, zoom, t->fade);
    else if (t && t->state == 3) { ImVec2 q = TextSize(I_WARN, 22, fIcon); Text(p + (z - q) / 2, cDim, I_WARN, 22, fIcon); }
}
static bool IsLive(const std::string& id) { for (auto& a : lib.assigned) if (a.second == id) return true; return false; }

// Miniature of the real display arrangement. Returns the clicked monitor key.
static std::string MonitorMap(ImVec2 box, const std::function<bool(const std::string&)>& selected, bool labels) {
    std::string clicked;
    ImVec2 o = ImGui::GetCursorScreenPos();
    if (!mons.empty()) {
        RECT b = mons[0].rc;
        for (auto& m : mons) UnionRect(&b, &b, &m.rc);
        float k = std::min(box.x / (b.right - b.left), box.y / (b.bottom - b.top));
        ImVec2 off = o + V((box.x - (b.right - b.left) * k) / 2, (box.y - (b.bottom - b.top) * k) / 2);
        for (auto& m : mons) {
            ImVec2 p = off + V((m.rc.left - b.left) * k, (m.rc.top - b.top) * k) + V(3 * S, 3 * S), z = V((m.rc.right - m.rc.left) * k, (m.rc.bottom - m.rc.top) * k) - V(6 * S, 6 * S);
            ImGui::SetCursorScreenPos(p);
            if (Hit(m.key.c_str(), z)) clicked = m.key;
            bool sel = selected(m.key), hov = ImGui::IsItemHovered();
            float r = 7 * S;
            DL()->AddRectFilled(p, p + z, cRaise, r);
            auto a = lib.assigned.find(m.key);
            if (Item* it = a == lib.assigned.end() ? nullptr : lib.Find(a->second)) {
                // Show the same crop the real display uses.
                bool crop = it->kind != Kind::Scene && it->adj.fit == 0;
                if (crop) picPan = V(it->adj.panX, it->adj.panY);
                ItemPicture(*it, p, z, r, crop ? it->adj.zoom : 1, false);
                picPan = V(0, 0);
            }
            if (!sel) DL()->AddRectFilled(p, p + z, RGBA(10, 10, 10, hov ? 90 : 165), r);
            DL()->AddRect(p, p + z, sel ? cAcc : hov ? cDim : cLine, r, (sel ? 2.5f : 1) * S);
            if (sel && !labels && z.x > 34 * S) { ImVec2 c = p + V(z.x - 13 * S, 13 * S); DL()->AddCircleFilled(c, 8 * S, cAcc); ImVec2 t = TextSize(I_CHECK, 10, fIcon); Text(c - t / 2, cOnAcc, I_CHECK, 10, fIcon); }
            if (labels) {
                std::string n = Ellipsis(m.name, 14, z.x - 24 * S, fBold), d = std::to_string(m.rc.right - m.rc.left) + " x " + std::to_string(m.rc.bottom - m.rc.top);
                DL()->AddRectFilledMultiColor(p + V(1, z.y - 64 * S), p + z - V(1, 8 * S), 0, 0, RGBA(0, 0, 0, 200), RGBA(0, 0, 0, 200));
                DL()->AddRectFilled(p + V(1, z.y - 8 * S), p + z - V(1, 1), RGBA(0, 0, 0, 200), r, ImDrawFlags_RoundBottom);
                Text(p + V(12 * S, z.y - 48 * S), cText, n, 14, fBold);
                Text(p + V(12 * S, z.y - 27 * S), RGBA(200, 204, 210, 255), d, 13);
            }
            if (hov && !labels) Tip(m.name + "\n" + std::to_string(m.rc.right - m.rc.left) + " x " + std::to_string(m.rc.bottom - m.rc.top));
        }
    }
    ImGui::SetCursorScreenPos(o);
    ImGui::Dummy(box);
    return clicked;
}
static std::string StateText(const MonitorStatus& m) {
    char b[96];
    switch (m.state) {
    case 0: return "No wallpaper set";
    case 1: return "Loading";
    case 2:
        if (m.srcW) { snprintf(b, sizeof b, "Playing %d x %d at %.0f fps", m.srcW, m.srcH, m.fps); return b; }
        snprintf(b, sizeof b, "Playing at %.0f fps", m.fps);
        return b;
    case 3: return "Paused while a window covers this display";
    case 6: return "Resting while you play";
    case 4: return Engine::Paused() ? "Paused" : "Paused to save power";
    default: return m.error;
    }
}
static void Adjustments(Item& it, float w) {
    int r = 0;
    if (it.kind != Kind::Scene) {
        Label("How it fills the screen", cDim, 14);
        Gap(2);
        if (Segments("fit", {"Fill", "Fit", "Stretch"}, &it.adj.fit, w)) r = 2;
        Gap(4);
        if (it.adj.fit == 0) {
            r |= Slide("Position left to right", &it.adj.panX, -1, 1, 0, "%+.0f", 100, w);
            r |= Slide("Position up and down", &it.adj.panY, -1, 1, 0, "%+.0f", 100, w);
        }
        r |= Slide("Zoom", &it.adj.zoom, 1, 3, 1, "%.0f%%", 100, w);
    }
    if (it.kind != Kind::Image) r |= Slide("Speed", &it.adj.speed, 0.25f, 2, 1, "%.2fx", 1, w);
    if (it.kind == Kind::Image) r |= Slide("Motion", &it.adj.motion, 0, 1, 0.5f, "%.0f%%", 100, w);
    if (it.kind == Kind::Video) r |= Slide("Sound", &it.adj.volume, 0, 1, 0, "%.0f%%", 100, w);
    r |= Slide("Brightness", &it.adj.bright, 0.2f, 1.6f, 1, "%.0f%%", 100, w);
    r |= Slide("Contrast", &it.adj.contrast, 0.5f, 1.5f, 1, "%.0f%%", 100, w);
    r |= Slide("Colour", &it.adj.sat, 0, 2, 1, "%.0f%%", 100, w);
    r |= Slide("Hue shift", &it.adj.hue, -1, 1, 0, "%+.0f", 180, w);
    Gap(4);
    if (Button("reset", "Reset these settings", nullptr, Secondary, w)) { it.adj = Adjust(); r = 2; }
    if (r) { PushEngine(); TouchSave(); }
}
static void ProgressRow(Download& d, float w) {
    ImVec2 p = ImGui::GetCursorScreenPos();
    float t = d.total ? (float)((double)d.got / d.total) : 0;
    DL()->AddRectFilled(p, p + V(w, 42 * S), cRaise, 21 * S);
    DL()->AddRectFilled(p, p + V(std::max(42 * S, w * ImSaturate(t)), 42 * S), RGBA(92, 92, 92, 255), 21 * S);
    std::string s = d.state == 0 ? "Waiting" : d.total ? std::to_string((int)(ImSaturate(t) * 100)) + "%   " + HumanSize(d.got) + " of " + HumanSize(d.total) : HumanSize(d.got);
    Text(p + V(20 * S, (42 * S - TextSize(s, 15, fBold).y) / 2), cText, s, 15, fBold);
    ImGui::SetCursorScreenPos(p + V(w - 39 * S, 3 * S));
    if (IconButton("cancel", I_CLOSE, "Cancel download", cText)) d.cancel = true;
    ImGui::SetCursorScreenPos(p + V(0, 42 * S));
    ImGui::Dummy(V(w, 0));
}

// --- gallery pieces -------------------------------------------------------
static float Ease(float t) { t = ImSaturate(t); return 1 - (1 - t) * (1 - t) * (1 - t); }
static void Glow(Thumb* t, ImVec2 p, ImVec2 z, float alpha) {
    if (!t || t->state != 2 || !t->tiny.srv) return;
    DL()->AddImage((ImTextureID)(intptr_t)t->tiny.srv.Get(), p, p + z, V(.06f, .1f), V(.94f, .9f), Fade(RGBA(255, 255, 255, 255), alpha * t->fade));
    DL()->AddImage((ImTextureID)(intptr_t)gradTex.srv.Get(), p, p + z + V(0, 1));
}
static void Shade(ImVec2 p, ImVec2 z, float from, float round, float a = .84f) {   // dark fade over the lower part
    ImVec2 q = p + V(0, z.y * from);
    DL()->AddImageRounded((ImTextureID)(intptr_t)gradTex.srv.Get(), q, p + z, V(0, 0), V(1, 1), Fade(RGBA(255, 255, 255, 255), a), round, ImDrawFlags_RoundBottom);
}
// Scrolls with a short glide. Call right after BeginChild with NoScrollWithMouse.
static void SmoothScroll() {
    struct St { float target = 0, last = 0; };
    static std::map<ImGuiID, St> all;
    St& s = all[ImGui::GetCurrentWindow()->ID];
    float y = ImGui::GetScrollY(), mx = ImGui::GetScrollMaxY(), wheel = ImGui::GetIO().MouseWheel;
    if (fabsf(y - s.last) > 2) s.target = y;                     // moved by the scrollbar or a page change
    if (wheel && ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem)) s.target -= wheel * 130 * S;
    s.target = ImClamp(s.target, 0.f, mx);
    float n = y + (s.target - y) * (1 - expf(-ImGui::GetIO().DeltaTime * 16));
    if (fabsf(n - s.target) < 1) n = s.target;
    if (n != y) ImGui::SetScrollY(n);
    s.last = n;
}
static void PageTitle(const std::string& s, const std::string& sub = "") {
    ImVec2 p = ImGui::GetCursorScreenPos(), z = TextSize(s, 32, fHead);
    Text(p, cText, s, 32, fHead);
    if (!sub.empty()) Text(p + V(z.x + 14 * S, z.y - 29 * S), cDim, sub, 15);
    ImGui::Dummy(z);
}
static bool SearchField(const char* id, const char* hint, std::string* s, float w, ImGuiInputTextFlags fl = 0) {
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::SetNextItemWidth(w);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, V(44 * S, 11 * S));
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_F)) ImGui::SetKeyboardFocusHere();
    bool r = ImGui::InputTextWithHint(id, hint, s, fl);
    ImGui::PopStyleVar();
    Text(p + V(17 * S, (ImGui::GetItemRectSize().y - 16 * S) / 2), cDim, I_SEARCH, 16, fIcon);
    return r;
}
static float SearchH() { return Px(15, fReg) + 22 * S; }

enum { CardOpen = 1, CardAct = 2, CardFav = 4, CardDouble = 8 };
struct CardInfo { std::string title, sub, badge, tip; const char* act = nullptr; bool live = false, canFav = false, fav = false; };
static int Card(const char* id, ImVec2 z, const CardInfo& c, const std::function<void(ImVec2, float, bool)>& paint) {
    int r = 0;
    ImVec2 p = ImGui::GetCursorScreenPos();
    float round = 16 * S;
    ImGui::PushID(id);
    ImGui::SetNextItemAllowOverlap();
    if (Hit("card", z)) r |= CardOpen;
    bool focus = ImGui::IsItemFocused() && ImGui::GetIO().NavVisible;
    bool over = ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(p, p + z);
    if (over && ImGui::IsMouseDoubleClicked(0)) r |= CardDouble;
    float h = Anim(ImGui::GetID("h"), over || focus ? 1.f : 0.f, 11);
    DL()->AddRectFilled(p, p + z, cPanel, round);
    paint(p, 1 + .06f * h, over);
    Shade(p, z, .42f, round);
    float lift = 3 * S * h, tw = z.x - 32 * S - (c.act ? 44 * S * h : 0);
    float ty = p.y + z.y - 50 * S - lift, tx = p.x + 16 * S;
    Text(V(tx, ty), cText, Ellipsis(c.title, 15, tw, fBold), 15, fBold);
    if (c.live) { DL()->AddCircleFilled(V(tx + 4 * S, ty + 31.5f * S), 4 * S, cText); DL()->AddCircle(V(tx + 4 * S, ty + 31.5f * S), (6 + 1.5f * sinf((float)ImGui::GetTime() * 3)) * S, Fade(cText, .35f), 0, 1.2f * S); tx += 17 * S; tw -= 17 * S; }
    Text(V(tx, ty + 22 * S), RGBA(200, 200, 200, 255), Ellipsis(c.sub, 13, tw), 13);
    if (!c.badge.empty()) Badge(p + V(z.x - 12 * S, 12 * S), c.badge);
    if (c.canFav && (c.fav || h > .02f)) {
        ImVec2 q = p + V(10 * S, 10 * S);
        DL()->AddCircleFilled(q + V(17 * S, 17 * S), 17 * S, Fade(RGBA(0, 0, 0, 170), c.fav ? 1 : h));
        ImGui::SetCursorScreenPos(q);
        if (Hit("fav", V(34 * S, 34 * S))) r = CardFav;
        const char* ic = c.fav ? I_HEARTF : I_HEART;
        Text(q + V(17 * S, 17.5f * S) - TextSize(ic, 15, fIcon) / 2, Fade(cText, c.fav ? 1 : h), ic, 15, fIcon);
    }
    if (c.act && h > .02f) {
        ImVec2 q = p + z - V(50 * S, 50 * S + lift);
        ImGui::SetCursorScreenPos(q);
        if (Hit("act", V(38 * S, 38 * S))) r = CardAct;
        bool ah = ImGui::IsItemHovered();
        if (ah && !c.tip.empty()) Tip(c.tip);
        DL()->AddCircleFilled(q + V(19 * S, 19 * S), (ah ? 20.5f : 19) * S, Fade(cAcc, h));
        Text(q + V(19 * S, 19.5f * S) - TextSize(c.act, 16, fIcon) / 2, Fade(cOnAcc, h), c.act, 16, fIcon);
    }
    if (h > .01f) DL()->AddRect(p, p + z, Fade(cText, h * (focus ? 1 : .55f)), round, 1.6f * S);
    ImGui::PopID();
    return r;
}
struct Grid {
    int cols; float w, h, gap, x0, y0; int i = 0;
    Grid(float avail) {
        gap = 18 * S;
        cols = std::max(2, (int)((avail + gap) / (296 * S + gap)));
        w = floorf((avail - gap * (cols - 1)) / cols);
        h = floorf(w * .61f);
        ImVec2 p = ImGui::GetCursorScreenPos();
        x0 = p.x; y0 = p.y;
    }
    bool Cell() {                 // false when off screen
        float y = y0 + (i / cols) * (h + gap);
        ImGui::SetCursorScreenPos(V(x0 + (i % cols) * (w + gap), y));
        i++;
        float top = ImGui::GetWindowPos().y;
        return y + h > top - 40 * S && y < top + ImGui::GetWindowHeight() + 300 * S;
    }
    void End() { int rows = (i + cols - 1) / cols; ImGui::SetCursorScreenPos(V(x0, y0 + rows * (h + gap))); ImGui::Dummy(V(1, 1)); }
};
struct Box {                      // rounded section whose height follows its content
    ImVec2 p; float w, pad;
    Box(float width, float padding = 24) : w(width), pad(padding * S) {
        p = ImGui::GetCursorScreenPos();
        DL()->ChannelsSplit(2);
        DL()->ChannelsSetCurrent(1);
        ImGui::Dummy(V(1, pad - 4 * S));
        ImGui::Indent(pad);
    }
    float Inner() const { return w - pad * 2; }
    void End() {
        ImGui::Unindent(pad);
        float y = ImGui::GetCursorScreenPos().y + pad - 4 * S;
        DL()->ChannelsSetCurrent(0);
        DL()->AddRectFilled(p, V(p.x + w, y), cPanel, 20 * S);
        DL()->ChannelsMerge();
        ImGui::SetCursorScreenPos(V(p.x, y));
        ImGui::Dummy(V(1, 0));
    }
};
static void Select(const std::string& id) {
    confirmRemove.clear();
    if (page == Discover) { for (auto& i : feed.items) if (i.id == id) { selWeb = id; selWebItem = i; selItem.clear(); } }
    else { selItem = id; selWeb.clear(); }
}
static void Go(int p) {
    if (page == p) { selWeb.clear(); selItem.clear(); return; }
    page = p; pageAt = Now();
    selWeb.clear(); selItem.clear(); confirmRemove.clear();
    if (p != LibraryPage) chosen.clear();
}

// Stills: the real image, fetched once into the cache, for the large views.
static Thumb* FullStill(const WebItem& d) {
    if (d.moving || d.files.empty() || d.files[0].size > 30000000) return nullptr;
    auto f = PreviewFile(d.files[0].url);
    return f->state == 2 ? GetThumb("hi|" + f->path) : nullptr;
}

// --- viewer ------------------------------------------------------------------
static void TargetPicker(float w) {
    if (mons.size() < 2) return;
    Label("Show on", RGBA(200, 200, 200, 255), 14);
    Gap(4);
    std::string c = MonitorMap(V(w, 112 * S), [](const std::string& k) { return chosen.empty() || chosen.count(k); }, false);
    if (!c.empty()) {
        if (chosen.empty()) for (auto& m : mons) chosen.insert(m.key);
        if (chosen.count(c)) { if (chosen.size() > 1) chosen.erase(c); } else chosen.insert(c);
        if (chosen.size() == mons.size()) chosen.clear();
    }
    Gap(12);
}
static void SetButton(Item& i, float w) {
    auto t = Targets();
    bool all = !t.empty();
    for (auto& k : t) { auto a = lib.assigned.find(k); if (a == lib.assigned.end() || a->second != i.id) all = false; }
    if (all) { if (Button("off", "Take off the desktop", nullptr, Secondary, w)) { for (auto& k : t) lib.assigned.erase(k); lib.Save(); PushEngine(); } }
    else if (Button("set", "Set as wallpaper", I_CHECK, Primary, w)) Apply(i.id, t);
}
static Thumb* ViewThumb() {
    if (!selWeb.empty()) return GetThumb(selWebItem.thumb);
    Item* it = lib.Find(selItem);
    return it && it->kind != Kind::Scene ? GetThumb(!it->thumb.empty() && FileExists(it->thumb) ? it->thumb : it->path) : nullptr;
}
static void Viewer(ImVec2 pos, ImVec2 size) {
    static double openedAt = 0;
    static int lastFrame = -10;
    if (lastFrame < frameNo - 1) { openedAt = Now(); ImGui::SetNextWindowFocus(); }
    lastFrame = frameNo;
    float in = Ease((float)(Now() - openedAt) / .28f);
    ImGui::SetNextWindowPos(pos);
    ImGui::SetNextWindowSize(size);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, cBg);
    ImGui::Begin("viewer", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoNav);
    ImGui::PopStyleColor();
    bool web = !selWeb.empty();
    std::string cur = web ? selWeb : selItem;
    Item* it = lib.Find(cur);
    std::shared_ptr<WebItem> d = web ? Detail(selWebItem) : nullptr;
    Thumb* small = ViewThumb();
    Glow(small, V(0, 0), pos + size, .34f);

    float m = 40 * S, cw = 350 * S, aspect = 16.f / 9;
    if (!web) for (auto& x : mons) if (chosen.size() == 1 ? chosen.count(x.key) != 0 : x.primary) aspect = (float)(x.rc.right - x.rc.left) / std::max(1L, x.rc.bottom - x.rc.top);
    ImVec2 area = V(size.x - cw - m * 3 - 44 * S, size.y - m * 2), z = V(area.x, area.x / aspect);
    if (z.y > area.y) z = V(area.y * aspect, area.y);
    z = V(floorf(z.x), floorf(z.y));
    ImVec2 p = pos + V(floorf(m + 22 * S + (area.x - z.x) / 2), floorf(m + (area.y - z.y) / 2 + (1 - in) * 24 * S));
    float round = 20 * S;
    DL()->AddRectFilled(p, p + z, cPanel, round);

    bool loading = false;
    if (web) {
        std::string file;
        if (d->moving && d->detail == 2 && !d->preview.empty()) { auto f = PreviewFile(d->preview); if (f->state == 2) file = f->path; loading = f->state == 1; }
        if (d->detail == 1) loading = d->moving;
        if (d->moving) panelPv.Play(d->id, file); else panelPv.Clear();
        if (small && small->state == 2) Picture(small->t.srv.Get(), (float)small->t.w, (float)small->t.h, p, z, round, 1, small->fade * in);
        if (!d->moving) {
            if (Thumb* b = FullStill(*d); b && b->state == 2) Picture(b->t.srv.Get(), (float)b->t.w, (float)b->t.h, p, z, round, 1, b->fade * in);
            else loading = !d->files.empty() && d->files[0].size <= 30000000 && !(b && b->state == 3);
        }
        if (panelPv.Ready()) Picture(panelPv.v.tex.srv.Get(), (float)panelPv.v.w, (float)panelPv.v.h, p, z, round, 1, in);
    } else if (it) {
        // Drawn with the same code as the desktop, so every adjustment shows here first.
        int pw = (int)z.x, ph = (int)z.y;
        if (it->kind == Kind::Video) panelPv.Play(it->id, it->path); else panelPv.Clear();
        ID3D11ShaderResourceView* out = nullptr;
        if (it->kind == Kind::Scene) { auto* s = GetScene("|stage" + it->id, it->code, it->adj, pw, ph, Now() * it->adj.speed + 30); if (s->ps) out = s->rt.srv.Get(); }
        else {
            ID3D11ShaderResourceView* src = nullptr;
            int sw = 0, sh = 0;
            if (it->kind == Kind::Video && panelPv.Ready()) { panelPv.v.SetSpeed(it->adj.speed); src = panelPv.v.tex.srv.Get(); sw = panelPv.v.w; sh = panelPv.v.h; }
            else if (Thumb* hi = it->kind == Kind::Image ? GetThumb("hi|" + it->path) : nullptr; hi && hi->state == 2) { src = hi->t.srv.Get(); sw = hi->t.w; sh = hi->t.h; }
            else if (small && small->state == 2) { src = small->t.srv.Get(); sw = small->t.w; sh = small->t.h; }
            if (stageTex.w != pw || stageTex.h != ph) CreateTarget(G->dev.Get(), pw, ph, stageTex);
            if (src && stageTex.rtv) { DrawImage(*G, src, sw, sh, stageTex.rtv.Get(), pw, ph, it->adj, 1, it->kind == Kind::Image, Now(), .5f, .5f); out = stageTex.srv.Get(); }
        }
        if (out) DL()->AddImageRounded((ImTextureID)(intptr_t)out, p, p + z, V(0, 0), V(1, 1), Fade(RGBA(255, 255, 255, 255), in), round);
    }
    DL()->AddRect(p, p + z, RGBA(255, 255, 255, 26), round);
    if (loading) { const char* s = "Loading preview"; ImVec2 t = TextSize(s, 13); ImVec2 q = p + V(14 * S, z.y - 40 * S); DL()->AddRectFilled(q, q + V(t.x + 24 * S, 26 * S), RGBA(0, 0, 0, 170), 13 * S); Text(q + V(12 * S, 13 * S - t.y / 2), cText, s, 13); }

    // previous / next
    auto at = std::find(listIds.begin(), listIds.end(), cur);
    int step = 0;
    bool keys = !ImGui::GetIO().WantTextInput && !ImGui::GetIO().NavVisible;
    if (at != listIds.end()) {
        float cy = pos.y + size.y / 2 - 22 * S;
        if (at != listIds.begin()) { ImGui::SetCursorScreenPos(V(pos.x + 10 * S, cy)); if (IconButton("prev", I_LEFT, "Previous", cText, 44) || (keys && ImGui::IsKeyPressed(ImGuiKey_LeftArrow))) step = -1; }
        if (at + 1 != listIds.end()) { ImGui::SetCursorScreenPos(V(pos.x + size.x - cw - m * 2 - 12 * S, cy)); if (IconButton("next", I_RIGHT, "Next", cText, 44) || (keys && ImGui::IsKeyPressed(ImGuiKey_RightArrow))) step = 1; }
    }
    std::string go = step ? *(at + step) : "";

    // details column
    ImVec2 c0 = pos + V(size.x - cw - m, m + (1 - in) * 24 * S);
    bool close = false;
    ImGui::SetCursorScreenPos(V(pos.x + size.x - 52 * S, pos.y + 4 * S));
    if (IconButton("close", I_CLOSE, "Close", cText, 40)) close = true;
    ImGui::SetCursorScreenPos(c0);
    ImGui::PushID(cur.c_str());
    ImGui::BeginChild("info", V(cw + 16 * S, size.y - m), 0, ImGuiWindowFlags_NoScrollWithMouse);
    SmoothScroll();
    float w = cw;
    Gap(4);
    Label(web ? d->title : it ? it->title : "", cText, 26, fHead, w);
    Gap(2);
    std::string meta;
    if (web) {
        meta = d->moving ? "Moving wallpaper" : "Still image with gentle motion";
        if (!d->files.empty() && d->files[0].w) meta += "\n" + std::to_string(d->files[0].w) + " x " + std::to_string(d->files[0].h) + " from " + SourceName(d->source);
    } else if (it) {
        int iw = it->w ? it->w : panelPv.v.w, ih = it->h ? it->h : panelPv.v.h;
        meta = std::string(KindName(it->kind)) + ", " + ToLower(it->source.substr(0, 1)) + it->source.substr(1);
        if (it->source == "MotionBGs" || it->source == "Wallhaven") meta = std::string(KindName(it->kind)) + " from " + it->source;
        if (it->kind == Kind::Scene) meta += "\nSharp at any resolution";
        else if (iw) meta += "\n" + std::to_string(iw) + " x " + std::to_string(ih) + (it->size ? ", " + HumanSize(it->size) : "");
    }
    Label(meta, RGBA(200, 200, 200, 255), 15, nullptr, w);
    if (!web && it && it->kind == Kind::Video && !panelPv.v.error.empty()) Label(panelPv.v.error + (panelPv.v.error.find("decoder") != std::string::npos ? " Installing the matching codec from the Microsoft Store fixes this." : ""), cBad, 14, nullptr, w);
    Gap(18);
    TargetPicker(w);
    if (web) {
        if (auto dl = ActiveDownload(d->id)) ProgressRow(*dl, w);
        else if (it) {
            SetButton(*it, w);
            Gap(4);
            if (Button("inlib", "Adjust", I_GEAR, Secondary, w)) { std::string id = it->id; page = LibraryPage; pageAt = Now(); selItem = id; selWeb.clear(); }
            for (auto& f : d->files) if (f.w > it->w) { Gap(4); if (Button("up", "Upgrade to " + f.label + ", " + HumanSize(f.size), I_DOWN, Secondary, w)) GetWallpaper(*d, f, false); break; }
        } else if (d->detail == 3 && d->files.empty()) {
            Label(d->error, cBad, 15, nullptr, w);
            Gap(6);
            if (Button("retry", "Try again", nullptr, Secondary, w)) d->detail = 0;
        } else if (d->files.empty()) Button("wait", "Finding downloads", nullptr, Primary, w, false);
        else {
            for (size_t i = 0; i < d->files.size(); i++) {
                auto& f = d->files[i];
                ImGui::PushID((int)i);
                if (Button("get", (i ? "Set in " : "Set in ") + f.label + (f.size ? ", " + HumanSize(f.size) : ""), I_DOWN, i ? Secondary : Primary, w)) GetWallpaper(*d, f, true);
                Gap(4);
                ImGui::PopID();
            }
            if (Button("keep", "Save to library only", I_LIB, Secondary, w)) GetWallpaper(*d, d->files[0], false);
        }
        Gap(4);
        if (Button("page", std::string("Open on ") + SourceName(d->source), I_OPEN, Ghost, w)) OpenExternal(d->page);
    } else if (it) {
        SetButton(*it, w);
        Gap(8);
        float x = ImGui::GetCursorScreenPos().x, y = ImGui::GetCursorScreenPos().y, ix = x;
        auto slot = [&] { ImGui::SetCursorScreenPos(V(ix, y)); ix += 48 * S; };
        slot();
        if (IconButton("fav", it->fav ? I_HEARTF : I_HEART, it->fav ? "Remove from favourites" : "Add to favourites", it->fav ? cAcc : cDim, 42)) { it->fav = !it->fav; lib.Save(); }
        slot();
        if (it->kind != Kind::Scene && IconButton("dir", I_FOLDER, "Show the file in Explorer", cDim, 42)) Reveal(it->path);
        if (it->page.rfind("http", 0) == 0) { slot(); if (IconButton("web", I_OPEN, "Open its web page", cDim, 42)) OpenExternal(it->page); }
        bool mine = it->path.rfind(MediaDir() + "\\", 0) == 0;
        if (!it->builtin) { slot(); if (IconButton("del", I_TRASH, mine ? "Remove and recycle the file" : "Remove from library", cDim, 42)) confirmRemove = it->id; }
        ImGui::SetCursorScreenPos(V(x, y + 42 * S));
        ImGui::Dummy(V(1, 0));
        if (confirmRemove == it->id) {
            Gap(6);
            Label(mine ? "Remove this and move its file to the Recycle Bin?" : "Remove this from your library?", cText, 15, nullptr, w);
            Gap(4);
            ImVec2 q = ImGui::GetCursorScreenPos();
            bool yes = Button("yes", "Remove", I_TRASH, Danger, (w - 10 * S) / 2);
            ImGui::SetCursorScreenPos(q + V((w + 10 * S) / 2, 0));
            if (Button("no", "Keep it", nullptr, Secondary, (w - 10 * S) / 2)) confirmRemove.clear();
            if (yes) {
                std::string id = it->id, t = it->title;
                panelPv.Clear();
                lib.Remove(id, true);
                PushEngine();
                confirmRemove.clear(); selItem.clear();
                Say(t + " was removed");
                it = nullptr;
            }
        }
        if (it) { Gap(20); Adjustments(*it, w); }
    }
    Gap(40);
    ImGui::EndChild();
    ImGui::PopID();
    // a click on empty space closes
    ImVec2 mp = ImGui::GetIO().MousePos;
    if (ImGui::IsWindowHovered() && ImGui::IsMouseClicked(0) && !ImGui::IsAnyItemHovered() && mp.x < c0.x - 30 * S && !ImRect(p, p + z).Contains(mp)) close = true;
    if (ImGui::IsKeyPressed(ImGuiKey_Escape) && !ImGui::GetIO().WantTextInput) close = true;
    ImGui::End();
    if (!go.empty()) Select(go);
    if (close) { selWeb.clear(); selItem.clear(); confirmRemove.clear(); }
}

// --- pages ------------------------------------------------------------------
static void QuickSet(const WebItem& w) {       // one click from a card: fetch the page if needed, then download
    if (Item* it = lib.Find(w.id)) { Apply(it->id, Targets()); return; }
    auto d = Detail(w);
    if (!d->files.empty()) { GetWallpaper(*d, d->files[0], true); return; }
    static std::set<std::string> waiting;
    if (!waiting.insert(w.id).second) return;
    WebItem c = w;
    PoolPost([c]() mutable {
        FetchDetail(c);
        UiPost([c] { waiting.erase(c.id); details[c.id] = std::make_shared<WebItem>(c); if (c.files.empty()) Say(c.title + ": " + c.error, true); else GetWallpaper(c, c.files[0], true); });
    });
}
static std::string WebSub(const WebItem& it) {
    if (ActiveDownload(it.id)) return "Downloading";
    if (IsLive(it.id)) return "On your desktop";
    if (lib.Find(it.id)) return "In your library";
    return it.moving ? "Moving" : it.tags.empty() ? "" : it.tags[0];
}
static void Hero(float w) {
    int n = std::min(5, (int)feed.items.size());
    float h = ImClamp(ImGui::GetWindowHeight() * .5f, 320 * S, 480 * S), round = 26 * S;
    ImVec2 p = ImGui::GetCursorScreenPos(), z = V(w, floorf(h));
    DL()->AddRectFilled(p, p + z, cPanel, round);
    if (!n) { DL()->AddRectFilled(p, p + z, Fade(cRaise, .5f + .2f * sinf((float)ImGui::GetTime() * 3)), round); ImGui::Dummy(z); return; }
    bool over = ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(p, p + z);
    if (heroI >= n) heroI = 0;
    if (heroAt == 0) heroAt = Now();
    if (n > 1 && !over && Now() - heroAt > 14) { heroPrev = heroI; heroI = (heroI + 1) % n; heroAt = Now(); }
    const WebItem it = feed.items[heroI];
    float t = heroPrev < 0 ? 1 : Ease((float)(Now() - heroAt) / .7f);
    ImGui::SetNextItemAllowOverlap();
    if (Hit("hero", z)) Select(it.id);
    picPan = V(0, -.4f);          // wide crops keep the upper part, where faces usually are
    auto still = [&](const WebItem& i, float a) { Thumb* th = GetThumb(i.moving ? i.thumb : i.preview); if (th && th->state == 2) Picture(th->t.srv.Get(), (float)th->t.w, (float)th->t.h, p, z, round, 1, a * th->fade); };
    if (t < 1 && heroPrev >= 0 && heroPrev < n) still(feed.items[heroPrev], 1);
    still(it, t);
    auto d = Detail(it);
    if (it.moving) {
        std::string file;
        if (d->detail == 2 && !d->preview.empty()) { auto f = PreviewFile(d->preview); if (f->state == 2) file = f->path; }
        heroPv.Play(it.id, file);
        static double ready = 0;
        if (!heroPv.Ready()) ready = Now();
        else Picture(heroPv.v.tex.srv.Get(), (float)heroPv.v.w, (float)heroPv.v.h, p, z, round, 1, Ease((float)(Now() - ready) / .5f) * t);
    } else {
        heroPv.Clear();
        if (Thumb* b = FullStill(*d); b && b->state == 2) Picture(b->t.srv.Get(), (float)b->t.w, (float)b->t.h, p, z, round, 1, b->fade * t);
    }
    picPan = V(0, 0);
    Shade(p, z, .25f, round, .8f);
    DL()->AddImageRounded((ImTextureID)(intptr_t)gradLeftTex.srv.Get(), p, p + V(z.x * .6f, z.y), V(0, 0), V(1, 1), RGBA(255, 255, 255, 150), round, ImDrawFlags_RoundLeft);
    float x = p.x + 36 * S, y = p.y + z.y - 34 * S - 46 * S;
    std::string title = Ellipsis(it.moving ? it.title : d->title, 38, w * .72f, fHead);
    Text(V(x, y - 46 * S - TextSize(title, 38, fHead).y), cText, title, 38, fHead);
    std::string sub = (it.badge.empty() ? "" : it.badge + (it.moving ? " moving wallpaper" : " wallpaper")) + std::string(" from ") + SourceName(it.source);
    Text(V(x + 2 * S, y - 40 * S), RGBA(214, 214, 214, 255), sub, 16);
    ImGui::SetCursorScreenPos(V(x, y));
    ImGui::PushID("herob");
    if (auto dl = ActiveDownload(it.id)) ProgressRow(*dl, 340 * S);
    else {
        bool live = IsLive(it.id);
        float bw = live ? 190 * S : 200 * S;
        if (Button("set", live ? "On your desktop" : "Set as wallpaper", live ? I_CHECK : lib.Find(it.id) ? I_CHECK : I_DOWN, live ? Secondary : Primary, bw)) { if (!live) QuickSet(it); }
        ImGui::SetCursorScreenPos(V(x + bw + 10 * S, y));
        if (Button("more", "Details", nullptr, Secondary, 110 * S)) Select(it.id);
    }
    for (int i = 0; i < n && n > 1; i++) {
        float on = Anim(ImGui::GetID("dot") + i, i == heroI ? 1.f : 0.f), dw = (8 + 18 * on) * S;
        ImVec2 q = V(p.x + z.x - 36 * S - (n - i) * 18 * S - (i <= heroI ? 18 * S : 0), p.y + z.y - 50 * S);
        ImGui::SetCursorScreenPos(q - V(4 * S, 8 * S));
        ImGui::PushID(i);
        if (Hit("d", V(dw + 8 * S, 24 * S)) && i != heroI) { heroPrev = heroI; heroI = i; heroAt = Now(); }
        ImGui::PopID();
        DL()->AddRectFilled(q, q + V(dw, 8 * S), Fade(cText, .4f + .6f * on), 4 * S);
    }
    ImGui::PopID();
    ImGui::SetCursorScreenPos(p + V(0, z.y));
    ImGui::Dummy(V(1, 0));
}
static void DiscoverPage(float w) {
    if (!feed.started) LoadMore();
    listIds.clear();
    for (auto& i : feed.items) listIds.push_back(i.id);
    bool heroOn = feed.search.empty() && (!feed.items.empty() || feed.loading);
    if (heroOn && ImGui::GetScrollY() < ImGui::GetWindowHeight() * .6f) { Hero(w); Gap(20); }
    else {
        heroPv.Clear();
        if (heroOn) { ImGui::Dummy(V(1, floorf(ImClamp(ImGui::GetWindowHeight() * .5f, 320 * S, 480 * S)) + 4 * S)); Gap(20); }
    }
    if (!feed.search.empty()) { PageTitle(feed.search); Gap(10); }

    ImVec2 row = ImGui::GetCursorScreenPos();
    float sw = std::min(300 * S, w * .4f), fw = std::min(360 * S, w - sw - 20 * S), rh = SearchH();
    ImGui::SetCursorScreenPos(row + V(0, (rh - 36 * S) / 2));
    int src = feed.source;
    if (Segments("src", {"Moving", "4K stills"}, &src, sw)) { feed.source = src; feed.category = 0; Reload(); }
    ImGui::SetCursorScreenPos(row + V(w - fw, 0));
    if (SearchField("##q", feed.source ? "Search Wallhaven" : "Search MotionBGs", &searchText, fw, ImGuiInputTextFlags_EnterReturnsTrue)) { feed.search = searchText; Reload(); }
    ImGui::SetCursorScreenPos(row + V(0, rh));
    Gap(12);
    Flow f(w, 34 * S);
    if (!feed.search.empty()) { f.Next(TextSize("Clear search", 14).x + 30 * S); if (Chip("clr", "Clear search", true)) { feed.search.clear(); searchText.clear(); Reload(); } }
    auto& cats = Categories(feed.source);
    for (int i = 0; i < (int)cats.size(); i++) {
        f.Next(TextSize(cats[i].name, 14).x + 30 * S);
        ImGui::PushID(i);
        if (Chip("c", cats[i].name, feed.search.empty() && feed.category == i)) { feed.category = i; feed.search.clear(); searchText.clear(); Reload(); }
        ImGui::PopID();
    }
    f.End();
    Gap(18);

    Grid g(w);
    std::string hov;
    for (size_t n = 0; n < feed.items.size(); n++) {
        if (!g.Cell()) continue;
        const WebItem& it = feed.items[n];
        bool have = lib.Find(it.id) != nullptr, live = IsLive(it.id);
        CardInfo c;
        c.title = it.title; c.sub = WebSub(it); c.badge = it.badge; c.live = live;
        if (!live && !ActiveDownload(it.id)) { c.act = have ? I_CHECK : I_DOWN; c.tip = have ? "Set as wallpaper" : "Download and set"; }
        int r = Card(it.id.c_str(), V(g.w, g.h), c, [&](ImVec2 p, float zoom, bool over) {
            ImVec2 z = V(g.w, g.h);
            Thumb* t = GetThumb(it.thumb);
            if (t && t->state == 2) Picture(t->t.srv.Get(), (float)t->t.w, (float)t->t.h, p, z, 16 * S, zoom, t->fade);
            if (!over || !it.moving) return;
            hov = it.id;
            if (hoverId != it.id) { hoverId = it.id; hoverAt = Now(); hoverPv.Clear(); }
            if (Now() - hoverAt < .45) return;
            auto d = Detail(it);
            std::string file;
            if (d->detail == 2 && !d->preview.empty()) { auto pf = PreviewFile(d->preview); if (pf->state == 2) file = pf->path; }
            hoverPv.Play(it.id, file);
            if (hoverPv.Ready()) Picture(hoverPv.v.tex.srv.Get(), (float)hoverPv.v.w, (float)hoverPv.v.h, p, z, 16 * S, zoom);
        });
        if (r & CardAct) QuickSet(it);
        else if (r & CardOpen) Select(it.id);
    }
    if (hov.empty() && !hoverId.empty()) { hoverId.clear(); hoverPv.Clear(); }
    if (feed.loading) for (int k = 0; k < g.cols * (feed.items.empty() ? 3 : 1); k++) {
        if (!g.Cell()) continue;
        ImVec2 p = ImGui::GetCursorScreenPos();
        DL()->AddRectFilled(p, p + V(g.w, g.h), Fade(cRaise, .5f + .25f * sinf((float)ImGui::GetTime() * 3 - k * .5f)), 16 * S);
    }
    g.End();
    if (!feed.error.empty()) {
        Label(feed.error, cBad, 16, nullptr, w);
        Gap(6);
        if (Button("again", "Try again", nullptr, Secondary)) { feed.error.clear(); if (feed.items.empty()) Reload(); else LoadMore(); }
    } else if (!feed.loading && feed.started && feed.items.empty()) {
        Label("No matches on " + std::string(SourceName(feed.source)), cText, 20, fBold);
        Label("Try a single word such as forest, or switch between moving and stills.", cDim, 15);
    } else if (!feed.loading && !feed.items.empty()) {
        if (feed.next.empty()) Label("You've reached the end.", cDim, 15);
        else if (ImGui::GetScrollY() > ImGui::GetScrollMaxY() - 1000 * S) LoadMore();
    }
}
static void LibraryView(float w) {
    std::string q = ToLower(libSearch);
    std::vector<Item*> order;
    for (auto& it : lib.items) {
        if ((libFilter == 1 && it.kind != Kind::Video) || (libFilter == 2 && it.kind != Kind::Image) || (libFilter == 3 && it.kind != Kind::Scene) || (libFilter == 4 && !it.fav)) continue;
        if (!q.empty() && ToLower(it.title).find(q) == std::string::npos) continue;
        order.push_back(&it);
    }
    std::stable_sort(order.begin(), order.end(), [](Item* a, Item* b) { return a->added > b->added; });
    listIds.clear();
    for (auto* i : order) listIds.push_back(i->id);

    ImVec2 top = ImGui::GetCursorScreenPos();
    PageTitle("Library", std::to_string(order.size()) + (order.size() == 1 ? " wallpaper" : " wallpapers"));
    ImVec2 after = ImGui::GetCursorScreenPos();
    float bw = TextSize("Add files", 15, fBold).x + 67 * S, lw = TextSize("Paste link", 15, fBold).x + 67 * S;
    ImGui::SetCursorScreenPos(V(top.x + w - bw, top.y));
    if (Button("add", "Add files", I_ADD, Primary, bw)) PickFiles();
    ImGui::SetCursorScreenPos(V(top.x + w - bw - lw - 10 * S, top.y));
    if (Button("link", "Paste link", I_LINK, Secondary, lw)) {
        linkOpen = !linkOpen; linkFocus = linkOpen;
        if (linkOpen && linkText.empty()) if (const char* c = ImGui::GetClipboardText(); c && !strncmp(c, "http", 4) && strlen(c) < 1500) linkText = c;
    }
    ImGui::SetCursorScreenPos(after);
    Gap(12);
    if (linkOpen) {
        Box b(w);
        Label("Link to a video or image file, from any site", cDim, 15);
        Gap(6);
        ImVec2 p = ImGui::GetCursorScreenPos();
        float gw = 130 * S, iw = b.Inner();
        ImGui::SetNextItemWidth(iw - gw - 12 * S);
        if (linkFocus) { ImGui::SetKeyboardFocusHere(); linkFocus = false; }
        bool go = ImGui::InputTextWithHint("##url", "https://example.com/wallpaper.mp4", &linkText, ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::SetCursorScreenPos(p + V(iw - gw, 0));
        go |= Button("go", "Download", nullptr, Primary, gw, !linkText.empty());
        if (go && !linkText.empty()) {
            downloads.push_back(StartUrlDownload(linkText, [](Item it) { lib.Add(it); page = LibraryPage; selItem = it.id; selWeb.clear(); Say(it.title + " is in your library"); }));
            linkText.clear(); linkOpen = false;
        }
        b.End();
        Gap(12);
    }
    const char* names[] = {"All", "Videos", "Images", "Live scenes", "Favourites"};
    ImVec2 row = ImGui::GetCursorScreenPos();
    float fw = std::min(300 * S, w * .34f), rh = SearchH();
    ImGui::SetCursorScreenPos(row + V(0, (rh - 34 * S) / 2));
    Flow f(w - fw - 20 * S, 34 * S);
    for (int i = 0; i < 5; i++) { f.Next(TextSize(names[i], 14).x + 30 * S); ImGui::PushID(i); if (Chip("f", names[i], libFilter == i)) libFilter = i; ImGui::PopID(); }
    f.End();
    ImGui::SetCursorScreenPos(row + V(w - fw, 0));
    SearchField("##ql", "Search your library", &libSearch, fw);
    ImGui::SetCursorScreenPos(row + V(0, rh));
    Gap(18);

    Grid g(w);
    for (Item* it : order) {
        if (!g.Cell()) continue;
        CardInfo c;
        c.live = IsLive(it->id);
        c.title = it->title; c.sub = c.live ? "On your desktop" : KindName(it->kind);
        c.badge = it->kind == Kind::Scene ? "" : ResName(it->w, it->h);
        c.canFav = true; c.fav = it->fav;
        if (!c.live) { c.act = I_CHECK; c.tip = "Set as wallpaper"; }
        int r = Card(it->id.c_str(), V(g.w, g.h), c, [&](ImVec2 p, float zoom, bool) { ItemPicture(*it, p, V(g.w, g.h), 16 * S, zoom, false); });
        if (r & CardFav) { it->fav = !it->fav; lib.Save(); break; }
        if (r & CardAct) { Apply(it->id, Targets()); break; }
        if (r & CardOpen) Select(it->id);
    }
    g.End();
    if (order.empty()) {
        bool fav = libFilter == 4 && q.empty();
        Label(!q.empty() ? "Nothing called \"" + libSearch + "\"" : fav ? "No favourites yet" : "Nothing here yet", cText, 20, fBold);
        Label(!q.empty() ? "Check the spelling, or clear the search." : fav ? "Press the heart on any wallpaper to keep it here." : "Get one from Discover, or drop video and image files onto this window.", cDim, 15, nullptr, w);
    }
}
static void DisplaysView(float w, float h) {
    PageTitle("Displays", mons.size() == 1 ? "1 connected" : std::to_string(mons.size()) + " connected");
    if (mons.empty()) return;
    bool found = false;
    for (auto& m : mons) found |= m.key == dispSel;
    if (!found) { dispSel = mons[0].key; for (auto& m : mons) if (m.primary) dispSel = m.key; }
    Gap(14);
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    float cw = 372 * S, mw = w - cw - 32 * S, mh = h - (p0.y - ImGui::GetWindowPos().y) - 120 * S;
    std::string c = MonitorMap(V(mw, std::max(240 * S, mh)), [](const std::string& k) { return k == dispSel; }, true);
    if (!c.empty()) dispSel = c;
    MonitorStatus* m = nullptr;
    for (auto& x : mons) if (x.key == dispSel) m = &x;
    auto a = lib.assigned.find(dispSel);
    Item* it = a == lib.assigned.end() ? nullptr : lib.Find(a->second);
    ImGui::SetCursorScreenPos(p0 + V(mw + 32 * S, 0));
    ImGui::BeginChild("dispinfo", V(cw + 18 * S, h - (p0.y - ImGui::GetWindowPos().y) - (w < 1180 * S ? 104 : 20) * S), 0, ImGuiWindowFlags_NoScrollWithMouse);
    SmoothScroll();
    Box b(cw);
    float iw = b.Inner();
    Label(m->name, cDim, 14, nullptr, iw);
    Label(it ? it->title : "Nothing here yet", cText, 22, fHead, iw);
    Label(StateText(*m), m->state == 5 ? cBad : cDim, 15, nullptr, iw);
    Gap(12);
    if (Button("chg", it ? "Change wallpaper" : "Choose a wallpaper", I_LIB, Primary, iw)) { chosen = {dispSel}; if (mons.size() == 1) chosen.clear(); page = LibraryPage; pageAt = Now(); }
    if (it) { Gap(4); if (Button("rm", "Take off this display", nullptr, Secondary, iw)) { lib.assigned.erase(dispSel); lib.Save(); PushEngine(); it = nullptr; } }
    if (it) { Gap(20); ImGui::PushID(it->id.c_str()); Adjustments(*it, iw); ImGui::PopID(); }
    b.End();
    ImGui::EndChild();
}
static void SettingsView(float w) {
    auto& s = lib.settings;
    bool ch = false;
    float cw = std::min(w, 760 * S), off = floorf((w - cw) / 2);
    ImGui::Indent(std::max(.01f, off));
    PageTitle("Settings");
    Gap(14);
    {
        Box b(cw, 28);
        float iw = b.Inner();
        Label("Performance", cText, 20, fBold);
        Gap(10);
        Label("Pause a display when it is covered by", cDim, 15);
        Gap(4);
        int pm = 2 - s.pauseMode;
        if (Segments("pm", {"Any full-size window", "Fullscreen apps only", "Never pause"}, &pm, iw)) { s.pauseMode = 2 - pm; ch = true; }
        Gap(8);
        ch |= Toggle("Game mode", "When a game or video is fullscreen, wallpapers on every display rest and give back their graphics memory.", &s.gameMode, iw);
        Gap(8);
        Label("Frame rate limit for scenes and image motion", cDim, 15);
        Gap(4);
        int fi = s.fpsCap <= 30 ? 0 : s.fpsCap <= 60 ? 1 : 2;
        if (Segments("fps", {"30 fps", "60 fps", "Display maximum"}, &fi, iw)) { s.fpsCap = fi == 0 ? 30 : fi == 1 ? 60 : 240; ch = true; }
        Gap(8);
        ch |= Toggle("Pause on battery", "Wallpapers stop moving while the PC is unplugged.", &s.pauseOnBattery, iw);
        b.End();
    }
    Gap(14);
    {
        Box b(cw, 28);
        float iw = b.Inner();
        Label("Shuffle", cText, 20, fBold);
        Gap(10);
        Label("Change wallpaper automatically", cDim, 15);
        Gap(4);
        static const int mins[] = {0, 10, 30, 60, 240};
        int ri = 0;
        for (int i = 0; i < 5; i++) if (mins[i] == s.rotateMinutes) ri = i;
        if (Segments("rot", {"Off", "10 min", "30 min", "1 hour", "4 hours"}, &ri, iw)) { s.rotateMinutes = mins[ri]; rotateAt = Now() + s.rotateMinutes * 60.0; ch = true; }
        Gap(8);
        ch |= Toggle("Only shuffle favourites", nullptr, &s.rotateFavourites, iw);
        b.End();
    }
    Gap(14);
    {
        Box b(cw, 28);
        float iw = b.Inner();
        Label("Startup", cText, 20, fBold);
        Gap(6);
        static bool as = false, win = false;
        static double readAt = 0;
        if (Now() > readAt) { readAt = Now() + 1; as = Startup::On(); win = Startup::OpensWindow(); }   // Task Manager can change it too
        if (Toggle("Start with Windows", "Your wallpapers come back by themselves when you turn on your PC.", &as, iw)) { if (!Startup::Set(as, ExePath(), win)) Say("Windows refused to change the startup setting", true); readAt = 0; }
        if (as && Toggle("Open this window at startup", "When off, Soup starts quietly next to the clock.", &win, iw)) { Startup::Set(true, ExePath(), win); readAt = 0; }
        ch |= Toggle("Keep running when this window is closed", "Your wallpapers need Soup running. Quit from the notification area icon.", &s.closeToTray, iw);
        b.End();
    }
    Gap(14);
    {
        Box b(cw, 28);
        float iw = b.Inner();
        Label("Files", cText, 20, fBold);
        Gap(6);
        Label(DataDir(), cDim, 15, nullptr, iw);
        Gap(10);
        ImVec2 p = ImGui::GetCursorScreenPos();
        float bw = (iw - 10 * S) / 2;
        if (Button("open", "Open folder", I_FOLDER, Secondary, bw)) ShellExecuteW(nullptr, L"open", W(DataDir()).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        ImGui::SetCursorScreenPos(p + V(bw + 10 * S, 0));
        if (Button("cache", "Clear preview cache", nullptr, Secondary, bw)) { panelPv.Clear(); hoverPv.Clear(); heroPv.Clear(); previewFiles.clear(); PoolPost([] { TrimCache(0); UiPost([] { Say("Preview cache cleared"); }); }); }
        b.End();
    }
    Gap(18);
    Label("Soup " SOUP_VERSION ". Wallpapers belong to their artists and are for your own desktop.", cDim, 14, nullptr, cw);
    Label("Interface built with Dear ImGui. " + Engine::AttachMode() + ".", cDim, 14, nullptr, cw);
    ImGui::Unindent(std::max(.01f, off));
    if (ch) { lib.Save(); Engine::SetSettings(s); }
}

// --- frame ------------------------------------------------------------------
static void TitleControl(ImVec2 a, ImVec2 b) { titleRects.push_back({(LONG)a.x, (LONG)a.y, (LONG)b.x, (LONG)b.y}); }
static void TopBar(float w) {
    if (logoTex.srv) DL()->AddImage((ImTextureID)(intptr_t)logoTex.srv.Get(), V(floorf(22 * S), floorf(7 * S)), V(floorf(22 * S) + logoTex.w, floorf(7 * S) + logoTex.h));
    Text(V(82 * S, 32 * S - TextSize("Soup", 22, fHead).y / 2), cText, "Soup", 22, fHead);

    static const char* names[] = {"Discover", "Library", "Displays"};
    float tw[3], total = 0, h = 42 * S;
    for (int i = 0; i < 3; i++) total += tw[i] = TextSize(names[i], 15, fBold).x + 40 * S;
    ImVec2 o = V(floorf((w - total) / 2), 11 * S);
    DL()->AddRectFilled(o - V(4 * S, 0), o + V(total + 4 * S, h), RGBA(28, 28, 28, 235), h / 2);
    TitleControl(o - V(4 * S, 0), o + V(total + 4 * S, h));
    float sx = 0, x = 0;
    for (int i = 0; i < 3; i++) { if (i == page) sx = x; x += tw[i]; }
    float pill = Anim(ImGui::GetID("tabx"), sx / S, 16) * S, pw = Anim(ImGui::GetID("tabw"), page < 3 ? tw[page] / S : 0.f, 16) * S;
    if (pw > 8 * S) DL()->AddRectFilled(o + V(pill, 4 * S), o + V(pill + pw, h - 4 * S), cText, h / 2);
    x = 0;
    for (int i = 0; i < 3; i++) {
        ImGui::SetCursorScreenPos(o + V(x, 0));
        ImGui::PushID(i);
        if (Hit("tab", V(tw[i], h))) Go(i);
        float hv = Anim(ImGui::GetItemID(), ImGui::IsItemHovered() ? 1.f : 0.f), on = Anim(ImGui::GetItemID() + 1, page == i ? 1.f : 0.f, 18);
        ImVec2 t = TextSize(names[i], 15, fBold);
        Text(o + V(x + (tw[i] - t.x) / 2, (h - t.y) / 2), Mix(Mix(cDim, cText, hv), cBg, on), names[i], 15, fBold);
        FocusRing(h / 2);
        ImGui::PopID();
        x += tw[i];
    }
    // Settings and the window buttons: one row, equal spacing, centred on the tabs.
    struct B { const char *id, *icon; float size; } bs[] = {{"gear", I_GEAR, 16}, {"min", I_MIN, 11}, {"max", IsZoomed(H) ? I_RESTORE : I_MAX, 11}, {"cls", I_CLOSE, 11}};
    float step = 46 * S, rad = 19 * S, cy = o.y + h / 2, last = w - 38 * S;
    for (int i = 0; i < 4; i++) {
        ImVec2 c = V(floorf(last - step * (3 - i)), cy), a = V(c.x - step / 2, 0), b = V(i == 3 ? w : c.x + step / 2, cy + step / 2);
        ImGui::SetCursorScreenPos(a);
        bool click = Hit(bs[i].id, b - a), hv = ImGui::IsItemHovered(), on = i == 0 && page == SettingsPage;
        if (hv) ImGui::SetMouseCursor(i ? ImGuiMouseCursor_Arrow : ImGuiMouseCursor_Hand);
        if (i == 0 && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) Tip("Settings");
        float f = Anim(ImGui::GetItemID(), hv || on ? 1.f : 0.f);
        DL()->AddCircleFilled(c, rad, Fade(on ? cText : i == 3 ? RGBA(196, 43, 28, 255) : cHover, f));
        if (ImGui::IsItemFocused() && ImGui::GetIO().NavVisible) DL()->AddCircle(c, rad + 2 * S, cText, 0, 2 * S);
        ImVec2 z = TextSize(bs[i].icon, bs[i].size, fIcon);
        Text(V(floorf(c.x - z.x / 2 + .5f), floorf(c.y - z.y / 2 + .5f)), on ? cBg : Mix(cDim, cText, f), bs[i].icon, bs[i].size, fIcon);
        if (click) {
            if (i == 0) Go(on ? Discover : SettingsPage);
            else if (i == 1) ShowWindow(H, SW_MINIMIZE);
            else if (i == 2) ShowWindow(H, IsZoomed(H) ? SW_RESTORE : SW_MAXIMIZE);
            else PostMessageW(H, WM_CLOSE, 0, 0);
        }
        TitleControl(a, b);
    }
}
// Floating player: what is on the desktop, plus running downloads.
static void Dock(ImVec2 disp) {
    std::vector<Item*> live;
    for (auto& m : mons) { auto a = lib.assigned.find(m.key); Item* i = a == lib.assigned.end() ? nullptr : lib.Find(a->second); if (i && std::find(live.begin(), live.end(), i) == live.end()) live.push_back(i); }
    std::vector<Download*> dl;
    for (auto& d : downloads) if (d->state < 2 && dl.size() < 3) dl.push_back(d.get());
    if (live.empty() && dl.empty()) return;
    float w = 480 * S, rowH = 46 * S, h = (live.empty() ? 12 * S : 72 * S) + dl.size() * rowH;
    static float ah = 0;
    ah += (h - ah) * (1 - expf(-ImGui::GetIO().DeltaTime * 16));
    if (fabsf(ah - h) < 1) ah = h;
    ImVec2 p = V(floorf((disp.x - w) / 2), floorf(disp.y - ah - 20 * S));
    ImGui::SetNextWindowPos(p);
    ImGui::SetNextWindowSize(V(w, ah));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, 0u);
    ImGui::Begin("dock", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoFocusOnAppearing);
    ImGui::PopStyleColor();
    DL()->AddRectFilled(p, p + V(w, ah), RGBA(26, 26, 26, 250), 26 * S);
    DL()->AddRect(p, p + V(w, ah), RGBA(255, 255, 255, 30), 26 * S);
    float y = p.y + 6 * S;
    for (auto* d : dl) {
        float t = d->total ? (float)((double)d->got / d->total) : 0;
        std::string pc = d->state == 0 ? "Waiting" : d->total ? std::to_string((int)(ImSaturate(t) * 100)) + "%" : HumanSize(d->got);
        float pw = TextSize(pc, 14).x;
        Text(V(p.x + 24 * S, y + 7 * S), cText, Ellipsis(d->title, 14, w - 110 * S - pw), 14);
        Text(V(p.x + w - 62 * S - pw, y + 7 * S), cDim, pc, 14);
        DL()->AddRectFilled(V(p.x + 24 * S, y + 32 * S), V(p.x + w - 62 * S, y + 36 * S), cHover, 2 * S);
        DL()->AddRectFilled(V(p.x + 24 * S, y + 32 * S), V(p.x + 24 * S + (w - 86 * S) * ImSaturate(t), y + 36 * S), cText, 2 * S);
        ImGui::SetCursorScreenPos(V(p.x + w - 50 * S, y + 5 * S));
        ImGui::PushID(d);
        if (IconButton("x", I_CLOSE, "Cancel download", cDim, 34)) d->cancel = true;
        ImGui::PopID();
        y += rowH;
    }
    if (!live.empty()) {
        y = p.y + ah - 72 * S;
        ImVec2 tz = V(78 * S, 48 * S), tp = V(p.x + 12 * S, y + 12 * S);
        ImGui::SetCursorScreenPos(tp);
        if (Hit("dthumb", tz)) Go(Displays);
        if (ImGui::IsItemHovered()) Tip("Displays and adjustments");
        ItemPicture(*live[0], tp, tz, 15 * S, 1, false);
        bool pa = Engine::Paused();
        int playing = 0;
        MonitorStatus* bad = nullptr;
        for (auto& m : mons) { playing += m.state == 2; if (m.state == 5) bad = &m; }
        bool anyVideo = false, loud = false;
        for (auto* i : live) if (i->kind == Kind::Video) { anyVideo = true; loud |= i->adj.volume > 0; }
        float bx = p.x + w - 54 * S, tx = tp.x + tz.x + 14 * S;
        ImGui::SetCursorScreenPos(V(bx, y + 15 * S));
        if (IconButton("nx", I_SHUFFLE, "Another one from your library", cText, 42)) UiNext();
        bx -= 48 * S;
        ImGui::SetCursorScreenPos(V(bx, y + 15 * S));
        DL()->AddCircleFilled(V(bx + 21 * S, y + 36 * S), 21 * S, cText);
        if (Hit("pp", V(42 * S, 42 * S))) UiTogglePause();
        if (ImGui::IsItemHovered()) { DL()->AddCircleFilled(V(bx + 21 * S, y + 36 * S), 21 * S, cAccHi); Tip(pa ? "Resume wallpapers" : "Pause wallpapers"); }
        const char* ic = pa ? I_PLAY : I_PAUSE;
        Text(V(bx + 21 * S, y + 36 * S) - TextSize(ic, 16, fIcon) / 2, cBg, ic, 16, fIcon);
        if (anyVideo) {
            bx -= 48 * S;
            ImGui::SetCursorScreenPos(V(bx, y + 15 * S));
            if (IconButton("snd", loud ? I_SOUND : I_MUTE, loud ? "Mute" : "Turn sound on", loud ? cText : cDim, 42)) { for (auto* i : live) if (i->kind == Kind::Video) i->adj.volume = loud ? 0 : .6f; PushEngine(); TouchSave(); }
        }
        std::string title = live.size() == 1 ? live[0]->title : live[0]->title + " + " + std::to_string(live.size() - 1);
        Text(V(tx, y + 15 * S), cText, Ellipsis(title, 15, bx - tx - 10 * S, fBold), 15, fBold);
        std::string st = bad ? bad->error : pa ? "Paused" : playing ? "Playing" : Engine::Gaming() ? "Resting while you play" : "Resting while covered";
        Text(V(tx, y + 38 * S), bad ? cBad : cDim, Ellipsis(st, 14, bx - tx - 10 * S), 14);
    }
    ImGui::End();
}
static void Toasts(ImVec2 disp) {
    double now = Now();
    std::erase_if(toasts, [&](auto& t) { return now - t.at > (t.bad ? 7 : 3.5); });
    float y = 76 * S;
    auto* dl = ImGui::GetForegroundDrawList();
    for (auto& t : toasts) {
        float a = Ease((float)std::min((now - t.at) * 4, ((t.bad ? 7 : 3.5) - (now - t.at)) * 4));
        std::string s = Ellipsis(t.text, 15, 560 * S, fBold);
        ImVec2 z = TextSize(s, 15, fBold) + V(64 * S, 26 * S), p = V(floorf((disp.x - z.x) / 2), floorf(y - (1 - a) * 16 * S));
        dl->AddRectFilled(p, p + z, Fade(t.bad ? RGBA(58, 22, 24, 255) : cText, a), z.y / 2);
        ImU32 fg = t.bad ? RGBA(255, 190, 190, 255) : cBg;
        dl->AddText(fIcon, 16 * S, p + V(20 * S, (z.y - 16 * S) / 2), Fade(fg, a), t.bad ? I_WARN : I_CHECK);
        dl->AddText(fBold, Px(15, fBold), p + V(45 * S, 13 * S), Fade(fg, a), s.c_str());
        y += z.y + 8 * S;
    }
}
#ifdef SOUP_TEST
static std::vector<std::string> script;
static std::string shotPath;
static double scriptWait = 0;
static ImVec2 testMouse(-1, -1);
void UiTestMouse() { if (testMouse.x >= 0) ImGui::GetIO().AddMousePosEvent(testMouse.x, testMouse.y); }
static void TestHook() {
    static std::string file = [] { wchar_t b[MAX_PATH] = L""; GetEnvironmentVariableW(L"SOUP_SCRIPT", b, MAX_PATH); return U8(b); }();
    std::string t;
    if (script.empty() && frameNo % 5 == 0 && ReadFile(file, t) && !t.empty()) {
        DeleteFileW(W(file).c_str());
        size_t p = 0;
        while (p < t.size()) { size_t e = t.find('\n', p); if (e == std::string::npos) e = t.size(); std::string l = t.substr(p, e - p); if (!l.empty() && l.back() == '\r') l.pop_back(); if (!l.empty()) script.push_back(l); p = e + 1; }
    }
    if (script.empty() || Now() < scriptWait || frameNo % 3) return;
    std::string l = script[0], a;
    script.erase(script.begin());
    if (size_t s = l.find(' '); s != std::string::npos) { a = l.substr(s + 1); l.resize(s); }
    auto& io = ImGui::GetIO();
    float x = 0, y = 0;
    sscanf(a.c_str(), "%f %f", &x, &y);
    if (l == "page") Go(atoi(a.c_str()));
    else if (l == "move") testMouse = V(x * S, y * S);
    else if (l == "down") io.AddMouseButtonEvent(0, true);
    else if (l == "up") io.AddMouseButtonEvent(0, false);
    else if (l == "click") { testMouse = V(x * S, y * S); script.insert(script.begin(), {"down", "up"}); }
    else if (l == "wheel") io.AddMouseWheelEvent(0, y ? y : x);
    else if (l == "text") io.AddInputCharactersUTF8(a.c_str());
    else if (l == "enter") { io.AddKeyEvent(ImGuiKey_Enter, true); io.AddKeyEvent(ImGuiKey_Enter, false); }
    else if (l == "wait") scriptWait = Now() + x / 1000;
    else if (l == "shot") shotPath = a;
    else if (l == "wshot") Engine::Capture(a);
    else if (l == "apply") Apply(a, Targets());
    else if (l == "pausemode") { lib.settings.pauseMode = atoi(a.c_str()); Engine::SetSettings(lib.settings); }
    else if (l == "import") Import({a}, true);
    else if (l == "link") downloads.push_back(StartUrlDownload(a, [](Item it) { lib.Add(it); Say(it.title + " is in your library"); }));
    else if (l == "status") { for (auto& m : mons) Log("STATUS %s state=%d %s | %s", m.name.c_str(), m.state, StateText(m).c_str(), m.itemId.c_str()); Log("FEED %d items next=%s err=%s loading=%d thumbs=%d", (int)feed.items.size(), feed.next.c_str(), feed.error.c_str(), feed.loading, (int)thumbs.size()); }
    else if (l == "hover") Log("HOVER %s playing=%d %dx%d t=%.2f", hoverId.c_str(), hoverPv.Ready(), hoverPv.v.w, hoverPv.v.h, hoverPv.v.Time());
    else if (l == "open") { selItem.clear(); Select(a); if (page == Discover && selWeb.empty() && atoi(a.c_str()) < (int)feed.items.size()) Select(feed.items[atoi(a.c_str())].id); }
    else if (l == "size") SetWindowPos(H, nullptr, 0, 0, (int)x, (int)y, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    else if (l == "esc") { io.AddKeyEvent(ImGuiKey_Escape, true); io.AddKeyEvent(ImGuiKey_Escape, false); }
    else if (l == "right") { io.AddKeyEvent(ImGuiKey_RightArrow, true); io.AddKeyEvent(ImGuiKey_RightArrow, false); }
    else if (l == "win") Log("WIN maximised=%d minimised=%d visible=%d width=%d", IsZoomed(H), IsIconic(H), IsWindowVisible(H), (int)io.DisplaySize.x);
    else if (l == "view") Log("VIEW web=%s item=%s page=%d frame=%.2fms", selWeb.c_str(), selItem.c_str(), page, io.DeltaTime * 1000);
    else if (l == "quit") g_exitRequested = true;
    Log("TEST %s %s", l.c_str(), a.c_str());
}
void UiAfterRender(ID3D11Texture2D* b) { if (!shotPath.empty()) { SavePng(*G, b, shotPath); shotPath.clear(); } }
#else
void UiAfterRender(ID3D11Texture2D*) {}
#endif

void UiFrame() {
#ifdef SOUP_TEST
    TestHook();
#endif
    titleRects.clear();
    ImVec2 d = ImGui::GetIO().DisplaySize;
    ImGui::SetNextWindowPos(V(0, 0));
    ImGui::SetNextWindowSize(d);
    ImGui::Begin("root", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollWithMouse);
    float top = 64 * S, mx = 36 * S;
    bool open = (!selWeb.empty() && page == Discover) || (!selItem.empty() && page == LibraryPage && lib.Find(selItem));
    // A soft wash of the featured wallpaper's colours behind everything.
    if (open) Glow(ViewThumb(), V(0, 0), d, .34f);
    else if (page == Discover && heroI < (int)feed.items.size() && feed.search.empty()) Glow(GetThumb(feed.items[heroI].thumb), V(0, 0), V(d.x, d.y * .9f), .34f);
    TopBar(d.x);
    if (!open) panelPv.Clear();
    ImGui::SetCursorScreenPos(V(mx, top));
    ImGui::PushID(page * 1000 + (page == Discover ? feed.gen % 1000 : 0));
    bool fixed = page == Displays;
    ImGui::BeginChild("page", V(d.x - mx - 6 * S, d.y - top), 0, ImGuiWindowFlags_NoScrollWithMouse | (fixed ? ImGuiWindowFlags_NoScrollbar : 0));
    if (!fixed) SmoothScroll();
    float w = d.x - mx * 2, in = Ease((float)(Now() - pageAt) / .32f);
    Gap(14 + (1 - in) * 18);
    if (page == Discover) DiscoverPage(w);
    else if (page == LibraryPage) LibraryView(w);
    else if (page == Displays) DisplaysView(w, d.y - top);
    else SettingsView(w);
    if (!fixed) Gap(120);
    if (!fixed) { ImVec2 q = ImGui::GetWindowPos(), e = V(q.x + ImGui::GetWindowWidth() - 12 * S, d.y); DL()->AddImage((ImTextureID)(intptr_t)gradTex.srv.Get(), V(q.x, d.y - 150 * S), e, V(0, 0), V(1, 1), RGBA(255, 255, 255, 240)); }
    if (in < 1) DL()->AddRectFilled(ImGui::GetWindowPos(), ImGui::GetWindowPos() + ImGui::GetWindowSize(), Fade(cBg, 1 - in));
    ImGui::EndChild();
    ImGui::PopID();
    if (page != Discover) { hoverId.clear(); hoverPv.Clear(); heroPv.Clear(); }
    ImGui::End();
    if (open) Viewer(V(0, top), V(d.x, d.y - top));
    else Dock(d);
    Toasts(d);
}
void UiTick() {
    frameNo++;
    g_frameA = frameNo;
    UiDrain();
    mons = Engine::Status();
    if (mons.empty()) for (auto& m : ListMonitors()) { MonitorStatus s; static_cast<MonitorInfo&>(s) = m; mons.push_back(s); }
    double now = Now();
    if (saveSoon && now > saveAt) { saveSoon = false; lib.Save(); }
    if (lib.settings.rotateMinutes > 0 && now > rotateAt) { rotateAt = now + lib.settings.rotateMinutes * 60.0; if (!Engine::Paused() && !Engine::Gaming()) UiNext(); }
    std::erase_if(downloads, [&](auto& d) {
        if (d->state == 3 && !d->finishedAt) return false;
        return (d->state == 2 || d->state == 4) || (d->state == 3 && now - d->finishedAt > 12);
    });
    static std::set<Download*> told;
    for (auto& d : downloads) if (d->state == 3 && told.insert(d.get()).second) Say(d->title + ": " + d->error, true);
    EvictThumbs();
    for (auto it = scenes.begin(); it != scenes.end();) it = frameNo - it->second->used > 1200 && !it->second->job.valid() ? scenes.erase(it) : std::next(it);
}
bool UiTitleHit(POINT p) { for (auto& r : titleRects) if (PtInRect(&r, p)) return true; return false; }

void UiSetScale(float s) {
    S = s;
    auto& st = ImGui::GetStyle();
    st = ImGuiStyle();
    st.WindowPadding = V(0, 0);
    st.WindowBorderSize = st.ChildBorderSize = 0;
    st.FramePadding = V(18, 12);
    st.FrameRounding = 21;
    st.FrameBorderSize = 1;
    st.ItemSpacing = V(0, 4);
    st.ScrollbarSize = 10;
    st.ScrollbarRounding = 5;
    st.PopupRounding = 10;
    st.PopupBorderSize = 1;
    st.ScaleAllSizes(s);
    st.FontSizeBase = 18;
    st.FontScaleDpi = s;
    auto set = [&](ImGuiCol c, ImU32 v) { st.Colors[c] = ImGui::ColorConvertU32ToFloat4(v); };
    set(ImGuiCol_WindowBg, cBg); set(ImGuiCol_ChildBg, 0); set(ImGuiCol_Text, cText); set(ImGuiCol_TextDisabled, cDim);
    set(ImGuiCol_FrameBg, cPanel); set(ImGuiCol_FrameBgHovered, cRaise); set(ImGuiCol_FrameBgActive, cRaise); set(ImGuiCol_Border, cLine);
    set(ImGuiCol_PopupBg, RGBA(44, 44, 44, 255)); set(ImGuiCol_TextSelectedBg, RGBA(255, 255, 255, 70)); set(ImGuiCol_NavCursor, cText);
    set(ImGuiCol_ScrollbarBg, 0); set(ImGuiCol_ScrollbarGrab, RGBA(56, 56, 56, 255)); set(ImGuiCol_ScrollbarGrabHovered, RGBA(84, 84, 84, 255)); set(ImGuiCol_ScrollbarGrabActive, RGBA(110, 110, 110, 255));
}
void UiInit(Gfx* g, HWND h) {
    G = g; H = h;
    auto& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    wchar_t wd[MAX_PATH];
    GetWindowsDirectoryW(wd, MAX_PATH);
    std::string fd = U8(wd) + "\\Fonts\\";
    auto load = [&](std::initializer_list<const char*> names) -> ImFont* {
        for (auto* n : names) if (FileExists(fd + n)) if (ImFont* f = io.Fonts->AddFontFromFileTTF((fd + n).c_str(), 15)) return f;
        return io.Fonts->AddFontDefault();
    };
    auto fallback = [&] {
        ImFontConfig c;
        c.MergeMode = true;
        for (auto* n : {"seguisym.ttf", "msgothic.ttc"}) if (FileExists(fd + n)) io.Fonts->AddFontFromFileTTF((fd + n).c_str(), 15, &c);
    };
    fReg = load({"segoeui.ttf", "arial.ttf"}); fallback();
    fBold = load({"seguisb.ttf", "segoeuib.ttf", "arialbd.ttf"}); fallback();
    fIcon = load({"SegoeIcons.ttf", "segmdl2.ttf"});

    io.FontDefault = fReg;
    Pixels px;
    // Averaged down to the exact size it is drawn at, which keeps the thin lines clean.
    if (DecodeResource(L"GLYPH", px)) {
        Pixels q;
        int n = (int)(50 * S), step = px.w;
        q.w = q.h = q.srcW = q.srcH = n; q.bgra.assign((size_t)n * n * 4, 255);
        for (int y = 0; y < n; y++) for (int x = 0; x < n; x++) {
            int sum = 0, c = 0;
            for (int j = y * step / n; j < (y + 1) * step / n; j++) for (int i = x * step / n; i < (x + 1) * step / n; i++) { sum += px.bgra[((size_t)j * step + i) * 4 + 3]; c++; }
            q.bgra[((size_t)y * n + x) * 4 + 3] = (uint8_t)(sum / std::max(1, c));
        }
        CreateTexture(G->dev.Get(), q, logoTex);
    }
    // Background-coloured fades: bottom-up and left-to-right.
    auto fade = [&](int fw, int fh, Texture& out) {
        Pixels q;
        q.w = fw; q.h = fh; q.bgra.assign((size_t)fw * fh * 4, 10);
        int n = std::max(fw, fh);
        for (int i = 0; i < n; i++) { float a = (float)(fw > 1 ? n - 1 - i : i) / (n - 1); q.bgra[i * 4 + 3] = (uint8_t)(255 * a * a * (3 - 2 * a)); }
        CreateTexture(G->dev.Get(), q, out);
    };
    fade(1, 64, gradTex);
    fade(64, 1, gradLeftTex);
    fHead = load({"seguibl.ttf", "segoeuib.ttf", "arialbd.ttf"}); fallback();
    PoolPost([] { TrimCache(600ull << 20); });
    lib.Load();
    rotateAt = Now() + lib.settings.rotateMinutes * 60.0;
    Engine::SetSettings(lib.settings);
    PushEngine();
}
// The window is out of sight: hand back its video memory. Everything reloads from disk when it returns.
void UiSleep() {
    panelPv.Clear(); hoverPv.Clear(); heroPv.Clear();
    thumbs.clear(); scenes.clear();
    stageTex = Texture();
}
void UiShutdown() {
    if (saveSoon) lib.Save();
    panelPv.Clear(); hoverPv.Clear(); heroPv.Clear();
    thumbs.clear(); scenes.clear();
    logoTex = gradTex = gradLeftTex = stageTex = Texture();
}