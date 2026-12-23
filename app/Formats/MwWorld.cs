using System.Buffers.Binary;
using System.Numerics;
using System.Security.Cryptography;
using System.Text;

namespace ZL;

internal sealed record MwSource(string Path, long Length, bool World = false, bool Ug2 = false, bool Undercover = false,
    bool Carbon = false, string? Region = null, string? AssemblyGroups = null, string[]? AssemblySections = null,
    string? W2cGeneration = null, string? ZlGeneration = null, bool Hpr = false, bool United = false, bool Mw2012 = false,
    bool PortDefaultScenery = false, string? WorldPortGeneration = null,
    IReadOnlySet<(int Section, int Ordinal)>? PortPropSelection = null, int SceneryLayerVersion = 0)
{
    public string LayoutName => Hpr || Mw2012 ? "PVS.BNDL" : Region != null ? Region + ".BUN" : World || Carbon ? "L5RA.BUN" : Ug2 ? "L4RA.BUN" : Undercover ? "L8R_MW2.BUN" : "L2RA.BUN";
    public string StreamName => World || Hpr || Mw2012 ? LayoutName : "STREAM" + LayoutName;
}

internal sealed partial class MwWorld
{
    internal enum Layer : byte { Terrain, Roads, Buildings, Props, Plants, Signs, Water, Backdrop, Shadows, RaceBarriers, PlacementGround, BarrierWalls, AssetLibrary, TunnelRoof, RoadMarkings, BaseTerrain }

    private const uint ModelPack = 0x80134000, Model = 0x80134010, ModelHeader = 0x134011;
    private const uint Scenery = 0x80034100, TexturePack = 0xB3300000;
    // WorldSolidReader.InternalEffectId.WATER in the World v15 material table.
    private const uint WorldWaterEffect = 15;
    private readonly record struct Chunk(uint Id, int Start, int Size)
    {
        public int End => Start + Size;
    }

    private readonly record struct Solid(uint Hash, string Name, string? File, long Offset, int Size, Matrix4x4 Transform,
        Vector3 Min, Vector3 Max, bool HasWorldWater = false, uint PanoramaTexture = 0);
    private readonly record struct Placement(uint Hash, Matrix4x4 Transform, bool LibraryOnly = false, bool EventOnly = false,
        bool Movable = false, uint Lod1 = 0, uint Lod2 = 0, uint Lod3 = 0, bool PortProp = false, bool PhysicsKnown = false);
    private readonly record struct Material(uint Texture, int FirstIndex, int Count, bool VertexShadow = false,
        bool WorldWater = false);
    private readonly record struct Vertex(float X, float Y, float Z, float U, float V, uint Color=uint.MaxValue);
    private sealed record Texture(string Name, string? Pack, long Offset, int Size, int Width, int Height, uint Codec,
        int Mips, byte Alpha, long Palette = -1, uint DeclaredBytes = 0);
    private sealed record Mesh(Vertex[] Vertices, int[] Indices, Material[] Materials,long IndexOffset=-1);
    private sealed record Area(int Id, string Name, long Start, int Size, string? File = null)
    {
        public List<Placement> Placements { get; } = new();
        public HashSet<(int Pack, int Ordinal)> StockMovables { get; set; } = [];
        public HashSet<(int Pack, int Ordinal)> WorldMovables { get; set; } = [];
        public bool WorldPhysicsKnown { get; set; }
        public List<Chunk> Contacts { get; } = new();
        public Vector3 Min = new(float.PositiveInfinity), Max = new(float.NegativeInfinity);
        public Vector3 DrawMin = new(float.PositiveInfinity), DrawMax = new(float.NegativeInfinity);
        public Vector3 Center => (Min + Max) / 2;
        public void Include(Vector3 p) { Min = Vector3.Min(Min, p); Max = Vector3.Max(Max, p); }
        public float[]? DrawBounds => float.IsFinite(DrawMin.X + DrawMax.X)
            ? [DrawMin.X, DrawMin.Y, DrawMin.Z, DrawMax.X, DrawMax.Y, DrawMax.Z] : null;
    }

    private sealed class Batch
    {
        public readonly List<Vertex> Vertices = new();
        public readonly List<uint> Indices = new();
    }
    private sealed record ContactPage(uint First, List<StockContacts.Face> Faces, Vector3 Min, Vector3 Max);
    private sealed record ContactIndex(List<ContactPage> Pages, uint[] Materials);

    public string Token { get; } = Guid.NewGuid().ToString("N");
    public MwSource Source { get; }
    public InstalledWorld? Installed { get; }
    private readonly Dictionary<int, Area> areas = new();
    private readonly Dictionary<int, Area> contactAreas = new();
    private readonly byte[] contactBank = [];
    private readonly Lazy<ContactIndex>? stockContacts;
    private IncrementalHash? contactHash;
    private readonly Dictionary<uint, Solid> solids = new();
    private readonly Dictionary<(int Section, int Ordinal), bool> portProps = new();
    private readonly Dictionary<uint, Texture> textures = new();
    private readonly HashSet<(uint, Matrix4x4)> occurrences = new();
    private readonly Ug2SceneryGroups ug2Groups = new();
    private readonly Dictionary<uint, Ug2PropPhysics> ug2Physics = [];
    private readonly Dictionary<(uint, Vector3), uint> ug2Spawners = [];
    internal sealed record Ug2PropPhysics(uint key, string name, float mass, float[] inertia, float[] center);
    private readonly HashSet<(uint, Matrix4x4)> ug2EventPlacements = [];
    private readonly List<(Area Area, Solid Solid)> ug2HeaderPlacements = new();
    private readonly WorldMotion motion = new();
    private readonly WorldSceneryGroups? portSceneryGroups;
    private readonly Dictionary<long,TextureScroll> scrolls=[];
    private readonly Dictionary<long,TextureSequence> sequences=[];
    private readonly List<VisibilityZone> visibility=[];
    private sealed record VisibilityZone(int id,float[][] outline,ushort[] sections);
    public object Motion => Installed?.Motion ?? new { trees=motion.Trees, instances=motion.Instances, zones=visibility,
        scrolls, sequences, waterSurfaces = Source.Undercover ? textures.Where(p=>IsFlowingWater(p.Value.Name)).Select(p=>p.Key).ToArray() : [] };
    private static bool IsFlowingWater(string name)=>(name.StartsWith("WTR_",StringComparison.OrdinalIgnoreCase)||
        name.Contains("WATERFALL",StringComparison.OrdinalIgnoreCase)||name.Contains("OCEANWATER",StringComparison.OrdinalIgnoreCase)||
        name.Contains("WATER_SURFACE",StringComparison.OrdinalIgnoreCase))&&name.EndsWith("_D",StringComparison.OrdinalIgnoreCase);
    private readonly Area backdrop = new(-1, "Panorama", 0, 0);
    private readonly List<(int Section,uint Model,Matrix4x4 Pose)> bayviewPanorama = [];
    internal IEnumerable<(int Section,uint Model,Matrix4x4 Pose)> BayviewPanorama => bayviewPanorama;
    internal object BayviewVisibility => visibility;

    private readonly CriterionWorld? hpr;
    public int SectionCount => Installed?.Sections.Count ?? hpr?.SectionCount ?? areas.Count;
    public int TextureCount => textures.Count;
    internal IEnumerable<uint> TextureIds => hpr?.TextureIds??textures.Keys;
    public int PlacementCount => areas.Values.Sum(area => area.Placements.Count) + backdrop.Placements.Count;
    public object Catalog => Installed?.Catalog(Token) ?? hpr?.Catalog(Token) ?? StockCatalog(false);
    public object CarbonMainlandCatalog => StockCatalog(true);
    private static bool PalmontSection(string name) => name.Length>0 && (name[0] is >= 'A' and <= 'J' or 'N' or 'O' or 'Z');

    internal IEnumerable<int> PlacedCarbonSections() =>
        areas.Values.Where(area => PalmontSection(area.Name) && area.Placements.Any(p => !p.LibraryOnly))
            .Select(area => area.Id);

    internal Stream ReadPlacedCarbonSection(int id) =>
        BuildBatches(areas[id].Placements.Where(p => !p.LibraryOnly), assembly: true);

    internal IEnumerable<StockContacts.Face> ReadPlacedCarbonContacts() =>
        ReadStockContactPages(area => PalmontSection(area.Name)).SelectMany(faces => faces);

    internal IEnumerable<(int Id, Stream Mesh)> BayviewMeshes(RemovedFaces[]? edits=null)
    {
        var mask=edits is {Length:>0}?ResolveFaceEdits(edits):null;
        foreach (var area in areas.Values.OrderBy(a=>a.Id))
            if (area.Placements.Any(p=>!p.LibraryOnly))
                yield return (area.Id,BuildBatches(area.Placements.Where(p=>!p.LibraryOnly&&!p.EventOnly&&!p.Movable),assembly:true,vertexColors:true,
                    skipFace:mask==null?null:(p,texture,at)=>mask.Remove((p,texture,at))));
        if(mask?.Count>0)throw new InvalidDataException("配置アセンブリ内の編集面が静的メッシュと一致しません。");
    }

    internal IEnumerable<StockContacts.Face> BayviewContacts() => ReadStockContactPages().SelectMany(page=>page);
    internal IEnumerable<(uint Model,string Name,Matrix4x4 Matrix,Ug2PropPhysics Physics)> BayviewMovables() =>
        areas.Values.SelectMany(a=>a.Placements).Where(p=>p.Movable&&!p.EventOnly&&!p.LibraryOnly)
            .Select(p=>(p.Hash,solids[p.Hash].Name,p.Transform,ug2Physics[ug2Spawners[(p.Hash,p.Transform.Translation)]]));
    internal WorldMotion BayviewMotion => motion;
    internal IReadOnlyDictionary<long,TextureScroll> BayviewScrolls => scrolls;
    internal IReadOnlyDictionary<long,TextureSequence> BayviewSequences => sequences;
    internal string? TextureName(uint id) => textures.GetValueOrDefault(
        Source.Undercover && undercoverCutouts.TryGetValue(id,out var pair) ? pair.Source : id)?.Name;
    internal Stream BayviewModel(uint id) => BuildBatches([new Placement(id,Matrix4x4.Identity)],vertexColors:true);
    internal uint BayviewSkyModel => solids.Values.Single(s=>s.Name.Equals("SKYDOME",StringComparison.OrdinalIgnoreCase)).Hash;


