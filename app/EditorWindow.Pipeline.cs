using System.Text.Json;
using System.Text.Json.Nodes;
using System.Drawing.Imaging;
namespace ZL;
internal sealed partial class EditorWindow
{
    private object ListGameCards()
    {
        var list=JsonSerializer.SerializeToNode(games.List())!.AsArray();
        foreach(var game in list)
        {
            string? file=game!["path"]?.GetValue<string>();if(file==null)continue;
            var root=Directory.GetParent(Path.GetDirectoryName(file)!)?.FullName;
            if(root==null)continue;
            var executable=new[]{"speed.exe","NFSC.exe","nfsw.exe","nfs.exe","NFSUndercover.exe","NFS11Remastered.exe","NFS13.exe"}
                .Select(name=>Path.Combine(root,name)).FirstOrDefault(File.Exists);
            if(executable==null)continue;
            try {using var icon=Icon.ExtractAssociatedIcon(executable);using var bitmap=icon?.ToBitmap();using var image=new MemoryStream();
                if(bitmap!=null){bitmap.Save(image,ImageFormat.Png);game["icon"]="data:image/png;base64,"+Convert.ToBase64String(image.ToArray());}}
            catch(Exception ex) when(ex is ArgumentException or IOException or System.ComponentModel.Win32Exception) { }
        }
        return list;
    }
    private object StartWorldChoices(string target)
    {
        var entries=new List<object>{new{id="native",name=GameLibrary.Get(target).Name,game=target,file=games.Locate(GameLibrary.Get(target)),variant="native"}};
        if(target is "mw" or "carbon")
        {
            foreach(string id in new[]{"world","world-united"})
                if(games.Locate(GameLibrary.Get(id)) is { } file)entries.Add(new{id,name=GameLibrary.Get(id).Name,game=id,file,variant="native"});
            if(games.Locate(GameLibrary.Get("mw")) is { } installed)
            {
                string root=Directory.GetParent(Path.GetDirectoryName(installed)!)!.FullName;
                if(InstalledWorld.HasWorldPort(root))entries.Add(new{id="world-port",name="World → MW",game="mw",file=installed,variant="world-port"});
                else if(Directory.Exists(Path.Combine(root,"W2CMWPublic")))entries.Add(new{id="w2c",name="W2CtoMW",game="mw",file=installed,variant="w2c"});
            }
        }
        return entries;
    }
    private float[] AlignToBase(MwWorld from,string sourceFile)
    {
        var target=(pending?.mw??mwWorld)??throw new InvalidDataException("基準ワールドがありません。");
        if(from.Installed==null)return from.OffsetTo(target);
        // Installed MW ports are already in the Rockport basis. For Carbon, measure
        // both original offsets from shared placements rather than moving the base.
        if(!target.Source.Carbon&&!target.Source.World&&target.Source.Ug2==false)return [0,0,0];
        string original=games.Locate(GameLibrary.Get("world"))??games.Locate(GameLibrary.Get("world-united"))
            ??throw new InvalidDataException("座標合わせに NFS World の原本を登録してください。");
        var raw=Prepare(original,"openWorld").mw??throw new InvalidDataException("原本ワールドがありません。");
        var rockport=Prepare(sourceFile,"openMw").mw??throw new InvalidDataException("Rockport の基準がありません。");
        var destination=raw.OffsetTo(target);var baseline=raw.OffsetTo(rockport);
        return [destination[0]-baseline[0],destination[1]-baseline[1],destination[2]-baseline[2]];
    }
    private async Task<object> ExportPlans(string sourceGame,string? sourceVariant,bool omitSanJuan=false)
    {
        if(sourceGame==WorldToMwExport.United)sourceVariant=WorldToMwExport.United;
        var cards=JsonSerializer.SerializeToNode(ListGameCards())!.AsArray();
        foreach(var card in cards)
        {
            string target=card!["id"]!.GetValue<string>();var module=worldModules.Select("converter",sourceGame,target,true);
            string? layout=games.Locate(GameLibrary.Get(target));
            string? reason=layout==null?"設定でゲームを登録してください。":module==null?"対応する変換モジュールがありません。":null;
            bool preparedWorld = module?.Id == WorldToMwExport.ModuleId && sourceGame is ("world" or WorldToMwExport.United) && sourceVariant != "w2c";
            bool needsWorldReceipt = reason == null && preparedWorld &&
                !WorldToMwExport.HasGeneration(layout!, sourceGame, omitSanJuan);
            if(reason==null&&module!.Id.StartsWith("native-export-",StringComparison.Ordinal))
            {
                var tools=Path.Combine(AppContext.BaseDirectory,"loader");
                string[] required=target=="mw"?["ZL.World.Loader.asi","W2CMWv2Repack.exe","bundle.py","compile_assembly.py","editor_mesh.py","stock_rockport.py","bayview_environment.py","prop_attributes.py","mw_attribute_hash.py"]:
                    ["FRSWorldLoader.asi","ZlUg2Export.exe","ug2_scene.py"];
                if(!File.Exists(Path.Combine(tools,"python","python.exe"))||required.Any(file=>!File.Exists(Path.Combine(tools,file))))reason="書き出し用のローダーまたは Python がありません。";
            }
            if(reason==null&&module!=null&&!preparedWorld&&WorldModules.Requirements(module).Any(r=>r.Required))
            {
                // Copying a prepared World generation validates its receipt at export. Extra references are supplied to its compiler.
                try {await WorldModules.ValidateAutomaticReferences(module,games,sourceVariant);}
                catch(Exception ex) when(ex is IOException or InvalidDataException){reason=ex.Message;}
            }
            bool w2c=target=="mw"&&layout!=null&&File.Exists(Path.Combine(Directory.GetParent(Path.GetDirectoryName(layout)!)!.FullName,"W2CMWPublic","installation.json"));
            if (module?.Id == HprToMwExport.ModuleId)
            {
                bool installed = mwWorld?.Installed is {WorldPort:false} || w2c;
                if (installed) reason = null;
                else reason = "Seacrest の配置を含む W2CtoMW プロジェクトを開いてください。";
            }
            card["needsWorldReceipt"]=needsWorldReceipt;
            card["ready"]=reason==null;card["reason"]=reason;card["module"]=module?.Id;
            card["mode"]=module?.Id==WorldToMwExport.ModuleId?"world-to-mw":target=="mw"?(mwWorld?.Installed is {WorldPort:false}||w2c?"w2c-addon":"mw-stock-package"):"package";
        }
        return cards;
    }

