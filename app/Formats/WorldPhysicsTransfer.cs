using System.IO.Compression;
using System.Numerics;
using System.Text.Json;

namespace ZL;

internal static class WorldPhysicsTransfer
{
    internal record Placement(float[] Position,float[] Pivot,float Rotation=0,float Scale=1)
    {
        public Matrix4x4 Matrix()
        {
            if(Position is not { Length:3 } || Pivot is not { Length:3 } || Position.Concat(Pivot).Any(v=>!float.IsFinite(v) || Math.Abs(v)>50000) ||
                !float.IsFinite(Rotation) || !float.IsFinite(Scale) || Scale is <.05f or >20)
                throw new InvalidDataException("Invalid transfer placement.");
            return Matrix4x4.CreateTranslation(-Point(Pivot))*Matrix4x4.CreateScale(Scale)*
                Matrix4x4.CreateRotationY(Rotation)*Matrix4x4.CreateTranslation(Point(Position));
        }
    }
    internal record Window(float[] Center,float Radius)
    {
        public bool Contains(Vector3 p) =>
            MathF.Abs(p.X-Center[0])<=Radius && MathF.Abs(p.Z-Center[2])<=Radius;
        public void Validate()
        {
            if(Center is not { Length:3 }||Center.Any(v=>!float.IsFinite(v))||!(Radius is >=30 and <=480))
                throw new InvalidDataException("Invalid transfer area.");
        }
    }

    internal sealed record Network(List<Vector3> Nodes,List<Edge> Edges,List<NativeGraph.RoadProfile?>? Profiles=null);
    internal record Edge(int A,int B,Vector3 C1,Vector3 C2,int Flags);
    private sealed record Surface(string Name, uint Tag, string[] Aliases);
    private static readonly Surface[] surfaces=[
        new("asphalt",0x00010003,["asphalt_no_leaves","asphalt_leaves","tarmac","road"]),
        new("concrete",0x0000c001,["cement","sidewalk","concrete_driveable","stone","ground"]),
        new("cobblestone",0x00002001,["cobble","cobblestones"]),
        new("dirt",0x0000e001,["gravel","mud","soil"]),
        new("grass",0x00008001,["grass_no_leaves","grass_shoulder","golf_green","golf_rough","golf_fairway"]),
        new("metal",0x0000a001,["metal_grate","metal_grating"]),
        new("sand",0x0000c001,["beach"]),
        new("water",0x00000001,["standing_water"]),
        new("wood",0x0000e001,[]),
        new("wall",0,[])
    ];
    private static readonly Dictionary<uint,Surface> blackBoxSurfaces=surfaces.SelectMany(s=>s.Aliases.Prepend(s.Name)
        .Select(n=>(Hash:BlackBoxSurfaceHash(n),Surface:s))).GroupBy(x=>x.Hash).ToDictionary(g=>g.Key,g=>g.First().Surface);
    private static readonly Dictionary<uint,uint> stockTags=new()
    {
        [0x6CA26F9B]=0xC001,[0x19DB2F1E]=0x00010003,[0x35187254]=0x00040003,[0x772FB736]=0x8001,
        [0xC1C577D6]=0xE001,[0x52E42012]=0xE001,[0x3830BABB]=0x2001,[0x02FC0FC9]=0xC001,
        [0x58EC09DD]=0x8001,[0xBA404853]=0xA001,[0xD929E923]=0xE001,[0xA3840311]=0x8001,
        [0x3E25CAAB]=0x8001,[0x1A20E734]=0x8001,[0x999ACD78]=0xC001,[0x1D5F6D70]=0xC001,
        [0x121453E7]=0xA001
    };

    internal static uint BlackBoxSurfaceHash(string name)
    {
        uint hash=uint.MaxValue;
        foreach(char c in name.ToUpperInvariant()) hash=unchecked(hash*33+c);
        return hash;
    }
    internal static Vector3 Point(float[] v)=>new(v[0],v[1],v[2]);
    private static float[] Coordinates(Vector3 v)=>[v.X,v.Y,v.Z];
    private static string BlackBoxSurface(StockContacts.Face face)
    {
        if(face.Wall) return "wall";
        ushort tag=(ushort)face.Surface;
        if((tag&0x1fff)==3) return "asphalt";
        return (tag&0xe001) switch {
            0xa001=>"metal",0x8001=>"grass",0xe001=>"dirt",0x2001=>"cobblestone",_=>"concrete"
        };
    }

