using System.Diagnostics;
using System.IO.Compression;
using System.Text;
using System.Text.Json;

namespace ZL;

internal sealed record ExportAssembly(string Id, float[] Position, float[] Angles, float Scale,bool SeparateVisual=false);
internal sealed record ExportContacts(string Kind,float[][] Triangles,string? Surface=null);
internal sealed record ExportNativeContact(string Bank, int Face, string Kind, float[][] Points, bool Deleted=false,string? Surface=null);
internal sealed record ExportSafehouse(float[] Entrance,float[] Exit,float[] Forward);
internal sealed record GameExportRequest(string? Scene, ExportAssembly[] Assemblies,
    string Mode="package",JsonElement? Carp=null,ExportContacts[]? Contacts=null,ExportNativeContact[]? NativeContacts=null,
    string Language="ja",ExportPlacedWorld[]? PlacedWorlds=null,float[]? Ug2TestCenter=null,RemovedFaces[]? RemovedWorldFaces=null,bool LocalGeneration=false,
    int SceneryLayerVersion=0, ModelClassificationRule[]? ModelClassifications=null,JsonElement? FrsRoads=null,bool OmitSanJuan=false,string? WorldGenerationReceipt=null,
    float[]? SpawnNear=null,string[]? MapngProjects=null,string? MapngMaterials=null,string? Attribution=null,
    ExportSafehouse[]? Safehouses=null);
internal sealed record GameExportTarget(string Id, string BaseFilter,
    Func<string, string, GameExportRequest, WorldAssemblies, InstalledWorld?, Task<JsonElement>> Write);

internal static class GameExport
{
    private static readonly GameExportTarget[] Targets =
    [
        new("mw", "MW の W2C ベース世代|installation.json", WriteMostWanted),
        new("ug2", "UG2 の Bayview|L4RA.BUN", WriteUnderground2)
    ];

    public static GameExportTarget? Find(string id) => Targets.FirstOrDefault(target => target.Id == id);

    private static string Dependency(string name, string error, params string[] paths)
    {
        string? configured = Environment.GetEnvironmentVariable(name);
        return new[] { configured }.Concat(paths).FirstOrDefault(File.Exists)
            ?? throw new FileNotFoundException(error);
    }