    private async Task<JsonElement> ExportHprProject(string targetBase, string extracted, JsonElement scene, string destination,
        GameExportRequest request, CancellationToken cancellation)
    {
        var converter = worldModules.Select("converter", "hpr", "mw", project: true);
        if (converter?.Id != HprToMwExport.ModuleId)
            throw new InvalidDataException("HPR → MW の変換モジュールがありません。");
        var work = Directory.CreateTempSubdirectory("zl-hpr-project-input-");
        try
        {
            string? project = path;
            if (project == null || !JsonNode.DeepEquals(JsonNode.Parse(Files.Open(project).scene), JsonNode.Parse(scene.GetRawText())))
            {
                var reference = mwWorld?.Source ?? (project == null ? null : Files.WorldReference(project));
                project = Path.Combine(work.FullName, "placement.zlworld");
                Files.Save(project, scene.GetRawText(), source, reference);
            }
            string payload = JsonSerializer.Serialize(new { targetBase, request, projectFile = project, extracted });
            return await worldModules.ExportProject(converter, payload, destination, cancellation);
        }
        finally { work.Delete(true); }
    }
    private async Task<JsonElement> ExportThroughModule(string target,string targetBase,GameExportRequest request,string destination,JsonElement? project)
    {
        var effective=mwWorld;
        if(request.PlacedWorlds is [var placed]&&worldAssemblies.TryGetValue(placed.File,out var linked))effective=linked.world;
        string sourceGame=effective==null?"user":effective.Source.United?"world-united":ModelClassificationDatabase.Family(effective.Source);
        string? variant=effective==null?null:effective.Source.W2cGeneration!=null?"w2c":effective.Source.United?WorldToMwExport.United:ModelClassificationDatabase.Family(effective.Source);
        var worldInputs=(request.PlacedWorlds??[]).Select(world=>world.Game).Distinct(StringComparer.Ordinal).ToArray();
        foreach(string input in worldInputs)
            if(worldModules.Select("converter",input,target,true)==null)
                throw new InvalidDataException($"{input} → {target} 専用の変換モジュールがありません。");
        if(worldInputs.Length>1)
            throw new InvalidDataException("入力元ごとの変換器出力を統合する処理は未対応です。複数ワールドを一つの汎用変換器へ渡すことはできません。");
        if(worldInputs.Length==1)sourceGame=worldInputs[0];
        var module=worldModules.Select("converter",sourceGame,target,true)??throw new InvalidDataException("対応する変換モジュールがありません。");
        if(module.Id==WorldToMwExport.ModuleId && sourceGame==WorldToMwExport.United)
        {
            // The prepared generation carries its own reference proof. Preserve the selected overlay,
            // even when the game library contains other originals or a different ModNet installation.
            var source=effective?.Source;
            if(source is not { World:true, United:true })
                throw new InvalidDataException("World United の原本をベースワールドとして開いてください。");
            if (request.PlacedWorlds is [var replacement] &&
                project is { } document &&
                document.TryGetProperty("projectSetup", out var setup) &&
                setup.TryGetProperty("replaceBaseVisual", out var replace) && replace.ValueKind == JsonValueKind.True &&
                setup.TryGetProperty("startWorld", out var start) &&
                start.GetProperty("game").GetString() == WorldToMwExport.United &&
                string.Equals(start.GetProperty("file").GetString(), replacement.File, StringComparison.OrdinalIgnoreCase) &&
                replacement is { Scale: 1, Rotation: 0, Pivot: [0, 0, 0] } &&
                replacement.ContactEdits is not { Length: > 0 } && replacement.MeshEdits is not { Length: > 0 })
            {
                var alignment = AlignToBase(effective!, replacement.File);
                if (replacement.Position.Length != alignment.Length ||
                    !replacement.Position.Zip(alignment, (a,b) => float.IsFinite(a) && MathF.Abs(a-b) <= .001f).All(value => value))
                    throw new InvalidDataException("基準座標に配置した World United を指定してください。");
                request = request with { PlacedWorlds = null };
            }
            if (request.FrsRoads != null)
                return WorldToMwExport.Write(destination,targetBase,source.Path,request,CancellationToken.None,WorldToMwExport.United);
            var selected=new Dictionary<string,string>{{WorldToMwExport.United,source.Path}};
            var payload=JsonSerializer.Serialize(new{targetGame=target,targetBase,project,request,
                sourceVariant=WorldToMwExport.United,games=selected});
            return await worldModules.ExportProject(module,payload,destination);
        }
        if (module.Id == WorldToMwExport.ModuleId && effective?.Source is { World: true, W2cGeneration: null })
        {
            var selected = new Dictionary<string,string> { ["world"] = effective.Source.Path };
            var payload = JsonSerializer.Serialize(new { targetGame = target, targetBase, project, request,
                sourceVariant = "world", games = selected });
            return await worldModules.ExportProject(module, payload, destination);
        }
        var references=await WorldModules.ValidateAutomaticReferences(module,games,variant);
        var library=JsonSerializer.SerializeToElement(games.List()).EnumerateArray().Where(g=>g.GetProperty("path").ValueKind==JsonValueKind.String)
            .ToDictionary(g=>g.GetProperty("id").GetString()!,g=>g.GetProperty("path").GetString()!);
        return await worldModules.ExportProject(module,JsonSerializer.Serialize(new{targetGame=target,targetBase,project,request,games=library,references}),destination);
    }
}
