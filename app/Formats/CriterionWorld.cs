using System.Collections.Concurrent;
using System.Numerics;
using System.Security.Cryptography;
using System.Text;
using static ZL.CriterionBundle;

namespace ZL;

internal sealed class CriterionWorld
{
    // Seacrest's shared grey boundary atlas is used by the coarse world panels.
    private const uint SeacrestBoundaryTexture=0xc0484f4a;
    private sealed record Instance(uint Model, Matrix4x4 Transform, bool Backdrop, int DetailSection);
    private sealed record Section(int Id, CriterionBundle Bundle, List<Instance> Instances, Vector3 Min, Vector3 Max, float[][] Outline);
    private sealed record Attribute(int Format, int Offset, int Stride);
    private sealed record Shader(string Name, Attribute Position, Attribute? Uv, Attribute? SecondUv, Attribute? LineUv, string[] Samplers);
    private enum Opacity : uint { Opaque=1, Cutout=2, Blend=3 }
    private readonly record struct SurfaceMaps(uint Second,uint Third,uint Mask,Vector3 RepeatU,Vector3 RepeatV);
    private sealed record Material(Shader Shader,uint Texture,uint LineTexture,uint DecalTexture,Opacity Opacity,
        SurfaceMaps Maps,Vector2 RoadRepeat,float BaseRepeatV,bool TerrainWorldUv,bool Plot);
    private readonly record struct Vertex(Vector3 Position, Vector2 Uv, Vector2 Extra=default);
    private sealed record Mesh(uint Texture, MwWorld.Layer Layer, Vertex[] Vertices, int[] Indices,Opacity Opacity,
        SurfaceMaps Maps=default, string ShaderName="");
    private sealed record Batch(List<Vertex> Vertices, List<uint> Indices)
    {
        public Batch() : this([],[]) {}
        public List<MwWorld.SceneryLayerRun> Runs {get;}=[];
    }

    private sealed class Reader : IDisposable
    {
        private readonly Dictionary<CriterionBundle,FileStream> files = [];
        public byte[] Read(Resource resource,int slot = 0)
        {
            if (!files.TryGetValue(resource.Bundle,out var file))
                files.Add(resource.Bundle,file=File.OpenRead(resource.Bundle.Path));
            return resource.Read(file,slot);
        }
        public void Dispose() { foreach (var file in files.Values) file.Dispose(); }
    }

    private readonly Dictionary<int,Section> sections = [];
    private readonly Dictionary<(uint,uint),Resource> shared = [];
    private readonly Dictionary<(uint,uint),Resource> global = [];
    private readonly Dictionary<uint,Resource> textures = [];
    internal IEnumerable<uint> TextureIds=>textures.Keys;
    private readonly ConcurrentDictionary<uint,Shader> shaders = new();
    private readonly List<float[][]> roads = [];
    private readonly List<(int Id, Resource Resource)> collision = [];
    private readonly bool fairhaven;
    public int SectionCount => sections.Count;
    public NativeGraph? Routes { get; }
    private readonly Lazy<CriterionTraffic?> traffic;
    internal CriterionTraffic? Traffic => traffic.Value;
    internal object? RouteView
    {
        get
        {
            CriterionTraffic.PreviewLane[] lanes;
            try { lanes=Traffic?.Preview()??[]; }
            catch(InvalidDataException) { lanes=[]; }
            var graph=Routes;
            if(graph==null && lanes.Length>0)
                graph=new NativeGraph { Game=fairhaven?"Most Wanted (2012)":"Hot Pursuit Remastered", ReadOnly=true };
            return graph?.CreateView(lanes);
        }
    }
    public bool HasContacts => collision.Count != 0;
    public byte[] ContactBank { get; }
    public float[] LegacyPivot => Enumerable.Range(0,3).Select(axis=>sections.Values
        .Select(s=>((s.Min+s.Max)/2)[axis]).Order().ElementAt(sections.Count/2)).ToArray();

    private static IEnumerable<string> SectionPaths(string folder,bool fairhaven) =>
        Directory.EnumerateFiles(folder,fairhaven?"TRK_UNIT*.BNDL":"TRK_UNIT*_GR.BNDL");

    public static bool IsLayout(string file,bool fairhaven=false) =>
        Path.GetFileName(file).Equals("PVS.BNDL",StringComparison.OrdinalIgnoreCase) &&
        File.Exists(file) && SectionPaths(Path.GetDirectoryName(file)!,fairhaven).Any() &&
        (fairhaven ? Path.GetFileName(Path.GetDirectoryName(file)!).Equals("HAWAII",StringComparison.OrdinalIgnoreCase) :
            !Path.GetFileName(Path.GetDirectoryName(file)!).Equals("HAWAII",StringComparison.OrdinalIgnoreCase));

