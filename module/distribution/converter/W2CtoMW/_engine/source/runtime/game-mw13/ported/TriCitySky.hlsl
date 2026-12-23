row_major float4x4 Rotation : register(c0);
row_major float4x4 Projection : register(c4);
float4 DomeRotation : register(c8);
struct SkyVertex { float3 position : POSITION0; float2 uv : TEXCOORD0; };
struct SkyPixel { float4 clip : POSITION0; float2 uv : TEXCOORD0; };
SkyPixel SkyPosition(SkyVertex input)
{
    SkyPixel result;
    float2 cs = normalize(DomeRotation.xy);
    float3 local = input.position;
    local.xy = float2(dot(local.xy,float2(cs.x,-cs.y)),dot(local.xy,cs.yx));
    result.clip = mul(mul(float4(local, 1), Rotation), Projection);
    result.clip.z = result.clip.w * 0.999999;
    result.uv = input.uv;
    return result;
}

sampler2D Sky : register(s0);
sampler2D SkyOvercast : register(s1);
float4 DomeBlend : register(c0);
float4 SkyColour(SkyPixel input) : COLOR0
{
    float3 srgb = lerp(tex2D(Sky, input.uv).rgb, tex2D(SkyOvercast, input.uv).rgb, DomeBlend.z);
    float3 radiance = 0.8 * srgb * srgb;
    return float4(radiance / (1.0 + radiance), DomeBlend.w);
}
