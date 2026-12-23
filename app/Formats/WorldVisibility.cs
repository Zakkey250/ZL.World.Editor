using System.Text.Json;

namespace ZL;

internal sealed record VisibilityZone(int id,float[][] outline,int[] sections,bool city=false);
internal sealed record PanoramaPage(int id,bool exclusive,bool canyon);
internal sealed record BridgeVisibility(float[] bounds,int[] sections,bool tagged);
internal sealed record TunnelZone(float height,float[][] ring,float[] bounds);

internal static class WorldVisibility
{
    public static TunnelZone[] ReadTunnels(byte[] data)
    {
        using var stream=new MemoryStream(data,false);
        using var input=new BinaryReader(stream);
        if(input.ReadUInt32()!=0x315a4d57||input.ReadInt32()!=1)throw new InvalidDataException("W2C のトンネル区画が無効です。");
        int count=input.ReadInt32();
        if(count is <1 or >=10000)throw new InvalidDataException("W2C のトンネル区画数が無効です。");
        var tunnels=new List<TunnelZone>();
        for(int i=0;i<count;i++)
        {
            int type=input.ReadInt32(), points=input.ReadInt32();
            float height=input.ReadSingle();
            if(type is <3 or >5||points is <3 or >128||!float.IsFinite(height))
                throw new InvalidDataException("W2C のトンネル区画が無効です。");
            var ring=new float[points][];
            for(int p=0;p<points;p++)ring[p]=[input.ReadSingle(),-input.ReadSingle()];
            if(type==3&&ring.All(p=>p.All(float.IsFinite)))
                tunnels.Add(new(height,ring,[ring.Min(p=>p[0]),ring.Min(p=>p[1]),ring.Max(p=>p[0]),ring.Max(p=>p[1])]));
        }
        if(stream.Position!=stream.Length)throw new InvalidDataException("W2C のトンネル区画が無効です。");
        return [..tunnels];
    }

    public static VisibilityZone[] Read(byte[] data,bool city)
    {
        using var json=JsonDocument.Parse(data);
        var zones=new List<VisibilityZone>();
        foreach(var entry in json.RootElement.EnumerateArray())
        {
            var outline=entry.GetProperty("polygon").Deserialize<float[][]>() ?? [];
            if(outline.Length is <3 or >128||outline.Any(point=>point.Length!=2||!point.All(float.IsFinite)))
                throw new InvalidDataException("可視区画の境界が無効です。");
            foreach(var point in outline)
            {
                if(!city)point[0]-=6016;
                point[1]=-point[1]-(city?0:546);
            }
            zones.Add(new(entry.GetProperty("section").GetInt32(),outline,
                entry.GetProperty("visible").Deserialize<int[]>()??[],city));
        }
        return [..zones];
    }

    public static int ForwardRange(string root)
    {
        var paths=new[]{Path.Combine(root,"W2CMWPublic","W2CMWv2.ini"),Path.Combine(root,"W2CMWv2.ini")};
        var path=paths.FirstOrDefault(File.Exists);
        if(path==null)return 2000;
        bool renderer=false;
        foreach(string line in File.ReadLines(path))
        {
            string field=line.Trim();
            if(field.StartsWith('['))renderer=field.Equals("[Renderer]",StringComparison.OrdinalIgnoreCase);
            if(!renderer)continue;
            var parts=field.Split('=',2,StringSplitOptions.TrimEntries);
            if(parts.Length==2&&parts[0].Equals("ForwardDrawMeters",StringComparison.OrdinalIgnoreCase)&&
               int.TryParse(parts[1].Split(';',2)[0],out int meters)&&meters is >=650 and <=3000)return meters;
        }
        return 2000;
    }
}