    public CriterionWorld(MwSource source)
    {
        fairhaven=source.Mw2012;
        if (!IsLayout(source.Path,fairhaven) || new FileInfo(source.Path).Length != source.Length)
            throw new InvalidDataException("PVS.BNDL または区画バンドルを確認してください。");
        var folder = Path.GetDirectoryName(source.Path)!;
        var root = Path.GetDirectoryName(folder)!;
        traffic=new(()=>CriterionTraffic.Open(Path.Combine(folder,"TRAFFIC.BNDL"),fairhaven));
        var shaderPath = Path.Combine(root,"SHADERS.BNDL");
        if (!File.Exists(shaderPath)) throw new FileNotFoundException("SHADERS.BNDL が見つかりません。");
        var zoneBundle = new CriterionBundle(source.Path,fairhaven);
        using var reader = new Reader();
        var zones = ReadZones(reader.Read(zoneBundle.Resources.Values.Single(r=>r.Type==0x90)));
        var roadPath = Path.Combine(root,"UI","ROADMAP.BNDL");
        if (!fairhaven && File.Exists(roadPath))
        {
            var map = new CriterionBundle(roadPath);
            if (map.Resources.Values.FirstOrDefault(r=>r.Type==0x208) is { } geometry)
                ReadRoadMap(reader.Read(geometry));
        }
        string aiPath=Path.Combine(fairhaven?folder:root,"AI","AIDATA.BNDL");
        if (File.Exists(aiPath))
        {
            var ai=new CriterionBundle(aiPath,fairhaven);
            if (ai.Resources.Values.FirstOrDefault(r=>r.Type==0x200) is { } network)
                Routes=ReadRoutes(reader.Read(network));
        }
        var sharedPaths = new[] { shaderPath, Path.Combine(folder,"GLOBALRESOURCES.BNDL") }
            .Concat(fairhaven ? Directory.EnumerateFiles(root,"SHADERS?.BNDL") : [])
            .Concat(Directory.EnumerateFiles(folder,"DISTRICT_*.BNDL").OrderBy(Path.GetFileName,StringComparer.OrdinalIgnoreCase));
        foreach (var path in sharedPaths)
        {
            if (!File.Exists(path)) continue;
            foreach (var item in new CriterionBundle(path,fairhaven).Resources) shared.TryAdd(item.Key,item.Value);
        }
        foreach (var path in SectionPaths(folder,fairhaven).OrderBy(Path.GetFileName,StringComparer.OrdinalIgnoreCase))
        {
            string name = Path.GetFileNameWithoutExtension(path);
            var unit=name.AsSpan(8);
            if (!fairhaven) unit=unit[..^3];
            if (!int.TryParse(unit,out int id) || id < 0) continue;
            var bundle = new CriterionBundle(path,fairhaven);
            foreach(var resource in bundle.Resources.Values.Where(r=>r.Type==0x60).OrderBy(r=>r.Id))collision.Add((id,resource));
            foreach (var item in bundle.Resources)
            {
                global.TryAdd(item.Key,item.Value);
                if (item.Key.Type==1) textures.TryAdd(item.Key.Id,item.Value);
            }
            var list = bundle.Resources.Values.FirstOrDefault(r=>r.Type==0x50);
            if (list == null) continue;
            using var page = new Reader();
            var instances = ReadInstances(page.Read(list),list);
            if (instances.Count == 0) continue;
            var outline = zones.GetValueOrDefault(id) ?? [];
            var min = new Vector3(float.PositiveInfinity);
            var max = new Vector3(float.NegativeInfinity);
            foreach (var position in instances.Where(i=>!i.Backdrop).Select(i=>i.Transform.Translation)
                .Where(p=>p!=Vector3.Zero).Concat(outline.Select(p=>new Vector3(p[0],0,p[2]))))
            {
                min = Vector3.Min(min,position);
                max = Vector3.Max(max,position);
            }
            if (!float.IsFinite(min.X))
            {
                min = instances[0].Transform.Translation;
                max = min;
            }
            sections.Add(id,new Section(id,bundle,instances,min,max,outline));
        }
        foreach (var item in shared.Values.Where(r=>r.Type==1)) textures.TryAdd(item.Id,item);
        if (sections.Count == 0) throw new InvalidDataException("ワールドの配置データがありません。");
        ContactBank=SHA256.HashData(Encoding.UTF8.GetBytes(string.Join('\n', collision.Select(entry=>entry.Resource).Select(r=>
            $"{r.Id:X8}/{Path.GetFileName(r.Bundle.Path)}/{r.Blocks[0].Size}/{r.Blocks[0].Stored}"))));
    }

    public object Catalog(string token) => new {
        token, hpr = !fairhaven, mw2012 = fairhaven, total = sections.Count, textures = textures.Count, placements = sections.Values.Sum(s=>s.Instances.Count),
        nativeContacts = HasContacts, contactBank = Convert.ToHexString(ContactBank).ToLowerInvariant(),
        mapLines = roads,
        sections = sections.Values.Select(s=>{
            var c=(s.Min+s.Max)/2;
            var p=new Vector3(180,240,180);
            return new { id=s.Id, name="TRK_UNIT"+s.Id, x=c.X, y=c.Y, z=c.Z, count=s.Instances.Count,
                drawBounds=new[] { s.Min.X-p.X,s.Min.Y-p.Y,s.Min.Z-p.Z,s.Max.X+p.X,s.Max.Y+p.Y,s.Max.Z+p.Z } };
        })
    };

