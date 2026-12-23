using System.Reflection;
using System.Runtime.Loader;

namespace ZL;
internal sealed partial class WorldModules
{
    internal Module? Select(string kind,string source,string? target=null,bool project=false,bool interactive=false) =>
        Discover().Modules.Where(m=>m.Kind==kind&&(m.SourceGame==source||
            kind=="converter" && source==WorldToMwExport.United && m.SourceGame=="world" &&
                m.Id==WorldToMwExport.ModuleId && m.TargetGame=="mw" ||
            m.SourceGame=="any"&&
            !(kind=="converter"&&(source is "world" or "world-united" or "w2c" or "carbon" or "undercover" or "ug2")))&&
            (target==null||m.TargetGame==target)&&(!project||m.ProjectExport)&&(!interactive||m.Managed))
        .OrderBy(m=>m.SourceGame==source?0:1).ThenBy(m=>m.Managed?1:0).ThenBy(m=>m.Id,StringComparer.Ordinal).FirstOrDefault();

    internal MwWorld OpenNative(byte[]? layout,MwSource source,object? provider=null)
    {
        string game=source.Hpr?"hpr":source.Mw2012?"mw2012":source.W2cGeneration!=null?"mw":source.WorldPortGeneration!=null?"world":source.World?(source.United?"world-united":"world"):ModelClassificationDatabase.Family(source);
        var module=Select("unpacker",game,interactive:true)??throw new InvalidDataException("対応する抽出モジュールがありません。");
        if(!module.Managed)throw new InvalidDataException("この抽出器は対話型読み込みに対応していません。");
        var assembly=AssemblyLoadContext.Default.LoadFromAssemblyPath(module.Executable);
        var method=assembly.GetType("ZL.Modules.Entry")?.GetMethod(provider is InstalledWorld?"OpenInstalled":provider is CriterionWorld?"OpenCriterion":"Open",BindingFlags.NonPublic|BindingFlags.Static)
            ??throw new InvalidDataException("抽出器の読み込み機能がありません。");
        try{return (MwWorld)method.Invoke(null,provider==null?[layout,source]:[source,provider])!;}
        catch(TargetInvocationException ex) when(ex.InnerException!=null){System.Runtime.ExceptionServices.ExceptionDispatchInfo.Capture(ex.InnerException).Throw();throw;}
    }
    internal static async Task<VerifiedReference[]> ValidateAutomaticReferences(Module module,GameLibrary games,string? variant=null)
    {
        var selected=new Dictionary<string,string>();
        foreach(var requirement in ApplicableRequirements(module,variant))
        {
            foreach(var alternative in requirement.Alternatives.Where(a=>a.Kind=="game"))
            {
                string? layout;
                try{layout=games.Locate(GameLibrary.Get(alternative.Id));}catch(InvalidDataException){continue;}
                if(layout==null)continue;
                string? root=Directory.GetParent(Path.GetDirectoryName(layout)!)?.FullName;
                if(root!=null&&alternative.Files.All(f=>File.Exists(Path.Combine(root,f.Path)))){selected[requirement.Id]=root;break;}
            }
        }
        return await ValidateReferences(module,selected,CancellationToken.None,variant);
    }
    internal async Task<System.Text.Json.JsonElement> ExportProject(Module module,string request,string destination,CancellationToken cancellation=default)
    {
        if(!module.Managed||!module.ProjectExport)throw new InvalidDataException("このモジュールは編集プロジェクトの書き出しに対応していません。");
        if(Find(module.Kind,module.Id)!=module)throw new InvalidDataException("モジュールが変更されました。一覧を更新してください。");
        if(module.Id==WorldToMwExport.ModuleId)
        {
            using var input=System.Text.Json.JsonDocument.Parse(request);
            if(WorldToMwExport.RequestVariant(input.RootElement)=="w2c")
            {
                var original=input.RootElement.GetProperty("games").GetProperty("w2c");
                return await ExportRc7(module,input.RootElement,original.GetString()!,destination,cancellation).ConfigureAwait(false);
            }
        }
        var context=new AssemblyLoadContext("ZL export "+Guid.NewGuid(),isCollectible:true);
        try
        {
            var assembly=context.LoadFromAssemblyPath(module.Executable);
            var method=assembly.GetType("ZL.Modules.Entry")?.GetMethod("Export",BindingFlags.Public|BindingFlags.Static)
                ??throw new InvalidDataException("モジュールのエントリーポイントがありません。");
            var operation=(Task<string>)(method.Invoke(null,[module.Id,request,destination,cancellation])??throw new InvalidDataException("モジュールを実行できません。"));
            string report=await operation.ConfigureAwait(false);
            using var doc=System.Text.Json.JsonDocument.Parse(report);return doc.RootElement.Clone();
        }
        catch(TargetInvocationException ex) when(ex.InnerException!=null){System.Runtime.ExceptionServices.ExceptionDispatchInfo.Capture(ex.InnerException).Throw();throw;}
        finally{context.Unload();}
    }
    internal static async Task ExecuteManaged(Module module,string[] args,CancellationToken cancellation)
    {
        var context=new AssemblyLoadContext("ZL module "+Guid.NewGuid(),isCollectible:true);
        try
        {
            var assembly=context.LoadFromAssemblyPath(module.Executable);
            var method=assembly.GetType("ZL.Modules.Entry")?.GetMethod("Run",BindingFlags.Public|BindingFlags.Static)
                ??throw new InvalidDataException("モジュールのエントリーポイントがありません。");
            Task operation;
            try { operation=(Task)(method.Invoke(null,[module.Id,args,cancellation])??throw new InvalidDataException("モジュールを実行できません。")); }
            catch(TargetInvocationException ex) when(ex.InnerException!=null){System.Runtime.ExceptionServices.ExceptionDispatchInfo.Capture(ex.InnerException).Throw();throw;}
            await operation.ConfigureAwait(false);
        }
        finally{context.Unload();}
    }
}
