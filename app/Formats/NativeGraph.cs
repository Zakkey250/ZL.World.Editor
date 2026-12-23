using System.Buffers.Binary;
using System.Text.Json;

namespace ZL;

internal sealed partial class NativeGraph
{
    public required string Game { get; init; }
    public bool IsRoutes => Game == "Underground 2";
    public bool ReadOnly { get; init; }
    public List<float[]> Nodes { get; } = new();
    public List<int[]> Edges { get; } = new();
    public List<int> Speeds { get; } = new();
    public record RoadLink(float[]? c1, float[]? c2, int flags, float length, int road);
    public record Lane(int type, float width, float offset);
    public record RoadProfile(int middle, Lane[] lanes);
    public List<RoadLink> Links { get; } = [];
    public List<int> NodeProfiles { get; } = [];
    public List<RoadProfile> Profiles { get; } = [];
    private readonly Dictionary<uint,(int header,int start,int count,int size)> tables = new();
    private readonly List<int> linkOffsets = [];
    private int carpStart, carpEnd;
    private (int header,int start,int count,int bytes)? gridCells;
    public record TrafficZone(uint pattern,float[][] ring);
    public List<TrafficZone> TrafficZones { get; }=[];
    private readonly List<int> trafficOffsets=[];
    public List<float[][]> RouteLanes { get; }=[];
    public List<uint> RouteFlags { get; }=[];
    public List<int[]> RouteSplices { get; }=[];
    private readonly Dictionary<int,(int start,int count)> routes=[];
    private const uint RoutePermissionMask=(1<<11)|(1<<18)|(15<<25);
    private readonly List<int> offsets = new();
    public object View => CreateView();
    internal object CreateView(CriterionTraffic.PreviewLane[]? criterionTraffic=null) =>
        new { game=Game, readOnly=ReadOnly, nodes=Nodes, edges=Edges, speeds=Speeds, links=Links,
            nodeProfiles=NodeProfiles, profiles=Profiles, trafficZones=TrafficZones, routeLanes=RouteLanes,
            routeFlags=RouteFlags, routeSplices=RouteSplices, criterionTraffic };

    private static int I32(byte[] b, int at) => BinaryPrimitives.ReadInt32LittleEndian(b.AsSpan(at));
    private static ushort U16(byte[] b, int at) => BinaryPrimitives.ReadUInt16LittleEndian(b.AsSpan(at));
    private static float F32(byte[] b, int at) => BitConverter.ToSingle(b, at);
    private static void Check(bool ok) { if (!ok) throw new InvalidDataException("未対応または破損した道路ネットワークです。"); }

    private void Add(int offset, float x, float y, float z)
    {
        Check(float.IsFinite(x) && float.IsFinite(y) && float.IsFinite(z));
        offsets.Add(offset);
        Nodes.Add([x, y, z]);
    }

    public static NativeGraph ReadWorldMap(byte[] data, bool united = false) =>
        Read(data,"L5RA.BUN",united ? "NFS World · United" : "NFS World",true);

    public NativeGraph MainComponent()
    {
        var adjacent=Enumerable.Range(0,Nodes.Count).Select(_=>new List<int>()).ToArray();
        foreach(var edge in Edges)
        {
            adjacent[edge[0]].Add(edge[1]);
            adjacent[edge[1]].Add(edge[0]);
        }
        var visited=new bool[Nodes.Count];
        var largest=new List<int>();
        for(int root=0;root<Nodes.Count;root++)
        {
            if(visited[root] || adjacent[root].Count==0) continue;
            var component=new List<int> { root };
            visited[root]=true;
            for(int i=0;i<component.Count;i++)
            foreach(int node in adjacent[component[i]])
            {
                if(visited[node]) continue;
                visited[node]=true;
                component.Add(node);
            }
            if(component.Count>largest.Count) largest=component;
        }
        var result=new NativeGraph { Game=Game, ReadOnly=true };
        var remap=new Dictionary<int,int>(largest.Count);
        foreach(int node in largest)
        {
            remap.Add(node,result.Nodes.Count);
            result.Nodes.Add(Nodes[node]);
            if(NodeProfiles.Count>node) result.NodeProfiles.Add(NodeProfiles[node]);
        }
        for(int i=0;i<Edges.Count;i++)
        {
            var edge=Edges[i];
            if(!remap.TryGetValue(edge[0],out int a) || !remap.TryGetValue(edge[1],out int b)) continue;
            result.Edges.Add([a,b]);
            if(Links.Count>i) result.Links.Add(Links[i]);
        }
        result.Profiles.AddRange(Profiles);
        return result;
    }