    private static async Task<JsonElement> WriteMostWanted(string destination, string installation, GameExportRequest input,
        WorldAssemblies sources, InstalledWorld? mounted)
    {
        const int SceneLimit = 128 << 20;
        var tools = Path.Combine(AppContext.BaseDirectory, "loader");
        bool replacement=input.Mode=="mw-replacement-package";
        bool stock=replacement||input.Mode=="mw-stock-package";
        var mapng=input.MapngProjects??[];
        if(mapng.Length>0 && (!replacement||mapng.Length>32||input.Scene is not null||
            mapng.Select(Path.GetFullPath).Distinct(StringComparer.OrdinalIgnoreCase).Count()!=mapng.Length||
            mapng.Any(p=>!Path.GetExtension(p).Equals(".zlworld",StringComparison.OrdinalIgnoreCase))))
            throw new InvalidDataException("MapNG 一括書き出しには重複しない .zlworld を指定してください。");
        if(!stock && input.Mode is not ("package" or "zl-addon" or "w2c-addon"))
            throw new InvalidDataException("MW 用の書き出し形式を選択してください。");
        string? loader = stock
            ? Dependency("ZL_MW_STOCK_LOADER", "ZL.World.Loader.asi が見つかりません。",
                Environment.GetEnvironmentVariable("ZL_MW_LOADER") ?? "", Path.Combine(tools, "ZL.World.Loader.asi"))
            : input.Mode == "package"
                ? Dependency("ZL_MW_LOADER", "ZL.World.Loader.asi が見つかりません。", Path.Combine(tools, "ZL.World.Loader.asi"))
                : null;
        if (input.Assemblies.Length > 32 || input.Scene?.Length > ((SceneLimit + 2L) / 3) * 4)
            throw new InvalidDataException("書き出し対象がサイズ上限を超えています。");
        var work = Directory.CreateTempSubdirectory("zl-game-export-");
        try
        {
            string root = Path.GetDirectoryName(Path.GetDirectoryName(installation))!;
            var target = stock ? null : await Task.Run(() => new InstalledWorld(root,mounted?.Build,mounted?.OverlayBuild));
            if (stock && (!Path.GetFileName(installation).Equals("L2RA.BUN",StringComparison.OrdinalIgnoreCase) || !File.Exists(Path.Combine(root,"TRACKS","STREAML2RA.BUN")) || File.Exists(Path.Combine(root,"W2CMWPublic","installation.json"))))
                throw new InvalidDataException("純正 Rockport の TRACKS/L2RA.BUN を選択してください。");
            if (!stock && !Path.GetFullPath(installation).Equals(target!.Installation,StringComparison.OrdinalIgnoreCase))
                throw new InvalidDataException("ゲームフォルダ内の W2CMWPublic/installation.json を選択してください。");
            bool w2cAddon=input.Mode=="w2c-addon";
            var worlds=input.PlacedWorlds??[];
            bool bayview=worlds.Length!=0;
            if(replacement && (bayview || input.Assemblies.Length!=0 || input.Carp is null ||
                input.SpawnNear is not [var spawnX,var spawnZ] || !float.IsFinite(spawnX) || !float.IsFinite(spawnZ)))
                throw new InvalidDataException("新規ワールドのモデル、車線、開始位置を指定してください。");
            if(stock && !bayview && input.Assemblies.Length==0 && string.IsNullOrEmpty(input.Scene)&&mapng.Length==0)
                throw new InvalidDataException("書き出す道路・モデルがありません。");
            if(worlds.Any(world=>world.Game is "world" or "world-united"))
                throw new InvalidDataException("このMW書き出しモジュールはWorldのマップポートに未対応です。World専用変換処理との統合と、接触判定・可動物の検証が必要です。");
            if(bayview && ((!w2cAddon && !stock) || worlds.Length!=1 || worlds[0].Game!="ug2"))
                throw new InvalidDataException("W2CtoMW Addon にはベイビューを1件配置してください。");
            if(bayview && (input.NativeContacts?.Length>0 || input.Contacts?.Length>0))
                throw new InvalidDataException("ベイビュー Addon と既設接触面の差し替えは別々に書き出してください。");
            var nativeContacts=input.NativeContacts??[];
            var authored=w2cAddon?input.Contacts??[]:[];
            var collision=authored.Length+nativeContacts.Length==0?null:BuildW2cContactAddon(target!,authored,nativeContacts);
            var packages = mapng.Select(Path.GetFullPath).ToList();
            await Task.Run(() =>
            {
                if (!string.IsNullOrEmpty(input.Scene))
                {
                    var path = Path.Combine(work.FullName, "scene.glb");
                    File.WriteAllBytes(path, Convert.FromBase64String(input.Scene));
                    packages.Add(path);
                }
                foreach (var assembly in input.Assemblies)
                {
                    var path = Path.Combine(work.FullName, $"{packages.Count}.zlassembly");
                    AssemblyExport.Write(path, sources.Open(assembly.Id), assembly.Id, assembly.Position, assembly.Angles, assembly.Scale,assembly.SeparateVisual);
                    packages.Add(path);
                }
                if(bayview)
                {
                    var path=Path.Combine(work.FullName,"bayview.zlassembly");
                    BayviewAddon.Stage(path,worlds[0]);
                    packages.Add(path);
                }
            });
            string assemblyFolder = Path.Combine(work.FullName, "Assembly");
            string? previous = bayview || target?.OverlayBuild == null ? null : Path.Combine(root,"ZL.World.Loader","Assembly");
            byte[]? bayviewRoads=null;
            object? replacementTraffic=null;
            JsonElement replacementDrafts=default;
            float[]? replacementSpawn=null;
            var safehouses=input.Safehouses??[];
            if(safehouses.Length>0 && (!replacement||safehouses.Length>12||safehouses.Any(site=>
                !ValidSitePoint(site.Entrance)||!ValidSitePoint(site.Exit)||
                site.Forward is not [var x,var z]||!float.IsFinite(x)||!float.IsFinite(z)||
                x*x+z*z is <=.81f or >=1.21f)))
                throw new InvalidDataException("セーフハウスは 12 件までです。入口・出口座標と出口の方向を確認してください。");
            if(replacement)
            {
                var carp=input.Carp!.Value;
                var master=Files.ReadFile(installation,32<<20);
                if(mapng.Length>0)
                    (bayviewRoads,replacementTraffic,replacementDrafts)=AuthoredLaneTraffic.ReplaceIndexed(master,carp);
                else
                {
                    (bayviewRoads,replacementTraffic)=AuthoredLaneTraffic.Replace(master,carp);
                    replacementDrafts=carp;
                }
                replacementSpawn=ReplacementSpawn(replacementDrafts,input.SpawnNear!);
            }
            JsonElement report;
            if (packages.Count == 0)
            {
                var existingFiles = previous == null ? [] : new[] { "mount.json", "World/L5RA.w2i",
                    "World/STREAML5RA.w2d", "World/L5RA.w2m", "World/L5RA.symbols.json" };
                foreach (string relative in existingFiles)
                {
                    string path = Path.Combine(assemblyFolder,relative);
                    Directory.CreateDirectory(Path.GetDirectoryName(path)!);
                    File.Copy(Path.Combine(previous!,relative),path);
                }
                report = JsonSerializer.SerializeToElement(new {
                    pages = target!.Sections.Count(s=>s.region=="ZL.World.Loader"), buildId = target.OverlayBuild
                });
            }
            else report = await Compile(tools,packages,installation,assemblyFolder,previous,
                mapngMaterials:input.MapngMaterials==null?null:Path.GetFullPath(input.MapngMaterials));
            if(replacement)
            {
                ReplacementMaps.Write(assemblyFolder,replacementDrafts);
                var details=report.EnumerateObject().ToDictionary(p=>p.Name,p=>(object)p.Value);
                details["traffic"]=replacementTraffic!;
                details["spawn"]=replacementSpawn!;
                if(safehouses.Length>0)details["safehouses"]=safehouses.Length;
                report=JsonSerializer.SerializeToElement(details);
                var build=report.GetProperty("buildId").GetString();
                File.WriteAllBytes(Path.Combine(assemblyFolder,"replacement.json"),JsonSerializer.SerializeToUtf8Bytes(new {
                    schema=1, build, spawn=replacementSpawn,
                    roadSha256=Convert.ToHexString(System.Security.Cryptography.SHA256.HashData(bayviewRoads!)).ToLowerInvariant()
                }));
                if(safehouses.Length>0)
                {
                    static float[] Native(float[] point)=>[point[2],point[1],point[0]];
                    File.WriteAllBytes(Path.Combine(assemblyFolder,"safehouses.json"),
                        JsonSerializer.SerializeToUtf8Bytes(new {schema=1,build,sites=safehouses.Select(s=>new {
                            entrance=Native(s.Entrance),exit=Native(s.Exit),forward=new[]{s.Forward[1],s.Forward[0]}
                        })}));
                }
            }
            if(bayview)
            {
                var placement=worlds[0];
                var route=Path.Combine(Path.GetDirectoryName(placement.File)!,"ROUTESL4RA","RoutesFreeRoam.bin");
                var ug2=NativeGraph.Read(Files.ReadFile(route,32<<20),Path.GetFileName(route));
                var network=BayviewTraffic.Convert(ug2,new(placement.Position,placement.Pivot,placement.Rotation,placement.Scale));
                var master=Files.ReadFile(Path.Combine(root,"TRACKS","L2RA.BUN"),32<<20);
                var native=NativeGraph.Read(master,"L2RA.BUN");
                bayviewRoads=native.AppendTransfer(master,network);
                var readback=NativeGraph.Read(bayviewRoads,"L2RA.BUN");
                if(readback.Edges.Count!=native.Edges.Count+network.Edges.Count)
                    throw new InvalidDataException("Bayview CARP link count differs after conversion");
                File.WriteAllBytes(Path.Combine(assemblyFolder,"road-overlay.json"),
                    JsonSerializer.SerializeToUtf8Bytes(native.RoadOverlayProof(master,bayviewRoads,report.GetProperty("buildId").GetString()!)));
                var details=report.EnumerateObject().ToDictionary(p=>p.Name,p=>(object)p.Value);
                details["trafficLinks"]=network.Edges.Count(e=>(e.Flags&2)==0);
                details["routeLinks"]=network.Edges.Count;
                details["baseRoadsSha256"]=Convert.ToHexString(System.Security.Cryptography.SHA256.HashData(master));
                report=JsonSerializer.SerializeToElement(details);
            }
            if(w2cAddon&&(!bayview||input.LocalGeneration)&&Directory.Exists(assemblyFolder))
                loader=Dependency("ZL_MW_LOADER", "配置データを読み込む W2C 互換ローダーが見つかりません。",Path.Combine(tools,"ZL.World.Loader.asi"));
            if(w2cAddon&&!Directory.Exists(assemblyFolder)&&collision==null)
                throw new InvalidDataException("書き出す配置・道路・接触判定がありません。");

            await Task.Run(() => Files.Atomic(destination, output =>
            {
                using var zip = new ZipArchive(output, ZipArchiveMode.Create, true);
                if(bayviewRoads!=null)
                {
                    using var entry=zip.CreateEntry("update/TRACKS/L2RA.BUN",CompressionLevel.Fastest).Open();
                    entry.Write(bayviewRoads);
                }
                if(loader!=null)zip.CreateEntryFromFile(loader,"ZL.World.Loader.asi");
                if(collision!=null)
                {
                    using var entry=zip.CreateEntry("W2CMWPublic/AddOns/collision.json").Open();
                    JsonSerializer.Serialize(entry,collision);
                }
                if (Directory.Exists(assemblyFolder))
                    foreach (string file in Directory.EnumerateFiles(assemblyFolder, "*", SearchOption.AllDirectories))
                    {
                        string relative = Path.GetRelativePath(assemblyFolder, file).Replace('\\', '/');
                        zip.CreateEntryFromFile(file, (stock?"ZL.StockRockport/":bayview?BayviewAddon.Folder:"ZL.World.Loader/Assembly/") + relative, CompressionLevel.Fastest);
                    }
                using (var entry = zip.CreateEntry("export-report.json").Open())
                {
                    JsonSerializer.Serialize(entry, new { target = "mw", mode=input.Mode, baseGeneration=target?.Build, quality=target?.Quality,
                        regions=target?.Regions, overlay=report });
                }
                string Label(string message)=>EditorLanguage.Text(message,input.Language);
                if(replacement&&!string.IsNullOrWhiteSpace(input.Attribution))
                {
                    using var attribution=new StreamWriter(zip.CreateEntry("ATTRIBUTION.txt").Open(),Encoding.UTF8);
                    attribution.Write(input.Attribution);
                }
                using var instructions = new StreamWriter(zip.CreateEntry(Label("導入方法.txt")).Open(), Encoding.UTF8);
                if(replacement){
                    instructions.WriteLine(input.Language=="en"?"Most Wanted 1.3 world replacement. Extract to an isolated stock game copy with Ultimate ASI Loader and update folder support. Enter free roam to start at the exported position.":"Most Wanted 1.3 ワールド置換用。Ultimate ASI Loader の update 対応を有効にした純正ゲームのコピーに展開し、フリーロームに入ります。");
                    return;
                }
                if(stock){
                    instructions.WriteLine(input.Language=="en"?"Most Wanted 1.3 · Rockport + Bayview. Extract to a copy of the target game with Ultimate ASI Loader and its update folder enabled. Press Delete in free roam to visit Bayview or return.":"Most Wanted 1.3 用。Ultimate ASI Loader の update 対応を有効にした検証用ゲームのルートに展開します。フリーロームで Del キーを押すとベイビューへ移動し、もう一度押すと戻ります。");
                    return;
                }
                string generation=string.Format(Label("対象 W2C 世代 {0} ({1})"),target!.Build,target.Quality);
                if(bayview)
                {
                    instructions.WriteLine("W2CtoMW · Bayview Addon");
                    instructions.WriteLine(generation);
                    instructions.WriteLine(Label("ベイビュー対応版の W2CMWPublic を使用し、W2CMWPublic/AddOns/Bayview を検証用ゲームにコピーしてください。"));
                    instructions.WriteLine(Label("フリー走行中の Del キーでベイビューのセーフハウスに移動できます。"));
                    instructions.WriteLine(Label("道路網は同じW2C世代の検証用ゲームの update/TRACKS に配置してください。ASI Loader のファイルオーバーロードを使用します。"));
                }
                else if(w2cAddon)
                {
                    instructions.WriteLine("W2CtoMW Addon");
                    instructions.WriteLine(generation);
                    instructions.Write(Label(loader!=null?
                        "配置データの読込には同梱の W2C 互換 ZL.World.Loader が必要です。ゲームを終了後、既存の W2CMWPublic.asi と古い ZL.World.Loader.asi を退避し、同梱の ASI とフォルダーをコピーします。\n":
                        "接触判定は対応する W2C ローダーで読み込めます。\n"));
                    instructions.WriteLine(Label("既存の Assembly と collision.json がある場合は先に退避してください。"));
                }
                else if(loader==null)
                {
                    instructions.WriteLine(Label("ZL.World.Loader 用 Addon"));
                    instructions.WriteLine(generation);
                    instructions.WriteLine(Label("ゲーム終了後、既存の Assembly を退避してから ZL.World.Loader フォルダーを展開します。"));
                }
                else
                {
                    instructions.WriteLine(Label("Most Wanted (2005) 1.3 用 ZL.World.Loader パッケージ"));
                    instructions.WriteLine(generation);
                    instructions.WriteLine(Label("この世代を含む検証用ゲームフォルダーを使用してください。"));
                    instructions.WriteLine(Label("ゲーム終了後、既存の W2CMWPublic.asi と古い ZL.World.Loader.asi をゲームフォルダーの外へ退避してください。"));
                    instructions.WriteLine(Label("ZL.World.Loader.asi と、ZIP に含まれている場合は ZL.World.Loader フォルダーをゲームフォルダーへコピーします。"));
                    instructions.WriteLine(Label("Assembly を差し替えるときは、現在の Assembly フォルダーを先に退避してください。"));
                }
            }));
            if(collision!=null&&!Directory.Exists(assemblyFolder))return JsonSerializer.SerializeToElement(new {pages=0,contactFaces=authored.Sum(entry=>entry.Triangles.Length/3)+nativeContacts.Length});
            return report;
        }
        finally { work.Delete(true); }
    }