    internal NativeGraph ReadRoutes(byte[] data)
    {
        var graph=new NativeGraph { Game=fairhaven?"Most Wanted (2012)":"Hot Pursuit Remastered", ReadOnly=true };
        if(!Fits(data,0,28)) throw new InvalidDataException("Criterion AI node table is out of range.");
        int start=fairhaven?I32(data,0x10):Ptr(data,8), count=I32(data,0x18);
        const int stride=40;
        if (count is < 1 or > ushort.MaxValue || !Fits(data,start,count*stride))
            throw new InvalidDataException("Criterion AI node table is out of range.");
        for (int i=0;i<count;i++)
        {
            int p=start+i*stride+(fairhaven?12:8);
            float x=F32(data,p),y=F32(data,p+4),z=F32(data,p+8);
            if (!float.IsFinite(x+y+z)) throw new InvalidDataException("Criterion AI node is invalid.");
            graph.Nodes.Add([x,y,z]);
        }
        var unique=new HashSet<(int,int)>();
        for (int i=0;i<count;i++)
        {
            int row=start+i*stride, degree=data[row+(fairhaven?38:36)];
            if (degree>(fairhaven?6:4)) throw new InvalidDataException("Criterion AI node has an invalid link count.");
            for (int j=0;j<degree;j++)
            {
                int other=U16(data,row+2*j);
                if (other>=count || other==i || !unique.Add((Math.Min(i,other),Math.Max(i,other)))) continue;
                graph.Edges.Add([i,other]);
            }
        }
        return graph;
    }

    // Original contacts for one section bundle; the extractor exports these per page.
    public IEnumerable<List<StockContacts.Face>> ContactPagesFor(int section)
    {
        using var reader=new Reader();
        foreach(var (id,resource) in collision)
            if(id==section)yield return StockContacts.Criterion(reader.Read(resource),fairhaven);
    }

    public IEnumerable<List<StockContacts.Face>> ContactPages()
    {
        using var reader=new Reader();
        foreach(var (id,resource) in collision)
            yield return StockContacts.Criterion(reader.Read(resource),fairhaven);
    }

    private void ReadRoadMap(byte[] data)
    {
        if (!Fits(data,0,40) || I32(data,0)!=7) return;
        int first=Ptr(data,24),count=I32(data,32);
        if (count is < 1 or > 8192 || !Fits(data,first,48*count)) return;
        for (int i=0;i<count;i++)
        {
            int at=first+i*48,points=Ptr(data,at+24),size=I32(data,at+32);
            if (size is < 2 or > 8192 || !Fits(data,points,size*16)) continue;
            var line=new float[size][];
            for (int k=0;k<size;k++)
            {
                int p=points+k*16;
                line[k]=[F32(data,p),F32(data,p+4),F32(data,p+8)];
            }
            if (line.All(p=>float.IsFinite(p[0]+p[1]+p[2]))) roads.Add(line);
        }
    }

    private Dictionary<int,float[][]> ReadZones(byte[] data)
    {
        var result = new Dictionary<int,float[][]>();
        if (!Fits(data,0,fairhaven?24:40)) return result;
        int first = fairhaven?I32(data,4):Ptr(data,8), count = I32(data,fairhaven?16:32);
        int stride=fairhaven?80:40;
        if (count is < 1 or > 4096 || !Fits(data,first,stride*count)) return result;
        for (int i=0;i<count;i++)
        {
            int at=first+i*stride;
            int points=fairhaven?I32(data,at):Ptr(data,at), size=fairhaven?data[at+0x42]:U16(data,at+34);
            if (size is < 3 or > 64 || !Fits(data,points,size*16)) continue;
            var outline = new float[size+1][];
            for (int k=0;k<size;k++) outline[k]=[F32(data,points+k*16),0,F32(data,points+k*16+4)];
            if (outline.Take(size).Any(p=>!float.IsFinite(p[0]+p[2]))) continue;
            outline[^1]=outline[0];
            result.TryAdd(fairhaven?U16(data,at+0x34):I32(data,at+24),outline);
        }
        return result;
    }

