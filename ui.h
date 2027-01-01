#pragma once
#include "engine.h"
#ifndef IMGUI_DEFINE_MATH_OPERATORS
#define IMGUI_DEFINE_MATH_OPERATORS
#endif
#include "imgui.h"

void UiInit(Gfx* g, HWND hwnd);
void UiShutdown();
void UiSleep();                   // free textures while hidden
void UiSetScale(float s);
void UiTick();                    // runs even while the window is hidden
void UiFrame();
void UiTestMouse();               // test builds only
void UiAfterRender(ID3D11Texture2D* back);
bool UiTitleHit(POINT client);    // true when an interactive control is under a title-bar point
void UiDrop(std::vector<std::string> files);
void UiNext();
void UiTogglePause();
bool UiCloseToTray();
extern std::atomic<bool> g_exitRequested;