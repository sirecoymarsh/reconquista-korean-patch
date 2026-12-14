// ------------------------------------------------------------------------------------------------ Direct3D 11 GPU 4K Compositor & Presenter
// Moves 4K shadow storage (VRAM), Copy/Alpha/Mask/Transform/LineBlend/Nearest compositing,
// decoded art cache (up to 3 GB VRAM, zero 32-bit VA pressure), and Fant-equivalent Present
// onto the GPU via Direct3D 11 + DXGI Flip-Model. Falls back seamlessly to CPU if unavailable
// or if RECON_OFF=gpu is set.
#include <d3d11.h>
#include <dxgi1_5.h>
#include <tmmintrin.h>
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#include "gpu_shaders.inc"

struct GpuTex {
    Microsoft::WRL::ComPtr<ID3D11Texture2D> tex;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> rtv;
    int w = 0, h = 0;
    DXGI_FORMAT fmt = DXGI_FORMAT_UNKNOWN;
    bool shared = false;
    size_t bytes = 0;
    bool Valid() const { return tex != nullptr && srv != nullptr; }
    void Reset() { rtv.Reset(); srv.Reset(); tex.Reset(); w = h = 0; fmt = DXGI_FORMAT_UNKNOWN; shared = false; bytes = 0; }
};

struct GpuQuadInst {
    float dstRect[4];  // x0, y0, x1, y1
    float srcUV[4];    // u0, v0, u1, v1
    float maskUV[4];   // u0, v0, u1, v1
    float param[4];    // (alpha_t or R, flags or G, B, extra)
};

struct GpuVsCB { float invRtW, invRtH, p0, p1; };
struct GpuTransformCB { float center[4], mat[4], srcBounds[4], info[4]; };
struct GpuPresentCB { float srcRect[4], dstRect[4], texSize[4]; };

enum GpuOpKind : uint8_t { GPU_OP_COPY = 0, GPU_OP_ALPHA = 1, GPU_OP_MASK = 2, GPU_OP_MASK_DST = 3, GPU_OP_LINE = 4 };
struct GpuOp {
    ID3D11Texture2D* rtTex;
    ID3D11RenderTargetView* rtv;
    int rtW, rtH;
    ID3D11ShaderResourceView* srcSrv;
    ID3D11ShaderResourceView* maskSrv;
    ID3D11ShaderResourceView* palSrv;
    GpuOpKind kind;
    GpuQuadInst inst;
};

static bool gpuOn = false, gpuTried = false, gpuTearing = false;
static bool gpuLostPending = false;   // review fix (H2): set when Present reports a lost device; the Present hook falls back
static Microsoft::WRL::ComPtr<ID3D11Device> gpuDev;
static Microsoft::WRL::ComPtr<ID3D11DeviceContext> gpuCtx;
static Microsoft::WRL::ComPtr<IDXGIFactory2> gpuFac;
static Microsoft::WRL::ComPtr<IDXGISwapChain1> gpuSwap;
static Microsoft::WRL::ComPtr<ID3D11RenderTargetView> gpuBackRtv;
static Microsoft::WRL::ComPtr<ID3D11VertexShader> gpuVsQuad;
static Microsoft::WRL::ComPtr<ID3D11PixelShader> gpuPsCopy, gpuPsAlpha, gpuPsMask, gpuPsMaskDst, gpuPsLine, gpuPsTransform, gpuPsTransformMask, gpuPsPresent, gpuPsOverlay;
// 12-10 (네이티브): gpuFlags = the compositor shaders are the F ones (alpha of a BGRA page = picture 1 / text 0) with the
// dual-source gpuBsAlpha; gpuNative = the 네이티브 Present shaders exist too. RECON_OFF=native turns both off.
static Microsoft::WRL::ComPtr<ID3D11PixelShader> gpuPsNativeBlocks, gpuPsPresentNative;
static bool gpuFlags = false, gpuNative = false;
static Microsoft::WRL::ComPtr<ID3D11InputLayout> gpuLayout;
static Microsoft::WRL::ComPtr<ID3D11Buffer> gpuVsCB, gpuTfCB, gpuPrCB, gpuInstVB;
static Microsoft::WRL::ComPtr<ID3D11SamplerState> gpuSampPoint, gpuSampLinear;
static Microsoft::WRL::ComPtr<ID3D11RasterizerState> gpuRast;
static Microsoft::WRL::ComPtr<ID3D11BlendState> gpuBsOpaque, gpuBsAlpha, gpuBsMulMask, gpuBsPremul;
static Microsoft::WRL::ComPtr<ID3D11Texture2D> gpuPalTex;
static Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> gpuPalSrv;
static RGBQUAD gpuLastPal[256]{};
static bool gpuPalValid = false;

static HWND gpuCanvas = nullptr;
static int gpuSwapW = 0, gpuSwapH = 0;
static GpuTex gpuScratch24, gpuScratch8;
static GpuTex gpuUpload24[4], gpuUpload8[4], gpuUploadSm24[8], gpuUploadSm8[8], gpuTextUpload;
static int gpuUp24Idx = 0, gpuUp8Idx = 0, gpuUpSm24Idx = 0, gpuUpSm8Idx = 0;
static std::vector<uint8_t> gpuPackBuf;
static std::unordered_set<ID3D11Texture2D*> gpuUploadInFlight;
static std::vector<GpuTex> gpuPool;
static size_t gpuPoolBytes = 0;
static size_t gpuCacheLimit = 2048ull << 20;
static constexpr size_t MAX_GPU_INST = 4096;
static std::vector<GpuOp> gpuBatch;
static std::unordered_set<ID3D11Texture2D*> gpuDirtyRts;
static std::vector<Microsoft::WRL::ComPtr<ID3D11Resource>> gpuBatchHold; // keep SRVs/RTs alive until flush
// Review fix (H1): gpuBatch keeps the views as bare pointers, and holding only the textures does not keep a view alive.
// A slot that grows (GpuEnsureDefault -> Reset), a recycled shadow, or a cache eviction before GpuFlush left GpuFlush
// binding freed SRVs/RTVs. Hold the views too (a view also holds its texture). RECON_OFF=viewhold restores the old way.
static std::vector<Microsoft::WRL::ComPtr<ID3D11View>> gpuBatchViews;

// Auto-mode cached overlay texture on GPU (zero per-frame GDI)
static GpuTex gpuAutoTex;
static int gpuAutoRate = -1, gpuAutoW = 0, gpuAutoH = 0;

// Fast SSSE3 BGR24 -> BGRA32 packing (16 pixels per iteration)
static bool HasSSSE3() {
    static const bool ok = [] { int r[4]; __cpuid(r, 1); return ((r[2] >> 9) & 1) != 0; }();
    return ok;
}
static void PackBGR24toBGRA32(uint8_t* dst, const uint8_t* src, int pixels) {
    int i = 0;
    if (HasSSSE3()) {
        const __m128i shuf = _mm_setr_epi8(0, 1, 2, -1, 3, 4, 5, -1, 6, 7, 8, -1, 9, 10, 11, -1);
        const __m128i alpha = _mm_set1_epi32(int(0xFF000000u));
        for (; i + 16 <= pixels; i += 16, src += 48, dst += 64) {
            __m128i v0 = _mm_loadu_si128((const __m128i*)(src + 0));
            __m128i v1 = _mm_loadu_si128((const __m128i*)(src + 16));
            __m128i v2 = _mm_loadu_si128((const __m128i*)(src + 32));
            __m128i p0 = _mm_or_si128(_mm_shuffle_epi8(v0, shuf), alpha);
            __m128i p1 = _mm_or_si128(_mm_shuffle_epi8(_mm_alignr_epi8(v1, v0, 12), shuf), alpha);
            __m128i p2 = _mm_or_si128(_mm_shuffle_epi8(_mm_alignr_epi8(v2, v1, 8), shuf), alpha);
            __m128i p3 = _mm_or_si128(_mm_shuffle_epi8(_mm_srli_si128(v2, 4), shuf), alpha);
            _mm_storeu_si128((__m128i*)(dst + 0), p0);
            _mm_storeu_si128((__m128i*)(dst + 16), p1);
            _mm_storeu_si128((__m128i*)(dst + 32), p2);
            _mm_storeu_si128((__m128i*)(dst + 48), p3);
        }
    }
    for (; i < pixels; i++, src += 3, dst += 4) {
        dst[0] = src[0]; dst[1] = src[1]; dst[2] = src[2]; dst[3] = 255;
    }
}
static void UnpackBGRA32toBGR24(uint8_t* dst, const uint8_t* src, int pixels) {
    for (int i = 0; i < pixels; i++, src += 4, dst += 3) {
        dst[0] = src[0]; dst[1] = src[1]; dst[2] = src[2];
    }
}

static size_t GpuFormatBpp(DXGI_FORMAT f) { return f == DXGI_FORMAT_R8_UNORM ? 1 : 4; }

