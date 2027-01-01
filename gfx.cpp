#include "gfx.h"
#include "scenes.h"
#include <d3dcompiler.h>
#include <mfapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wincodec.h>
#include <algorithm>
#include <cmath>

static const char* kVs = R"(
float4 main(uint id:SV_VertexID):SV_Position{ float2 t=float2((id<<1)&2,id&2); return float4(t*float2(2,-2)+float2(-1,1),0,1); })";

static const char* kCommon = R"(
cbuffer P:register(b0){
  float2 uRes; float uTime; float uAlpha;
  float2 uMouse; float uHue; float uBright;
  float uSat; float uContrast; float2 uTex;
  float2 uUvOff; float2 uUvScale;
};
float3 wpxAdjust(float3 c, float2 frag){
  if(abs(uHue)>0.001){
    float3 k=0.57735; float cs=cos(uHue), sn=sin(uHue);
    c=c*cs+cross(k,c)*sn+k*dot(k,c)*(1-cs);
  }
  float l=dot(c,float3(.299,.587,.114));
  c=lerp(l.xxx,c,uSat);
  c=(c-.5)*uContrast+.5;
  c*=uBright;
  float d=frac(52.9829189*frac(dot(frag,float2(0.06711056,0.00583715))));
  return saturate(c+(d-.5)/255.0);
}
)";

// Catmull-Rom when enlarging, plain trilinear when shrinking.
static const char* kBlit = R"(
Texture2D t0:register(t0); SamplerState s0:register(s0);
float3 sharp(float2 uv){
  float2 sp=uv*uTex, c=floor(sp-.5)+.5, f=sp-c;
  float2 w0=f*(-.5+f*(1-.5*f)), w1=1+f*f*(-2.5+1.5*f), w2=f*(.5+f*(2-1.5*f)), w3=f*f*(-.5+.5*f);
  float2 w12=w1+w2, o=w2/w12, a=(c-1)/uTex, b=(c+o)/uTex, d=(c+2)/uTex;
  float3 r=t0.SampleLevel(s0,float2(b.x,a.y),0).rgb*w12.x*w0.y+t0.SampleLevel(s0,float2(a.x,b.y),0).rgb*w0.x*w12.y
    +t0.SampleLevel(s0,float2(b.x,b.y),0).rgb*w12.x*w12.y+t0.SampleLevel(s0,float2(d.x,b.y),0).rgb*w3.x*w12.y
    +t0.SampleLevel(s0,float2(b.x,d.y),0).rgb*w12.x*w3.y;
  float n=w12.x*w0.y+w0.x*w12.y+w12.x*w12.y+w3.x*w12.y+w12.x*w3.y;
  return max(r/n,0);
}
float4 main(float4 pos:SV_Position):SV_Target{
  float2 uv=pos.xy/uRes*uUvScale+uUvOff;
  float2 px=fwidth(uv)*uTex;
  float3 c=max(px.x,px.y)<0.98 ? sharp(uv) : t0.Sample(s0,uv).rgb;
  if(any(uv<0)||any(uv>1)) c=0;
  return float4(wpxAdjust(c,pos.xy),uAlpha);
}
)";

static const char* kScenePre = R"(
float hash(float2 p){ p=frac(p*float2(123.34,456.21)); p+=dot(p,p+45.32); return frac(p.x*p.y); }
float2 hash2(float2 p){ float n=hash(p); return float2(n,hash(p+n+17.1)); }
float noise(float2 p){ float2 i=floor(p),f=frac(p); f=f*f*(3-2*f);
  return lerp(lerp(hash(i),hash(i+float2(1,0)),f.x),lerp(hash(i+float2(0,1)),hash(i+1),f.x),f.y); }
float fbm(float2 p){ float a=.5,s=0; [unroll]for(int i=0;i<5;i++){ s+=a*noise(p); p=mul(p,float2x2(1.6,1.2,-1.2,1.6)); a*=.5; } return s; }
float2 rot(float2 p,float a){ float c=cos(a),s=sin(a); return float2(c*p.x-s*p.y,s*p.x+c*p.y); }
float3 palette(float t,float3 a,float3 b,float3 c,float3 d){ return a+b*cos(6.28318*(c*t+d)); }
#line 1 "scene"
)";
static const char* kSceneMain = R"(
#line 1 "soup"
float4 main(float4 pos:SV_Position):SV_Target{
  float2 uv=pos.xy/uRes; uv.y=1-uv.y;
  float2 p=(uv-.5)*uRes/min(uRes.x,uRes.y);
  return float4(wpxAdjust(max(scene(uv,p),0),pos.xy),uAlpha);
}
)";

