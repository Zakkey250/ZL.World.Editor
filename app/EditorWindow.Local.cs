using System.Text.Json;

namespace ZL;
internal sealed partial class EditorWindow
{
    private readonly string? localProject;
    private LocalGameBuild? localBuild;

    private string? SelectDirectory(string title)
    {
        using var dialog=new FolderBrowserDialog{Description=language.Text(title),UseDescriptionForTitle=true};
        return dialog.ShowDialog(this)==DialogResult.OK?dialog.SelectedPath:null;
    }
    private static string ReferenceGame(MwSource mw)=>mw.Ug2?"ug2":mw.Carbon?"carbon":mw.Undercover?"undercover":
        mw.United?"world-united":mw.World?"world":mw.Hpr?"hpr":mw.Mw2012?"mw2012":"mw";
    private async Task<object?> LocalCommand(string op,JsonElement arg)
    {
        if(localProject==null){
            if(op=="localProject")return null;
            throw new InvalidOperationException("ローカル変換器を開いてください。");
        }
        switch(op){
        case "localClose":if(localBuild==null)BeginInvoke(Close);return true;
        case "localProject":
            var (scene,_,reference)=await Task.Run(()=>Files.Open(localProject));
            return new {scene,name=Path.GetFileNameWithoutExtension(localProject),game=reference==null?null:ReferenceGame(reference)};
        case "localGame":
            var game=GameLibrary.Get(arg.GetString());
            var path=SelectOpen(game.Filter);
            if(path==null)return null;
            if(Path.GetFileName(path).StartsWith("STREAM",StringComparison.OrdinalIgnoreCase))
                path=Path.Combine(Path.GetDirectoryName(path)!,Path.GetFileName(path)[6..]);
            if(!game.Matches(path))throw new InvalidDataException("選択したゲームのレイアウトを確認してください。");
            return path;
        case "localTextures":return SelectDirectory("ゲームルートと同じ構成のテクスチャMODフォルダー");
        case "localParent":return SelectDirectory("新しいゲームを作成する親フォルダー");
        case "localPrepare":
            if(localBuild!=null)throw new InvalidOperationException("生成処理が進行中です。");
            var target=arg.GetProperty("target").GetString()!;
            var files=arg.GetProperty("files").Deserialize<Dictionary<string,string>>()!;
            var mods=arg.GetProperty("mods").Deserialize<Dictionary<string,string>>()!;
            localBuild=await Task.Run(()=>LocalGameBuild.Prepare(arg.GetProperty("parent").GetString()!,arg.GetProperty("name").GetString()!,target,files,mods));
            try{
                games.SessionFiles=localBuild.Layouts;
                gameAssets.Clear();assemblySources.Clear();worldAssemblies.Clear();
                string layout=localBuild.Layouts[target];
                var savedReference=Files.Open(localProject).mw;
                int? layerVersion=savedReference is {World:false,Ug2:false,Carbon:false,Undercover:false,Hpr:false,
                    Mw2012:false,W2cGeneration:null,WorldPortGeneration:null} ? savedReference.SceneryLayerVersion : null;
                var loaded=await Task.Run(()=>Prepare(layout,target=="mw"?"open":GameLibrary.Get(target).Operation,layerVersion));
                mwWorld=loaded.mw;graph=loaded.graph;source=loaded.source;
                return new {payload=loaded.payload,files=localBuild.Layouts,output=localBuild.Output};
            }catch{EndLocalBuild();throw;}
        case "localFinish":
            var build=localBuild??throw new InvalidOperationException("生成処理が開始されていません。");
            var request=arg.Deserialize<GameExportRequest>(new JsonSerializerOptions{PropertyNameCaseInsensitive=true})
                ??throw new InvalidDataException("生成データがありません。");
            foreach(var placed in request.PlacedWorlds??[]){
                if(!build.Layouts.TryGetValue(placed.Game,out var selected)||!string.Equals(selected,placed.File,StringComparison.OrdinalIgnoreCase))
                    throw new InvalidDataException("配置アセンブリが選択中のゲームと一致しません。");
            }
            try{await Task.Run(()=>build.Finish(request with {Language=language.Current,
                SceneryLayerVersion=mwWorld?.Source.SceneryLayerVersion??0},assemblies));return build.Output;}
            finally{EndLocalBuild();}
        case "localCancel":EndLocalBuild();return true;
        }
        throw new InvalidOperationException();
    }
    private void EndLocalBuild()
    {
        mwWorld=null;graph=null;source=null;games.SessionFiles=null;
        gameAssets.Clear();assemblySources.Clear();worldAssemblies.Clear();
        var build=localBuild;localBuild=null;build?.Dispose();
    }
}
