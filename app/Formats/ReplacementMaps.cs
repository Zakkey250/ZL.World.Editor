using System.Buffers.Binary;
using System.Numerics;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;

namespace ZL;

// The stock replacement has no source atlas. The same authored CARP curves
// supply the full map and all 64 roaming radar tiles, with no stock art.
internal static class ReplacementMaps
{
    private const int Size=2048, Tile=Size/8;
    private readonly record struct Curve(Vector2 A,Vector2 C1,Vector2 C2,Vector2 B);

    public static void Write(string folder,JsonElement carp)
    {
        var drafts=carp.GetProperty("drafts");
        if(drafts.GetArrayLength() is <1 or >65535)
            throw new InvalidDataException("差し替えマップ用の CARP 道路がありません。または上限を超えています。");
        var min=new Vector2(float.PositiveInfinity);
        var max=new Vector2(float.NegativeInfinity);
        Vector2 Point(JsonElement p)
        {
            if(p.ValueKind!=JsonValueKind.Array||p.GetArrayLength()!=3)
                throw new InvalidDataException("差し替えマップには独立した道路座標が必要です。");
            var v=new Vector2(p[0].GetSingle(),p[2].GetSingle());
            if(!float.IsFinite(v.X)||!float.IsFinite(v.Y)||Math.Abs(v.X)>30000||Math.Abs(v.Y)>30000)
                throw new InvalidDataException("マップ座標が範囲外です。");
            min=Vector2.Min(min,v);
            max=Vector2.Max(max,v);
            return v;
        }
        var curves=new List<Curve>(drafts.GetArrayLength());
        foreach(var draft in drafts.EnumerateArray())
        {
            var a=Point(draft.GetProperty("a"));
            var b=Point(draft.GetProperty("b"));
            curves.Add((draft.GetProperty("flags").GetInt32()&256)!=0
                ? new(a,Point(draft.GetProperty("c1")),Point(draft.GetProperty("c2")),b)
                : new(a,Vector2.Lerp(a,b,1f/3),Vector2.Lerp(a,b,2f/3),b));
        }
        // The editor's PNG renderer uses the same square fit and 30 m margin.
        // editor_mesh.py emits render (X,-Z,Y). MW calibration stores left
        // and bottom in render space, while the image runs down along +Z.
        float width=Math.Max(max.X-min.X,max.Y-min.Y)+60;
        var topLeft=(min+max-new Vector2(width))/2;
        var scale=Size/width;
        var ink=new byte[Size*Size];
        Vector2 Project(Vector2 p)=>(p-topLeft)*scale;
        foreach(var c in curves)
        {
            var a=Project(c.A);
            var b=Project(c.B);
            var u=Project(c.C1);
            var v=Project(c.C2);
            var length=Vector2.Distance(a,u)+Vector2.Distance(u,v)+Vector2.Distance(v,b);
            int steps=Math.Max(1,(int)Math.Ceiling(length));
            for(int i=0;i<=steps;i++)
            {
                float t=(float)i/steps,s=1-t;
                var p=a*(s*s*s)+u*(3*s*s*t)+v*(3*s*t*t)+b*(t*t*t);
                Stamp(ink,p);
            }
        }
        var payload=Pack(Compress(ink));
        using var mount=JsonDocument.Parse(File.ReadAllBytes(Path.Combine(folder,"mount.json")));
        var receipt=new {
            schema=1, buildId=mount.RootElement.GetProperty("buildId").GetString(),
            size=Size, radarTiles=64, roads=curves.Count, imageRight="+X", imageDown="+Z",
            bounds=new { xMin=topLeft.X,xMax=topLeft.X+width,zMin=topLeft.Y,zMax=topLeft.Y+width },
            calibration=new { left=topLeft.X,bottom=-(topLeft.Y+width),width,rotation=0 },
            textureSha256=Convert.ToHexString(SHA256.HashData(payload)).ToLowerInvariant()
        };
        File.WriteAllBytes(Path.Combine(folder,"map-textures.bin"),payload);
        File.WriteAllBytes(Path.Combine(folder,"map-coordinates.json"),JsonSerializer.SerializeToUtf8Bytes(receipt));
    }

    // Round joins and a softer edge on each side. Keep overlaps at the same
    // brightness so shared lanes and intersections remain legible.
    private static void Stamp(byte[] ink,Vector2 p)
    {
        for(int y=Math.Max(0,(int)p.Y-3);y<=Math.Min(Size-1,(int)p.Y+3);y++)
        for(int x=Math.Max(0,(int)p.X-3);x<=Math.Min(Size-1,(int)p.X+3);x++)
        {
            var d=Vector2.DistanceSquared(p,new Vector2(x+.5f,y+.5f));
            byte level=(byte)(d<1.55f?3:d<3?2:d<6.25f?1:0);
            ink[y*Size+x]=Math.Max(ink[y*Size+x],level);
        }
    }

