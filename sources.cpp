#include "sources.h"
#include "net.h"
#include <cstdio>
#include <set>

static const std::string MB = "https://motionbgs.com";
static const std::string WH = "https://wallhaven.cc/api/v1/search?categories=111&purity=100&atleast=3840x2160";

const char* SourceName(int s) { return s == 0 ? "MotionBGs" : "Wallhaven"; }

const std::vector<Category>& Categories(int s) {
    static const std::vector<Category> mb = {
        {"Latest", "/"}, {"4K", "/4k/"}, {"Anime", "/tag:anime/"}, {"Games", "/tag:games/"}, {"Nature", "/tag:nature/"}, {"Space", "/tag:space/"},
        {"Cars", "/tag:car/"}, {"Cyberpunk", "/tag:cyberpunk/"}, {"Fantasy", "/tag:fantasy/"}, {"Rain", "/tag:rain/"}, {"Superhero", "/tag:superhero/"},
        {"Dark", "/tag:dark/"}, {"Japan", "/tag:japan/"}, {"Animals", "/tag:animal/"}, {"Technology", "/tag:technology/"}, {"Horror", "/tag:horror/"}, {"Winter", "/tag:winter/"}, {"TV", "/tag:tv/"}};
    static const std::vector<Category> wh = {
        {"Top this month", "&sorting=toplist&topRange=1M"}, {"Hot", "&sorting=hot"}, {"Newest", "&sorting=date_added"}, {"All-time best", "&sorting=toplist&topRange=1y"},
        {"Landscape", "&q=landscape&sorting=toplist&topRange=1y"}, {"Space", "&q=space&sorting=toplist&topRange=1y"}, {"City", "&q=cityscape&sorting=toplist&topRange=1y"},
        {"Minimal", "&q=minimalism&sorting=toplist&topRange=1y"}, {"Abstract", "&q=abstract&sorting=toplist&topRange=1y"}, {"Cars", "&q=car&sorting=toplist&topRange=1y"},
        {"Portrait screens", "&ratios=portrait&sorting=toplist&topRange=1y"}};
    return s == 0 ? mb : wh;
}
std::string SearchUrl(int s, const std::string& t) {
    return s == 0 ? MB + "/search?q=" + UrlEncode(t) : WH + "&sorting=relevance&q=" + UrlEncode(t);
}

static std::string Between(const std::string& s, size_t from, size_t to, const std::string& a, const std::string& b) {
    size_t i = s.find(a, from);
    if (i == std::string::npos || i >= to) return {};
    i += a.size();
    size_t e = s.find_first_of(b, i);
    return e == std::string::npos ? std::string() : s.substr(i, e - i);
}
static std::string Trim(std::string s) {
    while (!s.empty() && isspace((unsigned char)s.back())) s.pop_back();
    size_t i = 0;
    while (i < s.size() && isspace((unsigned char)s[i])) i++;
    return s.substr(i);
}
static std::string Abs(const std::string& u) { return u.empty() || u.rfind("http", 0) == 0 ? u : MB + u; }

