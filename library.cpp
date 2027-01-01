#include "library.h"
#include "net.h"
#include <shellapi.h>
#include <algorithm>
#include <condition_variable>
#include <ctime>
#include <thread>

static std::string Ext(const std::string& p) {
    size_t s = p.find_last_of("/\\"), d = p.rfind('.');
    return d == std::string::npos || (s != std::string::npos && d < s) ? "" : ToLower(p.substr(d + 1));
}
static bool In(const std::string& e, std::initializer_list<const char*> l) { for (auto x : l) if (e == x) return true; return false; }
bool IsVideoExt(const std::string& p) { return In(Ext(p), {"mp4", "m4v", "mov", "webm", "mkv", "avi", "wmv"}); }
bool IsImageExt(const std::string& p) { return In(Ext(p), {"jpg", "jpeg", "png", "bmp", "webp", "tif", "tiff", "jxl", "avif", "heic"}); }

static Json AdjJson(const Adjust& a) {
    Json j = Json::Object();
    j.Set("fit", a.fit).Set("panX", (double)a.panX).Set("panY", (double)a.panY).Set("zoom", (double)a.zoom).Set("bright", (double)a.bright).Set("contrast", (double)a.contrast)
        .Set("sat", (double)a.sat).Set("hue", (double)a.hue).Set("speed", (double)a.speed).Set("volume", (double)a.volume).Set("motion", (double)a.motion);
    return j;
}
static Adjust AdjFrom(const Json& j) {
    Adjust a;
    a.fit = std::clamp((int)j["fit"].num(0), 0, 2);
    a.panX = j["panX"].f(0); a.panY = j["panY"].f(0); a.zoom = std::clamp(j["zoom"].f(1), 1.0f, 3.0f); a.bright = j["bright"].f(1); a.contrast = j["contrast"].f(1);
    a.sat = j["sat"].f(1); a.hue = j["hue"].f(0); a.speed = std::clamp(j["speed"].f(1), 0.1f, 4.0f); a.volume = j["volume"].f(0); a.motion = j["motion"].f(0.5f);
    return a;
}
static std::string ConfigPath() { return DataDir() + "\\library.json"; }

