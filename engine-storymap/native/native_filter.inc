// ------------------------------------------------------------------------------------------------ 1.4 (cunny): 네이티브 = CuNNy NVL
// 설계_엔진현대화_1.4.md 16절. 네이티브 shows the 1x pictures through the CuNNy NVL upscaler (funnyplanter/CuNNy 906031bb,
// GPL version 3 or later) instead of the linear PS 15. The effect is not in this DLL: <game>\native-filter\cunny-nvl.dat,
// built from the unmodified sources in vendor\cunny by vendor\cunny\build_filter.py, holds the compute shaders of
// 8x32 NVL (800x600 -> 1600x1200) and 4x16 NVL (-> 3200x2400). nf::Filter and nf::Pass are the Filter and Pass of
// 「어둠과 모자와 책의 여행자」's illustration.inl, on gpuDev / gpuCtx.
// The page already has the 4x text in it (its alpha: 1 picture, 0 text), so (native_filter.hlsl): PS 16 makes the 800x600
// picture without the text (K), three fills fill the blocks text covers (A), CuNNy makes A 4x (U), and PS 18 puts U under
// the text (M), which Present shows with PS 7 as it shows 4K. PS 17 compares K with the A of the last run inside an
// occlusion predicate; when no block says anything new (a line being typed), predication skips the fills and CuNNy, and
// the last A and U are used again (a block under text keeps what it was before the text came).
// Anything that fails (feature level under 11_0, no or a bad file, a texture, a lost device) leaves linear 네이티브, and one
// native_filter line in the log says why. RECON_OFF=cunny: none of this runs (linear 네이티브 as before 1.4).
// RECON_NF_TRACE=1 (tests): GPU time of each run from timestamps, read back a few frames later (native_filter frame ...).
#include <array>
#include <memory>
#include "native_filter_shaders.inc"