    private static List<Instance> ReadInstances(byte[] data, Resource resource)
    {
        if (!Fits(data,0,16)) throw new InvalidDataException("HPR 配置テーブルが短すぎます。");
        bool fairhaven=resource.Bundle.Fairhaven;
        int start=fairhaven?I32(data,0):Ptr(data,0), count=I32(data,fairhaven?4:8), local=I32(data,fairhaven?8:12);
        if (count==0 && local==0) return [];
        if (count is < 1 or > 65536 || local<0 || local>count || !Fits(data,start,count*96))
            throw new InvalidDataException("HPR 配置テーブルが範囲外です。");
        var imports=resource.Imports(data);
        var result=new List<Instance>(count);
        for (int i=0;i<count;i++)
        {
            int row=start+96*i, m=row+32;
            if (!imports.TryGetValue(row,out uint model)) continue;
            var t=new Matrix4x4(F32(data,m),F32(data,m+4),F32(data,m+8),0,
                F32(data,m+16),F32(data,m+20),F32(data,m+24),0,
                F32(data,m+32),F32(data,m+36),F32(data,m+40),0,
                F32(data,m+48),F32(data,m+52),F32(data,m+56),1);
            int detailSection=i>=local && !fairhaven ? (short)U16(data,row+8) : -1;
            if (float.IsFinite(t.GetDeterminant()+t.M41+t.M42+t.M43)) result.Add(new(model,t,i>=local,detailSection));
        }
        return result;
    }

    private Resource? Find(CriterionBundle bundle,uint type,uint id) =>
        bundle.Resources.GetValueOrDefault((type,id)) ?? shared.GetValueOrDefault((type,id)) ?? global.GetValueOrDefault((type,id));

    private Shader? ReadShader(Reader reader,CriterionBundle bundle,uint id)
    {
        if (shaders.TryGetValue(id,out var cached)) return cached;
        if (Find(bundle,0x53,id) is not { } resource) return null;
        var data=reader.Read(resource);
        if (!Fits(data,0,32)) return null;
        int nameAt=fairhaven?I32(data,8):Ptr(data,16);
        var name=ReadName(data,nameAt);
        string[] samplers=[];
        int samplerCount=fairhaven?0x5c:0xb0, samplerList=fairhaven?0x68:0xc8, pointerSize=fairhaven?4:8;
        if (Fits(data,samplerList,pointerSize))
        {
            int count=data[samplerCount], start=fairhaven?I32(data,samplerList):Ptr(data,samplerList);
            if (Fits(data,start,count*pointerSize))
                samplers=Enumerable.Range(0,count).Select(i=>ReadName(data,fairhaven?I32(data,start+i*4):Ptr(data,start+i*8))).ToArray();
        }
        foreach (uint reference in resource.Imports(data).Values)
        {
            if (Find(bundle,3,reference) is not { } layout) continue;
            var descriptor=reader.Read(layout);
            if (!Fits(descriptor,0,16) || !Fits(descriptor,16,descriptor[12]*20)) continue;
            Attribute? position=null, uv=null, secondUv=null, lineUv=null;
            for (int i=0;i<descriptor[12];i++)
            {
                int row=16+20*i;
                if (descriptor[row+2]!=0) continue;
                var attr=new Attribute(I32(descriptor,row+4),I32(descriptor,row+8),I32(descriptor,row+16));
                if (descriptor[row]==1) position=attr;
                if (descriptor[row]==5) uv=attr;
                if (descriptor[row]==6 && attr.Format is 16 or 34 or 35 or 37) secondUv=attr;
                if (descriptor[row]==7 && attr.Format is 16 or 34 or 35 or 37) lineUv=attr;
            }
            if (position!=null && position.Format is 2 or 6 or 10)
                return shaders.GetOrAdd(id,new Shader(name,position,uv,secondUv,lineUv,samplers));
        }
        return null;
    }

    private static string ReadName(byte[] data,int at)
    {
        if (!Fits(data,at,1)) return "";
        int end=Array.IndexOf(data,(byte)0,at,Math.Min(256,data.Length-at));
        return end>=0 ? Encoding.ASCII.GetString(data,at,end-at) : "";
    }

