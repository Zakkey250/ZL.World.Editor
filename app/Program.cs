using Microsoft.Web.WebView2.Core;
using Microsoft.Web.WebView2.WinForms;
using System.Text.Json;

namespace ZL;

internal static class Program
{
    [STAThread]
    static int Main(string[] args)
    {
        if (args is ["--export-mw-tiles", var plan, var archive, var receipt])
        {
            try
            {
                using var json=JsonDocument.Parse(File.ReadAllBytes(plan));
                var root=json.RootElement;
                var input=root.GetProperty("request").Deserialize<GameExportRequest>(
                    new JsonSerializerOptions{PropertyNameCaseInsensitive=true})!;
                if(input.Mode!="mw-replacement-package"||input.MapngProjects is not {Length: >0})
                    throw new InvalidDataException("MapNG タイルの置換書き出しを指定してください。");
                var result=GameExport.Find("mw")!.Write(archive,root.GetProperty("targetBase").GetString()!,
                     input,new WorldAssemblies(new GameLibrary()),null).GetAwaiter().GetResult();
                File.WriteAllText(receipt,result.GetRawText());
                return 0;
            }
            catch(Exception error)
            {
                File.WriteAllText(receipt,JsonSerializer.Serialize(new { error=error.Message }));
                return 1;
            }
        }
        if (args is ["--export-world-to-mw", var request, var output, var report])
        {
            try
            {
                var raw = File.ReadAllText(request);
                using var json = JsonDocument.Parse(raw);
                var root = json.RootElement;
                if(root.GetProperty("request").TryGetProperty("frsRoads",out var authored) && authored.ValueKind==JsonValueKind.Object)
                {
                    var build = root.GetProperty("request").Deserialize<GameExportRequest>(
                        new JsonSerializerOptions {PropertyNameCaseInsensitive=true})!;
                    var authoredReport = WorldToMwExport.Write(output,root.GetProperty("targetBase").GetString()!,
                        root.GetProperty("games").GetProperty(WorldToMwExport.United).GetString()!,build,
                        CancellationToken.None,WorldToMwExport.United);
                    File.WriteAllText(report,authoredReport.GetRawText());
                    return 0;
                }
                var modules = new WorldModules(Path.Combine(AppContext.BaseDirectory, "module"));
                var converter = modules.Select("converter", "world", "mw", project: true)
                    ?? throw new InvalidDataException("WorldtoMW モジュールがありません。");
                var result = modules.ExportProject(converter, raw, output).GetAwaiter().GetResult();
                File.WriteAllText(report, result.GetRawText());
                return 0;
            }
            catch (Exception error)
            {
                File.WriteAllText(report, JsonSerializer.Serialize(new { error = error.Message }));
                return 1;
            }
        }
        ApplicationConfiguration.Initialize();
        Application.Run(new EditorWindow(args.FirstOrDefault()));
        return 0;
    }
}