    private object StockCatalog(bool mainland)
    {
        var visible = areas.Values.Append(backdrop).Where(a =>
            (!mainland || a.Id>=0 && PalmontSection(a.Name)) &&
            a.Placements.Count != 0 && (a.Id == -1 || float.IsFinite(a.Center.X+a.Center.Y+a.Center.Z))).ToArray();
        return new {
            token = Token, world = Source.World, united = Source.United || Source.World && WorldTracks.ModNetBase(Source.Path) != null,
            ug2 = Source.Ug2, undercover = Source.Undercover, carbon = Source.Carbon,
            raceWallTextures = Source.Ug2 ? textures.Where(pair=>pair.Value.Name.StartsWith("OBJ_TRACKBARRIER",StringComparison.OrdinalIgnoreCase) ||
                pair.Value.Name.StartsWith("SFX_TRACKBARRIER",StringComparison.OrdinalIgnoreCase)).Select(pair=>pair.Key).ToArray() : Array.Empty<uint>(),
            nativeContacts = contactAreas.Count > 0, contactBank = Convert.ToHexString(contactBank).ToLowerInvariant(),
            sections = visible.Select(a => new { id = a.Id, name = a.Name, x = a.Id == -1 ? 0 : a.Center.X,
                y = a.Id == -1 ? 0 : a.Center.Y, z = a.Id == -1 ? 0 : a.Center.Z, count = a.Placements.Count,
                libraryOnly = a.Placements.All(p=>p.LibraryOnly), drawBounds = a.DrawBounds }),
            total = mainland ? visible.Length : SectionCount, textures = TextureCount,
            placements = mainland ? visible.Sum(a=>a.Placements.Count) : PlacementCount
        };
    }
    private static string? AssetCategory(string name)
    {
        if (name.Length < 4 || name.StartsWith("TRN_",StringComparison.OrdinalIgnoreCase) || IsBackdrop(name)) return null;
        return Classify(name, "") switch
        {
            Layer.Buildings => "buildings",
            Layer.Plants => "trees",
            Layer.Signs => "props",
            Layer.Props when name.StartsWith("XO_",StringComparison.OrdinalIgnoreCase) ||
                name.StartsWith("XP_",StringComparison.OrdinalIgnoreCase) => "props",
            _ => null
        };
    }
    public object AssetCatalog => new { token = Token, assets = solids.Values
        .Select(solid => new { hash = solid.Hash, name = solid.Name, category = AssetCategory(solid.Name) })
        .Where(asset => asset.category != null)
        .OrderBy(asset => asset.name,StringComparer.OrdinalIgnoreCase).ToArray() };

    public MwWorld(byte[] layout, MwSource source)
    {
        if (source.SceneryLayerVersion is not (0 or 1 or 2))
            throw new InvalidDataException("このワールドのレイヤー分類の版には対応していません。");
        Source = source;
        if (source.World && (!source.United || source.PortDefaultScenery))
        {
            var chunks = Chunks(layout, 0, layout.Length).Where(c => c.Id is 0x34108 or 0x34109)
                .ToDictionary(c => c.Id);
            if (chunks.TryGetValue(0x34109, out var groups) && chunks.TryGetValue(0x34108, out var references) &&
                WorldSceneryGroups.TryRead(layout.AsSpan(groups.Start, groups.Size),
                    layout.AsSpan(references.Start, references.Size), out var scenery))
                portSceneryGroups = scenery;
            if (source.PortDefaultScenery && portSceneryGroups == null)
                throw new InvalidDataException("Expected original World scenery groups.");
        }
        using var hash = IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
        hash.AppendData(layout);
        contactHash = hash;
        if (source.World) IndexWorldFiles();
        else IndexMostWanted(layout);
        contactBank = hash.GetHashAndReset();
        contactHash = null;
        stockContacts = new(IndexContacts);
        IndexSharedTextures();
        FinishIndex();
        foreach(var c in Chunks(layout,0,layout.Length))
        {
            motion.Read(c.Id,layout.AsSpan(c.Start,c.Size));
            if(c.Id==0x80034150)ReadVisibility(layout,c);
            if(c.Id==0xb0300100)ReadTextureAnimation(layout,c);
        }
        motion.Finish(solids.ContainsKey);
    }

    public MwWorld(MwSource source, CriterionWorld seacrest)
    {
        Source = source;
        hpr = seacrest;
        contactBank=seacrest.ContactBank;
        stockContacts=new(IndexContacts);
    }

    public float[]? CriterionLegacyPivot => hpr?.LegacyPivot;
    public bool IsCriterion => hpr!=null;
    internal CriterionTraffic? TransferTraffic => hpr?.Traffic;
    internal object? CriterionRouteView => hpr?.RouteView;
    public bool HasTransferContacts => hpr?.HasContacts==true || contactAreas.Count>0 || Installed!=null;
    public byte[] TransferContactBank => contactBank;

    public IEnumerable<List<StockContacts.Face>> TransferContacts()
    {
        if(hpr!=null) return hpr.ContactPages();
        if(Installed!=null) return Installed.TransferContacts();
        return ReadStockContactPages();
    }

    // Criterion sources keep contact bundles per section; the extractor writes one
    // contact file per page so the converter can build native collision.
    internal IEnumerable<List<StockContacts.Face>> SectionContacts(int section) =>
        hpr!=null ? hpr.ContactPagesFor(section) : TransferContacts();

    public MwWorld(MwSource source, InstalledWorld installed)
    {
        Source = source;
        Installed = installed;
    }

    private void ReadVisibility(byte[] b,Chunk container)
    {
        var rings=new Dictionary<int,float[][]>();
        var lists=new Dictionary<int,ushort[]>();
        foreach(var c in Chunks(b,container.Start,container.End))
        {
            if(c.Id is not (0x34152 or 0x34153))continue;
            bool polygons=c.Id==0x34152;
            for(int p=c.Start;p+20<=c.End;)
            {
                int at,n,id,pointOffset=28,listOffset;
                if(Source.Carbon)
                {
                    int padding=polygons?8:12;
                    if(b.AsSpan(p,padding).IndexOfAnyExcept((byte)0)>=0){p+=4;continue;}
                    at=p+padding;id=U16(b,at);
                    if(polygons)
                    {
                        n=U16(b,at+2);pointOffset=40;listOffset=0;
                        if(n is <3 or >256||at+pointOffset+n*8>c.End){p+=4;continue;}
                        p=at+pointOffset+8*n;
                    }
                    else
                    {
                        if(at+6>c.End)break;
                        n=Math.Max(b[at+2],Math.Max(b[at+3],b[at+4]));
                        listOffset=6;
                        if(n==0||at+listOffset+2*n>c.End){p+=4;continue;}
                        p=(at+listOffset+2*n+3)&~3;
                    }
                }
                else
                {
                    if(U32(b,p)!=11||U32(b,p+4)!=11){p+=4;continue;}
                    at=p+8;p+=8;
                    if(polygons){id=U16(b,at);n=U16(b,at+2);pointOffset=Source.Undercover||Source.World?40:28;listOffset=0;}
                    else if(Source.Ug2){id=U16(b,at);n=(int)U32(b,at+8);listOffset=12;}
                    else
                    {
                        id=U16(b,at+4);
                        listOffset=Source.Undercover||Source.World?12:10;
                        n=U16(b,at+listOffset-2);
                    }
                }
                if(id==0||n<=0||n>1024)continue;
                if(polygons)
                {
                    if(n<3||at+pointOffset+n*8>c.End)continue;
                    var ring=new float[n][];
                    bool valid=true;
                    for(int i=0;i<n;i++){
                        float x=F32(b,at+pointOffset+i*8),z=-F32(b,at+pointOffset+4+i*8);
                        if(!float.IsFinite(x)||!float.IsFinite(z)||Math.Abs(x)+Math.Abs(z)>100000){valid=false;break;}
                        ring[i]=[x,z];
                    }
                    if(valid)rings[id]=ring;
                }
                else
                {
                    if(at+listOffset+n*2>c.End)continue;
                    var list=new ushort[n];
                    for(int i=0;i<n;i++)list[i]=U16(b,at+listOffset+i*2);
                    lists[id]=list;
                }
            }
        }
        foreach(var (id,ring) in rings)
            if(lists.TryGetValue(id,out var sections)&&sections.Count(x=>areas.ContainsKey(x))>=2)
                visibility.Add(new(id,ring,sections));
    }

    private void IndexMostWanted(byte[] layout)
    {
        using var stream = OpenStream();
        if (Source.Ug2)
        {
            var chunks = Chunks(layout, 0, layout.Length);
            var overrides = chunks.FirstOrDefault(c => c.Id == 0x34107);
            var groups = chunks.FirstOrDefault(c => c.Id == 0x34108);
            ug2Groups.Read(layout.AsSpan(overrides.Start, overrides.Size), layout.AsSpan(groups.Start, groups.Size));
            foreach(var block in chunks.Where(c=>c.Id==0x34026))
            {
                var rows=Align(block,0,16);
                if(rows.Size%256!=0)throw new InvalidDataException("UG2 SmokeableInfo extent");
                for(int p=rows.Start;p<rows.End;p+=256)
                {
                    uint key=U32(layout,p+128);
                    float[] inertia=[F32(layout,p+48),F32(layout,p+68),F32(layout,p+88)];
                    float[] center=[F32(layout,p+176),F32(layout,p+180),F32(layout,p+184)];
                    ug2Physics.Add(key,new(key,Name(layout,p+8,24),F32(layout,p+32),inertia,center));
                }
            }
        }
        var table = Chunks(layout, 0, layout.Length).SingleOrDefault(c => c.Id == 0x34110);
        int stride = Source.Ug2 ? 80 : 92;
        if (table.Size == 0 || table.Size % stride != 0)
            throw new InvalidDataException("ワールドのセクション表を読み込めません。");
        for (int row = table.Start; row < table.End; row += stride)
        {
            int id = U16(layout, row + 8);
            long offset = U32(layout, row + 20);
            uint size = U32(layout, row + (Source.Ug2 ? 24 : 28));
            int center = row + (Source.Ug2 ? 36 : 40);
            float x = F32(layout,center), y = Source.Ug2||Source.Undercover||Source.Carbon ? F32(layout,center+8) : 0, z = -F32(layout,center+4);
            string name = Name(layout, row, Source.Ug2 ? 4 : 8);
            if ((!Source.Ug2 && (U32(layout, row + 16) != 1 || U32(layout, row + 24) != size)) || size > (Source.Carbon ? 384 : 128) << 20 ||
                offset + size > stream.Length || !float.IsFinite(x) || !float.IsFinite(z) ||
                name.Length == 0 || !areas.TryAdd(id, new Area(id, name, offset, (int)size)
                    { Min = Source.Undercover||Source.Carbon?new(float.PositiveInfinity):new(x,y,z),
                      Max = Source.Undercover||Source.Carbon?new(float.NegativeInfinity):new(x,y,z) }))
                throw new InvalidDataException("レイアウトとストリームのセクション表が一致しません。");
        }

        byte[] buffer = [];
        foreach (var area in areas.Values.OrderBy(a => Source.Undercover?a.Start:-a.Size))
        {
            bool largeCarbonPage = Source.Carbon && area.Size > 32 << 20;
            if (!largeCarbonPage && buffer.Length < area.Size) buffer = new byte[area.Size];
            var page = largeCarbonPage ? GC.AllocateUninitializedArray<byte>(area.Size) : buffer;
            stream.Position = area.Start;
            stream.ReadExactly(page.AsSpan(0, area.Size));
            IndexArea(page, area);
        }
    }

    private void IndexWorldFiles()
    {
        if (new FileInfo(Source.Path).Length != Source.Length)
            throw new InvalidDataException("NFS World の L5RA.BUN が保存時と一致しません。");
        var unbounded = new List<Area>();
        foreach (string file in WorldTracks.SectionFiles(Source.Path))
        {
            string name = Path.GetFileNameWithoutExtension(file)[11..];
            if (name.Length == 0) continue;
            var info = new FileInfo(file);
            if (info.Length is < 8 or > (128 << 20)) continue;
            var area = new Area(int.TryParse(name, out int id) ? id : -2, name, 0, (int)info.Length, file);
            IndexArea(Files.ReadFile(file, 128 << 20), area);
            if (area.Id < 0 || area.Placements.Count == 0) continue;
            if (IsFinite(area.Center)) areas.TryAdd(area.Id, area);
            else unbounded.Add(area);
        }
        // Large sheets exceed the local scenery bounds limit. Resolve after all
        // partitions have been indexed, since the solid may be in another file.
        foreach (var area in unbounded)
            if (area.Placements.Any(p => !p.EventOnly && !p.LibraryOnly &&
                solids.TryGetValue(p.Hash, out var solid) && solid.HasWorldWater))
                areas.TryAdd(area.Id, area);
    }

