using System.Numerics;
using System.IO.Compression;

namespace ZL;

internal static class CriterionPhysicsExport
{
    private const float CellSize=250;
    private const float CollisionGranularity=500f/32768;

    internal static void WriteAiBundle(Stream output,byte[] data,bool fairhaven)
    {
        const uint aiId=0x6aff441f;
        using var compressed=new MemoryStream();
        if(fairhaven)
        {
            using var zlib=new ZLibStream(compressed,CompressionLevel.Fastest,true);
            zlib.Write(data);
        }
        int size=fairhaven?(int)compressed.Length:data.Length;
        int table=fairhaven?112:48, start=fairhaven?184:128;
        int end=fairhaven?start+size:Align(start+size);
        var bytes=new byte[start];
        using(var stream=new MemoryStream(bytes))
        using(var writer=new BinaryWriter(stream))
        {
            writer.Write("bnd2"u8);
            if(fairhaven){writer.Write((ushort)5);writer.Write((ushort)1);}
            else {writer.Write(3);writer.Write(1);}
            writer.Write(end);writer.Write(1);writer.Write(table);
            writer.Write(start);writer.Write(end);writer.Write(end);writer.Write(end);
            writer.Write(fairhaven?1:8);
            if(fairhaven)
            {
                stream.Position=48;writer.Write(uint.MaxValue);
            }
            stream.Position=table;writer.Write(aiId);
            stream.Position=table+(fairhaven?8:16);writer.Write(data.Length|0x40000000);
            stream.Position=table+(fairhaven?24:32);writer.Write(fairhaven?size:size|0x40000000);
            if(!fairhaven)
            {
                stream.Position=table+52; int packedSize=end-start;
                writer.Write(packedSize);writer.Write(packedSize);writer.Write(packedSize);
            }
            stream.Position=table+(fairhaven?60:68);writer.Write(0x200);
        }
        output.Write(bytes);
        if(fairhaven)compressed.WriteTo(output);
        else output.Write(data);
        if(end-start-size>0)output.Write(new byte[end-start-size]);
    }