static WebPage MotionPage(std::string url) {
    WebPage out;
    if (url.rfind("http", 0) != 0) url = MB + url;
    std::string h;
    HttpInfo info;
    if (!HttpGet(url, h, info)) { out.error = info.error; return out; }
    std::set<std::string> seen;
    size_t pos = 0;
    while ((pos = h.find("<a title=", pos)) != std::string::npos) {
        size_t end = h.find("</a>", pos);
        if (end == std::string::npos) break;
        size_t at = pos;
        pos = end;
        WebItem it;
        std::string href = Between(h, at, end, "href=", " >");
        it.title = Trim(DecodeEntities(Between(h, at, end, "<span class=ttl>", "<")));
        it.thumb = Between(h, at, end, " src=", " >");
        for (std::string* s : {&href, &it.thumb}) if (s->size() > 1 && (*s)[0] == '"') *s = s->substr(1, s->find('"', 1) - 1);
        if (href.size() < 2 || href[0] != '/' || it.title.empty() || it.thumb.empty()) continue;
        if (!seen.insert(href).second) continue;
        if (size_t k = it.thumb.find("/364x205/"); k != std::string::npos) it.thumb.replace(k, 9, "/546x308/");
        it.thumb = Abs(it.thumb);
        it.id = "mb:" + href.substr(1);
        it.page = MB + href;
        it.badge = Trim(Between(h, at, end, "<span class=frm>", "<"));
        it.moving = true;
        out.items.push_back(std::move(it));
    }
    // Next page: <current path without number>/<n+1>/
    std::string path = info.finalUrl.empty() ? url : info.finalUrl;
    if (size_t p = path.find(".com"); p != std::string::npos) path = path.substr(p + 4);
    if (path.empty()) path = "/";
    if (path.find('?') == std::string::npos && path.back() == '/') {
        int page = 1;
        size_t cut = path.rfind('/', path.size() - 2);
        if (path.size() > 1 && cut != std::string::npos) {
            std::string last = path.substr(cut + 1, path.size() - cut - 2);
            if (!last.empty() && last.find_first_not_of("0123456789") == std::string::npos) { page = atoi(last.c_str()); path.resize(cut + 1); }
        }
        std::string next = path + std::to_string(page + 1) + "/";
        if (h.find("href=" + next) != std::string::npos || h.find("href=\"" + next) != std::string::npos) out.next = next;
    }
    return out;
}
static void MotionDetail(WebItem& it) {
    std::string h;
    HttpInfo info;
    if (!HttpGet(it.page, h, info)) { it.error = info.error; it.detail = 3; return; }
    size_t v = h.find("<video");
    if (v != std::string::npos) it.preview = Abs(Between(h, v, h.find("</video>", v), "<source src=", " >"));
    it.files.clear();
    for (const char* q : {"4k", "hd"}) {
        std::string key = std::string("href=/dl/") + q + "/";
        size_t a = h.find(key);
        if (a == std::string::npos) continue;
        size_t e = h.find("</a>", a);
        WebFile f;
        f.label = q[0] == '4' ? "4K" : "HD";
        f.url = MB + Between(h, a, e, "href=", " >");
        std::string sz = Between(h, a, e, "Wallpaper (", ")");
        f.size = (uint64_t)(atof(sz.c_str()) * (sz.find("Gb") != std::string::npos ? 1073741824.0 : sz.find("Kb") != std::string::npos ? 1024.0 : 1048576.0));
        std::string dim = Between(h, a, e, "<div class=text-xs>", "<");
        sscanf(dim.c_str(), "%dx%d", &f.w, &f.h);
        it.files.push_back(f);
    }
    if (it.files.empty()) { it.error = "This page has no download the app can use."; it.detail = 3; return; }
    it.detail = 2;
}

static WebPage HavenPage(std::string url) {
    WebPage out;
    if (url.rfind("http", 0) != 0) url = WH + url;
    std::string body;
    HttpInfo info;
    Json j;
    if (!HttpGet(url, body, info)) { out.error = info.error; return out; }
    if (!Json::Parse(body, j)) { out.error = "Wallhaven sent something unreadable."; return out; }
    for (auto& d : j["data"].a) {
        WebItem it;
        it.source = 1;
        it.id = "wh:" + d["id"].str();
        it.page = d["url"].str();
        it.thumb = d["thumbs"]["large"].str();
        it.preview = d["thumbs"]["original"].str();
        WebFile f;
        f.w = (int)d["dimension_x"].num();
        f.h = (int)d["dimension_y"].num();
        f.size = (uint64_t)d["file_size"].num();
        f.url = d["path"].str();
        f.label = f.w >= 7680 ? "8K" : f.w >= 5120 ? "5K+" : "4K";
        it.badge = f.label;
        std::string cat = d["category"].str();
        if (!cat.empty()) cat[0] = (char)toupper(cat[0]);
        it.title = std::to_string(f.w) + " x " + std::to_string(f.h);
        it.tags = {cat + "  -  " + std::to_string((int)d["favorites"].num()) + " favourites"};
        if (f.url.empty() || it.thumb.empty()) continue;
        it.files.push_back(f);
        out.items.push_back(std::move(it));
    }
    int cur = (int)j["meta"]["current_page"].num(1), last = (int)j["meta"]["last_page"].num(1);
    if (cur < last) {
        if (size_t p = url.find("&page="); p != std::string::npos) url.resize(p);
        out.next = url + "&page=" + std::to_string(cur + 1);
    }
    return out;
}

WebPage FetchPage(int s, const std::string& url) { return s == 0 ? MotionPage(url) : HavenPage(url); }
// The list API has no names, so build one from the tags once a wallpaper is opened.
static void HavenDetail(WebItem& it) {
    std::string body, name;
    HttpInfo info;
    Json j;
    it.detail = 2;                // files are already known; a missing name is not an error
    if (!HttpGet("https://wallhaven.cc/api/v1/w/" + it.id.substr(3), body, info) || !Json::Parse(body, j)) return;
    int n = 0;
    for (auto& t : j["data"]["tags"].a) {
        std::string s = t["name"].str();
        if (s.empty() || t["purity"].str("sfw") != "sfw" || n == 3) continue;
        s[0] = (char)toupper((unsigned char)s[0]);
        name += (n++ ? ", " : "") + s;
    }
    if (!name.empty()) it.title = name;
}
void FetchDetail(WebItem& it) { if (it.source == 0) MotionDetail(it); else HavenDetail(it); }