    private static bool ValidSitePoint(float[] point) =>
        point is [var x,var y,var z]&&Math.Abs(x)<30000&&Math.Abs(y)<1500&&Math.Abs(z)<30000;

    private static float[] ReplacementSpawn(JsonElement carp,float[] near)
    {
        double best=double.PositiveInfinity;
        float[]? spawn=null;
        foreach(var lane in carp.GetProperty("drafts").EnumerateArray())
        {
            int flags=lane.GetProperty("flags").GetInt32();
            if((flags&3)!=0)continue;
            float offset=lane.TryGetProperty("spawnLaneOffset",out var laneOffset)?laneOffset.GetSingle():0;
            var control=new[]{"a","c1","c2","b"}.Select(key=>lane.GetProperty(key).Deserialize<float[]>()!).ToArray();
            for(int i=1;i<32;i++)
            {
                double t=i/32.0,u=1-t;
                double Point(int a)=>u*u*u*control[0][a]+3*u*u*t*control[1][a]+3*u*t*t*control[2][a]+t*t*t*control[3][a];
                double Direction(int a)=>u*u*(control[1][a]-control[0][a])+2*u*t*(control[2][a]-control[1][a])+t*t*(control[3][a]-control[2][a]);
                double x=Point(0),z=Point(2), dx=Direction(0),dz=Direction(2);
                double length=Math.Sqrt(dx*dx+dz*dz);
                if(length<0.001)continue;
                x-=offset*dz/length;z+=offset*dx/length;
                double distance=(x-near[0])*(x-near[0])+(z-near[1])*(z-near[1]);
                if(distance>=best)continue;
                best=distance;
                // MW simulation and collision use (editor Z, height, editor X).
                spawn=[(float)z,(float)Point(1),(float)x,(float)(dz/length),(float)(dx/length)];
            }
        }
        return spawn??throw new InvalidDataException("開始位置に使える車線がありません。");
    }

