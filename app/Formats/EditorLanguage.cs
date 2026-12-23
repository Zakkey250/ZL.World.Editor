using System.Globalization;
using System.Text.Json;
using System.Text.RegularExpressions;

namespace ZL;

internal sealed class EditorLanguage
{
    private sealed record Settings(string Language);
    private string SettingsPath { get; } = PersonalSettings.ResolveFile("language.json");
    private static readonly Lazy<Dictionary<string,string>> English = new(() =>
    {
        var file=Path.Combine(AppContext.BaseDirectory,"web","locales","en.json");
        return File.Exists(file) ? JsonSerializer.Deserialize<Dictionary<string,string>>(File.ReadAllBytes(file)) ?? [] : [];
    });
    private static readonly Lazy<(Regex Pattern,string Format)[]> Templates=new(() => English.Value
        .Where(entry=>Regex.IsMatch(entry.Key,@"\{[\w.]+\}"))
        .Select(entry=>
        {
            var pieces=Regex.Split(entry.Key,@"\{([\w.]+)\}");
            int group=0;
            string format=entry.Value;
            for(int i=1;i<pieces.Length;i+=2)
            {
                format=format.Replace("{"+pieces[i]+"}","$"+(++group),StringComparison.Ordinal);
                pieces[i-1]=Regex.Escape(pieces[i-1]);
            }
            pieces[^1]=Regex.Escape(pieces[^1]);
            var regex="^"+string.Join("(.*?)",pieces.Where((_,index)=>index%2==0))+"$";
            return (new Regex(regex,RegexOptions.CultureInvariant | RegexOptions.Singleline,TimeSpan.FromMilliseconds(50)),format);
        }).ToArray());

    public string? Preference { get; private set; }
    public string Current => Preference ?? (CultureInfo.CurrentUICulture.TwoLetterISOLanguageName=="ja" ? "ja" : "en");

    public EditorLanguage()
    {
        if (!File.Exists(SettingsPath)) return;
        try
        {
            var settings=JsonSerializer.Deserialize<Settings>(Files.ReadFile(SettingsPath,4096));
            if (settings?.Language is "ja" or "en") Preference=settings.Language;
        }
        catch (Exception ex) when(ex is IOException or JsonException or UnauthorizedAccessException or InvalidDataException) { }
    }

    public string Set(string? language)
    {
        if(language is not ("ja" or "en")) throw new ArgumentException("Unsupported editor language.");
        if(Preference==language) return language;
        Directory.CreateDirectory(Path.GetDirectoryName(SettingsPath)!);
        Files.Atomic(SettingsPath,stream=>JsonSerializer.Serialize(stream,new Settings(language)));
        Preference=language;
        return language;
    }

    public string Text(string source) => Text(source,Current);

    public static string Text(string source,string language)
    {
        if(language!="en") return source;
        if(English.Value.TryGetValue(source,out var english)) return english;
        if(!Regex.IsMatch(source,@"[\u3040-\u30ff\u3400-\u9fff]")) return source;
        foreach(var (pattern,format) in Templates.Value)
            if(pattern.Match(source) is { Success:true } match)
                return Regex.Replace(format,@"\$(\d+)",part=>
                {
                    var value=match.Groups[int.Parse(part.Groups[1].Value,CultureInfo.InvariantCulture)].Value;
                    return English.Value.GetValueOrDefault(value,value);
                });
        foreach(var (original,translation) in English.Value)
            if(original.Length>10 && original.EndsWith('。') && source.StartsWith(original,StringComparison.Ordinal))
                return translation.TrimEnd()+" "+source[original.Length..].TrimStart();
        return source;
    }

    public string FileFilter(string filter)
    {
        var fields=filter.Split('|');
        if(fields.Length<2 || fields.Length%2!=0) return filter;
        var translated=Text(filter);
        if(translated!=filter) return translated;
        for(int i=0;i<fields.Length;i+=2) fields[i]=Text(fields[i]);
        return string.Join('|',fields);
    }
}