    private Material? ReadMaterial(Reader reader,CriterionBundle bundle,uint id)
    {
        if (Find(bundle,2,id) is not { } resource) return null;
        var data=reader.Read(resource);
        var imports=resource.Imports(data);
        if (!imports.TryGetValue(8,out uint shaderId) || ReadShader(reader,resource.Bundle,shaderId) is not { } shader) return null;
        if (!Fits(data,0,fairhaven?0x30:0x58)) return null;
        int start=fairhaven?I32(data,0x2c):Ptr(data,0x50), count=Math.Min(data[fairhaven?0x20:0x38],shader.Samplers.Length);
        var maps=new Dictionary<string,uint>(StringComparer.Ordinal);
        for (int i=0;i<count;i++)
        {
            if (!imports.TryGetValue(start+i*(fairhaven?4:8),out uint sampler) || !textures.ContainsKey(sampler)) continue;
            maps.TryAdd(shader.Samplers[i],sampler);
        }
        uint Tex(string name)=>maps.GetValueOrDefault(name);
        uint First(params string[] names)=>names.Select(Tex).FirstOrDefault(t=>t!=0);
        bool plot=shader.Name.StartsWith("PlotPBR",StringComparison.Ordinal);
        bool worldUv=shader.Name.StartsWith("DICETerrain",StringComparison.Ordinal) || shader.Name.StartsWith("HidingSpot",StringComparison.Ordinal);
        uint tile=First("Tiling1TextureSampler","Tiling2TextureSampler","Tiling3TextureSampler");
        uint color=First("DiffuseTextureSampler","DiffuseSampler","Diffuse_Sampler","BaseColourTextureSampler",
            "ColourTextureSampler","ColourMap_Sampler","DiffuseAndCausticsTextureSampler","SurfTextureSampler");
        uint detail=Tex("DetailMap_Diffuse_Sampler");
        bool floating=shader.Name.Contains("FloatingDecal",StringComparison.Ordinal);
        uint texture=color!=0?color:tile!=0?tile:detail;
        if(!fairhaven&&texture==0&&shader.Name.StartsWith("DICETerrain",StringComparison.Ordinal))
            texture=Tex("CliffTextureSampler");
        var opacity=shader.Name.Contains("1Bit",StringComparison.OrdinalIgnoreCase) || floating ||
            shader.Name.StartsWith("Fence",StringComparison.Ordinal) ? Opacity.Cutout :
            shader.Name.Contains("Translucent",StringComparison.OrdinalIgnoreCase) ||
            shader.Name.Contains("Blend",StringComparison.OrdinalIgnoreCase) && !shader.Name.Contains("Opaque",StringComparison.Ordinal) &&
            !shader.Name.Contains("LitWindows",StringComparison.Ordinal) ? Opacity.Blend : Opacity.Opaque;
        var detailScale=ReadMaterialParameter(data,0x9c1ec56a,Vector3.One); // DetailMapUvScale
        float baseScale=shader.Name.StartsWith("DriveableSurface",StringComparison.Ordinal)?
            ReadMaterialParameter(data,0x7a6d703d,Vector3.One).X:1; // BaseMap_ScaleV
        SurfaceMaps layers=default;
        if(tile!=0)
        {
            var tx=ReadMaterialParameter(data,0xe0b0548c,Vector3.One); // Tiling_Ratios_X
            var ty=ReadMaterialParameter(data,0x97b7641a,Vector3.One); // Tiling_Ratios_Y
            layers=new(Tex("Tiling2TextureSampler"),Tex("Tiling3TextureSampler"),Tex("MaskTextureSampler"),tx,ty);
        }
        else if(detail!=0 && color!=0 && detail!=color && !floating)
            layers=new(detail,0,0,Vector3.One,Vector3.One);
        return new(shader,texture,Tex("Line_Diffuse_Sampler"),Tex("Decal_Diffuse_Sampler"),opacity,layers,
            new(detailScale.X,detailScale.Y),baseScale,worldUv,plot);
    }

    private Vector3 ReadMaterialParameter(byte[] data,uint name,Vector3 fallback)
    {
        int indices=fairhaven?I32(data,0x0c):Ptr(data,0x10), names=fairhaven?I32(data,0x14):Ptr(data,0x20);
        int values=fairhaven?I32(data,0x18):Ptr(data,0x28), count=data[fairhaven?0x1c:0x30];
        if (!Fits(data,indices,count) || !Fits(data,names,count*4)) return fallback;
        for (int i=0;i<count;i++)
        {
            int slot=data[indices+i], p=values+slot*16;
            if(U32(data,names+4*i)!=name || slot==255 || !Fits(data,p,16)) continue;
            var value=new Vector3(F32(data,p),F32(data,p+4),F32(data,p+8));
            if(!float.IsFinite(value.X+value.Y+value.Z)) break;
            return new(value.X>0?value.X:fallback.X,value.Y>0?value.Y:fallback.Y,value.Z>0?value.Z:fallback.Z);
        }
        return fallback;
    }

    // HPR shader families carry the semantic layer. The names below were measured on
    // Seacrest sections 0-5, 36, 100, 108-110 and 200-202; every family that is not
    // listed stays Buildings so unknown geometry is never hidden.
    private static MwWorld.Layer Layer(string shader) =>
        shader.StartsWith("WorldShadow",StringComparison.Ordinal) ? MwWorld.Layer.Shadows :
        Contains(shader,"Bush","Hedge","Shrub","Fern","Ivy","Palm","Tree","Foliage","Grass","Leaf","Plant","Flower") ? MwWorld.Layer.Plants :
        Contains(shader,"Water","River","Sea","Ocean","Lake","Puddle") ? MwWorld.Layer.Water :
        Contains(shader,"RoadMarking","Marking","RoadLine","LaneLine","LineDecal") ? MwWorld.Layer.RoadMarkings :
        Contains(shader,"GuardRail","Guardrail","Railing","Fence","Barrier","Bollard","Sign","Lamp","Post","Gate") ? MwWorld.Layer.Props :
        shader.StartsWith("Plot",StringComparison.Ordinal) ? MwWorld.Layer.Terrain :
        Contains(shader,"Road","Track","DriveableSurface","Asphalt","Tarmac","Sidewalk","Pavement") ? MwWorld.Layer.Roads :
        Contains(shader,"Terrain","Mountain","Cliff","Rock","Ground","Dirt","Sand","GrassGround") ? MwWorld.Layer.Terrain :
        Contains(shader,"Sky","Backdrop","Distant","Panorama","Horizon","Cloud") ? MwWorld.Layer.Backdrop :
        MwWorld.Layer.Buildings;

