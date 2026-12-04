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
