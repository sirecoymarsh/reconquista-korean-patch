// Precompiled HLSL shaders for ReconquistaHD GPU compositor & Fant presenter.
// Compiled via fxc.exe (sm 4.0) into gpu_shaders.inc at build time (zero runtime d3dcompiler dependency).

cbuffer VsCB : register(b0) {
    float2 invRtSize;
    float2 _vsPad;
};

cbuffer TransformCB : register(b1) {
    float4 tfCenter;    // cx_src, cy_src, cx_dst, cy_dst (in 4x pixels)
    float4 tfMat;       // du_dx, du_dy, dv_dx, dv_dy
    float4 tfSrcBounds; // x0, y0, x1, y1 (in 4x pixels)
    float4 tfInfo;      // hasMask, isPaletted, hasDstMask, pad
};

cbuffer PresentCB : register(b2) {
    float4 prSrcRect;   // sx, sy, sw, sh (in texels)
    float4 prDstRect;   // dx, dy, dw, dh (in backbuffer pixels)
    float4 prTexSize;   // texW, texH, invTexW, invTexH
};

struct VsIn {
    uint vid : SV_VertexID;
    float4 dstRect : INST0;   // x0, y0, x1, y1 (pixels)
    float4 srcUV   : INST1;   // u0, v0, u1, v1
    float4 maskUV  : INST2;   // u0, v0, u1, v1
    float4 param   : INST3;   // (alpha_t or R, flags or G, B, extra)
};

struct PsIn {
    float4 pos    : SV_POSITION;
    float2 uv     : TEXCOORD0;
    float2 muv    : TEXCOORD1;
    nointerpolation float4 param : TEXCOORD2;
};

PsIn VsQuad(VsIn i) {
    float fx = float(i.vid & 1u);
    float fy = float((i.vid >> 1u) & 1u);
    float px = lerp(i.dstRect.x, i.dstRect.z, fx);
    float py = lerp(i.dstRect.y, i.dstRect.w, fy);
    PsIn o;
    o.pos = float4(px * invRtSize.x * 2.0 - 1.0, 1.0 - py * invRtSize.y * 2.0, 0.0, 1.0);
    o.uv  = float2(lerp(i.srcUV.x, i.srcUV.z, fx), lerp(i.srcUV.y, i.srcUV.w, fy));
    o.muv = float2(lerp(i.maskUV.x, i.maskUV.z, fx), lerp(i.maskUV.y, i.maskUV.w, fy));
    o.param = i.param;
    return o;
}

Texture2D<float4> tSrc  : register(t0);
Texture2D<float>  tMask : register(t1);
Texture2D<float4> tPal  : register(t2);
SamplerState sPoint  : register(s0);
SamplerState sLinear : register(s1);

float3 FetchSrc(float2 uv, float isPal) {
    float4 s = tSrc.Sample(sPoint, uv);
    if (isPal > 0.5) {
        int idx = clamp((int)(s.r * 255.0 + 0.5), 0, 255);
        return tPal.Load(int3(idx, 0, 0)).rgb;
    }
    return s.rgb;
}

// PS 0: Copy (also 1x->4x point upscale & R8 copy)
float4 PsCopy(PsIn i) : SV_TARGET {
    if (i.param.y > 1.5) {
        // R8 raw copy (mask -> mask)
        float v = tSrc.Sample(sPoint, i.uv).r;
        return float4(v, v, v, 1.0);
    }
    return float4(FetchSrc(i.uv, i.param.y), 1.0);
}

// PS 1: Majiro Alpha blend: (dst*(t+1) + src*(256-t)) >> 8
float4 PsAlpha(PsIn i) : SV_TARGET {
    float3 rgb = FetchSrc(i.uv, i.param.y);
    float a = saturate((256.0 - i.param.x) / 256.0);
    return float4(rgb, a);
}