namespace nf {
using Microsoft::WRL::ComPtr;
static constexpr UINT MAX_PASSES = 12, MAX_LANES = 8, RING = 8;
static size_t bytes = 0;   // VRAM of the textures below (not in gpuCacheLimit: it is half the budget, the rest is left)

struct Plane {
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11ShaderResourceView> read;
    ComPtr<ID3D11UnorderedAccessView> write;
    ComPtr<ID3D11RenderTargetView> target;
    bool create(UINT w, UINT h, DXGI_FORMAT fmt, UINT bind) {
        D3D11_TEXTURE2D_DESC desc{ w, h, 1, 1, fmt, {1, 0}, D3D11_USAGE_DEFAULT, bind, 0, 0 };
        if (FAILED(gpuDev->CreateTexture2D(&desc, nullptr, &texture))) return false;
        if ((bind & D3D11_BIND_SHADER_RESOURCE) && FAILED(gpuDev->CreateShaderResourceView(texture.Get(), nullptr, &read))) return false;
        if ((bind & D3D11_BIND_UNORDERED_ACCESS) && FAILED(gpuDev->CreateUnorderedAccessView(texture.Get(), nullptr, &write))) return false;
        if ((bind & D3D11_BIND_RENDER_TARGET) && FAILED(gpuDev->CreateRenderTargetView(texture.Get(), nullptr, &target))) return false;
        bytes += size_t(w) * size_t(h) * (fmt == DXGI_FORMAT_R8_UNORM ? 1 : 4);
        return true;
    }
};

// illustration.inl Filter: one 2x effect read from the file (pass count, lanes, then per pass its length and DXBC)
struct Filter {
    UINT count = 0, lanes = 0;
    std::array<ComPtr<ID3D11ComputeShader>, MAX_PASSES> program;
    bool init(const std::vector<uint8_t>& bin, size_t& pos) {
        if (pos + 8 > bin.size()) return false;
        memcpy(&count, bin.data() + pos, 4); memcpy(&lanes, bin.data() + pos + 4, 4); pos += 8;
        if (count < 2 || count > program.size() || !lanes || lanes > MAX_LANES) return false;
        for (UINT i = 0; i < count; ++i) {
            if (pos + 4 > bin.size()) return false;
            UINT len; memcpy(&len, bin.data() + pos, 4); pos += 4;
            if (len < 32 || len > 524288 || pos + len > bin.size() || memcmp(bin.data() + pos, "DXBC", 4)) return false;
            HRESULT hr = gpuDev->CreateComputeShader(bin.data() + pos, len, nullptr, &program[i]); pos += len;
            if (FAILED(hr)) {
                if (logFile) { fprintf(logFile, "native_filter shader pass=%u hr=%08lx\n", i, (unsigned long)hr); fflush(logFile); }
                return false;
            }
        }
        return true;
    }
};

// illustration.inl Pass: the effect's textures at one input size (two banks of `lanes` RGBA8 textures written in turn,
// the 2x output), and its run: the first and the last pass read the source, every pass but the first reads the bank the
// pass before wrote, and the last writes the output; one group per 8 x 8 input pixels.
struct Pass {
    Plane out;
    Plane bank[2][MAX_LANES];
    ComPtr<ID3D11Buffer> extent;
    UINT width = 0, height = 0;
    bool init(const Filter& fx, UINT w, UINT h) {
        width = w; height = h;
        if (!out.create(2 * w, 2 * h, DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS)) return false;
        for (auto& layer : bank)
            for (UINT n = 0; n < fx.lanes; ++n)
                if (!layer[n].create(w, h, DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS)) return false;
        struct Params { UINT w, h; float x, y; } dim{ w, h, 1.f / w, 1.f / h };
        D3D11_BUFFER_DESC desc{ sizeof(dim), D3D11_USAGE_IMMUTABLE, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0 };
        D3D11_SUBRESOURCE_DATA data{ &dim, 0, 0 };
        return SUCCEEDED(gpuDev->CreateBuffer(&desc, &data, &extent));
    }
    void run(const Filter& filter, ID3D11ShaderResourceView* src) {
        ID3D11Buffer* params = extent.Get();
        gpuCtx->CSSetConstantBuffers(0, 1, &params);
        ID3D11ShaderResourceView* clearReads[MAX_LANES + 1]{};
        ID3D11UnorderedAccessView* clearWrites[MAX_LANES]{};
        for (UINT k = 0; k < filter.count; ++k) {
            bool last = k + 1 == filter.count;
            ID3D11ShaderResourceView* reads[MAX_LANES + 1]{};
            ID3D11UnorderedAccessView* writes[MAX_LANES]{};
            UINT nr = 0, nw = 0;
            if (k == 0 || last) reads[nr++] = src;
            if (k) for (UINT i = 0; i < filter.lanes; ++i) reads[nr++] = bank[(k - 1) & 1][i].read.Get();
            if (last) writes[nw++] = out.write.Get();
            else for (UINT i = 0; i < filter.lanes; ++i) writes[nw++] = bank[k & 1][i].write.Get();
            gpuCtx->CSSetShader(filter.program[k].Get(), nullptr, 0);
            gpuCtx->CSSetShaderResources(0, nr, reads);
            gpuCtx->CSSetUnorderedAccessViews(0, nw, writes, nullptr);
            gpuCtx->Dispatch((width + 7) / 8, (height + 7) / 8, 1);
            gpuCtx->CSSetShaderResources(0, nr, clearReads);
            gpuCtx->CSSetUnorderedAccessViews(0, nw, clearWrites, nullptr);
        }
        gpuCtx->CSSetShader(nullptr, nullptr, 0);
    }
};

// One frame's predicate and (trace) its timestamps: t0 before PS 16, t1 after the upscaler, t2 after PS 18.
struct Slot {
    ComPtr<ID3D11Predicate> pred;
    ComPtr<ID3D11Query> disjoint, t0, t1, t2;
    bool pending = false, predicated = false;
    uint64_t seq = 0;
    double cpuMs = 0;
};
} // namespace nf