void Library::Load() {
    items.clear();
    for (auto& s : BuiltinScenes()) {
        Item it;
        it.id = s.id; it.title = s.title; it.code = s.code; it.kind = Kind::Scene; it.builtin = true; it.source = "Built in";
        items.push_back(it);
    }
    std::string t;
    Json j;
    if (!ReadFile(ConfigPath(), t)) return;
    if (!Json::Parse(t, j)) {
        // Never overwrite a file we couldn't read.
        CopyFileW(W(ConfigPath()).c_str(), W(ConfigPath() + ".broken").c_str(), FALSE);
        Log("library.json was unreadable; kept a copy as library.json.broken");
        return;
    }
    for (auto& e : j["items"].a) {
        std::string id = e["id"].str();
        if (id.empty()) continue;
        if (e["builtin"].boolean()) {
            if (Item* b = Find(id)) { b->fav = e["fav"].boolean(); b->adj = AdjFrom(e["adjust"]); }
            continue;
        }
        Item it;
        it.id = id; it.title = e["title"].str(); it.path = MovedPath(e["path"].str()); it.thumb = MovedPath(e["thumb"].str()); it.page = e["page"].str(); it.code = e["code"].str(); it.source = e["source"].str();
        std::string k = e["kind"].str();
        it.kind = k == "image" ? Kind::Image : k == "scene" ? Kind::Scene : Kind::Video;
        it.w = (int)e["w"].num(); it.h = (int)e["h"].num(); it.size = (uint64_t)e["size"].num(); it.added = (int64_t)e["added"].num(); it.fav = e["fav"].boolean();
        it.adj = AdjFrom(e["adjust"]);
        items.push_back(it);
    }
    for (auto& kv : j["assigned"].o) assigned[kv.first] = kv.second.str();
    auto& s = j["settings"];
    settings.pauseMode = std::clamp((int)s["pauseMode"].num(2), 0, 2);
    settings.fpsCap = (int)s["fpsCap"].num(60);
    settings.gameMode = s["gameMode"].boolean(true);
    settings.pauseOnBattery = s["pauseOnBattery"].boolean(true);
    settings.closeToTray = s["closeToTray"].boolean(true);
    settings.rotateMinutes = (int)s["rotateMinutes"].num(0);
    settings.rotateFavourites = s["rotateFavourites"].boolean(false);
}
void Library::Save() {
    Json arr = Json::Array();
    for (auto& it : items) {
        Json e = Json::Object();
        e.Set("id", it.id).Set("fav", it.fav).Set("adjust", AdjJson(it.adj));
        if (it.builtin) e.Set("builtin", true);
        else e.Set("title", it.title).Set("kind", it.kind == Kind::Image ? "image" : it.kind == Kind::Scene ? "scene" : "video").Set("path", it.path).Set("thumb", it.thumb)
            .Set("page", it.page).Set("code", it.code).Set("source", it.source).Set("w", it.w).Set("h", it.h).Set("size", it.size).Set("added", it.added);
        arr.a.push_back(std::move(e));
    }
    Json as = Json::Object(), s = Json::Object(), root = Json::Object();
    for (auto& kv : assigned) as.Set(kv.first, kv.second);
    s.Set("pauseMode", settings.pauseMode).Set("fpsCap", settings.fpsCap).Set("gameMode", settings.gameMode).Set("pauseOnBattery", settings.pauseOnBattery).Set("closeToTray", settings.closeToTray)
        .Set("rotateMinutes", settings.rotateMinutes).Set("rotateFavourites", settings.rotateFavourites);
    root.Set("version", 1).Set("settings", s).Set("assigned", as).Set("items", arr);
    if (!WriteFileAtomic(ConfigPath(), root.Dump())) Log("could not save library.json");
}
Item* Library::Find(const std::string& id) { for (auto& i : items) if (i.id == id) return &i; return nullptr; }
void Library::Add(Item it) {
    if (Item* old = Find(it.id)) { it.fav = old->fav; it.adj = old->adj; it.rev = old->rev + 1; it.added = old->added; *old = it; }
    else items.push_back(std::move(it));
    Save();
}
void Library::Remove(const std::string& id, bool recycle) {
    for (size_t i = 0; i < items.size(); i++) {
        if (items[i].id != id || items[i].builtin) continue;
        // Only ever recycle files this app downloaded; imported files stay where they are.
        if (recycle && items[i].path.rfind(MediaDir() + "\\", 0) == 0) {
            std::wstring p = W(items[i].path) + std::wstring(1, L'\0');
            std::thread([p] {
                SHFILEOPSTRUCTW op{};
                op.wFunc = FO_DELETE;
                op.pFrom = p.c_str();
                op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_NOERRORUI | FOF_SILENT;
                // The engine may need a moment to let go of the file.
                for (int k = 0; k < 20 && SHFileOperationW(&op) != 0; k++) Sleep(250);
            }).detach();
        }
        items.erase(items.begin() + i);
        break;
    }
    for (auto it = assigned.begin(); it != assigned.end();) it = it->second == id ? assigned.erase(it) : std::next(it);
    Save();
}

// --- downloads --------------------------------------------------------
static std::mutex s_m;
static std::condition_variable s_cv;
static int s_running = 0;
static std::vector<std::thread> s_threads;

