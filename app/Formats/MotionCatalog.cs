namespace ZL;

internal sealed record TextureScroll(float step,float u,float v,bool snap,
    float offsetU=0,float offsetV=0,float repeatU=1,float repeatV=1);
internal sealed record TextureSequence(int fps,long[] frames,int phase=0);

internal sealed record PackedWorldMotion(uint model,uint section,float[] matrix,float[] frames,uint flags,
    float rate,float[] rotation,float amplitude);