static bool nfTried = false, nfReady = false, nfBroken = false, nfPrev = false, nfTrace = false, nfLastUsed = false;
static nf::Filter nfFilter[2];
static std::unique_ptr<nf::Pass> nfStage[2];
static nf::Plane nfK, nfA, nfB, nfCmp;
static GpuTex nfM;
static int nfW = 0, nfH = 0;                 // the 1x size the textures are made for (0: none yet)
static Microsoft::WRL::ComPtr<ID3D11PixelShader> nfPsClassify, nfPsCompare, nfPsMerge;
static Microsoft::WRL::ComPtr<ID3D11ComputeShader> nfCsFillPicture, nfCsFillAny;
static nf::Slot nfSlot[nf::RING];
static uint64_t nfSeq = 0, nfRan = 0, nfSkipped = 0;
static double nfRanMs = 0, nfSkippedMs = 0, nfRanMax = 0, nfSkippedMax = 0;

static void NfTextures(bool keepShaders) {
    nfStage[0].reset(); nfStage[1].reset();
    nfK = {}; nfA = {}; nfB = {}; nfCmp = {}; nfM.Reset();
    nfW = nfH = 0; nfPrev = false; nf::bytes = 0;
    if (keepShaders) return;
    for (auto& f : nfFilter) f = {};
    nfPsClassify.Reset(); nfPsCompare.Reset(); nfPsMerge.Reset(); nfCsFillPicture.Reset(); nfCsFillAny.Reset();
    for (auto& s : nfSlot) s = {};
}
// Review rule of 16.5-7: anything that fails leaves linear 네이티브 for the rest of the run, and the log says why once.
static void NfOff(const char* why, long long value = 0) {
    NfTextures(false);
    nfBroken = true; nfReady = false;
    if (logFile) { fprintf(logFile, "native_filter off reason=%s value=%lld (linear native)\n", why, value); fflush(logFile); }
}
// GpuDropAfterLoss: the device is gone; Present goes the GDI way from here
static void NfRelease() { NfTextures(false); nfReady = false; nfBroken = true; }
static bool NfActive() { return nfReady && !nfBroken && gpuNative && !Off(OFF_CUNNY); }