    // MW modulates the map with its own UI colors. The native TPK stores
    // opaque BC3 with a black background and a grayscale road mask.
    private static byte[] Compress(byte[] ink)
    {
        ReadOnlySpan<byte> indices=[1,3,2,0];
        var bc3=new byte[Size*Size];
        int offset=0;
        for(int y=0;y<Size;y+=4)
        for(int x=0;x<Size;x+=4)
        {
            uint color=0;
            for(int j=0;j<4;j++)
            for(int i=0;i<4;i++)
                color|=(uint)indices[ink[(y+j)*Size+x+i]]<<(8*j+2*i);
            bc3[offset]=255;
            BinaryPrimitives.WriteUInt16LittleEndian(bc3.AsSpan(offset+8),0xd69a);
            BinaryPrimitives.WriteUInt32LittleEndian(bc3.AsSpan(offset+12),color);
            offset+=16;
        }
        return bc3;
    }

    private static uint Hash(string name)
    {
        uint h=uint.MaxValue;
        foreach(char c in name)h=unchecked(h*33+c);
        return h;
    }

    // Same one-mip MW TPK structure as world_map_compile.py. No template,
    // W2C generation, or game assets are needed to generate the texture bank.
    private static byte[] Pack(byte[] map)
    {
        const string pack="ZL_REPLACEMENT_MAP";
        var names=Enumerable.Range(0,64).Select(i=>(name:"ZL_RADAR_"+i,tile:i))
            .Append((name:"ZL_WORLD_MAP",tile:-1)).OrderBy(t=>Hash(t.name)).ToArray();
        using var bytes=new MemoryStream();
        using var writer=new BinaryWriter(bytes);
        void Chunk(uint tag,Action content)
        {
            writer.Write(tag);
            var start=bytes.Position;
            writer.Write(0);
            content();
            var end=bytes.Position;
            bytes.Position=start;
            writer.Write(checked((int)(end-start-4)));
            bytes.Position=end;
        }
        void Align()
        {
            int gap=(int)(-bytes.Position&127);
            if(gap==0)return;
            if(gap<8)gap+=128;
            Chunk(0,()=>writer.Write(new byte[gap-8]));
        }
        Chunk(0xb3300000,()=>{
            Chunk(0,()=>writer.Write(new byte[48]));
            Chunk(0xb3310000,()=>{
                Chunk(0x33310001,()=>{
                    var info=new byte[124];
                    info[0]=5;
                    Encoding.ASCII.GetBytes(pack,info.AsSpan(4));
                    Encoding.ASCII.GetBytes(pack+".tpk",info.AsSpan(32));
                    BinaryPrimitives.WriteUInt32LittleEndian(info.AsSpan(96),Hash(pack));
                    writer.Write(info);
                });
                Chunk(0x33310002,()=>{
                    foreach(var t in names){writer.Write(Hash(t.name));writer.Write(0);}
                });
                Chunk(0x33310004,()=>{
                    int offset=0;
                    foreach(var (name,tile) in names)
                    {
                        int width=tile<0?Size:Tile;
                        var descriptor=new byte[124];
                        void Field(int at,uint value)=>BinaryPrimitives.WriteUInt32LittleEndian(descriptor.AsSpan(at),value);
                        Encoding.ASCII.GetBytes(name,descriptor.AsSpan(12,24));
                        Field(36,Hash(name));Field(48,(uint)offset);Field(52,uint.MaxValue);
                        Field(56,(uint)(width*width));Field(64,(uint)(width*width));
                        Field(68,(uint)(width|(width<<16)));
                        descriptor[72]=descriptor[73]=(byte)BitOperations.Log2((uint)width);
                        descriptor[74]=0x26;
                        descriptor[78]=descriptor[89]=descriptor[99]=descriptor[101]=1;
                        writer.Write(descriptor);
                        offset+=width*width;
                    }
                });
                Chunk(0x33310005,()=>{
                    foreach(var t in names)
                        foreach(uint value in new uint[]{0,0,1,5,6,0x35545844,0,0})writer.Write(value);
                });
            });
            Align();
            Chunk(0xb3320000,()=>{
                Chunk(0x33320001,()=>{
                    foreach(uint value in new uint[]{0,0,1,Hash(pack),0,0})writer.Write(value);
                });
                Align();
                Chunk(0x33320002,()=>{
                    writer.Write(Enumerable.Repeat((byte)0x11,120).ToArray());
                    foreach(var t in names)
                    {
                        if(t.tile<0){writer.Write(map);continue;}
                        for(int row=0;row<Tile/4;row++)
                        {
                            int start=((t.tile/8*Tile/4+row)*Size/4+t.tile%8*Tile/4)*16;
                            writer.Write(map,start,Tile*4);
                        }
                    }
                });
            });
        });
        return bytes.ToArray();
    }
}
