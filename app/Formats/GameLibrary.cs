using System.Text.Json;

namespace ZL;

internal sealed record GameEntry(string Id, string Name, string Operation, string Filter, string[] Files)
{
    public bool HasAssets => Operation is "openMw" or "openWorld" or "openUg2" or "openUndercover" or "openCarbon";

    public bool Matches(string file)
    {
        var name = Path.GetFileName(file).ToUpperInvariant();
        var folder = Path.GetDirectoryName(file)!;
        return Id switch
        {
            "mw" => name == "L2RA.BUN" && File.Exists(Path.Combine(folder,"STREAML2RA.BUN")),
            "world" => WorldTracks.IsWorld(file),
            "world-united" => WorldTracks.IsWorld(file) || WorldTracks.ModNetBase(file) != null && name == "L5RA.BUN",
            "hpr" => CriterionWorld.IsLayout(file),
            "mw2012" => CriterionWorld.IsLayout(file,true),
            "carbon" => (name is "L5RA.BUN" or "STREAML5RA.BUN") &&
                File.Exists(Path.Combine(folder,"L5RA.BUN")) && File.Exists(Path.Combine(folder,"STREAML5RA.BUN")) &&
                !Directory.EnumerateFiles(folder,"STREAML5RA_0x*.BUN").Any(),
            "undercover" => (name is "L8R_MW2.BUN" or "STREAML8R_MW2.BUN") &&
                File.Exists(Path.Combine(folder,"L8R_MW2.BUN")) && File.Exists(Path.Combine(folder,"STREAML8R_MW2.BUN")),
            "ug2" => (name is "L4RA.BUN" or "STREAML4RA.BUN") &&
                File.Exists(Path.Combine(folder,"L4RA.BUN")) && File.Exists(Path.Combine(folder,"STREAML4RA.BUN")),
            _ => false
        };
    }
}

internal sealed class GameLibrary
{
    private static readonly GameEntry[] Entries =
    [
        new("mw","Most Wanted (2005)","openMw","MW TRACKS|L2RA.BUN;STREAML2RA.BUN",
            [@"Need for Speed Most Wanted 1.3 EN\TRACKS\L2RA.BUN",@"Need for Speed Most Wanted\TRACKS\L2RA.BUN"]),
        new("world","NFS World","openWorld","NFS World Tracks / TracksHigh|L5RA.BUN",
            [@"Need for Speed World\Tracks\L5RA.BUN",@"Need for Speed World\TracksHigh\L5RA.BUN"]),
        new("world-united","NFS World · United","openWorldUnited","World United Tracks / TracksHigh|L5RA.BUN",[]),
        new("carbon","Carbon · Palmont","openCarbon","Carbon Palmont|L5RA.BUN;STREAML5RA.BUN",
            [@"Need for Speed Carbon\TRACKS\L5RA.BUN"]),
        new("undercover","Undercover","openUndercover","Undercover Tri-City Bay|L8R_MW2.BUN;STREAML8R_MW2.BUN",
            [@"Need for Speed Undercover\TRACKS\L8R_MW2.BUN"]),
        new("ug2","Underground 2","openUg2","Underground 2 Bayview|L4RA.BUN;STREAML4RA.BUN",
            [@"Need for Speed Underground 2\TRACKS\L4RA.BUN"]),
        new("hpr","Hot Pursuit Remastered","openHpr","Seacrest County|PVS.BNDL",
            [@"Need For Speed Hot Pursuit Remastered\SEACREST\PVS.BNDL"]),
        new("mw2012","Most Wanted (2012)","openMw2012","Fairhaven|PVS.BNDL",
            [@"Need for Speed(TM) Most Wanted\HAWAII\PVS.BNDL"])
    ];
    private readonly string configPath = PersonalSettings.ResolveFile("games.json");

    public static GameEntry Get(string? id) => Entries.FirstOrDefault(game => game.Id == id)
        ?? throw new InvalidDataException("対応ゲームを選んでください。");

    private Dictionary<string,string> Load()
    {
        if (!File.Exists(configPath)) return new();
        try { return JsonSerializer.Deserialize<Dictionary<string,string>>(File.ReadAllText(configPath)) ?? new(); }
        catch (JsonException) { return new(); }
    }

    private static bool IsGameFile(GameEntry game, string? path) =>
        !string.IsNullOrWhiteSpace(path) && Path.IsPathFullyQualified(path) && File.Exists(path) && game.Matches(path);

    private static string? Locate(GameEntry game, Dictionary<string,string> custom)
    {
        if (custom.TryGetValue(game.Id, out string? path))
        {
            if(game.Id=="ug2" && Path.GetFileName(path)?.StartsWith("Routes",StringComparison.OrdinalIgnoreCase)==true)
                path=Path.Combine(Path.GetDirectoryName(Path.GetDirectoryName(path))??"", "L4RA.BUN");
            return IsGameFile(game,path) ? path : null;
        }
        var root = Environment.GetEnvironmentVariable("ZL_GAMES_ROOT");
        if (string.IsNullOrWhiteSpace(root) || !Directory.Exists(root)) return null;
        if (game.Id == "world-united")
        {
            var layouts = WorldTracks.ModNetLayouts(Path.Combine(root, "SBRW_Game", "GameFiles")).Take(2).ToArray();
            return layouts.Length == 1 ? layouts[0] : null;
        }
        return game.Files.Select(file => Path.Combine(root, file)).FirstOrDefault(file => IsGameFile(game,file));
    }

    // A converter window can use different local editions without changing the editor library.
    public IReadOnlyDictionary<string,string>? SessionFiles { get; set; }
    public string? Locate(GameEntry game) => SessionFiles == null ? Locate(game, Load()) :
        SessionFiles.TryGetValue(game.Id,out var file) && IsGameFile(game,file) ? file : null;

    public object List()
    {
        var custom = Load();
        return Entries.Select(game => new { id = game.Id, name = game.Name, assets = game.HasAssets,
            path = SessionFiles == null ? Locate(game,custom) : Locate(game), registered = custom.ContainsKey(game.Id), canExport = GameExport.Find(game.Id) != null }).ToArray();
    }

    public void Register(GameEntry game, string file)
    {
        var path = Path.GetFullPath(file);
        if (game.Id == "mw" && Path.GetFileName(path).Equals("STREAML2RA.BUN",StringComparison.OrdinalIgnoreCase))
            path = Path.Combine(Path.GetDirectoryName(path)!,"L2RA.BUN");
        if (!IsGameFile(game,path)) throw new InvalidDataException("選択したゲームの対応ファイルと関連ファイルを指定してください。");
        var settings = Load();
        settings[game.Id] = path;
        Directory.CreateDirectory(Path.GetDirectoryName(configPath)!);
        Files.Atomic(configPath, stream => JsonSerializer.Serialize(stream,settings));
    }
}