struct CB {
    float res[2], time, alpha, mouse[2], hue, bright, sat, contrast, tex[2], uvOff[2], uvScale[2];
};

static HRESULT Compile(const std::string& src, const char* target, ComPtr<ID3DBlob>& out, std::string* err) {
    ComPtr<ID3DBlob> e;
    HRESULT hr = D3DCompile(src.data(), src.size(), nullptr, nullptr, nullptr, "main", target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &out, &e);
    if (FAILED(hr) && err) *err = e ? std::string((char*)e->GetBufferPointer()) : HrText(hr);
    return hr;
}
ComPtr<ID3DBlob> CompileScene(const std::string& code, std::string& error) {
    ComPtr<ID3DBlob> b;
    error.clear();
    if (FAILED(Compile(std::string(kCommon) + kScenePre + code + kSceneMain, "ps_5_0", b, &error))) {
        // Keep the first few errors and drop the long path prefix.
        std::string r;
        size_t p = 0;
        for (int lines = 0; p < error.size() && lines < 6;) {
            size_t e = error.find('\n', p);
            if (e == std::string::npos) e = error.size();
            std::string l = error.substr(p, e - p);
            if (size_t q = l.rfind("scene(", l.find(':', 3)); q != std::string::npos) {
                size_t m = l.find(": ", l.find("error ", q));
                l = "Line " + std::to_string(atoi(l.c_str() + q + 6)) + ": " + (m == std::string::npos ? l.substr(q + 6) : l.substr(m + 2));
            }
            if (l.find("warning") == std::string::npos && !l.empty()) { r += l + "\n"; lines++; }
            p = e + 1;
        }
        error = r.empty() ? "Shader failed to compile." : r;
        return nullptr;
    }
    return b;
}

void Gfx::Trim() {
    if (!dev) return;
    ctx->ClearState();
    ctx->Flush();
    ComPtr<IDXGIDevice3> d;
    if (SUCCEEDED(dev.As(&d))) d->Trim();
}
HRESULT Gfx::Init() {
    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT;
    D3D_FEATURE_LEVEL fl[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, fl, 2, D3D11_SDK_VERSION, &dev, nullptr, &ctx);
    if (FAILED(hr)) hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, fl, 2, D3D11_SDK_VERSION, &dev, nullptr, &ctx);
    if (FAILED(hr)) hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, fl, 2, D3D11_SDK_VERSION, &dev, nullptr, &ctx);
    if (FAILED(hr)) return hr;
    ComPtr<ID3D10Multithread> mt;
    if (SUCCEEDED(dev.As(&mt))) mt->SetMultithreadProtected(TRUE);
    ComPtr<IDXGIDevice1> dx;
    dev.As(&dx);
    dx->SetMaximumFrameLatency(1);
    ComPtr<IDXGIAdapter> ad;
    dx->GetAdapter(&ad);
    DXGI_ADAPTER_DESC d{};
    ad->GetDesc(&d);
    Log("D3D11 device on %s", U8(d.Description).c_str());
    hr = ad->GetParent(IID_PPV_ARGS(&factory));
    if (FAILED(hr)) return hr;

    UINT token = 0;
    if (SUCCEEDED(MFCreateDXGIDeviceManager(&token, &mfMan))) mfMan->ResetDevice(dev.Get(), token);

    ComPtr<ID3DBlob> b;
    std::string err;
    if (FAILED(hr = Compile(kVs, "vs_5_0", b, &err))) { Log("vs: %s", err.c_str()); return hr; }
    dev->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &vs);
    b.Reset();
    if (FAILED(hr = Compile(std::string(kCommon) + kBlit, "ps_5_0", b, &err))) { Log("blit: %s", err.c_str()); return hr; }
    dev->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &blitPs);

    D3D11_SAMPLER_DESC sd{};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    dev->CreateSamplerState(&sd, &samp);
    D3D11_BLEND_DESC bd{};
    auto& r = bd.RenderTarget[0];
    r.BlendEnable = TRUE;
    r.SrcBlend = D3D11_BLEND_SRC_ALPHA; r.DestBlend = D3D11_BLEND_INV_SRC_ALPHA; r.BlendOp = D3D11_BLEND_OP_ADD;
    r.SrcBlendAlpha = D3D11_BLEND_ONE; r.DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA; r.BlendOpAlpha = D3D11_BLEND_OP_ADD;
    r.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    dev->CreateBlendState(&bd, &blend);
    D3D11_RASTERIZER_DESC rd{};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.DepthClipEnable = TRUE;
    dev->CreateRasterizerState(&rd, &raster);
    D3D11_BUFFER_DESC c{};
    c.ByteWidth = sizeof(CB);
    c.Usage = D3D11_USAGE_DYNAMIC;
    c.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    c.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    return dev->CreateBuffer(&c, nullptr, &cb);
}