    public static NativeGraph Read(byte[] data, string name, string? gameOverride = null, bool worldMap = false)
    {
        var file = Path.GetFileName(name).ToUpperInvariant().Replace(".EDITED.BUN", ".BUN");
        var game = file switch {
            "L2RA.BUN" => "Most Wanted", "L5RA.BUN" or "L5RB.BUN" => "Carbon",
            "L8R_MW2.BUN" => "Undercover", _ when file.StartsWith("ROUTES") && file.EndsWith(".BIN") => "Underground 2",
            _ => throw new InvalidDataException("MW は L2RA、Carbon は L5RA/B、Undercover は L8R_MW2、UG2 は ROUTES 内の Routes*.bin を指定してください。")
        };
        var graph = new NativeGraph { Game = gameOverride ?? game, ReadOnly = worldMap };
        int signposts=0,signpostSize=0;
        for (int at = 0; at < data.Length;)
        {
            Check(data.Length - at >= 8);
            int id = I32(data, at), size = I32(data, at + 4);
            at += 8;
            Check(size >= 0 && size <= data.Length - at);
            if (id == 0x3B800 && !graph.IsRoutes) graph.ReadCarp(data, at, at + size);
            if (id == 0x34121 && graph.IsRoutes) graph.ReadRoutes(data, at, at + size);
            if (id == 0x34122 && graph.IsRoutes){signposts=at;signpostSize=size;}
            if (id == unchecked((int)0x80034147)&&!graph.IsRoutes)graph.ReadTrafficZones(data,at,at+size);
            at += size;
        }
        Check(graph.Nodes.Count > 0 && graph.Edges.Count > 0);
        if(graph.IsRoutes)graph.ReadRouteSplices(data,signposts,signpostSize);
        else graph.ReadProfiles(data);
        return graph;
    }

    private void ReadCarp(byte[] b, int start, int end)
    {
        carpStart=start;carpEnd=end;
        int marker = start;
        while (marker + 4 <= Math.Min(end, start + 128) && I32(b, marker) != 0x43415250) marker++;
        Check(marker + 16 <= end && I32(b, marker) == 0x43415250 && Nodes.Count == 0);
        int nodeStart = 0, nodeCount = 0, edgeStart = 0, edgeCount = 0;
        int edgeStride=22;
        bool terminated = false;
        for (int t = marker + 16; t + 16 <= Math.Min(end, marker + 4096); t += 16)
        {
            int tag = I32(b, t);
            if (tag == unchecked((int)0xAAAAAAAA)) { terminated = true; break; }
            if(tag==0x4347636e)
            {
                int bytes=I32(b,t+4)>>8,cellCount=I32(b,t+8),startAt=t+I32(b,t+12);
                if(bytes>0&&cellCount>0&&startAt>=t+16&&(long)startAt+bytes<=end)gridCells=(t,startAt,cellCount,bytes);
            }
            if (tag == 0x524E7367 && ReadOnly && (long)I32(b,t+8) * 24 == I32(b,t+4) >> 8)
                edgeStride = 24;
            int stride = tag switch { 0x524E6E64 => 32, 0x524E7367 => edgeStride, 0x524E7066 => 64, 0x524E7264 => 8, 0x524E6864 => 14, 0x43477264 => 36, _ => 0 };
            if (stride == 0||tag==0x43477264&&((I32(b,t+4)>>8)!=36)) continue;
            int count = I32(b,t+8), packed = I32(b,t+4), offset = I32(b,t+12);
            Check(count is > 0 and <= 65535 && (packed & 255) == 2 && packed >> 8 == count * stride);
            Check(offset >= 16 && (long)t + offset + count * stride <= end);
            tables[(uint)tag]=(t,t+offset,count,stride);
            if (stride == 32) { Check(nodeCount == 0); nodeStart = t + offset; nodeCount = count; }
            if (tag == 0x524E7367) { Check(edgeCount == 0); edgeStart = t + offset; edgeCount = count; }
        }
        Check(terminated && nodeCount > 0 && edgeCount > 0);
        for (int i = 0; i < nodeCount; i++)
        {
            int n = nodeStart + i * 32;
            Check(U16(b, n+12) == i);
            Add(n, F32(b,n+8), F32(b,n+4), F32(b,n));
            NodeProfiles.Add((short)U16(b,n+14));
        }
        for (int i = 0; i < edgeCount; i++)
        {
            int e = edgeStart + i * edgeStride, a = U16(b,e), c = U16(b,e+2),extra=edgeStride-22;
            Check(a < nodeCount && c < nodeCount && U16(b,e+8) == i);
            Edges.Add([a,c]);
            int flags=U16(b,e+10+extra);
            float[] Handle(int node,int lengthAt,int directionAt)
            {
                var p=Nodes[node];
                float length=U16(b,lengthAt)*(500f/65535)/127f;
                return [p[0]+(sbyte)b[directionAt+2]*length,p[1]+(sbyte)b[directionAt+1]*length,p[2]+(sbyte)b[directionAt]*length];
            }
            Links.Add(new((flags&256)!=0?Handle(a,e+14+extra,e+19+extra):null,
                (flags&256)!=0?Handle(c,e+12+extra,e+16+extra):null,flags,U16(b,e+4)*(1000f/65535),(short)U16(b,e+6)));
            linkOffsets.Add(e);
        }
    }

