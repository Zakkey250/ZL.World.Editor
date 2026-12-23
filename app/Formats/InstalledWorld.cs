using System.Text.Json;

namespace ZL;

internal static class GameFolder
{
    public static (string file, string operation) Resolve(string folder)
    {
        string root = Path.GetFullPath(folder);
        string leaf = Path.GetFileName(Path.TrimEndingDirectorySeparator(root));
        var pvs = Path.Combine(leaf.Equals("SEACREST",StringComparison.OrdinalIgnoreCase) ? root : Path.Combine(root,"SEACREST"),"PVS.BNDL");
        if (CriterionWorld.IsLayout(pvs)) return (pvs,"openHpr");
        var fairhaven = Path.Combine(leaf.Equals("HAWAII",StringComparison.OrdinalIgnoreCase) ? root : Path.Combine(root,"HAWAII"),"PVS.BNDL");
        if (CriterionWorld.IsLayout(fairhaven,true)) return (fairhaven,"openMw2012");
        if (leaf.Equals("Tracks",StringComparison.OrdinalIgnoreCase) || leaf.Equals("TracksHigh",StringComparison.OrdinalIgnoreCase))
        {
            var overrideLayout = Path.Combine(root,"L5RA.BUN");
            if (File.Exists(overrideLayout) && WorldTracks.ModNetBase(overrideLayout) != null) return (overrideLayout,"openWorldUnited");
        }
        else
        {
            foreach (var tracks in new[] { "TracksHigh","Tracks" })
            {
                var overrideLayout = Path.Combine(root,tracks,"L5RA.BUN");
                if (File.Exists(overrideLayout) && WorldTracks.ModNetBase(overrideLayout) != null) return (overrideLayout,"openWorldUnited");
            }
            var layouts = new[] { root, Path.Combine(root,"GameFiles") }.SelectMany(WorldTracks.ModNetLayouts).Take(2).ToArray();
            if (layouts.Length == 1) return (layouts[0],"openWorldUnited");
        }
        if (leaf.Equals("TRACKS",StringComparison.OrdinalIgnoreCase) || leaf.Equals("TRACKSHIGH",StringComparison.OrdinalIgnoreCase))
            root = Path.GetDirectoryName(Path.TrimEndingDirectorySeparator(root))!;
        if (InstalledWorld.HasWorldPort(root))
            return (Path.Combine(root,"TRACKS","L2RA.BUN"), "openWorldPort");
        if (InstalledWorld.Detected(root))
            return (Path.Combine(root,"TRACKS","L2RA.BUN"), "openW2c");
        foreach (var (id,layout) in new[] { ("mw","L2RA.BUN"), ("ug2","L4RA.BUN"), ("undercover","L8R_MW2.BUN"),
            ("world","L5RA.BUN"), ("carbon","L5RA.BUN") })
        {
            var game = GameLibrary.Get(id);
            foreach (string tracks in id == "world" ? new[] { "TracksHigh", "Tracks" } : new[] { "TRACKS" })
            {
                string file = Path.Combine(root,tracks,layout);
                if (File.Exists(file) && game.Matches(file)) return (file,game.Operation);
            }
        }
        throw new InvalidDataException("対応ゲームの TRACKS または TracksHigh があるゲームフォルダを選択してください。");
    }
}

internal sealed class InstalledWorld
{
    private readonly Dictionary<int,W2cPack> pages = [];
    private readonly List<W2cPack> packs = [];
    private readonly List<(string sha, Lazy<WmcContacts> bank)> contactBanks = [];
    private readonly string? worldPortRoadDigest;
    private readonly Dictionary<int, int[]> frontOnlyDraws = [];
    public string Root { get; }
    public string Installation { get; }
    public string Build { get; }
    public string? OverlayBuild { get; }
    public string Quality { get; }
    public bool WorldPort { get; }
    public string? CollisionSha => packs.First().CollisionSha;
    public List<W2cPack.Section> Sections { get; } = [];
    private readonly Dictionary<uint,string> textureNames = [];
    private readonly Dictionary<long,TextureScroll> scrolls = [];
    private readonly Dictionary<long,TextureSequence> sequences = [];
    public List<string> Regions { get; } = ["W2C"];