    internal static object BuildW2cContactAddon(InstalledWorld target,ExportContacts[] entries,ExportNativeContact[] native)
    {
        var floor=new List<float[]>();var metal=new List<float[]>();var walls=new List<float[]>();
        var floorFragments=new List<object[]>();var wallFragments=new List<object[]>();
        var removeFloor=new HashSet<int>();var removeWalls=new HashSet<int>();
        var replacements=new List<ExportContacts>();
        static float[] ConvertPoint(float[] v)
        {
            if(v.Length!=3||v.Any(x=>!float.IsFinite(x)||Math.Abs(x)>=30000))
                throw new InvalidDataException("接触面の座標が範囲外です。");
            return [v[2],v[1],v[0]];
        }
        foreach(var patch in native)
        {
            bool wall=target.BaseContactIsWall(patch.Bank,patch.Face);
            if(patch.Kind!=(wall?"wall":"floor")||!(wall?removeWalls:removeFloor).Add(patch.Face)||patch.Points.Length!=3)
                throw new InvalidDataException("既設の接触面の編集データが無効です。");
            if(patch.Deleted)continue;
            var original=target.DescribeBaseContact(patch.Face);
            var coords=patch.Points.SelectMany(ConvertPoint).ToArray();
            string surface=patch.Surface??original.Surface;
            bool bounded=Enumerable.Range(0,3).All(axis=>{
                var range=new[]{original.Points[axis],original.Points[axis+3],original.Points[axis+6]};
                return Enumerable.Range(0,3).All(i=>coords[axis+i*3]>=range.Min()-.002f&&coords[axis+i*3]<=range.Max()+.002f);
            });
            if(surface==original.Surface&&bounded)
            {
                (wall?wallFragments:floorFragments).Add([patch.Face,coords]);
                continue;
            }
            replacements.Add(new(patch.Kind,patch.Points,surface));
        }
        int expected=entries.Sum(entry=>entry.Triangles.Length/3)+replacements.Count;
        foreach(var entry in entries.Concat(replacements))
        {
            if(entry.Triangles.Length%3!=0||entry.Kind is not ("wall" or "floor"))
                throw new InvalidDataException("接触面のデータが無効です。");
            for(int i=0;i<entry.Triangles.Length;i+=3)
            {
                var a=ConvertPoint(entry.Triangles[i]);var b=ConvertPoint(entry.Triangles[i+1]);var c=ConvertPoint(entry.Triangles[i+2]);
                var e=new System.Numerics.Vector3(b[0]-a[0],b[1]-a[1],b[2]-a[2]);
                var f=new System.Numerics.Vector3(c[0]-a[0],c[1]-a[1],c[2]-a[2]);
                var n=System.Numerics.Vector3.Cross(e,f);
                if(n.LengthSquared()<=1e-6f)continue;
                if(entry.Kind=="wall")
                {
                    if(entry.Surface is not (null or "concrete" or "ground" or "wall"))throw NoMaterial(entry.Surface);
                    walls.Add([..a,..b,..c]);continue;
                }
                if(n.Y*n.Y<=.4f*n.LengthSquared()||Math.Abs(n.Y)<=.001f)continue;
                var targetRows=entry.Surface switch
                {
                    null or "asphalt" => floor,
                    "metal" => metal,
                    _ => throw NoMaterial(entry.Surface)
                };
                targetRows.Add(n.Y>0?[..a,..b,..c]:[..a,..c,..b]);
            }
        }
        if(floor.Count+metal.Count+walls.Count!=expected)
            throw new InvalidDataException("面積がゼロか、床の傾きが大きすぎる接触面があります。座標を調整してください。");
        if(floor.Count+metal.Count>65536||walls.Count>98304||removeFloor.Count>20000||removeWalls.Count>20000||target.CollisionSha==null)
            throw new InvalidDataException("接触面の編集数が W2C Addon の上限を超えています。");
        int[] empty=[];
        return new {schema=3,generation=target.Build,collisionSha256=target.CollisionSha,
            removeWalls,addFloor=floor,keepWallFragments=wallFragments,closureDraws=empty,closureProps=empty,
            removeFloor,keepFloorFragments=floorFragments,geometryPages=empty,addMetalFloor=metal,addWalls=walls};
        static InvalidDataException NoMaterial(string surface) => new(
            $"W2C の既存 Addon 形式では材質「{surface}」を、この接触面の新しい位置または面に指定できません。変更はプロジェクトに保存できます。");
    }