    internal static (int Nodes,int Links) WriteAi(Stream output,WorldPhysicsTransfer.Network network,bool fairhaven)
    {
        var nodes=network.Nodes.ToList();
        var adjacency=nodes.Select(_=>new HashSet<int>()).ToList();
        void Connect(int a,int b){adjacency[a].Add(b);adjacency[b].Add(a);}
        foreach(var edge in network.Edges)
        {
            var a=nodes[edge.A];var b=nodes[edge.B];
            float length=Vector3.Distance(a,edge.C1)+Vector3.Distance(edge.C1,edge.C2)+Vector3.Distance(edge.C2,b);
            int parts=Math.Clamp((int)Math.Ceiling(length/32),1,1024), previous=edge.A;
            for(int i=1;i<parts;i++)
            {
                float t=(float)i/parts,s=1-t;
                var point=a*(s*s*s)+edge.C1*(3*t*s*s)+edge.C2*(3*t*t*s)+b*(t*t*t);
                nodes.Add(point);adjacency.Add([]);
                Connect(previous,nodes.Count-1);previous=nodes.Count-1;
            }
            Connect(previous,edge.B);
        }
        int capacity=fairhaven?6:4;
        for(int i=0;i<adjacency.Count;i++)
        {
            while(adjacency[i].Count>capacity)
            {
                var next=adjacency[i].Take(capacity-1).ToArray();
                int id=adjacency.Count;
                var direction=nodes[next[0]]-nodes[i];
                var offset=direction.LengthSquared()>.0001f?Vector3.Normalize(direction)*.05f:Vector3.UnitX*.05f;
                nodes.Add(nodes[i]+offset);adjacency.Add([]);
                foreach(int other in next){adjacency[i].Remove(other);adjacency[other].Remove(i);Connect(id,other);}
                Connect(i,id);
            }
        }
        if(nodes.Count>ushort.MaxValue)throw new InvalidDataException("AIDATA node count exceeds 65,535.");
        float x=nodes.Min(v=>v.X),z=nodes.Min(v=>v.Z);
        int wide=(int)MathF.Floor((nodes.Max(v=>v.X)-x)/CellSize)+1;
        int deep=(int)MathF.Floor((nodes.Max(v=>v.Z)-z)/CellSize)+1;
        if(wide*(long)deep>65535 || nodes.Any(p=>!float.IsFinite(p.X+p.Y+p.Z)))
            throw new InvalidDataException("AIDATA grid bounds are out of range.");
        int Cell(Vector3 p)=>(int)((p.Z-z)/CellSize)*wide+(int)((p.X-x)/CellSize);
        var ordered=Enumerable.Range(0,nodes.Count).OrderBy(i=>Cell(nodes[i])).ToArray();
        var remap=new int[nodes.Count];
        for(int i=0;i<ordered.Length;i++)remap[ordered[i]]=i;
        int start=fairhaven?96:80, grid=Align(start+40*nodes.Count);
        int end=Align(grid+4*wide*deep);
        var raw=new byte[end];
        using var stream=new MemoryStream(raw);
        using var writer=new BinaryWriter(stream);
        void Int(int at,int value){stream.Position=at;writer.Write(value);}
        void Float(int at,float value){stream.Position=at;writer.Write(value);}
        Int(0,fairhaven?16:12);
        Int(fairhaven?0x10:8,start);Int(fairhaven?0x14:0x10,grid);
        Int(0x18,nodes.Count);Int(0x1c,wide);Int(0x20,deep);
        Float(0x24,x);Float(0x28,z);Float(0x2c,CellSize);Float(0x30,CellSize);
        // Auxiliary lane and AI-rule tables are empty. Keep their pointers at the aligned data end.
        Int(fairhaven?0x40:0x38,end);Int(fairhaven?0x44:0x40,end);
        if(fairhaven)Int(0x50,end);
        int cursor=0;
        for(int cell=0;cell<wide*deep;cell++)
        {
            int first=cursor;
            while(cursor<ordered.Length && Cell(nodes[ordered[cursor]])==cell)cursor++;
            stream.Position=grid+cell*4;writer.Write((ushort)(cursor-first));writer.Write((ushort)first);
        }
        for(int i=0;i<ordered.Length;i++)
        {
            int id=ordered[i], offset=start+i*40;
            stream.Position=offset;
            foreach(int neighbor in adjacency[id].Order())writer.Write((ushort)remap[neighbor]);
            var p=nodes[id];
            Float(offset+(fairhaven?12:8),p.X);Float(offset+(fairhaven?16:12),p.Y);Float(offset+(fairhaven?20:16),p.Z);
            var forward=adjacency[id].Count>0?nodes[adjacency[id].First()]-p:Vector3.UnitX;
            var across=new Vector2(-forward.Z,forward.X);
            if(across.LengthSquared()<.00001f)across=Vector2.UnitX;
            across=Vector2.Normalize(across);
            raw[offset+(fairhaven?38:36)]=(byte)adjacency[id].Count;
            if(fairhaven)
            {
                Float(offset+24,across.X*4);Float(offset+32,across.Y*4);
                raw[offset+36]=16;raw[offset+37]=16;
            }
            else
            {
                Float(offset+20,across.X);Float(offset+24,across.Y);
                Float(offset+28,8);Float(offset+32,8);
            }
        }
        output.Write(raw);
        return (nodes.Count,adjacency.Sum(x=>x.Count)/2);
    }

