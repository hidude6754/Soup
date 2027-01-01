#include <initguid.h>
#include "video.h"
#include <mfapi.h>
#include <mferror.h>
#include <mfmediaengine.h>
#include <cmath>

class MediaHost : public IMFMediaEngineNotify {
public:
    ComPtr<IMFMediaEngine> eng;
    ComPtr<IMFMediaEngineEx> ex;
    std::atomic<bool> meta{false}, resized{false};
    std::atomic<long> err{0}, errHr{0};

    STDMETHODIMP QueryInterface(REFIID id, void** out) override {
        if (id == __uuidof(IUnknown) || id == IID_IMFMediaEngineNotify) { *out = static_cast<IMFMediaEngineNotify*>(this); AddRef(); return S_OK; }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return ++ref; }
    STDMETHODIMP_(ULONG) Release() override { ULONG r = --ref; if (!r) delete this; return r; }
    STDMETHODIMP EventNotify(DWORD ev, DWORD_PTR p1, DWORD p2) override {
        if (ev == MF_MEDIA_ENGINE_EVENT_LOADEDMETADATA) meta = true;
        else if (ev == MF_MEDIA_ENGINE_EVENT_FORMATCHANGE) resized = true;
        else if (ev == MF_MEDIA_ENGINE_EVENT_ERROR) { errHr = (long)p2; err = (long)p1 ? (long)p1 : 1; }
        return S_OK;
    }
private:
    virtual ~MediaHost() = default;
    std::atomic<ULONG> ref{1};
};