static bool GpuInit() {
    if (gpuTried) return gpuOn;
    gpuTried = true;
    if (Off(OFF_GPU)) return false;
    D3D_FEATURE_LEVEL fls[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0 };
    D3D_FEATURE_LEVEL got = D3D_FEATURE_LEVEL_11_0;
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, fls, 4, D3D11_SDK_VERSION, &gpuDev, &got, &gpuCtx);
    if (FAILED(hr)) {
        if (logFile) { fprintf(logFile, "gpu_init failed device hr=%08lx\n", (unsigned long)hr); fflush(logFile); }
        return false;
    }
    Microsoft::WRL::ComPtr<IDXGIDevice> dxgiDev;
    Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
    if (FAILED(gpuDev.As(&dxgiDev)) || FAILED(dxgiDev->GetAdapter(&adapter)) || FAILED(adapter->GetParent(IID_PPV_ARGS(&gpuFac)))) {
        gpuDev.Reset(); gpuCtx.Reset(); return false;
    }
    Microsoft::WRL::ComPtr<IDXGIFactory5> fac5;
    if (SUCCEEDED(gpuFac.As(&fac5))) {
        BOOL allow = FALSE;
        if (SUCCEEDED(fac5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &allow, sizeof(allow)))) gpuTearing = allow != FALSE;
    }
    Microsoft::WRL::ComPtr<IDXGIAdapter3> ad3;
    if (SUCCEEDED(adapter.As(&ad3))) {
        DXGI_QUERY_VIDEO_MEMORY_INFO vmi{};
        if (SUCCEEDED(ad3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &vmi)) && vmi.Budget > 0) {
            gpuCacheLimit = size_t(std::clamp<uint64_t>(vmi.Budget / 2, 512ull << 20, 3072ull << 20));
        }
    }
    bool ok = true;
    // 12-10 (네이티브): the F compositor shaders need dual-source blending; without it (or with RECON_OFF=native) the
    // shaders stay as before and 네이티브 shows as 원본.
    gpuFlags = !Off(OFF_NATIVE);
    Microsoft::WRL::ComPtr<ID3D11BlendState> bsDual;
    if (gpuFlags) {
        D3D11_BLEND_DESC bd{}; auto& rt = bd.RenderTarget[0];
        rt.BlendEnable = TRUE; rt.SrcBlend = D3D11_BLEND_SRC1_ALPHA; rt.DestBlend = D3D11_BLEND_INV_SRC1_ALPHA; rt.BlendOp = D3D11_BLEND_OP_ADD;
        rt.SrcBlendAlpha = D3D11_BLEND_SRC1_ALPHA; rt.DestBlendAlpha = D3D11_BLEND_INV_SRC1_ALPHA; rt.BlendOpAlpha = D3D11_BLEND_OP_ADD;
        rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        gpuFlags = SUCCEEDED(gpuDev->CreateBlendState(&bd, &bsDual));
    }
    auto makePS = [&](const unsigned char* code, size_t size, Microsoft::WRL::ComPtr<ID3D11PixelShader>& out) {
        return SUCCEEDED(gpuDev->CreatePixelShader(code, size, nullptr, &out));
    };
    ok = ok && SUCCEEDED(gpuDev->CreateVertexShader(g_VsQuad, sizeof(g_VsQuad), nullptr, &gpuVsQuad));
    ok = ok && (gpuFlags ? makePS(g_PsCopyF, sizeof(g_PsCopyF), gpuPsCopy) : makePS(g_PsCopy, sizeof(g_PsCopy), gpuPsCopy));
    ok = ok && (gpuFlags ? makePS(g_PsAlphaF, sizeof(g_PsAlphaF), gpuPsAlpha) : makePS(g_PsAlpha, sizeof(g_PsAlpha), gpuPsAlpha));
    ok = ok && (gpuFlags ? makePS(g_PsMaskF, sizeof(g_PsMaskF), gpuPsMask) : makePS(g_PsMask, sizeof(g_PsMask), gpuPsMask));
    ok = ok && makePS(g_PsMaskDst, sizeof(g_PsMaskDst), gpuPsMaskDst);
    ok = ok && (gpuFlags ? makePS(g_PsLineBlendF, sizeof(g_PsLineBlendF), gpuPsLine) : makePS(g_PsLineBlend, sizeof(g_PsLineBlend), gpuPsLine));
    ok = ok && (gpuFlags ? makePS(g_PsTransformF, sizeof(g_PsTransformF), gpuPsTransform) : makePS(g_PsTransform, sizeof(g_PsTransform), gpuPsTransform));
    ok = ok && makePS(g_PsTransformMask, sizeof(g_PsTransformMask), gpuPsTransformMask);
    ok = ok && makePS(g_PsPresentFant, sizeof(g_PsPresentFant), gpuPsPresent);
    ok = ok && makePS(g_PsOverlay, sizeof(g_PsOverlay), gpuPsOverlay);
    gpuNative = ok && gpuFlags && makePS(g_PsNativeBlocks, sizeof(g_PsNativeBlocks), gpuPsNativeBlocks)
                && makePS(g_PsPresentNative, sizeof(g_PsPresentNative), gpuPsPresentNative);

    D3D11_INPUT_ELEMENT_DESC ied[] = {
        { "INST", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0,  D3D11_INPUT_PER_INSTANCE_DATA, 1 },
        { "INST", 1, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 16, D3D11_INPUT_PER_INSTANCE_DATA, 1 },
        { "INST", 2, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 32, D3D11_INPUT_PER_INSTANCE_DATA, 1 },
        { "INST", 3, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 48, D3D11_INPUT_PER_INSTANCE_DATA, 1 },
    };
    ok = ok && SUCCEEDED(gpuDev->CreateInputLayout(ied, 4, g_VsQuad, sizeof(g_VsQuad), &gpuLayout));

    auto makeCB = [&](UINT sz, Microsoft::WRL::ComPtr<ID3D11Buffer>& out) {
        D3D11_BUFFER_DESC bd{ sz, D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0 };
        return SUCCEEDED(gpuDev->CreateBuffer(&bd, nullptr, &out));
    };
    ok = ok && makeCB(sizeof(GpuVsCB), gpuVsCB) && makeCB(sizeof(GpuTransformCB), gpuTfCB) && makeCB(sizeof(GpuPresentCB), gpuPrCB);
    {
        D3D11_BUFFER_DESC bd{ UINT(MAX_GPU_INST * sizeof(GpuQuadInst)), D3D11_USAGE_DYNAMIC, D3D11_BIND_VERTEX_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0 };
        ok = ok && SUCCEEDED(gpuDev->CreateBuffer(&bd, nullptr, &gpuInstVB));
    }
    auto makeSamp = [&](D3D11_FILTER f, Microsoft::WRL::ComPtr<ID3D11SamplerState>& out) {
        D3D11_SAMPLER_DESC sd{}; sd.Filter = f; sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP; sd.MaxLOD = D3D11_FLOAT32_MAX;
        return SUCCEEDED(gpuDev->CreateSamplerState(&sd, &out));
    };
    ok = ok && makeSamp(D3D11_FILTER_MIN_MAG_MIP_POINT, gpuSampPoint) && makeSamp(D3D11_FILTER_MIN_MAG_MIP_LINEAR, gpuSampLinear);

    D3D11_RASTERIZER_DESC rd{}; rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE; rd.DepthClipEnable = TRUE;
    ok = ok && SUCCEEDED(gpuDev->CreateRasterizerState(&rd, &gpuRast));

    auto makeBS = [&](BOOL en, D3D11_BLEND src, D3D11_BLEND dst, Microsoft::WRL::ComPtr<ID3D11BlendState>& out) {
        D3D11_BLEND_DESC bd{}; auto& rt = bd.RenderTarget[0];
        rt.BlendEnable = en; rt.SrcBlend = src; rt.DestBlend = dst; rt.BlendOp = D3D11_BLEND_OP_ADD;
        rt.SrcBlendAlpha = D3D11_BLEND_ONE; rt.DestBlendAlpha = D3D11_BLEND_ZERO; rt.BlendOpAlpha = D3D11_BLEND_OP_ADD;
        rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        return SUCCEEDED(gpuDev->CreateBlendState(&bd, &out));
    };
    ok = ok && makeBS(FALSE, D3D11_BLEND_ONE, D3D11_BLEND_ZERO, gpuBsOpaque)
            && makeBS(TRUE, D3D11_BLEND_SRC_ALPHA, D3D11_BLEND_INV_SRC_ALPHA, gpuBsAlpha)
            && makeBS(TRUE, D3D11_BLEND_ZERO, D3D11_BLEND_SRC_COLOR, gpuBsMulMask)
            && makeBS(TRUE, D3D11_BLEND_ONE, D3D11_BLEND_INV_SRC_ALPHA, gpuBsPremul);
    if (ok && gpuFlags) gpuBsAlpha = bsDual;   // Alpha, Mask, LineBlend and a masked Transform: same RGB, the flag in alpha

    D3D11_TEXTURE2D_DESC pd{ 256, 1, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_DYNAMIC, D3D11_BIND_SHADER_RESOURCE, D3D11_CPU_ACCESS_WRITE, 0 };
    ok = ok && SUCCEEDED(gpuDev->CreateTexture2D(&pd, nullptr, &gpuPalTex)) && SUCCEEDED(gpuDev->CreateShaderResourceView(gpuPalTex.Get(), nullptr, &gpuPalSrv));

    if (!ok) {
        gpuDev.Reset(); gpuCtx.Reset(); gpuFac.Reset();
        if (logFile) { fprintf(logFile, "gpu_init failed resources\n"); fflush(logFile); }
        return false;
    }
    gpuOn = true;
    DXGI_ADAPTER_DESC desc{}; adapter->GetDesc(&desc);
    char adName[128]{}; WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, adName, sizeof(adName), nullptr, nullptr);
    if (logFile) { fprintf(logFile, "gpu_init ok adapter=%s fl=%x tearing=%d vram_cache_mb=%u flags=%d native=%d\n", adName, unsigned(got), int(gpuTearing), unsigned(gpuCacheLimit >> 20), int(gpuFlags), int(gpuNative)); fflush(logFile); }
    return true;
}

static GpuTex GpuAllocRT(int w, int h, DXGI_FORMAT fmt) {
    for (size_t i = gpuPool.size(); i-- > 0;) {
        if (gpuPool[i].w == w && gpuPool[i].h == h && gpuPool[i].fmt == fmt) {
            GpuTex t = std::move(gpuPool[i]);
            gpuPoolBytes -= t.bytes;
            gpuPool.erase(gpuPool.begin() + i);
            hSpareHit++;
            return t;
        }
    }
    hSpareMiss++;
    GpuTex t;
    D3D11_TEXTURE2D_DESC td{ UINT(w), UINT(h), 1, 1, fmt, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET, 0, 0 };
    // Review (H3): a failed allocation made the caller skip its drawing with no trace; log the first few.
    static unsigned failLogged = 0;
    HRESULT hr = gpuDev->CreateTexture2D(&td, nullptr, &t.tex);
    if (SUCCEEDED(hr)) hr = gpuDev->CreateShaderResourceView(t.tex.Get(), nullptr, &t.srv);
    if (SUCCEEDED(hr)) hr = gpuDev->CreateRenderTargetView(t.tex.Get(), nullptr, &t.rtv);
    if (FAILED(hr)) {
        if (logFile && failLogged < 20) { failLogged++; fprintf(logFile, "gpu_alloc_fail w=%d h=%d fmt=%d hr=%08lx\n", w, h, int(fmt), (unsigned long)hr); fflush(logFile); }
        return {};
    }
    t.w = w; t.h = h; t.fmt = fmt; t.shared = false; t.bytes = size_t(w) * size_t(h) * GpuFormatBpp(fmt);
    return t;
}

static void GpuRecycleTex(GpuTex& t) {
    if (!t.Valid()) return;
    if (!t.shared && t.rtv && !Off(OFF_POOL) && t.bytes >= (1u << 20) && gpuPool.size() < 28 && gpuPoolBytes + t.bytes <= (512ull << 20)) {
        gpuPoolBytes += t.bytes;
        gpuPool.push_back(std::move(t));
        t = GpuTex{};
        return;
    }
    t.Reset();
}

