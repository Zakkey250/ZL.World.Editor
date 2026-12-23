// Preserve the stock projection while computing view-space depth before the
// perspective divide. World coordinates in a placed city can exceed 8 km.
#include "EnvironmentShaders.hlsl"
row_major float4x4 BayviewProjection : register(c13);

PO BayviewColor(VI i) {
    PO o = VS(i);
    float4 camera = mul(float4(o.world, 1), View);
    o.p = mul(camera, BayviewProjection);
    o.reflection = o.p;
    o.reflection.xy = (float2(o.p.x, -o.p.y) + o.p.w) * .5;
    return o;
}

DO BayviewDepth(VI i) {
    DO o = VSDepth(i);
    float4 camera = mul(mul(float4(i.p, 1), World), View);
    o.p = mul(camera, BayviewProjection);
    o.depth = camera.z;
    return o;
}

// SunSet stores radiance as L/(1+L). Adding encoded colours can produce a
// value >= 1 before the game's HDR decode. Screen blending leaves headroom
// for the background. Its source factor requires premultiplied coverage.
float4 BayviewSurface(PO i) : COLOR {
    float4 shaded = PS(i);
    if (Settings.w > 1.5) shaded.rgb *= saturate(shaded.a);
    return shaded;
}

float4 BayviewSurfaceVisibility(PO i, float2 pixel : VPOS) : COLOR {
    ClipVisibility(pixel);
    return BayviewSurface(i);
}