internal sealed partial class EditorWindow : Form
{
    private const string Origin = "https://studio.zl.local";
    private readonly WebView2 view = new() { Dock = DockStyle.Fill };
    private string? path, inputPath;
    private SourceData? source;
    private NativeGraph? graph;
    private MwWorld? mwWorld;
    private readonly GameLibrary games = new();
    private readonly EditorLanguage language = new();
    private readonly WorldAssemblies assemblies;
    private readonly Dictionary<string,MwWorld> assemblySources = new();
    private EditorApi? editorApi;
    private readonly Dictionary<string,(string file,MwWorld world)> gameAssets = new();
    private readonly Dictionary<string,(MwWorld world,NativeGraph? graph,float[]? legacyPivot)> worldAssemblies = new(StringComparer.OrdinalIgnoreCase);
    private (SourceData? source, NativeGraph? graph, MwWorld? mw, string? path, string? input)? pending;
    private bool dirty, busy;
    private bool closingAfterSettings;
    private string? initial;
    public EditorWindow(string? initialFile,string? conversionProject=null)
    {
        assemblies = new WorldAssemblies(games);
        initial = initialFile;
        localProject=conversionProject;
        Text = "ZL World Editor"; Width = 1536; Height = 960; MinimumSize = new Size(900,600);
        if (Environment.ProcessPath is { } exe && Path.GetFileName(exe) == "ZL World Editor.exe")
            Icon = Icon.ExtractAssociatedIcon(exe);
        StartPosition = FormStartPosition.CenterScreen;
        Controls.Add(view);
        Shown += async (_,_) => {
            try {
                var env = await CoreWebView2Environment.CreateAsync(null,
                    Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),"ZLWorldEditor","WebView"));
                await view.EnsureCoreWebView2Async(env);
                var core = view.CoreWebView2;
                core.SetVirtualHostNameToFolderMapping("studio.zl.local", Path.Combine(AppContext.BaseDirectory,"web"), CoreWebView2HostResourceAccessKind.Deny);
                core.Settings.AreDefaultContextMenusEnabled = false; core.Settings.IsZoomControlEnabled = false;
                core.Settings.AreBrowserAcceleratorKeysEnabled = false;
                core.NavigationStarting += (_,e) => { if (e.Uri != Origin+"/index.html") e.Cancel = true; };
                core.NewWindowRequested += (_,e) => e.Handled = true;
                core.WebMessageReceived += OnMessage;
                await core.AddScriptToExecuteOnDocumentCreatedAsync(PersonalUiSettings.Bootstrap());
                core.Navigate(Origin+"/index.html");
            } catch (WebView2RuntimeNotFoundException) {
                MessageBox.Show(this,language.Text("Microsoft Edge WebView2 Runtime (x64) をインストールしてから起動してください。"),Text);
                Close();
            } catch (Exception e) { MessageBox.Show(this,e.Message,Text); Close(); }
        };
        FormClosed += (_, _) => {editorApi?.Dispose();localBuild?.Dispose();};
        FormClosing += async (_, e) => {
            if(closingAfterSettings)return;
            e.Cancel=true;
            if (busy || localBuild!=null || (dirty && MessageBox.Show(this,language.Text("変更を保存せずに終了しますか？"),Text,MessageBoxButtons.YesNo,MessageBoxIcon.Question) != DialogResult.Yes)) return;
            try
            {
                if(view.CoreWebView2 is { } core)
                {
                    string snapshot=await core.ExecuteScriptAsync("globalThis.zlPersonalUiSnapshot?.()??null");
                    if(JsonSerializer.Deserialize<Dictionary<string,string>>(snapshot) is { } values)PersonalUiSettings.Save(values);
                }
            }
            catch(Exception ex){MessageBox.Show(this,language.Text(ex.Message),Text);return;}
            closingAfterSettings=true;Close();
        };
    }

    private string? SelectOpen(string filter)
    {
        using var dialog = new OpenFileDialog { Filter = language.FileFilter(filter), CheckFileExists = true };
        return dialog.ShowDialog(this) == DialogResult.OK ? dialog.FileName : null;
    }
    private string? SelectSave(string filter, string name)
    {
        using var dialog = new SaveFileDialog { Filter = language.FileFilter(filter), FileName = name, AddExtension = true, OverwritePrompt = true };
        return dialog.ShowDialog(this) == DialogResult.OK ? dialog.FileName : null;
    }
    private string? SelectGameFolder()
    {
        using var dialog = new FolderBrowserDialog {
            Description = language.Text("ゲームフォルダから開く"), UseDescriptionForTitle = true, ShowNewFolderButton = false
        };
        if (mwWorld?.Installed is { } mounted) dialog.InitialDirectory = mounted.Root;
        return dialog.ShowDialog(this) == DialogResult.OK ? dialog.SelectedPath : null;
    }
    private async void OnMessage(object? sender, CoreWebView2WebMessageReceivedEventArgs e)
    {
        if (e.Source != Origin+"/index.html") return;
        using var json = JsonDocument.Parse(e.WebMessageAsJson);
        var msg = json.RootElement;
        int id = msg.GetProperty("id").GetInt32();
        void Reply(object? value, string? error = null) =>
            view.CoreWebView2.PostWebMessageAsJson(JsonSerializer.Serialize(new { id, value, error=error==null?null:language.Text(error) }));
        string op = msg.GetProperty("op").GetString() ?? "";
        var arg = msg.GetProperty("arg");
        if(op=="personalUiSettings")
        {
            try{PersonalUiSettings.Save(arg.Deserialize<Dictionary<string,string>>()??[]);Reply(null);}
            catch(Exception ex){Reply(null,ex.Message);}return;
        }
        if (op is "openPersonalFolder" or "personalAssets" or "personalAsset" or "classificationRules" or "classificationSet" or "classificationSetBatch" or "mwModelRuns")
        {
            try
            {
                if (op == "openPersonalFolder")
                {
                    System.Diagnostics.Process.Start(new System.Diagnostics.ProcessStartInfo(PersonalSettings.Root){UseShellExecute=true});
                    Reply(PersonalSettings.Root);
                }
                else if (op == "personalAssets") Reply(await Task.Run(PersonalAssets.List));
                else if (op == "personalAsset") Reply(await Task.Run(()=>PersonalAssets.Read(arg.GetString())));
                else if (op == "classificationRules") Reply(await Task.Run(ModelClassificationDatabase.Read));
                else if (op == "classificationSet") Reply(await Task.Run(()=>ModelClassificationDatabase.Set(arg.GetProperty("game").GetString()!,
                    arg.GetProperty("name").GetString()!,arg.GetProperty("layer").GetString())));
                else if(op=="classificationSetBatch")Reply(await Task.Run(()=>ModelClassificationDatabase.SetMany(arg.GetProperty("game").GetString()!,
                    arg.GetProperty("names").Deserialize<string[]>()??[],arg.GetProperty("layer").GetString())));
                else
                {
                    string? token=arg.GetProperty("token").GetString();
                    var scene=mwWorld?.Token==token?mwWorld:worldAssemblies.Values.FirstOrDefault(entry=>entry.world.Token==token).world;
                    if (scene == null) throw new InvalidDataException("ワールドが読み込まれていません。");
                    int section=arg.GetProperty("section").GetInt32();
                    var runs=await Task.Run(()=>scene.AuditSceneryLayers(section));
                    Reply(new{game=ModelClassificationDatabase.Family(scene.Source),runs});
                }
            }
            catch(Exception ex){Reply(null,ex.Message);}
            return;
        }
        if (op is "localeGet" or "localeSet")
        {
            try
            {
                if(op=="localeGet") Reply(new { preference=language.Preference, system=language.Current });
                else Reply(language.Set(arg.GetString()));
            }
            catch(Exception ex){Reply(null,ex.Message);}
            return;
        }
        if (op is "apiStart" or "apiStop" or "apiPoll")
        {
            try
            {
                if (op == "apiStart")
                {
                    editorApi ??= new EditorApi();
                    Reply(new { editorApi.Url, editorApi.Descriptor, pid = Environment.ProcessId });
                }
                else if (op == "apiStop")
                {
                    editorApi?.Dispose();
                    editorApi = null;
                    Reply(null);
                }
                else Reply(editorApi?.Poll(arg));
            }
            catch (Exception ex) { Reply(null, ex.Message); }
            return;
        }
        if (op == "dirty") { dirty = arg.GetBoolean(); Reply(null); return; }
        if (op is "modulesCancel" or "pluginsCancel") { Reply(CancelWorldModule()); return; }
        if (op is "listGames" or "assemblies")
        {
            try { Reply(await Task.Run(()=>op == "listGames" ? ListGameCards() : assemblies.List())); }
            catch (Exception ex) { Reply(null, ex.Message); }
            return;
        }
        if(op is "mwMotion" or "mwRenderPolicy")
        {
            try
            {
                var sceneWorld=mwWorld;
                var data=sceneWorld?.Token==arg.GetString()&&sceneWorld!=null
                    ? await Task.Run(()=>op=="mwMotion"?sceneWorld.Motion:sceneWorld.Installed?.RenderPolicy) : null;
                if(!IsDisposed)Reply(ReferenceEquals(sceneWorld,mwWorld)?data:null);
            }
            catch(Exception ex){if(!IsDisposed)Reply(null,ex.Message);}
            return;
        }
        if (op is "mwSection" or "mwTexture" or "mwAsset" or "mwAnimated" or "mwCoast" or "mwContacts" or "mwBarriers" or "assemblyMesh" or "assemblyCollision")
        {
            try
            {
                var token = arg.GetProperty("token").GetString();
                var linked = worldAssemblies.Values.FirstOrDefault(entry => entry.world.Token == token).world;
                var world = mwWorld?.Token == token ? mwWorld : linked ?? (op is "mwSection" or "mwContacts" ? null :
                    gameAssets.Values.FirstOrDefault(entry => entry.world.Token == token).world ??
                    assemblySources.Values.FirstOrDefault(entry => entry.Token == token));
                if (world == null) { Reply(null); return; }
                long key = op == "mwContacts" ? 0 : arg.GetProperty("key").GetInt64();
                using var data = await Task.Run(() => op switch {
                    "mwSection" => world.GetSection(checked((int)key)),
                    "mwAsset" => world.GetAsset(checked((uint)key)),
                    "mwAnimated" => world.GetAnimatedAsset(key),
                    "mwCoast" => world.Installed?.ReadCoast(),
                    "mwBarriers" => world.Installed?.ReadBarriers(),
                    "mwContacts" => world.ReadContacts(arg.GetProperty("center").Deserialize<float[]>() ?? [],
                        arg.GetProperty("radius").GetSingle(),arg.GetProperty("height").GetSingle()),
                    "assemblyMesh" => world.GetAssembly(),
                    "assemblyCollision" => world.GetAssemblyCollision(),
                    _ => world.GetRenderTexture(key)
                });
                if (IsDisposed) return;
                if (data == null || data.Length==0 || (!ReferenceEquals(world,mwWorld) && !ReferenceEquals(world,linked) &&
                    (op is "mwSection" or "mwContacts" || !(gameAssets.Values.Any(entry => ReferenceEquals(entry.world,world)) ||
                        assemblySources.ContainsValue(world)))))
                { Reply(null); return; }
                var core = view.CoreWebView2;
                using var buffer = core.Environment.CreateSharedBuffer((ulong)data.Length);
                using (var destination = buffer.OpenStream()) data.CopyTo(destination);
                core.PostSharedBufferToScript(buffer, CoreWebView2SharedBufferAccess.ReadOnly,
                    JsonSerializer.Serialize(new { id }));
            }
            catch (Exception ex) { if (!IsDisposed) Reply(null, ex.Message); }
            return;
        }
        if (busy) { Reply(null,"処理が完了するまでお待ちください。"); return; }
        busy = true;
        try {
            switch (op) {
                case "exportPlans": Reply(await Task.Run(()=>ExportPlans(arg.GetProperty("sourceGame").GetString()??"user",arg.GetProperty("sourceVariant").GetString(),arg.TryGetProperty("omitSanJuan",out var omitIsland)&&omitIsland.ValueKind==JsonValueKind.True)));break;
                case "startWorldChoices": Reply(StartWorldChoices(arg.GetString()!));break;
                case "modulesList": Reply(await Task.Run(() => worldModules.List(language.Text))); break;
                case "modulesOpenFolder": Reply(OpenExtensionsFolder(plugins: false)); break;
                case "modulesRun": Reply(await RunWorldModule(arg)); break;
                case "pluginsList": Reply(await Task.Run(() => worldModules.ListPlugins(language.Text))); break;
                case "pluginsOpenFolder": Reply(OpenExtensionsFolder(plugins: true)); break;
                case "pluginsRun": Reply(await RunWorldModule(arg, plugin: true)); break;
                case "new":
                    path = inputPath = null; source = null; graph = null; mwWorld = null; dirty = false; pending = null; Reply(true); break;
                case "initial": Reply(initial != null); break;
                case "localWindow":
                    var projectFile=SelectOpen("ZL World Editor|*.zlworld");
                    if(projectFile!=null)new EditorWindow(null,projectFile).Show(this);
                    Reply(projectFile!=null);break;
                case "localProject": case "localGame": case "localTextures": case "localParent": case "localClose":
                case "localPrepare": case "localFinish": case "localCancel":
                    Reply(await LocalCommand(op,arg));break;
                case "checkUpdate":
                    var updateStatus = await UpdateApplication();
                    Reply(updateStatus);
                    if (updateStatus == null) BeginInvoke((Action)Close);
                    break;
                case "releaseLink":
                    if (ReleaseLinks.Find(arg.GetString()) is { } link)
                    {
                        using var browser = System.Diagnostics.Process.Start(new System.Diagnostics.ProcessStartInfo(link.AbsoluteUri) { UseShellExecute=true });
                        Reply(true);
                    }
                    else Reply(false);
                    break;
                case "gameExport":
                    var targetId = arg.GetProperty("target").GetString() ?? "";
                    var targetGame=GameLibrary.Get(targetId);
                    var targetFormat = GameExport.Find(targetId);
                    var buildRequest = arg.GetProperty("input").Deserialize<GameExportRequest>(
                        new JsonSerializerOptions { PropertyNameCaseInsensitive = true }) ?? throw new InvalidDataException("書き出しデータがありません。");
                    
                    bool ug2Preview = targetId == "ug2" && buildRequest.Mode == "ug2-world-preview";
                    bool worldPortPackage = targetId == "mw" && buildRequest.Mode == "world-to-mw";
                    bool replacementPackage = targetId == "mw" && buildRequest.Mode == "mw-replacement-package";
                    bool stockPackage = targetId == "mw" && (worldPortPackage || replacementPackage || buildRequest.Mode == "mw-stock-package");
                    bool unitedPackage=worldPortPackage&&(mwWorld?.Source.United==true||
                        buildRequest.PlacedWorlds is [{Game:WorldToMwExport.United}]);
                    var targetBase = stockPackage && mwWorld?.Source is { Ug2:false, Carbon:false, Undercover:false, World:false, Hpr:false, Mw2012:false, W2cGeneration:null, WorldPortGeneration:null } rockport
                        ? Path.Combine(Path.GetDirectoryName(rockport.Path)!, "L2RA.BUN")
                        : targetId == "mw" && !stockPackage && mwWorld?.Installed is { WorldPort:false } installedW2c ? installedW2c.Installation : null;
                    if(!replacementPackage)targetBase ??= ug2Preview ? "" : games.Locate(GameLibrary.Get(targetId));
                    if(targetBase!=null&&targetId=="mw"&&!stockPackage)
                    {
                        string exportGameRoot=Directory.GetParent(Path.GetDirectoryName(targetBase)!)!.FullName;
                        string installation=Path.Combine(exportGameRoot,"W2CMWPublic","installation.json");
                        if(File.Exists(installation))targetBase=installation;
                    }
                    targetBase ??= SelectOpen(stockPackage?"Most Wanted (2005) Rockport|L2RA.BUN":targetFormat?.BaseFilter??targetGame.Filter);
                    if (targetBase == null) { Reply(null); break; }
                    string? preparedVariant = unitedPackage ? WorldToMwExport.United :
                        worldPortPackage && mwWorld?.Source is { World: true, W2cGeneration: null } ? "world" : null;
                    string? selectedWorldReceipt = null;
                    if (preparedVariant != null && buildRequest.WorldGenerationReceipt == null &&
                        !WorldToMwExport.HasGeneration(targetBase, preparedVariant, buildRequest.OmitSanJuan))
                    {
                        selectedWorldReceipt = SelectOpen(preparedVariant == "world"
                            ? "NFS World の変換済み世代|generation.json"
                            : buildRequest.OmitSanJuan
                                ? "サンフアン島を除外した United の世代|generation.json"
                                : "United の変換済み世代|generation.json");
                        if (selectedWorldReceipt == null) { Reply(null); break; }
                        buildRequest = buildRequest with { WorldGenerationReceipt = selectedWorldReceipt };
                    }
                    bool seacrest = targetId == "mw" && buildRequest.Mode == "hpr-w2c-addon";
                    string? extracted = seacrest ? SelectDirectory("HPR の抽出結果（world.json があるフォルダー）") : null;
                    if (seacrest && extracted == null) { Reply(null); break; }
                    var targetZip = SelectSave("ゲーム用パッケージ|*.zip",
                        seacrest ? "W2CtoMW-Seacrest-Addon.zip" : worldPortPackage ? "ZL-World-to-MW.zip" : replacementPackage ? "ZL-MW-World-Replacement.zip" : stockPackage ? "ZL-Rockport-Bayview.zip" : ug2Preview ? "ZL-UG2-Palmont-Preview.zip" :
                        buildRequest.Mode=="w2c-addon"&&buildRequest.PlacedWorlds is [{Game:"ug2"}]?
                            "W2CtoMW-Bayview-Addon.zip":$"ZL-World-{targetId}.zip");
                    if (targetZip == null) { Reply(null); break; }
                    if (seacrest)
                    {
                        using var cancellation = new CancellationTokenSource();
                        moduleCancellation = cancellation;
                        try
                        {
                            var converted = await Task.Run(() => ExportHprProject(targetBase, extracted!, arg.GetProperty("project"),
                                targetZip, buildRequest, cancellation.Token));
                            Reply(new { name = Path.GetFileName(targetZip), report = converted });
                        }
                        finally { moduleCancellation = null; }
                        break;
                    }
                    var buildReport = await Task.Run(()=>ExportThroughModule(targetId,targetBase,buildRequest with{Language=language.Current},targetZip,arg.TryGetProperty("project",out var projectExport)?projectExport:null));
                    if (selectedWorldReceipt != null)
                        WorldToMwExport.RememberReceipt(preparedVariant!, buildRequest.OmitSanJuan, selectedWorldReceipt);
                    Reply(new { name = Path.GetFileName(targetZip), report = buildReport }); break;
                case "exportMap":
                    var mapPath=SelectSave("PNG マップと座標情報|*.zip","ZL-Maps.zip");
                    if(mapPath==null){Reply(null);break;}
                    await Task.Run(()=>MapExport.Write(mapPath,arg));
                    Reply(Path.GetFileName(mapPath));break;
                case "exportWorldPhysics":
                    var transferWorld=mwWorld;
                    var transferGraph=graph;
                    if(arg.TryGetProperty("file",out var transferReference) && transferReference.GetString() is { } transferFile)
                    {
                        if(!worldAssemblies.TryGetValue(transferFile,out var linkedTransfer))
                            throw new InvalidDataException("ワールドアセンブリの参照元を確認してください。");
                        (transferWorld,transferGraph)=(linkedTransfer.world,linkedTransfer.graph);
                    }
                    if(transferWorld==null || transferGraph==null || !transferWorld.HasTransferContacts)
                        throw new InvalidDataException("接触判定と道路データを持つワールドを開いてください。");
                    string transferTarget=arg.GetProperty("target").GetString()??"";
                    var placement=arg.GetProperty("placement").Deserialize<WorldPhysicsTransfer.Placement>(
                        new JsonSerializerOptions { PropertyNameCaseInsensitive=true })??
                        throw new InvalidDataException("アセンブリの配置座標が無効です。");
                    string? transferLayout=transferTarget switch {
                        "mw"=>SelectOpen("Most Wanted (2005) TRACKS|L2RA.BUN"),
                        "mw-w2c"=>SelectOpen("MW の W2C ベース世代|installation.json"),_=>null
                    };
                    if(transferTarget is "mw" or "mw-w2c" && transferLayout==null){Reply(null);break;}
                    var transferArea=arg.TryGetProperty("area",out var areaInfo)?
                        areaInfo.Deserialize<WorldPhysicsTransfer.Window>(new JsonSerializerOptions { PropertyNameCaseInsensitive=true }):null;
                    var transferZip=SelectSave("ワールド変換パッケージ|*.zip",$"ZL-Physics-{transferTarget}.zip");
                    if(transferZip==null){Reply(null);break;}
                    var transferReport=await Task.Run(()=>WorldPhysicsTransfer.Write(transferZip,transferWorld,transferGraph,
                        transferTarget,placement,transferLayout,transferArea));
                    Reply(new { name=Path.GetFileName(transferZip),report=transferReport });break;
                case "mapNg":
                    using (var picker = new OpenFileDialog { Filter = language.FileFilter("MapNG 3D モデル|*.glb"),
                        CheckFileExists = true, Multiselect = true })
                    {
                        if (picker.ShowDialog(this) != DialogResult.OK) { Reply(null); break; }
                        Reply(await Task.Run(() => MapNgImport.Read(picker.FileNames)));
                    }
                    break;
                case "openWorldAssembly":
                    var game = GameLibrary.Get(arg.GetProperty("game").GetString());
                    string? registeredFile = arg.TryGetProperty("file",out var savedFile) ? savedFile.GetString() : games.Locate(game);
                    bool rebound=registeredFile!=null&&!File.Exists(registeredFile);
                    if(rebound)registeredFile=games.Locate(game);
                    if (registeredFile==null || !Path.IsPathFullyQualified(registeredFile) || !File.Exists(registeredFile) || !game.Matches(registeredFile))
                        throw new FileNotFoundException("ワールドアセンブリの参照元を確認してください。"+(registeredFile??game.Name));
                    bool packedVariant=arg.TryGetProperty("variant",out var requestedVariant)&&requestedVariant.GetString() is "world-port" or "w2c";
                    if(worldAssemblies.TryGetValue(registeredFile,out var cachedWorld)&&(cachedWorld.world.Installed!=null)!=packedVariant)worldAssemblies.Remove(registeredFile);
                    if (!worldAssemblies.TryGetValue(registeredFile,out var linkedWorld))
                    {
                        var prepared=await Task.Run(()=>Prepare(registeredFile,arg.TryGetProperty("variant",out var sourceVariant)&&sourceVariant.GetString() is "world-port" or "w2c"?"open":game.Operation));
                        var original=prepared.mw??throw new InvalidDataException("ワールドアセンブリの区画を読み込めません。");
                        var originalRoutes=prepared.graph;
                        float[]? legacyPivot=original.CriterionLegacyPivot;
                        if(game.Id=="carbon" && originalRoutes is { Nodes.Count: >0 })
                            legacyPivot=Enumerable.Range(0,3).Select(axis=>originalRoutes.Nodes
                                .Select(p=>p[axis]).Order().ElementAt(originalRoutes.Nodes.Count/2)).ToArray();
                        NativeGraph? mapRoutes=game.Id=="carbon"?originalRoutes?.MainComponent():originalRoutes;
                        worldAssemblies[registeredFile]=linkedWorld=(original,mapRoutes,legacyPivot);
                    }
                    if (!rebound && arg.TryGetProperty("bytes",out var savedBytes) && savedBytes.GetInt64()!=linkedWorld.world.Source.Length)
                        throw new InvalidDataException("ワールドアセンブリの参照元のサイズが保存時から変わっています。");
                    Reply(new {file=registeredFile,bytes=linkedWorld.world.Source.Length,game=game.Id,name=game.Name,
                        alignment=arg.TryGetProperty("alignToBase",out var align)&&align.GetBoolean()&&(pending?.mw??mwWorld)!=null?await Task.Run(()=>AlignToBase(linkedWorld.world,registeredFile)):null,
                        catalog=game.Id=="carbon"?linkedWorld.world.CarbonMainlandCatalog:linkedWorld.world.Catalog,
                        routes=linkedWorld.world.CriterionRouteView??linkedWorld.graph?.View,legacyPivot=linkedWorld.legacyPivot}); break;
                case "openAssembly":
                    string assemblyId = arg.GetString() ?? "";
                    if (!assemblySources.TryGetValue(assemblyId, out var assembly))
                    {
                        assemblySources.Clear();
                        assemblySources[assemblyId] = assembly = await Task.Run(() => assemblies.Open(assemblyId));
                    }
                    var routes=await Task.Run(assembly.GetAssemblyCarp);
                    Reply(new { token = assembly.Token, sections = assembly.SectionCount, routes, generatedCollision=!assembly.Source.Ug2 }); break;
                case "exportAssembly":
                    string exportId = arg.GetProperty("assembly").GetString() ?? "";
                    var exportPosition = arg.GetProperty("position").Deserialize<float[]>() ?? [];
                    var exportAngles = new[] { arg.GetProperty("pitch").GetSingle(), arg.GetProperty("rotation").GetSingle(),
                        arg.GetProperty("roll").GetSingle() };
                    float exportScale = arg.GetProperty("scale").GetSingle();
                    var exportPath = SelectSave("ZL World Loader MW|*.zlassembly",exportId+".zlassembly");
                    if (exportPath == null) { Reply(null); break; }
                    await Task.Run(() => AssemblyExport.Write(exportPath, assemblies.Open(exportId), exportId,
                        exportPosition, exportAngles, exportScale));
                    Reply(Path.GetFileName(exportPath)); break;
                case "sunsetProfiles": Reply(await Task.Run(()=>SunsetProfiles.Read(games,AppContext.BaseDirectory))); break;
                case "launchGame":
                    if(mwWorld is not { } current)throw new InvalidOperationException("先にゲームのワールドを開いてください。");
                    string baseLayout=WorldTracks.ModNetBase(current.Source.Path)??current.Source.Path;
                    string root=Path.GetDirectoryName(Path.GetDirectoryName(baseLayout))!;
                    string[] names=current.Source.Mw2012?["NFS13.exe"]:current.Source.Hpr?["NFS11Remastered.exe"]:current.Source.Undercover?["nfs.exe"]:current.Source.Ug2?["Launch-SV-Safe.exe","SPEED2.EXE"]:
                        current.Source.World?["soapbox.exe","nfsw.exe"]:current.Source.Carbon?["Launch-SV-Safe.exe","nfsc.exe","speed.exe"]:
                        ["Launch-SV-Safe.exe","speed.exe"];
                    string? executable=names.Select(name=>Path.Combine(root,name)).FirstOrDefault(File.Exists);
                    if(executable==null)throw new FileNotFoundException("ワールド参照元のゲームフォルダーに起動ファイルがありません。");
                    using(var started=System.Diagnostics.Process.Start(new System.Diagnostics.ProcessStartInfo(executable){
                        WorkingDirectory=root,UseShellExecute=true
                    })) {}
                    Reply(Path.GetFileName(executable));break;
                case "registerGame":
                    var registration = GameLibrary.Get(arg.GetString());
                    var chosen = SelectOpen(registration.Filter);
                    if (chosen == null) { Reply(null); break; }
                    await Task.Run(() => games.Register(registration,chosen));
                    gameAssets.Remove(registration.Id);
                    assemblySources.Clear();
                    Reply(games.List()); break;
                case "gameAssets":
                    var assetGame = GameLibrary.Get(arg.GetString());
                    if (!assetGame.HasAssets) { Reply(null); break; }
                    var assetFile = games.Locate(assetGame) ?? throw new FileNotFoundException("設定でゲームを登録してください。");
                    if (!gameAssets.TryGetValue(assetGame.Id,out var library) || library.file != assetFile)
                    {
                        var catalogWorld = mwWorld is { Installed:null } &&
                            Path.Combine(Path.GetDirectoryName(mwWorld.Source.Path)!,mwWorld.Source.LayoutName).Equals(assetFile,StringComparison.OrdinalIgnoreCase)
                            ? mwWorld : await Task.Run(() => Prepare(assetFile,assetGame.Operation).mw)
                            ?? throw new InvalidDataException("アセットを読み込めません。");
                        library = (assetFile,catalogWorld);
                        gameAssets[assetGame.Id] = library;
                    }
                    Reply(library.world.AssetCatalog); break;
                case "openGameFolder":
                    var folder = SelectGameFolder();
                    if (folder == null) { Reply(null); break; }
                    var pickedGame = await Task.Run(() => {
                        var target = GameFolder.Resolve(folder);
                        return Prepare(target.file,target.operation);
                    });
                    pending = (pickedGame.source,pickedGame.graph,pickedGame.mw,pickedGame.path,pickedGame.input);
                    Reply(pickedGame.payload); break;
                case "open":
                case "openProjectFile":
                case "openMw":
                case "openWorld":
                case "openCarbon":
                case "openUg2":
                case "openUndercover":
                case "openGame":
                    var openGame = op == "openGame" ? GameLibrary.Get(arg.ValueKind==JsonValueKind.String?arg.GetString():arg.GetProperty("id").GetString()) : null;
                    string? file = openGame == null ? initial ?? SelectOpen(op switch {
                        "openProjectFile" => "ZL / FRS プロジェクト|*.zlworld;*.frsworld",
                        "openMw" => "純正MW（TRACKSフォルダー）|L2RA.BUN;STREAML2RA.BUN",
                        "openWorld" => "NFS World（Tracks / TracksHigh）|L5RA.BUN",
                        "openCarbon" => "Carbon Palmont|L5RA.BUN;STREAML5RA.BUN",
                        "openUg2" => "Underground 2 Bayview（TRACKS）|L4RA.BUN;STREAML4RA.BUN",
                        "openUndercover" => "Undercover Tri-City Bay（TRACKS）|L8R_MW2.BUN;STREAML8R_MW2.BUN",
                        _ => "ワールド・道路データ|*.zlworld;*.frsworld;*.w2p;*.bun;PVS.BNDL;Routes*.bin|ZL プロジェクト|*.zlworld|FRS ワールド|*.frsworld|NFS ワールド・道路ネットワーク|*.bun;PVS.BNDL;Routes*.bin|W2C セクション|*.w2p"
                    }) : games.Locate(openGame) ?? throw new FileNotFoundException("設定でゲームを登録してください。");
                    initial = null;
                    if (file == null) { Reply(null); break; }
                    file = Path.GetFullPath(file);
                    var loaded = await Task.Run(() => {
                        if (Directory.Exists(file))
                        {
                            var target = GameFolder.Resolve(file);
                            return Prepare(target.file,target.operation);
                        }
                        return Prepare(file, openGame?.Operation ?? op);
                    });
                    pending = (loaded.source, loaded.graph, loaded.mw, loaded.path, loaded.input);
                    if(openGame!=null)
                    {
                        var payload=JsonSerializer.SerializeToNode(loaded.payload)!;
                        payload["projectSetup"]=JsonSerializer.SerializeToNode(new{schema=1,targetGame=openGame.Id,targetFile=file,
                            baseWorld=new{game=openGame.Id,file,origin=new[]{0,0,0},locked=true}});
                        Reply(payload);
                    }
                    else Reply(loaded.payload);break;
                case "accept":
                    var next = pending ?? throw new InvalidOperationException("読み込み中のデータがありません。");
                    (source, graph, mwWorld, path, inputPath) = next; pending = null; dirty = false; Reply(true); break;
                case "discardPending": pending = null; Reply(true); break;
                case "save":
                    string? dest = arg.GetProperty("asNew").GetBoolean() || path == null
                        ? SelectSave("ZL プロジェクト|*.zlworld",Path.GetFileNameWithoutExtension(path ?? inputPath ?? "Seabrook")+".zlworld") : path;
                    if (dest == null) { Reply(null); break; }
                    string scene = arg.GetProperty("scene").GetRawText();
                    var savedReference=mwWorld?.Source??(path!=null?Files.WorldReference(path):null);
                    await Task.Run(() => Files.Save(dest,scene,source,savedReference)); path = dest; dirty = false; Reply(Path.GetFileNameWithoutExtension(dest)); break;
                case "native":
                    if (source == null || graph == null) throw new InvalidOperationException("先に NFS の道路データを開いてください。");
                    if (graph.ReadOnly) throw new InvalidOperationException("この道路網はマップ表示用です。");
                    var extension = Path.GetExtension(source.Name);
                    var target = SelectSave("NFS 道路データ|*"+extension, Path.GetFileNameWithoutExtension(source.Name)+".edited"+extension);
                    if (target == null) { Reply(null); break; }
                    string? stockLayout = mwWorld == null ? null :
                        Path.Combine(Path.GetDirectoryName(mwWorld.Source.Path)!, mwWorld.Source.LayoutName);
                    var ug2Routes = mwWorld?.Source.Ug2 == true ? Path.Combine(Path.GetDirectoryName(stockLayout)!,"ROUTESL4RA","RoutesFreeRoam.bin") : null;
                    if (string.Equals(Path.GetFullPath(target),inputPath,StringComparison.OrdinalIgnoreCase) ||
                        string.Equals(Path.GetFullPath(target),stockLayout,StringComparison.OrdinalIgnoreCase) ||
                        string.Equals(Path.GetFullPath(target),ug2Routes,StringComparison.OrdinalIgnoreCase))
                        throw new IOException("出力先に別のファイルを指定してください。");
                    await Task.Run(() => Files.Atomic(target,output => output.Write(arg.TryGetProperty("nodes",out _)?graph.ApplyAdvanced(source.Bytes,arg):graph.Apply(source.Bytes,arg)))); Reply(Path.GetFileName(target)); break;
                case "mesh":
                    var mesh = SelectOpen("Blender glTF Binary|*.glb");
                    if (mesh == null) Reply(null);
                    else Reply(new { name = Path.GetFileNameWithoutExtension(mesh), data = Convert.ToBase64String(Files.ReadFile(mesh,40*1024*1024)) });
                    break;
                case "frsPage":
                    if(source == null || !source.Name.EndsWith(".frsworld",StringComparison.OrdinalIgnoreCase))throw new InvalidDataException("FRS 原本がありません。");
                    Reply(await Task.Run(()=>Files.Frs(source.Bytes,arg.GetString())));break;
                case "glb":
                    var glb = SelectSave("Blender glTF Binary|*.glb", "World.glb");
                    if (glb == null) { Reply(null); break; }
                    var bytes = Convert.FromBase64String(arg.GetString() ?? "");
                    await Task.Run(() => Files.Atomic(glb, s => s.Write(bytes))); Reply(Path.GetFileName(glb)); break;
                case "saveCmProjection":
                    Reply(await Task.Run(() => SaveCmProjection(arg))); break;
                case "w2p":
                    Reply(await WritePage(arg)); break;
                default: throw new InvalidOperationException("不明な操作です。");
            }
        } catch (Exception ex) { Reply(null, ex.Message); }
        finally { busy = false; }
    }
    private static string SaveCmProjection(JsonElement arg)
    {
        const int maxBytes = 256 * 1024 * 1024;
        var data = arg.GetProperty("data").GetString() ?? "";
        if (data.Length > (maxBytes + 2L) / 3 * 4) throw new InvalidDataException("CMの投影ファイルがサイズ上限を超えています。");
        var bytes = Convert.FromBase64String(data);
        if (bytes.Length < 28 || bytes.Length > maxBytes || !bytes.AsSpan(0, 4).SequenceEqual("glTF"u8))
            throw new InvalidDataException("CMの投影ファイルに有効なGLBがありません。");
        var name = arg.GetProperty("name").GetString() ?? "";
        var invalid = Path.GetInvalidFileNameChars();
        name = new string(name.Take(70).Select(ch => invalid.Contains(ch) ? '_' : ch).ToArray()).Trim().Trim('.');
        if (name.Length == 0) name = "Projection";
        var id = Guid.NewGuid().ToString("N")[..8];
        var file = $"{DateTime.Now:yyyyMMdd-HHmmss-fff}-{id}-{name}.glb";
        var dir = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.MyDocuments), "Citystate Metropolis", "Projections");
        Directory.CreateDirectory(dir);
        Files.Atomic(Path.Combine(dir, file), stream => stream.Write(bytes));
        return file;
    }
    private async Task<string?> WritePage(JsonElement arg)
    {
        int section = arg.GetProperty("section").GetInt32();
        string foundation = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles),"Blender Foundation");
        string? blender = Directory.Exists(foundation) ? Directory.EnumerateFiles(foundation,"blender.exe",SearchOption.AllDirectories).OrderDescending().FirstOrDefault() : null;
        blender ??= SelectOpen("Blender |blender.exe");
        if (blender == null) return null;
        string? repacker = Environment.GetEnvironmentVariable("ZL_W2C_REPACKER");
        if (!File.Exists(repacker)) repacker = Path.Combine(AppContext.BaseDirectory,"loader","W2CMWv2Repack.exe");
        if (!File.Exists(repacker)) repacker = SelectOpen("W2C geometry repacker|W2CMWv2Repack.exe");
        if (repacker == null) return null;
        var worldIndex = SelectOpen("対象 W2C 世代の World フォルダー|L5RA.w2i");
        if (worldIndex == null) return null;
        string? output = SelectSave("W2C ジオメトリページ|*.w2p",$"section-{section}.w2p");
        if (output == null) return null;
        string glb = Path.Combine(Path.GetTempPath(),Guid.NewGuid()+".glb");
        try {
            await File.WriteAllBytesAsync(glb,Convert.FromBase64String(arg.GetProperty("data").GetString()!));
            var info = new System.Diagnostics.ProcessStartInfo(blender) { UseShellExecute=false, CreateNoWindow=true, RedirectStandardError=true, RedirectStandardOutput=true };
            foreach (var a in new[]{"--background","--factory-startup","--disable-autoexec","--python-exit-code","1","--python",
                Path.Combine(AppContext.BaseDirectory,"blender","export_section.py"),"--",glb,worldIndex,repacker,output,section.ToString(),arg.GetProperty("material").GetString()!})
                info.ArgumentList.Add(a);
            using var proc = System.Diagnostics.Process.Start(info)!;
            var stdout=proc.StandardOutput.ReadToEndAsync();var stderr=proc.StandardError.ReadToEndAsync();
            await proc.WaitForExitAsync();string log=(await stdout)+"\n"+(await stderr);
            if (proc.ExitCode!=0) throw new IOException(log.Trim()[Math.Max(0,log.Trim().Length-650)..]);
            return Path.GetFileName(output);
        } finally { File.Delete(glb); }
    }
    private static (SourceData? source, NativeGraph? graph, MwWorld? mw, string? path, string input, object payload) Prepare(string file, string operation, int? sceneryLayerVersion = null)
    {
        bool stockOnly = operation == "openMw";
        bool requireMw = stockOnly;
        if (Path.GetFileName(file).Equals("STREAML2RA.BUN", StringComparison.OrdinalIgnoreCase))
        {
            file = Path.Combine(Path.GetDirectoryName(file)!, "L2RA.BUN");
            requireMw = true;
        }
        if(Path.GetFileName(file).Equals("STREAML8R_MW2.BUN",StringComparison.OrdinalIgnoreCase))
        {
            file=Path.Combine(Path.GetDirectoryName(file)!,"L8R_MW2.BUN");
            operation="openUndercover";
        }
        if(Path.GetFileName(file).Equals("STREAML5RA.BUN",StringComparison.OrdinalIgnoreCase))
        {
            file=Path.Combine(Path.GetDirectoryName(file)!,"L5RA.BUN");
            operation="openCarbon";
        }
        var name = Path.GetFileName(file);
        var ext = Path.GetExtension(file).ToLowerInvariant();
        SourceData? src;
        MwSource? worldSource = null;
        string? scene = null;
        if (ext == ".w2p")return (null,null,null,null,file,new { name,page=Convert.ToBase64String(Files.ReadFile(file,64*1024*1024)) });
        if (ext == ".zlworld"){
            (scene,src,worldSource) = Files.Open(file);
            if(worldSource!=null&&!File.Exists(worldSource.Path)){
                var id=ReferenceGame(worldSource);
                var layout=new GameLibrary().Locate(GameLibrary.Get(id));
                if(layout==null){
                    var detached=src!=null&&!worldSource.World&&!worldSource.Hpr&&!worldSource.Mw2012?NativeGraph.Read(src.Bytes,src.Name):null;
                    return (src,detached,null,file,file,new {name,scene,native=detached?.View,rockport=(object?)null});
                }
                var operationFromReference = worldSource.WorldPortGeneration != null ? "openWorldPort" :
                    worldSource.W2cGeneration != null ? "openW2c" : GameLibrary.Get(id).Operation;
                var local=Prepare(layout,operationFromReference,worldSource.SceneryLayerVersion);
                if(worldSource.W2cGeneration!=null && worldSource.W2cGeneration!=local.mw?.Source.W2cGeneration)
                    throw new InvalidDataException("W2C の世代がプロジェクトと一致しません。");
                if(worldSource.WorldPortGeneration!=null && worldSource.WorldPortGeneration!=local.mw?.Source.WorldPortGeneration)
                    throw new InvalidDataException("World ポートの世代がプロジェクトと一致しません。");
                return (local.source,local.graph,local.mw,file,layout,new {name,scene,native=local.mw?.CriterionRouteView??local.graph?.View,rockport=local.mw?.Catalog});
            }
        }
        else if (operation is "openHpr" or "openMw2012" || name.Equals("PVS.BNDL",StringComparison.OrdinalIgnoreCase))
        {
            bool fairhaven=operation=="openMw2012" || operation!="openHpr" && CriterionWorld.IsLayout(file,true);
            if (!CriterionWorld.IsLayout(file,fairhaven)) throw new InvalidDataException("SEACREST または HAWAII の PVS.BNDL を指定してください。");
            worldSource=new MwSource(file,new FileInfo(file).Length,Hpr:!fairhaven,Mw2012:fairhaven);
            src=null;
        }
        else if(operation=="openUg2"||name.Equals("L4RA.BUN",StringComparison.OrdinalIgnoreCase)||name.Equals("STREAML4RA.BUN",StringComparison.OrdinalIgnoreCase))
        {
            var tracks=Path.GetDirectoryName(file)!;
            var stream=new FileInfo(Path.Combine(tracks,"STREAML4RA.BUN"));
            if(!stream.Exists||!File.Exists(Path.Combine(tracks,"L4RA.BUN")))throw new FileNotFoundException("Bayview の L4RA.BUN と STREAML4RA.BUN が必要です。");
            worldSource=new MwSource(stream.FullName,stream.Length,Ug2:true);
            var routes=Path.Combine(tracks,"ROUTESL4RA","RoutesFreeRoam.bin");
            src=File.Exists(routes)?new SourceData(Path.GetFileName(routes),Files.ReadFile(routes,32<<20)):null;
        }
        else src = new(name, Files.ReadFile(file, ext == ".frsworld" ? Files.MaxSource : 32*1024*1024));
        if (worldSource is { Hpr:true } or { Mw2012:true })
        {
            if (!Path.IsPathFullyQualified(worldSource.Path)) throw new InvalidDataException("ワールドの参照パスが無効です。");
            var criterion=new CriterionWorld(worldSource);
            var criterionWorld = new WorldModules(Path.Combine(AppContext.BaseDirectory,"module")).OpenNative(null,worldSource,criterion);
            return (null,criterion.Routes,criterionWorld,scene != null ? file : null,worldSource.Path,
                new { name,scene,native=criterion.RouteView,rockport=criterionWorld.Catalog });
        }
        string? gameRoot = Path.GetDirectoryName(Path.GetDirectoryName(worldSource?.Path ?? file));
        if (operation == "openWorldPort" || worldSource?.WorldPortGeneration != null ||
            scene == null && !stockOnly && name.Equals("L2RA.BUN",StringComparison.OrdinalIgnoreCase) &&
                gameRoot != null && InstalledWorld.HasWorldPort(gameRoot))
        {
            string root = gameRoot ?? throw new InvalidDataException("World ポートのゲームフォルダを特定できません。");
            var installed = InstalledWorld.OpenWorldPort(root, worldSource?.WorldPortGeneration);
            string master = Path.Combine(root, "TRACKS", "L2RA.BUN");
            string stream = Path.Combine(root, "TRACKS", "STREAML2RA.BUN");
            src = new("L2RA.BUN", installed.ReadWorldPortRoads());
            var native = NativeGraph.Read(src.Bytes, src.Name);
            var reference = new MwSource(stream, new FileInfo(stream).Length, WorldPortGeneration: installed.Build);
            var port = new WorldModules(Path.Combine(AppContext.BaseDirectory,"module")).OpenNative(null,reference,installed);
            return (src, native, port, scene != null ? file : null, master,
                new { name, scene, native = native.View, rockport = port.Catalog });
        }
        if (operation == "openW2c" || worldSource?.W2cGeneration != null ||
            scene == null && !stockOnly && name.Equals("L2RA.BUN",StringComparison.OrdinalIgnoreCase) &&
                gameRoot != null && InstalledWorld.Detected(gameRoot))
        {
            string root = gameRoot ?? throw new InvalidDataException("W2C のゲームフォルダを特定できません。");
            var installed = new InstalledWorld(root,worldSource?.W2cGeneration,worldSource?.ZlGeneration);
            string master = Path.Combine(root,"TRACKS","L2RA.BUN");
            string stream = Path.Combine(root,"TRACKS","STREAML2RA.BUN");
            src ??= new("L2RA.BUN",Files.ReadFile(master,32<<20));
            if (!src.Name.Equals("L2RA.BUN",StringComparison.OrdinalIgnoreCase))
                throw new InvalidDataException("W2C プロジェクトの CARP 参照が無効です。");
            var native = NativeGraph.Read(src.Bytes,src.Name);
            var reference = new MwSource(stream,new FileInfo(stream).Length,
                W2cGeneration:installed.Build,ZlGeneration:installed.OverlayBuild);
            var w2c = new WorldModules(Path.Combine(AppContext.BaseDirectory,"module")).OpenNative(null,reference,installed);
            return (src,native,w2c,scene != null ? file : null,master,new { name,scene,native=native.View,rockport=w2c.Catalog });
        }
        if (scene == null && name.Equals("L5RA.BUN", StringComparison.OrdinalIgnoreCase))
        {
            string folder = Path.GetDirectoryName(file)!;
            if (WorldTracks.IsWorld(file) || WorldTracks.ModNetBase(file)!=null)
                worldSource = new MwSource(file, new FileInfo(file).Length, World: true,
                    United: operation=="openWorldUnited" || WorldTracks.ModNetBase(file)!=null);
            else
            {
                var stream = new FileInfo(Path.Combine(folder,"STREAML5RA.BUN"));
                if (stream.Exists) worldSource = new MwSource(stream.FullName,stream.Length,Carbon:true);
            }
        }
        if (operation == "openCarbon" && worldSource?.Carbon != true)
            throw new FileNotFoundException("Carbon の Palmont には同じ TRACKS フォルダーの L5RA.BUN と STREAML5RA.BUN が必要です。");
        if (operation is "openWorld" or "openWorldUnited" && worldSource?.World != true)
            throw new FileNotFoundException("NFS World の Tracks または TracksHigh にある L5RA.BUN を選んでください。");
        NativeGraph? result = null; object? frs = null;
        if (src != null) {
            if (src.Name.EndsWith(".frsworld",StringComparison.OrdinalIgnoreCase)) { if (scene == null) frs = Files.Frs(src.Bytes); }
            else if (worldSource?.World != true) result = NativeGraph.Read(src.Bytes,src.Name);
            else
            {
                bool united=worldSource.United || WorldTracks.ModNetBase(worldSource.Path)!=null;
                try { result = NativeGraph.ReadWorldMap(src.Bytes,united); }
                catch (InvalidDataException)
                {
                    if (WorldTracks.ModNetBase(worldSource.Path) is { } original)
                        try { result = NativeGraph.ReadWorldMap(Files.ReadFile(original,32<<20),united); }
                        catch (InvalidDataException) { }
                }
            }
        }
        if (scene == null && name.Equals("L2RA.BUN", StringComparison.OrdinalIgnoreCase))
        {
            var stream = new FileInfo(Path.Combine(Path.GetDirectoryName(file)!, "STREAML2RA.BUN"));
            if (stream.Exists) worldSource = new MwSource(stream.FullName, stream.Length,
                SceneryLayerVersion:sceneryLayerVersion??2);
        }
        if (scene==null&&name.Equals("L8R_MW2.BUN",StringComparison.OrdinalIgnoreCase))
        {
            var stream=new FileInfo(Path.Combine(Path.GetDirectoryName(file)!,"STREAML8R_MW2.BUN"));
            if(stream.Exists)worldSource=new MwSource(stream.FullName,stream.Length,Undercover:true);
            else if(operation=="openUndercover")throw new FileNotFoundException("Tri-City Bay の STREAML8R_MW2.BUN が見つかりません。");
        }
        if (requireMw && worldSource == null)
            throw new FileNotFoundException("同じTRACKSフォルダーにL2RA.BUNとSTREAML2RA.BUNが必要です。");
        MwWorld? world = null;
        if (worldSource != null)
        {
            if ((!worldSource.Ug2&&(src == null || !src.Name.Equals(worldSource.LayoutName, StringComparison.OrdinalIgnoreCase))) ||
                (worldSource.Ug2&&(worldSource.World||src!=null&&result?.IsRoutes!=true)) ||
                !Path.IsPathFullyQualified(worldSource.Path) ||
                !Path.GetFileName(worldSource.Path).Equals(worldSource.StreamName, StringComparison.OrdinalIgnoreCase))
                throw new InvalidDataException("保存されたMWストリームの参照が無効です。");
            if (!File.Exists(worldSource.Path))
                throw new FileNotFoundException("保存時のワールド参照が見つかりません。参照先 " + worldSource.Path);
            var layout=worldSource.Ug2?Files.ReadFile(Path.Combine(Path.GetDirectoryName(worldSource.Path)!,"L4RA.BUN"),32<<20):src!.Bytes;
            world = new WorldModules(Path.Combine(AppContext.BaseDirectory,"module")).OpenNative(layout,worldSource);
        }
        return (src,result,world,scene != null ? file : null,file,
            new { name, scene, native = result?.View, frs, rockport = world?.Catalog });
    }
}
