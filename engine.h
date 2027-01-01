#pragma once
#include "library.h"

struct MonitorInfo { std::string key, name; RECT rc{}; bool primary = false; };
struct MonitorStatus : MonitorInfo {
    std::string itemId, error;
    int state = 0;                // 0 empty, 1 loading, 2 playing, 3 paused (covered), 4 paused (user/battery/locked), 5 error, 6 resting for a game
    float fps = 0;
    int srcW = 0, srcH = 0;
};
std::vector<MonitorInfo> ListMonitors();

namespace Engine {
bool Start();
void Stop();
void SetWallpapers(std::map<std::string, Item> byMonitor);
void SetSettings(const Settings& s);
void SetPaused(bool p);
bool Paused();
bool Gaming();                    // a fullscreen app is running and game mode is on
void SetAway(bool away);          // locked or display off
void DisplaysChanged();
void ExplorerRestarted();
std::vector<MonitorStatus> Status();
bool DeviceLost();
std::string AttachMode();
void Capture(const std::string& prefix);
}