    public object Catalog(string token) => new {
        token, w2c = !WorldPort, worldPort = WorldPort, installation = Installation, generation = Build, quality = Quality, overlay = OverlayBuild,
        regions = Regions, sections = Sections, textureNames, total = Sections.Count, tunnels=packs.SelectMany(p=>p.Tunnels),
        barriers=packs[0].HasBarriers, contactBanks=contactBanks.Select(bank=>bank.sha), frontOnlyDraws,
        hiddenTextures=WorldPort?WorldSceneryGroups.HiddenNormalSeasonTextures:Array.Empty<uint>()
    };
    public object Motion => new {scrolls,sequences,packed=packs.SelectMany(pack=>pack.Motions)};
    public object RenderPolicy => new {
        zones=packs.SelectMany(p=>p.Zones),panoramas=packs.SelectMany(p=>p.Panoramas),
        overlaps=packs.First().Overlaps,rockportHillside=packs.Any(p=>p.RockportHillside),
        materials=packs.SelectMany(p=>p.RenderMaterials).GroupBy(p=>p.Key).ToDictionary(g=>g.Key,g=>g.First().Value),
        coast=packs.Select(p=>p.CoastManifest).FirstOrDefault(m=>m.HasValue),
        bridge=packs.Select(p=>p.Bridge).FirstOrDefault(bridge=>bridge!=null),
        forward=WorldVisibility.ForwardRange(Root)
    };
    public Stream? ReadCoast()=>packs.Select(p=>p.ReadCoast()).FirstOrDefault(p=>p!=null);
    public Stream? ReadBarriers()=>packs[0].ReadBarriers();
    public Stream ReadContacts(float[] center, float radius, float height)
    {
        if (center.Length != 3 || center.Any(value => !float.IsFinite(value) || Math.Abs(value) > 100000) ||
            !float.IsFinite(radius) || radius is < 5 or > 360 || !float.IsFinite(height) || height is < 5 or > 300)
            throw new InvalidDataException("接触判定の表示範囲が無効です。");
        var result = new MemoryStream();
        using var writer = new BinaryWriter(result, System.Text.Encoding.UTF8, leaveOpen: true);
        writer.Write(contactBanks.Count);
        foreach (var (sha, bank) in contactBanks)
        {
            writer.Write(Convert.FromHexString(sha));
            bank.Value.WriteWindow(writer, center, radius, height);
        }
        result.Position = 0;
        return result;
    }

    public bool BaseContactIsWall(string sha, int face)
    {
        if (sha != CollisionSha) throw new InvalidDataException("W2CtoMW Addon で置換できるのはベース世代の接触面です。");
        return contactBanks[0].bank.Value.IsWall(face);
    }
    public (string Surface, float[] Points) DescribeBaseContact(int face) => contactBanks[0].bank.Value.DescribeFace(face);
    public IEnumerable<List<StockContacts.Face>> TransferContacts() =>
        contactBanks.SelectMany(source=>source.bank.Value.TransferContacts());
    public Stream? ReadPage(int id) => pages.GetValueOrDefault(id)?.ReadPage(id);
    internal MwWorld.SceneryLayerRun[] AuditSceneryLayers(int id) => pages.TryGetValue(id,out var pack)?pack.AuditSceneryLayers(id):[];
    internal MwWorld.SceneryLayerRun[] MatchSelectionPage(int id,Func<uint,System.Numerics.Vector3,System.Numerics.Vector3,System.Numerics.Vector3,W2cPack.SelectionOwner?> lookup) => pages[id].MatchSelectionPage(id,lookup);
    internal string SelectionPageDigest(int id)
    {
        using var page=ReadPage(id)!;
        return Convert.ToHexString(System.Security.Cryptography.SHA256.HashData(page)).ToLowerInvariant();
    }
    public Stream? ReadTexture(long id)
    {
        foreach (var pack in packs)
            if (pack.ReadTexture(checked((uint)id)) is { } texture) return texture;
        return null;
    }
    public Stream? ReadAnimatedModel(long model)
    {
        if(model is <=0 or >uint.MaxValue)return null;
        foreach(var pack in packs)
            if(pack.ReadAnimatedModel(checked((uint)model)) is { } mesh)return mesh;
        return null;
    }