// Thread-safe: creates an immutable VRAM texture + SRV directly from a worker thread!
static GpuTex GpuCreateImmutable(int w, int h, DXGI_FORMAT fmt, const void* data, UINT pitch) {
    if (!gpuDev || w <= 0 || h <= 0 || !data) return {};
    GpuTex t;
    D3D11_TEXTURE2D_DESC td{ UINT(w), UINT(h), 1, 1, fmt, {1, 0}, D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE, 0, 0 };
    D3D11_SUBRESOURCE_DATA sd{ data, pitch, 0 };
    if (FAILED(gpuDev->CreateTexture2D(&td, &sd, &t.tex))) return {};
    if (FAILED(gpuDev->CreateShaderResourceView(t.tex.Get(), nullptr, &t.srv))) return {};
    t.w = w; t.h = h; t.fmt = fmt; t.shared = true; t.bytes = size_t(w) * size_t(h) * GpuFormatBpp(fmt);
    return t;
}

static bool GpuEnsureDynamic(GpuTex& t, int w, int h, DXGI_FORMAT fmt) {
    if (t.Valid() && t.w >= w && t.h >= h && t.fmt == fmt) return true;
    int nw = std::max(w, t.w), nh = std::max(h, t.h);
    t.Reset();
    D3D11_TEXTURE2D_DESC td{ UINT(nw), UINT(nh), 1, 1, fmt, {1, 0}, D3D11_USAGE_DYNAMIC, D3D11_BIND_SHADER_RESOURCE, D3D11_CPU_ACCESS_WRITE, 0 };
    if (FAILED(gpuDev->CreateTexture2D(&td, nullptr, &t.tex)) || FAILED(gpuDev->CreateShaderResourceView(t.tex.Get(), nullptr, &t.srv))) { t.Reset(); return false; }
    t.w = nw; t.h = nh; t.fmt = fmt; t.bytes = size_t(nw) * size_t(nh) * GpuFormatBpp(fmt);
    return true;
}

static bool GpuEnsureDefault(GpuTex& t, int w, int h, DXGI_FORMAT fmt) {
    if (t.Valid() && t.w >= w && t.h >= h && t.fmt == fmt) return true;
    int nw = std::max(w, t.w), nh = std::max(h, t.h);
    t.Reset();
    D3D11_TEXTURE2D_DESC td{ UINT(nw), UINT(nh), 1, 1, fmt, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0 };
    if (FAILED(gpuDev->CreateTexture2D(&td, nullptr, &t.tex)) || FAILED(gpuDev->CreateShaderResourceView(t.tex.Get(), nullptr, &t.srv))) { t.Reset(); return false; }
    t.w = nw; t.h = nh; t.fmt = fmt; t.bytes = size_t(nw) * size_t(nh) * GpuFormatBpp(fmt);
    return true;
}

