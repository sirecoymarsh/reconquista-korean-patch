// ------------------------------------------------------------------------------------------------ 1.4 (cunny): 네이티브 = CuNNy NVL
// 설계_엔진현대화_1.4.md 16절. 네이티브 shows the 1x pictures through the CuNNy NVL upscaler (funnyplanter/CuNNy 906031bb,
// GPL version 3 or later) instead of the linear PS 15. The effect is not in this DLL: <game>\native-filter\cunny-nvl.dat,
// built from the unmodified sources in vendor\cunny by vendor\cunny\build_filter.py, holds the compute shaders of
// 8x32 NVL (800x600 -> 1600x1200) and 4x16 NVL (-> 3200x2400). nf::Filter and nf::Pass are the Filter and Pass of
// 「어둠과 모자와 책의 여행자」's illustration.inl, on gpuDev / gpuCtx.
// The page already has the 4x text in it (its alpha: 1 picture, 0 text), so (native_filter.hlsl): PS 16 makes the 800x600
// picture without the text (K), three fills fill the blocks text covers (A), CuNNy makes A 4x (U), and PS 18 puts U under
// the text (M), which Present shows with PS 7 as it shows 4K.
// Only what changed runs again (12-15, 올림 07). K of the frame before is kept (two K in turn). CS diff finds the
// rectangle of the blocks that say anything different (any class, any channel, also under text); CS plan widens it
// for each dispatch by how far the dispatches after it read, and writes the group count and rectangle of each; the fills
// and the 16 CuNNy passes run there only (DispatchIndirect: the CPU never waits for the GPU). A, the 2x and the 4x
// results keep the rest from before, which is what running everything gives there: M is the same bytes as a whole run
// of the frame, every frame (RECON_NF_CHECK=1, tests: runs everything again after each frame and counts differences).
// The 「CLICK」 icon while a line waits is about 1/100 of a whole run; nothing changed: no groups.
// Anything that fails (feature level under 11_0, no or a bad file, a texture, a lost device) leaves linear 네이티브, and one
// native_filter line in the log says why. RECON_OFF=cunny: none of this runs (linear 네이티브 as before 1.4).
// RECON_NF_TRACE=1 (tests): per frame the GPU time from timestamps, the changed rectangle and the share of a whole run,
// read back a few frames later (native_filter frame ...).
// A slow graphics card (12-15, 올림 07 4절, 사용자 「넣어 줘」): the first frames are timed the same way without the trace; if a
// whole run takes longer than a 60 Hz frame, the rest of the run is linear 네이티브 (native_filter speed / off reason=slow).
#include <array>
#include <memory>
#include "native_filter_shaders.inc"