// PS 2: Majiro Mask color blend: m = mask + t + 1; m>=255 keep, m<=2 copy, else (dst*m + src*(257-m))>>8
float4 PsMask(PsIn i) : SV_TARGET {
    float mv = tMask.Sample(sPoint, i.muv).r * 255.0;
    float m = mv + i.param.x + 1.0;
    if (m >= 254.5) discard;
    float a = (m <= 2.5) ? 1.0 : saturate((257.0 - m) / 256.0);
    float3 rgb = FetchSrc(i.uv, i.param.y);
    return float4(rgb, a);
}

// PS 3: Majiro Mask / LineBlend dst-mask update: dst_mask = ((src_mask + 1) * dst_mask) >> 8
// Rendered with SrcBlend=ZERO, DestBlend=SRC_COLOR onto R8_UNORM RT.
float4 PsMaskDst(PsIn i) : SV_TARGET {
    float mv = tMask.Sample(sPoint, i.muv).r * 255.0;
    float k = saturate((mv + 1.0) / 256.0);
    return float4(k, k, k, 1.0);
}

// PS 4: 4K Text LineBlend: solid color (param.xyz = R,G,B) with coverage from tMask
float4 PsLineBlend(PsIn i) : SV_TARGET {
    float m = tMask.Sample(sPoint, i.muv).r * 255.0 + 1.0;
    if (m >= 254.5) discard;
    float a = (m <= 2.5) ? 1.0 : saturate((257.0 - m) / 256.0);
    return float4(i.param.xyz, a);
}

// PS 5: Majiro exact inverse affine Transform (color pass)
float4 PsTransform(PsIn i) : SV_TARGET {
    float2 d = floor(i.pos.xy) - tfCenter.zw;
    float u = tfCenter.x + d.x * tfMat.x + d.y * tfMat.y;
    float v = tfCenter.y + d.x * tfMat.z + d.y * tfMat.w;
    if (u < tfSrcBounds.x || u >= tfSrcBounds.z || v < tfSrcBounds.y || v >= tfSrcBounds.w) discard;
    int2 sc = int2(floor(u), floor(v));
    float a = 1.0;
    if (tfInfo.x > 0.5) {
        float m = tMask.Load(int3(sc, 0)).r * 255.0 + 1.0;
        if (m >= 254.5) discard;
        a = (m <= 2.5) ? 1.0 : saturate((257.0 - m) / 256.0);
    }
    float4 s = tSrc.Load(int3(sc, 0));
    float3 rgb = (tfInfo.y > 0.5) ? tPal.Load(int3(clamp((int)(s.r * 255.0 + 0.5), 0, 255), 0, 0)).rgb : s.rgb;
    return float4(rgb, a);
}

// PS 6: Majiro Transform dst-mask pass (SrcBlend=ZERO, DestBlend=SRC_COLOR)
float4 PsTransformMask(PsIn i) : SV_TARGET {
    float2 d = floor(i.pos.xy) - tfCenter.zw;
    float u = tfCenter.x + d.x * tfMat.x + d.y * tfMat.y;
    float v = tfCenter.y + d.x * tfMat.z + d.y * tfMat.w;
    if (u < tfSrcBounds.x || u >= tfSrcBounds.z || v < tfSrcBounds.y || v >= tfSrcBounds.w) discard;
    int2 sc = int2(floor(u), floor(v));
    float k = 0.0;
    if (tfInfo.x > 0.5) {
        float mv = tMask.Load(int3(sc, 0)).r * 255.0;
        k = saturate((mv + 1.0) / 256.0);
    }
    return float4(k, k, k, 1.0);
}

