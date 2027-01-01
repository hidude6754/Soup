#pragma once
#include "common.h"

struct WebFile { std::string label, url; uint64_t size = 0; int w = 0, h = 0; };
struct WebItem {
    int source = 0;               // 0 MotionBGs, 1 Wallhaven
    std::string id, title, thumb, page, badge;
    std::string preview;          // video or large image
    std::vector<WebFile> files;   // best first
    std::vector<std::string> tags;
    bool moving = false;
    int detail = 0;               // 0 not loaded, 1 loading, 2 ready, 3 failed
    std::string error;
};
struct WebPage { std::vector<WebItem> items; std::string next, error; };
struct Category { const char* name; const char* query; };

const char* SourceName(int s);
const std::vector<Category>& Categories(int source);
std::string SearchUrl(int source, const std::string& text);
WebPage FetchPage(int source, const std::string& url);
void FetchDetail(WebItem& it);