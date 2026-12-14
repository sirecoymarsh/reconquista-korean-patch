// 1.4 (cunny): the shaders around the CuNNy NVL upscaler that 네이티브 uses (native_filter.inc). Our own code; the upscaler
// itself is not here (it is the replaceable <game>\native-filter\cunny-nvl.dat, see vendor\cunny).
// Compiled with fxc /O3 by reconquista-turbo-review\work14\tools14\shaders14.py into native_filter_shaders.inc.
//
// The 4x page already has the 4x text in it, and its alpha says where each texel came from (1 = the 1x pictures,
// 0 = 4x text; gpu_shaders.hlsl PS 9-13). So the upscaler gets a picture without text (PS 16 + the fills), and its
// 3200x2400 result goes back under the text (PS 18):
//     result = page.rgb + flag * (up.rgb - block.rgb)
// flag = the page alpha, block.rgb = the 1x colour under the texel. A picture texel (flag 1, page = block) becomes the
// upscaled picture, text (flag 0) stays as it is, and a text edge keeps its ink while the picture under it is upscaled.
//
// The class of a 4x4 block (one texel of the 800x600 textures) is in their alpha:
//   255 picture  - every pure picture texel (alpha 255) has one colour, the colour of the 1x pixel (text may cover some)
//   192 filled   - no pure picture texel (text covers it all): the mean of the picture blocks around it (CS fill)
//   128 detail   - pure picture texels of more than one colour (4x art in the page): its texels are kept as they are
//     0 unknown  - no pure picture texel and nothing around it to fill from: the mean of its 16 texels
//
// Only what changed runs again (12-15, 올림 07). CS diff finds the rectangle of the blocks this frame says differently
// from the frame before (any class, any channel), CS plan widens it backwards for each dispatch by how far the
// dispatches after it read (the fills 2 blocks each, a CuNNy pass its radius from the effect file) and writes each
// dispatch's group count and rectangle, and the fills and the CuNNy passes skip what is outside their rectangle. A and
// the 2x and 4x results keep the rest from before, which is what a whole run gives there: the same bytes every frame.

struct PsIn {
    float4 pos    : SV_POSITION;
    float2 uv     : TEXCOORD0;
    float2 muv    : TEXCOORD1;
    nointerpolation float4 param : TEXCOORD2;
};

Texture2D<float4> tPage : register(t0);   // the 4x page (BGRA, the picture/text flag in alpha)
Texture2D<float4> tNfK  : register(t4);   // this frame's blocks (PS 16)
Texture2D<float4> tNfA  : register(t5);   // the upscaler's input: the blocks after the fills
Texture2D<float4> tNfU  : register(t6);   // the upscaler's output (4x)

int NfClass(float a) { return a > 0.875 ? 3 : (a > 0.625 ? 2 : (a > 0.25 ? 1 : 0)); }

// PS 16: one texel per 4x4 block of the page (rendered at the 1x size)
float4 PsCunnyClassify(PsIn i) : SV_TARGET {
    int2 b = int2(floor(i.pos.xy)) * 4;
    float3 first = float3(0.0, 0.0, 0.0), pure = float3(0.0, 0.0, 0.0), every = float3(0.0, 0.0, 0.0);
    float n = 0.0;
    bool one = true;
    [unroll] for (int y = 0; y < 4; y++) {
        [unroll] for (int x = 0; x < 4; x++) {
            float4 t = tPage.Load(int3(b + int2(x, y), 0));
            every += t.rgb;
            if (t.a > 0.998) {
                if (n == 0.0) first = t.rgb;
                else one = one && all(t.rgb == first);
                pure += t.rgb;
                n += 1.0;
            }
        }
    }
    if (n == 0.0) return float4(every * 0.0625, 0.0);
    if (one) return float4(first, 1.0);
    return float4(pure / n, 128.0 / 255.0);
}

// PS 18: the 4x result (rendered at the page size), shown by PS 7 as 4K is
float4 PsCunnyMerge(PsIn i) : SV_TARGET {
    int2 x = int2(floor(i.pos.xy));
    float4 p = tPage.Load(int3(x, 0));
    float4 c = tNfA.Load(int3(x >> 2, 0));
    if (NfClass(c.a) == 1) return float4(p.rgb, 1.0);
    return float4(saturate(p.rgb + p.a * (tNfU.Load(int3(x, 0)).rgb - c.rgb)), 1.0);
}