// PS 7: Exact Area-Weighted Box (Fant) downscale / sharp linear upscale for Present
float4 PsPresentFant(PsIn i) : SV_TARGET {
    float2 p = floor(i.pos.xy) - prDstRect.xy;
    float2 scale = prSrcRect.zw / prDstRect.zw;
    if (scale.x <= 1.0005 && scale.y <= 1.0005) {
        float2 uv = (prSrcRect.xy + (p + 0.5) * scale) * prTexSize.zw;
        return float4(tSrc.Sample(sLinear, uv).rgb, 1.0);
    }
    float2 a = prSrcRect.xy + p * scale;
    float2 b = prSrcRect.xy + (p + 1.0) * scale;
    int maxX = (int)prTexSize.x - 1;
    int maxY = (int)prTexSize.y - 1;
    int x0 = clamp((int)floor(a.x), 0, maxX);
    int x1 = clamp((int)ceil(b.x) - 1, 0, maxX);
    int y0 = clamp((int)floor(a.y), 0, maxY);
    int y1 = clamp((int)ceil(b.y) - 1, 0, maxY);
    // Cap loop span to 8x8 max (handles down to 400x300 from 3200x2400)
    if (x1 - x0 > 7 || y1 - y0 > 7) {
        float2 uv = (prSrcRect.xy + (p + 0.5) * scale) * prTexSize.zw;
        return float4(tSrc.Sample(sLinear, uv).rgb, 1.0);
    }
    float3 acc = float3(0.0, 0.0, 0.0);
    float wsum = 0.0;
    [loop]
    for (int y = y0; y <= y1; y++) {
        float wy = min(b.y, float(y + 1)) - max(a.y, float(y));
        if (wy <= 0.0) continue;
        [loop]
        for (int x = x0; x <= x1; x++) {
            float wx = min(b.x, float(x + 1)) - max(a.x, float(x));
            if (wx <= 0.0) continue;
            float w = wx * wy;
            acc += tSrc.Load(int3(x, y, 0)).rgb * w;
            wsum += w;
        }
    }
    return float4(wsum > 0.0 ? acc / wsum : float3(0, 0, 0), 1.0);
}

// PS 8: Premultiplied BGRA overlay (e.g. 자동 진행 ×N badge)
float4 PsOverlay(PsIn i) : SV_TARGET {
    return tSrc.Sample(sLinear, i.uv);
}

// ---------------------------------------------------------------------------------------------------------------------
// 12-10: the CG choice 원본 / 네이티브 / 4K. 네이티브 is the 800x600 picture scaled to the screen linearly in one step, as
// PsPresentFant scales an 800x600 texture (mode 1 of the 12-10 comparison), while the 4x text stays as it was drawn.
// The alpha channel of a BGRA 4x page says where its pixels came from: 1 = from 1x pictures, upscaled (the picture),
// 0 = 4x text. The F shaders are the compositor shaders above with that carried along and the same RGB: a copy takes the
// source's flag; Alpha, Mask and LineBlend blend with the dual-source factor (o1.a), so that o0.a carries the flag:
// flag' = flag_src * a + flag_dst * (1 - a). Text has flag_src = 0.
struct PsOut2 { float4 c0 : SV_Target0; float4 c1 : SV_Target1; };

float SrcFlag(float2 uv, float isPal) {
    return isPal > 0.5 ? 1.0 : tSrc.Sample(sPoint, uv).a;
}

// PS 9: PS 0 with the flag
float4 PsCopyF(PsIn i) : SV_TARGET {
    if (i.param.y > 1.5) {
        float v = tSrc.Sample(sPoint, i.uv).r;
        return float4(v, v, v, 1.0);
    }
    return float4(FetchSrc(i.uv, i.param.y), SrcFlag(i.uv, i.param.y));
}

// PS 10: PS 1 with the flag
PsOut2 PsAlphaF(PsIn i) {
    PsOut2 o;
    o.c0 = float4(FetchSrc(i.uv, i.param.y), SrcFlag(i.uv, i.param.y));
    o.c1 = float4(0.0, 0.0, 0.0, saturate((256.0 - i.param.x) / 256.0));
    return o;
}