    private void IndexArea(byte[] buffer, Area area)
    {
        if (StockMovableSource && area.Id >= 0) area.StockMovables = ReadStockMovables(buffer, area);
        if (Source.World && area.Id >= 0)
        {
            area.WorldPhysicsKnown = ReadWorldMovables(buffer,area,out var worldMovables);
            area.WorldMovables=worldMovables;
        }
        foreach (var chunk in Chunks(buffer, 0, area.Size))
        {
            switch (chunk.Id)
            {
                case ModelPack: ReadSolidIndex(buffer, chunk, area); break;
                case 0x80135000 when Source.Ug2: ReadBayviewLights(buffer,chunk,area.Start); break;
                case Scenery when area.Id >= 0: ReadPlacements(buffer, chunk, area); break;
                case 0x34027 when Source.Ug2 && area.Id >= 0:
                    var rows=Align(chunk,area.Start,16);
                    if(rows.Size<16 || U32(buffer,rows.Start+12)*112L!=rows.Size-16)
                        throw new InvalidDataException("UG2 SmokeableSpawner extent");
                    for(int p=rows.Start+16;p<rows.End;p+=112)
                    {
                        var key=(U32(buffer,p+8), new Vector3(F32(buffer,p+96),F32(buffer,p+100),F32(buffer,p+104)));
                        uint physics=U32(buffer,p);
                        if(!ug2Physics.ContainsKey(physics) || !ug2Spawners.TryAdd(key,physics) && ug2Spawners[key]!=physics)
                            throw new InvalidDataException("UG2 SmokeableSpawner physics reference");
                    }
                    break;
                case 0x3b801 when !Source.Ug2 && area.Id >= 0: area.Contacts.Add(chunk); break;
                case 0x80034130 when Source.Ug2 && area.Id >= 0:
                    area.Contacts.AddRange(Chunks(buffer, chunk.Start, chunk.End).Where(child => child.Id == 0x34134 && child.Size > 0));
                    break;
                case TexturePack: ReadTextures(buffer, chunk, area.Start, area.File); break;
                case 0xb0300100: ReadTextureAnimation(buffer,chunk);break;
                case 0x37080: case 0x37090: case 0xe34010: motion.Read(chunk.Id,buffer.AsSpan(chunk.Start,chunk.Size)); break;
            }
        }
        if (area.Contacts.Count > 0 && contactAreas.TryAdd(area.Id, area))
            foreach (var chunk in area.Contacts) contactHash?.AppendData(buffer.AsSpan(chunk.Start, chunk.Size));
    }

    private void IndexSharedTextures()
    {
        IndexSharedTextures(Path.GetDirectoryName(Source.Path)!);
        if (Source.World && WorldTracks.ModNetBase(Source.Path) is { } original)
            IndexSharedTextures(Path.GetDirectoryName(original)!);
    }

    private void IndexSharedTextures(string tracks)
    {
        var global = Path.Combine(Path.GetDirectoryName(tracks) ?? tracks, "GLOBAL");
        foreach (string path in new[] { "GLOBALB.BUN", "InGameA.bun", "InGameB.bun", "InGameCommon.bun", "DYNTEX.BIN", "WMDYNTEX.BIN" }
                     .Select(name => Path.Combine(global, name))
                     .Concat(Directory.EnumerateFiles(tracks, "LOC*DYNTEX.BIN")))
        {
            var file = new FileInfo(path);
            if (!file.Exists || file.Length is <= 0 or > (32 << 20)) continue;
            var packData = Files.ReadFile(path, 32 << 20);
            foreach (var pack in Chunks(packData, 0, packData.Length))
            {
                if(pack.Id==TexturePack)ReadTextures(packData,pack,0,path);
                if(pack.Id==0xb0300100)ReadTextureAnimation(packData,pack);
            }
        }
    }

    private void ReadTextureAnimation(byte[] data,Chunk container)
    {
        var children=ChildChunks(data,container);
        var header=children.GetValueOrDefault(0x30300101u);
        var sets=children.GetValueOrDefault(0x30300102u);
        var frames=children.GetValueOrDefault(0x30300103u);
        if(header.Size<4||U32(data,header.Start)!=1||sets.Size%52!=0||frames.Size%16!=0)return;
        int cursor=frames.Start;
        for(int at=sets.Start;at<sets.End;at+=52)
        {
            uint hash=U32(data,at+24),count=U32(data,at+28),fps=U32(data,at+32);
            if(count>256||cursor+count*16>frames.End)return;
            if(count>=2&&fps is >0 and <=120)
            {
                var frameHashes=new long[count];
                for(int i=0;i<count;i++)frameHashes[i]=U32(data,cursor+i*16);
                sequences.TryAdd(hash,new((int)fps,frameHashes));
            }
            cursor+=(int)count*16;
        }
    }

    private void FinishIndex()
    {
        // Resolve original scenery identities before LOD replacement or batching.
        // A mixed or unresolved group keeps its contacts. Known race-only groups
        // follow the same free-roam omission as their source render placements.
        portSceneryGroups?.ResolveDormantBarriers(hash => solids.TryGetValue(hash, out var solid) &&
            (solid.Name.StartsWith("XO_TRACKBARRIER", StringComparison.OrdinalIgnoreCase) ||
             solid.Name.StartsWith("XOU_TRACKBARRIER", StringComparison.OrdinalIgnoreCase)));
        bool stockMw = !Source.World && !Source.Ug2 && !Source.Carbon && !Source.Undercover;
        var placedModels = occurrences.Concat(ug2EventPlacements).Select(entry => entry.Item1).ToHashSet();
        var undercoverAlternateLods = new HashSet<uint>();
        if (Source.Undercover)
        {
            foreach (var area in areas.Values)
            for (int i = 0; i < area.Placements.Count; i++)
            {
                var p = area.Placements[i];
                uint model = solids.ContainsKey(p.Hash) ? p.Hash : solids.ContainsKey(p.Lod1) ? p.Lod1 :
                    solids.ContainsKey(p.Lod2) ? p.Lod2 : p.Lod3;
                if (!solids.ContainsKey(model)) continue;
                undercoverAlternateLods.Add(p.Lod1);
                undercoverAlternateLods.Add(p.Lod2);
                undercoverAlternateLods.Add(p.Lod3);
                if (model == p.Hash) continue;
                // A fallback LOD uses the original scenery placement even when
                // its own model header records a different authoring pivot.
                area.Placements[i] = p with { Hash = model };
                placedModels.Add(model);
                occurrences.Add((model, p.Transform));
            }
        }
        foreach (var (area,solid) in ug2HeaderPlacements)
            if ((!undercoverAlternateLods.Contains(solid.Hash) || placedModels.Contains(solid.Hash)) &&
                (!placedModels.Contains(solid.Hash) || !Source.Ug2 && solid.Name.StartsWith("TRN_",StringComparison.OrdinalIgnoreCase)) &&
                occurrences.Add((solid.Hash,solid.Transform)))
                area.Placements.Add(new Placement(solid.Hash,solid.Transform,
                    Source.Ug2&&!solid.Name.StartsWith("TRN_",StringComparison.OrdinalIgnoreCase)));
        ug2HeaderPlacements.Clear();
        foreach (var area in areas.Values)
        {
            if (portSceneryGroups != null)
            {
                for (int index = 0; index < area.Placements.Count; index++)
                {
                    var p = area.Placements[index];
                    if (solids.ContainsKey(p.Hash)) continue;
                    uint selected = solids.ContainsKey(p.Lod1) ? p.Lod1 :
                        solids.ContainsKey(p.Lod2) ? p.Lod2 : p.Lod3;
                    ObservePortWindLod(area.Id, p.Hash, p.Transform, selected, p.EventOnly);
                    area.Placements[index] = p with { Hash = selected };
                }
            }
            if (Source.World)
                area.Placements.RemoveAll(p=>p.EventOnly && (!solids.TryGetValue(p.Hash,out var eventSolid) ||
                    !(eventSolid.Name.StartsWith("XO_TRACKBARRIER",StringComparison.OrdinalIgnoreCase) ||
                      eventSolid.Name.StartsWith("XOU_TRACKBARRIER",StringComparison.OrdinalIgnoreCase))));
            if (Source.Ug2)
            {
                area.Placements.RemoveAll(p=>p.EventOnly && occurrences.Contains((p.Hash,p.Transform)));
                for(int i=0;i<area.Placements.Count;i++)
                {
                    var p=area.Placements[i];
                    area.Placements[i]=p with {Movable=ug2Spawners.ContainsKey((p.Hash,p.Transform.Translation))};
                }
            }
            foreach (var placement in area.Placements)
                if (solids.TryGetValue(placement.Hash, out var solid) && IsGlobalBackdrop(solid))
                {
                    backdrop.Placements.Add(placement);
                    if(Source.Ug2 && !placement.EventOnly && !placement.LibraryOnly &&
                        solid.Name.StartsWith("PAN_",StringComparison.OrdinalIgnoreCase))
                        bayviewPanorama.Add((area.Id,placement.Hash,placement.Transform));
                }
            area.Placements.RemoveAll(p => !solids.TryGetValue(p.Hash, out var solid) || IsGlobalBackdrop(solid) ||
                (stockMw || Source.World) && IsReflectionProxy(solid.Name));
            foreach (var placement in area.Placements)
            {
                if (placement.LibraryOnly) continue;
                var solid = solids[placement.Hash];
                var min = solid.Min; var max = solid.Max;
                if (!float.IsFinite(min.X+min.Y+min.Z+max.X+max.Y+max.Z) ||
                    min.X > max.X || min.Y > max.Y || min.Z > max.Z || Vector3.DistanceSquared(min,max)>25000f*25000f)
                {
                    min = new(-2); max = new(2);
                }
                for (int mask = 0; mask < 8; mask++)
                {
                    var point = Vector3.Transform(new((mask&1)==0?min.X:max.X,(mask&2)==0?min.Y:max.Y,
                        (mask&4)==0?min.Z:max.Z), placement.Transform);
                    if (!float.IsFinite(point.X+point.Y+point.Z)) continue;
                    var editor = new Vector3(point.X,point.Z,-point.Y);
                    area.DrawMin = Vector3.Min(area.DrawMin,editor);
                    area.DrawMax = Vector3.Max(area.DrawMax,editor);
                }
            }
            if (Source.World && !IsFinite(area.Center) && IsFinite(area.DrawMin) && IsFinite(area.DrawMax))
            {
                area.Include(area.DrawMin);
                area.Include(area.DrawMax);
            }
        }
        foreach (var solid in solids.Values.Where(s => !placedModels.Contains(s.Hash)))
        {
            if (!Source.World && IsBackdrop(solid.Name)) backdrop.Placements.Add(new Placement(solid.Hash, solid.Transform));
        }
        occurrences.Clear();
        ug2EventPlacements.Clear();
        if (PlacementCount == 0) throw new InvalidDataException("MWの描画用メッシュが見つかりません。");
    }

    private FileStream OpenStream()
    {
        var stream = new FileStream(Source.Path, FileMode.Open, FileAccess.Read, FileShare.Read,
            64 * 1024, FileOptions.RandomAccess);
        if (stream.Length == Source.Length) return stream;
        stream.Dispose();
        throw new InvalidDataException("参照先のストリームのサイズが変わっています。");
    }