    private static async Task<JsonElement> WriteUnderground2(string destination,string layout,GameExportRequest input,
        WorldAssemblies sources,InstalledWorld? mounted)
    {
        var placedWorlds = input.PlacedWorlds ?? [];
        if (input.Mode == "ug2-world-preview")
        {
            if (placedWorlds is not [var source] || input.Scene != null || input.Carp != null || input.Assemblies.Length != 0)
                throw new InvalidDataException("アセンブリ試験データの書き出しには、表示中のパルモント配置が1件必要です。");
            var directory = Path.Combine(AppContext.BaseDirectory, "loader");
            var pageLoader = Dependency("ZL_UG2_PAGE_LOADER", "UG2 アセンブリ試験用ローダーが見つかりません。",
                Path.Combine(directory, "FRSWorldLoader.asi"));
            var license = Dependency("ZL_UG2_LICENSE", "FRS World Loader のライセンスが見つかりません。",
                Path.Combine(directory, "FRS-LICENSE.txt"));
            return await Task.Run(() => Ug2WorldPages.Write(destination, source, input.Ug2TestCenter, input.Language, pageLoader, license));
        }
        if(input.Mode is not ("package" or "zl-addon")||
            !Path.GetFileName(layout).Equals("L4RA.BUN",StringComparison.OrdinalIgnoreCase)||
            input.Scene?.Length>((128L<<20)+2)*4/3||input.Assemblies.Length!=0||placedWorlds.Length!=0)
            throw new InvalidDataException("UG2 の書き出し設定が無効です。");
        string tools=Path.Combine(AppContext.BaseDirectory,"loader"),tracks=Path.GetDirectoryName(layout)!;
        string? loader=input.Mode=="package"?Dependency("ZL_UG2_LOADER","FRSWorldLoader.asi が見つかりません。",
            Path.Combine(tools,"FRSWorldLoader.asi")):null;
        var work=Directory.CreateTempSubdirectory("zl-ug2-export-");
        var report=JsonSerializer.SerializeToElement(new {pages=0,objects=0});
        try
        {
            var stage=Directory.CreateDirectory(Path.Combine(work.FullName,"stage")).FullName;
            if(!string.IsNullOrEmpty(input.Scene))
            {
                var glb=Path.Combine(work.FullName,"scene.glb");
                await File.WriteAllBytesAsync(glb,Convert.FromBase64String(input.Scene));
                var obj=Path.Combine(work.FullName,"scene.obj");
                await RunPython(tools,[Path.Combine(tools,"ug2_scene.py"),glb,obj],"UG2 GLB の変換");
                var compiler=Dependency("ZL_UG2_COMPILER","ZlUg2Export.exe が見つかりません。",
                    Path.Combine(tools,"ZlUg2Export.exe"));
                using var parsed=JsonDocument.Parse(await Run(compiler,[tracks,obj,stage],"UG2 区画の書き出し"));
                report=parsed.RootElement.Clone();
            }
            if(input.Carp is { } carp)
            {
                var source=Path.Combine(tracks,"ROUTESL4RA","RoutesFreeRoam.bin");
                var original=Files.ReadFile(source,32<<20);
                var routes=NativeGraph.Read(original,Path.GetFileName(source)).ApplyAdvanced(original,carp);
                if(!routes.AsSpan().SequenceEqual(original))
                {
                    var folder=Directory.CreateDirectory(Path.Combine(stage,"models","files","TRACKS","ROUTESL4RA"));
                    await File.WriteAllBytesAsync(Path.Combine(folder.FullName,"RoutesFreeRoam.bin"),routes);
                }
            }
            string models=Path.Combine(stage,"models");
            if(!Directory.Exists(models)||!Directory.EnumerateFiles(models,"*",SearchOption.AllDirectories).Any())
                throw new InvalidDataException("書き出す道路・モデル・CARP の変更がありません。");
            Files.Atomic(destination,output=>{
                using var zip=new ZipArchive(output,ZipArchiveMode.Create,true);
                if(loader!=null)
                {
                    zip.CreateEntryFromFile(loader,"scripts/FRSWorldLoader.asi");
                    zip.CreateEntryFromFile(Dependency("ZL_UG2_LICENSE","FRS World Loader のライセンスが見つかりません。",
                        Path.Combine(tools,"FRS-LICENSE.txt")),"FRS-LICENSE.txt");
                }
                foreach(var file in Directory.EnumerateFiles(models,"*",SearchOption.AllDirectories))
                    zip.CreateEntryFromFile(file,Path.GetRelativePath(stage,file).Replace('\\','/'),CompressionLevel.Fastest);
                using (var manifest=zip.CreateEntry("export-report.json").Open())
                    JsonSerializer.Serialize(manifest,new {target="ug2",mode=input.Mode,report});
                using var text=new StreamWriter(zip.CreateEntry(EditorLanguage.Text("導入方法.txt",input.Language)).Open());
                text.Write(EditorLanguage.Text("Underground 2 (PC) ベイビュー用。FRS World Loader と ASI Loader が必要です。ゲームを終了し、models フォルダーを検証用ゲームフォルダーへ展開してください。",input.Language));
            });
            return report;
        }
        finally{work.Delete(true);}
    }

