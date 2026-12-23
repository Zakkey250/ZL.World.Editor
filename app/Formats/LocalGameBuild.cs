using System.IO.Compression;
using System.Text.Json;

namespace ZL;

// The staging directory is on the destination volume so publishing is a single rename.
internal sealed class LocalGameBuild : IDisposable
{
    public string Stage { get; }
    public string Output { get; }
    public string Target { get; }
    public Dictionary<string,string> Layouts { get; } = new();
    private readonly string work;

    private LocalGameBuild(string parent,string name,string target)
    {
        Target=target;
        if (string.IsNullOrWhiteSpace(name) || name != name.Trim().TrimEnd('.') ||
            name.IndexOfAny(Path.GetInvalidFileNameChars())>=0 || name is "." or "..")
            throw new InvalidDataException("新しいゲームフォルダーの名前を指定してください。");
        Output=Path.Combine(parent,name);
        if(Path.Exists(Output)) throw new IOException("同名の出力先が既に存在します。別の名前を指定してください。");
        work=Path.Combine(parent,".zl-build-"+Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(work);
        Stage=Path.Combine(work,"game");
    }

    public static LocalGameBuild Prepare(string parent,string name,string target,
        IReadOnlyDictionary<string,string> layouts,IReadOnlyDictionary<string,string> mods)
    {
        if(GameExport.Find(target)==null || !layouts.ContainsKey(target))throw new InvalidDataException("出力先ゲームのインストールを指定してください。");
        parent=Path.TrimEndingDirectorySeparator(Path.GetFullPath(parent));
        CheckAncestors(parent);
        foreach(var (id,file) in layouts){
            if(!Path.IsPathFullyQualified(file)||!File.Exists(file)||!GameLibrary.Get(id).Matches(file))
                throw new InvalidDataException("ゲームの参照元を確認してください。 "+id);
            var root=Root(file);
            if(Under(parent,root))throw new IOException("ゲームフォルダーの外に出力してください。");
        }
        foreach(var (id,mod) in mods){
            if(!layouts.ContainsKey(id)||!Directory.Exists(mod))throw new IOException("テクスチャMODのフォルダーを確認してください。");
            if(Under(parent,mod))throw new IOException("テクスチャMODフォルダーの外に出力してください。");
        }
        var build=new LocalGameBuild(parent,name,target);
        try{
            foreach(var (id,file) in layouts){
                var root=Root(file);
                if(id!=target && !mods.ContainsKey(id)){build.Layouts[id]=file;continue;}
                var dest=id==target?build.Stage:Path.Combine(build.work,"sources",id);
                CopyTree(root,dest,false);
                if(mods.TryGetValue(id,out var overlay))CopyTree(overlay,dest,true);
                var layout=Path.Combine(dest,Path.GetRelativePath(root,file));
                if(!GameLibrary.Get(id).Matches(layout))throw new InvalidDataException("コピーしたゲームのレイアウトが無効です。");
                build.Layouts[id]=layout;
            }
            return build;
        }catch{build.Dispose();throw;}
    }
    private static string Root(string layout)=>Path.GetDirectoryName(Path.GetDirectoryName(Path.GetFullPath(layout)))!;
    private static bool Under(string path,string parent){
        string rel=Path.GetRelativePath(parent,path);
        return !Path.IsPathRooted(rel)&&rel!=".."&&!rel.StartsWith(".."+Path.DirectorySeparatorChar,StringComparison.Ordinal);
    }
    private static void CheckAncestors(string path){
        for(var d=new DirectoryInfo(path);d!=null;d=d.Parent)
            if(!d.Exists||d.Attributes.HasFlag(FileAttributes.ReparsePoint))
                throw new IOException("実体のあるフォルダーを指定してください。 "+d.FullName);
    }
    private static void CopyTree(string source,string dest,bool textures){
        CheckAncestors(source);
        int copied=0;
        void Copy(string from,string to){
            Directory.CreateDirectory(to);
            foreach(var item in new DirectoryInfo(from).EnumerateFileSystemInfos()){
                if(item.Attributes.HasFlag(FileAttributes.ReparsePoint))throw new IOException("リンク先の内容をコピーできません。 "+item.FullName);
                var path=Path.Combine(to,item.Name);
                if(item is DirectoryInfo)Copy(item.FullName,path);
                else{
                    if(textures && Path.GetExtension(item.Name).ToLowerInvariant() is not (".dds" or ".bin" or ".bun" or ".tpk" or ".tga" or ".png"))continue;
                    File.Copy(item.FullName,path,textures);File.SetAttributes(path,FileAttributes.Normal);copied++;
                }
            }
        }
        Copy(source,dest);
        if(textures&&copied==0)throw new InvalidDataException("このフォルダーにゲームへ配置できるテクスチャファイルがありません。");
    }
    public async Task Finish(GameExportRequest request,WorldAssemblies assemblies)
    {
        var layout=Layouts[Target];
        bool w2c=Target=="mw"&&InstalledWorld.Detected(Stage);
        if(request.RemovedWorldFaces is {Length:>0} faces){
            if(Target!="mw"||w2c)throw new InvalidDataException("この面編集には純正 Rockport が必要です。");
            var stream=new FileInfo(Path.Combine(Stage,"TRACKS","STREAML2RA.BUN"));
            var world=new MwWorld(Files.ReadFile(layout,32<<20),new MwSource(stream.FullName,stream.Length,
                SceneryLayerVersion:request.SceneryLayerVersion));
            world.RemoveStockFaces(faces);
        }
        if(request.Carp is {} carp){
            var path=Target=="ug2"?Path.Combine(Stage,"TRACKS","ROUTESL4RA","RoutesFreeRoam.bin"):layout;
            var data=Files.ReadFile(path,32<<20);
            var result=NativeGraph.Read(data,Path.GetFileName(path)).ApplyAdvanced(data,carp);
            Files.Atomic(path,s=>s.Write(result));
        }
        var worlds=request.PlacedWorlds??[];
        bool hasGeometry=request.Scene!=null||request.Assemblies.Length!=0||worlds.Length!=0;
        bool hasContacts=request.NativeContacts?.Length>0||request.Contacts?.Length>0;
        if(hasGeometry||hasContacts){
            var mode=Target=="ug2"?(worlds.Length==0?"package":"ug2-world-preview"):
                w2c?(worlds.Length!=0||hasContacts?"w2c-addon":"package"):"mw-stock-package";
            var archive=Path.Combine(work,"package.zip");
            var installation=w2c?Path.Combine(Stage,"W2CMWPublic","installation.json"):layout;
            await GameExport.Find(Target)!.Write(archive,installation,request with {Mode=mode,Carp=null,LocalGeneration=true},assemblies,null);
            using var zip=ZipFile.OpenRead(archive);
            if(w2c && zip.GetEntry("ZL.World.Loader.asi")!=null){
                foreach(var folder in new[]{"","scripts","update","update/scripts"})
                    foreach(var old in new[]{"W2CMWPublic.asi","W2CMWv2.asi","World2MWNativeLoader.asi","NFSMWMapLoader.asi"}){
                        var path=Path.Combine(Stage,folder,old);
                        if(File.Exists(path))File.Delete(path);
                    }
            }
            foreach(var entry in zip.Entries){
                if(entry.FullName.EndsWith('/') || entry.FullName is "export-report.json" or "導入方法.txt" or "Installation.txt")continue;
                var path=Path.GetFullPath(Path.Combine(Stage,entry.FullName));
                if(!Under(path,Stage)||path==Stage)throw new InvalidDataException("パッケージの配置先が無効です。");
                Directory.CreateDirectory(Path.GetDirectoryName(path)!);
                entry.ExtractToFile(path,true);
            }
        }
        Directory.Move(Stage,Output);
    }
    public void Dispose(){if(Directory.Exists(work))Directory.Delete(work,true);}
}