    private void ReadProfiles(byte[] b)
    {
        if (!tables.TryGetValue(0x524E7066,out var table)) return;
        static float Units(uint value) => ((int)(value<<18)>>18)*(100f/8191);
        for(int i=0;i<table.count;i++)
        {
            int p=table.start+i*64, count=Math.Min((int)b[p],15);
            var lanes=new Lane[count];
            for(int k=0;k<count;k++)
            {
                uint packed=(uint)I32(b,p+4+k*4);
                lanes[k]=new((int)(packed&15),Units(packed>>4),Units(packed>>18));
            }
            Profiles.Add(new(Math.Min(b[p+1],count),lanes));
        }
    }

    private void ReadTrafficZones(byte[] data,int start,int end)
    {
        for(int at=start;at+8<=end;)
        {
            int id=I32(data,at),size=I32(data,at+4);at+=8;
            if(size<0||size>end-at)break;
            if(id==0x3414a)
                for(int p=at;p+68<=at+size;)
                {
                    int count=U16(data,p+64),length=U16(data,p+66);
                    if(count<3||68+count*8!=length||length>at+size-p)break;
                    if(I32(data,p)==9)
                    {
                        var ring=new float[count][];
                        for(int i=0;i<count;i++)ring[i]=[F32(data,p+68+i*8),0,-F32(data,p+72+i*8)];
                        if(ring.All(v=>v.All(float.IsFinite)))
                        {trafficOffsets.Add(p+48);TrafficZones.Add(new(unchecked((uint)I32(data,p+48)),ring));}
                    }
                    p+=length;
                }
            at+=size;
        }
    }

    private void ReadRoutes(byte[] b, int at, int end)
    {
        while (at < end)
        {
            Check(end-at >= 140);
            int count = U16(b,at+52);
            Check(count == U16(b,at+54) && count <= (end-at-140)/56);
            routes[U16(b,at+10)]=(Nodes.Count,count);
            at += 140;
            for (int i = 0; i < count; i++, at += 56)
            {
                if (i > 0) Edges.Add([Nodes.Count-1,Nodes.Count]);
                Add(at, F32(b,at), (short)U16(b,at+18)/8f, -F32(b,at+4));
                Speeds.Add(b[at+44]);
                RouteFlags.Add(unchecked((uint)I32(b,at+12)));
                float width=Math.Max(U16(b,at+20),U16(b,at+22))/256f;
                var lanes=new List<float>[2]{new(),new()};
                for(int lane=0;lane<8;lane++){
                    bool back=lane>=4;int offset=(sbyte)b[at+36+lane];
                    if(offset==-1)continue;
                    lanes[back?0:1].Add(offset*width/128*(back?-1:1));
                }
                RouteLanes.Add([..lanes.Select(list=>list.ToArray())]);
            }
        }
    }

    private void ReadRouteSplices(byte[] data,int start,int size)
    {
        if(size<4||(size-4)%32!=0)return;
        for(int p=start+4;p+32<=start+size;p+=32)
        {
            int to=U16(data,p+4),from=U16(data,p+6),slot=(p-start-4)/32;
            if(!routes.TryGetValue(U16(data,p+8),out var target)||to>=target.count||
               !routes.TryGetValue(U16(data,p+10),out var origin)||from>=origin.count)continue;
            from+=origin.start;to+=target.start;
            if(U16(data,offsets[from]+28)!=slot&&U16(data,offsets[from]+30)!=slot)continue;
            int flags=I32(data,p+12),direction=(flags&(1<<18))==0?1:-1;
            RouteSplices.Add([from,to,direction,(flags&(1<<23))==0?direction:-direction,(flags>>12)&15]);
        }
    }

    public byte[] Apply(byte[] original, JsonElement edits)
    {
        if(ReadOnly)throw new InvalidOperationException("この道路網はマップ表示用です。");
        var copy = (byte[])original.Clone();
        foreach (var entry in edits.EnumerateObject())
        {
            Check(int.TryParse(entry.Name, out int index) && index >= 0 && index < offsets.Count);
            int at = offsets[index];
            if (IsRoutes) { copy[at+44] = entry.Value.GetByte(); continue; }
            float[] p = entry.Value.Deserialize<float[]>() ?? [];
            Check(p.Length == 3 && p.All(float.IsFinite));
            BitConverter.TryWriteBytes(copy.AsSpan(at), p[2]);
            BitConverter.TryWriteBytes(copy.AsSpan(at+4), p[1]);
            BitConverter.TryWriteBytes(copy.AsSpan(at+8), p[0]);
        }
        return copy;
    }
}