VideoPlayer::VideoPlayer() = default;
VideoPlayer::~VideoPlayer() { Close(); }
bool VideoPlayer::MakeDevice(Gfx& g) {
    ComPtr<IDXGIDevice> dx;
    ComPtr<IDXGIAdapter> ad;
    if (FAILED(g.dev.As(&dx)) || FAILED(dx->GetAdapter(&ad))) return false;
    D3D_FEATURE_LEVEL fl[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    if (FAILED(D3D11CreateDevice(ad.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT, fl, 2, D3D11_SDK_VERSION, &decDev, nullptr, nullptr))) return false;
    ComPtr<ID3D10Multithread> mt;
    if (SUCCEEDED(decDev.As(&mt))) mt->SetMultithreadProtected(TRUE);
    if (SUCCEEDED(decDev.As(&dx))) dx->SetGPUThreadPriority(-7);
    UINT token = 0;
    return SUCCEEDED(MFCreateDXGIDeviceManager(&token, &decMan)) && SUCCEEDED(decMan->ResetDevice(decDev.Get(), token));
}
bool VideoPlayer::MakeTarget(Gfx& g, int vw, int vh) {
    if (!decDev) return CreateTarget(g.dev.Get(), vw, vh, tex);
    tex = Texture(); decTex.Reset(); decLock.Reset(); texLock.Reset();
    D3D11_TEXTURE2D_DESC d{};
    d.Width = vw; d.Height = vh; d.MipLevels = d.ArraySize = 1;
    d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    d.SampleDesc.Count = 1;
    d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    d.MiscFlags = D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;
    ComPtr<IDXGIResource> res;
    HANDLE h = nullptr;
    if (FAILED(decDev->CreateTexture2D(&d, nullptr, &decTex)) || FAILED(decTex.As(&res)) || FAILED(res->GetSharedHandle(&h)) ||
        FAILED(g.dev->OpenSharedResource(h, IID_PPV_ARGS(&tex.tex))) || FAILED(decTex.As(&decLock)) || FAILED(tex.tex.As(&texLock)) ||
        FAILED(g.dev->CreateShaderResourceView(tex.tex.Get(), nullptr, &tex.srv))) { tex = Texture(); return false; }
    tex.w = vw; tex.h = vh;
    return texLock->AcquireSync(0, 200) == S_OK;
}
bool VideoPlayer::Open(Gfx& g, const std::string& path, bool muted, bool ownDevice) {
    Close();
    error.clear();
    if (ownDevice && !MakeDevice(g)) { decDev.Reset(); decMan.Reset(); Log("separate video device unavailable, sharing"); }
    IMFDXGIDeviceManager* man = decMan ? decMan.Get() : g.mfMan.Get();
    host.Attach(new MediaHost);
    ComPtr<IMFMediaEngineClassFactory> f;
    ComPtr<IMFAttributes> at;
    HRESULT hr = CoCreateInstance(CLSID_MFMediaEngineClassFactory, nullptr, CLSCTX_INPROC_SERVER, IID_IMFMediaEngineClassFactory, (void**)f.GetAddressOf());
    if (SUCCEEDED(hr)) hr = MFCreateAttributes(&at, 3);
    if (SUCCEEDED(hr)) {
        at->SetUnknown(MF_MEDIA_ENGINE_CALLBACK, host.Get());
        if (man) at->SetUnknown(MF_MEDIA_ENGINE_DXGI_MANAGER, man);
        at->SetUINT32(MF_MEDIA_ENGINE_VIDEO_OUTPUT_FORMAT, DXGI_FORMAT_B8G8R8A8_UNORM);
        hr = f->CreateInstance(0, at.Get(), &host->eng);
    }
    if (SUCCEEDED(hr)) hr = host->eng->QueryInterface(IID_IMFMediaEngineEx, (void**)host->ex.GetAddressOf());
    ComPtr<IMFByteStream> bs;
    if (SUCCEEDED(hr)) hr = MFCreateFile(MF_ACCESSMODE_READ, MF_OPENMODE_FAIL_IF_NOT_EXIST, MF_FILEFLAGS_NONE, W(path).c_str(), &bs);
    if (SUCCEEDED(hr)) {
        host->eng->SetAutoPlay(TRUE);
        host->eng->SetLoop(TRUE);
        host->eng->SetMuted(muted);
        vol = muted ? 0.0f : -1.0f;
        BSTR url = SysAllocString(W(path).c_str());
        hr = host->ex->SetSourceFromByteStream(bs.Get(), url);
        SysFreeString(url);
    }
    if (FAILED(hr)) { error = HrText(hr); Log("video open failed %s: %s", path.c_str(), error.c_str()); Close(); return false; }
    return true;
}
void VideoPlayer::Close() {
    if (host) {
        if (host->eng) host->eng->Shutdown();
        host->ex.Reset();
        host->eng.Reset();     // breaks the callback reference cycle
        host.Reset();
    }
    if (texLock) texLock->ReleaseSync(0);
    tex = Texture();
    decTex.Reset(); decLock.Reset(); texLock.Reset(); decMan.Reset(); decDev.Reset();
    hasFrame = false;
    w = h = 0;
    paused = false;
    speed = 1;
    seek = 0;
}
bool VideoPlayer::Update(Gfx& g) {
    if (!host || !host->eng) return false;
    if (long e = host->err.exchange(0)) {
        long hr = host->errHr;
        error = e == MF_MEDIA_ENGINE_ERR_SRC_NOT_SUPPORTED || e == MF_MEDIA_ENGINE_ERR_DECODE ? "Windows has no decoder for this video format." : "Playback error.";
        Log("video error %ld hr=%s", e, HrText(hr).c_str());
        return false;
    }
    if (!host->meta) return false;
    if (!tex.tex || host->resized.exchange(false)) {
        DWORD vw = 0, vh = 0;
        if (FAILED(host->eng->GetNativeVideoSize(&vw, &vh)) || !vw || !vh) {
            if (!host->eng->HasVideo()) error = "This file has no video in it.";
            return false;
        }
        if (!tex.tex || (int)vw != tex.w || (int)vh != tex.h) {
            if (!MakeTarget(g, vw, vh)) { error = "Not enough video memory."; return false; }
            hasFrame = false;
        }
        w = vw; h = vh;
    }
    if (seek > 0) { host->eng->SetCurrentTime(seek); seek = 0; return false; }
    if (host->eng->IsSeeking()) return false;
    LONGLONG pts;
    if (host->eng->OnVideoStreamTick(&pts) != S_OK) return false;
    RECT dst{0, 0, tex.w, tex.h};
    MFVideoNormalizedRect src{0, 0, 1, 1};
    MFARGB black{0, 0, 0, 255};
    if (decDev) {
        // Hand the picture to the decoder, take it back once the new frame is in.
        texLock->ReleaseSync(0);
        bool mine = decLock->AcquireSync(0, 200) == S_OK;
        HRESULT hr = mine ? host->eng->TransferVideoFrame(decTex.Get(), &src, &dst, &black) : E_FAIL;
        if (mine) decLock->ReleaseSync(0);
        if (texLock->AcquireSync(0, 200) != S_OK) { error = "The graphics card stopped responding."; return false; }
        if (FAILED(hr)) return false;
    } else if (FAILED(host->eng->TransferVideoFrame(tex.tex.Get(), &src, &dst, &black))) return false;
    hasFrame = true;
    return true;
}
void VideoPlayer::SetPaused(bool p) {
    if (!host || !host->eng || p == paused) return;
    paused = p;
    if (p) host->eng->Pause(); else host->eng->Play();
}
void VideoPlayer::SetVolume(float v) {
    if (!host || !host->eng || v == vol) return;
    vol = v;
    host->eng->SetMuted(v <= 0.001f);
    host->eng->SetVolume(v * v);
}
void VideoPlayer::SetSpeed(float s) {
    if (!host || !host->eng || s == speed) return;
    speed = s;
    host->eng->SetDefaultPlaybackRate(s);
    host->eng->SetPlaybackRate(s);
}
double VideoPlayer::Time() const { return host && host->eng ? host->eng->GetCurrentTime() : 0; }
double VideoPlayer::Duration() const { double d = host && host->eng ? host->eng->GetDuration() : 0; return std::isfinite(d) ? d : 0; }