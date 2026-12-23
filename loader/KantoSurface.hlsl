// The existing MW vertex declaration has no tangent. Reconstruct it from
// perspective-correct interpolants in the loader's render space (Z up).
#include "EnvironmentShaders.hlsl"

sampler2D KantoNormal : register(s7);
// x = normal resident, y = water, z = 0 SunSet / 1 stock day / 2 stock night,
// w = road surface. The mask at s1 contains coloured light, not coverage.
float4 KantoMode : register(c98);
// R of the revised BC3 normal atlas contains linear roughness. Legacy
// normal maps used it for no response and retain their existing lighting.
float4 KantoTraits : register(c99);

float3 KantoBump(PO i, float3 n, out float roughness) {
    roughness = .76;
    float3 dx = ddx(i.world), dy = ddy(i.world);
    float2 du = ddx(i.uv), dv = ddy(i.uv);
    float det = du.x * dv.y - du.y * dv.x;
    float3 t = dx * dv.y - dy * du.y, b = dy * du.x - dx * dv.x;
    t -= n * dot(n, t);
    b -= n * dot(n, b);
    float2 len2 = float2(dot(t, t), dot(b, b));
    [branch] if (KantoMode.x < .5 || abs(det) < 1e-12 || min(len2.x, len2.y) < 1e-18)
        return n;
    float4 surface = tex2Dgrad(KantoNormal, i.uv, du, dv);
    roughness = lerp(roughness, clamp(surface.r, .2, .98), KantoTraits.x);
    float2 xy = surface.ag * 2 - 1;
    float z = sqrt(saturate(1 - dot(xy, xy)));
    // The determinant sign matters on mirrored walls. Non-square atlases
    // need independent tangent and bitangent normalization.
    xy *= (det < 0 ? -1 : 1) * rsqrt(max(len2, 1e-18));
    return normalize(n * max(z, .02) + t * xy.x + b * xy.y);
}

float3 KantoHighlightShoulder(float3 color, float strength) {
    float peak = max(color.r, max(color.g, color.b));
    float above = max(peak - .50, 0);
    float scale = 1 - strength * above * above / max(.001, peak * (1 + above));
    return color * scale;
}

