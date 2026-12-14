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

// PS 17: drawn inside an occlusion predicate at the 1x size. A pixel passes where this frame's block says something
// the upscaler's last input does not: then the fills and the upscaler run again. A block under text now says nothing.
float4 PsCunnyCompare(PsIn i) : SV_TARGET {
    int3 p = int3(int2(floor(i.pos.xy)), 0);
    float4 k = tNfK.Load(p);
    float4 a = tNfA.Load(p);
    int c = NfClass(k.a);
    if (c == 0 || (NfClass(a.a) == c && all(k.rgb == a.rgb))) discard;
    return float4(1.0, 1.0, 1.0, 1.0);
}

// PS 18: the 4x result (rendered at the page size), shown by PS 7 as 4K is
float4 PsCunnyMerge(PsIn i) : SV_TARGET {
    int2 x = int2(floor(i.pos.xy));
    float4 p = tPage.Load(int3(x, 0));
    float4 c = tNfA.Load(int3(x >> 2, 0));
    if (NfClass(c.a) == 1) return float4(p.rgb, 1.0);
    return float4(saturate(p.rgb + p.a * (tNfU.Load(int3(x, 0)).rgb - c.rgb)), 1.0);
}

// CS fill (three passes, K -> A -> B -> A): a block with no class takes the mean of the picture blocks in the 5x5 around
// it (the first pass), or of the picture and the filled ones (the next two). Outside the texture Load gives 0: no class.
Texture2D<float4> csNfIn : register(t0);
RWTexture2D<float4> csNfOut : register(u0);

void NfFill(int2 p, bool withFilled) {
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

[numthreads(8, 8, 1)] void CsCunnyFillPicture(uint3 id : SV_DispatchThreadID) { NfFill(int2(id.xy), false); }
[numthreads(8, 8, 1)] void CsCunnyFillAny(uint3 id : SV_DispatchThreadID) { NfFill(int2(id.xy), true); }