static bool NfLoad() {
    nfTried = true;
    if (gpuDev->GetFeatureLevel() < D3D_FEATURE_LEVEL_11_0) { NfOff("feature_level", gpuDev->GetFeatureLevel()); return false; }
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(GetModuleHandleW(L"ReconquistaHD.dll"), path, MAX_PATH);
    if (wchar_t* slash = wcsrchr(path, L'\\')) *slash = 0;
    if (wcscat_s(path, L"\\native-filter\\cunny-nvl.dat")) { NfOff("path"); return false; }
    std::vector<uint8_t> bin;
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) { NfOff("missing", GetLastError()); return false; }
    LARGE_INTEGER size{};
    bool ok = GetFileSizeEx(f, &size) && size.QuadPart >= 16 && size.QuadPart <= (16 << 20);
    if (ok) {
        bin.resize(size_t(size.QuadPart));
        DWORD got = 0;
        ok = ReadFile(f, bin.data(), DWORD(bin.size()), &got, nullptr) && got == bin.size();
    }
    CloseHandle(f);
    if (!ok) { NfOff("read", size.QuadPart); return false; }
    size_t off = 8;
    if (memcmp(bin.data(), "CUNNYD11", 8) || !nfFilter[0].init(bin, off) || !nfFilter[1].init(bin, off) || off != bin.size()) {
        NfOff("format", (long long)off); return false;
    }
    ok = SUCCEEDED(gpuDev->CreatePixelShader(g_PsCunnyClassify, sizeof(g_PsCunnyClassify), nullptr, &nfPsClassify))
      && SUCCEEDED(gpuDev->CreatePixelShader(g_PsCunnyCompare, sizeof(g_PsCunnyCompare), nullptr, &nfPsCompare))
      && SUCCEEDED(gpuDev->CreatePixelShader(g_PsCunnyMerge, sizeof(g_PsCunnyMerge), nullptr, &nfPsMerge))
      && SUCCEEDED(gpuDev->CreateComputeShader(g_CsCunnyFillPicture, sizeof(g_CsCunnyFillPicture), nullptr, &nfCsFillPicture))
      && SUCCEEDED(gpuDev->CreateComputeShader(g_CsCunnyFillAny, sizeof(g_CsCunnyFillAny), nullptr, &nfCsFillAny));
    D3D11_QUERY_DESC pd{ D3D11_QUERY_OCCLUSION_PREDICATE, 0 };
    for (auto& s : nfSlot) ok = ok && SUCCEEDED(gpuDev->CreatePredicate(&pd, &s.pred));
    if (!ok) { NfOff("shaders"); return false; }
    nfTrace = GetEnvironmentVariableW(L"RECON_NF_TRACE", nullptr, 0) > 0;
    if (nfTrace) {
        D3D11_QUERY_DESC dj{ D3D11_QUERY_TIMESTAMP_DISJOINT, 0 }, ts{ D3D11_QUERY_TIMESTAMP, 0 };
        for (auto& s : nfSlot)
            nfTrace = nfTrace && SUCCEEDED(gpuDev->CreateQuery(&dj, &s.disjoint)) && SUCCEEDED(gpuDev->CreateQuery(&ts, &s.t0))
                      && SUCCEEDED(gpuDev->CreateQuery(&ts, &s.t1)) && SUCCEEDED(gpuDev->CreateQuery(&ts, &s.t2));
    }
    using CrcFn = DWORD(WINAPI*)(DWORD, const void*, ULONG);
    static auto crc = (CrcFn)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlComputeCrc32");
    if (logFile) {
        fprintf(logFile, "native_filter ok file=native-filter\\cunny-nvl.dat bytes=%zu crc32=%08lx passes=%u+%u lanes=%u+%u trace=%d\n", bin.size(),
                crc ? (unsigned long)crc(0, bin.data(), ULONG(bin.size())) : 0ul, nfFilter[0].count, nfFilter[1].count, nfFilter[0].lanes, nfFilter[1].lanes, int(nfTrace));
        fflush(logFile);
    }
    nfReady = true;
    return true;
}

static bool NfEnsure(int bw, int bh) {
    if (nfW == bw && nfH == bh) return true;
    NfTextures(true);
    const UINT srv = D3D11_BIND_SHADER_RESOURCE, rt = D3D11_BIND_RENDER_TARGET, ua = D3D11_BIND_UNORDERED_ACCESS;
    auto first = std::make_unique<nf::Pass>(), second = std::make_unique<nf::Pass>();
    bool ok = nfK.create(bw, bh, DXGI_FORMAT_R8G8B8A8_UNORM, srv | rt) && nfA.create(bw, bh, DXGI_FORMAT_R8G8B8A8_UNORM, srv | ua)
           && nfB.create(bw, bh, DXGI_FORMAT_R8G8B8A8_UNORM, srv | ua) && nfCmp.create(bw, bh, DXGI_FORMAT_R8_UNORM, rt)
           && first->init(nfFilter[0], UINT(bw), UINT(bh)) && second->init(nfFilter[1], UINT(2 * bw), UINT(2 * bh));
    if (ok) {
        D3D11_TEXTURE2D_DESC td{ UINT(4 * bw), UINT(4 * bh), 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, srv | rt, 0, 0 };
        ok = SUCCEEDED(gpuDev->CreateTexture2D(&td, nullptr, &nfM.tex)) && SUCCEEDED(gpuDev->CreateShaderResourceView(nfM.tex.Get(), nullptr, &nfM.srv))
          && SUCCEEDED(gpuDev->CreateRenderTargetView(nfM.tex.Get(), nullptr, &nfM.rtv));
        nfM.w = 4 * bw; nfM.h = 4 * bh; nfM.fmt = DXGI_FORMAT_B8G8R8A8_UNORM; nfM.shared = true; nfM.bytes = size_t(16) * bw * bh * 4;
        nf::bytes += nfM.bytes;
    }
    if (!ok) { NfOff("alloc", (long long)nf::bytes); return false; }
    nfStage[0] = std::move(first); nfStage[1] = std::move(second);
    nfW = bw; nfH = bh;
    if (logFile) { fprintf(logFile, "native_filter ready size=%dx%d vram_mb=%.1f\n", bw, bh, double(nf::bytes) / 1048576.0); fflush(logFile); }
    return true;
}