    internal static async Task<JsonElement> Compile(string tools,List<string> packages,string installation,string assemblyFolder,
        string? previous, string? hprContext = null, CancellationToken cancellation = default,string? mapngMaterials=null)
    {
        string compiler = Dependency("ZL_W2C_BUNDLE", "W2C のバンドルコンパイラーが見つかりません。",
            Path.Combine(tools, "bundle.py"));
        string repacker = Dependency("ZL_W2C_REPACKER", "W2CMWv2Repack.exe が見つかりません。",
            Path.Combine(tools, "W2CMWv2Repack.exe"));
        // Hundreds of cell assemblies overflow the Windows command line, so large
        // districts hand the compiler a list file instead of positional arguments.
        string listFile = Path.Combine(Path.GetDirectoryName(assemblyFolder)!, "assembly-packages.txt");
        File.WriteAllLines(listFile, packages);
        var args = new List<string> { Path.Combine(tools, "compile_assembly.py"), packages[0], installation,
            assemblyFolder, repacker, Path.GetDirectoryName(compiler)!, "--packages-file", listFile };
        if (previous != null){args.Add("--previous");args.Add(previous);}
        if (hprContext != null) { args.Add("--seacrest-project"); args.Add(hprContext); }
        if (mapngMaterials != null) { args.Add("--mapng-materials"); args.Add(mapngMaterials); }
        using var report = JsonDocument.Parse(await RunPython(tools,args,"MW の書き出し",cancellation,hprContext != null));
        return report.RootElement.Clone();
    }