    private void ReadSolidIndex(byte[] data, Chunk pack, Area area)
    {
        foreach (var chunk in Chunks(data, pack.Start, pack.End).Where(c => c.Id == Model))
        {
            var header = Align(Chunks(data, chunk.Start, chunk.End).FirstOrDefault(c => c.Id == ModelHeader), area.Start, 16);
            int nameOffset = Source.Undercover ? 200 : Source.Ug2 ? 164 : 160;
            if (header.Size <= nameOffset || data[header.Start + 12] != (Source.Undercover?0x19:0x16)) continue;
            int start = header.Start;
            uint hash = U32(data, start + 16);
            string name = Name(data, start + nameOffset, header.Size - nameOffset);
            Matrix4x4 transform = new(
                F32(data,start+64),F32(data,start+68),F32(data,start+72),0,
                F32(data,start+80),F32(data,start+84),F32(data,start+88),0,
                F32(data,start+96),F32(data,start+100),F32(data,start+104),0,
                F32(data,start+112),F32(data,start+116),F32(data,start+120),1);
            var min = new Vector3(F32(data,start+32),F32(data,start+36),F32(data,start+40));
            var max = new Vector3(F32(data,start+48),F32(data,start+52),F32(data,start+56));
            bool hasWater = false;
            uint panoramaTexture = 0;
            if (Source.World && !solids.ContainsKey(hash) && ReadWorldVertexBounds(data,chunk,area.Start,IsBackdrop(name),out hasWater,out panoramaTexture) is { } bounds)
                (min,max) = bounds;
            var solid = new Solid(hash, name, area.File, area.Start + chunk.Start, chunk.Size, transform,min,max,hasWater,panoramaTexture);
            if (solids.TryAdd(hash,solid) && Source.Ug2 && name.StartsWith("XO_TRAFFICLIGHTC_",StringComparison.Ordinal))
                ReadBayviewSignalMarker(data,chunk,area.Start,solid);
            if(Source.Ug2||Source.Undercover)ug2HeaderPlacements.Add((area,solid));
            if(Source.Undercover&&IsWorldPlacementSurface(name))
                IncludeUndercoverBounds(area,data,start+32,start+48,transform);
        }
    }

    private static (Vector3 Min, Vector3 Max)? ReadWorldVertexBounds(byte[] data, Chunk model, long baseOffset,
        bool panorama, out bool hasWater, out uint panoramaTexture)
    {
        hasWater = false;
        panoramaTexture = 0;
        var geometry = Chunks(data,model.Start,model.End).FirstOrDefault(c=>c.Id==0x80134100);
        var parts = Chunks(data,geometry.Start,geometry.End).Select(c=>Align(c,baseOffset,16)).ToArray();
        var materials = parts.FirstOrDefault(c=>c.Id==0x134B02);
        var streams = parts.Where(c=>c.Id==0x134B01).ToArray();
        const int materialSize=116;
        if (materials.Size==0 || materials.Size%materialSize!=0 || streams.Length==0) return null;
        // A diffuse ocean-edge sheet is artwork, not an animated WATER draw.
        // Keep its authored texture key until all texture packs are indexed.
        if (panorama && materials.Size == materialSize && U32(data,materials.Start+8) == 0)
        {
            var refs = Chunks(data,model.Start,model.End).FirstOrDefault(c=>c.Id==0x134012);
            int texture = data[materials.Start+40]*8;
            if (texture+4 <= refs.Size) panoramaTexture = U32(data,refs.Start+texture);
        }
        var groups = new List<(uint Effect,int Count)>();
        for (int at=materials.Start;at<materials.End;at+=materialSize)
        {
            uint effect=U32(data,at+8),count=U32(data,at+64);
            if (effect == WorldWaterEffect && count > 0) hasWater = true;
            if (count>65536) return null;
            if (groups.Count==0||groups[^1].Effect!=effect)groups.Add((effect,(int)count));
            else groups[^1]=(effect,groups[^1].Count+(int)count);
        }
        if (groups.Count!=streams.Length)return null;
        var transforms = parts.Where(c => c.Id == 0x134C05).ToArray();
        var matrices = parts.FirstOrDefault(c => c.Id == 0x134C06);
        if (transforms.Length > streams.Length) throw new InvalidDataException("World transformation stream count.");
        Vector3 min=new(float.PositiveInfinity),max=new(float.NegativeInfinity);
        for (int i=0;i<streams.Length;i++)
        {
            var stream=streams[i];
            int count=groups[i].Count;
            if (count<=0||stream.Size%count!=0)return null;
            int stride=stream.Size/count;
            if (stride<12||stride>128||stride%4!=0)return null;
            var positions = new Vector3[count];
            for(int p=stream.Start;p<stream.End;p+=stride)
            {
                var v=WorldVertexPosition(data,p,groups[i].Effect);
                if (!float.IsFinite(v.X+v.Y+v.Z)) return null;
                positions[(p-stream.Start)/stride] = v;
            }
            if (i < transforms.Length) WorldVertexTransforms.Apply(positions,
                data.AsSpan(transforms[i].Start, transforms[i].Size), data.AsSpan(matrices.Start, matrices.Size));
            foreach (var v in positions) { min=Vector3.Min(min,v);max=Vector3.Max(max,v); }
        }
        return (min,max);
    }

    // Only the original World port adapter retains sway metadata. An editor
    // build without the adapter has no callback or per-instance allocation.
    partial void ObservePortWind(int sourceSection, ushort section, int ordinal, long sourceOffset,
        uint model, Matrix4x4 transform, uint flags, byte amplitude, byte speed, bool retained);
    partial void ObservePortWindLod(int sourceSection, uint model, Matrix4x4 transform, uint selected, bool eventOnly);

    private void ReadPlacements(byte[] data, Chunk pack, Area area)
    {
        var parts = ChildChunks(data, pack);
        var names = parts.GetValueOrDefault(0x34102u);
        var placements = Align(parts.GetValueOrDefault(0x34103u), area.Start, 16);
        var header = parts.GetValueOrDefault(0x34101u);
        ushort packNumber = Source.Ug2 && header.Size >= 14 ? U16(data,header.Start+12) : (ushort)0;
        ushort worldSection = portSceneryGroups != null && header.Size >= 14
            ? U16(data, header.Start + 12) : (ushort)0;
        int stride = Source.World||Source.Undercover||Source.Carbon ? 96 : 64;
        int nameSize = Source.Ug2 ? 68 : 72;
        if (names.Size % nameSize != 0 || placements.Size % stride != 0) return;
        for (int at = placements.Start; at < placements.End; at += stride)
        {
            int ordinal = (at - placements.Start) / stride;
            int lookup = U16(data, at + (Source.Undercover ? 30 : Source.World||Source.Carbon ? 84 : Source.Ug2 ? 24 : 62));
            if (lookup >= names.Size / nameSize) continue;
            uint hash = U32(data, names.Start + nameSize * lookup + (Source.Ug2 ? 32 : 24));
            portSceneryGroups?.ObserveModel(worldSection, checked((ushort)ordinal), hash);
            bool dormantWorld = portSceneryGroups != null &&
                !portSceneryGroups.Visible(worldSection, checked((ushort)ordinal), U32(data, at + 12));
            // Free-roam conversion omits dormant scenery. The editor retains
            // race walls, with identity resolved after all model packs load.
            if (dormantWorld && Source.PortDefaultScenery) continue;
            float x = F32(data, at + 32), y = F32(data, at + 36), z = F32(data, at + 40);
            if (!float.IsFinite(x) || !float.IsFinite(y) || !float.IsFinite(z)) continue;
            float Axis(int n) => Source.Undercover ? F32(data, at + 48 + n / 3 * 16 + n % 3 * 4) :
                Source.World||Source.Carbon ? F32(data, at + 44 + n * 4) : (short)U16(data, at + 44 + n * 2) / 8192f;
            Matrix4x4 transform = new(
                Axis(0),Axis(1),Axis(2),0, Axis(3),Axis(4),Axis(5),0, Axis(6),Axis(7),Axis(8),0, x,y,z,1);
            bool eventOnly = dormantWorld || Source.Ug2 && ug2Groups.EventOnly(packNumber, (at-placements.Start)/stride);
            int lod = names.Start + nameSize * lookup + 28;
            bool retain = (eventOnly ? ug2EventPlacements : occurrences).Add((hash, transform));
            if (portSceneryGroups != null && !eventOnly && (U32(data, at + 12) & 0x4000u) != 0)
                ObservePortWind(area.Id, worldSection, ordinal, area.Start + at, hash, transform,
                    U32(data, at + 12), data[at + 0x59], data[at + 0x5a], retain);
            var propKey = ((int)worldSection, ordinal);
            bool prop = Source.PortPropSelection?.Contains(propKey) == true;
            if (prop && ((U32(data, at + 12) & 0x40000000u) == 0 ||
                    !portProps.TryAdd(propKey, retain)))
                throw new InvalidDataException($"Ambiguous original World movable placement {propKey}.");
            if (retain)
                area.Placements.Add(new Placement(hash, transform, EventOnly:eventOnly,
                    Movable:Source.Ug2 && ug2Groups.Movable(packNumber,(at-placements.Start)/stride) ||
                        StockMovableSource && area.StockMovables.Contains((pack.Start, ordinal)) ||
                        Source.World && area.WorldMovables.Contains((pack.Start,ordinal)),
                    Lod1:Source.Undercover || portSceneryGroups != null ? U32(data, lod) : 0,
                    Lod2:Source.Undercover || portSceneryGroups != null ? U32(data, lod + 4) : 0,
                    Lod3:Source.Undercover || portSceneryGroups != null ? U32(data, lod + 8) : 0, PortProp:prop,
                    PhysicsKnown:Source.World && area.WorldPhysicsKnown));
            if(Source.Undercover)IncludeUndercoverBounds(area,data,at,at+16,Matrix4x4.Identity);
            if (Source.Carbon)IncludeUndercoverBounds(area,data,at,at+16,Matrix4x4.Identity);
            if (Source.World)
            {
                float bx = F32(data, at), by = F32(data, at + 4), bz = F32(data, at + 8);
                float ax = F32(data, at + 16), ay = F32(data, at + 20), az = F32(data, at + 24);
                if (float.IsFinite(ax+ay+az+bx+by+bz) && Math.Abs(ax-bx)<1600 && Math.Abs(ay-by)<1600 &&
                    Math.Abs(ax)+Math.Abs(ay)<60000 && Math.Abs(bx)+Math.Abs(by)<60000)
                { area.Include(new(bx,bz,-by)); area.Include(new(ax,az,-ay)); }
            }
        }
    }

    private static void IncludeUndercoverBounds(Area area,byte[] data,int low,int high,Matrix4x4 transform)
    {
        var min=new Vector3(F32(data,low),F32(data,low+4),F32(data,low+8));
        var max=new Vector3(F32(data,high),F32(data,high+4),F32(data,high+8));
        if(!float.IsFinite(min.X+min.Y+min.Z+max.X+max.Y+max.Z)||Vector3.DistanceSquared(min,max)>1800*1800||
            min.X>max.X||min.Y>max.Y||min.Z>max.Z)return;
        for(int mask=0;mask<8;mask++)
        {
            var p=Vector3.Transform(new Vector3((mask&1)==0?min.X:max.X,(mask&2)==0?min.Y:max.Y,(mask&4)==0?min.Z:max.Z),transform);
            if(!float.IsFinite(p.X+p.Y+p.Z)||Math.Abs(p.X)+Math.Abs(p.Y)>60000||Math.Abs(p.Z)>4000)return;
            area.Include(new(p.X,p.Z,-p.Y));
        }
    }

