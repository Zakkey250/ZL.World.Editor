using System.Globalization;
using System.Text.Json;
using System.Text.RegularExpressions;

namespace ZL;

internal static class SunsetProfiles
{
    public sealed record Weather(float time,float[] diffuse,float[] ambient,float[] fog,float sunPower,float ambientPower,float fogStart,float fogEnd);
    public sealed record Preset(string id,string game,string label,float azimuth,float time,Weather[] weather);

    private static readonly string[] Games=["mw","carbon","ug2","undercover","world"];
    private static readonly Regex Frame=new(@"(?m)^  - Time:\s*(?<time>[^\r\n#]+)\s*(?:#.*)?$",RegexOptions.CultureInvariant);

    public static Preset[] Read(GameLibrary games,string appFolder)
    {
        var presets=new Dictionary<string,Preset>(StringComparer.Ordinal);
        var installed=Path.Combine(appFolder,"sunset","presets.json");
        if(File.Exists(installed))
        {
            try
            {
                foreach(var preset in JsonSerializer.Deserialize<Preset[]>(Files.ReadFile(installed,2<<20))??[])
                    if(preset.weather is {Length:>=2})presets[preset.id]=preset;
            }
            catch(JsonException) { }
        }
        foreach(string game in Games)
        {
            var file=games.Locate(GameLibrary.Get(game));
            if(file!=null&&ReadPreset(Path.GetDirectoryName(Path.GetDirectoryName(file))!,game,game,"SunSet · インストール先") is { } preset)
                presets[preset.id]=preset;
        }
        return presets.Values.ToArray();
    }

    internal static Preset? ReadPreset(string folder,string id,string game,string label)
    {
        string path=Path.Combine(folder,"scripts","SunSetData");
        string weatherPath=Path.Combine(path,"Weather.yml"),configPath=Path.Combine(path,"Config.yml");
        if(!File.Exists(weatherPath))return null;
        string source=System.Text.Encoding.UTF8.GetString(Files.ReadFile(weatherPath,2<<20));
        string config=File.Exists(configPath)?System.Text.Encoding.UTF8.GetString(Files.ReadFile(configPath,2<<20)):"";
        var matches=Frame.Matches(source);var weather=new List<Weather>();
        for(int i=0;i<matches.Count;i++)
        {
            int start=matches[i].Index+matches[i].Length,end=i+1<matches.Count?matches[i+1].Index:source.Length;
            float time=Parse(matches[i].Groups["time"].Value,float.NaN);
            if(!(time>=0&&time<=1))continue;
            string frame=source[start..end];
            weather.Add(new(time,Color(frame,"DiffuseColor"),Color(frame,"AmbientColor"),Color(frame,"FogColor"),
                Value(frame,"DiffuseIntensity",1,4),Value(frame,"AmbientIntensity",1,4),
                Value(frame,"FogStart",150,4),Value(frame,"FogEnd",1800,4)));
        }
        if(weather.Count<2)return null;
        float forced=Value(config,"ForceTime",-1,2);
        return new(id,game,label,Value(config,"SunAzimuth",0,2),forced is >=0 and <=1?forced:.72f,
            weather.OrderBy(item=>item.time).DistinctBy(item=>item.time).ToArray());
    }

    private static string Field(string source,string name,int indent) => Regex.Match(source,
        $@"(?m)^[ ]{{{indent}}}{name}:[ \t]*(?<value>[^\r\n#]+)",RegexOptions.CultureInvariant).Groups["value"].Value.Trim();
    private static float Parse(string text,float fallback)=>float.TryParse(text,NumberStyles.Float,CultureInfo.InvariantCulture,out float value)&&float.IsFinite(value)?value:fallback;
    private static float Value(string source,string name,float fallback,int indent)=>Parse(Field(source,name,indent),fallback);
    private static float[] Color(string source,string name)
    {
        var parts=Field(source,name,4).Trim('[',']').Split(',');
        return parts.Length>=3?parts.Take(3).Select(part=>Math.Clamp(Parse(part,1),0,4)).ToArray():[1,1,1];
    }
}
