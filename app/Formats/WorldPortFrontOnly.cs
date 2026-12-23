using System.Text.Json;

namespace ZL;

internal static class WorldPortFrontOnly
{
    public static Dictionary<int, int[]> Read(string path, string build, string index, W2cPack pack)
    {
        if (!File.Exists(path)) return [];
        try
        {
            using var document = JsonDocument.Parse(Files.ReadFile(path, 64 << 10));
            var manifest = document.RootElement;
            if (manifest.GetProperty("schema").GetInt32() != 1 ||
                W2cPack.Digest(manifest, "buildId") != build || W2cPack.Digest(manifest, "indexSha256") != index)
                return [];
            var pages = manifest.GetProperty("pages");
            if (pages.GetArrayLength() is < 1 or > 128) return [];
            var result = new Dictionary<int, int[]>();
            foreach (var page in pages.EnumerateArray())
            {
                int id = page.GetProperty("id").GetInt32();
                string hash = W2cPack.Digest(page, "sha256");
                var draws = page.GetProperty("draws");
                if (id is < 60000 or >= 65535 || draws.GetArrayLength() is < 1 or > 512 || result.ContainsKey(id))
                    return [];
                var rules = draws.EnumerateArray().Select(draw =>
                    (Ordinal: draw.GetProperty("ordinal").GetInt32(), Texture: draw.GetProperty("texture").GetUInt32(),
                     Indices: draw.GetProperty("indices").GetUInt32())).ToArray();
                if (rules.Select(rule => rule.Ordinal).Distinct().Count() != rules.Length ||
                    !pack.VerifyFrontOnlyDraws(id, hash, rules))
                    return [];
                result.Add(id, rules.Select(rule => rule.Ordinal).ToArray());
            }
            return result;
        }
        catch (Exception error) when (error is IOException or InvalidDataException or JsonException or ArgumentException or FormatException or
            InvalidOperationException or KeyNotFoundException or OverflowException)
        {
            // The optional policy must never stop the installed map opening.
            return [];
        }
    }
}