// CS fill (three passes, K -> C -> B -> A): a block with no class takes the mean of the picture blocks in the 5x5 around
// it (the first pass), or of the picture and the filled ones (the next two). Outside the texture Load gives 0: no class.
// Each pass runs over its rectangle of the plan (t15: origin x, y and end x, y; entry 0 of the view the DLL binds).
Texture2D<float4> csNfIn : register(t0);
RWTexture2D<float4> csNfOut : register(u0);
ByteAddressBuffer csNfRect : register(t15);

void NfFill(uint2 id, bool withFilled) {
    uint4 r = csNfRect.Load4(0);
    int2 p = int2(r.xy + id);
    if (p.x >= int(r.z) || p.y >= int(r.w)) return;
    uint w, h;
    csNfIn.GetDimensions(w, h);
    if (p.x >= int(w) || p.y >= int(h)) return;
    float4 own = csNfIn.Load(int3(p, 0));
    if (NfClass(own.a) != 0) { csNfOut[p] = own; return; }
    float3 acc = float3(0.0, 0.0, 0.0);
    float n = 0.0;
    [unroll] for (int dy = -2; dy <= 2; dy++) {
        [unroll] for (int dx = -2; dx <= 2; dx++) {
            float4 s = csNfIn.Load(int3(p + int2(dx, dy), 0));
            int c = NfClass(s.a);
            if (c == 3 || (withFilled && c == 2)) { acc += s.rgb; n += 1.0; }
        }
    }
    csNfOut[p] = n > 0.0 ? float4(acc / n, 192.0 / 255.0) : own;
}

[numthreads(8, 8, 1)] void CsCunnyFillPicture(uint3 id : SV_DispatchThreadID) { NfFill(id.xy, false); }
[numthreads(8, 8, 1)] void CsCunnyFillAny(uint3 id : SV_DispatchThreadID) { NfFill(id.xy, true); }

// CS diff (the 1x size): the rectangle of the blocks of this frame's K that differ from the frame before's in anything,
// into a raw buffer the DLL fills with 0xffffffff first: min x, min y, ~max x, ~max y (so all four are InterlockedMin;
// still 0xffffffff: nothing changed).
Texture2D<float4> csNfNow : register(t0);
Texture2D<float4> csNfWas : register(t1);
RWByteAddressBuffer csNfBox : register(u0);
groupshared uint gsNfBox[4];

[numthreads(8, 8, 1)] void CsCunnyDiff(uint3 id : SV_DispatchThreadID, uint gi : SV_GroupIndex) {
    if (gi < 4) gsNfBox[gi] = 0xffffffff;
    GroupMemoryBarrierWithGroupSync();
    uint w, h;
    csNfNow.GetDimensions(w, h);
    if (id.x < w && id.y < h && any(csNfNow.Load(int3(id.xy, 0)) != csNfWas.Load(int3(id.xy, 0)))) {
        InterlockedMin(gsNfBox[0], id.x);
        InterlockedMin(gsNfBox[1], id.y);
        InterlockedMin(gsNfBox[2], ~id.x);
        InterlockedMin(gsNfBox[3], ~id.y);
    }
    GroupMemoryBarrierWithGroupSync();
    if (gi == 0 && gsNfBox[0] != 0xffffffff) {
        uint was;
        csNfBox.InterlockedMin(0, gsNfBox[0], was);
        csNfBox.InterlockedMin(4, gsNfBox[1], was);
        csNfBox.InterlockedMin(8, gsNfBox[2], was);
        csNfBox.InterlockedMin(12, gsNfBox[3], was);
    }
}

// CS plan (one thread, after the diff): the dispatches of the frame in order — the three fills, then the passes of the
// two CuNNy stages — each get their group count (12 bytes, DispatchIndirect) and their rectangle (16 bytes: origin x, y
// and end x, y, exclusive, in the pixels the dispatch writes). Backwards: the last pass of a stage runs where its output
// can change, and each dispatch before it over what the one after it reads. Nothing changed: no groups anywhere.
cbuffer NfPlanCB : register(b0) {
    uint4 nfPlanSize;       // x, y: the 1x size; z, w: the passes of the two stages
    uint4 nfPlanPass[6];    // per CuNNy pass (first stage, then second), four to an uint4: radius | (BLOCK_SIZE / 8) << 8
};
ByteAddressBuffer csNfBoxIn : register(t0);
RWByteAddressBuffer csNfArgs : register(u0);
RWByteAddressBuffer csNfRects : register(u1);