    public static bool Detected(string root) => File.Exists(Path.Combine(root,"W2CMWPublic","installation.json")) ||
        File.Exists(Path.Combine(root,"W2CMWPublic.asi")) || File.Exists(Path.Combine(root,"scripts","W2CMWPublic.asi")) ||
        File.Exists(Path.Combine(root,"ZL.World.Loader","Assembly","mount.json"));

    private static string WorldPortMount(string root) => Path.Combine(root, "ZL.World.Loader", "WorldPort", "mount.json");
    public static bool HasWorldPort(string root) => File.Exists(WorldPortMount(root));

    public static InstalledWorld OpenWorldPort(string root, string? savedBuild) => new(root, savedBuild, worldPort: true);

    public byte[] ReadWorldPortRoads()
    {
        string overlay = Path.Combine(Root, "update", "TRACKS", "L2RA.BUN");
        var roads = Files.ReadFile(worldPortRoadDigest != null || File.Exists(overlay)
            ? overlay : Path.Combine(Root, "TRACKS", "L2RA.BUN"), 32 << 20);
        if (worldPortRoadDigest != null && W2cPack.Digest(roads) != worldPortRoadDigest)
            throw new InvalidDataException("World ポートの道路網がマウント設定と一致しません。");
        return roads;
    }

    private InstalledWorld(string root, string? savedBuild, bool worldPort)
    {
        Root = root;
        WorldPort = worldPort;
        Installation = WorldPortMount(root);
        using var document = JsonDocument.Parse(Files.ReadFile(Installation, 4096));
        var mount = document.RootElement;
        if (mount.GetProperty("schema").GetInt32() != 1)
            throw new InvalidDataException("World ポートのマウント形式に対応していません。");
        Build = W2cPack.Digest(mount, "buildId");
        if (mount.TryGetProperty("roadMasterSha256", out _))
            worldPortRoadDigest = W2cPack.Digest(mount, "roadMasterSha256");
        if (savedBuild != null && savedBuild != Build)
            throw new InvalidDataException("World ポートの世代がプロジェクトと一致しません。");
        Quality = "World";
        var stock = Files.ReadFile(Path.Combine(root, "TRACKS", "L2RA.BUN"), 32 << 20);
        string baseBuild = W2cPack.Digest(mount, "baseBuildId");
        if (baseBuild != W2cPack.Digest(stock))
            throw new InvalidDataException("World ポートのロックポート基準が一致しません。");
        var parent = Path.GetDirectoryName(Installation)!;
        Regions.Clear();
        Regions.Add("NFS World");
        var index = W2cPack.Digest(mount, "indexSha256");
        var pack = new W2cPack(Path.Combine(parent, "World"), Build, index, "ZL.WorldPort", Quality, baseBuild);
        Add(pack);
        if (pack.CollisionSha is { } collisionSha)
        {
            var omitted = WorldPortContactOmission.Read(Path.Combine(parent, "Native", "contact-omission.json"),
                Build, index, collisionSha);
            if (omitted.Count != 0)
            {
                contactBanks.Clear();
                contactBanks.Add((collisionSha, new(() => pack.ReadCollision(omitted))));
            }
        }
        frontOnlyDraws = WorldPortFrontOnly.Read(Path.Combine(parent, "Native", "front-only.json"), Build, index, pack);
    }