    private static bool Contains(string shader,params string[] names) =>
        names.Any(name => shader.Contains(name,StringComparison.OrdinalIgnoreCase));

    private List<Mesh> ReadModel(Reader reader,CriterionBundle bundle,uint id,Dictionary<uint,List<Mesh>> renderables,
        Dictionary<uint,Material?> materials)
    {
        if (Find(bundle,0x51,id) is not { } resource) return [];
        var data=reader.Read(resource);
        if (!Fits(data,0,fairhaven?24:36)) return [];
        int pointers=fairhaven?I32(data,0):Ptr(data,0), states=fairhaven?I32(data,4):Ptr(data,8);
        int count=data[fairhaven?20:32], slots=data[fairhaven?22:34], pointerSize=fairhaven?4:8;
        if (!Fits(data,pointers,count*pointerSize) || count==0) return [];
        var references=resource.Imports(data);
        int renderable = slots>0 && Fits(data,states,slots) && data[states]<count ? data[states] : 0;
        if (!references.TryGetValue(pointers+pointerSize*renderable,out uint renderId)) return [];
        if (!renderables.TryGetValue(renderId,out var result))
            renderables[renderId]=result=ReadRenderable(reader,resource.Bundle,renderId,materials);
        return result;
    }

    private List<Mesh> ReadRenderable(Reader reader,CriterionBundle bundle,uint id,Dictionary<uint,Material?> materials)
    {
        var result=new List<Mesh>();
        if (Find(bundle,5,id) is not { } resource) return result;
        var data=reader.Read(resource);
        if (!Fits(data,0,32) || U16(data,16)!=12) return result;
        int count=U16(data,18), first=fairhaven?I32(data,20):Ptr(data,24), pointerSize=fairhaven?4:8;
        if (!Fits(data,first,count*pointerSize)) return result;
        var buffers=reader.Read(resource,1);
        var imports=resource.Imports(data);
        for (int i=0;i<count;i++)
        {
            int at=fairhaven?I32(data,first+i*4):Ptr(data,first+i*8);
            if (!Fits(data,at,fairhaven?0x60:0x90) || !imports.TryGetValue(at+0x20,out uint materialId)) continue;
            if (!materials.TryGetValue(materialId,out var material))
                materials[materialId]=material=ReadMaterial(reader,resource.Bundle,materialId);
            if (material == null) continue;
            var shader=material.Shader;
            int topology=I32(data,at+16), indexCount=I32(data,at+28), indexStart=fairhaven?I32(data,at+0x3c):Ptr(data,at+0x60);
            int indexStride=I32(data,at+(fairhaven?0x44:0x6c)), indexBytes=I32(data,at+(fairhaven?0x40:0x68));
            int vertexStart=fairhaven?I32(data,at+0x54):Ptr(data,at+0x80), vertexBytes=I32(data,at+(fairhaven?0x58:0x88)), stride=shader.Position.Stride;
            if (topology is not (4 or 5) || indexStride is not (2 or 4) || stride is < 6 or > 256 ||
                indexCount is < 3 or > 2_000_000 || indexCount*indexStride>indexBytes ||
                !Fits(buffers,indexStart,indexCount*indexStride) || !Fits(buffers,vertexStart,vertexBytes)) continue;
            var vertices=new Vertex[vertexBytes/stride];
            var lineVertices=(material.LineTexture!=0 || material.DecalTexture!=0) && shader.LineUv!=null ? new Vertex[vertices.Length] : null;
            for (int v=0;v<vertices.Length;v++)
            {
                int row=vertexStart+v*stride;
                var coordinates=ReadAttribute(buffers,row,shader.Position,3);
                var uv=shader.Uv==null ? Vector3.Zero : ReadAttribute(buffers,row,shader.Uv,2);
                var uv0=new Vector2(uv.X,uv.Y*material.BaseRepeatV);
                var uv2=shader.SecondUv==null?uv:ReadAttribute(buffers,row,shader.SecondUv,2);
                var planar=new Vector2(coordinates.X,coordinates.Z);
                var main=material.TerrainWorldUv?planar:uv0;
                var extra=material.Maps.Mask!=0 ? material.Plot?new Vector2(uv2.X,uv2.Y):uv0
                    : planar*material.RoadRepeat;
                vertices[v]=new(coordinates,main,extra);
                if(lineVertices!=null)
                {
                    var line=ReadAttribute(buffers,row,shader.LineUv!,2);
                    lineVertices[v]=new(coordinates,new Vector2(line.X,line.Y));
                }
            }
            var triangles=new List<int>(indexCount);
            int a=-1,b=-1,run=0;
            for (int k=0;k<indexCount;k++)
            {
                int row=indexStart+k*indexStride;
                int c=indexStride==2 ? U16(buffers,row) : I32(buffers,row);
                if ((uint)c>=vertices.Length) { run=0;a=b=-1;continue; }
                if (run>=2 && a!=b && a!=c && b!=c &&
                    float.IsFinite(vertices[a].Position.X+vertices[b].Position.X+vertices[c].Position.X))
                {
                    if (topology==5 && (run&1)!=0) { triangles.Add(b);triangles.Add(a); }
                    else { triangles.Add(a);triangles.Add(b); }
                    triangles.Add(c);
                }
                (a,b)=(b,c);
                run=topology==4 ? (run+1)%3 : run+1;
            }
            if(triangles.Count==0) continue;
            var indices=triangles.ToArray();
            var layer=Layer(shader.Name);
            if(!fairhaven&&material.Texture==SeacrestBoundaryTexture&&shader.Name=="Diffuse_Opaque_Singlesided")
                layer=MwWorld.Layer.Backdrop;
            var opacity=!fairhaven&&(layer is MwWorld.Layer.Terrain or MwWorld.Layer.Roads)
                ? Opacity.Opaque : material.Opacity;
            if(layer!=MwWorld.Layer.Shadows || material.Texture!=0)
            if(layer!=MwWorld.Layer.Shadows || material.Texture!=0)
                result.Add(new(material.Texture,layer,vertices,indices,opacity,material.Maps,shader.Name));
            if(lineVertices!=null) result.Add(new(material.LineTexture!=0?material.LineTexture:material.DecalTexture,
                MwWorld.Layer.RoadMarkings,lineVertices,indices,Opacity.Blend,default,shader.Name));
        }
        return result;
    }