float4 KantoSurface(PO i) : COLOR {
    float4 tex = tex2D(Base, i.uv);
    float3 g = normalize(i.n);
    float roughness;
    float3 n = KantoBump(i, g, roughness);
    float alpha = tex.a * i.c.a;
    if (Cutout.x > 0) clip(alpha - Cutout.x);
    float3 light = 0;
    [branch] if (Settings.x > 0)
        light = tex2D(Mask, i.uv).rgb * Emission.rgb * Emission.w;
    float3 eye = Eye.xyz - i.world;
    float dist = length(eye);
    eye /= max(.001, dist);
    float facing = saturate(dot(n, eye));
    float fresnel = pow(1 - facing, 4);
    float3 albedo = tex.rgb * i.c.rgb;
    float3 color;
    // A vanilla target contains display values. Do not apply the SunSet
    // L/(1+L) transfer here, as there is no downstream HDR decode.
#ifdef KANTO_STOCK
    {
        float night = step(1.5, KantoMode.z);
        float3 sun = normalize(float3(-.42, .49, .76));
        float3 sky = lerp(float3(.735, .77, .825), float3(.19, .235, .33), night);
        float3 key = lerp(float3(.385, .33, .26), float3(.06, .075, .11), night);
        key = lerp(key, float3(.32, .33, .34), KantoTraits.y * (1 - night));
        color = albedo * (sky + key * saturate(dot(n, sun)) * saturate(i.exposure));
        color = KantoHighlightShoulder(color, KantoTraits.y * (1 - night));
        color += light;
        float3 haze = lerp(float3(.71, .79, .86), float3(.065, .095, .16), night);
        color = lerp(color, haze, KantoMode.y * (.06 + .43 * fresnel));
        color = lerp(color, haze, .6 * smoothstep(95, 790, dist));
        return float4(saturate(color), alpha);
    }
#else
    // SunSet supplies live lights, shadow coordinates and wet-road targets.
    // Keep the geometric normal for shadow bias. Use the authored normal
    // in the diffuse and reflection terms instead of a second road detail.
    float exposure = saturate(i.exposure);
    float visibility = WorldVisibility(i.world, saturate(dot(g, Sun.xyz)));
    float4 direct = RoadSettings.x > 0 ? RoadDiffuse : Diffuse;
    float4 sky = RoadSettings.x > 0 ? RoadAmbient : Ambient;
    float daylight = smoothstep(.22, .54, dot(sky.rgb,float3(.2126,.7152,.0722)));
    float balance = .22 * KantoTraits.y * daylight;
    direct.rgb = lerp(direct.rgb, dot(direct.rgb,float3(.2126,.7152,.0722)), balance);
    sky.rgb = lerp(sky.rgb, dot(sky.rgb,float3(.2126,.7152,.0722)), balance);
    float3 illumination = lerp(.5, 2, direct.w) * sky.rgb
        + saturate(dot(n, Sun.xyz)) * direct.rgb * exposure * visibility;
    float3 spots = 0;
    [loop] for (int k = 0; k < LocalSettings.x; ++k) {
        float3 d = LP[k].xyz - i.world;
        float r = length(d);
        float a = saturate(1 - r * abs(LP[k].w));
        d /= max(r, .0001);
        float cone = smoothstep(LD[k].w, LC[k].w, dot(-d, LD[k].xyz));
        spots += LC[k].rgb * a * a * saturate(dot(n, d)) * cone * (LP[k].w < 0 ? 1 - exposure : 1);
    }
    [loop] for (int j = 0; j < DynamicSettings.x; ++j) {
        float3 d = DP[j].xyz - i.world;
        float r = length(d);
        float a = saturate(1 - r * abs(DP[j].w));
        d /= max(r, .0001);
        float cone = smoothstep(DD[j].w, DC[j].w, dot(-d, DD[j].xyz));
        spots += DC[j].rgb * a * a * smoothstep(-.5, 1, dot(n, d)) * cone;
    }
    color = albedo * (illumination + spots * min(1, 4.5 / max(length(spots), .0001)));
    color = KantoHighlightShoulder(color, KantoTraits.y * daylight * .43);
    [branch] if (RoadSettings.x > 0 && KantoMode.w > 0) {
        float wet = saturate(Rain.y) * saturate(g.z) * exposure;
        wet *= 1 - KantoTraits.x * (.40 * roughness);
        [branch] if (RoadSettings.y > 0) {
            float puddle = RoadSettings.z > 0 ?
                saturate(tex2Dlod(RoadMask, float4(i.world.xy / 20, 0, 0)).r + .2) : 1;
            float2 uv = (i.reflection.xy + n.xy * .1) / max(i.reflection.w, .0001);
            float3 reflected = tex2Dlod(RoadReflection, float4(saturate(uv), 0, 0)).rgb;
            color = lerp(color, 1.3 * reflected, wet * lerp(1, puddle, saturate(Rain.w)));
        }
        float width = lerp(max(1, Specular.w), lerp(100, 22, roughness), KantoTraits.x);
        color += wet * Specular.rgb * sky.w * pow(saturate(dot(reflect(-Sun.xyz, n), eye)), width);
    }
    float3 haze = lerp(Fog.rgb, FogSun.rgb, smoothstep(.3, 1, dot(-eye, Sun.xyz)));
    color = lerp(color, haze, KantoMode.y * (.06 + .43 * fresnel));
    float fog = pow(1 - saturate((FogValue.x - dist) * FogValue.y), max(.01, FogValue.w)) * FogValue.z;
    color = max(0, lerp(color + light, haze, saturate(fog)));
    return float4(color / (1 + color), alpha);
#endif
}

float4 KantoSurfaceVisibility(PO i, float2 pixel : VPOS) : COLOR {
    float4 color = KantoSurface(i);
    ClipVisibility(pixel);
    return color;
}