    internal static int WritePolygonSoup(Stream output,StockContacts.Face[] source,bool fairhaven,Func<StockContacts.Face,uint> material)
    {
        static Vector3 Low(StockContacts.Face f)=>Vector3.Min(f.A,Vector3.Min(f.B,f.C));
        static Vector3 High(StockContacts.Face f)=>Vector3.Max(f.A,Vector3.Max(f.B,f.C));
        static Vector3 Grid(StockContacts.Face f)
        {
            var p=Low(f);
            return new(MathF.Floor(p.X/500),MathF.Floor(p.Y/500),MathF.Floor(p.Z/500));
        }
        static IEnumerable<StockContacts.Face> FitCell(StockContacts.Face f)
        {
            var high=High(f)-Grid(f)*500;
            if(high.X<=999.98f&&high.Y<=999.98f&&high.Z<=999.98f)
            {
                yield return f;
                yield break;
            }
            float ab=Vector3.DistanceSquared(f.A,f.B),bc=Vector3.DistanceSquared(f.B,f.C),ca=Vector3.DistanceSquared(f.C,f.A);
            var (a,b,c)=ab>=bc&&ab>=ca?(f.A,f.B,f.C):bc>=ca?(f.B,f.C,f.A):(f.C,f.A,f.B);
            var midpoint=(a+b)/2;
            foreach(var child in FitCell(f with { A=a,B=midpoint,C=c }))yield return child;
            foreach(var child in FitCell(f with { A=midpoint,B=b,C=c }))yield return child;
        }
        var groups=source.SelectMany(FitCell).GroupBy(Grid)
            .SelectMany(g=>g.Chunk(80).Select(rows=>(Origin:g.Key,Faces:rows))).ToArray();
        int pointerSize=fairhaven?4:8, first=fairhaven?48:64;
        int boxes=Align(first+pointerSize*groups.Length);
        int head=Align(boxes+112*((groups.Length+3)/4));
        using var stream=new MemoryStream();
        using var writer=new BinaryWriter(stream);
        void Vector(Vector3 v){writer.Write(v.X);writer.Write(v.Y);writer.Write(v.Z);writer.Write(0f);}
        void Pointer(int value){if(fairhaven)writer.Write(value);else writer.Write((long)value);}
        void Sbyte(float value)=>writer.Write(checked((sbyte)value));
        void Position(Vector3 v,Vector3 origin)
        {
            var p=(v-origin*500)/CollisionGranularity;
            if(p.X<-.01f||p.Y<-.01f||p.Z<-.01f||p.X>65535||p.Y>65535||p.Z>65535)
                throw new InvalidDataException("A collision triangle exceeds a PolygonSoup quantization cell.");
            writer.Write((ushort)Math.Max(0,MathF.Round(p.X)));
            writer.Write((ushort)Math.Max(0,MathF.Round(p.Y)));
            writer.Write((ushort)Math.Max(0,MathF.Round(p.Z)));
        }
        if(source.Length==0)return 0;
        Vector(source.Select(Low).Aggregate(Vector3.Min));Vector(source.Select(High).Aggregate(Vector3.Max));
        Pointer(first);Pointer(boxes);writer.Write(groups.Length);int endWord=(int)stream.Position;writer.Write(0);
        for(int i=0;i<groups.Length;i++)
        {
            var (origin,faces)=groups[i];
            stream.Position=first+i*pointerSize;Pointer(head);
            var lo=faces.Select(Low).Aggregate(Vector3.Min);var hi=faces.Select(High).Aggregate(Vector3.Max);
            for(int axis=0;axis<3;axis++)
            {
                stream.Position=boxes+(i/4)*112+(i%4)*4+axis*16;writer.Write(lo[axis]);
                stream.Position+=44;writer.Write(hi[axis]);
            }
            stream.Position=boxes+(i/4)*112+(i%4)*4+96;writer.Write(1);
            int vertices=head+(fairhaven?16:32), polygons=Align(vertices+faces.Length*18), end=Align(polygons+faces.Length*12);
            stream.Position=head;Pointer(polygons);Pointer(vertices);writer.Write(checked((ushort)(end-head)));
            Sbyte(origin.X);Sbyte(origin.Y);Sbyte(origin.Z);writer.Write((byte)0);
            writer.Write((byte)faces.Length);writer.Write((byte)(faces.Length*3));
            stream.Position=vertices;
            foreach(var face in faces){Position(face.A,origin);Position(face.B,origin);Position(face.C,origin);}
            stream.Position=polygons;
            for(int j=0;j<faces.Length;j++)
            {
                writer.Write(material(faces[j]));writer.Write((byte)(j*3));writer.Write((byte)(j*3+1));
                writer.Write((byte)(j*3+2));writer.Write((byte)255);writer.Write(0u);
            }
            head=end;
        }
        stream.SetLength(head);stream.Position=endWord;writer.Write(head);stream.Position=0;stream.CopyTo(output);
        return groups.Sum(g=>g.Faces.Length);
    }

    private static int Align(int value)=>checked((value+15)&~15);
}