    private void ReadTextures(byte[] data, Chunk pack, long offset, string? path = null)
    {
        var children = ChildChunks(data, pack);
        var info = children.GetValueOrDefault(0xB3310000u);
        var pixels = children.GetValueOrDefault(0xB3320000u);
        var fields = ChildChunks(data, info);
        var header = fields.GetValueOrDefault(0x33310004u);
        var formats = fields.GetValueOrDefault(0x33310005u);
        var bitmap = Chunks(data, pixels.Start, pixels.End).FirstOrDefault(c => c.Id == 0x33320002u);
        if(Source.Undercover||Source.Carbon)
        {
            if(bitmap.Size<=120||formats.Size%24!=0)return;
            bitmap=new Chunk(bitmap.Id,bitmap.Start+120,bitmap.Size-120);
            int position=header.Start;
            for(int i=0;i<formats.Size/24&&position+89<=header.End;i++)
            {
                int nameLength=data[position+88];
                if(position+89+nameLength>header.End)break;
                AddTexture(offset,path,bitmap,U32(data,position+12),Name(data,position+89,nameLength),
                    U16(data,position+40),U16(data,position+42),U32(data,formats.Start+i*24+12),
                    U32(data,position+20),U32(data,position+28),data[position+50],data[position+57],data[position+58]);
                ReadTextureScroll(data,U32(data,position+12),position+54,position+60);
                position+=89+nameLength;
            }
            return;
        }
        if (Source.World)
        {
            if (bitmap.Size <= 120) return;
            bitmap = new Chunk(bitmap.Id, bitmap.Start + 120, bitmap.Size - 120);
            int at = header.Start;
            for (int i = 0; i < formats.Size / 32 && at + 145 <= header.End; i++)
            {
                int nameLength = data[at + 144];
                if (at + 145 + nameLength > header.End) break;
                AddTexture(offset, path, bitmap, U32(data, at + 12), Name(data, at + 145, nameLength),
                    (int)U32(data, at + 32), (int)U32(data, at + 36), U32(data, formats.Start + 32*i + 12),
                    U32(data, at + 80), U32(data, at + 76), data[at + 49], data[at + 56], data[at + 57]);
                ReadTextureScroll(data,U32(data,at+12),at+53,at+60);
                at += 145 + nameLength;
            }
            return;
        }
        if (header.Size % 124 != 0) header = Align(header, offset, 16);
        if (formats.Size % 32 != 0) formats = Align(formats, offset, 16);
        if (header.Size % 124 != 0 || formats.Size % 32 != 0 || bitmap.Size == 0) return;
        var aligned = Align(bitmap, offset, 128);
        if (data.AsSpan(bitmap.Start, aligned.Start - bitmap.Start).IndexOfAnyExcept((byte)0x11) < 0)
            bitmap = aligned;
        for (int n = 0; n < Math.Min(header.Size / 124, formats.Size / 32); n++)
        {
            int at = header.Start + n * 124;
            uint codec = U32(data, formats.Start + n * 32 + 20), hash = U32(data, at + 36);
            if(Source.Ug2)
            {
                BayviewTiling.TryAdd(hash,data[at+79]);
                BayviewTextureStates.TryAdd(hash,new(data[at+87],data[at+81]));
            }
            ReadTextureScroll(data,hash,at+82,at+88);
            if(Source.Ug2 && codec == 41)
            {
                uint start=U32(data,at+48),palette=U32(data,at+52);
                int w=U16(data,at+68),h=U16(data,at+70);
                if(w is >0 and <=4096 && h is >0 and <=4096 && (long)start+w*h<=bitmap.Size && (long)palette+1024<=bitmap.Size)
                    textures.TryAdd(hash,new Texture(Name(data,at+12,20),path,offset+bitmap.Start+start,w*h,w,h,0x41424752,1,0,offset+bitmap.Start+palette));
                continue;
            }
            AddTexture(offset, path, bitmap, U32(data, at + 36), Name(data, at + 12, 20),
                U16(data, at + 68), U16(data, at + 70), codec,
                U32(data, at + 48), U32(data, at + 56), data[at + 78], data[at + 85], data[at + 86]);
        }
    }

    private void ReadTextureScroll(byte[] data,uint hash,int mode,int fields)
    {
        if(data[mode] is not (1 or 2))return;
        float u=(short)U16(data,fields+2)/256f,v=(short)U16(data,fields+4)/256f;
        if(u==0&&v==0)return;
        float step=(short)U16(data,fields)/256f;
        scrolls.TryAdd(hash,new(step>0?step:1,u,v,data[mode]==2));
    }

    private void AddTexture(long offset, string? path, Chunk bitmap, uint hash, string name,
        int width, int height, uint codec, uint start, uint storedBytes, byte mipCount, byte alphaUsage, byte alphaBlend)
    {
        int blockBytes = codec switch { 0x31545844 => 8, 0x33545844 or 0x35545844 => 16, _ => 0 };
        if (blockBytes == 0 || width is < 1 or > 4096 || height is < 1 or > 4096) return;
        long available = Math.Min((long)storedBytes, bitmap.Size - (long)start);
        int bytes = 0, levels = 0;
        for (int w = width, h = height; levels < Math.Clamp((int)mipCount, 1, 13); w = Math.Max(1, w / 2), h = Math.Max(1, h / 2))
        {
            int levelSize = ((w + 3) / 4) * ((h + 3) / 4) * blockBytes;
            if (bytes + levelSize > available) break;
            bytes += levelSize;
            levels++;
            if (w == 1 && h == 1) break;
        }
        if (levels == 0) return;
        byte alpha = alphaBlend switch { 1 => 2, 2 => 3, _ when alphaUsage == 1 => 1, _ => 0 };
        var candidate = new Texture(name, path, offset + bitmap.Start + start,
            bytes, width, height, codec, levels, alpha,
            DeclaredBytes: storedBytes == available ? storedBytes : 0);
        if (textures.TryAdd(hash, candidate) || !Source.PortDefaultScenery) return;
        var current = textures[hash];
        if (!name.Equals(current.Name, StringComparison.OrdinalIgnoreCase) ||
            Math.Abs((long)width * current.Height - (long)height * current.Width) > Math.Max(width, height))
            return;
        bool retainsAlpha = current.Alpha == 0 || alpha != 0 ||
            (current.Codec is 0x33545844 or 0x35545844 && codec is 0x33545844 or 0x35545844);
        if (!retainsAlpha) return;
        bool improvesSize = width >= current.Width && height >= current.Height &&
            (width > current.Width || height > current.Height);
        bool improvesMips = width == current.Width && height == current.Height &&
            codec == current.Codec && levels > current.Mips;
        if (improvesSize || improvesMips)
            textures[hash] = candidate with { Alpha = current.Alpha };
    }

    public Stream? GetTexture(uint hash)
    {
        if (hpr != null) return hpr.GetTexture(hash);
        if (Installed != null) return Installed.ReadTexture(hash);
        if (Source.Undercover && undercoverCutouts.TryGetValue(hash, out var pair)) return UndercoverPixels(pair);
        if (!textures.TryGetValue(hash, out var texture)) return null;
        using var file = texture.Pack == null ? OpenStream() : File.OpenRead(texture.Pack);
        file.Position = texture.Offset;
        var result = new MemoryStream(20 + texture.Size);
        using var writer = new BinaryWriter(result, Encoding.UTF8, leaveOpen: true);
        writer.Write(texture.Width);
        writer.Write(texture.Height);
        writer.Write(texture.Codec);
        writer.Write((int)texture.Alpha);
        writer.Write(texture.Mips);
        byte[] bytes = new byte[texture.Size];
        file.ReadExactly(bytes);
        if(texture.Palette>=0)
        {
            file.Position=texture.Palette;
            Span<byte> palette=stackalloc byte[1024];
            file.ReadExactly(palette);
            var rgba=new byte[bytes.Length*4];
            for(int i=0;i<bytes.Length;i++)
            {
                int c=bytes[i]*4,p=i*4;
                rgba[p]=palette[c+2];rgba[p+1]=palette[c+1];rgba[p+2]=palette[c];rgba[p+3]=255;
            }
            writer.Write(rgba);
        }else writer.Write(bytes);
        result.Position = 0;
        return result;
    }

    public Stream? GetRenderTexture(long hash) => Installed == null ? GetTexture(checked((uint)hash)) : Installed.ReadTexture(hash);

    public Stream? GetSection(int id)
    {
        if (hpr != null) return hpr.GetSection(id);
        if (Installed != null) return Installed.ReadPage(id);
        var area = id == -1 ? backdrop : areas.GetValueOrDefault(id);
        return area == null ? null : BuildBatches(area.Placements, area.Id >= 0 && (Source.World||Source.Ug2||Source.Undercover||Source.Carbon));
    }

    public Stream GetAssembly()
    {
        var placements = AssemblyAreas().SelectMany(area => area.Placements).Where(placement => !placement.LibraryOnly);
        return BuildBatches(placements, assembly: true);
    }

    private IEnumerable<Area> AssemblyAreas()
    {
        if (Source.AssemblySections != null)
        {
            var names = Source.AssemblySections.ToHashSet(StringComparer.OrdinalIgnoreCase);
            return areas.Values.Where(area => names.Contains(area.Name));
        }
        if (Source.AssemblyGroups == null) return areas.Values;
        return areas.Values.Where(area => area.Name.Length > 1 && Source.AssemblyGroups.Contains(area.Name[0]) &&
            int.TryParse(area.Name.AsSpan(1), out int tile) && tile is >= 21 and < 40);
    }

    public Stream ReadContacts(float[] center, float radius, float height)
    {
        if (Installed != null) return Installed.ReadContacts(center, radius, height);
        if (center.Length != 3 || center.Any(value => !float.IsFinite(value) || Math.Abs(value) > 100000) ||
            !float.IsFinite(radius) || radius is < 5 or > 360 || !float.IsFinite(height) || height is < 5 or > 300)
            throw new InvalidDataException("接触判定の表示範囲が無効です。");
        var eye = new Vector3(center[0], center[1], center[2]);
        var reach = new Vector3(radius, height, radius);
        var rows = new List<StockContacts.Row>();
        var index = stockContacts!.Value;
        foreach (var page in index.Pages)
        {
            if (!Intersects(page.Min, page.Max)) continue;
            for (int i = 0; i < page.Faces.Count; i++)
            {
                var face = page.Faces[i];
                if (Intersects(Vector3.Min(face.A, Vector3.Min(face.B, face.C)),
                    Vector3.Max(face.A, Vector3.Max(face.B, face.C))))
                    rows.Add(new(page.First + (uint)i, face));
            }
        }
        return StockContacts.WriteWindow(contactBank, rows.OrderBy(row =>
            Vector3.DistanceSquared(eye, (row.Face.A + row.Face.B + row.Face.C) / 3)), index.Materials, Source.Ug2);

        bool Intersects(Vector3 min, Vector3 max) => min.X <= eye.X + reach.X && min.Y <= eye.Y + reach.Y &&
            min.Z <= eye.Z + reach.Z && max.X >= eye.X - reach.X && max.Y >= eye.Y - reach.Y && max.Z >= eye.Z - reach.Z;
    }

    private ContactIndex IndexContacts()
    {
        return BuildContactIndex(TransferContacts());
    }

    private IEnumerable<List<StockContacts.Face>> ReadStockContactPages(Func<Area,bool>? include = null)
    {
        using var stream = Source.World ? null : OpenStream();
        foreach (var area in contactAreas.Values.OrderBy(area=>area.Id))
        {
            if (include != null && !include(area)) continue;
            using var local=area.File==null?null:File.OpenRead(area.File);
            var input=local??stream!;
            foreach(var chunk in area.Contacts)
            {
                var bytes=GC.AllocateUninitializedArray<byte>(chunk.Size);
                input.Position=area.Start+chunk.Start;
                input.ReadExactly(bytes);
                yield return Source.Ug2?StockContacts.Underground2(bytes):
                    StockContacts.Carp(bytes,Source.Undercover,portSceneryGroups?.InactiveWalls,portSceneryGroups?.SeasonalContacts);
            }
        }
    }