// PS 11: PS 2 with the flag
PsOut2 PsMaskF(PsIn i) {
    float mv = tMask.Sample(sPoint, i.muv).r * 255.0;
    float m = mv + i.param.x + 1.0;
    if (m >= 254.5) discard;
    PsOut2 o;
    o.c0 = float4(FetchSrc(i.uv, i.param.y), SrcFlag(i.uv, i.param.y));
    o.c1 = float4(0.0, 0.0, 0.0, (m <= 2.5) ? 1.0 : saturate((257.0 - m) / 256.0));
    return o;
}

// PS 12: PS 4, the text marked
PsOut2 PsLineBlendF(PsIn i) {
    float m = tMask.Sample(sPoint, i.muv).r * 255.0 + 1.0;
    if (m >= 254.5) discard;
    PsOut2 o;
    o.c0 = float4(i.param.xyz, 0.0);
    o.c1 = float4(0.0, 0.0, 0.0, (m <= 2.5) ? 1.0 : saturate((257.0 - m) / 256.0));
    return o;
}

// PS 13: PS 5 with the flag (drawn opaque without a mask: then o0 is written as it is)
PsOut2 PsTransformF(PsIn i) {
    float2 d = floor(i.pos.xy) - tfCenter.zw;
    float u = tfCenter.x + d.x * tfMat.x + d.y * tfMat.y;
    float v = tfCenter.y + d.x * tfMat.z + d.y * tfMat.w;
    if (u < tfSrcBounds.x || u >= tfSrcBounds.z || v < tfSrcBounds.y || v >= tfSrcBounds.w) discard;
    int2 sc = int2(floor(u), floor(v));
    float a = 1.0;
    if (tfInfo.x > 0.5) {
        float m = tMask.Load(int3(sc, 0)).r * 255.0 + 1.0;
        if (m >= 254.5) discard;
        a = (m <= 2.5) ? 1.0 : saturate((257.0 - m) / 256.0);
    }
    float4 s = tSrc.Load(int3(sc, 0));
    bool pal = tfInfo.y > 0.5;
    float3 rgb = pal ? tPal.Load(int3(clamp((int)(s.r * 255.0 + 0.5), 0, 255), 0, 0)).rgb : s.rgb;
    PsOut2 o;
    o.c0 = float4(rgb, pal ? 1.0 : s.a);
    o.c1 = float4(0.0, 0.0, 0.0, a);
    return o;
}

// PS 14: the 1x picture inside a 4x page, one texel per 4x4 block: the block's colour, and alpha 1 where the block is one
// colour and all picture (0 where text or any 4x detail is in it).
float4 PsNativeBlocks(PsIn i) : SV_TARGET {
    int2 b = int2(floor(i.pos.xy)) * 4;
    float4 c = tSrc.Load(int3(b, 0));
    bool one = c.a > 0.998;
    [unroll] for (int y = 0; y < 4; y++) {
        [unroll] for (int x = 0; x < 4; x++) {
            float4 t = tSrc.Load(int3(b + int2(x, y), 0));
            one = one && all(t.rgb == c.rgb) && t.a > 0.998;
        }
    }
    return float4(c.rgb, one ? 1.0 : 0.0);
}

Texture2D<float4> tBlocks : register(t3);

// A 4x texel as 네이티브 shows it: in a picture block, the linear value of the 1x picture at the texel's centre (blocks
// that are not picture left out of the weights); anything else (text) as it is.
float3 NativeTexel(int2 x, int2 maxB) {
    float4 own = tBlocks.Load(int3(x >> 2, 0));
    if (own.a < 0.5) return tSrc.Load(int3(x, 0)).rgb;
    float2 t = (float2(x) + 0.5) * 0.25 - 0.5;
    float2 t0 = floor(t);
    float2 f = t - t0;
    int2 i0 = int2(t0);
    float3 acc = float3(0.0, 0.0, 0.0);
    float ws = 0.0;
    [unroll] for (int k = 0; k < 4; k++) {
        int2 o = int2(k & 1, k >> 1);
        float4 n = tBlocks.Load(int3(clamp(i0 + o, int2(0, 0), maxB), 0));
        float w = (o.x != 0 ? f.x : 1.0 - f.x) * (o.y != 0 ? f.y : 1.0 - f.y);
        if (n.a > 0.5) { acc += n.rgb * w; ws += w; }
    }
    return ws > 0.0 ? acc / ws : own.rgb;
}

