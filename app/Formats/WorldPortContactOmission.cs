using System.Text.Json;

namespace ZL;

internal static class WorldPortContactOmission
{
    internal const string OriginalMaster = "b5da10495563992a107fe73cc3e65ab7ffea76ae942e11e2f1927abc5bb6677d";

    // Retain the expected WMC face type through the existing IReadOnlySet<int> path.
    private sealed class CombinedMask : HashSet<int>
    {
        internal HashSet<int> Roads { get; } = [];
    }

    internal static bool IsDuplicateRoad(IReadOnlySet<int>? mask, int id) =>
        mask is CombinedMask typed && typed.Roads.Contains(id);

    private static void ReadIds(JsonElement array, int upperBound, HashSet<int>? result = null)
    {
        int previous = -1;
        foreach (var entry in array.EnumerateArray())
        {
            if (entry.ValueKind != JsonValueKind.Number || !entry.TryGetInt32(out int id) ||
                id <= previous || id >= upperBound)
                throw new InvalidDataException("World の接触除外情報の索引が無効です。");
            if (result != null && !result.Add(id))
                throw new InvalidDataException("World の同一面を壁面と重複路面の両方に指定できません。");
            previous = id;
        }
    }

    internal static HashSet<int> Read(string path, string build, string index, string collision)
    {
        if (!File.Exists(path)) return [];
        using var document = JsonDocument.Parse(Files.ReadFile(path, 2 << 20));
        var root = document.RootElement;
        int schema = root.GetProperty("schema").GetInt32();
        if (schema is not (1 or 2) || W2cPack.Digest(root, "buildId") != build ||
            W2cPack.Digest(root, "indexSha256") != index || W2cPack.Digest(root, "collisionSha256") != collision ||
            W2cPack.Digest(root, "sourceMasterSha256") != OriginalMaster)
            throw new InvalidDataException("World のレース障壁除外情報が原本または接触判定と一致しません。");
        var groups = root.GetProperty("groups");
        var faces = root.GetProperty("faces");
        if (groups.ValueKind != JsonValueKind.Array || groups.GetArrayLength() > 65535 ||
            faces.ValueKind != JsonValueKind.Array || faces.GetArrayLength() > 250000 ||
            (groups.GetArrayLength() == 0) != (faces.GetArrayLength() == 0) ||
            (schema == 1 && faces.GetArrayLength() == 0))
            throw new InvalidDataException("World のレース障壁除外情報の件数が無効です。");
        ReadIds(groups, 65536);
        HashSet<int> result;
        if (schema == 2)
        {
            if (!root.TryGetProperty("duplicateRoadFaces", out var roads) ||
                roads.ValueKind != JsonValueKind.Array || roads.GetArrayLength() is < 1 or > 250000)
                throw new InvalidDataException("World の重複路面の除外件数が無効です。");
            var mask = new CombinedMask();
            ReadIds(roads, 4_000_000, mask.Roads);
            mask.UnionWith(mask.Roads);
            result = mask;
        }
        else result = [];
        ReadIds(faces, 4_000_000, result);
        return result;
    }
}