    private static Vector3 ReadAttribute(byte[] buffer,int vertex,Attribute attr,int components)
    {
        int size=attr.Format is 2 or 6 or 16 ? 4 : attr.Format is 10 or 34 or 35 or 37 ? 2 : 0;
        if (size==0 || attr.Offset<0 || attr.Offset+components*size>attr.Stride ||
            !Fits(buffer,vertex+attr.Offset,components*size)) return Vector3.Zero;
        int at=vertex+attr.Offset;
        float Read(int i) => attr.Format switch {
            10 or 34 => (float)BitConverter.UInt16BitsToHalf(U16(buffer,at+i*size)),
            35 => U16(buffer,at+i*size)/65535f,
            37 => Math.Max(-1,(short)U16(buffer,at+i*size)/32767f),
            _ => F32(buffer,at+i*size)
        };
        return new(Read(0),Read(1),components==3?Read(2):0);
    }

    internal MwWorld.SceneryLayerRun[] AuditSceneryLayers(int id)
    {
        var runs=new List<MwWorld.SceneryLayerRun>();using var mesh=GetSection(id,runs);return [..runs];
    }
    public Stream? GetSection(int id,List<MwWorld.SceneryLayerRun>? runs=null)
    {
        if (!sections.TryGetValue(id,out var section)) return null;
        using var reader=new Reader();
        var models=new Dictionary<uint,List<Mesh>>();
        var renderables=new Dictionary<uint,List<Mesh>>();
        var materials=new Dictionary<uint,Material?>();
        var batches=new Dictionary<(MwWorld.Layer Layer,uint Texture,int DetailSection,Opacity Opacity,SurfaceMaps Maps),Batch>();
        int ordinal=0;
        foreach (var instance in section.Instances)
        {
            string identity=$"{id}:{ordinal++}";
            if (!models.TryGetValue(instance.Model,out var meshes))
                models[instance.Model]=meshes=ReadModel(reader,section.Bundle,instance.Model,renderables,materials);
            foreach (var mesh in meshes)
            {
                if(instance.Backdrop && mesh.Layer==MwWorld.Layer.RoadMarkings) continue;
                // The shared HPR terrain tiles are also in the tail of the placement table.
                // A terrain tile without a replacement section is the ground itself.
                bool baseTerrain=!fairhaven&&instance.Backdrop&&instance.DetailSection<0&&mesh.Layer==MwWorld.Layer.Terrain;
                var layer=baseTerrain?MwWorld.Layer.BaseTerrain:instance.Backdrop?MwWorld.Layer.Backdrop:mesh.Layer;
                var key=(layer,mesh.Texture,
                    instance.DetailSection!=id && sections.ContainsKey(instance.DetailSection)?instance.DetailSection:-1,mesh.Opacity,mesh.Maps);
                if (!batches.TryGetValue(key,out var batch)) batches[key]=batch=new();
                uint start=(uint)batch.Vertices.Count;
                float[] bounds=[];
                if(runs!=null)
                {
                    // Placement-space extents in the editor render axes (x, z, -y),
                    // matching the run bounds other sources report.
                    var min=new Vector3(float.PositiveInfinity);var max=new Vector3(float.NegativeInfinity);
                    foreach(var vertex in mesh.Vertices)
                    {
                        var p=Vector3.Transform(vertex.Position,instance.Transform);
                        if(!float.IsFinite(p.X+p.Y+p.Z))continue;
                        var rendered=new Vector3(p.X,p.Z,-p.Y);
                        min=Vector3.Min(min,rendered);max=Vector3.Max(max,rendered);
                    }
                    if(float.IsFinite(min.X))
                        bounds=[min.X,min.Y,min.Z,max.X,max.Y,max.Z];
                }
                if(runs!=null)batch.Runs.Add(new(instance.Model,$"{(fairhaven?"MW2012":"HPR")}_MODEL_{instance.Model:X8}"+(string.IsNullOrEmpty(mesh.ShaderName)?"":"/"+mesh.ShaderName),mesh.Texture,mesh.ShaderName,
                    (baseTerrain?MwWorld.Layer.Terrain:layer).ToString(),batch.Indices.Count/3,mesh.Indices.Length/3,bounds,false,identity,(baseTerrain?MwWorld.Layer.Terrain:layer).ToString()));
                foreach (var vertex in mesh.Vertices)
                {
                    var p=Vector3.Transform(vertex.Position,instance.Transform);
                    batch.Vertices.Add(vertex with { Position=float.IsFinite(p.X+p.Y+p.Z)?p:instance.Transform.Translation });
                }
                foreach (int index in mesh.Indices) batch.Indices.Add(start+(uint)index);
            }
        }
        var output=new MemoryStream();
        using var writer=new BinaryWriter(output,Encoding.UTF8,leaveOpen:true);
        writer.Write(batches.Count);
        int batchOrdinal=0;
        foreach (var (key,batch) in batches)
        {
            if(runs!=null)runs.AddRange(batch.Runs.Select(run=>run with{Batch=batchOrdinal}));
            batchOrdinal++;
            bool hasMaps=key.Maps.Second!=0 || key.Maps.Third!=0 || key.Maps.Mask!=0;
            writer.Write((uint)key.Layer | ((uint)(key.DetailSection+1)<<8) | ((uint)key.Opacity<<29) |
                (hasMaps?0x80000000u:0));writer.Write(key.Texture);
            writer.Write(batch.Vertices.Count);writer.Write(batch.Indices.Count);
            if(hasMaps)
            {
                writer.Write(key.Maps.Second);writer.Write(key.Maps.Third);writer.Write(key.Maps.Mask);
                foreach(var repeat in new[]{key.Maps.RepeatU,key.Maps.RepeatV})
                {
                    writer.Write(repeat.X);writer.Write(repeat.Y);writer.Write(repeat.Z);
                }
            }
            foreach (var vertex in batch.Vertices)
            {
                writer.Write(vertex.Position.X);writer.Write(vertex.Position.Y);writer.Write(vertex.Position.Z);
                writer.Write(float.IsFinite(vertex.Uv.X)?vertex.Uv.X:0);
                writer.Write(float.IsFinite(vertex.Uv.Y)?vertex.Uv.Y:0);
                if(hasMaps)
                {
                    writer.Write(float.IsFinite(vertex.Extra.X)?vertex.Extra.X:0);
                    writer.Write(float.IsFinite(vertex.Extra.Y)?vertex.Extra.Y:0);
                }
            }
            foreach (uint index in batch.Indices) writer.Write(index);
        }
        output.Position=0;
        return output;
    }

