#pragma once
#include "gfx.h"

class MediaHost;
// Hardware-decoded looping video rendered into a texture.
class VideoPlayer {
public:
    VideoPlayer();
    ~VideoPlayer();
    // ownDevice: decode on a separate device, so Close() returns every byte the driver keeps for decoding.
    bool Open(Gfx& g, const std::string& path, bool muted, bool ownDevice = false);
    void Close();
    void StartAt(double seconds) { seek = seconds; }   // call after Open
    bool Update(Gfx& g);              // true when a new frame landed in tex
    void SetPaused(bool p);
    void SetVolume(float v);
    void SetSpeed(float s);
    double Time() const;
    double Duration() const;
    Texture tex;
    bool hasFrame = false;
    int w = 0, h = 0;
    std::string error;
private:
    ComPtr<MediaHost> host;
    bool MakeDevice(Gfx& g);
    bool MakeTarget(Gfx& g, int w, int h);
    ComPtr<ID3D11Device> decDev;              // set only with ownDevice
    ComPtr<IMFDXGIDeviceManager> decMan;
    ComPtr<ID3D11Texture2D> decTex;           // same memory as tex, seen from decDev
    ComPtr<IDXGIKeyedMutex> decLock, texLock; // whoever holds the lock may touch the picture
    bool paused = false;
    float vol = -1, speed = 1;
    double seek = 0;
};