    public InstalledWorld(string root, string? savedBuild = null, string? savedOverlay = null)
    {
        Root = root;
        string publicDir = Path.Combine(root,"W2CMWPublic");
        Installation = Path.Combine(publicDir,"installation.json");
        if (!File.Exists(Installation))
            throw new FileNotFoundException("W2C ローダーが見つかりましたが、対応する W2CMWPublic/installation.json がありません。");
        if (File.Exists(Path.Combine(publicDir,"transaction.json")))
            throw new InvalidDataException("W2C のインストール処理が途中の状態です。");
        using var install = JsonDocument.Parse(Files.ReadFile(Installation, 16 << 10));
        var manifest = install.RootElement;
        Require(manifest.GetProperty("schema").GetInt32() == 1 && manifest.GetProperty("packageId").GetString() == "W2CMWPublic","インストール形式");
        Build = W2cPack.Digest(manifest,"generation");
        Quality = manifest.GetProperty("quality").GetString() ?? "";
        Require(Quality is "NORMAL" or "WORLD" or "X360","品質");
        Require(savedBuild == null || savedBuild == Build,"プロジェクトの参照世代");
        string generation = Path.Combine(publicDir,"generations",Build);
        Add(new W2cPack(Path.Combine(generation,"World"), Build, W2cPack.Digest(manifest,"indexSha256"),"W2CMWPublic",Quality));

        bool fixedComponents = manifest.TryGetProperty("components",out var components);
        if (fixedComponents)
            Require(components.ValueKind == JsonValueKind.Object && components.TryGetProperty("TriCityBay",out _) &&
                components.EnumerateObject().All(m=>m.Name is "TriCityBay" or "WorldUnited"),"追加地域の一覧");
        string? triCity = null;
        foreach (string region in new[] { "TriCityBay","WorldUnited" })
        {
            if (fixedComponents && !components.TryGetProperty(region,out _)) continue;
            string folder = fixedComponents ? Path.Combine(generation,"Components",region) : Path.Combine(publicDir,"AddOns",region);
            string path = Path.Combine(folder,"mount.json");
            if (!fixedComponents && !File.Exists(path)) continue;
            byte[] bytes = Files.ReadFile(path,16<<10);
            if (fixedComponents) Require(W2cPack.Digest(bytes) == W2cPack.Digest(components,region),region+" のマウント照合");
            using var mounted = JsonDocument.Parse(bytes);
            var mount = mounted.RootElement;
            Require(mount.GetProperty("schema").GetInt32() == 1 && W2cPack.Digest(mount,"baseBuildId")==Build,region+" とベース世代の組み合わせ");
            if (region == "WorldUnited") Require(W2cPack.Digest(mount,"cityBuildId") == triCity,"World United と Tri-City Bay の組み合わせ");
            string build = W2cPack.Digest(mount,"buildId");
            Add(new W2cPack(Path.Combine(folder,"World"), build, W2cPack.Digest(mount,"indexSha256"),region,Quality));
            if (mount.TryGetProperty("collisionSha256", out _))
            {
                string sha = W2cPack.Digest(mount,"collisionSha256");
                contactBanks.Add((sha, new(() => {
                    byte[] data = Files.ReadFile(Path.Combine(folder,"collision.wmc"),72<<20);
                    Require(W2cPack.Digest(data)==sha,region+" の接触判定");
                    return new WmcContacts(data);
                })));
            }
            if (region == "TriCityBay") triCity = build;
            Regions.Add(region == "TriCityBay" ? "Tri-City Bay" : "World United");
        }
        string overlay = Path.Combine(root,"ZL.World.Loader","Assembly");
        string overlayManifest = Path.Combine(overlay,"mount.json");
        if (File.Exists(overlayManifest))
        {
            using var mounted = JsonDocument.Parse(Files.ReadFile(overlayManifest,16<<10));
            var mount = mounted.RootElement;
            Require(mount.GetProperty("schema").GetInt32() == 1 && W2cPack.Digest(mount,"baseBuildId")==Build,"ZL のベース世代");
            OverlayBuild = W2cPack.Digest(mount,"buildId");
            Add(new W2cPack(Path.Combine(overlay,"World"),OverlayBuild,W2cPack.Digest(mount,"indexSha256"),"ZL.World.Loader",Quality));
            Regions.Add("ZL.World.Loader");
        }
        Require(savedOverlay == null || savedOverlay == OverlayBuild,"プロジェクトの ZL 参照世代");
    }

    private static void Require(bool ok,string field)
    {
        if (!ok) throw new InvalidDataException("W2C ワールドの "+field+" が一致しません。");
    }

    private void Add(W2cPack pack)
    {
        foreach (var section in pack.Sections)
        {
            Require(pages.TryAdd(section.id,pack),"区画 ID");
            Sections.Add(section);
        }
        foreach (var pair in pack.TextureNames) textureNames.TryAdd(pair.Key,pair.Value);
        foreach (var pair in pack.Scrolls) scrolls.TryAdd(pair.Key,pair.Value);
        foreach (var pair in pack.Sequences) sequences.TryAdd(pair.Key,pair.Value);
        if (pack.CollisionSha is { } sha) contactBanks.Add((sha,new(pack.ReadCollision)));
        packs.Add(pack);
    }
}