static void Launch(std::shared_ptr<Download> d, std::function<void()> body) {
    s_threads.emplace_back([d, body] {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        {
            std::unique_lock l(s_m);
            while (!g_quitting && !d->cancel && s_running >= 3) s_cv.wait_for(l, std::chrono::milliseconds(200));
            s_running++;
        }
        if (g_quitting || d->cancel) d->state = 4;
        else { d->state = 1; body(); }
        { std::lock_guard l(s_m); s_running--; }
        s_cv.notify_all();
        CoUninitialize();
    });
}
static bool FillDimensions(Item& it) {
    if (it.kind != Kind::Image) return true;
    Pixels px;
    if (!DecodeImage(it.path, px, 64)) return false;
    it.w = px.srcW; it.h = px.srcH;
    return true;
}
static void Finish(std::shared_ptr<Download> d, bool ok, const std::string& err, Item it, std::function<void(Item)> done) {
    UiPost([=] {
        d->finishedAt = Now();
        if (ok) { d->state = 2; done(it); }
        else { d->error = err; d->state = d->cancel ? 4 : 3; if (!d->cancel) Log("download failed: %s: %s", d->title.c_str(), err.c_str()); }
    });
}
std::shared_ptr<Download> StartDownload(const WebItem& web, const WebFile& file, std::function<void(Item)> done) {
    auto d = std::make_shared<Download>();
    d->title = web.title; d->itemId = web.id; d->total = file.size;
    Launch(d, [=] {
        Item it;
        it.id = web.id; it.title = web.title; it.page = web.page; it.source = SourceName(web.source);
        it.kind = web.moving ? Kind::Video : Kind::Image;
        it.w = file.w; it.h = file.h; it.added = time(nullptr);
        std::string ext = Ext(file.url);
        if (!In(ext, {"jpg", "jpeg", "png", "mp4", "webm"})) ext = web.moving ? "mp4" : "jpg";
        it.path = MediaDir() + "\\" + SafeFileName(web.title + " [" + web.id.substr(3) + " " + file.label + "]") + "." + ext;
        HttpInfo info;
        bool ok = HttpDownload(file.url, it.path, info, [&](uint64_t g, uint64_t t) { d->got = g; if (t) d->total = t; return !d->cancel; });
        if (ok) {
            it.size = FileSize(it.path);
            std::string th = DataDir() + "\\thumbs";
            CreateDirectoryW(W(th).c_str(), nullptr);
            th += "\\" + HashHex(web.id) + ".jpg";
            HttpInfo ti;
            if (HttpDownload(web.thumb, th, ti, nullptr)) it.thumb = th;
        }
        Finish(d, ok, info.error, it, done);
    });
    return d;
}
std::shared_ptr<Download> StartUrlDownload(const std::string& url, std::function<void(Item)> done) {
    auto d = std::make_shared<Download>();
    std::string u = url;
    if (u.find("://") == std::string::npos) u = "https://" + u;
    std::string name = u.substr(0, u.find_first_of("?#"));
    name = name.substr(name.find_last_of('/') + 1);
    d->title = name.empty() ? u : name;
    d->itemId = "url:" + HashHex(u);
    Launch(d, [=] {
        Item it;
        it.id = d->itemId; it.page = u; it.source = "Link"; it.added = time(nullptr);
        std::string tmp = MediaDir() + "\\" + HashHex(u) + ".download";
        HttpInfo info;
        bool ok = HttpDownload(u, tmp, info, [&](uint64_t g, uint64_t t) { d->got = g; if (t) d->total = t; return !d->cancel; });
        if (ok) {
            std::string fn = info.fileName.empty() ? name : info.fileName;
            if (!IsVideoExt(fn) && !IsImageExt(fn)) {
                static const std::pair<const char*, const char*> types[] = {{"video/mp4", ".mp4"}, {"video/webm", ".webm"}, {"video/quicktime", ".mov"}, {"image/jpeg", ".jpg"}, {"image/png", ".png"}, {"image/webp", ".webp"}};
                for (auto& t : types) if (info.contentType.rfind(t.first, 0) == 0) fn += t.second;
            }
            if (!IsVideoExt(fn) && !IsImageExt(fn)) { ok = false; info.error = "That link isn't a video or image file."; }
            else {
                it.kind = IsVideoExt(fn) ? Kind::Video : Kind::Image;
                it.title = fn.substr(0, fn.rfind('.'));
                it.path = MediaDir() + "\\" + SafeFileName(it.title) + " [" + HashHex(u).substr(0, 6) + "]." + Ext(fn);
                MoveFileExW(W(tmp).c_str(), W(it.path).c_str(), MOVEFILE_REPLACE_EXISTING);
                it.size = FileSize(it.path);
                if (!FillDimensions(it)) { ok = false; info.error = "Windows can't read this image."; DeleteFileW(W(it.path).c_str()); }
            }
            if (!ok) DeleteFileW(W(tmp).c_str());
        }
        Finish(d, ok, info.error, it, done);
    });
    return d;
}
void ImportFile(const std::string& path, std::function<void(Item, std::string)> done) {
    PoolPost([=] {
        Item it;
        std::string err;
        it.path = path; it.id = "file:" + HashHex(ToLower(path)); it.source = "Your files"; it.added = time(nullptr);
        std::string n = path.substr(path.find_last_of("/\\") + 1);
        it.title = n.substr(0, n.rfind('.'));
        it.size = FileSize(path);
        if (IsVideoExt(path)) it.kind = Kind::Video;
        else if (IsImageExt(path)) { it.kind = Kind::Image; if (!FillDimensions(it)) err = "Windows can't read " + n + "."; }
        else err = n + " isn't a supported video or image.";
        UiPost([=] { done(it, err); });
    });
}
void StopDownloads() { s_cv.notify_all(); for (auto& t : s_threads) if (t.joinable()) t.join(); s_threads.clear(); }