    private static ContactIndex BuildContactIndex(IEnumerable<List<StockContacts.Face>> source)
    {
        var pages = new List<ContactPage>();
        var materials = new HashSet<uint>();
        uint first = 0;
        foreach (var faces in source)
        {
                if (faces.Count == 0) continue;
                Vector3 min = new(float.PositiveInfinity), max = new(float.NegativeInfinity);
                foreach (var face in faces)
                {
                    materials.Add(face.Surface);
                    min = Vector3.Min(min, Vector3.Min(face.A, Vector3.Min(face.B, face.C)));
                    max = Vector3.Max(max, Vector3.Max(face.A, Vector3.Max(face.B, face.C)));
                }
                pages.Add(new(first, faces, min, max));
                first = checked(first + (uint)faces.Count);
        }
        return new(pages, materials.Order().ToArray());
    }

    public Stream GetAssemblyCollision()
    {
        var result = new MemoryStream();
        if (!Source.Ug2) return result;
        using var source = OpenStream();
        foreach (var area in AssemblyAreas())
        {
            var page = new byte[area.Size];
            source.Position = area.Start;
            source.ReadExactly(page);
            foreach (var chunk in Chunks(page, 0, page.Length).Where(chunk => chunk.Id == 0x80034130))
                foreach (var polygons in Chunks(page, chunk.Start, chunk.End).Where(chunk => chunk.Id == 0x34134))
                {
                    if (polygons.Size % 32 != 0) throw new InvalidDataException("UG2 の衝突ポリゴンを読み込めません。");
                    result.Write(page.AsSpan(polygons.Start, polygons.Size));
                }
        }
        result.Position = 0;
        return result;
    }

    public object GetAssemblyCarp()
    {
        var folder = Path.GetDirectoryName(Source.Path)!;
        var path = Source.Ug2
            ? Path.Combine(folder,"ROUTES"+Source.Region,"RoutesAll.bin")
            : Path.Combine(folder,Source.LayoutName);
        if (!File.Exists(path) && Source.Ug2) path=Path.Combine(Path.GetDirectoryName(path)!,"RoutesFreeRoam.bin");
        if (!File.Exists(path)) return Array.Empty<object>();
        NativeGraph graph;
        try { graph=NativeGraph.Read(Files.ReadFile(path,32<<20),Path.GetFileName(path)); }
        catch (InvalidDataException) { return Array.Empty<object>(); }
        var covered = AssemblyAreas().Select(a=>a.Center).Where(c=>float.IsFinite(c.X+c.Y+c.Z)).ToArray();
        if(covered.Length==0)return Array.Empty<object>();
        bool Near(float[] p) => covered.Any(c => (p[0]-c.X)*(p[0]-c.X)+(p[2]-c.Z)*(p[2]-c.Z) < 360*360);
        var inRegion=graph.Nodes.Select(Near).ToArray();
        return graph.Edges.Select((edge,i)=>(edge,i)).Where(e=>inRegion[e.edge[0]]&&inRegion[e.edge[1]])
            .Select(e=>{
                var start=graph.Nodes[e.edge[0]];var end=graph.Nodes[e.edge[1]];
                var native=graph.Links.Count>e.i?graph.Links[e.i]:null;
                float[] At(float t)=>start.Select((v,k)=>v+(end[k]-v)*t).ToArray();
                return new { id=e.i, control=new[]{start,native?.c1??At(1f/3),native?.c2??At(2f/3),end},
                    flags=native?.flags??0, speed=graph.IsRoutes?graph.Speeds[e.edge[0]]:48 };
            }).ToArray();
    }

    public Stream? GetAnimatedAsset(long hash) => Installed != null ? Installed.ReadAnimatedModel(hash) :
        hash is >0 and <=uint.MaxValue&&solids.ContainsKey((uint)hash)
            ? BuildBatches([new Placement((uint)hash,Matrix4x4.Identity)]) : null;

    public Stream? GetAsset(uint hash) =>
        solids.TryGetValue(hash,out var solid) && AssetCategory(solid.Name) != null
            ? BuildBatches([new Placement(hash, Matrix4x4.Identity)]) : null;

    private Stream BuildBatches(IEnumerable<Placement> placements, bool includeGround = false, bool assembly = false,bool vertexColors=false,
        Action<Layer,uint,int,int,Placement,long>? indexRun=null,Func<Placement,uint,long,bool>? skipFace=null)
    {
        using var file = Source.World ? null : OpenStream();
        var batches = new Dictionary<(Layer Layer, uint Texture), Batch>();
        var processed = new Dictionary<uint, Mesh?>();
        foreach (var placement in placements)
        {
            var solid = solids[placement.Hash];
            if (!processed.TryGetValue(placement.Hash, out var mesh))
            {
                using var local = solid.File == null ? null : File.OpenRead(solid.File);
                mesh = ReadMesh(local ?? file!, solid);
                if (vertexColors && mesh != null && bayviewSignalMarkers.TryGetValue(solid.Hash,out var marker) &&
                    textures.ContainsKey(BayviewWarningLens))
                    mesh = BayviewSignalLens(mesh,marker);
                processed.Add(placement.Hash, mesh);
            }
            if (mesh == null) continue;
            bool mirror = placement.Transform.GetDeterminant() < 0;
            bool supportsPlacement = includeGround && IsWorldPlacementSurface(solid.Name);
            bool edge = IsWorldOceanEdge(solid);
            foreach (var material in mesh.Materials)
            {
                if (Source.PortDefaultScenery && WorldSceneryGroups.IsEmbeddedHolidayTexture(material.Texture)) continue;
                var textureName = TextureName(material.Texture) ?? "";
                var category = placement.EventOnly ? Layer.RaceBarriers : placement.LibraryOnly ? Layer.AssetLibrary : material.VertexShadow ? Layer.Shadows :
                    material.WorldWater ? Layer.Water :
                    edge ? Layer.Backdrop :
                    assembly && Source.World ? ClassifyWorldPlacement(placement,solid.Name,textureName) :
                    Source.Undercover || Source.Carbon ? ClassifyNewerWorld(solid.Name,textureName) :
                    StockMovableLayers ? ClassifyStockPlacement(placement, solid.Name, textureName) :
                    Classify(solid.Name,textureName, Source.SceneryLayerVersion == 1 && !Source.World && !Source.Ug2);
                // In UG2 race barriers have per-instance group membership. The
                // other barrier meshes include physical medians and guardrails.
                if (Source.Ug2 && category == Layer.BarrierWalls) category = Layer.Props;
                // One solid may contain stairs, banks and water, even sharing a
                // diffuse texture. A name match cannot override its other runs.
                if (solid.HasWorldWater && !material.WorldWater && category == Layer.Water)
                    category = Classify(solid.Name, textureName, corrected: true, inferWater: false);
                if (assembly && (category is Layer.RaceBarriers or Layer.Shadows || category == Layer.Backdrop && !edge)) continue;
                if (assembly && category == Layer.BarrierWalls && (
                        textureName.StartsWith("SFX_TRACKBARRIER", StringComparison.OrdinalIgnoreCase) ||
                        solid.Name.StartsWith("XO_TRACKBARRIER", StringComparison.OrdinalIgnoreCase) ||
                        solid.Name.StartsWith("XOU_TRACKBARRIER", StringComparison.OrdinalIgnoreCase))) continue;
                Append((category,material.Texture),material);
                if ((supportsPlacement||(Source.Undercover||Source.Carbon)&&includeGround&&category==Layer.Roads) && category is not (Layer.Water or Layer.RaceBarriers or Layer.Shadows or Layer.BarrierWalls or Layer.AssetLibrary))
                    Append((Layer.PlacementGround,0),material);
            }

            void Append((Layer,uint) key, Material material)
            {
                if (!batches.TryGetValue(key, out var batch)) batches[key] = batch = new Batch();
                indexRun?.Invoke(key.Item1,key.Item2,batch.Indices.Count/3,material.Count/3,placement,mesh.IndexOffset+material.FirstIndex*2L);
                var vertices = new Dictionary<int, uint>();
                uint AddIndex(int k)
                {
                    int index = mesh.Indices[k];
                    if (vertices.TryGetValue(index, out uint output)) return output;
                    var v = mesh.Vertices[index];
                    var p = Vector3.Transform(new Vector3(v.X,v.Y,v.Z), placement.Transform);
                    output = (uint)batch.Vertices.Count;
                    batch.Vertices.Add(new Vertex(p.X,p.Z,-p.Y,v.U,v.V,v.Color));
                    vertices.Add(index, output);
                    return output;
                }
                for (int k = material.FirstIndex; k < material.FirstIndex + material.Count; k += 3)
                {
                    if(skipFace?.Invoke(placement,material.Texture,mesh.IndexOffset+2L*k)==true)continue;
                    batch.Indices.Add(AddIndex(k));
                    batch.Indices.Add(AddIndex(k + (mirror ? 2 : 1)));
                    batch.Indices.Add(AddIndex(k + (mirror ? 1 : 2)));
                }
            }
        }
        var result = new MemoryStream();
        using var writer = new BinaryWriter(result, Encoding.UTF8, leaveOpen: true);
        writer.Write(batches.Count(pair=>pair.Value.Indices.Count!=0));
        foreach (var ((layer, texture), batch) in batches)
        {
            if(batch.Indices.Count==0)continue;
            writer.Write((uint)layer);
            writer.Write(texture);
            writer.Write(batch.Vertices.Count);
            writer.Write(batch.Indices.Count);
            foreach (var vertex in batch.Vertices)
            {
                writer.Write(vertex.X); writer.Write(vertex.Y); writer.Write(vertex.Z);
                writer.Write(vertex.U); writer.Write(vertex.V);
                if(vertexColors)writer.Write(vertex.Color);
            }
            foreach (uint index in batch.Indices) writer.Write(index);
        }
        result.Position = 0;
        return result;
    }