static void Draw(Gfx& g, ID3D11PixelShader* ps, ID3D11ShaderResourceView* srv, ID3D11RenderTargetView* rt, const CB& c) {
    D3D11_MAPPED_SUBRESOURCE m;
    if (SUCCEEDED(g.ctx->Map(g.cb.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) { memcpy(m.pData, &c, sizeof c); g.ctx->Unmap(g.cb.Get(), 0); }
    D3D11_VIEWPORT vp{0, 0, c.res[0], c.res[1], 0, 1};
    g.ctx->OMSetRenderTargets(1, &rt, nullptr);
    g.ctx->OMSetBlendState(c.alpha < 0.999f ? g.blend.Get() : nullptr, nullptr, 0xffffffff);
    g.ctx->OMSetDepthStencilState(nullptr, 0);
    g.ctx->RSSetViewports(1, &vp);
    g.ctx->RSSetState(g.raster.Get());
    g.ctx->IASetInputLayout(nullptr);
    g.ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g.ctx->VSSetShader(g.vs.Get(), nullptr, 0);
    g.ctx->GSSetShader(nullptr, nullptr, 0);
    g.ctx->PSSetShader(ps, nullptr, 0);
    g.ctx->PSSetConstantBuffers(0, 1, g.cb.GetAddressOf());
    g.ctx->PSSetSamplers(0, 1, g.samp.GetAddressOf());
    g.ctx->PSSetShaderResources(0, 1, &srv);
    g.ctx->Draw(3, 0);
    ID3D11ShaderResourceView* none = nullptr;
    g.ctx->PSSetShaderResources(0, 1, &none);
    ID3D11RenderTargetView* noRt = nullptr;
    g.ctx->OMSetRenderTargets(1, &noRt, nullptr);
}
static CB Base(int w, int h, const Adjust& a, float alpha, float mx, float my) {
    CB c{};
    c.res[0] = (float)w; c.res[1] = (float)h;
    c.alpha = alpha;
    c.mouse[0] = mx; c.mouse[1] = my;
    c.hue = a.hue * 3.14159265f; c.bright = a.bright; c.sat = a.sat; c.contrast = a.contrast;
    return c;
}
void DrawScene(Gfx& g, ID3D11PixelShader* ps, ID3D11RenderTargetView* rt, int w, int h, double time, float mx, float my, const Adjust& a, float alpha) {
    CB c = Base(w, h, a, alpha, mx, my);
    c.time = (float)fmod(time, 7200.0);   // keep float precision on long runs
    Draw(g, ps, nullptr, rt, c);
}
void DrawImage(Gfx& g, ID3D11ShaderResourceView* srv, int tw, int th, ID3D11RenderTargetView* rt, int w, int h, const Adjust& a, float alpha, bool animate, double time, float mx, float my) {
    if (tw < 1 || th < 1) return;
    CB c = Base(w, h, a, alpha, mx, my);
    c.tex[0] = (float)tw; c.tex[1] = (float)th;
    float sx = (float)w / tw, sy = (float)h / th;
    if (a.fit == 0) sx = sy = std::max(sx, sy);
    else if (a.fit == 1) sx = sy = std::min(sx, sy);
    float z = std::max(0.1f, a.zoom);
    float dx = 0, dy = 0;
    if (animate && a.motion > 0.001f) {
        z *= 1 + 0.07f * a.motion + 0.02f * a.motion * (float)sin(time * 0.11);
        dx = (float)(sin(time * 0.13) * 0.45) + (mx - 0.5f) * 1.1f;
        dy = (float)(cos(time * 0.09) * 0.45) + (my - 0.5f) * 1.1f;
    }
    c.uvScale[0] = w / (tw * sx * z);
    c.uvScale[1] = h / (th * sy * z);
    float room = animate ? 0.03f * a.motion : 0;
    for (int i = 0; i < 2; i++) {
        float free = 1 - c.uvScale[i], pan = i ? a.panY : a.panX, d = i ? dy : dx;
        float off = free * (0.5f + 0.5f * pan) + std::clamp(d, -1.0f, 1.0f) * std::min(room, std::max(0.0f, free) * 0.5f);
        c.uvOff[i] = free >= 0 ? std::clamp(off, 0.0f, free) : off;
    }
    Draw(g, g.blitPs.Get(), srv, rt, c);
}

// --- images -----------------------------------------------------------
static IWICImagingFactory* Wic() {
    static ComPtr<IWICImagingFactory> f = [] {
        ComPtr<IWICImagingFactory> x;
        CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&x));
        return x;
    }();
    return f.Get();
}
bool DecodeImage(const std::string& path, Pixels& out, int maxDim) {
    auto* f = Wic();
    if (!f) return false;
    ComPtr<IWICBitmapDecoder> dec;
    ComPtr<IWICBitmapFrameDecode> fr;
    if (FAILED(f->CreateDecoderFromFilename(W(path).c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec)) || FAILED(dec->GetFrame(0, &fr))) return false;
    UINT w = 0, h = 0;
    fr->GetSize(&w, &h);
    if (!w || !h) return false;
    out.srcW = w; out.srcH = h;
    ComPtr<IWICBitmapSource> src = fr;
    if ((int)std::max(w, h) > maxDim) {
        double k = (double)maxDim / std::max(w, h);
        w = std::max(1u, (UINT)(w * k)); h = std::max(1u, (UINT)(h * k));
        ComPtr<IWICBitmapScaler> sc;
        f->CreateBitmapScaler(&sc);
        if (FAILED(sc->Initialize(src.Get(), w, h, WICBitmapInterpolationModeFant))) return false;
        src = sc;
    }
    ComPtr<IWICFormatConverter> cv;
    f->CreateFormatConverter(&cv);
    if (FAILED(cv->Initialize(src.Get(), GUID_WICPixelFormat32bppBGR, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom))) return false;
    out.w = w; out.h = h;
    out.bgra.resize((size_t)w * h * 4);
    if (FAILED(cv->CopyPixels(nullptr, w * 4, (UINT)out.bgra.size(), out.bgra.data()))) return false;
    for (size_t i = 3; i < out.bgra.size(); i += 4) out.bgra[i] = 255;
    return true;
}
// Embedded PNG with its transparency kept.
bool DecodeResource(const wchar_t* name, Pixels& out) {
    HRSRC r = FindResourceW(nullptr, name, (LPCWSTR)RT_RCDATA);
    auto* f = Wic();
    if (!r || !f) return false;
    ComPtr<IWICStream> s;
    ComPtr<IWICBitmapDecoder> dec;
    ComPtr<IWICBitmapFrameDecode> fr;
    ComPtr<IWICFormatConverter> cv;
    if (FAILED(f->CreateStream(&s)) || FAILED(s->InitializeFromMemory((BYTE*)LockResource(LoadResource(nullptr, r)), SizeofResource(nullptr, r))) ||
        FAILED(f->CreateDecoderFromStream(s.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &dec)) || FAILED(dec->GetFrame(0, &fr)) || FAILED(f->CreateFormatConverter(&cv)) ||
        FAILED(cv->Initialize(fr.Get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom))) return false;
    UINT w = 0, h = 0;
    cv->GetSize(&w, &h);
    out.w = out.srcW = w; out.h = out.srcH = h;
    out.bgra.resize((size_t)w * h * 4);
    return SUCCEEDED(cv->CopyPixels(nullptr, w * 4, (UINT)out.bgra.size(), out.bgra.data()));
}
bool ShellThumb(const std::string& path, Pixels& out, int w, int h) {
    ComPtr<IShellItemImageFactory> f;
    if (FAILED(SHCreateItemFromParsingName(W(path).c_str(), nullptr, IID_PPV_ARGS(&f)))) return false;
    HBITMAP bmp = nullptr;
    if (FAILED(f->GetImage(SIZE{w, h}, SIIGBF_BIGGERSIZEOK | SIIGBF_THUMBNAILONLY, &bmp))) return false;
    BITMAP b{};
    GetObject(bmp, sizeof b, &b);
    bool ok = false;
    if (b.bmWidth > 0 && b.bmHeight > 0) {
        out.w = out.srcW = b.bmWidth; out.h = out.srcH = b.bmHeight;
        out.bgra.resize((size_t)out.w * out.h * 4);
        BITMAPINFO bi{};
        bi.bmiHeader = {sizeof(BITMAPINFOHEADER), out.w, -out.h, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
        HDC dc = GetDC(nullptr);
        ok = GetDIBits(dc, bmp, 0, out.h, out.bgra.data(), &bi, DIB_RGB_COLORS) > 0;
        ReleaseDC(nullptr, dc);
        for (size_t i = 3; i < out.bgra.size(); i += 4) out.bgra[i] = 255;
    }
    DeleteObject(bmp);
    return ok;
}
bool CreateTexture(ID3D11Device* dev, const Pixels& px, Texture& out) {
    D3D11_TEXTURE2D_DESC d{};
    d.Width = px.w; d.Height = px.h; d.MipLevels = d.ArraySize = 1;
    d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_IMMUTABLE;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA s{px.bgra.data(), (UINT)px.w * 4, 0};
    if (FAILED(dev->CreateTexture2D(&d, &s, &out.tex)) || FAILED(dev->CreateShaderResourceView(out.tex.Get(), nullptr, &out.srv))) return false;
    out.w = px.w; out.h = px.h;
    return true;
}
bool CreateTextureMips(Gfx& g, const Pixels& px, Texture& out) {
    D3D11_TEXTURE2D_DESC d{};
    d.Width = px.w; d.Height = px.h; d.ArraySize = 1;
    d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    d.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
    if (FAILED(g.dev->CreateTexture2D(&d, nullptr, &out.tex)) || FAILED(g.dev->CreateShaderResourceView(out.tex.Get(), nullptr, &out.srv))) return false;
    g.ctx->UpdateSubresource(out.tex.Get(), 0, nullptr, px.bgra.data(), px.w * 4, 0);
    g.ctx->GenerateMips(out.srv.Get());
    out.w = px.w; out.h = px.h;
    return true;
}
bool CreateTarget(ID3D11Device* dev, int w, int h, Texture& out) {
    out = Texture();
    D3D11_TEXTURE2D_DESC d{};
    d.Width = w; d.Height = h; d.MipLevels = d.ArraySize = 1;
    d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    if (FAILED(dev->CreateTexture2D(&d, nullptr, &out.tex)) || FAILED(dev->CreateShaderResourceView(out.tex.Get(), nullptr, &out.srv)) ||
        FAILED(dev->CreateRenderTargetView(out.tex.Get(), nullptr, &out.rtv))) return false;
    out.w = w; out.h = h;
    return true;
}
bool SavePng(Gfx& g, ID3D11Texture2D* tex, const std::string& path) {
    D3D11_TEXTURE2D_DESC d;
    tex->GetDesc(&d);
    d.Usage = D3D11_USAGE_STAGING; d.BindFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ; d.MiscFlags = 0;
    ComPtr<ID3D11Texture2D> st;
    if (FAILED(g.dev->CreateTexture2D(&d, nullptr, &st))) return false;
    g.ctx->CopyResource(st.Get(), tex);
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(g.ctx->Map(st.Get(), 0, D3D11_MAP_READ, 0, &m))) return false;
    auto* f = Wic();
    ComPtr<IWICStream> s;
    ComPtr<IWICBitmapEncoder> e;
    ComPtr<IWICBitmapFrameEncode> fe;
    ComPtr<IPropertyBag2> pb;
    bool ok = false;
    ComPtr<IWICBitmap> bm;
    if (SUCCEEDED(f->CreateBitmapFromMemory(d.Width, d.Height, GUID_WICPixelFormat32bppBGR, m.RowPitch, m.RowPitch * d.Height, (BYTE*)m.pData, &bm)) && SUCCEEDED(f->CreateStream(&s)) &&
        SUCCEEDED(s->InitializeFromFilename(W(path).c_str(), GENERIC_WRITE)) && SUCCEEDED(f->CreateEncoder(GUID_ContainerFormatPng, nullptr, &e)) &&
        SUCCEEDED(e->Initialize(s.Get(), WICBitmapEncoderNoCache)) && SUCCEEDED(e->CreateNewFrame(&fe, &pb)) && SUCCEEDED(fe->Initialize(pb.Get()))) {
        WICPixelFormatGUID pf = GUID_WICPixelFormat24bppBGR;
        fe->SetSize(d.Width, d.Height);
        fe->SetPixelFormat(&pf);
        ok = SUCCEEDED(fe->WriteSource(bm.Get(), nullptr)) && SUCCEEDED(fe->Commit()) && SUCCEEDED(e->Commit());
    }
    g.ctx->Unmap(st.Get(), 0);
    return ok;
}
const std::vector<SceneDef>& BuiltinScenes() {
    static const std::vector<SceneDef> v(std::begin(kScenes), std::end(kScenes));
    return v;
}