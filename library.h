#pragma once
#include "gfx.h"
#include "sources.h"

enum class Kind { Video, Image, Scene };
struct Item {
    std::string id, title, path, thumb, page, code, source;
    Kind kind = Kind::Video;
    int w = 0, h = 0;
    uint64_t size = 0;
    int64_t added = 0;
    bool fav = false, builtin = false;
    int rev = 0;
    Adjust adj;
};

struct Settings {
    int pauseMode = 2;            // 0 never, 1 fullscreen apps, 2 fullscreen or maximised
    int fpsCap = 60;
    bool gameMode = true;         // rest everywhere while something is fullscreen
    bool pauseOnBattery = true;
    bool closeToTray = true;
    int rotateMinutes = 0;
    bool rotateFavourites = false;
};

// UI-thread only.
struct Library {
    std::vector<Item> items;
    std::map<std::string, std::string> assigned;   // monitor key -> item id
    Settings settings;
    void Load();
    void Save();
    Item* Find(const std::string& id);
    void Add(Item it);            // replaces an item with the same id
    void Remove(const std::string& id, bool recycleFile);
};

struct Download {
    std::string title, itemId, error;
    std::atomic<uint64_t> got{0}, total{0};
    std::atomic<int> state{0};    // 0 queued, 1 running, 2 done, 3 failed, 4 cancelled
    std::atomic<bool> cancel{false};
    double finishedAt = 0;
};
// Runs in its own threads; onDone is called on the UI thread with the finished item.
std::shared_ptr<Download> StartDownload(const WebItem& web, const WebFile& file, std::function<void(Item)> onDone);
std::shared_ptr<Download> StartUrlDownload(const std::string& url, std::function<void(Item)> onDone);
void ImportFile(const std::string& path, std::function<void(Item, std::string error)> onDone);
void StopDownloads();
bool IsVideoExt(const std::string& path);
bool IsImageExt(const std::string& path);