    private Mesh? ReadMesh(FileStream stream, Solid solid)
    {
        if (solid.Size > 16 << 20) return null;
        var bytes = new byte[solid.Size];
        stream.Position = solid.Offset;
        stream.ReadExactly(bytes);
        var fields = ChildChunks(bytes, new Chunk(0, 0, bytes.Length));
        var mesh = fields.GetValueOrDefault(0x80134100u);
        var refs = fields.GetValueOrDefault(0x134012u);
        if(Source.Undercover)return ReadUndercoverMesh(bytes,mesh,refs,solid.Offset,solid.Name);
        bool world=Source.World;
        var parts = Chunks(bytes, mesh.Start, mesh.End).Select(c => Align(c, solid.Offset, c.Id == 0x134B01 && !world && !Source.Carbon ? 128 : 16)).ToArray();
        var materials = parts.FirstOrDefault(c => c.Id == 0x134B02);
        var indices = parts.FirstOrDefault(c => c.Id == 0x134B03);
        var descriptor = parts.FirstOrDefault(c => c.Id == 0x134900);
        var vertexStreams = parts.Where(c => c.Id == 0x134B01).ToArray();
        if(Source.Ug2)return ReadUg2Mesh(bytes,descriptor,materials,indices,refs,vertexStreams,solid.Offset+indices.Start);
        int materialSize = Source.Carbon ? 144 : world ? 116 : 104;
        int count = materials.Size / materialSize;
        if (materials.Size % materialSize != 0 || count == 0 || count > 4096 || descriptor.Size < 20 ||
            U32(bytes, descriptor.Start + 16) != count) return null;
        var groups = new List<(uint Effect, int Count, int Base)>();
        var groupFor = new int[count];
        for (int i = 0; i < count; i++)
        {
            int at = materials.Start + i * materialSize;
            uint effect = Source.Carbon ? U16(bytes,at+48) : U32(bytes, at + (world ? 8 : 48));
            uint vertices = U32(bytes, at + (world || Source.Carbon ? 64 : 60));
            if (vertices > 65536) return null;
            if (groups.Count == 0 || groups[^1].Effect != effect) groups.Add((effect, 0, 0));
            groupFor[i] = groups.Count - 1;
            groups[^1] = (effect, groups[^1].Count + (int)vertices, 0);
        }
        if (groups.Count != vertexStreams.Length) return null;
        var transforms = world ? parts.Where(c => c.Id == 0x134C05).ToArray() : [];
        var matrices = parts.FirstOrDefault(c => c.Id == 0x134C06);
        if (transforms.Length > groups.Count) throw new InvalidDataException("World transformation stream count.");
        var output = new List<Vertex>();
        for (int i = 0; i < groups.Count; i++)
        {
            var group = groups[i];
            var vertices = vertexStreams[i];
            if (group.Count == 0 || group.Count + output.Count > 65536 || vertices.Size % group.Count != 0) return null;
            int stride = vertices.Size / group.Count;
            int uv = Source.Carbon ? group.Effect switch { 5 or 24 or 25 => 12, 26 => 16, _ => 28 }
                : world ? group.Effect == 5 ? 28 : 20 : 28;
            bool packedWorld = world && group.Effect is 8 or 9;
            if (stride < (packedWorld ? 32 : uv + 8) || stride > 128 || stride % 4 != 0) return null;
            groups[i] = (group.Effect, group.Count, output.Count);
            for (int p = vertices.Start; p < vertices.End; p += stride)
            {
                var position = world ? WorldVertexPosition(bytes,p,group.Effect) : new Vector3(F32(bytes,p),F32(bytes,p+4),F32(bytes,p+8));
                var vertex = packedWorld
                    ? new Vertex(position.X,position.Y,position.Z,(short)U16(bytes,p+8)/4096f,
                        (short)U16(bytes,p+10)/4096f-1f,U32(bytes,p+12))
                    : new Vertex(position.X,position.Y,position.Z,F32(bytes,p+uv),F32(bytes,p+uv+4));
                if (!float.IsFinite(vertex.X) || !float.IsFinite(vertex.Y) || !float.IsFinite(vertex.Z) ||
                    !float.IsFinite(vertex.U) || !float.IsFinite(vertex.V)) return null;
                output.Add(vertex);
            }
            if (i < transforms.Length)
            {
                int firstVertex = groups[i].Base;
                var positions = output.Skip(firstVertex).Select(v => new Vector3(v.X,v.Y,v.Z)).ToArray();
                WorldVertexTransforms.Apply(positions, bytes.AsSpan(transforms[i].Start, transforms[i].Size),
                    bytes.AsSpan(matrices.Start, matrices.Size));
                for (int n = 0; n < positions.Length; n++)
                    output[firstVertex+n] = output[firstVertex+n] with { X=positions[n].X, Y=positions[n].Y, Z=positions[n].Z };
            }
        }
        var indexBuffer = new List<int>();
        var runs = new List<Material>();
        for (int i = 0; i < count; i++)
        {
            int at = materials.Start + i * materialSize;
            int first = indexBuffer.Count;
            uint supplied = Source.Carbon ? U32(bytes,at+124) : world ? U32(bytes, at + 68) : 0;
            long indexCount = supplied > 0 ? supplied : 3L * U32(bytes, at + (Source.Carbon ? 96 : world ? 72 : 64));
            long readIndex = Source.Carbon ? U32(bytes,at+100) : first;
            if (readIndex + indexCount > indices.Size / 2 || indexCount % 3 != 0) return null;
            int tex = bytes[at + (world ? 40 : 24)] * 8;
            uint texture = tex + 4 <= refs.Size ? U32(bytes, refs.Start + tex) : 0;
            var group = groups[groupFor[i]];
            for (int j = (int)readIndex; j < readIndex + indexCount; j++)
            {
                int index = U16(bytes, indices.Start + j * 2);
                if (index >= group.Count) return null;
                indexBuffer.Add(group.Base + index);
            }
            if (indexCount > 0) runs.Add(new Material(texture, first, (int)indexCount,
                WorldWater: world && group.Effect == WorldWaterEffect));
        }
        return new Mesh(output.ToArray(), indexBuffer.ToArray(), runs.ToArray(),solid.Offset+indices.Start);
    }

    private Mesh? ReadUndercoverMesh(byte[] bytes,Chunk mesh,Chunk refs,long offset,string model,
        Action<UndercoverDraw>? inspect = null, bool legacyPage = false)
    {
        var chunks=Chunks(bytes,mesh.Start,mesh.End).ToArray();
        var materials=Align(chunks.FirstOrDefault(c=>c.Id==0x134902),offset,128);
        var indices=Align(chunks.FirstOrDefault(c=>c.Id==0x134903),offset,32);
        if(materials.Size==0||materials.Size%256!=0)return null;
        var streams=chunks.Where(c=>c.Id==0x134901).Select(c=>Align(c,offset,128)).ToArray();
        var vertices=new List<Vertex>();var faces=new List<int>();var runs=new List<Material>();
        int indexAt=indices.Start;
        for(int i=0;i<materials.Size/256;i++)
        {
            int at=materials.Start+i*256,used=(int)U32(bytes,at+68);
            long indexBytes=(used+(long)U32(bytes,at+72))*2;
            if(used<0||used%3!=0||indexAt+indexBytes>indices.End)return null;
            if(i>=streams.Length||used==0){indexAt+=(int)indexBytes;continue;}
            var stream=streams[i];
            int stride=U16(bytes,at+0x72)&0x7fff,length=(int)U32(bytes,at+0x6c);
            if(stride is <16 or >128||length<=0||length>stream.Size||length%stride!=0)
            {indexAt+=(int)indexBytes;continue;}
            int count=length/stride,start=vertices.Count,first=faces.Count;
            uint effect=U32(bytes,at+0x84);
            int uv=effect is 0x4c4b3f1d or 0x67a95199 or 0x6f837ecd or 0x7b83a181 or 0x5d5d135a or 0xd34aa470 or
                0x0ae016e3 or 0x117b614f or 0x13b4af33 or 0x2a872bf4 or 0x354f479d or 0x4c42e398 or 0x5797ec4b or
                0x9303b776 or 0xa063c459 or 0xa60c8560 or 0xab7d3ce6 or 0xc808bd33 or 0xd3c214f5 or 0xd5912485 or 0xe9abeaa2 or 0xf642075f or 0xff37175c?16:20;
            bool floatUv=effect is 0x89ad50b6 or 0x170e6ebf or 0x1ecc6c4e or 0x308cd669 or 0x9db7d630 or 0xa554e057 or 0x06b7ad24;
            if(floatUv)uv=effect is 0x89ad50b6 or 0x06b7ad24?16:32;
            if(effect==0x9d96c16f)uv=12;
            uint Slot(int i)
            {
                int slot=bytes[at+0x30+i]*12;
                uint reference=slot+4<=refs.Size?U32(bytes,refs.Start+slot):0;
                uint direct=U32(bytes,at+0xB4+i*4);
                return textures.ContainsKey(reference)?reference:textures.ContainsKey(direct)?direct:reference;
            }
            uint texture=Slot(0);
            int maskSlot=UndercoverMaskSlot(effect);
            if(!legacyPage && maskSlot>0 && maskSlot<bytes[at+0x3a])
                texture=UndercoverMaterialId(texture,Slot(maskSlot),effect);
            // The matte shader is shared by signs, buildings, power lines and
            // tunnel shadows. Only the latter store opacity in vertex colour.
            bool vertexShadow=effect==0xf2e790ae && texture==0x41e64e85 &&
                model.Contains("TUNNELSHADOW",StringComparison.OrdinalIgnoreCase);
            static bool Auxiliary(string name)
                => name.EndsWith("_N",StringComparison.OrdinalIgnoreCase)||name.EndsWith("_M",StringComparison.OrdinalIgnoreCase)||
                   name.EndsWith("_B",StringComparison.OrdinalIgnoreCase)||name.EndsWith("_S",StringComparison.OrdinalIgnoreCase)||
                   name.EndsWith("_MASK",StringComparison.OrdinalIgnoreCase)||name.EndsWith("_SPEC",StringComparison.OrdinalIgnoreCase);
            string firstName=TextureName(texture)??"";
            bool alternateUV=effect is 0x0cad599e or 0x64b9573b or 0x19729193 or 0x97875314 or 0x1ad21fd4 or
                0x24be0f6e or 0x266e34fe or 0x2d3b0296 or 0x35aa265b or 0x698bb218 or 0x923f903c or
                0x97745fa6 or 0x7dac986f or 0xbfd62731 or 0x841dd0aa ||
                !legacyPage && effect==0xe6e487ce;
            if(firstName.Length==0||Auxiliary(firstName))
            {
                int countSlots=Math.Clamp((int)bytes[at+0x3A],1,10);
                for(int slot=1;slot<countSlots;slot++)
                {
                    uint candidate=Slot(slot);
                    string name=textures.GetValueOrDefault(candidate)?.Name??"";
                    if(name.Length==0||Auxiliary(name)||!name.EndsWith("_D",StringComparison.OrdinalIgnoreCase))continue;
                    texture=candidate;
                    if(alternateUV&&!floatUv&&stride>=uv+8)uv+=4;
                    break;
                }
            }
            if(stride>=uv+(floatUv?8:4))
            {
                bool valid=true;
                for(int j=0;j<count;j++)
                {
                    int p=stream.Start+j*stride;
                    var v=new Vertex(F32(bytes,p),F32(bytes,p+4),F32(bytes,p+8),
                        floatUv?F32(bytes,p+uv):(short)U16(bytes,p+uv)/1024f,
                        floatUv?F32(bytes,p+uv+4):(short)U16(bytes,p+uv+2)/1024f);
                    // Tunnel shadow volumes store a grayscale multiplier in vertex diffuse color.
                    if(vertexShadow)v=v with { U=(1-bytes[p+18]/255f)*(bytes[p+19]/255f),V=0 };
                    if(!float.IsFinite(v.X)||!float.IsFinite(v.Y)||!float.IsFinite(v.Z)||Math.Abs(v.X)>100000||Math.Abs(v.Y)>100000||
                       !float.IsFinite(v.U)||!float.IsFinite(v.V)){valid=false;break;}
                    vertices.Add(v);
                }
                if(valid)
                    for(int j=0;j<used;j++){
                        int index=U16(bytes,indexAt+j*2);
                        if(index>=count){valid=false;break;}
                        faces.Add(start+index);
                    }
                if(valid)
                {
                    runs.Add(new Material(vertexShadow?0:texture,first,used,vertexShadow));
                    if(inspect!=null)
                    {
                        int slots=Math.Clamp((int)bytes[at+0x3A],1,10);
                        inspect(new UndercoverDraw(i, effect, runs[^1], stream.Start, stride, uv, floatUv,
                            indexAt, Enumerable.Range(0,slots).Select(Slot).ToArray(),
                            Enumerable.Range(0,slots).Select(s=>U32(bytes,at+0xB4+s*4)).ToArray()));
                    }
                }else
                {
                    vertices.RemoveRange(start,vertices.Count-start);
                    faces.RemoveRange(first,faces.Count-first);
                }
            }
            indexAt+=(int)indexBytes;
        }
        return runs.Count==0?null:new Mesh(vertices.ToArray(),faces.ToArray(),runs.ToArray());
    }

