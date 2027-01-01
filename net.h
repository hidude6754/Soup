#pragma once
#include "common.h"

struct HttpInfo {
    int status = 0;
    std::string finalUrl, contentType, fileName, error;
    uint64_t length = 0;
};
// Body chunks go to sink; returning false aborts.
bool HttpRequest(const std::string& url, HttpInfo& info, const std::function<bool(const char*, size_t)>& sink);
bool HttpGet(const std::string& url, std::string& body, HttpInfo& info);
// Streams to path via a .part file. progress(got,total) returning false cancels.
bool HttpDownload(const std::string& url, const std::string& path, HttpInfo& info, const std::function<bool(uint64_t, uint64_t)>& progress);