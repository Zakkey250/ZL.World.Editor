namespace ZL;

internal static class WorldTracks
{
    public static bool IsWorld(string layout) =>
        Path.GetFileName(layout).Equals("L5RA.BUN", StringComparison.OrdinalIgnoreCase) &&
        Directory.EnumerateFiles(Path.GetDirectoryName(layout)!, "STREAML5RA_0x*.BUN").Any();

    public static string? ModNetBase(string layout)
    {
        var tracks = new FileInfo(layout).Directory;
        var mods = tracks?.Parent?.Parent;
        if (mods?.Name.Equals(".data", StringComparison.OrdinalIgnoreCase) != true ||
            mods.Parent is not { } game) return null;
        var original = Path.Combine(game.FullName, tracks!.Name, "L5RA.BUN");
        return File.Exists(original) && IsWorld(original) ? original : null;
    }

    public static IEnumerable<string> ModNetLayouts(string gameRoot)
    {
        var mods = Path.Combine(gameRoot, ".data");
        if (!Directory.Exists(mods)) yield break;
        foreach (var folder in Directory.EnumerateDirectories(mods))
        foreach (var tracks in new[] { "Tracks", "TracksHigh" })
        {
            var layout = Path.Combine(folder, tracks, "L5RA.BUN");
            if (File.Exists(layout) && ModNetBase(layout) != null) yield return layout;
        }
    }

    public static IEnumerable<string> SectionFiles(string layout)
    {
        var tracks = Path.GetDirectoryName(layout)!;
        var files = Directory.EnumerateFiles(tracks, "STREAML5RA_*.BUN");
        if (ModNetBase(layout) is { } original)
            files = files.Concat(Directory.EnumerateFiles(Path.GetDirectoryName(original)!, "STREAML5RA_*.BUN"));
        return files.DistinctBy(Path.GetFileName, StringComparer.OrdinalIgnoreCase)
            .OrderBy(p => Path.GetFileName(p).Length).ThenBy(Path.GetFileName, StringComparer.OrdinalIgnoreCase);
    }
}