    public Stream? GetTexture(uint hash)
    {
        if (!textures.TryGetValue(hash,out var resource)) return null;
        using var reader=new Reader();
        var header=reader.Read(resource);
        if (!Fits(header,0,fairhaven?45:62)) return null;
        int dim=fairhaven?36:52;
        int width=U16(header,dim), height=U16(header,dim+2), mips=header[fairhaven?44:61];
        uint format=U32(header,dim-8), codec=format switch {
            71 or 72 => 0x31545844, 74 or 75 => 0x33545844, 77 or 78 => 0x35545844, 28 or 29 or 87 or 91 => 0x41424752, _ => 0
        };
        if (codec==0 || width is < 1 or > 8192 || height is < 1 or > 8192 || mips is < 1 or > 14) return null;
        var pixels=reader.Read(resource,1);
        bool raw=codec==0x41424752;
        int bytes=0;
        for (int level=0;level<mips;level++)
        {
            int w=Math.Max(1,width>>level),h=Math.Max(1,height>>level);
            int size=raw ? w*h*4 : ((w+3)/4)*((h+3)/4)*(codec==0x31545844?8:16);
            if (size>pixels.Length-bytes) return null;
            bytes+=size;
        }
        if (format is 87 or 91)
            for (int i=0;i<bytes;i+=4) (pixels[i],pixels[i+2])=(pixels[i+2],pixels[i]);
        var output=new MemoryStream(20+bytes);
        using var writer=new BinaryWriter(output,Encoding.UTF8,leaveOpen:true);
        writer.Write(width);writer.Write(height);writer.Write(codec);
        writer.Write((U32(header,dim-4)&0x10)!=0?1:0);
        writer.Write(mips);writer.Write(pixels,0,bytes);
        output.Position=0;
        return output;
    }
}
