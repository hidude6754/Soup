# Soup

Admove is very horny 

Moving 4K wallpapers for the Windows desktop. C++20, Dear ImGui, Direct3D 11 and Media Foundation.

## What it does
- Discover: browse, search and preview moving wallpapers from MotionBGs and 4K stills from Wallhaven, and set them in one click.
- Library: your downloads, your own files, direct links and eight built-in live scenes.
- Displays: a different wallpaper per monitor, with crop, colour, speed and sound.
- Game mode: while anything is fullscreen, every display rests, the video decoder closes and graphics memory is released.
- Pauses by itself when a window covers the desktop, when the PC is locked, and on battery.

Wallpapers and settings live in `Videos\Soup`. A `Videos\Wallpaper X` folder from the earlier version is renamed on first start.

## Install
`SoupSetup.exe` installs for the current user, no administrator needed, and adds Soup to Installed apps. Running a newer one updates in place.
Silent: `SoupSetup.exe /S [/D=folder] [/STARTUP=0|1] [/DESKTOP=0|1]` and `Uninstall.exe /S`.

## Build
MinGW-w64 GCC 14 or newer, CMake and Ninja:

    cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
    cmake --build build

This makes `Soup.exe`, `Uninstall.exe` and `SoupSetup.exe`. The version number is in `src/version.h`.

`res/make-icon.ps1` turns `logo.svg` into `app.ico`, `glyph.png` and `logo.png`.

## Licences
Soup is MIT licensed, see `LICENSE`. Dear ImGui is MIT licensed, see `third_party/imgui/LICENSE.txt`. Wallpapers belong to their artists.