    private static Network ReadNetwork(NativeGraph source,Matrix4x4 transform,Window? area)
    {
        var nodes=source.Nodes.Select(p=>Vector3.Transform(Point(p),transform)).ToList();
        var links=new List<Edge>(source.Edges.Count);
        foreach(var (edge,index) in source.Edges.Select((edge,i)=>(edge,i)))
        {
            int a=edge[0],b=edge[1];
            if(area!=null&&(!area.Contains(Point(source.Nodes[a]))||!area.Contains(Point(source.Nodes[b]))))continue;
            var p=nodes[a];var q=nodes[b];
            if(Vector3.DistanceSquared(p,q)<.00001f) continue;
            var native=source.Links.Count>index?source.Links[index]:null;
            var c1=native?.c1 is {} h1?Vector3.Transform(Point(h1),transform):Vector3.Lerp(p,q,1f/3);
            var c2=native?.c2 is {} h2?Vector3.Transform(Point(h2),transform):Vector3.Lerp(p,q,2f/3);
            links.Add(new(a,b,c1,c2,native?.flags??0));
        }
        if(area==null)return new(nodes,links);
        var selected=links.SelectMany(e=>new[]{e.A,e.B}).Distinct().Order().ToArray();
        var remap=selected.Select((id,i)=>(id,i)).ToDictionary(pair=>pair.id,pair=>pair.i);
        return new(selected.Select(i=>nodes[i]).ToList(),links.Select(e=>e with { A=remap[e.A],B=remap[e.B] }).ToList());
    }

    private static IEnumerable<StockContacts.Face> ReadFaces(MwWorld world,Matrix4x4 transform,Window? area)
    {
        Vector3 Move(Vector3 v)=>Vector3.Transform(v,transform);
        foreach(var face in world.TransferContacts().SelectMany(p=>p))
            if(area==null||area.Contains((face.A+face.B+face.C)/3))
                yield return face with { A=Move(face.A),B=Move(face.B),C=Move(face.C) };
    }