    private static Task<string> RunPython(string tools,IEnumerable<string> args,string operation, CancellationToken cancellation = default, bool fullWorld = false)
    {
        var bundled = Path.Combine(tools,"python","python.exe");
        var python = Environment.GetEnvironmentVariable("ZL_PYTHON") ?? (File.Exists(bundled) ? bundled : null);
        string[] options = python == null ? ["-3.12","-B","-X","utf8"] : ["-B","-X","utf8"];
        return Run(python??"py.exe",options.Concat(args),operation,cancellation,fullWorld);
    }

    private static async Task<string> Run(string executable,IEnumerable<string> args,string operation, CancellationToken cancellation = default, bool fullWorld = false)
    {
        var start = new ProcessStartInfo(executable)
        {
            UseShellExecute = false, CreateNoWindow = true, RedirectStandardOutput = true, RedirectStandardError = true
        };
        start.Environment["PYTHONIOENCODING"] = "utf-8";
        start.StandardErrorEncoding = start.StandardOutputEncoding = Encoding.UTF8;
        foreach(var arg in args)start.ArgumentList.Add(arg);

        using var process = Process.Start(start) ?? throw new IOException(operation+"を開始できません。");
        var stdout = process.StandardOutput.ReadToEndAsync();
        var stderr = process.StandardError.ReadToEndAsync();
        using var timeout = CancellationTokenSource.CreateLinkedTokenSource(cancellation);
        if (!fullWorld) timeout.CancelAfter(TimeSpan.FromMinutes(15));
        try { await process.WaitForExitAsync(timeout.Token); }
        catch (OperationCanceledException)
        {
            if (!process.HasExited) process.Kill(true);
            await process.WaitForExitAsync();
            cancellation.ThrowIfCancellationRequested();
            throw new IOException(operation+"がタイムアウトしました。");
        }
        string error = await stderr;
        if (process.ExitCode != 0)
            throw new IOException(error.Split('\n', StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries).LastOrDefault()
                ?? operation+"に失敗しました。");
        return await stdout;
    }
}
