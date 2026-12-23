using System.Text.Json;
using System.Text.RegularExpressions;

namespace ZL;

internal sealed record ModelClassificationRule(string Game, string Name, string Layer, bool Variants = false);
internal static class ModelClassificationDatabase
{
    private static readonly System.Runtime.CompilerServices.ConditionalWeakTable<ModelClassificationRule[],RuleIndex> Indexes=new();
    private sealed class RuleIndex
    {
        internal readonly Dictionary<string,Dictionary<string,ModelClassificationRule>> Games=new(StringComparer.Ordinal);
        internal readonly Dictionary<string,ModelClassificationRule> Variants=new(StringComparer.OrdinalIgnoreCase);
        internal RuleIndex(ModelClassificationRule[] rows)
        {
            foreach(var row in rows)
            {
                if(!Games.TryGetValue(row.Game,out var game))Games[row.Game]=game=new(StringComparer.OrdinalIgnoreCase);
                game.TryAdd(row.Name,row);
                if(row.Game=="*"&&row.Variants)Variants.TryAdd(BaseName(row.Name),row);
            }
        }
    }
    private static readonly Lazy<ModelClassificationRule[]> Baseline=new(()=>
    {
        using var stream=typeof(ModelClassificationDatabase).Assembly.GetManifestResourceStream("ZL.ModelClassifications.json");
        return stream==null?[]:JsonSerializer.Deserialize<ModelClassificationRule[]>(stream)??[];
    });
    private static readonly object Gate = new();
    private static (string Path,long Ticks,long Bytes)? CachedStamp;
    private static ModelClassificationRule[]? CachedRows;
    internal static readonly HashSet<string> Layers = new(StringComparer.Ordinal)
        {"terrain","roads","buildings","props","plants","signs","water","barrierWalls","backdrop","tunnelRoof"};
    private static string FilePath => PersonalSettings.ResolveFile("classification-database.json");
    internal static string Family(MwSource source) => source.World || source.WorldPortGeneration != null ? "world" : source.W2cGeneration!=null?"w2c":
        source.Ug2 ? "ug2" : source.Carbon ? "carbon" : source.Undercover ? "undercover" :
        source.Hpr ? "hpr" : source.Mw2012 ? "mw2012" : "mw";
    internal static ModelClassificationRule[] Read()
    {
        lock (Gate)
        {
            var info=new FileInfo(FilePath);
            var stamp=(FilePath,info.Exists?info.LastWriteTimeUtc.Ticks:0,info.Exists?info.Length:0);
            if(CachedRows!=null&&CachedStamp==stamp)return CachedRows;
            var rows = File.Exists(FilePath) ? JsonSerializer.Deserialize<ModelClassificationRule[]>(File.ReadAllBytes(FilePath)) ?? [] : [];
            foreach (var row in rows) Validate(row.Game, row.Name, row.Layer);
            var baseline=Baseline.Value;
            // Keep old per-game records, and share unambiguous legacy corrections.
            // Conflicting historic corrections stay game-specific until explicitly changed.
            var common = rows.GroupBy(row=>row.Name,StringComparer.OrdinalIgnoreCase)
                .Where(group=>!group.Any(row=>row.Game=="*")&&group.Select(row=>row.Layer).Distinct().Count()==1)
                .Select(group=>new ModelClassificationRule("*",group.Key,group.First().Layer));
            // Personal same-name choices also override game-scoped bundled
            // physics evidence; scoped lookup must not mask a user's '*' rule.
            var personalNames=rows.Select(row=>row.Name).ToHashSet(StringComparer.OrdinalIgnoreCase);
            var merged=baseline.Where(row=>!personalNames.Contains(row.Name)).Concat(common).Concat(rows)
                .GroupBy(row=>row.Game+":"+row.Name.ToUpperInvariant()).Select(group=>group.Last()).ToArray();
            CachedStamp=stamp;CachedRows=merged;return merged;
        }
    }
    internal static void Validate(string game, string name, string? layer)
    {
        if (game.Length is < 1 or > 32 || name.Length is < 1 or > 512 || name.Any(char.IsControl) ||
            layer != null && !Layers.Contains(layer)) throw new InvalidDataException("分類データが不正です。");
    }
    internal static ModelClassificationRule[] Set(string game, string name, string? layer)
        => SetMany(game,[name],layer);
    internal static ModelClassificationRule[] SetMany(string game,string[] names,string? layer)
    {
        if(names.Length is <1 or >500)throw new InvalidDataException("分類対象の数が不正です。");
        foreach(var name in names)Validate(game,name,layer);
        var selected=names.ToHashSet(StringComparer.OrdinalIgnoreCase);
        lock (Gate)
        {
            // Persist personal choices only. Bundled developer knowledge remains an
            // independently updatable fallback, never copied into the personal file.
            var personal = File.Exists(FilePath) ? JsonSerializer.Deserialize<ModelClassificationRule[]>(File.ReadAllBytes(FilePath)) ?? [] : [];
            var rows = personal.Where(row => !selected.Contains(row.Name)).ToList();
            if (layer != null) rows.AddRange(selected.Select(name=>new ModelClassificationRule("*",name,layer)));
            string pending = FilePath + ".pending";
            File.WriteAllText(pending, JsonSerializer.Serialize(rows,new JsonSerializerOptions{WriteIndented=true}));
            File.Move(pending,FilePath,true);
            CachedRows=null;
            return Read();
        }
    }
    internal static string BaseName(string name) => Regex.Replace(name.ToUpperInvariant(),@"(?:_DEINST\d+_[A-Z]\d+|_LOD\d+)+$","");
    internal static ModelClassificationRule? Find(IEnumerable<ModelClassificationRule> rows,string game,string name)
    {
        var rules=rows as ModelClassificationRule[]??rows.ToArray();
        var index=Indexes.GetValue(rules,rows=>new RuleIndex(rows));
        if(index.Games.TryGetValue(game,out var scoped)&&scoped.TryGetValue(name,out var exact))return exact;
        if(index.Games.TryGetValue("*",out var common)&&common.TryGetValue(name,out exact))return exact;
        return index.Variants.GetValueOrDefault(BaseName(name));
    }
}