namespace nf {
using Microsoft::WRL::ComPtr;
static constexpr UINT MAX_PASSES = 12, MAX_LANES = 8, RING = 8;
static constexpr UINT SPEED_SAMPLES = 12;   // frames timed for the slow-card check (each over at least half of the frame)
static constexpr UINT FILLS = 3, MAX_ENTRIES = FILLS + 2 * MAX_PASSES;   // the dispatches of a frame: three fills, two stages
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

// Raw buffers (group counts, rectangles, the changed rectangle, check counts), their views (offsets and sizes in words)
// and the staging copies the trace reads.
static bool RawBuffer(UINT size, UINT bind, UINT misc, const void* init, ComPtr<ID3D11Buffer>& buf) {
    D3D11_BUFFER_DESC desc{ size, D3D11_USAGE_DEFAULT, bind, 0, D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS | misc, 0 };
    D3D11_SUBRESOURCE_DATA data{ init, 0, 0 };
    return SUCCEEDED(gpuDev->CreateBuffer(&desc, init ? &data : nullptr, &buf));
}
static bool RawRead(ID3D11Buffer* buf, UINT first, UINT words, ComPtr<ID3D11ShaderResourceView>& view) {
    D3D11_SHADER_RESOURCE_VIEW_DESC desc{};
    desc.Format = DXGI_FORMAT_R32_TYPELESS;
    desc.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
    desc.BufferEx = { first, words, D3D11_BUFFEREX_SRV_FLAG_RAW };
    return SUCCEEDED(gpuDev->CreateShaderResourceView(buf, &desc, &view));
}
static bool RawWrite(ID3D11Buffer* buf, UINT words, ComPtr<ID3D11UnorderedAccessView>& view) {
    D3D11_UNORDERED_ACCESS_VIEW_DESC desc{};
    desc.Format = DXGI_FORMAT_R32_TYPELESS;
    desc.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
    desc.Buffer = { 0, words, D3D11_BUFFER_UAV_FLAG_RAW };
    return SUCCEEDED(gpuDev->CreateUnorderedAccessView(buf, &desc, &view));
}
static bool Staging(UINT size, ComPtr<ID3D11Buffer>& buf) {
    D3D11_BUFFER_DESC desc{ size, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0, 0 };
    return SUCCEEDED(gpuDev->CreateBuffer(&desc, nullptr, &buf));
}

// illustration.inl Filter: one 2x effect read from the file (pass count, lanes, then per pass its BLOCK_SIZE, its
// radius, its length and DXBC: the CUNNYD12 of build_filter.py)
struct Filter {
    UINT count = 0, lanes = 0;
    std::array<UINT, MAX_PASSES> block{}, radius{};
    std::array<ComPtr<ID3D11ComputeShader>, MAX_PASSES> program;
    bool init(const std::vector<uint8_t>& bin, size_t& pos) {
        if (pos + 8 > bin.size()) return false;
        memcpy(&count, bin.data() + pos, 4); memcpy(&lanes, bin.data() + pos + 4, 4); pos += 8;
        if (count < 2 || count > program.size() || !lanes || lanes > MAX_LANES) return false;
        for (UINT i = 0; i < count; ++i) {
            if (pos + 12 > bin.size()) return false;
            UINT len;
            memcpy(&block[i], bin.data() + pos, 4); memcpy(&radius[i], bin.data() + pos + 4, 4); memcpy(&len, bin.data() + pos + 8, 4); pos += 12;
            // every pass but the last writes at its input size, 8 x 8 pixels a group; the last the 2x output, 16 x 16
            if (block[i] != (i + 1 == count ? 16u : 8u) || radius[i] < 1 || radius[i] > 4) return false;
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
// pass before wrote, and the last writes the output (or `target`). Each pass is one DispatchIndirect of the plan (its
// entry: group count, and its rectangle at t15); a group is 8 x 8 input pixels.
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
    void run(const Filter& filter, ID3D11ShaderResourceView* src, ID3D11UnorderedAccessView* target, ID3D11Buffer* args, UINT entry,
             ID3D11ShaderResourceView* rects) {
        ID3D11Buffer* params = extent.Get();
        gpuCtx->CSSetConstantBuffers(0, 1, &params);
        gpuCtx->CSSetShaderResources(15, 1, &rects);
        ID3D11ShaderResourceView* clearReads[MAX_LANES + 1]{};
        ID3D11UnorderedAccessView* clearWrites[MAX_LANES]{};
        for (UINT k = 0; k < filter.count; ++k) {
            bool last = k + 1 == filter.count;
            ID3D11ShaderResourceView* reads[MAX_LANES + 1]{};
            ID3D11UnorderedAccessView* writes[MAX_LANES]{};
            UINT nr = 0, nw = 0;
            if (k == 0 || last) reads[nr++] = src;
            if (k) for (UINT i = 0; i < filter.lanes; ++i) reads[nr++] = bank[(k - 1) & 1][i].read.Get();
            if (last) writes[nw++] = target ? target : out.write.Get();
            else for (UINT i = 0; i < filter.lanes; ++i) writes[nw++] = bank[k & 1][i].write.Get();
            gpuCtx->CSSetShader(filter.program[k].Get(), nullptr, 0);
            gpuCtx->CSSetShaderResources(0, nr, reads);
            gpuCtx->CSSetUnorderedAccessViews(0, nw, writes, nullptr);
            gpuCtx->DispatchIndirect(args, (entry + k) * 12);
            gpuCtx->CSSetShaderResources(0, nr, clearReads);
            gpuCtx->CSSetUnorderedAccessViews(0, nw, clearWrites, nullptr);
        }
        ID3D11ShaderResourceView* none = nullptr;
        gpuCtx->CSSetShaderResources(15, 1, &none);
        gpuCtx->CSSetShader(nullptr, nullptr, 0);
    }
};

// The dispatches of one frame, in order: the three fills, then the passes of the two stages. args: their group counts
// (12 bytes each, DispatchIndirect); rects: their rectangles (16 bytes each: origin x, y and end x, y, exclusive, in the
// pixels the dispatch writes), read at t15 through a view per fill and a view per stage (from its first pass).
// Plan 0 is written by CS plan each frame; plan 1 is everything (the first frame, a fresh run, the check).
struct Plan {
    ComPtr<ID3D11Buffer> args, rects;
    ComPtr<ID3D11UnorderedAccessView> argsWrite, rectsWrite;
    ComPtr<ID3D11ShaderResourceView> fill[FILLS], stage[2];
    bool create(UINT n0, UINT n1, const uint32_t* initArgs, const uint32_t* initRects) {
        UINT n = FILLS + n0 + n1;
        if (!RawBuffer(n * 12, D3D11_BIND_UNORDERED_ACCESS, D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS, initArgs, args)
            || !RawBuffer(n * 16, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS, 0, initRects, rects)
            || !RawWrite(args.Get(), n * 3, argsWrite) || !RawWrite(rects.Get(), n * 4, rectsWrite)) return false;
        for (UINT i = 0; i < FILLS; ++i)
            if (!RawRead(rects.Get(), i * 4, 4, fill[i])) return false;
        return RawRead(rects.Get(), FILLS * 4, n0 * 4, stage[0]) && RawRead(rects.Get(), (FILLS + n0) * 4, n1 * 4, stage[1]);
    }
};

// One frame's trace: timestamps (t0 before PS 16, t1 after the upscaler, t2 after PS 18), and copies of the changed
// rectangle, of plan 0's rectangles and (RECON_NF_CHECK) of the check counts.
struct Slot {
    ComPtr<ID3D11Query> disjoint, t0, t1, t2;
    ComPtr<ID3D11Buffer> box, rects, counts;
    bool pending = false, full = false;
    uint64_t seq = 0;
    int w = 0, h = 0;
    double cpuMs = 0;
};
} // namespace nf

static bool nfTried = false, nfReady = false, nfBroken = false, nfPrev = false, nfTrace = false, nfCheck = false, nfLastUsed = false;
static nf::Filter nfFilter[2];
static std::unique_ptr<nf::Pass> nfStage[2];
static nf::Plane nfK[2], nfA, nfB, nfC, nfCheckA, nfCheckMid, nfCheckUp;
static nf::Plan nfPlan[2];
static Microsoft::WRL::ComPtr<ID3D11Buffer> nfBox, nfCount, nfPlanCB;
static Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> nfBoxWrite, nfCountWrite;
static Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> nfBoxRead;
static GpuTex nfM;
static int nfW = 0, nfH = 0;                 // the 1x size the textures are made for (0: none yet)
static int nfKLast = 0;                      // which K holds the frame before's blocks (when nfPrev)
static Microsoft::WRL::ComPtr<ID3D11PixelShader> nfPsClassify, nfPsMerge;
static Microsoft::WRL::ComPtr<ID3D11ComputeShader> nfCsFillPicture, nfCsFillAny, nfCsDiff, nfCsPlan, nfCsCheck;
static nf::Slot nfSlot[nf::RING];
static uint64_t nfSeq = 0, nfRan = 0, nfSkipped = 0, nfCheckBad = 0;
static double nfRanMs = 0, nfSkippedMs = 0, nfRanMax = 0, nfSkippedMax = 0, nfRanWork = 0;
// The slow-card check (12-15): the first SPEED_SAMPLES frames that run over at least half of the frame are timed with the
// trace's timestamps (each scaled to a whole run: chain / work + merge). If their median is over nfSlowLimit ms (16: one
// 60 Hz frame; RTX 5080 about 3.3), the rest of the run is linear 네이티브. Once a run. A sample whose GPU clock changed
// (disjoint) is dropped, and the median does not mind a few slow first runs while the clocks come up (12.3 ms, then 3.1).
// RECON_NF_SLOW_MS=<ms> sets the limit (tests; 0: time and log, never go linear). After it, no timing (unless the trace).
static bool nfTimers = false, nfSpeedDone = false, nfSlow = false;
static double nfSlowLimit = 16.0, nfSpeedMs[nf::SPEED_SAMPLES]{};
static UINT nfSpeedN = 0;
static long long nfSlowUs = 0;
static bool NfTiming() { return nfTimers && (nfTrace || !nfSpeedDone); }

static void NfTextures(bool keepShaders) {
    nfStage[0].reset(); nfStage[1].reset();
    for (auto& k : nfK) k = {};
    nfA = {}; nfB = {}; nfC = {}; nfCheckA = {}; nfCheckMid = {}; nfCheckUp = {}; nfM.Reset();
    for (auto& p : nfPlan) p = {};
    nfBox.Reset(); nfCount.Reset(); nfPlanCB.Reset(); nfBoxWrite.Reset(); nfCountWrite.Reset(); nfBoxRead.Reset();
    nfW = nfH = 0; nfKLast = 0; nfPrev = false; nf::bytes = 0;
    if (keepShaders) return;
    for (auto& f : nfFilter) f = {};
    nfPsClassify.Reset(); nfPsMerge.Reset();
    nfCsFillPicture.Reset(); nfCsFillAny.Reset(); nfCsDiff.Reset(); nfCsPlan.Reset(); nfCsCheck.Reset();
    for (auto& s : nfSlot) s = {};
    nfTimers = false;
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
    // CUNNYD12; CUNNYD11 (the first build, 12-15: passes with no rectangle) is refused too: value=-1
    size_t off = 8;
    bool magic = !memcmp(bin.data(), "CUNNYD12", 8);
    if (!magic || !nfFilter[0].init(bin, off) || !nfFilter[1].init(bin, off) || off != bin.size()) {
        NfOff("format", magic ? (long long)off : -1); return false;
    }
    ok = SUCCEEDED(gpuDev->CreatePixelShader(g_PsCunnyClassify, sizeof(g_PsCunnyClassify), nullptr, &nfPsClassify))
      && SUCCEEDED(gpuDev->CreatePixelShader(g_PsCunnyMerge, sizeof(g_PsCunnyMerge), nullptr, &nfPsMerge))
      && SUCCEEDED(gpuDev->CreateComputeShader(g_CsCunnyFillPicture, sizeof(g_CsCunnyFillPicture), nullptr, &nfCsFillPicture))
      && SUCCEEDED(gpuDev->CreateComputeShader(g_CsCunnyFillAny, sizeof(g_CsCunnyFillAny), nullptr, &nfCsFillAny))
      && SUCCEEDED(gpuDev->CreateComputeShader(g_CsCunnyDiff, sizeof(g_CsCunnyDiff), nullptr, &nfCsDiff))
      && SUCCEEDED(gpuDev->CreateComputeShader(g_CsCunnyPlan, sizeof(g_CsCunnyPlan), nullptr, &nfCsPlan))
      && SUCCEEDED(gpuDev->CreateComputeShader(g_CsCunnyCheck, sizeof(g_CsCunnyCheck), nullptr, &nfCsCheck));
    if (!ok) { NfOff("shaders"); return false; }
    nfCheck = GetEnvironmentVariableW(L"RECON_NF_CHECK", nullptr, 0) > 0;
    nfTrace = nfCheck || GetEnvironmentVariableW(L"RECON_NF_TRACE", nullptr, 0) > 0;
    {   // the timers: the slow-card check always, the trace when asked
        wchar_t limit[32]{};
        if (GetEnvironmentVariableW(L"RECON_NF_SLOW_MS", limit, 32) > 0) nfSlowLimit = std::max(0.0, _wtof(limit));
        const UINT n = nf::FILLS + nfFilter[0].count + nfFilter[1].count;
        D3D11_QUERY_DESC dj{ D3D11_QUERY_TIMESTAMP_DISJOINT, 0 }, ts{ D3D11_QUERY_TIMESTAMP, 0 };
        nfTimers = true;
        for (auto& s : nfSlot)
            nfTimers = nfTimers && SUCCEEDED(gpuDev->CreateQuery(&dj, &s.disjoint)) && SUCCEEDED(gpuDev->CreateQuery(&ts, &s.t0))
                       && SUCCEEDED(gpuDev->CreateQuery(&ts, &s.t1)) && SUCCEEDED(gpuDev->CreateQuery(&ts, &s.t2))
                       && nf::Staging(16, s.box) && nf::Staging(n * 16, s.rects) && (!nfCheck || nf::Staging(12, s.counts));
    }
    nfTrace = nfTrace && nfTimers;
    nfCheck = nfCheck && nfTrace;
    nfSpeedDone = !nfTimers;   // no timers: nothing to decide (the upscaler stays)
    using CrcFn = DWORD(WINAPI*)(DWORD, const void*, ULONG);
    static auto crc = (CrcFn)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlComputeCrc32");
    if (logFile) {
        UINT r0 = 0, r1 = 0;
        for (UINT i = 0; i < nfFilter[0].count; ++i) r0 += nfFilter[0].radius[i];
        for (UINT i = 0; i < nfFilter[1].count; ++i) r1 += nfFilter[1].radius[i];
        fprintf(logFile, "native_filter ok file=native-filter\\cunny-nvl.dat bytes=%zu crc32=%08lx passes=%u+%u lanes=%u+%u reach=%u+%u trace=%d check=%d timing=%d slow_limit_ms=%.1f\n",
                bin.size(), crc ? (unsigned long)crc(0, bin.data(), ULONG(bin.size())) : 0ul, nfFilter[0].count, nfFilter[1].count,
                nfFilter[0].lanes, nfFilter[1].lanes, r0, r1, int(nfTrace), int(nfCheck), int(nfTimers), nfSlowLimit);
        fflush(logFile);
    }
    nfReady = true;
    return true;
}

// The two plans (nf::Plan) and what CS plan reads (the 1x size, the passes of the two stages, their radius and block),
// the changed rectangle, and (check) its counts.
static bool NfPlans(int bw, int bh) {
    const UINT n0 = nfFilter[0].count, n1 = nfFilter[1].count, n = nf::FILLS + n0 + n1;
    struct { UINT size[4]; UINT pass[4 * 6]; } cb{ { UINT(bw), UINT(bh), n0, n1 }, {} };
    static_assert(sizeof(cb) == 112, "NfPlanCB in native_filter.hlsl");
    std::vector<uint32_t> args, rects;                // plan 1: everything
    auto put = [&](UINT w, UINT h, UINT scale) {      // w, h: the input pixels the dispatch runs over
        args.insert(args.end(), { (w + 7) / 8, (h + 7) / 8, 1u });
        rects.insert(rects.end(), { 0u, 0u, w * scale, h * scale });
    };
    for (UINT i = 0; i < nf::FILLS; ++i) put(UINT(bw), UINT(bh), 1);
    for (UINT s = 0; s < 2; ++s)
        for (UINT k = 0; k < nfFilter[s].count; ++k) {
            put(UINT(bw) << s, UINT(bh) << s, nfFilter[s].block[k] / 8);
            cb.pass[s * n0 + k] = nfFilter[s].radius[k] | (nfFilter[s].block[k] / 8) << 8;
        }
    D3D11_BUFFER_DESC desc{ sizeof(cb), D3D11_USAGE_IMMUTABLE, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0 };
    D3D11_SUBRESOURCE_DATA data{ &cb, 0, 0 };
    return args.size() == n * 3 && SUCCEEDED(gpuDev->CreateBuffer(&desc, &data, &nfPlanCB))
        && nfPlan[0].create(n0, n1, nullptr, nullptr) && nfPlan[1].create(n0, n1, args.data(), rects.data())
        && nf::RawBuffer(16, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS, 0, nullptr, nfBox)
        && nf::RawWrite(nfBox.Get(), 4, nfBoxWrite) && nf::RawRead(nfBox.Get(), 0, 4, nfBoxRead)
        && (!nfCheck || (nf::RawBuffer(12, D3D11_BIND_UNORDERED_ACCESS, 0, nullptr, nfCount) && nf::RawWrite(nfCount.Get(), 3, nfCountWrite)));
}

static bool NfEnsure(int bw, int bh) {
    if (nfW == bw && nfH == bh) return true;
    NfTextures(true);
    const UINT srv = D3D11_BIND_SHADER_RESOURCE, rt = D3D11_BIND_RENDER_TARGET, ua = D3D11_BIND_UNORDERED_ACCESS;
    const DXGI_FORMAT rgba = DXGI_FORMAT_R8G8B8A8_UNORM;
    auto first = std::make_unique<nf::Pass>(), second = std::make_unique<nf::Pass>();
    bool ok = nfK[0].create(bw, bh, rgba, srv | rt) && nfK[1].create(bw, bh, rgba, srv | rt) && nfA.create(bw, bh, rgba, srv | ua)
           && nfB.create(bw, bh, rgba, srv | ua) && nfC.create(bw, bh, rgba, srv | ua)
           && first->init(nfFilter[0], UINT(bw), UINT(bh)) && second->init(nfFilter[1], UINT(2 * bw), UINT(2 * bh));
    if (ok && nfCheck)
        ok = nfCheckA.create(bw, bh, rgba, srv | ua) && nfCheckMid.create(2 * bw, 2 * bh, rgba, srv | ua) && nfCheckUp.create(4 * bw, 4 * bh, rgba, srv | ua);
    if (ok) {
        D3D11_TEXTURE2D_DESC td{ UINT(4 * bw), UINT(4 * bh), 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, srv | rt, 0, 0 };
        ok = SUCCEEDED(gpuDev->CreateTexture2D(&td, nullptr, &nfM.tex)) && SUCCEEDED(gpuDev->CreateShaderResourceView(nfM.tex.Get(), nullptr, &nfM.srv))
          && SUCCEEDED(gpuDev->CreateRenderTargetView(nfM.tex.Get(), nullptr, &nfM.rtv));
        nfM.w = 4 * bw; nfM.h = 4 * bh; nfM.fmt = DXGI_FORMAT_B8G8R8A8_UNORM; nfM.shared = true; nfM.bytes = size_t(16) * bw * bh * 4;
        nf::bytes += nfM.bytes;
    }
    nfStage[0] = std::move(first); nfStage[1] = std::move(second);
    ok = ok && NfPlans(bw, bh);
    if (!ok) { NfOff("alloc", (long long)nf::bytes); return false; }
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

// One compute dispatch (t0.., u0.., b0 when given), everything unbound after it.
static void NfCompute(ID3D11ComputeShader* cs, ID3D11ShaderResourceView* const* reads, UINT nr, ID3D11UnorderedAccessView* const* writes, UINT nw,
                      UINT gx, UINT gy, ID3D11Buffer* cb) {
    ID3D11ShaderResourceView* noReads[8]{};
    ID3D11UnorderedAccessView* noWrites[8]{};
    gpuCtx->CSSetShader(cs, nullptr, 0);
    if (cb) gpuCtx->CSSetConstantBuffers(0, 1, &cb);
    gpuCtx->CSSetShaderResources(0, nr, reads);
    gpuCtx->CSSetUnorderedAccessViews(0, nw, writes, nullptr);
    gpuCtx->Dispatch(gx, gy, 1);
    gpuCtx->CSSetShaderResources(0, nr, noReads);
    gpuCtx->CSSetUnorderedAccessViews(0, nw, noWrites, nullptr);
    gpuCtx->CSSetShader(nullptr, nullptr, 0);
}

// Fill i of the plan: in -> out over its rectangle
static void NfFill(ID3D11ComputeShader* cs, ID3D11ShaderResourceView* in, ID3D11UnorderedAccessView* out, const nf::Plan& plan, UINT i) {
    ID3D11ShaderResourceView* noRead = nullptr;
    ID3D11UnorderedAccessView* noWrite = nullptr;
    ID3D11ShaderResourceView* rect = plan.fill[i].Get();
    gpuCtx->CSSetShader(cs, nullptr, 0);
    gpuCtx->CSSetShaderResources(0, 1, &in);
    gpuCtx->CSSetShaderResources(15, 1, &rect);
    gpuCtx->CSSetUnorderedAccessViews(0, 1, &out, nullptr);
    gpuCtx->DispatchIndirect(plan.args.Get(), i * 12);
    gpuCtx->CSSetShaderResources(0, 1, &noRead);
    gpuCtx->CSSetShaderResources(15, 1, &noRead);
    gpuCtx->CSSetUnorderedAccessViews(0, 1, &noWrite, nullptr);
    gpuCtx->CSSetShader(nullptr, nullptr, 0);
}

// The fills and the two stages over a plan's rectangles: K -> C -> B -> a, a -> 2x (mid, or the first stage's own
// output), 2x -> 4x (up, or the second stage's own).
static void NfChain(const nf::Plan& plan, ID3D11ShaderResourceView* k, const nf::Plane& a, const nf::Plane* mid, const nf::Plane* up) {
    NfFill(nfCsFillPicture.Get(), k, nfC.write.Get(), plan, 0);
    NfFill(nfCsFillAny.Get(), nfC.read.Get(), nfB.write.Get(), plan, 1);
    NfFill(nfCsFillAny.Get(), nfB.read.Get(), a.write.Get(), plan, 2);
    ID3D11SamplerState* samplers[2] = { gpuSampPoint.Get(), gpuSampLinear.Get() };
    gpuCtx->CSSetSamplers(0, 2, samplers);
    nfStage[0]->run(nfFilter[0], a.read.Get(), mid ? mid->write.Get() : nullptr, plan.args.Get(), nf::FILLS, plan.stage[0].Get());
    nfStage[1]->run(nfFilter[1], mid ? mid->read.Get() : nfStage[0]->out.read.Get(), up ? up->write.Get() : nullptr, plan.args.Get(),
                    nf::FILLS + nfFilter[0].count, plan.stage[1].Get());
}

// RECON_NF_CHECK=1 (tests): the frame run again over everything into nfCheck*, and the texels of A, of the 2x and of the
// 4x result that differ from that, counted (native_filter frame ... check=a,mid,up).
static void NfCheck(ID3D11ShaderResourceView* k) {
    NfChain(nfPlan[1], k, nfCheckA, &nfCheckMid, &nfCheckUp);
    const UINT zero[4]{};
    gpuCtx->ClearUnorderedAccessViewUint(nfCountWrite.Get(), zero);
    ID3D11ShaderResourceView* pairs[6] = { nfA.read.Get(), nfCheckA.read.Get(), nfStage[0]->out.read.Get(), nfCheckMid.read.Get(),
                                           nfStage[1]->out.read.Get(), nfCheckUp.read.Get() };
    ID3D11UnorderedAccessView* count = nfCountWrite.Get();
    NfCompute(nfCsCheck.Get(), pairs, 6, &count, 1, (UINT(nfW) * 4 + 7) / 8, (UINT(nfH) * 4 + 7) / 8, nullptr);
}

// The slow-card check's end (SPEED_SAMPLES samples): one native_filter speed line; nfSlow makes NfMerged go linear.
static void NfSpeedDecide() {
    double v[nf::SPEED_SAMPLES];
    std::copy(nfSpeedMs, nfSpeedMs + nf::SPEED_SAMPLES, v);
    std::sort(v, v + nf::SPEED_SAMPLES);
    const double median = (v[nf::SPEED_SAMPLES / 2 - 1] + v[nf::SPEED_SAMPLES / 2]) / 2;
    nfSpeedDone = true;
    nfSlow = nfSlowLimit > 0 && median > nfSlowLimit;
    nfSlowUs = (long long)(median * 1000.0 + 0.5);
    if (logFile) {
        fprintf(logFile, "native_filter speed samples=%u whole_run_ms=%.3f min=%.3f max=%.3f limit_ms=%.1f slow=%d\n", nf::SPEED_SAMPLES, median,
                v[0], v[nf::SPEED_SAMPLES - 1], nfSlowLimit, int(nfSlow));
        fflush(logFile);
    }
}

// Timing (the trace, the slow-card check): a slot's results once the GPU has them (wait: before the slot is used again).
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
    auto map = [&](ID3D11Buffer* b, void* data, UINT size) {
        for (;;) {
            D3D11_MAPPED_SUBRESOURCE ms{};
            HRESULT hr = gpuCtx->Map(b, 0, D3D11_MAP_READ, wait ? 0 : D3D11_MAP_FLAG_DO_NOT_WAIT, &ms);
            if (SUCCEEDED(hr)) { memcpy(data, ms.pData, size); gpuCtx->Unmap(b, 0); return 1; }
            if (hr != DXGI_ERROR_WAS_STILL_DRAWING) return -1;
            if (!wait) return 0;
            SwitchToThread();
        }
    };
    const UINT n0 = nfFilter[0].count, n = nf::FILLS + n0 + nfFilter[1].count;
    uint32_t box[4]{ ~0u, ~0u, ~0u, ~0u }, rects[nf::MAX_ENTRIES * 4]{}, counts[3]{};
    int r = 1;
    if (!s.full) r = std::min(map(s.box.Get(), box, 16), map(s.rects.Get(), rects, n * 16));
    if (r != 0 && nfCheck) r = std::min(r, map(s.counts.Get(), counts, 12));
    if (r == 0) return false;
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj{};
    int q = get(s.disjoint.Get(), &dj, sizeof(dj));
    if (q == 0) return false;
    UINT64 a = 0, b = 0, c = 0;
    bool good = r > 0 && q > 0 && get(s.t0.Get(), &a, sizeof(a)) > 0 && get(s.t1.Get(), &b, sizeof(b)) > 0 && get(s.t2.Get(), &c, sizeof(c)) > 0
                && !dj.Disjoint && dj.Frequency;
    s.pending = false;
    if (!good) { if (logFile && nfTrace) fprintf(logFile, "native_filter frame seq=%llu unread\n", s.seq); return true; }
    // how much of a whole run it was: the input pixels of the 16 CuNNy dispatches over those of the whole frame
    bool ran = true;
    double work = 1.0;
    if (!s.full) {
        double part = 0, all = 0;
        for (UINT e = nf::FILLS; e < n; ++e) {
            UINT st = e < nf::FILLS + n0 ? 0 : 1, k = e - nf::FILLS - (st ? n0 : 0), scale = nfFilter[st].block[k] / 8;
            const uint32_t* q4 = rects + e * 4;
            part += double(q4[2] - q4[0]) / scale * (double(q4[3] - q4[1]) / scale);
            all += double(s.w << st) * double(s.h << st);
        }
        work = all > 0 ? part / all : 0.0;
        ran = box[0] != ~0u;
    }
    double chain = double(b - a) * 1000.0 / double(dj.Frequency), merge = double(c - b) * 1000.0 / double(dj.Frequency);
    if (ran) { nfRan++; nfRanMs += chain; nfRanMax = std::max(nfRanMax, chain); nfRanWork += work; }
    else { nfSkipped++; nfSkippedMs += chain; nfSkippedMax = std::max(nfSkippedMax, chain); }
    if (counts[0] || counts[1] || counts[2]) nfCheckBad++;
    if (!nfSpeedDone && ran && work >= 0.5) {
        nfSpeedMs[nfSpeedN++] = chain / work + merge;
        if (nfSpeedN == nf::SPEED_SAMPLES) NfSpeedDecide();
    }
    if (logFile && nfTrace) {
        char where[48] = "-";
        if (s.full) snprintf(where, sizeof where, "all");
        else if (ran) snprintf(where, sizeof where, "%u,%u,%u,%u", box[0], box[1], ~box[2], ~box[3]);
        fprintf(logFile, "native_filter frame seq=%llu ran=%d full=%d box=%s work=%.4f chain_gpu_ms=%.3f merge_gpu_ms=%.3f cpu_ms=%.3f", s.seq, int(ran),
                int(s.full), where, work, chain, merge, s.cpuMs);
        if (nfCheck) fprintf(logFile, " check=%u,%u,%u", counts[0], counts[1], counts[2]);
        fputc('\n', logFile);
        if ((nfRan + nfSkipped) % 120 == 0)
            fprintf(logFile, "native_filter stats ran=%llu ran_avg_ms=%.3f ran_max_ms=%.3f ran_avg_work=%.4f skipped=%llu skipped_avg_ms=%.3f skipped_max_ms=%.3f check_bad=%llu\n",
                    nfRan, nfRan ? nfRanMs / double(nfRan) : 0.0, nfRanMax, nfRan ? nfRanWork / double(nfRan) : 0.0, nfSkipped,
                    nfSkipped ? nfSkippedMs / double(nfSkipped) : 0.0, nfSkippedMax, nfCheckBad);
    }
    return true;
}

// The 네이티브 picture of a 4x page through CuNNy: the merged page (shown with PS 7), or nullptr for linear 네이티브.
// Sets its own state (the callers set all of theirs after it).
static const GpuTex* NfMerged(const GpuTex& page) {
    nfLastUsed = false;
    if (nfBroken || !gpuNative || Off(OFF_CUNNY)) return nullptr;
    if (!nfTried && !NfLoad()) return nullptr;
    if (!nfReady || !page.Valid() || page.fmt != DXGI_FORMAT_B8G8R8A8_UNORM || (page.w & 3) || (page.h & 3) || !NfEnsure(page.w / 4, page.h / 4)) return nullptr;
    LONGLONG c0 = Now();
    nf::Slot& slot = nfSlot[nfSeq % nf::RING];
    if (NfTiming()) NfReadSlot(slot, true);
    if (nfSlow) { NfOff("slow", nfSlowUs); return nullptr; }   // the slow-card check said so: linear 네이티브 from this frame
    bool timed = NfTiming() && slot.disjoint != nullptr;
    if (timed) { gpuCtx->Begin(slot.disjoint.Get()); gpuCtx->End(slot.t0.Get()); }
    const int cur = nfKLast ^ 1;
    const bool full = !nfPrev;                 // no frame before (the first, after a resize, a fresh run): everything
    ID3D11ShaderResourceView* classify[7]{ page.srv.Get() };
    bool ok = NfDraw(nfK[cur].target.Get(), nfW, nfH, nfPsClassify.Get(), classify);
    if (ok) {
        gpuCtx->OMSetRenderTargets(0, nullptr, nullptr);
        if (!full) {
            const UINT nothing[4] = { ~0u, ~0u, ~0u, ~0u };
            gpuCtx->ClearUnorderedAccessViewUint(nfBoxWrite.Get(), nothing);
            ID3D11ShaderResourceView* both[2] = { nfK[cur].read.Get(), nfK[cur ^ 1].read.Get() };
            ID3D11UnorderedAccessView* box = nfBoxWrite.Get();
            NfCompute(nfCsDiff.Get(), both, 2, &box, 1, (UINT(nfW) + 7) / 8, (UINT(nfH) + 7) / 8, nullptr);
            ID3D11ShaderResourceView* boxRead = nfBoxRead.Get();
            ID3D11UnorderedAccessView* plan[2] = { nfPlan[0].argsWrite.Get(), nfPlan[0].rectsWrite.Get() };
            NfCompute(nfCsPlan.Get(), &boxRead, 1, plan, 2, 1, 1, nfPlanCB.Get());
        }
        NfChain(nfPlan[full ? 1 : 0], nfK[cur].read.Get(), nfA, nullptr, nullptr);
    }
    if (timed) gpuCtx->End(slot.t1.Get());
    if (ok) {
        ID3D11ShaderResourceView* merge[7]{ page.srv.Get(), nullptr, nullptr, nullptr, nullptr, nfA.read.Get(), nfStage[1]->out.read.Get() };
        ok = NfDraw(nfM.rtv.Get(), nfM.w, nfM.h, nfPsMerge.Get(), merge);
    }
    if (timed) {
        gpuCtx->End(slot.t2.Get());
        if (ok && nfCheck) NfCheck(nfK[cur].read.Get());
        if (!full) { gpuCtx->CopyResource(slot.box.Get(), nfBox.Get()); gpuCtx->CopyResource(slot.rects.Get(), nfPlan[0].rects.Get()); }
        if (nfCheck) gpuCtx->CopyResource(slot.counts.Get(), nfCount.Get());
        gpuCtx->End(slot.disjoint.Get());
        slot.pending = true; slot.full = full; slot.seq = nfSeq; slot.w = nfW; slot.h = nfH; slot.cpuMs = Ms(c0);
    }
    nfSeq++;
    if (NfTiming()) for (auto& s : nfSlot) NfReadSlot(s, false);
    if (!ok) { nfPrev = false; return nullptr; }
    nfKLast = cur;
    nfPrev = true;
    nfLastUsed = true;
    return &nfM;
}

// Probe (quality_probe.inc, RECON_QA_CUNNY=1): one of the textures of the last run, as it is. 0 K, 1 A, 2 U, 3 M.
static bool NfDump(int which, std::vector<uint8_t>& out, int& w, int& h) {
    if (!nfReady || !nfW) return false;
    ID3D11Texture2D* tex = which == 0 ? nfK[nfKLast].texture.Get() : which == 1 ? nfA.texture.Get() : which == 2 ? nfStage[1]->out.texture.Get() : nfM.tex.Get();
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
