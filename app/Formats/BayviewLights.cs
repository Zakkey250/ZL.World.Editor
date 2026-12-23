namespace ZL;

internal sealed partial class MwWorld
{
    internal sealed record BayviewLight(float[] position, float[] direction, uint color, float intensity, float range);
    internal List<BayviewLight> BayviewLights { get; } = [];
    internal Dictionary<uint,byte> BayviewTiling { get; } = [];
    internal sealed record TextureDrawState(byte flags, byte order);
    internal Dictionary<uint,TextureDrawState> BayviewTextureStates { get; } = [];

    private void ReadBayviewLights(byte[] bytes, Chunk pack, long offset)
    {
        var fields = ChildChunks(bytes,pack);
        var header = Align(fields.GetValueOrDefault(0x135001u),offset,16);
        var rows = Align(fields.GetValueOrDefault(0x135003u),offset,16);
        if(header.Size < 32 || U32(bytes,header.Start+28)*96L != rows.Size)
            throw new InvalidDataException("UG2 light pack extent");
        for(int p=rows.Start;p<rows.End;p+=96)
        {
            if(bytes[p+7]==0) continue;
            float[] Vector(int at) => [F32(bytes,at),F32(bytes,at+4),F32(bytes,at+8)];
            BayviewLights.Add(new(Vector(p+16),Vector(p+32),U32(bytes,p+12),F32(bytes,p+44),F32(bytes,p+52)));
        }
    }
}