    internal static object Write(string destination,MwWorld world,NativeGraph source,string target,
        Placement placement,string? blackBoxLayout,Window? area=null)
    {
        bool addon=target=="mw-w2c";
        bool mw=target=="mw"||addon;
        if(mw==!world.IsCriterion || !world.HasTransferContacts || (!mw && target is not ("hpr" or "mw2012")))
            throw new InvalidDataException("Select a source world with native contacts and roads and a target from the other engine.");
        var matrix=placement.Matrix();
        area?.Validate();
        if(addon&&area==null)throw new InvalidDataException("Select an area for the W2C collision Addon.");
        var criterion=world.TransferTraffic;
        if(mw&&criterion==null)throw new InvalidDataException("Criterion TRAFFIC.BNDL is required to transfer lane widths and directions.");
        var traffic=mw?CriterionCarp.Convert(criterion!,source,matrix,area):null;
        var network=traffic?.Roads??ReadNetwork(source,matrix,area);
        if(network.Edges.Count==0)throw new InvalidDataException("The transfer has no connected road links.");
        byte[]? layout=null;
        InstalledWorld? baseWorld=null;
        if(mw)
        {
            if(addon)
            {
                var root=Path.GetDirectoryName(Path.GetDirectoryName(blackBoxLayout)) ??
                    throw new InvalidDataException("Select W2CMWPublic/installation.json.");
                baseWorld=new InstalledWorld(root);
                if(!Path.GetFullPath(blackBoxLayout!).Equals(baseWorld.Installation,StringComparison.OrdinalIgnoreCase))
                    throw new InvalidDataException("Select W2CMWPublic/installation.json.");
                blackBoxLayout=Path.Combine(root,"TRACKS","L2RA.BUN");
            }
            if(!string.Equals(Path.GetFileName(blackBoxLayout),"L2RA.BUN",StringComparison.OrdinalIgnoreCase))
                throw new InvalidDataException("Select a Most Wanted (2005) L2RA.BUN.");
            var original=Files.ReadFile(blackBoxLayout!,32<<20);
            var native=NativeGraph.Read(original,"L2RA.BUN");
            layout=native.AppendTransfer(original,network);
            var result=NativeGraph.Read(layout,"L2RA.BUN");
            if(result.Edges.Count!=native.Edges.Count+network.Edges.Count)
                throw new InvalidDataException("The generated CARP link count is invalid.");
        }
        int faceCount=0, routeNodes=network.Nodes.Count, routeLinks=network.Edges.Count, mappedToDefault=0;
        Files.Atomic(destination,output=>
        {
            using var zip=new ZipArchive(output,ZipArchiveMode.Create,true);
            using(var file=zip.CreateEntry("road-network.json",CompressionLevel.Fastest).Open())
                JsonSerializer.Serialize(file,new {
                    nodes=network.Nodes.Select(Coordinates),
                    links=network.Edges.Select(e=>new {a=e.A,b=e.B,c1=Coordinates(e.C1),c2=Coordinates(e.C2),flags=e.Flags}),
                    profiles=network.Profiles
                });
            if(traffic!=null)
            {
                using(var laneLinks=zip.CreateEntry("criterion-traffic-links.json",CompressionLevel.Fastest).Open())
                    JsonSerializer.Serialize(laneLinks,traffic.Bindings);
                using var ai=zip.CreateEntry("criterion-ai-network.json",CompressionLevel.Fastest).Open();
                var originalAi=ReadNetwork(source,matrix,area);
                JsonSerializer.Serialize(ai,new {nodes=originalAi.Nodes.Select(Coordinates),
                    links=originalAi.Edges.Select(e=>new[]{e.A,e.B})});
            }
            var faces=ReadFaces(world,matrix,area);
            if(mw)
            {
                using(var file=zip.CreateEntry("TRACKS/L2RA.BUN",CompressionLevel.Fastest).Open())
                    file.Write(layout!);
                if(baseWorld!=null)
                {
                    var valid=faces.Where(f=>Vector3.Cross(f.B-f.A,f.C-f.A).LengthSquared()>1e-6f);
                    var groups=valid.GroupBy(f=>f.Wall?"wall":BlackBoxSurface(f)=="metal"?"metal":"asphalt");
                    var contacts=groups.Select(g=>new ExportContacts(g.Key=="wall"?"wall":"floor",
                        g.SelectMany(f=>new[]{Coordinates(f.A),Coordinates(f.B),Coordinates(f.C)}).ToArray(),g.Key)).ToArray();
                    faceCount=contacts.Sum(g=>g.Triangles.Length/3);
                    using var collision=zip.CreateEntry("W2CMWPublic/AddOns/collision.json",CompressionLevel.Fastest).Open();
                    JsonSerializer.Serialize(collision,GameExport.BuildW2cContactAddon(baseWorld,contacts,[]));
                }
                else
                {
                    using var collision=zip.CreateEntry("collision.wmc",CompressionLevel.Fastest).Open();
                    faceCount=WriteWmc(collision,faces);
                }
            }
            else
            {
                bool fairhaven=target=="mw2012";
                using(var ai=new MemoryStream())
                {
                    (routeNodes,routeLinks)=CriterionPhysicsExport.WriteAi(ai,network,fairhaven);
                    using var bundle=zip.CreateEntry("AI/AIDATA.BNDL",CompressionLevel.Fastest).Open();
                    CriterionPhysicsExport.WriteAiBundle(bundle,ai.ToArray(),fairhaven);
                }
                int page=0;
                foreach(var group in faces.Chunk(7000))
                {
                    using var file=zip.CreateEntry($"PolygonSoup/page-{page++:D4}.dat",CompressionLevel.Fastest).Open();
                    uint Material(StockContacts.Face face)
                    {
                        if(face.Wall)return 0;
                        if(stockTags.TryGetValue(face.Surface,out var nativeTag))return nativeTag;
                        if(world.Source.Ug2 && face.Surface==1)return 0x00010003;
                        if(blackBoxSurfaces.TryGetValue(face.Surface,out var found))return found.Tag;
                        mappedToDefault++;
                        return 0x0000c001;
                    }
                    faceCount+=CriterionPhysicsExport.WritePolygonSoup(file,group,fairhaven,Material);
                }
            }
            if(faceCount==0)throw new InvalidDataException("The source has no native collision faces.");
            using var manifest=zip.CreateEntry("transfer.json").Open();
            JsonSerializer.Serialize(manifest,new {
                schema=1,target,source=source.Game,placement,collisionFaces=faceCount,routeNodes,routeLinks,
                mappedToDefault,area,collisionFormat=addon?"W2C Addon":mw?"WMC1":"PolygonSoupList",roadFormat=mw?"CARP":"AIDATA",
                payload=addon?"CARP layout and installed W2C collision Addon":
                    mw?"CARP layout and loader collision input":"PolygonSoup resources and AIDATA nodes and grid",
                nativeTrafficLanes=traffic?.Bindings.Count,
                directedJunctionLinks=traffic?.JunctionLinks,
                auxiliaryAiLinks=traffic?.AuxiliaryLinks,
                laneTurnReference=traffic==null?null:"criterion-traffic-links.json",
                aiExtras=mw?"CARP junctions represent lane-group transitions. The original per-lane permissions are included separately.":
                    "AI intersections, native lane rules and event data require target-specific authoring."
            });
        });
        return new { collisionFaces=faceCount,routeNodes,routeLinks,mappedToDefault,nativeTrafficLanes=traffic?.Bindings.Count,
            directedJunctionLinks=traffic?.JunctionLinks,auxiliaryAiLinks=traffic?.AuxiliaryLinks };
    }