    private static Mesh? ReadUg2Mesh(byte[] bytes,Chunk descriptor,Chunk materials,Chunk indices,Chunk refs,Chunk[] streams,long indexOffset)
    {
        if(descriptor.Size<56||streams.Length!=1||materials.Size%60!=0)return null;
        int count=materials.Size/60;
        uint vertices=U32(bytes,descriptor.Start+52),triangles=U32(bytes,descriptor.Start+36);
        if(vertices is 0 or >65536||triangles==0||triangles*6L>indices.Size||count==0||U32(bytes,descriptor.Start+16)!=count)return null;
        var vertex=streams[0];int stride=(int)(vertex.Size/vertices);
        if(stride is not (24 or 36)||vertex.Size%vertices!=0)return null;
        var output=new Vertex[vertices];var faces=new int[3*triangles];var runs=new List<Material>();
        for(int i=0;i<output.Length;i++)
        {
            int p=vertex.Start+i*stride,uv=p+stride-8;
            output[i]=new Vertex(F32(bytes,p),F32(bytes,p+4),F32(bytes,p+8),F32(bytes,uv),F32(bytes,uv+4),U32(bytes,uv-4));
            if(!float.IsFinite(output[i].X)||!float.IsFinite(output[i].Y)||!float.IsFinite(output[i].Z)||
                !float.IsFinite(output[i].U)||!float.IsFinite(output[i].V))return null;
        }
        for(int i=0;i<faces.Length;i++){faces[i]=U16(bytes,indices.Start+i*2);if(faces[i]>=vertices)return null;}
        for(int i=0;i<count;i++)
        {
            int p=materials.Start+i*60;
            uint length=U32(bytes,p+12),first=U32(bytes,p+52),slot=U32(bytes,p+28);
            if(first+(long)length>faces.Length||length%3!=0)return null;
            uint hash=slot*8L+4<=refs.Size?U32(bytes,refs.Start+(int)slot*8):0;
            if(length>0)runs.Add(new Material(hash,(int)first,(int)length));
        }
        return new Mesh(output,faces,runs.ToArray(),indexOffset);
    }

    private static Layer Classify(string name, string texture, bool corrected = false, bool inferWater = true)
    {
        name = name.ToUpperInvariant();
        texture = texture.ToUpperInvariant();
        if (new[] { name, texture }.Any(s => s.Contains("TUN") && (s.Contains("ROOF") || s.Contains("CEIL"))))
            return Layer.TunnelRoof;
        if (IsBackdrop(name)) return Layer.Backdrop;
        if (name.StartsWith("SHD") || name.StartsWith("SHADOW") || texture.StartsWith("SHD_")) return Layer.Shadows;
        if (inferWater && (name.Contains("WATER") && !name.Contains("WATERFRONT") && !name.Contains("WATERTOWER") ||
            texture.Contains("WATER") && !texture.Contains("WATERFRONT") && !texture.Contains("WATERTOWER") ||
            texture.StartsWith("WTR_"))) return Layer.Water;
        if (name.StartsWith("XT_") || name.StartsWith("XTU_") || texture.StartsWith("ORG_") || name.Contains("TREE")) return Layer.Plants;
        if (texture.StartsWith("SFX_TRACKBARRIER") || name.StartsWith("XO_TRACKBARRIER") || name.StartsWith("XOU_TRACKBARRIER")) return Layer.BarrierWalls;
        if (name.Contains("BARRIERWALL") || name.Contains("BARRIER_WALL") || name.Contains("_GUARDRAIL") ||
            name.Contains("_JERSEYBARRIER") || texture.StartsWith("ARC_BARRIERWALL") || texture.StartsWith("RD_GUARDRAIL")) return Layer.BarrierWalls;
        // XS_ also contains physical construction obstacles, not only signs.
        // Classify the complete object, including its warning-painted surfaces.
        if (corrected && name.StartsWith("XS_") &&
            new[] { "ORANGEBUMPER", "MEDIANPOLE", "CRASHBARREL", "TRAFFICCONE", "CONSTRUCTIONBARREL" }
                .Any(name.Contains)) return Layer.Props;
        if (name.StartsWith("XS_") || name.Contains("ROADSIGN") || texture.StartsWith("SGN_")) return Layer.Signs;
        if (name.StartsWith("XB_") || name.StartsWith("XBU_") || name.Contains("_BLDG") || name.Contains("_BUILDING")) return Layer.Buildings;
        if (name.StartsWith("TRN_"))
        {
            if (name.Contains("_ROAD") || name.Contains("HIGHWAY") || texture.StartsWith("ROAD_") || texture.StartsWith("RDP_") ||
                texture.StartsWith("STR_") || corrected &&
                (texture.Contains("_PKD_LOT") || texture.StartsWith("TER_COBBLE"))) return Layer.Roads;
            if (corrected)
            {
                // PROPS is also a mixed terrain batch name. Choose each run's
                // surface rather than hiding ground with the entire batch.
                if (texture.StartsWith("OBJ_") || texture.Contains("FENCE") || texture.Contains("RAILING"))
                    return Layer.Props;
                if (texture.StartsWith("ARC_") || texture.StartsWith("BLD_")) return Layer.Buildings;
                return Layer.Terrain;
            }
            // DEINST describes how geometry was baked, not what it represents.
            if (name.Contains("_PROPS") || name.Contains("_DEINST")) return Layer.Props;
            if (texture.StartsWith("ARC_") || texture.StartsWith("BLD_")) return Layer.Buildings;
            return Layer.Terrain;
        }
        return Layer.Props;
    }

    private static Layer ClassifyNewerWorld(string name,string texture)
    {
        var layer=ClassifyStructuralName(name,texture)??Classify(name,texture,corrected:true);
        if(layer is Layer.Water or Layer.Shadows or Layer.Backdrop or Layer.RaceBarriers or Layer.BarrierWalls or Layer.TunnelRoof)return layer;
        if(name.StartsWith("RD_",StringComparison.OrdinalIgnoreCase)||name.StartsWith("RDI_",StringComparison.OrdinalIgnoreCase))
            return Layer.Roads;
        if(name.StartsWith("TN_",StringComparison.OrdinalIgnoreCase)||name.StartsWith("TD_",StringComparison.OrdinalIgnoreCase))
            return Layer.Terrain;
        return layer;
    }

    // Baked/deinstanced structure is not evidence of movable-prop ownership.
    // Only recognise explicit structure families here; personal rules take priority.
    internal static Layer? ClassifyStructuralName(string name,string texture)
    {
        name=name.ToUpperInvariant();texture=texture.ToUpperInvariant();
        if(name.StartsWith("L5RA_TN_TRN_"))name=name[8..];
        else if(name.StartsWith("L5RA_"))name=name[5..];
        if((name.StartsWith("TN_")||name.StartsWith("TD_"))&&(name.Contains("WALL")||name.Contains("FENCE")))return Layer.Buildings;
        if(name.StartsWith("TRN_")&&(name.Contains("FENCE")||name.Contains("WALL")))return Layer.Buildings;
        if(name.StartsWith("TRN_"))return Classify(name,texture,corrected:true);
        if(name.StartsWith("XW_")||name.StartsWith("XWU_")||name.StartsWith("XWS_"))return Layer.BarrierWalls;
        if(name.StartsWith("XB_")||name.StartsWith("XBU_")||name.StartsWith("XBS_"))return Layer.Buildings;
        if(name.StartsWith("XT_")||name.StartsWith("XTU_")||name.StartsWith("XTS_"))return Layer.Plants;
        if(name.StartsWith("RD_")||name.StartsWith("RDI_"))return Layer.Roads;
        if(name.StartsWith("TN_")||name.StartsWith("TD_"))return Layer.Terrain;
        // Fixed industrial scenery: all 406 placements across the 97 matching
        // original MW models have no native movable registration. Do not use a
        // generic PIPE/TANK/CONTAINER substring, which also matches loose props.
        if(new[]{"XO_PIPE","XO_IRONPIPE","XO_IF_PIPE","XO_OILCONTAINER","XO_CHIMNYGROUP","XO_CARSHELTER","XO_CONTAINERLARGE","XO_IF_FIREESCAPE","XO_IF_FRAME"}
            .Any(prefix=>name.StartsWith(prefix,StringComparison.Ordinal)))return Layer.Buildings;
        if(new[]{"POWERPOLE","ELECPOLE","SCAFFOLD","LIGHTBLOCKER","BULLETBLOCKER","TUNNELLIGHT","TUNNELBEAM","TUNNELPIPE","WALLLIGHT","BUSSHELTER","FWY_2FRAME","FENCE4LONDON","FENCE8LONDON","FENCE8SSHPERE","RAILINGSIDEWALK","OVERPASSSPIRAL","WATERTOWER","POWERTRANS"}.Any(name.Contains))return Layer.Buildings;
        if(name.StartsWith("XOU_")&&(name.Contains("BOULDER")||name.Contains("ROCKSMALL")||name.Contains("DESERTROCK")))return Layer.Terrain;
        if((name.StartsWith("XSU_")||name.StartsWith("XSS_"))&&new[]{"SIGN","CHEVR","BANNER"}.Any(name.Contains))return Layer.Signs;
        return null;
    }

    private bool IsWorldOceanEdge(Solid solid) => solid.PanoramaTexture != 0 &&
        TextureName(solid.PanoramaTexture)?.StartsWith("SFX_OCEAN_EDGE_",StringComparison.OrdinalIgnoreCase) == true;
    private bool IsGlobalBackdrop(Solid solid) =>
        IsBackdrop(solid.Name) && !solid.HasWorldWater && !IsWorldOceanEdge(solid);

    private static bool IsBackdrop(string name) =>
        name.StartsWith("PAN", StringComparison.OrdinalIgnoreCase) ||
        name.StartsWith("SKY", StringComparison.OrdinalIgnoreCase);

    private static bool IsReflectionProxy(string name) => name.StartsWith("RFL_",StringComparison.OrdinalIgnoreCase);

    private static bool IsWorldPlacementSurface(string name) =>
        name.StartsWith("RD_",StringComparison.OrdinalIgnoreCase) ||
        name.StartsWith("RDI_",StringComparison.OrdinalIgnoreCase) ||
        name.StartsWith("TN_",StringComparison.OrdinalIgnoreCase) ||
        name.StartsWith("TD_",StringComparison.OrdinalIgnoreCase) ||
        Classify(name,"") is Layer.Roads or Layer.Terrain;

    private static IEnumerable<Chunk> Chunks(byte[] data, int start, int end)
    {
        for (int at = start; at + 8 <= end;)
        {
            uint size = U32(data, at + 4);
            if (size > end - at - 8) yield break;
            yield return new Chunk(U32(data, at), at + 8, (int)size);
            at += 8 + (int)size;
        }
    }

    private static Dictionary<uint, Chunk> ChildChunks(byte[] bytes, Chunk chunk) =>
        Chunks(bytes, chunk.Start, chunk.End).Where(c => c.Id != 0)
            .GroupBy(c => c.Id).ToDictionary(g => g.Key, g => g.First());

    private static Chunk Align(Chunk chunk, long fileOffset, int alignment)
    {
        int pad = (int)(-(fileOffset + chunk.Start) & (alignment - 1));
        return pad <= chunk.Size ? new Chunk(chunk.Id, chunk.Start + pad, chunk.Size - pad) : default;
    }

    private static uint U32(byte[] b, int i) => BinaryPrimitives.ReadUInt32LittleEndian(b.AsSpan(i));
    private static ushort U16(byte[] b, int i) => BinaryPrimitives.ReadUInt16LittleEndian(b.AsSpan(i));
    private static float F32(byte[] b, int i) => BitConverter.Int32BitsToSingle((int)U32(b, i));
    private static string Name(byte[] data, int at, int max)
    {
        var span = data.AsSpan(at, max);
        int end = span.IndexOf((byte)0);
        return Encoding.ASCII.GetString(end >= 0 ? span[..end] : span);
    }
}
