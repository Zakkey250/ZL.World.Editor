using System.Text.Json;

namespace ZL;

internal static class PersonalUiSettings
{
    private const int ValueLimit = 4096, FileLimit = 1 << 20;
    private static readonly object Gate = new();
    private static readonly HashSet<string> Keys = KnownKeys();
    private static string PathName=>PersonalSettings.ResolveFile("ui-settings.json");

    private static HashSet<string> KnownKeys()
    {
        var keys = new HashSet<string>(StringComparer.Ordinal)
        {
            "zl-language", "zl-start-language", "zl-font-size", "zl-road-end-snap", "zl-road-center-snap",
            "zl-building-road-grid", "zl-tunnel-roof", "zl-map-width", "zl-view-range", "zl-view-sectionLimit",
            "zl-view-gameRange", "zl-inspector-position", "zl-asset-rows", "zl-asset-columns", "zl-asset-width"
        };
        foreach (var game in new[] { "editor", "carbon", "world", "undercover", "ug2", "mw" })
        {
            keys.Add("zl-sunset-"+game);
            keys.Add("zl-sunset-time-"+game);
        }
        return keys;
    }

    internal static Dictionary<string,string>? Read()
    {
        try
        {
            if (!File.Exists(PathName)) return null;
            var values = JsonSerializer.Deserialize<Dictionary<string,string>>(Files.ReadFile(PathName,FileLimit));
            if (values == null || values.Any(pair=>Keys.Contains(pair.Key)&&pair.Value is not {Length: <= ValueLimit}))
                return null;
            return values.Where(pair=>Keys.Contains(pair.Key)).ToDictionary(StringComparer.Ordinal);
        }
        catch (Exception error) when (error is JsonException or IOException or UnauthorizedAccessException or InvalidDataException) { return null; }
    }

    internal static void Save(Dictionary<string,string> values)
    {
        if(values.Count>Keys.Count||values.Any(pair=>!Keys.Contains(pair.Key)||pair.Value is not {Length: <= ValueLimit}))
            throw new InvalidDataException("個人設定が不正です。");
        lock (Gate)
        {
            var current = Read();
            if (current != null && current.Count == values.Count &&
                values.All(pair=>current.TryGetValue(pair.Key,out var previous)&&previous==pair.Value)) return;
            if (current == null && File.Exists(PathName))
                File.Move(PathName,PersonalSettings.ResolveFile($"ui-settings.invalid-{Guid.NewGuid():N}.json"));
            Files.Atomic(PathName,stream=>JsonSerializer.Serialize(stream,values));
        }
    }
    internal static string Bootstrap()
    {
        string settings=JsonSerializer.Serialize(Read());
        return $$"""
        (()=>{
          if(window.top!==window||location.href!=='https://studio.zl.local/index.html')return;
          const saved={{settings}}, keys=new Set({{JsonSerializer.Serialize(Keys)}});
          const set=Storage.prototype.setItem,remove=Storage.prototype.removeItem,clear=Storage.prototype.clear;
          if(saved){for(const key of keys)remove.call(localStorage,key);
            for(const [key,value] of Object.entries(saved))if(keys.has(key))set.call(localStorage,key,value);}
          let timer,changed=false;
          const snapshot=()=>Object.fromEntries([...keys].map(key=>[key,localStorage.getItem(key)]).filter(([,value])=>value!==null));
          globalThis.zlPersonalUiSnapshot=()=>changed?snapshot():null;
          const flush=()=>{
            if(timer===undefined)return;
            clearTimeout(timer);timer=undefined;
            chrome.webview.postMessage({id:-7,op:'personalUiSettings',arg:snapshot()});
          };
          const schedule=()=>{changed=true;clearTimeout(timer);timer=setTimeout(flush,200);};
          Storage.prototype.setItem=function(key,value){
            const relevant=this===localStorage&&keys.has(String(key));
            const previous=relevant?this.getItem(key):null;
            set.call(this,key,value);
            if(relevant&&this.getItem(key)!==previous)schedule();
          };
          Storage.prototype.removeItem=function(key){
            const relevant=this===localStorage&&keys.has(String(key))&&this.getItem(key)!==null;
            remove.call(this,key);if(relevant)schedule();
          };
          Storage.prototype.clear=function(){
            const relevant=this===localStorage&&[...keys].some(key=>this.getItem(key)!==null);
            clear.call(this);if(relevant)schedule();
          };
          window.addEventListener('pagehide',flush);
          window.addEventListener('beforeunload',flush);
          if({{(!File.Exists(PathName)).ToString().ToLowerInvariant()}}&&Object.keys(snapshot()).length)schedule();
        })();
        """;
    }
}
