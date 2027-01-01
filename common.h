#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wrl/client.h>
#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

using Microsoft::WRL::ComPtr;

// --- text -------------------------------------------------------------
std::wstring W(const std::string& s);
std::string U8(const std::wstring& s);
std::string HashHex(const std::string& s);
std::string UrlEncode(const std::string& s);
std::string DecodeEntities(const std::string& s);
std::string SafeFileName(const std::string& s);
std::string HumanSize(uint64_t bytes);
std::string HrText(HRESULT hr);
std::string ToLower(std::string s);

// --- files ------------------------------------------------------------
std::string DataDir();            // Videos\Soup
std::string MovedPath(const std::string& path);   // follows files from the old "Wallpaper X" folder
std::string CacheDir();
std::string MediaDir();
bool FileExists(const std::string& path);
uint64_t FileSize(const std::string& path);
bool ReadFile(const std::string& path, std::string& out);
bool WriteFileAtomic(const std::string& path, const std::string& data);
void TrimCache(uint64_t maxBytes);
void Log(const char* fmt, ...);

double Now();                     // seconds, monotonic

// --- json -------------------------------------------------------------
struct Json {
    enum Type { Null, Bool, Num, Str, Arr, Obj } type = Null;
    bool b = false;
    double n = 0;
    std::string s;
    std::vector<Json> a;
    std::vector<std::pair<std::string, Json>> o;

    Json() = default;
    Json(bool v) : type(Bool), b(v) {}
    Json(double v) : type(Num), n(v) {}
    Json(int v) : type(Num), n(v) {}
    Json(int64_t v) : type(Num), n((double)v) {}
    Json(uint64_t v) : type(Num), n((double)v) {}
    Json(const char* v) : type(Str), s(v) {}
    Json(const std::string& v) : type(Str), s(v) {}
    static Json Array() { Json j; j.type = Arr; return j; }
    static Json Object() { Json j; j.type = Obj; return j; }

    const Json& operator[](const char* key) const;
    Json& Set(const std::string& key, Json v) { type = Obj; o.emplace_back(key, std::move(v)); return *this; }
    std::string str(const std::string& def = "") const { return type == Str ? s : def; }
    double num(double def = 0) const { return type == Num ? n : def; }
    float f(float def) const { return type == Num ? (float)n : def; }
    bool boolean(bool def = false) const { return type == Bool ? b : def; }
    std::string Dump() const;
    static bool Parse(const std::string& text, Json& out);
};

// --- background work --------------------------------------------------
void PoolStart(int threads);
void PoolStop();
void PoolPost(std::function<void()> fn);   // runs on a worker (COM initialised, MTA)
void UiPost(std::function<void()> fn);     // runs on the UI thread
void UiDrain();
extern HANDLE g_uiWake;
extern std::atomic<bool> g_quitting;