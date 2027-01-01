#pragma once
#include "common.h"
#include <d3d11_4.h>
#include <dxgi1_4.h>
#include <mfobjects.h>

struct Gfx {
    ComPtr<ID3D11Device> dev;
    ComPtr<ID3D11DeviceContext> ctx;
    ComPtr<IDXGIFactory2> factory;
    ComPtr<IMFDXGIDeviceManager> mfMan;
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> blitPs;
    ComPtr<ID3D11SamplerState> samp;
    ComPtr<ID3D11BlendState> blend;
    ComPtr<ID3D11RasterizerState> raster;
    ComPtr<ID3D11Buffer> cb;
    HRESULT Init();
    void Trim();                  // give cached driver memory back
};

struct Pixels { int w = 0, h = 0, srcW = 0, srcH = 0; std::vector<uint8_t> bgra; };
bool DecodeImage(const std::string& path, Pixels& out, int maxDim);
bool DecodeResource(const wchar_t* name, Pixels& out);
bool ShellThumb(const std::string& path, Pixels& out, int w, int h);

struct Texture {
    ComPtr<ID3D11Texture2D> tex;
    ComPtr<ID3D11ShaderResourceView> srv;
    ComPtr<ID3D11RenderTargetView> rtv;
    int w = 0, h = 0;
};
bool CreateTexture(ID3D11Device* dev, const Pixels& px, Texture& out);                       // free-threaded
bool CreateTextureMips(Gfx& g, const Pixels& px, Texture& out);                              // owning thread
bool CreateTarget(ID3D11Device* dev, int w, int h, Texture& out);
bool SavePng(Gfx& g, ID3D11Texture2D* tex, const std::string& path);

// Look controls shared by every wallpaper type.
struct Adjust {
    int fit = 0;                  // 0 fill, 1 fit, 2 stretch
    float panX = 0, panY = 0, zoom = 1;
    float bright = 1, contrast = 1, sat = 1, hue = 0;
    float speed = 1, volume = 0, motion = 0.5f;
};

ComPtr<ID3DBlob> CompileScene(const std::string& code, std::string& error);
void DrawScene(Gfx& g, ID3D11PixelShader* ps, ID3D11RenderTargetView* rt, int w, int h, double time, float mx, float my, const Adjust& a, float alpha);
void DrawImage(Gfx& g, ID3D11ShaderResourceView* srv, int tw, int th, ID3D11RenderTargetView* rt, int w, int h, const Adjust& a, float alpha, bool animate, double time, float mx, float my);

struct SceneDef { const char* id; const char* title; const char* code; };
const std::vector<SceneDef>& BuiltinScenes();