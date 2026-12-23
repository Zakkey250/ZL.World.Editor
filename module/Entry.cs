using System.Text.Json;
using System.Security.Cryptography;
using ZL;

namespace ZL.Modules;
public static class Entry
{
    internal static MwWorld Open(byte[] layout,MwSource source)=>new(layout,source);
    internal static MwWorld OpenInstalled(MwSource source,InstalledWorld installed)=>new(source,installed);
    internal static MwWorld OpenCriterion(MwSource source,CriterionWorld criterion)=>new(source,criterion);
    public static async Task<string> Export(string id,string text,string destination,CancellationToken cancel)
    {
        using var doc=JsonDocument.Parse(text);var root=doc.RootElement;
        var request=root.GetProperty("request").Deserialize<GameExportRequest>(new JsonSerializerOptions{PropertyNameCaseInsensitive=true})!;
        if (id == HprToMwExport.ModuleId)
        {
            if (request.Mode != "hpr-w2c-addon")
                throw new InvalidDataException("W2CtoMW の HPR 追加地区書き出しを選択してください。");
            var work = Directory.CreateTempSubdirectory("zl-hpr-addon-zip-");
            try
            {
                var addonReport = await HprToMwExport.Convert(root.GetProperty("extracted").GetString()!,
                    root.GetProperty("targetBase").GetString()!, work.FullName, cancel,
                    project: root.GetProperty("projectFile").GetString()!);
                Files.Atomic(destination, stream =>
                {
                    using var zip = new System.IO.Compression.ZipArchive(stream, System.IO.Compression.ZipArchiveMode.Create, true);
                    foreach (string file in Directory.EnumerateFiles(work.FullName, "*", SearchOption.AllDirectories))
                    {
                        cancel.ThrowIfCancellationRequested();
                        string relative = Path.GetRelativePath(work.FullName, file).Replace(Path.DirectorySeparatorChar, '/');
                        using var entry = zip.CreateEntry(relative, System.IO.Compression.CompressionLevel.NoCompression).Open();
                        using var input = File.OpenRead(file);
                        input.CopyTo(entry);
                    }
                });
                return addonReport.GetRawText();
            }
            finally { work.Delete(true); }
        }
        var library=new GameLibrary{SessionFiles=root.GetProperty("games").Deserialize<Dictionary<string,string>>()};
        cancel.ThrowIfCancellationRequested();
        if(id==WorldToMwExport.ModuleId)
        {
            string variant=WorldToMwExport.RequestVariant(root);
            if(variant=="w2c")throw new InvalidDataException("W2C は既存の RC7 変換経路を使用してください。");
            var source=library.Locate(GameLibrary.Get(variant))??throw new InvalidDataException("選択した NFS World の原本を登録してください。");
            return WorldToMwExport.Write(destination,root.GetProperty("targetBase").GetString()!,source,request,cancel,variant).GetRawText();
        }
        string target=id=="native-export-ug2-to-mw"?"mw":id[14..];
        var report=await (GameExport.Find(target)??throw new InvalidDataException("Unsupported target")).Write(destination,
            root.GetProperty("targetBase").GetString()!,request,new WorldAssemblies(library),null);
        return report.GetRawText();
    }
    public static async Task Run(string id,string[] args,CancellationToken cancel)
    {
        string Required(string key){int at=Array.IndexOf(args,key);return at>=0&&at+1<args.Length?args[at+1]:throw new InvalidDataException("Missing "+key);}
        if(id==WorldToMwExport.ModuleId)
        {
            var report=await Export(id,await File.ReadAllTextAsync(Required("--export-request"),cancel),Required("--output-file"),cancel);
            await File.WriteAllTextAsync(Required("--report"),report,cancel);
            return;
        }
        if(id.StartsWith("native-export-",StringComparison.Ordinal))
        {
            using var doc=JsonDocument.Parse(await File.ReadAllBytesAsync(Required("--export-request"),cancel));
            var root=doc.RootElement;string target=id=="native-export-ug2-to-mw"?"mw":id[14..];
            var request=root.GetProperty("request").Deserialize<GameExportRequest>(new JsonSerializerOptions{PropertyNameCaseInsensitive=true})!;
            var library=new GameLibrary{SessionFiles=root.GetProperty("games").Deserialize<Dictionary<string,string>>()};
            cancel.ThrowIfCancellationRequested();
            var report=await (GameExport.Find(target)??throw new InvalidDataException("Unsupported target")).Write(
                Required("--output-file"),root.GetProperty("targetBase").GetString()!,request,new WorldAssemblies(library),null);
            await File.WriteAllTextAsync(Required("--report"),report.GetRawText(),cancel);
            return;
        }
        if(id==HprToMwExport.ModuleId)
        {
            float[]? position=null;
            int positionAt=Array.IndexOf(args,"--position");
            if(positionAt>=0&&positionAt+1<args.Length)
            {
                string[] parts=args[positionAt+1].Split(',',StringSplitOptions.TrimEntries);
                if(parts.Length!=3||!parts.All(part=>float.TryParse(part,System.Globalization.NumberStyles.Float,System.Globalization.CultureInfo.InvariantCulture,out _)))
                    throw new InvalidDataException("--position は x,y,z で指定してください。");
                position=parts.Select(part=>float.Parse(part,System.Globalization.CultureInfo.InvariantCulture)).ToArray();
            }
            int cellSize=0;
            int cellAt=Array.IndexOf(args,"--cell-size");
            if(cellAt>=0&&cellAt+1<args.Length&&(!int.TryParse(args[cellAt+1],out cellSize)||cellSize is < 64 or > 8192))
                throw new InvalidDataException("--cell-size は 64〜8192 の整数（メートル）で指定してください。");
            var appendAt=Array.IndexOf(args,"--append");
            string? append = appendAt >= 0 ? Required("--append") : null;
            string? project = Array.IndexOf(args,"--project") >= 0 ? Required("--project") : null;
            var report=await HprToMwExport.Convert(Required("--input"),Required("--target"),Required("--output"),cancel,
                position,cellSize,Array.IndexOf(args,"--no-collision")>=0,append,project);
            int reportAt=Array.IndexOf(args,"--report");
            if(reportAt>=0&&reportAt+1<args.Length)await File.WriteAllTextAsync(args[reportAt+1],report.GetRawText(),cancel);
            else Console.WriteLine(report.GetRawText());
            return;
        }
        if(!id.StartsWith("native-unpack-",StringComparison.Ordinal))throw new InvalidDataException("Unknown native module");
        string game=id[14..],source=Required("--source"),output=Required("--output");
        var resolved=GameFolder.Resolve(source);var expected=GameLibrary.Get(game);
        if(!expected.Matches(resolved.file))throw new InvalidDataException("The source does not match this extractor");
        string layout=resolved.file,folder=Path.GetDirectoryName(layout)!;
        bool world=game is "world" or "world-united",criterion=game is "hpr" or "mw2012";
        string stream=world||criterion?layout:Path.Combine(folder,"STREAM"+Path.GetFileName(layout));
        var reference=new MwSource(stream,new FileInfo(stream).Length,World:world,Ug2:game=="ug2",Carbon:game=="carbon",
            Undercover:game=="undercover",United:game=="world-united",Hpr:game=="hpr",Mw2012:game=="mw2012",SceneryLayerVersion:2);
        var mesh=criterion?new MwWorld(reference,new CriterionWorld(reference)):new MwWorld(Files.ReadFile(layout,128<<20),reference);
        var catalog=JsonSerializer.SerializeToElement(mesh.Catalog);
        Directory.CreateDirectory(output);Directory.CreateDirectory(Path.Combine(output,"pages"));
        var missing=new List<string>();var hashes=new Dictionary<string,string>();
        var files=world?WorldTracks.SectionFiles(layout).Prepend(layout):new[]{layout,stream}.Distinct();
        foreach(string file in files){cancel.ThrowIfCancellationRequested();using var input=File.OpenRead(file);hashes[Path.GetFileName(file)]=Convert.ToHexString(await SHA256.HashDataAsync(input,cancel));}
        var pages=new List<object>();int contactFaces=0;
        // Self-reported fidelity so each extraction run can be measured.
        var layerInstances=new Dictionary<string,int>(StringComparer.Ordinal);
        int instances=0, namedInstances=0, positionedInstances=0, texturesWritten=0;
        float roadSeatDistance=float.MaxValue; float[]? roadSeat=null;
        // Optional section filter keeps verification runs small; the full world is
        // 216 Seacrest units and far above the MW page budget.
        var only=new HashSet<int>();
        int sectionsAt=Array.IndexOf(args,"--sections");
        if(sectionsAt>=0&&sectionsAt+1<args.Length)
            foreach(string part in args[sectionsAt+1].Split(',',StringSplitOptions.RemoveEmptyEntries|StringSplitOptions.TrimEntries))
            {
                if(!int.TryParse(part,out int value))throw new InvalidDataException("--sections には区画 ID をカンマ区切りで指定してください。");
                only.Add(value);
            }
        foreach(var section in catalog.GetProperty("sections").EnumerateArray())
        {
            cancel.ThrowIfCancellationRequested();int key=section.GetProperty("id").GetInt32();
            if(only.Count!=0&&!only.Contains(key))continue;
            if(new DriveInfo(Path.GetPathRoot(output)!).AvailableFreeSpace<50L*1024*1024*1024)throw new IOException("Extraction requires 50 GiB free space remaining");
            using var data=mesh.GetSection(key);if(data==null){missing.Add("page:"+key);continue;}
            string relative="pages/"+key+".mesh";
            using(var result=File.Create(Path.Combine(output,relative)))await data.CopyToAsync(result,cancel);
            var runs=key<0?Array.Empty<MwWorld.SceneryLayerRun>():mesh.AuditSceneryLayers(key);
            await File.WriteAllTextAsync(Path.Combine(output,"pages",key+".models.json"),JsonSerializer.Serialize(runs),cancel);
            // Backdrop and sky shells surround the playable area; drawing them at
            // this scale buries the camera inside a wall, so their batches are
            // excluded from the MW page mesh.
            var skip = runs.Where(r => r.Layer == "Backdrop" || r.Layer == "Sky")
                .Select(r => r.Batch).Distinct().OrderBy(b => b).ToArray();
            if (skip.Length != 0)
                await File.WriteAllTextAsync(Path.Combine(output, "pages", key + ".skip.json"), JsonSerializer.Serialize(skip), cancel);
            roadSeatDistance=float.MaxValue; roadSeat=null;
            foreach(var run in runs)
            {
                instances++;
                if(run.Name.Contains("/",StringComparison.Ordinal)||(!run.Name.StartsWith("HPR_MODEL",StringComparison.Ordinal)&&!run.Name.StartsWith("MW2012_MODEL",StringComparison.Ordinal)))namedInstances++;
                if(run.Bounds.Length!=0)positionedInstances++;
                layerInstances[run.Layer]=layerInstances.GetValueOrDefault(run.Layer)+1;
                // A road segment is the best warp target: it is drivable and normally
                // has an open view. Keep it in HPR axes so the converter can place it.
                if(run.Layer=="Roads"&&run.Bounds.Length==6){
                    float cx0=(run.Bounds[0]+run.Bounds[3])*.5f, cz0=(run.Bounds[1]+run.Bounds[4])*.5f;
                    float dx0=cx0-section.GetProperty("x").GetSingle(), dz0=cz0-section.GetProperty("z").GetSingle();
                    float d0=dx0*dx0+dz0*dz0;
                    if(d0<roadSeatDistance){roadSeatDistance=d0;roadSeat=new[]{cx0,-(run.Bounds[2]+run.Bounds[5])*.5f,cz0};}
                }
            }
            await File.WriteAllTextAsync(Path.Combine(output,"pages",key+".models.json"),JsonSerializer.Serialize(key<0?Array.Empty<MwWorld.SceneryLayerRun>():mesh.AuditSceneryLayers(key)),cancel);
            if(roadSeat!=null)
                await File.WriteAllTextAsync(Path.Combine(output,"pages",key+".seat.json"),JsonSerializer.Serialize(roadSeat),cancel);
            // Criterion sources carry original contact triangles per section bundle.
            // The converter turns these into the MW collision bank instead of the
            // mesh-derived stand-in.
            if(criterion)
            {
                var faces=mesh.SectionContacts(key).SelectMany(page=>page).ToArray();contactFaces+=faces.Length;
                pages.Add(new{id=key,file=relative,contacts=faces.Length});
                if(faces.Length!=0)
                {
                    using var contacts=File.Create(Path.Combine(output,"pages",key+".contacts.bin"));
                    using var writer=new BinaryWriter(contacts,System.Text.Encoding.UTF8,leaveOpen:false);
                    writer.Write(faces.Length);
                    foreach(var face in faces)
                    {
                        writer.Write(face.A.X);writer.Write(face.A.Y);writer.Write(face.A.Z);
                        writer.Write(face.B.X);writer.Write(face.B.Y);writer.Write(face.B.Z);
                        writer.Write(face.C.X);writer.Write(face.C.Y);writer.Write(face.C.Z);
                        writer.Write(face.Wall?1u:0u);writer.Write(face.Surface);
                    }
                }
            }
            else pages.Add(new{id=key,file=relative});
        }
        Directory.CreateDirectory(Path.Combine(output,"textures"));
        // A filtered run writes only the textures its pages reference; the full run
        // keeps every texture the extractor could resolve.
        HashSet<uint>? referenced=null;
        if(only.Count!=0)
        {
            referenced=[];
            foreach(string page in Directory.EnumerateFiles(Path.Combine(output,"pages"),"*.mesh"))
                foreach(uint texture in PageTextures(page))referenced.Add(texture);
        }
        foreach(uint texture in mesh.TextureIds)
        {
            cancel.ThrowIfCancellationRequested();
            if(referenced!=null&&!referenced.Contains(texture))continue;
            if(new DriveInfo(Path.GetPathRoot(output)!).AvailableFreeSpace<50L*1024*1024*1024)throw new IOException("Extraction requires 50 GiB free space remaining");
            using var data=mesh.GetTexture(texture);if(data==null){missing.Add("texture:"+texture);continue;}
            using var result=File.Create(Path.Combine(output,"textures",texture+".texture"));await data.CopyToAsync(result,cancel);texturesWritten++;
        }
        // Criterion sources export contact triangles above; native motion and the
        // remaining physics import stay separate steps.
        if(contactFaces==0)missing.Add("native-physics-conversion");
        await File.WriteAllTextAsync(Path.Combine(output,"catalog.json"),catalog.GetRawText(),cancel);
        await File.WriteAllTextAsync(Path.Combine(output,"source.json"),JsonSerializer.Serialize(reference),cancel);
        // Sections that were requested but carry no page are recorded so the district
        // coverage can be measured instead of silently shrinking.
        var pageIds=new HashSet<int>();
        foreach(var item in pages) pageIds.Add((int)item.GetType().GetProperty("id")!.GetValue(item)!);
        var missingSections=only.Where(id=>!pageIds.Contains(id)).OrderBy(id=>id).ToArray();
        await File.WriteAllTextAsync(Path.Combine(output,"world.json"),JsonSerializer.Serialize(new{schema=1,sourceGame=game,format="zl-world-mesh@1",
            extractorVersion="36",coordinateSystem="x-y-up-minus-game-y",units="metres",sourceHashes=hashes,missing,pages,contactFaces,missingSections,
            stats=new{instances,namedInstances,positionedInstances,texturesWritten,layers=layerInstances},
            classificationRules=ModelClassificationDatabase.Read(),motion=mesh.Motion}),cancel);
    }

    // Page mesh batches carry their material hash after the layer flags. The optional
    // surface-map header adds 36 bytes and two extra floats per vertex.
    private static IEnumerable<uint> PageTextures(string file)
    {
        using var stream=File.OpenRead(file);using var reader=new BinaryReader(stream);
        int count=reader.ReadInt32();
        for(int i=0;i<count;i++)
        {
            uint flags=reader.ReadUInt32(),texture=reader.ReadUInt32();
            int vertices=reader.ReadInt32(),indices=reader.ReadInt32();
            bool maps=(flags&0x80000000u)!=0;
            if(maps)stream.Seek(36,SeekOrigin.Current);
            stream.Seek(vertices*(20L+(maps?8:0))+indices*4L,SeekOrigin.Current);
            if(texture!=0)yield return texture;
        }
    }
}