static void GpuUpdatePalette(const RGBQUAD* pal) {
    if (!pal) return;
    if (gpuPalValid && memcmp(gpuLastPal, pal, sizeof(gpuLastPal)) == 0) return;
    memcpy(gpuLastPal, pal, sizeof(gpuLastPal));
    gpuPalValid = true;
    D3D11_MAPPED_SUBRESOURCE ms{};
    if (SUCCEEDED(gpuCtx->Map(gpuPalTex.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) {
        auto* d = (uint32_t*)ms.pData;
        for (int i = 0; i < 256; i++) d[i] = uint32_t(pal[i].rgbBlue) | (uint32_t(pal[i].rgbGreen) << 8) | (uint32_t(pal[i].rgbRed) << 16) | 0xFF000000u;
        gpuCtx->Unmap(gpuPalTex.Get(), 0);
    }
}

static void GpuFlush() {
    if (gpuBatch.empty()) return;
    LONGLONG t0 = Now();
    size_t total = gpuBatch.size(), offset = 0;
    while (offset < total) {
        size_t chunk = std::min(total - offset, MAX_GPU_INST);
        D3D11_MAPPED_SUBRESOURCE ms{};
        if (FAILED(gpuCtx->Map(gpuInstVB.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) break;
        auto* dst = (GpuQuadInst*)ms.pData;
        for (size_t i = 0; i < chunk; i++) dst[i] = gpuBatch[offset + i].inst;
        gpuCtx->Unmap(gpuInstVB.Get(), 0);

        UINT stride = sizeof(GpuQuadInst), vbOff = 0;
        ID3D11Buffer* vb = gpuInstVB.Get();
        gpuCtx->IASetInputLayout(gpuLayout.Get());
        gpuCtx->IASetVertexBuffers(0, 1, &vb, &stride, &vbOff);
        gpuCtx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        gpuCtx->VSSetShader(gpuVsQuad.Get(), nullptr, 0);
        gpuCtx->RSSetState(gpuRast.Get());
        ID3D11SamplerState* samps[2] = { gpuSampPoint.Get(), gpuSampLinear.Get() };
        gpuCtx->PSSetSamplers(0, 2, samps);

        ID3D11RenderTargetView* curRtv = nullptr;
        int curW = 0, curH = 0;
        GpuOpKind curKind = GpuOpKind(255);
        for (size_t i = 0; i < chunk;) {
            const auto& op = gpuBatch[offset + i];
            size_t j = i + 1;
            while (j < chunk) {
                const auto& nx = gpuBatch[offset + j];
                if (nx.rtv != op.rtv || nx.srcSrv != op.srcSrv || nx.maskSrv != op.maskSrv || nx.palSrv != op.palSrv || nx.kind != op.kind) break;
                j++;
            }
            if (op.rtv != curRtv) {
                curRtv = op.rtv;
                ID3D11ShaderResourceView* nulls[3]{}; gpuCtx->PSSetShaderResources(0, 3, nulls);
                gpuCtx->OMSetRenderTargets(1, &curRtv, nullptr);
                if (op.rtW != curW || op.rtH != curH) {
                    curW = op.rtW; curH = op.rtH;
                    D3D11_VIEWPORT vp{ 0, 0, float(curW), float(curH), 0, 1 };
                    gpuCtx->RSSetViewports(1, &vp);
                    D3D11_MAPPED_SUBRESOURCE cb{};
                    if (SUCCEEDED(gpuCtx->Map(gpuVsCB.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &cb))) {
                        *(GpuVsCB*)cb.pData = { 1.0f / float(curW), 1.0f / float(curH), 0, 0 };
                        gpuCtx->Unmap(gpuVsCB.Get(), 0);
                    }
                    ID3D11Buffer* cbs[] = { gpuVsCB.Get() };
                    gpuCtx->VSSetConstantBuffers(0, 1, cbs);
                }
            }
            if (op.kind != curKind) {
                curKind = op.kind;
                ID3D11PixelShader* ps = gpuPsCopy.Get();
                ID3D11BlendState* bs = gpuBsOpaque.Get();
                if (curKind == GPU_OP_ALPHA) { ps = gpuPsAlpha.Get(); bs = gpuBsAlpha.Get(); }
                else if (curKind == GPU_OP_MASK) { ps = gpuPsMask.Get(); bs = gpuBsAlpha.Get(); }
                else if (curKind == GPU_OP_MASK_DST) { ps = gpuPsMaskDst.Get(); bs = gpuBsMulMask.Get(); }
                else if (curKind == GPU_OP_LINE) { ps = gpuPsLine.Get(); bs = gpuBsAlpha.Get(); }
                gpuCtx->PSSetShader(ps, nullptr, 0);
                gpuCtx->OMSetBlendState(bs, nullptr, 0xFFFFFFFFu);
            }
            ID3D11ShaderResourceView* srvs[3] = { op.srcSrv, op.maskSrv, op.palSrv };
            gpuCtx->PSSetShaderResources(0, 3, srvs);
            gpuCtx->DrawInstanced(4, UINT(j - i), 0, UINT(i));
            i = j;
        }
        ID3D11ShaderResourceView* nulls[3]{}; gpuCtx->PSSetShaderResources(0, 3, nulls);
        offset += chunk;
    }
    if (perf) pCompose += Ms(t0);
    gpuBatch.clear();
    gpuDirtyRts.clear();
    gpuUploadInFlight.clear();
    gpuBatchHold.clear();
    gpuBatchViews.clear();
}

static void GpuFlushIfReading(ID3D11Texture2D* tex) {
    if (tex && gpuDirtyRts.count(tex)) GpuFlush();
}

static void GpuEmitQuad(GpuTex& dst, const GpuTex* src, const GpuTex* mask, ID3D11ShaderResourceView* palSrv, GpuOpKind kind, const GpuQuadInst& inst) {
    if (src && src->tex) GpuFlushIfReading(src->tex.Get());
    if (mask && mask->tex) GpuFlushIfReading(mask->tex.Get());
    if (gpuBatch.size() >= MAX_GPU_INST) GpuFlush();
    gpuBatch.push_back({ dst.tex.Get(), dst.rtv.Get(), dst.w, dst.h, src ? src->srv.Get() : nullptr, mask ? mask->srv.Get() : nullptr, palSrv, kind, inst });
    gpuDirtyRts.insert(dst.tex.Get());
    gpuBatchHold.push_back(dst.tex);
    if (src && src->tex) gpuBatchHold.push_back(src->tex);
    if (mask && mask->tex) gpuBatchHold.push_back(mask->tex);
    if (!Off(OFF_VIEWHOLD)) {
        if (dst.rtv) gpuBatchViews.push_back(dst.rtv);
        if (src && src->srv) gpuBatchViews.push_back(src->srv);
        if (mask && mask->srv) gpuBatchViews.push_back(mask->srv);
    }
}

static GpuTex GpuCloneToRT(const GpuTex& src) {
    DXGI_FORMAT dstFmt = (src.fmt == DXGI_FORMAT_R8_UNORM) ? DXGI_FORMAT_R8_UNORM : DXGI_FORMAT_B8G8R8A8_UNORM;
    GpuTex dst = GpuAllocRT(src.w, src.h, dstFmt);
    if (!dst.Valid()) return {};
    GpuFlushIfReading(src.tex.Get());
    if (src.fmt == dstFmt) {
        gpuCtx->CopyResource(dst.tex.Get(), src.tex.Get());
    } else {
        GpuQuadInst qi{ {0, 0, float(dst.w), float(dst.h)}, {0, 0, 1, 1}, {0, 0, 1, 1}, {0, 0, 0, 0} };
        GpuEmitQuad(dst, &src, nullptr, nullptr, GPU_OP_COPY, qi);
    }
    return dst;
}

static bool GpuEnsureWritable(GpuTex& t, int w, int h, int format, bool preserveContents = true) {
    DXGI_FORMAT want = format ? DXGI_FORMAT_R8_UNORM : DXGI_FORMAT_B8G8R8A8_UNORM;
    if (t.Valid() && !t.shared && t.rtv && t.w == w && t.h == h && t.fmt == want) return true;
    if (t.Valid() && preserveContents && t.w == w && t.h == h) {
        GpuTex fresh = GpuCloneToRT(t);
        if (!fresh.Valid()) return false;
        GpuRecycleTex(t);
        t = std::move(fresh);
        return true;
    }
    GpuRecycleTex(t);
    t = GpuAllocRT(w, h, want);
    return t.Valid();
}

// Create a GPU copy of a sprite base with its 4x face patch overlaid on GPU!
static GpuTex GpuMakePatchedSprite(const GpuTex& base, const void* patchData, UINT patchPitch, DXGI_FORMAT patchFmt, Box box4x) {
    GpuTex dst = GpuCloneToRT(base);
    if (!dst.Valid()) return {};
    int pw = box4x.w, ph = box4x.h;
    int x0 = std::max(0, box4x.x), y0 = std::max(0, box4x.y);
    int x1 = std::min(dst.w, box4x.x + pw), y1 = std::min(dst.h, box4x.y + ph);
    if (x1 <= x0 || y1 <= y0) return dst;
    GpuFlushIfReading(dst.tex.Get());
    if (patchFmt == dst.fmt) {
        D3D11_BOX db{ UINT(x0), UINT(y0), 0, UINT(x1), UINT(y1), 1 };
        const uint8_t* ptr = (const uint8_t*)patchData + size_t(y0 - box4x.y) * patchPitch + size_t(x0 - box4x.x) * GpuFormatBpp(patchFmt);
        gpuCtx->UpdateSubresource(dst.tex.Get(), 0, &db, ptr, patchPitch, 0);
    } else {
        GpuTex pt = GpuCreateImmutable(pw, ph, patchFmt, patchData, patchPitch);
        if (pt.Valid()) {
            GpuQuadInst qi{
                { float(x0), float(y0), float(x1), float(y1) },
                { float(x0 - box4x.x) / pw, float(y0 - box4x.y) / ph, float(x1 - box4x.x) / pw, float(y1 - box4x.y) / ph },
                { 0, 0, 1, 1 }, { 0, 0, 0, 0 }
            };
            GpuEmitQuad(dst, &pt, nullptr, nullptr, GPU_OP_COPY, qi);
            GpuFlush();
        }
    }
    return dst;
}

// Select an upload ring slot and copy ONLY the exact dirty sub-box via UpdateSubresource (zero 1.92MB WRITE_DISCARD renames, zero forced flush!)
static GpuTex* GpuUpload1xSubbox(Bitmap* b, Box box) {
    if (box.w <= 0 || box.h <= 0) return nullptr;
    bool isSmall = (box.w <= 256 && box.h <= 256);
    DXGI_FORMAT fmt = b->format ? DXGI_FORMAT_R8_UNORM : DXGI_FORMAT_B8G8R8A8_UNORM;
    GpuTex* slot = nullptr;
    if (isSmall) {
        if (b->format) { slot = &gpuUploadSm8[gpuUpSm8Idx]; gpuUpSm8Idx = (gpuUpSm8Idx + 1) & 7; }
        else { slot = &gpuUploadSm24[gpuUpSm24Idx]; gpuUpSm24Idx = (gpuUpSm24Idx + 1) & 7; }
        if (!GpuEnsureDefault(*slot, 256, 256, fmt)) return nullptr;
    } else {
        if (b->format) { slot = &gpuUpload8[gpuUp8Idx]; gpuUp8Idx = (gpuUp8Idx + 1) & 3; }
        else { slot = &gpuUpload24[gpuUp24Idx]; gpuUp24Idx = (gpuUp24Idx + 1) & 3; }
        // H1 evidence: a slot that grows while queued draws still read it (safe only because the batch now holds the views)
        static unsigned growLogged = 0;
        if (slot->Valid() && (slot->w < box.w || slot->h < box.h) && gpuUploadInFlight.count(slot->tex.Get()) && logFile && growLogged < 20) {
            growLogged++; fprintf(logFile, "gpu_upload_grow_inflight slot=%dx%d box=%dx%d fmt=%d held=%d\n", slot->w, slot->h, box.w, box.h, b->format, int(!Off(OFF_VIEWHOLD))); fflush(logFile);
        }
        if (!GpuEnsureDefault(*slot, std::max(800, box.w), std::max(600, box.h), fmt)) return nullptr;
    }
    if (gpuUploadInFlight.count(slot->tex.Get())) GpuFlush();
    size_t bpp = b->format ? 1 : 4;
    UINT pitch = UINT(size_t(box.w) * bpp);
    size_t need = size_t(pitch) * size_t(box.h);
    if (gpuPackBuf.size() < need) gpuPackBuf.resize(need);
    if (b->format) {
        for (int y = 0; y < box.h; y++)
            memcpy(gpuPackBuf.data() + size_t(y) * pitch, b->pixels + size_t(box.y + y) * b->pitch + box.x, size_t(box.w));
    } else {
        for (int y = 0; y < box.h; y++)
            PackBGR24toBGRA32(gpuPackBuf.data() + size_t(y) * pitch, b->pixels + size_t(box.y + y) * b->pitch + size_t(box.x) * 3, box.w);
    }
    D3D11_BOX db{ 0, 0, 0, UINT(box.w), UINT(box.h), 1 };
    gpuCtx->UpdateSubresource(slot->tex.Get(), 0, &db, gpuPackBuf.data(), pitch, 0);
    gpuUploadInFlight.insert(slot->tex.Get());
    return slot;
}

// Upload 1x sub-rect of Bitmap `b` to GPU ring texture and point-upscale 4x onto `dst`!
static void GpuUpscale1xRect(GpuTex& dst, Bitmap* b, Box box) {
    if (box.w <= 0 || box.h <= 0 || !dst.Valid()) return;
    GpuTex* up = GpuUpload1xSubbox(b, box);
    if (!up) return;
    GpuQuadInst qi{
        { float(box.x * 4), float(box.y * 4), float((box.x + box.w) * 4), float((box.y + box.h) * 4) },
        { 0.0f, 0.0f, float(box.w) / float(up->w), float(box.h) / float(up->h) },
        { 0, 0, 1, 1 },
        { 0.0f, b->format ? 2.0f : 0.0f, 0.0f, 0.0f }
    };
    GpuEmitQuad(dst, up, nullptr, nullptr, GPU_OP_COPY, qi);
}

// Sparse bit-exact 1x->4x sync on GPU: only overwrites pixels inside `runs` so unchanged 4K pixels stay untouched!
static void GpuUpscale1xRuns(GpuTex& dst, GpuTex* dstAlt, Bitmap* b, const std::vector<Box>& runs, Box bounds) {
    if (runs.empty() || bounds.w <= 0 || bounds.h <= 0 || !dst.Valid()) return;
    GpuTex* up = GpuUpload1xSubbox(b, bounds);
    if (!up) return;
    float invW = 1.0f / float(up->w), invH = 1.0f / float(up->h), flag = b->format ? 2.0f : 0.0f;
    for (const Box& r : runs) {
        GpuQuadInst qi{
            { float(r.x * 4), float(r.y * 4), float((r.x + r.w) * 4), float((r.y + r.h) * 4) },
            { float(r.x - bounds.x) * invW, float(r.y - bounds.y) * invH, float(r.x - bounds.x + r.w) * invW, float(r.y - bounds.y + r.h) * invH },
            { 0, 0, 1, 1 },
            { 0.0f, flag, 0.0f, 0.0f }
        };
        GpuEmitQuad(dst, up, nullptr, nullptr, GPU_OP_COPY, qi);
    }
    if (dstAlt && dstAlt->Valid()) {
        for (const Box& r : runs) {
            GpuQuadInst qi{
                { float(r.x * 4), float(r.y * 4), float((r.x + r.w) * 4), float((r.y + r.h) * 4) },
                { float(r.x - bounds.x) * invW, float(r.y - bounds.y) * invH, float(r.x - bounds.x + r.w) * invW, float(r.y - bounds.y + r.h) * invH },
                { 0, 0, 1, 1 },
                { 0.0f, flag, 0.0f, 0.0f }
            };
            GpuEmitQuad(*dstAlt, up, nullptr, nullptr, GPU_OP_COPY, qi);
        }
    }
}

static bool GpuBasePixels(GpuTex& out, Bitmap* b) {
    if (!GpuEnsureWritable(out, b->w * 4, b->h * 4, b->format, false)) return false;
    GpuUpscale1xRect(out, b, { 0, 0, b->w, b->h });
    return true;
}

// GPU Copy/Alpha/Mask single-pass helper (handles self-blits, palettes, dst->mask)
static void GpuBlitOp(char kind, Bitmap* a, GpuTex& src, GpuTex* srcMask, GpuTex& dst, GpuTex* dstMask, Box sx, Box dx, int alpha, bool dstFormat8) {
    if (sx.w <= 0 || sx.h <= 0 || dx.w <= 0 || dx.h <= 0 || !src.Valid() || !dst.Valid()) return;
    GpuTex* useSrc = &src;
    Box useSx = sx;
    if (src.tex.Get() == dst.tex.Get()) {
        // Overlapping self-blit: copy source rect into scratch RT first
        GpuTex& sc = (src.fmt == DXGI_FORMAT_R8_UNORM) ? gpuScratch8 : gpuScratch24;
        if (!sc.Valid() || sc.w < sx.w || sc.h < sx.h || sc.fmt != src.fmt) {
            sc.Reset();
            sc = GpuAllocRT(std::max(sx.w, 3200), std::max(sx.h, 2400), src.fmt);
        }
        GpuFlush();
        D3D11_BOX sb{ UINT(sx.x), UINT(sx.y), 0, UINT(sx.x + sx.w), UINT(sx.y + sx.h), 1 };
        gpuCtx->CopySubresourceRegion(sc.tex.Get(), 0, 0, 0, 0, src.tex.Get(), 0, &sb);
        useSrc = &sc;
        useSx = { 0, 0, sx.w, sx.h };
    }
    GpuTex* useMask = srcMask;
    Box useMx = sx;
    if (srcMask && dstMask && srcMask->tex.Get() == dstMask->tex.Get()) {
        if (!gpuScratch8.Valid() || gpuScratch8.w < sx.w || gpuScratch8.h < sx.h) {
            gpuScratch8.Reset();
            gpuScratch8 = GpuAllocRT(std::max(sx.w, 3200), std::max(sx.h, 2400), DXGI_FORMAT_R8_UNORM);
        }
        GpuFlush();
        D3D11_BOX sb{ UINT(sx.x), UINT(sx.y), 0, UINT(sx.x + sx.w), UINT(sx.y + sx.h), 1 };
        gpuCtx->CopySubresourceRegion(gpuScratch8.tex.Get(), 0, 0, 0, 0, srcMask->tex.Get(), 0, &sb);
        useMask = &gpuScratch8;
        useMx = { 0, 0, sx.w, sx.h };
    }
    bool isPal = (a && a->format != 0 && !dstFormat8 && a->palette != nullptr);
    ID3D11ShaderResourceView* palSrv = nullptr;
    if (isPal) {
        GpuFlush(); // palette texture is shared dynamic
        GpuUpdatePalette(a->palette);
        palSrv = gpuPalSrv.Get();
    }
    float flag = dstFormat8 ? 2.0f : (isPal ? 1.0f : 0.0f);
    GpuQuadInst qi{
        { float(dx.x), float(dx.y), float(dx.x + dx.w), float(dx.y + dx.h) },
        { float(useSx.x) / useSrc->w, float(useSx.y) / useSrc->h, float(useSx.x + useSx.w) / useSrc->w, float(useSx.y + useSx.h) / useSrc->h },
        { useMask ? float(useMx.x) / useMask->w : 0.0f, useMask ? float(useMx.y) / useMask->h : 0.0f,
          useMask ? float(useMx.x + useMx.w) / useMask->w : 1.0f, useMask ? float(useMx.y + useMx.h) / useMask->h : 1.0f },
        { float(alpha), flag, 0.0f, 0.0f }
    };
    GpuOpKind opk = (kind == 'C') ? GPU_OP_COPY : (kind == 'A' ? GPU_OP_ALPHA : (useMask ? GPU_OP_MASK : (alpha > 0 ? GPU_OP_ALPHA : GPU_OP_COPY)));
    GpuEmitQuad(dst, useSrc, useMask, palSrv, opk, qi);
    if (kind == 'M' && useMask && dstMask && dstMask->Valid()) {
        GpuEmitQuad(*dstMask, nullptr, useMask, nullptr, GPU_OP_MASK_DST, qi);
    }
    if (isPal || useSrc == &gpuScratch24 || useSrc == &gpuScratch8 || useMask == &gpuScratch8) GpuFlush();
}

static void GpuSwapOp(GpuTex& a, Box ax, GpuTex& b, Box bx) {
    if (ax.w <= 0 || ax.h <= 0 || !a.Valid() || !b.Valid()) return;
    GpuFlush();
    GpuTex& sc = (a.fmt == DXGI_FORMAT_R8_UNORM) ? gpuScratch8 : gpuScratch24;
    if (!sc.Valid() || sc.w < ax.w || sc.h < ax.h || sc.fmt != a.fmt) {
        sc.Reset();
        sc = GpuAllocRT(std::max(ax.w, 3200), std::max(ax.h, 2400), a.fmt);
    }
    D3D11_BOX sa{ UINT(ax.x), UINT(ax.y), 0, UINT(ax.x + ax.w), UINT(ax.y + ax.h), 1 };
    gpuCtx->CopySubresourceRegion(sc.tex.Get(), 0, 0, 0, 0, a.tex.Get(), 0, &sa);
    GpuQuadInst qb{ {float(ax.x), float(ax.y), float(ax.x + ax.w), float(ax.y + ax.h)},
                    {float(bx.x) / b.w, float(bx.y) / b.h, float(bx.x + bx.w) / b.w, float(bx.y + bx.h) / b.h}, {0,0,1,1}, {0, a.fmt == DXGI_FORMAT_R8_UNORM ? 2.0f : 0.0f, 0, 0} };
    GpuEmitQuad(a, &b, nullptr, nullptr, GPU_OP_COPY, qb);
    GpuFlush();
    GpuQuadInst qa{ {float(bx.x), float(bx.y), float(bx.x + bx.w), float(bx.y + bx.h)},
                    {0, 0, float(ax.w) / sc.w, float(ax.h) / sc.h}, {0,0,1,1}, {0, b.fmt == DXGI_FORMAT_R8_UNORM ? 2.0f : 0.0f, 0, 0} };
    GpuEmitQuad(b, &sc, nullptr, nullptr, GPU_OP_COPY, qa);
    GpuFlush();
}

static void GpuTransformOp(Bitmap* a, GpuTex& src, GpuTex* srcMask, GpuTex& dst, GpuTex* dstMask, Box sx4, Box dx4, double angle, double scx, double scy) {
    if (fabs(scx) < 1e-6 || fabs(scy) < 1e-6 || sx4.w <= 0 || sx4.h <= 0 || !src.Valid() || !dst.Valid()) return;
    // Clip dest rect to dst texture while preserving the UNCLIPPED center (exact Majiro 0x4436db..0x443823)
    int cxSrc = sx4.x + sx4.w / 2, cySrc = sx4.y + sx4.h / 2;
    int cxDst = dx4.x + dx4.w / 2, cyDst = dx4.y + dx4.h / 2;
    int dx0 = std::max(0, dx4.x), dy0 = std::max(0, dx4.y);
    int dx1 = std::min(dst.w, dx4.x + dx4.w), dy1 = std::min(dst.h, dx4.y + dx4.h);
    if (dx1 <= dx0 || dy1 <= dy0) return;

    GpuFlush();
    GpuTex* useSrc = &src;
    if (src.tex.Get() == dst.tex.Get()) {
        GpuTex& sc = (src.fmt == DXGI_FORMAT_R8_UNORM) ? gpuScratch8 : gpuScratch24;
        if (!sc.Valid() || sc.w < src.w || sc.h < src.h || sc.fmt != src.fmt) {
            sc.Reset(); sc = GpuAllocRT(std::max(src.w, 3200), std::max(src.h, 2400), src.fmt);
        }
        gpuCtx->CopyResource(sc.tex.Get(), src.tex.Get());
        useSrc = &sc;
    }
    bool isPal = (a && a->format != 0 && a->palette != nullptr);
    if (isPal) GpuUpdatePalette(a->palette);

    double rad = -angle * 0.017453292519444445;
    double cs = cos(rad), sn = sin(rad);
    GpuTransformCB tcb{
        { float(cxSrc), float(cySrc), float(cxDst), float(cyDst) },
        { float(cs / scx), float(-sn / scx), float(sn / scy), float(cs / scy) },
        { float(std::max(0, sx4.x)), float(std::max(0, sx4.y)), float(std::min(useSrc->w, sx4.x + sx4.w)), float(std::min(useSrc->h, sx4.y + sx4.h)) },
        { srcMask ? 1.0f : 0.0f, isPal ? 1.0f : 0.0f, 0.0f, 0.0f }
    };
    D3D11_MAPPED_SUBRESOURCE ms{};
    if (SUCCEEDED(gpuCtx->Map(gpuTfCB.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) { *(GpuTransformCB*)ms.pData = tcb; gpuCtx->Unmap(gpuTfCB.Get(), 0); }

    GpuQuadInst qi{ { float(dx0), float(dy0), float(dx1), float(dy1) }, {0,0,1,1}, {0,0,1,1}, {0,0,0,0} };
    if (SUCCEEDED(gpuCtx->Map(gpuInstVB.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) { *(GpuQuadInst*)ms.pData = qi; gpuCtx->Unmap(gpuInstVB.Get(), 0); }

    auto drawPass = [&](GpuTex& target, ID3D11PixelShader* ps, ID3D11BlendState* bs) {
        ID3D11ShaderResourceView* nulls[3]{}; gpuCtx->PSSetShaderResources(0, 3, nulls);
        ID3D11RenderTargetView* rtv = target.rtv.Get();
        gpuCtx->OMSetRenderTargets(1, &rtv, nullptr);
        D3D11_VIEWPORT vp{ 0, 0, float(target.w), float(target.h), 0, 1 };
        gpuCtx->RSSetViewports(1, &vp);
        if (SUCCEEDED(gpuCtx->Map(gpuVsCB.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) {
            *(GpuVsCB*)ms.pData = { 1.0f / float(target.w), 1.0f / float(target.h), 0, 0 };
            gpuCtx->Unmap(gpuVsCB.Get(), 0);
        }
        UINT stride = sizeof(GpuQuadInst), vbOff = 0; ID3D11Buffer* vb = gpuInstVB.Get();
        gpuCtx->IASetInputLayout(gpuLayout.Get());
        gpuCtx->IASetVertexBuffers(0, 1, &vb, &stride, &vbOff);
        gpuCtx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        gpuCtx->VSSetShader(gpuVsQuad.Get(), nullptr, 0);
        ID3D11Buffer* vsCbs[] = { gpuVsCB.Get() }; gpuCtx->VSSetConstantBuffers(0, 1, vsCbs);
        gpuCtx->RSSetState(gpuRast.Get());
        gpuCtx->PSSetShader(ps, nullptr, 0);
        ID3D11Buffer* psCbs[2] = { gpuVsCB.Get(), gpuTfCB.Get() }; gpuCtx->PSSetConstantBuffers(0, 2, psCbs);
        ID3D11ShaderResourceView* srvs[3] = { useSrc->srv.Get(), srcMask ? srcMask->srv.Get() : nullptr, isPal ? gpuPalSrv.Get() : nullptr };
        gpuCtx->PSSetShaderResources(0, 3, srvs);
        gpuCtx->OMSetBlendState(bs, nullptr, 0xFFFFFFFFu);
        gpuCtx->DrawInstanced(4, 1, 0, 0);
        gpuCtx->PSSetShaderResources(0, 3, nulls);
    };
    drawPass(dst, gpuPsTransform.Get(), srcMask ? gpuBsAlpha.Get() : gpuBsOpaque.Get());
    if (dstMask && dstMask->Valid()) drawPass(*dstMask, gpuPsTransformMask.Get(), gpuBsMulMask.Get());
}

// GPU 4K text line blend (text4k.inc) — caches uploaded coverage across Majiro's 8 outline/shadow passes per line!
static uint64_t gpuTextCacheGen = 0;
static int gpuTextCacheSx = -1, gpuTextCacheSy = -1, gpuTextCacheW = -1, gpuTextCacheH = -1;
static void GpuLineBlendOp(const unsigned char* covData, int covPitch, int sx, int sy, int w, int h, int dx, int dy, uint32_t color, uint64_t lineGen,
                           GpuTex& dst, GpuTex* dstAlt, GpuTex* dstMask, GpuTex* dstMaskAlt) {
    if (w <= 0 || h <= 0) return;
    if (!GpuEnsureDefault(gpuTextUpload, std::max(w, 3200), std::max(h, 256), DXGI_FORMAT_R8_UNORM)) return;
    if (lineGen != gpuTextCacheGen || sx != gpuTextCacheSx || sy != gpuTextCacheSy || w != gpuTextCacheW || h != gpuTextCacheH) {
        if (gpuUploadInFlight.count(gpuTextUpload.tex.Get())) GpuFlush();
        D3D11_BOX db{ 0, 0, 0, UINT(w), UINT(h), 1 };
        gpuCtx->UpdateSubresource(gpuTextUpload.tex.Get(), 0, &db, covData + size_t(sy) * covPitch + sx, UINT(covPitch), 0);
        gpuTextCacheGen = lineGen; gpuTextCacheSx = sx; gpuTextCacheSy = sy; gpuTextCacheW = w; gpuTextCacheH = h;
    }
    gpuUploadInFlight.insert(gpuTextUpload.tex.Get());

    float R = float(color & 255) / 255.0f, G = float((color >> 8) & 255) / 255.0f, B = float((color >> 16) & 255) / 255.0f;
    GpuQuadInst qi{
        { float(dx), float(dy), float(dx + w), float(dy + h) },
        { 0, 0, 1, 1 },
        { 0.0f, 0.0f, float(w) / float(gpuTextUpload.w), float(h) / float(gpuTextUpload.h) },
        { R, G, B, 0.0f }
    };
    GpuEmitQuad(dst, nullptr, &gpuTextUpload, nullptr, GPU_OP_LINE, qi);
    if (dstAlt && dstAlt->Valid()) GpuEmitQuad(*dstAlt, nullptr, &gpuTextUpload, nullptr, GPU_OP_LINE, qi);
    if (dstMask && dstMask->Valid()) GpuEmitQuad(*dstMask, nullptr, &gpuTextUpload, nullptr, GPU_OP_MASK_DST, qi);
    if (dstMaskAlt && dstMaskAlt->Valid()) GpuEmitQuad(*dstMaskAlt, nullptr, &gpuTextUpload, nullptr, GPU_OP_MASK_DST, qi);
}

// GPU Canvas Child Window (HWND_BOTTOM, mouse-transparent so all input reaches game and all child controls sit on top!)
static LRESULT CALLBACK GpuCanvasProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_NCHITTEST) return HTTRANSPARENT;
    if (m == WM_ERASEBKGND) return 1;
    if (m == WM_PAINT) { ValidateRect(h, nullptr); return 0; }
    if (m == WM_PRINTCLIENT && w && gpuOn && gpuSwap && gpuSwapW > 0 && gpuSwapH > 0) {
        Microsoft::WRL::ComPtr<ID3D11Texture2D> bb, stg;
        if (SUCCEEDED(gpuSwap->GetBuffer(0, IID_PPV_ARGS(&bb)))) {
            D3D11_TEXTURE2D_DESC bd{}; bb->GetDesc(&bd);
            D3D11_TEXTURE2D_DESC td{ bd.Width, bd.Height, 1, 1, bd.Format, {1, 0}, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0 };
            if (SUCCEEDED(gpuDev->CreateTexture2D(&td, nullptr, &stg))) {
                gpuCtx->CopyResource(stg.Get(), bb.Get());
                D3D11_MAPPED_SUBRESOURCE ms{};
                if (SUCCEEDED(gpuCtx->Map(stg.Get(), 0, D3D11_MAP_READ, 0, &ms))) {
                    BITMAPINFO bi{}; bi.bmiHeader = { sizeof(BITMAPINFOHEADER), LONG(bd.Width), -LONG(bd.Height), 1, 32, BI_RGB, 0, 0, 0, 0, 0 };
                    if (ms.RowPitch == bd.Width * 4)
                        SetDIBitsToDevice((HDC)w, 0, 0, bd.Width, bd.Height, 0, 0, 0, bd.Height, ms.pData, &bi, DIB_RGB_COLORS);
                    else {
                        std::vector<uint8_t> flat(size_t(bd.Width) * bd.Height * 4);
                        for (UINT y = 0; y < bd.Height; y++)
                            memcpy(flat.data() + size_t(y) * bd.Width * 4, (const uint8_t*)ms.pData + size_t(y) * ms.RowPitch, size_t(bd.Width) * 4);
                        SetDIBitsToDevice((HDC)w, 0, 0, bd.Width, bd.Height, 0, 0, 0, bd.Height, flat.data(), &bi, DIB_RGB_COLORS);
                    }
                    gpuCtx->Unmap(stg.Get(), 0);
                }
            }
        }
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

static bool GpuSyncCanvas(HWND gw) {
    if (!gpuOn || !gw) return false;
    RECT cr{}; GetClientRect(gw, &cr);
    int w = std::max(1, int(cr.right)), h = std::max(1, int(cr.bottom));
    if (!(GetWindowLongW(gw, GWL_STYLE) & WS_CLIPCHILDREN))
        SetWindowLongW(gw, GWL_STYLE, GetWindowLongW(gw, GWL_STYLE) | WS_CLIPCHILDREN);
    if (!gpuCanvas || !IsWindow(gpuCanvas)) {
        WNDCLASSW wc{}; wc.lpfnWndProc = GpuCanvasProc; wc.hInstance = GetModuleHandleW(L"ReconquistaHD.dll"); wc.lpszClassName = L"ReconquistaHDCanvas";
        RegisterClassW(&wc);
        gpuCanvas = CreateWindowExW(WS_EX_NOPARENTNOTIFY, wc.lpszClassName, L"", WS_CHILD | WS_CLIPSIBLINGS | WS_VISIBLE, 0, 0, w, h, gw, nullptr, wc.hInstance, nullptr);
        if (!gpuCanvas) return false;
        SetWindowPos(gpuCanvas, HWND_BOTTOM, 0, 0, w, h, SWP_NOACTIVATE);
        DXGI_SWAP_CHAIN_DESC1 sd{};
        sd.Width = UINT(w); sd.Height = UINT(h); sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        sd.SampleDesc.Count = 1; sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        sd.BufferCount = 1; sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
        sd.Flags = 0;
        HRESULT hr = gpuFac->CreateSwapChainForHwnd(gpuDev.Get(), gpuCanvas, &sd, nullptr, nullptr, &gpuSwap);
        if (FAILED(hr)) { DestroyWindow(gpuCanvas); gpuCanvas = nullptr; return false; }
        gpuFac->MakeWindowAssociation(gpuCanvas, DXGI_MWA_NO_ALT_ENTER);
        Microsoft::WRL::ComPtr<ID3D11Texture2D> bb;
        if (FAILED(gpuSwap->GetBuffer(0, IID_PPV_ARGS(&bb))) || FAILED(gpuDev->CreateRenderTargetView(bb.Get(), nullptr, &gpuBackRtv))) {
            gpuSwap.Reset(); DestroyWindow(gpuCanvas); gpuCanvas = nullptr; return false;
        }
        gpuSwapW = w; gpuSwapH = h;
    } else if (w != gpuSwapW || h != gpuSwapH) {
        SetWindowPos(gpuCanvas, HWND_BOTTOM, 0, 0, w, h, SWP_NOACTIVATE);
        gpuBackRtv.Reset();
        gpuCtx->OMSetRenderTargets(0, nullptr, nullptr);
        if (SUCCEEDED(gpuSwap->ResizeBuffers(0, UINT(w), UINT(h), DXGI_FORMAT_UNKNOWN, 0))) {
            Microsoft::WRL::ComPtr<ID3D11Texture2D> bb;
            if (SUCCEEDED(gpuSwap->GetBuffer(0, IID_PPV_ARGS(&bb)))) gpuDev->CreateRenderTargetView(bb.Get(), nullptr, &gpuBackRtv);
            gpuSwapW = w; gpuSwapH = h;
        }
    }
    return gpuSwap != nullptr && gpuBackRtv != nullptr;
}

static void GpuUpdateAutoSign(int rate, int vw, int vh) {
    if (gpuAutoTex.Valid() && gpuAutoRate == rate && gpuAutoW == vw && gpuAutoH == vh) return;
    gpuAutoTex.Reset();
    int rw = std::max(1, MulDiv(SIGN_W, vw, 800)), rh = std::max(1, MulDiv(SIGN_H, vh, 600));
    static HFONT font = nullptr; static int fontPx = 0;
    int px12 = std::max(8, MulDiv(12, vh, 600));
    if (px12 != fontPx) {
        if (font) DeleteObject(font);
        font = CreateFontW(-px12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, HANGUL_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, L"맑은 고딕");
        fontPx = px12;
    }
    BITMAPINFO bi{}; bi.bmiHeader = { sizeof(BITMAPINFOHEADER), rw, -rh, 1, 32, BI_RGB, 0, 0, 0, 0, 0 };
    void* bits = nullptr; HDC mdc = CreateCompatibleDC(nullptr); HBITMAP dib = CreateDIBSection(mdc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!mdc || !dib || !bits) { if (dib) DeleteObject(dib); if (mdc) DeleteDC(mdc); return; }
    auto old = SelectObject(mdc, dib); auto of = SelectObject(mdc, font);
    memset(bits, 0, size_t(rw) * rh * 4); SetBkMode(mdc, TRANSPARENT); SetTextColor(mdc, RGB(255, 255, 255));
    wchar_t label[16]; swprintf_s(label, L"자동 진행 ×%d", rate);
    RECT tr{ 0, 0, rw, rh }; DrawTextW(mdc, label, -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX); GdiFlush();
    // Build premultiplied BGRA: 80% dark box + white text coverage
    auto* px = (uint8_t*)bits;
    for (int i = 0; i < rw * rh; i++, px += 4) {
        int cov = std::max({ int(px[0]), int(px[1]), int(px[2]) });
        int a = 204 + (51 * cov) / 255; // 80% box alpha (204) + text
        px[0] = px[1] = px[2] = uint8_t(cov); px[3] = uint8_t(a);
    }
    gpuAutoTex = GpuCreateImmutable(rw, rh, DXGI_FORMAT_B8G8R8A8_UNORM, bits, UINT(rw * 4));
    gpuAutoRate = rate; gpuAutoW = vw; gpuAutoH = vh;
    SelectObject(mdc, of); SelectObject(mdc, old); DeleteObject(dib); DeleteDC(mdc);
}

// 12-10 (네이티브): the 1x picture of a 4x page (PS 14: one texel per 4x4 block, alpha 1 where it is all picture) into
// gpuNativeBlocks, which PsPresentNative reads in t3. Sets its own state; the callers set all of theirs after it.
static GpuTex gpuNativeBlocks;
static bool GpuNativeBlocks(const GpuTex& srcTex) {
    if (!gpuNative || !srcTex.Valid() || srcTex.fmt == DXGI_FORMAT_R8_UNORM || (srcTex.w & 3) || (srcTex.h & 3)) return false;
    int bw = srcTex.w / 4, bh = srcTex.h / 4;
    if (!gpuNativeBlocks.Valid() || gpuNativeBlocks.w != bw || gpuNativeBlocks.h != bh) {
        gpuNativeBlocks.Reset();
        gpuNativeBlocks = GpuAllocRT(bw, bh, DXGI_FORMAT_B8G8R8A8_UNORM);
        if (!gpuNativeBlocks.Valid()) return false;
    }
    ID3D11ShaderResourceView* nulls[4]{}; gpuCtx->PSSetShaderResources(0, 4, nulls);
    ID3D11RenderTargetView* rtv = gpuNativeBlocks.rtv.Get();
    gpuCtx->OMSetRenderTargets(1, &rtv, nullptr);
    D3D11_VIEWPORT vp{ 0, 0, float(bw), float(bh), 0, 1 };
    gpuCtx->RSSetViewports(1, &vp);
    D3D11_MAPPED_SUBRESOURCE ms{};
    if (FAILED(gpuCtx->Map(gpuVsCB.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) return false;
    *(GpuVsCB*)ms.pData = { 1.0f / float(bw), 1.0f / float(bh), 0, 0 };
    gpuCtx->Unmap(gpuVsCB.Get(), 0);
    if (FAILED(gpuCtx->Map(gpuInstVB.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) return false;
    *(GpuQuadInst*)ms.pData = GpuQuadInst{ { 0, 0, float(bw), float(bh) }, {0,0,1,1}, {0,0,1,1}, {0,0,0,0} };
    gpuCtx->Unmap(gpuInstVB.Get(), 0);
    UINT stride = sizeof(GpuQuadInst), vbOff = 0; ID3D11Buffer* vb = gpuInstVB.Get();
    gpuCtx->IASetInputLayout(gpuLayout.Get());
    gpuCtx->IASetVertexBuffers(0, 1, &vb, &stride, &vbOff);
    gpuCtx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    gpuCtx->VSSetShader(gpuVsQuad.Get(), nullptr, 0);
    ID3D11Buffer* vsCbs[] = { gpuVsCB.Get() }; gpuCtx->VSSetConstantBuffers(0, 1, vsCbs);
    gpuCtx->RSSetState(gpuRast.Get());
    gpuCtx->PSSetShader(gpuPsNativeBlocks.Get(), nullptr, 0);
    ID3D11ShaderResourceView* srvs[1] = { srcTex.srv.Get() }; gpuCtx->PSSetShaderResources(0, 1, srvs);
    gpuCtx->OMSetBlendState(gpuBsOpaque.Get(), nullptr, 0xFFFFFFFFu);
    gpuCtx->DrawInstanced(4, 1, 0, 0);
    gpuCtx->PSSetShaderResources(0, 1, nulls);
    return true;
}

#include "native_filter.inc"

// native (12-10): 네이티브 — the picture scaled from its 1x pixels linearly (PsPresentNative) instead of the 4x page's
// Fant; only while the window is at least the 1x size (smaller, both are the same Fant).
// 1.4 cunny: with the upscaler there (native_filter.inc), 네이티브 is its merged 4x page, shown with PS 7 as 4K is;
// without it (or RECON_OFF=cunny) linear as above.
static bool GpuPresentFrame(HWND hwnd, int x, int y, int w, int h, int sx, int sy, int sw, int sh, const GpuTex& srcTex, bool native = false) {
    if (!gpuOn || !srcTex.Valid() || !GpuSyncCanvas(hwnd)) return false;
    GpuFlush();
    LONGLONG t0 = Now();
    bool wantNative = native && w >= sw && h >= sh;
    const GpuTex* merged = wantNative ? NfMerged(srcTex) : nullptr;
    const GpuTex& shown = merged ? *merged : srcTex;
    bool useNative = wantNative && !merged && GpuNativeBlocks(srcTex);
    ID3D11ShaderResourceView* nulls[4]{}; gpuCtx->PSSetShaderResources(0, 4, nulls);
    ID3D11RenderTargetView* rtv = gpuBackRtv.Get();
    gpuCtx->OMSetRenderTargets(1, &rtv, nullptr);
    const float black[4] = { 0, 0, 0, 1 };
    gpuCtx->ClearRenderTargetView(rtv, black);
    D3D11_VIEWPORT vp{ 0, 0, float(gpuSwapW), float(gpuSwapH), 0, 1 };
    gpuCtx->RSSetViewports(1, &vp);

    D3D11_MAPPED_SUBRESOURCE ms{};
    if (SUCCEEDED(gpuCtx->Map(gpuVsCB.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) {
        *(GpuVsCB*)ms.pData = { 1.0f / float(gpuSwapW), 1.0f / float(gpuSwapH), 0, 0 };
        gpuCtx->Unmap(gpuVsCB.Get(), 0);
    }
    if (SUCCEEDED(gpuCtx->Map(gpuPrCB.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) {
        *(GpuPresentCB*)ms.pData = {
            { float(sx * 4), float(sy * 4), float(sw * 4), float(sh * 4) },
            { float(x), float(y), float(w), float(h) },
            { float(shown.w), float(shown.h), 1.0f / float(shown.w), 1.0f / float(shown.h) }
        };
        gpuCtx->Unmap(gpuPrCB.Get(), 0);
    }
    GpuQuadInst qi{ { float(x), float(y), float(x + w), float(y + h) }, {0,0,1,1}, {0,0,1,1}, {0,0,0,0} };
    if (SUCCEEDED(gpuCtx->Map(gpuInstVB.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) {
        *(GpuQuadInst*)ms.pData = qi;
        gpuCtx->Unmap(gpuInstVB.Get(), 0);
    }

    UINT stride = sizeof(GpuQuadInst), vbOff = 0; ID3D11Buffer* vb = gpuInstVB.Get();
    gpuCtx->IASetInputLayout(gpuLayout.Get());
    gpuCtx->IASetVertexBuffers(0, 1, &vb, &stride, &vbOff);
    gpuCtx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    gpuCtx->VSSetShader(gpuVsQuad.Get(), nullptr, 0);
    ID3D11Buffer* vsCbs[] = { gpuVsCB.Get() }; gpuCtx->VSSetConstantBuffers(0, 1, vsCbs);
    gpuCtx->RSSetState(gpuRast.Get());
    gpuCtx->PSSetShader(useNative ? gpuPsPresentNative.Get() : gpuPsPresent.Get(), nullptr, 0);
    ID3D11Buffer* psCbs[3] = { gpuVsCB.Get(), gpuTfCB.Get(), gpuPrCB.Get() }; gpuCtx->PSSetConstantBuffers(0, 3, psCbs);
    ID3D11SamplerState* samps[2] = { gpuSampPoint.Get(), gpuSampLinear.Get() }; gpuCtx->PSSetSamplers(0, 2, samps);
    ID3D11ShaderResourceView* srvs[4] = { shown.srv.Get(), nullptr, nullptr, useNative ? gpuNativeBlocks.srv.Get() : nullptr };
    gpuCtx->PSSetShaderResources(0, 4, srvs);
    gpuCtx->OMSetBlendState(gpuBsOpaque.Get(), nullptr, 0xFFFFFFFFu);
    gpuCtx->DrawInstanced(4, 1, 0, 0);

    // Optional 「자동 진행 ×N」 overlay directly on GPU
    if (AutoOn()) {
        auto v = Viewport(hwnd);
        GpuUpdateAutoSign(autoRate, v.w, v.h);
        if (gpuAutoTex.Valid()) {
            float sx0 = float(v.x + MulDiv(SIGN_X, v.w, 800)), sy0 = float(v.y + MulDiv(SIGN_Y, v.h, 600));
            float sx1 = float(v.x + MulDiv(SIGN_X + SIGN_W, v.w, 800)), sy1 = float(v.y + MulDiv(SIGN_Y + SIGN_H, v.h, 600));
            GpuQuadInst aq{ { sx0, sy0, sx1, sy1 }, {0,0,1,1}, {0,0,1,1}, {0,0,0,0} };
            if (SUCCEEDED(gpuCtx->Map(gpuInstVB.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) { *(GpuQuadInst*)ms.pData = aq; gpuCtx->Unmap(gpuInstVB.Get(), 0); }
            gpuCtx->PSSetShader(gpuPsOverlay.Get(), nullptr, 0);
            ID3D11ShaderResourceView* asrv[1] = { gpuAutoTex.srv.Get() }; gpuCtx->PSSetShaderResources(0, 1, asrv);
            gpuCtx->OMSetBlendState(gpuBsPremul.Get(), nullptr, 0xFFFFFFFFu);
            gpuCtx->DrawInstanced(4, 1, 0, 0);
        }
    }
    gpuCtx->PSSetShaderResources(0, 4, nulls);
    HRESULT hr = gpuSwap->Present(0, 0);
    // Test only (RECON_TEST_GPU_LOSS=n): after n good presents act as if the device was lost, to exercise the fallback.
    static const long testLossAt = [] { wchar_t v[16]{}; return GetEnvironmentVariableW(L"RECON_TEST_GPU_LOSS", v, 16) ? _wtol(v) : 0L; }();
    static long presentsOk = 0;
    if (testLossAt > 0 && SUCCEEDED(hr) && ++presentsOk >= testLossAt) hr = DXGI_ERROR_DEVICE_REMOVED;
    if (perf && logFile) { fprintf(logFile, "perf_scale full=0 dirty=0,0,%d,%d ms=%.3f revision=0 gpu=1\n", w, h, Ms(t0)); }
    static const bool nfTraceLog = GetEnvironmentVariableW(L"RECON_NF_TRACE", nullptr, 0) > 0;   // 1.4 cunny tests (T5)
    if (nfTraceLog && wantNative && logFile) fprintf(logFile, "native_present seq=%llu cunny=%d ms=%.3f\n", nfSeq, int(merged != nullptr), Ms(t0));
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
        gpuOn = false;
        gpuLostPending = true;
        HRESULT why = gpuDev ? gpuDev->GetDeviceRemovedReason() : E_FAIL;
        if (logFile) { fprintf(logFile, "gpu_lost hr=%08lx reason=%08lx test=%d\n", (unsigned long)hr, (unsigned long)why, int(testLossAt > 0)); fflush(logFile); }
        return false;
    }
    return true;
}

// Review fix (H2): drop what was queued for the lost device and take the canvas child away, so that the GDI picture the
// Present hook draws on the game window is visible again (the parent has WS_CLIPCHILDREN). The device and the context stay
// alive: decode workers may still be calling into gpuDev, and calls on a removed device only fail.
static void GpuDropAfterLoss() {
    gpuBatch.clear(); gpuDirtyRts.clear(); gpuUploadInFlight.clear(); gpuBatchHold.clear(); gpuBatchViews.clear();
    if (gpuCtx) { ID3D11RenderTargetView* none = nullptr; gpuCtx->OMSetRenderTargets(1, &none, nullptr); }
    gpuBackRtv.Reset();
    gpuSwap.Reset();
    gpuNativeBlocks.Reset();
    NfRelease();   // 1.4 cunny: its textures go too; GDI from here (gpuOn stays off)
    if (gpuCanvas) { if (IsWindow(gpuCanvas)) DestroyWindow(gpuCanvas); gpuCanvas = nullptr; }
}

// Fast GPU downscale + BGRA readback for flow.inc CaptureScene() (~0.4 ms instead of 70 ms GDI StretchDIBits)
// native (12-10, tests): the picture as 네이티브 presents it (GpuPresentFrame), when dst is at least the 1x size.
// 1.4 cunny: that is the upscaler's merged page when it is there; linearOnly (probe) gives linear 네이티브 regardless.
static bool GpuReadbackScaledBGRA(const GpuTex& srcTex, int dstW, int dstH, std::vector<uint8_t>& outBGRA, bool native = false, bool linearOnly = false) {
    if (!gpuOn || !srcTex.Valid() || dstW <= 0 || dstH <= 0) return false;
    GpuFlush();
    bool wantNative = native && dstW >= srcTex.w / 4 && dstH >= srcTex.h / 4;
    const GpuTex* merged = wantNative && !linearOnly ? NfMerged(srcTex) : nullptr;
    const GpuTex& shown = merged ? *merged : srcTex;
    bool useNative = wantNative && !merged && GpuNativeBlocks(srcTex);
    GpuTex rt = GpuAllocRT(dstW, dstH, DXGI_FORMAT_B8G8R8A8_UNORM);
    if (!rt.Valid()) return false;
    ID3D11ShaderResourceView* nulls[4]{}; gpuCtx->PSSetShaderResources(0, 4, nulls);
    ID3D11RenderTargetView* rtv = rt.rtv.Get();
    gpuCtx->OMSetRenderTargets(1, &rtv, nullptr);
    D3D11_VIEWPORT vp{ 0, 0, float(dstW), float(dstH), 0, 1 };
    gpuCtx->RSSetViewports(1, &vp);
    D3D11_MAPPED_SUBRESOURCE ms{};
    if (SUCCEEDED(gpuCtx->Map(gpuVsCB.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) {
        *(GpuVsCB*)ms.pData = { 1.0f / float(dstW), 1.0f / float(dstH), 0, 0 };
        gpuCtx->Unmap(gpuVsCB.Get(), 0);
    }
    if (SUCCEEDED(gpuCtx->Map(gpuPrCB.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) {
        *(GpuPresentCB*)ms.pData = {
            { 0, 0, float(shown.w), float(shown.h) },
            { 0, 0, float(dstW), float(dstH) },
            { float(shown.w), float(shown.h), 1.0f / float(shown.w), 1.0f / float(shown.h) }
        };
        gpuCtx->Unmap(gpuPrCB.Get(), 0);
    }
    GpuQuadInst qi{ { 0, 0, float(dstW), float(dstH) }, {0,0,1,1}, {0,0,1,1}, {0,0,0,0} };
    if (SUCCEEDED(gpuCtx->Map(gpuInstVB.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) {
        *(GpuQuadInst*)ms.pData = qi; gpuCtx->Unmap(gpuInstVB.Get(), 0);
    }
    UINT stride = sizeof(GpuQuadInst), vbOff = 0; ID3D11Buffer* vb = gpuInstVB.Get();
    gpuCtx->IASetInputLayout(gpuLayout.Get());
    gpuCtx->IASetVertexBuffers(0, 1, &vb, &stride, &vbOff);
    gpuCtx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    gpuCtx->VSSetShader(gpuVsQuad.Get(), nullptr, 0);
    ID3D11Buffer* vsCbs[] = { gpuVsCB.Get() }; gpuCtx->VSSetConstantBuffers(0, 1, vsCbs);
    gpuCtx->RSSetState(gpuRast.Get());
    gpuCtx->PSSetShader(useNative ? gpuPsPresentNative.Get() : gpuPsPresent.Get(), nullptr, 0);
    ID3D11Buffer* psCbs[3] = { gpuVsCB.Get(), gpuTfCB.Get(), gpuPrCB.Get() }; gpuCtx->PSSetConstantBuffers(0, 3, psCbs);
    ID3D11SamplerState* samps[2] = { gpuSampPoint.Get(), gpuSampLinear.Get() }; gpuCtx->PSSetSamplers(0, 2, samps);
    ID3D11ShaderResourceView* srvs[4] = { shown.srv.Get(), nullptr, nullptr, useNative ? gpuNativeBlocks.srv.Get() : nullptr };
    gpuCtx->PSSetShaderResources(0, 4, srvs);
    gpuCtx->OMSetBlendState(gpuBsOpaque.Get(), nullptr, 0xFFFFFFFFu);
    gpuCtx->DrawInstanced(4, 1, 0, 0);
    gpuCtx->PSSetShaderResources(0, 4, nulls);

    D3D11_TEXTURE2D_DESC td{ UINT(dstW), UINT(dstH), 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0 };
    Microsoft::WRL::ComPtr<ID3D11Texture2D> stg;
    if (FAILED(gpuDev->CreateTexture2D(&td, nullptr, &stg))) { GpuRecycleTex(rt); return false; }
    gpuCtx->CopyResource(stg.Get(), rt.tex.Get());
    bool ok = false;
    if (SUCCEEDED(gpuCtx->Map(stg.Get(), 0, D3D11_MAP_READ, 0, &ms))) {
        outBGRA.resize(size_t(dstW) * size_t(dstH) * 4);
        for (int y = 0; y < dstH; y++)
            memcpy(outBGRA.data() + size_t(y) * size_t(dstW) * 4, (const uint8_t*)ms.pData + size_t(y) * ms.RowPitch, size_t(dstW) * 4);
        gpuCtx->Unmap(stg.Get(), 0);
        ok = true;
    }
    GpuRecycleTex(rt);
    return ok;
}

// Probe/QA readback: copies a GPU shadow texture into CPU BGR24 / R8 buffer on demand (never used during normal play)
static bool GpuReadback(const GpuTex& src, std::vector<unsigned char>& out, int dstPitch) {
    if (!gpuOn || !src.Valid()) return false;
    GpuFlush();
    GpuTex tmp;
    const GpuTex* readFrom = &src;
    if (src.fmt == DXGI_FORMAT_R8G8B8A8_UNORM) {
        tmp = GpuCloneToRT(src);
        GpuFlush();
        readFrom = &tmp;
    }
    D3D11_TEXTURE2D_DESC td{ UINT(readFrom->w), UINT(readFrom->h), 1, 1, readFrom->fmt, {1, 0}, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0 };
    Microsoft::WRL::ComPtr<ID3D11Texture2D> stg;
    if (FAILED(gpuDev->CreateTexture2D(&td, nullptr, &stg))) return false;
    gpuCtx->CopyResource(stg.Get(), readFrom->tex.Get());
    D3D11_MAPPED_SUBRESOURCE ms{};
    if (FAILED(gpuCtx->Map(stg.Get(), 0, D3D11_MAP_READ, 0, &ms))) return false;
    out.resize(size_t(dstPitch) * readFrom->h);
    if (readFrom->fmt == DXGI_FORMAT_R8_UNORM) {
        for (int y = 0; y < readFrom->h; y++)
            memcpy(out.data() + size_t(y) * dstPitch, (const uint8_t*)ms.pData + size_t(y) * ms.RowPitch, size_t(readFrom->w));
    } else {
        for (int y = 0; y < readFrom->h; y++)
            UnpackBGRA32toBGR24(out.data() + size_t(y) * dstPitch, (const uint8_t*)ms.pData + size_t(y) * ms.RowPitch, readFrom->w);
    }
    gpuCtx->Unmap(stg.Get(), 0);
    return true;
}

// Probe (12-10): a BGRA page as it is, its alpha (the picture/text flag of the 네이티브 Present) included.
static bool GpuReadbackBGRA(const GpuTex& src, std::vector<uint8_t>& out) {
    if (!gpuOn || !src.Valid() || src.fmt != DXGI_FORMAT_B8G8R8A8_UNORM) return false;
    GpuFlush();
    D3D11_TEXTURE2D_DESC td{ UINT(src.w), UINT(src.h), 1, 1, src.fmt, {1, 0}, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0 };
    Microsoft::WRL::ComPtr<ID3D11Texture2D> stg;
    if (FAILED(gpuDev->CreateTexture2D(&td, nullptr, &stg))) return false;
    gpuCtx->CopyResource(stg.Get(), src.tex.Get());
    D3D11_MAPPED_SUBRESOURCE ms{};
    if (FAILED(gpuCtx->Map(stg.Get(), 0, D3D11_MAP_READ, 0, &ms))) return false;
    out.resize(size_t(src.w) * size_t(src.h) * 4);
    for (int y = 0; y < src.h; y++)
        memcpy(out.data() + size_t(y) * size_t(src.w) * 4, (const uint8_t*)ms.pData + size_t(y) * ms.RowPitch, size_t(src.w) * 4);
    gpuCtx->Unmap(stg.Get(), 0);
    return true;
}

// GPU VRAM Art Cache (replaces 256 MB 32-bit CPU decodedArt cache when gpuOn)
struct GpuDecoded { int w = 0, h = 0, format = 0; GpuTex tex; uint64_t used = 0; bool ahead = false; };
static std::unordered_map<uint32_t, GpuDecoded> gpuArtCache;
static size_t gpuArtBytes = 0;
static uint64_t gpuArtTick = 0;

static const GpuDecoded* GpuCachedArt(uint32_t key, int w, int h, int format) {
    auto it = gpuArtCache.find(key);
    if (it == gpuArtCache.end() || it->second.w != w || it->second.h != h || it->second.format != format) return nullptr;
    if (it->second.ahead) { it->second.ahead = false; pfHits++; pfAhead--; }
    it->second.used = ++gpuArtTick;
    return &it->second;
}

static bool GpuCacheRoom(uint32_t key, size_t n) {
    if (n > gpuCacheLimit / 4) return false;
    if (auto old = gpuArtCache.find(key); old != gpuArtCache.end()) {
        gpuArtBytes -= old->second.tex.bytes; pfUnused += old->second.ahead; pfAhead -= old->second.ahead;
        gpuArtCache.erase(old);
    }
    while (gpuArtBytes + n > gpuCacheLimit && !gpuArtCache.empty()) {
        auto lru = std::min_element(gpuArtCache.begin(), gpuArtCache.end(), [](const auto& a, const auto& c) { return a.second.used < c.second.used; });
        gpuArtBytes -= lru->second.tex.bytes; pfUnused += lru->second.ahead; pfAhead -= lru->second.ahead;
        gpuArtCache.erase(lru);
    }
    return true;
}

static void GpuKeepArt(uint32_t key, int w, int h, int format, GpuTex tex, bool ahead = false) {
    if (!tex.Valid() || !GpuCacheRoom(key, tex.bytes)) return;
    tex.shared = true;
    size_t n = tex.bytes;
    GpuDecoded e{ w, h, format, std::move(tex), ++gpuArtTick, ahead };
    gpuArtCache.emplace(key, std::move(e));
    gpuArtBytes += n;
    if (ahead) pfAhead++;
}