    private readonly record struct CollisionNode(Vector3 Low,Vector3 High,int A,uint B);

    internal static int WriteWmc(Stream output,IEnumerable<StockContacts.Face> source)
    {
        // MW physics uses Z,Y,X. The axis exchange reverses the winding.
        static Vector3 Physics(Vector3 p)=>new(p.Z,p.Y,p.X);
        var faces=source.Select(f=>f with { A=Physics(f.A), B=Physics(f.C), C=Physics(f.B) }).ToArray();
        if(faces.Length is <1 or >4000000)throw new InvalidDataException("WMC collision face count is out of range.");
        if(faces.Any(f=>!InBounds(f.A)||!InBounds(f.B)||!InBounds(f.C)))
            throw new InvalidDataException("WMC collision coordinates are out of range.");
        static bool InBounds(Vector3 v)=>float.IsFinite(v.X+v.Y+v.Z)&&Vector3.Abs(v).X<=100000&&
            Vector3.Abs(v).Y<=100000&&Vector3.Abs(v).Z<=100000;
        var tree=new List<CollisionNode>();
        var axes=Enumerable.Range(0,3).Select(axis=>Comparer<StockContacts.Face>.Create((a,b)=>
            (a.A[axis]+a.B[axis]+a.C[axis]).CompareTo(b.A[axis]+b.B[axis]+b.C[axis]))).ToArray();
        int Build(int start,int count)
        {
            Vector3 low=new(float.PositiveInfinity), high=new(float.NegativeInfinity);
            foreach(var face in faces.AsSpan(start,count))
            {
                low=Vector3.Min(low,Vector3.Min(face.A,Vector3.Min(face.B,face.C)));
                high=Vector3.Max(high,Vector3.Max(face.A,Vector3.Max(face.B,face.C)));
            }
            int slot=tree.Count; tree.Add(default);
            if(count<=16)tree[slot]=new(low,high,start,0x80000000u|(uint)count);
            else
            {
                var size=high-low;
                int axis=size.X>=size.Y&&size.X>=size.Z?0:size.Y>=size.Z?1:2;
                Array.Sort(faces,start,count,axes[axis]);
                int middle=count/2, left=Build(start,middle),right=Build(start+middle,count-middle);
                tree[slot]=new(low,high,left,(uint)right);
            }
            return slot;
        }
        Build(0,faces.Length);
        string[] names=["asphalt","concrete","cobblestone","dirt","grass","metal","wall"];
        using var writer=new BinaryWriter(output,System.Text.Encoding.UTF8,true);
        writer.Write("WMC1"u8);writer.Write(1);writer.Write(faces.Length);writer.Write(tree.Count);writer.Write(names.Length);
        foreach(string name in names)
        {
            var buffer=new byte[80];
            System.Text.Encoding.ASCII.GetBytes(name,buffer);
            writer.Write(buffer);
        }
        void Vector(Vector3 p){writer.Write(p.X);writer.Write(p.Y);writer.Write(p.Z);}
        foreach(var item in tree){Vector(item.Low);Vector(item.High);writer.Write(item.A);writer.Write(item.B);}
        foreach(var f in faces)
        {
            Vector(f.A);Vector(f.B);Vector(f.C);writer.Write(Array.IndexOf(names,BlackBoxSurface(f)));writer.Write(f.Wall?1:0);
        }
        return faces.Length;
    }
}