// PS 15: 네이티브 Present (srcRect, dstRect and texSize as for PS 7; the 4x page in t0, its blocks in t3). Where the four
// 1x pixels a linear sample reads are all picture, the sample PsPresentFant takes from an 800x600 texture; near text,
// the Fant average of the 4x texels under the pixel, each as NativeTexel shows it, so that text keeps its 4x edges and
// the picture around it stays linear. The caller keeps the window at least the 1x size.
float4 PsPresentNative(PsIn i) : SV_TARGET {
    float2 p = floor(i.pos.xy) - prDstRect.xy;
    int2 maxB = int2(prTexSize.xy * 0.25) - 1;
    float2 q = prSrcRect.xy * 0.25 + (p + 0.5) * (prSrcRect.zw * 0.25 / prDstRect.zw);
    int2 i0 = int2(floor(q - 0.5));
    float e = min(min(tBlocks.Load(int3(clamp(i0, int2(0, 0), maxB), 0)).a,
                      tBlocks.Load(int3(clamp(i0 + int2(1, 0), int2(0, 0), maxB), 0)).a),
                  min(tBlocks.Load(int3(clamp(i0 + int2(0, 1), int2(0, 0), maxB), 0)).a,
                      tBlocks.Load(int3(clamp(i0 + int2(1, 1), int2(0, 0), maxB), 0)).a));
    if (e > 0.5) return float4(tBlocks.Sample(sLinear, q * (prTexSize.zw * 4.0)).rgb, 1.0);
    float2 scale = prSrcRect.zw / prDstRect.zw;
    int2 maxT = int2(prTexSize.xy) - 1;
    if (scale.x <= 1.0005 && scale.y <= 1.0005) {
        float2 c = prSrcRect.xy + (p + 0.5) * scale - 0.5;
        float2 c0 = floor(c);
        float2 f = c - c0;
        int2 k0 = int2(c0);
        float3 v00 = NativeTexel(clamp(k0, int2(0, 0), maxT), maxB);
        float3 v10 = NativeTexel(clamp(k0 + int2(1, 0), int2(0, 0), maxT), maxB);
        float3 v01 = NativeTexel(clamp(k0 + int2(0, 1), int2(0, 0), maxT), maxB);
        float3 v11 = NativeTexel(clamp(k0 + int2(1, 1), int2(0, 0), maxT), maxB);
        return float4(lerp(lerp(v00, v10, f.x), lerp(v01, v11, f.x), f.y), 1.0);
    }
    float2 a = prSrcRect.xy + p * scale;
    float2 b = prSrcRect.xy + (p + 1.0) * scale;
    int x0 = clamp((int)floor(a.x), 0, maxT.x);
    int x1 = min(clamp((int)ceil(b.x) - 1, 0, maxT.x), x0 + 7);
    int y0 = clamp((int)floor(a.y), 0, maxT.y);
    int y1 = min(clamp((int)ceil(b.y) - 1, 0, maxT.y), y0 + 7);
    float3 acc = float3(0.0, 0.0, 0.0);
    float wsum = 0.0;
    [loop]
    for (int y = y0; y <= y1; y++) {
        float wy = min(b.y, float(y + 1)) - max(a.y, float(y));
        if (wy <= 0.0) continue;
        [loop]
        for (int x = x0; x <= x1; x++) {
            float wx = min(b.x, float(x + 1)) - max(a.x, float(x));
            if (wx <= 0.0) continue;
            acc += NativeTexel(int2(x, y), maxB) * (wx * wy);
            wsum += wx * wy;
        }
    }
    return float4(wsum > 0.0 ? acc / wsum : float3(0.0, 0.0, 0.0), 1.0);
}