// A full-target quad with VsQuad (as GpuNativeBlocks draws); t0..t6 as given, the opaque blend.
static bool NfDraw(ID3D11RenderTargetView* rtv, int w, int h, ID3D11PixelShader* ps, ID3D11ShaderResourceView* const (&srvs)[7]) {
    ID3D11ShaderResourceView* nulls[7]{};
    gpuCtx->PSSetShaderResources(0, 7, nulls);
    gpuCtx->OMSetRenderTargets(1, &rtv, nullptr);
    D3D11_VIEWPORT vp{ 0, 0, float(w), float(h), 0, 1 };
    gpuCtx->RSSetViewports(1, &vp);
    D3D11_MAPPED_SUBRESOURCE ms{};
    if (FAILED(gpuCtx->Map(gpuVsCB.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) return false;
    *(GpuVsCB*)ms.pData = { 1.0f / float(w), 1.0f / float(h), 0, 0 };
    gpuCtx->Unmap(gpuVsCB.Get(), 0);
    if (FAILED(gpuCtx->Map(gpuInstVB.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) return false;
    *(GpuQuadInst*)ms.pData = GpuQuadInst{ { 0, 0, float(w), float(h) }, {0,0,1,1}, {0,0,1,1}, {0,0,0,0} };
    gpuCtx->Unmap(gpuInstVB.Get(), 0);
    UINT stride = sizeof(GpuQuadInst), vbOff = 0; ID3D11Buffer* vb = gpuInstVB.Get();
    gpuCtx->IASetInputLayout(gpuLayout.Get());
    gpuCtx->IASetVertexBuffers(0, 1, &vb, &stride, &vbOff);
    gpuCtx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    gpuCtx->VSSetShader(gpuVsQuad.Get(), nullptr, 0);
    ID3D11Buffer* vsCbs[] = { gpuVsCB.Get() }; gpuCtx->VSSetConstantBuffers(0, 1, vsCbs);
    gpuCtx->RSSetState(gpuRast.Get());
    gpuCtx->PSSetShader(ps, nullptr, 0);
    gpuCtx->PSSetShaderResources(0, 7, srvs);
    gpuCtx->OMSetBlendState(gpuBsOpaque.Get(), nullptr, 0xFFFFFFFFu);
    gpuCtx->DrawInstanced(4, 1, 0, 0);
    gpuCtx->PSSetShaderResources(0, 7, nulls);
    return true;
}

static void NfFill(ID3D11ComputeShader* cs, ID3D11ShaderResourceView* in, ID3D11UnorderedAccessView* out) {
    ID3D11ShaderResourceView* noRead = nullptr;
    ID3D11UnorderedAccessView* noWrite = nullptr;
    gpuCtx->CSSetShader(cs, nullptr, 0);
    gpuCtx->CSSetShaderResources(0, 1, &in);
    gpuCtx->CSSetUnorderedAccessViews(0, 1, &out, nullptr);
    gpuCtx->Dispatch((UINT(nfW) + 7) / 8, (UINT(nfH) + 7) / 8, 1);
    gpuCtx->CSSetShaderResources(0, 1, &noRead);
    gpuCtx->CSSetUnorderedAccessViews(0, 1, &noWrite, nullptr);
    gpuCtx->CSSetShader(nullptr, nullptr, 0);
}

// Trace: a slot's results once the GPU has them (wait: before the slot is used again).
static bool NfReadSlot(nf::Slot& s, bool wait) {
    if (!s.pending) return true;
    auto get = [&](ID3D11Asynchronous* q, void* data, UINT size) {
        for (;;) {
            HRESULT hr = gpuCtx->GetData(q, data, size, wait ? 0 : D3D11_ASYNC_GETDATA_DONOTFLUSH);
            if (hr == S_OK) return 1;
            if (hr != S_FALSE) return -1;
            if (!wait) return 0;
            SwitchToThread();
        }
    };
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj{};
    int r = get(s.disjoint.Get(), &dj, sizeof(dj));
    if (r == 0) return false;
    UINT64 a = 0, b = 0, c = 0;
    BOOL changed = TRUE;
    bool good = r > 0 && get(s.t0.Get(), &a, sizeof(a)) > 0 && get(s.t1.Get(), &b, sizeof(b)) > 0 && get(s.t2.Get(), &c, sizeof(c)) > 0
                && (!s.predicated || get(s.pred.Get(), &changed, sizeof(changed)) > 0) && !dj.Disjoint && dj.Frequency;
    s.pending = false;
    if (!good) { if (logFile) fprintf(logFile, "native_filter frame seq=%llu unread\n", s.seq); return true; }
    double chain = double(b - a) * 1000.0 / double(dj.Frequency), merge = double(c - b) * 1000.0 / double(dj.Frequency);
    if (changed) { nfRan++; nfRanMs += chain; nfRanMax = std::max(nfRanMax, chain); }
    else { nfSkipped++; nfSkippedMs += chain; nfSkippedMax = std::max(nfSkippedMax, chain); }
    if (logFile) {
        fprintf(logFile, "native_filter frame seq=%llu ran=%d predicated=%d chain_gpu_ms=%.3f merge_gpu_ms=%.3f cpu_ms=%.3f\n", s.seq, int(changed != FALSE),
                int(s.predicated), chain, merge, s.cpuMs);
        if ((nfRan + nfSkipped) % 120 == 0)
            fprintf(logFile, "native_filter stats ran=%llu ran_avg_ms=%.3f ran_max_ms=%.3f skipped=%llu skipped_avg_ms=%.3f skipped_max_ms=%.3f\n", nfRan,
                    nfRan ? nfRanMs / double(nfRan) : 0.0, nfRanMax, nfSkipped, nfSkipped ? nfSkippedMs / double(nfSkipped) : 0.0, nfSkippedMax);
    }
    return true;
}

// The 네이티브 picture of a 4x page through CuNNy: the merged page (shown with PS 7), or nullptr for linear 네이티브.
// Sets its own state (the callers set all of theirs after it) and leaves no predication on.
static const GpuTex* NfMerged(const GpuTex& page) {
    nfLastUsed = false;
    if (nfBroken || !gpuNative || Off(OFF_CUNNY)) return nullptr;
    if (!nfTried && !NfLoad()) return nullptr;
    if (!nfReady || !page.Valid() || page.fmt != DXGI_FORMAT_B8G8R8A8_UNORM || (page.w & 3) || (page.h & 3) || !NfEnsure(page.w / 4, page.h / 4)) return nullptr;
    LONGLONG c0 = Now();
    nf::Slot& slot = nfSlot[nfSeq % nf::RING];
    if (nfTrace) NfReadSlot(slot, true);
    bool timed = nfTrace && slot.disjoint != nullptr;
    if (timed) { gpuCtx->Begin(slot.disjoint.Get()); gpuCtx->End(slot.t0.Get()); }
    ID3D11ShaderResourceView* classify[7]{ page.srv.Get() };
    bool ok = NfDraw(nfK.target.Get(), nfW, nfH, nfPsClassify.Get(), classify);
    bool predicated = false;
    if (ok && nfPrev) {
        gpuCtx->Begin(slot.pred.Get());
        ID3D11ShaderResourceView* compare[7]{ nullptr, nullptr, nullptr, nullptr, nfK.read.Get(), nfA.read.Get() };
        bool drawn = NfDraw(nfCmp.target.Get(), nfW, nfH, nfPsCompare.Get(), compare);
        gpuCtx->End(slot.pred.Get());
        if (drawn) { gpuCtx->SetPredication(slot.pred.Get(), FALSE); predicated = true; }   // no pixel passed: skipped
    }
    if (ok) {
        gpuCtx->OMSetRenderTargets(0, nullptr, nullptr);
        NfFill(nfCsFillPicture.Get(), nfK.read.Get(), nfA.write.Get());
        NfFill(nfCsFillAny.Get(), nfA.read.Get(), nfB.write.Get());
        NfFill(nfCsFillAny.Get(), nfB.read.Get(), nfA.write.Get());
        ID3D11SamplerState* samplers[2] = { gpuSampPoint.Get(), gpuSampLinear.Get() };
        gpuCtx->CSSetSamplers(0, 2, samplers);
        nfStage[0]->run(nfFilter[0], nfA.read.Get());
        nfStage[1]->run(nfFilter[1], nfStage[0]->out.read.Get());
    }
    if (predicated) gpuCtx->SetPredication(nullptr, FALSE);
    if (timed) gpuCtx->End(slot.t1.Get());
    if (ok) {
        ID3D11ShaderResourceView* merge[7]{ page.srv.Get(), nullptr, nullptr, nullptr, nullptr, nfA.read.Get(), nfStage[1]->out.read.Get() };
        ok = NfDraw(nfM.rtv.Get(), nfM.w, nfM.h, nfPsMerge.Get(), merge);
    }
    if (timed) {
        gpuCtx->End(slot.t2.Get()); gpuCtx->End(slot.disjoint.Get());
        slot.pending = true; slot.predicated = predicated; slot.seq = nfSeq; slot.cpuMs = Ms(c0);
    }
    nfSeq++;
    if (nfTrace) for (auto& s : nfSlot) NfReadSlot(s, false);
    if (!ok) { nfPrev = false; return nullptr; }
    nfPrev = true;
    nfLastUsed = true;
    return &nfM;
}

// Probe (quality_probe.inc, RECON_QA_CUNNY=1): one of the textures of the last run, as it is. 0 K, 1 A, 2 U, 3 M.
static bool NfDump(int which, std::vector<uint8_t>& out, int& w, int& h) {
    if (!nfReady || !nfW) return false;
    ID3D11Texture2D* tex = which == 0 ? nfK.texture.Get() : which == 1 ? nfA.texture.Get() : which == 2 ? nfStage[1]->out.texture.Get() : nfM.tex.Get();
    D3D11_TEXTURE2D_DESC d{};
    tex->GetDesc(&d);
    d.BindFlags = 0; d.MiscFlags = 0; d.Usage = D3D11_USAGE_STAGING; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> stg;
    if (FAILED(gpuDev->CreateTexture2D(&d, nullptr, &stg))) return false;
    gpuCtx->CopyResource(stg.Get(), tex);
    D3D11_MAPPED_SUBRESOURCE ms{};
    if (FAILED(gpuCtx->Map(stg.Get(), 0, D3D11_MAP_READ, 0, &ms))) return false;
    out.resize(size_t(d.Width) * d.Height * 4);
    for (UINT y = 0; y < d.Height; y++) memcpy(out.data() + size_t(y) * d.Width * 4, (const uint8_t*)ms.pData + size_t(y) * ms.RowPitch, size_t(d.Width) * 4);
    gpuCtx->Unmap(stg.Get(), 0);
    w = int(d.Width); h = int(d.Height);
    return true;
}