int4 NfGrow(int4 r, int d, int2 size) { return int4(max(r.xy - d, 0), min(r.zw + d, size - 1)); }
uint NfPassInfo(uint j) { return nfPlanPass[j >> 2][j & 3]; }
void NfPlanEntry(uint e, int4 r, uint scale) {      // r: the input pixels the dispatch runs over (inclusive); 8 x 8 a group
    csNfArgs.Store3(e * 12, uint3(uint(r.z - r.x) / 8 + 1, uint(r.w - r.y) / 8 + 1, 1));
    csNfRects.Store4(e * 16, uint4(uint2(r.xy) * scale, uint2(r.zw + 1) * scale));
}

[numthreads(1, 1, 1)] void CsCunnyPlan() {
    uint n0 = nfPlanSize.z, n1 = nfPlanSize.w, e = 0, j = 0;
    int k = 0, d = 0;
    uint4 b = csNfBoxIn.Load4(0);
    if (b.x == 0xffffffff) {
        for (e = 0; e < 3 + n0 + n1; e++) {
            csNfArgs.Store3(e * 12, uint3(0, 0, 1));
            csNfRects.Store4(e * 16, uint4(0, 0, 0, 0));
        }
        return;
    }
    int2 s1 = int2(nfPlanSize.xy), s2 = s1 * 2;
    int4 r = int4(int(b.x), int(b.y), int(~b.z), int(~b.w));
    // the fills: A can change within 6 blocks of a changed block (three passes reading 2 around); each pass 2 wider
    int4 x3 = NfGrow(r, 6, s1), x2 = NfGrow(x3, 2, s1), x1 = NfGrow(x2, 2, s1);
    NfPlanEntry(0, x1, 1);
    NfPlanEntry(1, x2, 1);
    NfPlanEntry(2, x3, 1);
    // first stage (1x -> 2x): the 2x2 output of an input pixel can change within the sum of the radii of a changed A
    for (j = 0; j < n0; j++) d += int(NfPassInfo(j) & 255);
    int4 u = NfGrow(x3, d, s1);
    int4 changed = int4(u.xy * 2, u.zw * 2 + 1);       // the 2x pixels that can change
    for (k = int(n0) - 1; k >= 0; k--) {
        uint info = NfPassInfo(uint(k));
        NfPlanEntry(3 + uint(k), u, info >> 8);
        u = NfGrow(u, int(info & 255), s1);
    }
    // second stage (2x -> 4x), the same from the 2x pixels that can change
    d = 0;
    for (j = 0; j < n1; j++) d += int(NfPassInfo(n0 + j) & 255);
    u = NfGrow(changed, d, s2);
    for (k = int(n1) - 1; k >= 0; k--) {
        uint info = NfPassInfo(n0 + uint(k));
        NfPlanEntry(3 + n0 + uint(k), u, info >> 8);
        u = NfGrow(u, int(info & 255), s2);
    }
}

// CS check (RECON_NF_CHECK=1, tests; the 4x size): after the DLL has run the frame again over everything into its own
// textures, the texels where A, the 2x and the 4x result of the rectangles differ from that, counted (three counts).
Texture2D<float4> csNfA : register(t0);
Texture2D<float4> csNfAAll : register(t1);
Texture2D<float4> csNfMid : register(t2);
Texture2D<float4> csNfMidAll : register(t3);
Texture2D<float4> csNfUp : register(t4);
Texture2D<float4> csNfUpAll : register(t5);
RWByteAddressBuffer csNfCount : register(u0);

void NfCheckPair(Texture2D<float4> x, Texture2D<float4> y, uint2 id, uint at) {
    uint w, h, was;
    x.GetDimensions(w, h);
    if (id.x < w && id.y < h && any(x.Load(int3(id, 0)) != y.Load(int3(id, 0)))) csNfCount.InterlockedAdd(at, 1, was);
}

[numthreads(8, 8, 1)] void CsCunnyCheck(uint3 id : SV_DispatchThreadID) {
    NfCheckPair(csNfA, csNfAAll, id.xy, 0);
    NfCheckPair(csNfMid, csNfMidAll, id.xy, 4);
    NfCheckPair(csNfUp, csNfUpAll, id.xy, 8);
}
